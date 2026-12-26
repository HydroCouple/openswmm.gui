/**
 * @file      meshpass.h
 * @brief     Draws a 2D mesh's cells on the globe in the colors the results give them.
 * @details   3D globe viewer P5 sub-plan, P5.2 (view side). The cells are the MeshSnapshot's
 *            display triangles, standing on the bed, depth-tested against the terrain and writing
 *            their depth so the network's layer and the haze composite over them. Each fragment
 *            fetches its cell's color from a texture (MeshColorsSnapshot, R32F-sized: one RGBA8 per
 *            cell, 2,048 wide) and its selection flag from another, so a time step uploads colors
 *            only. Edges come from the corners' barycentric coordinates (a quad's diagonal is no
 *            edge), fade when the cells are small on the screen, and selected cells wear the 2D
 *            renderer's highlight fill and outline. C6b: when the colors carry per-edge strokes
 *            (2D's slope emphasis, the mesh layer's attribute colors and widths), two more
 *            textures hold one color and one width per edge, and the nearest edge's own stroke
 *            draws in place of the uniform one. Faces are lit by the R30 sun through the
 *            tiles' hillshade normalization (level ground keeps its color), off with the hillshade.
 *            Phase D (owner 2026-12-09, "Paint into drape"; at the bed): a 2D results layer's
 *            displays drawn per pixel (MeshFieldsSnapshot) draw over the cells, one draw per
 *            layer from the bottom up as mesh_field.frag shades them, each layer's corner values
 *            and colors in two textures of its own; the edges and the selection then draw again
 *            over them, as 2D keeps them on top. Owner 2026-12-10: a 2D mesh layer's selected
 *            edges (MeshSelectionSnapshot::edgeFlags, one R8 texel per edge) wear 2D's cyan
 *            highlight stroke; its selected vertices are the overlay pass's markers. Owner
 *            2026-12-10 (M5, "rendered as an image, a tiled one, blurry edges"): on the ground
 *            (MeshSnapshot::onGround) the cells are a decal: each triangle is drawn as a prism
 *            around it (mesh_cells.vert), and its fragments paint the terrain under their pixels,
 *            read back from the frame's depth (FrameContext::terrainDepth), as the cell's color,
 *            edges, selection and fields there, pushing the terrain's depth back under the cells
 *            as the half mask did. The terrain is then never a tile image under the mesh, nor
 *            does it cut the cells between their corners. Scalability S2 (2026-12-11): given the
 *            geometry's per-pixel cell locator (setLocator, meshlocator.h) the decal is drawn
 *            instead as one instanced box per leaf of the locator, each fragment finding its cell
 *            under the ground point by the leaf's tables and shading it by the same rules in one
 *            pass (mesh_locate.vert/frag: cells, up to two field layers per draw, edges and their
 *            strokes, selection, selected edges): the frame's cost follows the pixels, not the
 *            mesh. The prism remains the fallback (no locator; SWMMVIS_MESH_GROUND=prism).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_MESHPASS_H
#define OPENSWMMVIS_SCENE_MESHPASS_H

#include "scene/meshlocator.h"
#include "scene/meshsnapshot.h"
#include "scene/scenepass.h"

#include <QColor>
#include <QtGlobal>

#include <array>
#include <memory>
#include <utility>
#include <vector>

class QRhi;
class QRhiBuffer;
class QRhiCommandBuffer;
class QRhiGraphicsPipeline;
class QRhiRenderPassDescriptor;
class QRhiResourceUpdateBatch;
class QRhiSampler;
class QRhiShaderResourceBinding;
class QRhiShaderResourceBindings;
class QRhiTexture;

namespace openswmmvis::scene
{

/*!
 * \class MeshPass
 * \brief The mesh's QRhi pass. Created and used on the render thread; the snapshots are set while
 *        the GUI thread is held (GlobeSceneItem's synchronize).
 */
class MeshPass : public ScenePass
{
public:
    static constexpr int kCellTextureWidth = 2048;     ///< Cells per row of the cell textures.
    /// Scalability S1: texels per row of the textures that hold three per display triangle (the
    /// decal's corners, a field's corner colors), so twenty million triangles (ten million quads)
    /// fit under a 16,384-row limit; mesh_cells.vert, mesh_cells_decal.frag and mesh_field.frag
    /// divide by it. Measured 2026-12-10: 4,096 draws as fast as 2,048; 8,192 cost 13 percent of
    /// the far view's frame at six million triangles.
    static constexpr int kCornerTextureWidth = 4096;
    /*! \brief Rows of a kCornerTextureWidth-wide texture of three texels per triangle. */
    [[nodiscard]] static constexpr int cornerTextureRows(std::size_t triangles)
    {
        return int((3 * triangles + kCornerTextureWidth - 1) / kCornerTextureWidth);
    }
    static constexpr double kDefaultEdgeWidth = 1.0;   ///< Logical pixels.
    static constexpr double kSelectionEdgeWidth = 2.0; ///< The 2D highlight outline, logical px.
    /// Owner 2026-12-10: 2D's edge highlight stroke (SWMM2DMeshQSGRenderer's kSelEdgeHW), in
    /// logical px; mesh_cells.frag draws it in kSelectedEdge.
    static constexpr double kSelectedEdgeWidth = 3.2;
    static constexpr double kEdgeFadePixels = 6.0; ///< Edges fade out as cells shrink below this.
    static constexpr int kMaxFieldLevels = 256; ///< Phase D: mesh_field.frag's levels and colors.
    /// Scalability S2: texels per row of the locator's tables (mesh_locate.frag divides by it).
    static constexpr int kLocatorTableWidth = kCornerTextureWidth;
    /// Scalability S2: field layers one locator draw shades (mesh_locate.frag's FieldA, FieldB);
    /// more take further draws.
    static constexpr int kLocatorFieldsPerDraw = 2;
    /// S3 (2026-12-12): the most bytes of a step's values one frame uploads (whole rows of
    /// kCellTextureWidth texels, one at least): a step goes up over frames into back textures and
    /// shows once whole (setUploadBudget lowers it for tests).
    static constexpr qint64 kUploadBudgetBytes = 16 * 1024 * 1024;
    /// Of the depth, toward the eye: the cells (and the water on them) win over a terrain at the
    /// same heights (owner 2026-12-08: the mesh on the terrain). Half MeshOverlayPass's, whose
    /// markers and arrows draw over the cells.
    static constexpr double kDepthBias = 5.0e-5;
    /// In an orthographic view the bias is taken over at least this share of the depth range:
    /// the far plane reaches over the horizon (some 50 km over a 45 m view), where the depth
    /// buffer's step near the eye (2^-24 of the range) outgrows a bias taken over the range alone.
    static constexpr double kOrthoBiasShare = 5.0e-3;
    /// Owner 2026-12-10 (M5): the half height of the slab the decal paints within, meters about
    /// a cell's plane (at least; half the longest edge when that is more; exaggerated as the
    /// relief is): terrain farther off the plane inside a cell is left unpainted.
    static constexpr double kDecalMarginMeters = 5.0;
    /*!
     * \brief Writes kDepthBias for \p input's view at \p at: the relative bias, then the
     *        additive one (orthographic views); the shader takes clip.z * (1 + at[0]) +
     *        at[1] * clip.w. The water on the cells (WaterPass) takes the same.
     */
    static void putDepthBias(float *at, const GlobeRenderer::FrameInput &input);
    /*! \brief SWMM2DResultsQSGRenderer's cell highlight: translucent cyan fill, gold outline. */
    static const QColor kSelectionFill;
    static const QColor kSelectionEdge;
    /*! \brief Owner 2026-12-10: 2D's edge highlight color (kSelEdgeColor in the 2D renderer): the
     *         constant mesh_cells.frag strokes a selected edge with. */
    static const QColor kSelectedEdge;

    /*!
     * \struct Stats
     * \brief What the last prepare() found, for tests.
     */
    struct Stats {
        int chunks = 0;                 ///< Anchors drawn (cells and skirt).
        int triangles = 0;              ///< Display triangles drawn (cells).
        int skirtTriangles = 0;         ///< Skirt wall triangles drawn (P5.3).
        int selected = 0;               ///< Cells flagged selected in the uploaded selection.
        int selectedEdges = 0; ///< Owner 2026-12-10: edges flagged in it (the mesh layer's).
        int ringEdges = 0;     ///< Owner 2026-12-12: edges with a ring code in it.
        int coupledCells = 0;  ///< Owner 2026-12-12: cells flagged coupled in it.
        bool uploadedGeometry = false;  ///< The mesh's vertex buffer was (re)made this frame.
        bool uploadedColors = false;    ///< The colors texture was written this frame.
        bool uploadedSelection = false; ///< The flags texture was written this frame.
        bool uploadedEdges = false;     ///< C6b: the edge stroke textures were written.
        int styledEdges = 0; ///< C6b: edges drawn with their own stroke (0: the uniform one).
        int fieldLayers = 0; ///< Phase D: field layers drawn over the cells.
        bool uploadedFields = false; ///< Phase D: their textures and blocks were written.
        bool decal = false;          ///< Owner 2026-12-10 (M5): the cells drew as the ground decal.
        /// Scalability S0 (2026-12-10): what the frame cost, for the scale measurement.
        int draws = 0;                 ///< Draw calls recorded this frame.
        qint64 trianglesSubmitted = 0; ///< Triangles those draws submit, every instance counted.
        qint64 uploadedBytes = 0;      ///< Bytes written to the vertex buffer and the textures.
        qint64 ownedBytes = 0;         ///< Bytes of the pass's vertex buffer and textures.
        /// Scalability S1: the mesh needs a texture past the device's size limit: not drawn.
        bool oversize = false;
        /// Scalability S2: the decal was drawn by the per-pixel cell locator (setLocator), one
        /// box per leaf, instead of the prism around each triangle.
        bool locator = false;
        int leaves = 0;               ///< S2: the locator's leaves drawn.
        int leavesCulled = 0;         ///< S4b: the locator's leaves left out: out of the view.
        int leavesFar = 0;            ///< S4c: the drawn leaves drawn by their far grid.
        /// S4c: the drawn near leaves whose box meets a far leaf's, their far grid drawn under
        /// their triangles too (a backstop: a ray slipping under their cells meets it).
        int leavesBackstop = 0;
        /// Bed fix B-F (2026-12-15): at the bed, the drawn leaves that paint their own triangles
        /// (the near ones: the locator's shading, mesh_locate.frag's forward variant) and those
        /// whose boxes draw (the far ones, and the near ones meeting a far one: these paint only
        /// where a grid gave the depth; without the forward paint, every drawn leaf). Both 0 on
        /// the ground.
        int forwardLeaves = 0;
        int boxedLeaves = 0;
        /// S4c: the triangles of the bed's own depth draw: the near leaves' records and the far
        /// leaves' grids (trianglesSubmitted counts these with the boxes and the skirt).
        qint64 bedTriangles = 0;
        bool uploadedLocator = false; ///< S2: the locator's tables were written this frame.
        bool uploadedBands = false;   ///< S2: the leaves' height bands were written this frame.
        /// S3: rows of the values (setValues) were written this frame; pending while a step's
        /// values are not all up yet (the frame before is shown; another frame is needed).
        bool uploadedValues = false;
        bool uploadsPending = false;
        /// S4 (2026-12-12): the cells at their bed drew their depth from the locator's tables
        /// (one instanced draw of the leaves' triangles, mesh_bed.vert) and the locator painted
        /// them: nothing per triangle on the GPU.
        bool bed = false;
        /// 4K quads fps (2026-12-15): the locator's fragment shader: 0 none drawn, 1
        /// mesh_locate.frag, 2 its ground variant (mesh_locate_ground.frag, no bed mode).
        int locatorShader = 0;
        /// Lever B (2026-12-16): at the bed the near leaves painted from the visibility buffer
        /// (their triangles drawn once, into the pass's own id and depth target, and each pixel
        /// shaded from its triangle by one full-screen draw) instead of B-F's second
        /// rasterization of them.
        bool visibility = false;
        /// Rim walls (G-D2b R, 2026-12-16): the near leaves at their bed that drew their rim
        /// walls (mesh_bed.vert, from the bed's own corners) instead of the old skirt.
        int wallLeaves = 0;
        /// Rim walls: the old skirt (MeshSnapshot::skirt) drew this frame, by the mesh pipeline.
        bool skirtDrawn = false;
        /// Step F (2026-12-17): the locator's paints ran with the decal target's stencil, the
        /// first paint of each draw taking a pixel (FrameContext::decalStencil).
        bool stencil = false;
        /// Long frames (2026-12-19): bytes the pass copied into its own buffers to hand to QRhi
        /// in the last prepare().
        qint64 stagedBytes = 0;
        /// Long frames Step 2 (2026-12-20): bytes of the locator's tables written this frame.
        qint64 locatorBytes = 0;
        /// Long frames Step 3 (2026-12-20): bytes of the per-cell textures (the cells' colors,
        /// the selection's flags, the edges' colors, widths and slopes) written this frame
        /// under the budget, while the locator fills.
        qint64 cellBytes = 0;
        /// Long frames Step 3: graphics pipelines the pass made this frame.
        int pipelinesMade = 0;
        /// C-6 M2 (2026-12-25): the locator revision whose tables are whole on the GPU (0: none).
        quint64 locatorRevision = 0;
        /// C-6 M2: the locator set is a slim copy and the GPU lacks its tables (a release): it
        /// is not drawn until the whole locator is set again.
        bool locatorWantsFull = false;
    };

    /*! \brief Long frames (2026-12-19): the locator's tables (setLocator). */
    enum class LocatorTable { Vertices, Triangles, Bins, Candidates, Tables };

    MeshPass();
    ~MeshPass() override;
    MeshPass(const MeshPass &) = delete;
    MeshPass &operator=(const MeshPass &) = delete;

    /*! \brief What to draw; null draws nothing. */
    void setMesh(std::shared_ptr<const MeshSnapshot> mesh);
    /*!
     * \brief Scalability S2: on the ground the cells are found per pixel by this locator
     *        (meshlocator.h, built from the same topology as the mesh), one instanced box per
     *        leaf in place of the prism around each triangle; null, or another geometry's, leaves
     *        the prism. SWMMVIS_MESH_GROUND=prism in the environment keeps the prism as well.
     */
    void setLocator(std::shared_ptr<const MeshLocatorSnapshot> locator);
    /*! \brief C-6 M2 (2026-12-25): the locator set (setLocator); null without one. */
    [[nodiscard]] const std::shared_ptr<const MeshLocatorSnapshot> &locator() const
    {
        return m_locator;
    }
    /*!
     * \brief Scalability S2: the ground's height band under each of the locator's leaves
     *        (buildMeshLocatorBands); null, or another locator's, leaves the leaves' own bands
     *        (the bed's). A new revision rewrites the leaves alone, never the tables.
     */
    void setLocatorBands(std::shared_ptr<const MeshLocatorBands> bands);
    /*!
     * \brief S4b (2026-12-12): with culling (the default) a frame draws only the locator's
     *        leaves whose boxes can be in the view (each box's bounding sphere against the
     *        frustum); off, every leaf. For tests.
     */
    void setCullingForTests(bool on) { m_culling = on; }
    /*! \brief S4b: the leaves the last frame drew, in increasing order. For tests. */
    [[nodiscard]] const std::vector<quint32> &drawnLeavesForTests() const { return m_drawnLeaves; }
    /*! \brief S4c: off, every drawn leaf at its bed draws its true triangles. */
    void setFarForTests(bool on) { m_far = on; }
    /*! \brief S4c: the drawn leaves the last frame drew by their far grid, increasing. */
    [[nodiscard]] const std::vector<quint32> &farLeavesForTests() const { return m_farLeaves; }
    /*! \brief S4c: the drawn near leaves the last frame drew a backstop grid under, increasing. */
    [[nodiscard]] const std::vector<quint32> &backstopLeavesForTests() const
    {
        return m_backstopLeaves;
    }
    /*! \brief Bed fix B-F: off, every drawn leaf at its bed keeps its box (the locator's search). */
    void setForwardForTests(bool on) { m_forwardAllowed = on; }
    /*! \brief B-F: the drawn leaves the last frame forward-shaded at their bed, increasing. */
    [[nodiscard]] const std::vector<quint32> &forwardLeavesForTests() const
    {
        return m_forwardLeaves;
    }
    /*! \brief Lever B (2026-12-16): on, the near leaves at their bed paint from the visibility
     *         buffer (Stats::visibility); off, by B-F's second rasterization. On by default;
     *         OPENSWMM_BED_VISIBILITY=0 turns it off. */
    void setVisibilityForTests(bool on) { m_visibilityAllowed = on; }
    /*! \brief Windows readiness (2026-12-16): as if the visibility buffer's paint pipeline did not
     *         build on the device: the pass falls back to B-F's paint and frees the buffer. */
    void setVisibilityFailureForTests(bool fail) { m_visibleFailForTests = fail; }
    /*! \brief Rim walls (G-D2b R, 2026-12-16): off, the near leaves at their bed leave their rim
     *         to the old skirt (the mesh pipeline, exact positions). On by default. */
    void setRimWallsForTests(bool on) { m_rimWallsAllowed = on; }
    /*! \brief Long frames (2026-12-19): the texture \p which table went to (null before one
     *         did). For tests. */
    [[nodiscard]] QRhiTexture *locatorTableForTests(LocatorTable which) const;
    /*!
     * \brief S3 (2026-12-12): the results' values of the step (buildMeshValues), read by the
     *        locator's VertexDepth and CellDepth field layers; null, or another cell count's,
     *        draws those layers nothing. A new revision is uploaded over frames (kUploadBudgetBytes
     *        a frame) into back textures and shown once whole; a newer one arriving meanwhile
     *        starts over: the latest step wins.
     */
    void setValues(std::shared_ptr<const MeshValuesSnapshot> values);
    /*! \brief S3: the most bytes of values a frame uploads (kUploadBudgetBytes). For tests. */
    void setUploadBudget(qint64 bytes);
    /*! \brief The cells' colors; null, or another cell count's colors, draws no cell. */
    void setColors(std::shared_ptr<const MeshColorsSnapshot> colors);
    /*! \brief Which cells are highlighted; null, or another cell count's flags, selects nothing. */
    void setSelection(std::shared_ptr<const MeshSelectionSnapshot> selection);
    /*!
     * \brief Phase D: the displays drawn per pixel over the cells, from the bottom up; null, or
     *        another triangle count's, draws none.
     */
    void setFields(std::shared_ptr<const MeshFieldsSnapshot> fields);
    /*!
     * \brief The mesh edges drawn over the cells (P5.5 wires the layer's edge style).
     * \param widthPixels Logical pixels; 0, or a transparent color, draws none.
     */
    void setEdgeStyle(double widthPixels, const QColor &color);
    /*! \brief Owner 2026-12-10 (W): whether the edges fade out as the triangles shrink on the
     *         screen (kEdgeFadePixels; the mesh's default). The subcatchments' decal turns it
     *         off: a slab triangle of a polygon can be thin while its ring edge must not fade. */
    void setEdgeFade(bool fade) { m_edgeFade = fade; }
    [[nodiscard]] double edgeWidth() const { return m_edgeWidth; }
    [[nodiscard]] QColor edgeColor() const { return m_edgeColor; }

    bool prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame) override;
    void record(QRhiCommandBuffer *commands, const FrameContext &frame) override;
    /*! \brief Owner 2026-12-10 (M5): on the ground the cells ask for the decal. */
    [[nodiscard]] bool wantsDecal() const override;
    /*! \brief On the ground; S4 (2026-12-12): at the bed too, when the bed's own depth is drawn
     *         from the locator's tables (Stats::bed) and the locator paints the cells on it. */
    [[nodiscard]] bool drawsDecal() const override { return m_draw && (m_decal || m_bedLocate); }
    /*! \brief Owner 2026-12-10 (W): at the bed the cells are part of the ground the decals paint
     *         onto (the subcatchments on the mesh bed). */
    [[nodiscard]] bool drawsUnderDecal() const override { return m_draw && !m_decal; }
    void recordDecal(QRhiCommandBuffer *commands, const FrameContext &frame) override;
    /*! \brief Owner 2026-12-10 (imagery on the Ground): the cells' depth alone, unbiased. */
    void recordGround(QRhiCommandBuffer *commands, const FrameContext &frame) override;
    /*! \brief Lever B (2026-12-16): at the bed with the visibility buffer, the near leaves'
     *         triangles into the pass's own id and depth target, before the frame's main pass. */
    [[nodiscard]] bool drawsBefore() const override { return m_draw && m_visible; }
    void recordBefore(QRhiCommandBuffer *commands, const FrameContext &frame) override;
    void release() override;

    /*! \brief What the last prepare() found. */
    [[nodiscard]] const Stats &stats() const { return m_stats; }
    /*!
     * \brief Quads memory (2026-12-15): Stats::ownedBytes by part, each read from the buffer or
     *        texture it names; the parts add up to it.
     */
    [[nodiscard]] std::vector<std::pair<const char *, qint64>> ownedBytesByPart() const;

private:
    /*! \brief One chunk's vertices in the shared buffer. */
    struct Range {
        Vec3d anchor; ///< The chunk's anchor (cells and skirt alike).
        quint32 firstVertex = 0;
        quint32 vertices = 0;
    };

    /*! \brief Phase D: one field layer on the GPU. */
    struct FieldGpu {
        std::unique_ptr<QRhiBuffer> block;   ///< mesh_field.frag's Field block.
        std::unique_ptr<QRhiTexture> values; ///< RGBA32F per triangle: its corners, w 1 if set.
        std::unique_ptr<QRhiTexture> colors; ///< RGBA8, three per triangle (Colors; else 1 x 1).
        std::unique_ptr<QRhiShaderResourceBindings> bindings;
        int valueRows = 0; ///< 0: the 1 x 1 placeholder (S3: a layer read from the values).
        int colorRows = 0; ///< 0: the 1 x 1 placeholder.
        /// S3: what the locator's slots 12 and 13 hold for the layer (its own textures for
        /// Corners; the values textures otherwise).
        MeshFieldLayer::Source source = MeshFieldLayer::Source::Corners;
    };

    /*! \brief Scalability S0: the bytes of the vertex buffer and the textures the pass holds. */
    [[nodiscard]] qint64 ownedBytes() const;
    /*! \brief S2: the locator's tables on the GPU, uploaded once per locator revision. */
    bool ensureLocator(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    /*! \brief Long frames Step 2 (2026-12-20): the leaves' texels of \p locator into
     *         m_leafTexels, all but the height bands (ensureLocator writes those). */
    void writeLeaves(const MeshLocatorSnapshot &locator);
    /*! \brief S2: one set of bindings per locator draw (two field layers each). */
    bool ensureLocatorBindings(QRhi *rhi);
    bool ensureLocatorPipeline(QRhi *rhi, const FrameContext &frame);
    /*! \brief Long frames Step 3 (2026-12-20): while the locator fills, the next of what its
     *         first drawn frame makes (the bindings, then each pipeline in the draw's order), one
     *         step a frame. */
    bool warmUp(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame);
    /*! \brief Bed fix B-F: the near leaves' forward paint (mesh_bed_forward.vert,
     *         mesh_locate_forward.frag) with the locator pipeline's state. */
    bool ensureForwardPipeline(QRhi *rhi, const FrameContext &frame);
    /*! \brief Lever B: the visibility buffer's target (the frame's size), its bindings and its
     *         three pipelines; without its shaders or R32UI textures, B-F's paint (said once). */
    bool ensureVisibility(QRhi *rhi, const FrameContext &frame);
    /*! \brief Lever B: its target, bindings and pipelines go (release(), and a failed setup). */
    void releaseVisibility();
    /*! \brief S4: the depth-only pipeline of the bed's own depth (mesh_bed.vert, the locator's
     *         bindings, the frame's own target: color masked off, depth GreaterOrEqual). */
    bool ensureBedPipeline(QRhi *rhi, const FrameContext &frame);
    /*! \brief S4: one instanced draw of the leaves' triangles from the locator's tables: the
     *         bed's depth (recordGround under the mesh-bed Ground, record() elsewhere). */
    void recordBed(QRhiCommandBuffer *commands, const FrameContext &frame);
    /*! \brief S4b: the leaves this frame draws (m_drawnLeaves) and their list on the GPU. */
    bool cullLeaves(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame);
    void writeLocatorUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates,
                              const FrameContext &frame);
    /*! \brief S2: the locator draws this frame: one, plus one per two field layers past two. */
    [[nodiscard]] int locatorDraws() const;
    /*! \brief S4: the Locate block slots: one per locator draw, one more for the bed's depth. */
    [[nodiscard]] int locatorSlots() const;
    /*! \brief S2: the locator set is this mesh's (same cells and triangles, some leaves). */
    [[nodiscard]] bool locatorFitsMesh() const;
    bool ensureGeometry(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    /*! \brief Scalability S1: every texture the mesh needs is within the device's size limit. */
    [[nodiscard]] bool texturesFit(QRhi *rhi) const;
    /*!
     * \brief The per-cell textures (the cells' colors and flags, the edges' colors, widths,
     *        slopes and flags), each from its snapshot's own memory: whole, or (\p fill, Long
     *        frames Step 3: while the locator fills and nothing draws) whole rows within what
     *        the tables left of the budget, m_cellsPending until all are up.
     */
    bool ensureTextures(QRhi *rhi, QRhiResourceUpdateBatch *updates, bool fill = false);
    bool ensureUniforms(QRhi *rhi);
    bool ensureFields(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    /*! \brief S3: the values textures: rows of the pending step within the budget into the back
     *         textures, swapped to the front once whole (then the locator rebinds). */
    bool ensureValues(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    bool ensurePipeline(QRhi *rhi, const FrameContext &frame);
    bool ensureFieldPipeline(QRhi *rhi, const FrameContext &frame);
    bool ensureDecalPipelines(QRhi *rhi, const FrameContext &frame);
    /*! \brief Owner 2026-12-10 (imagery on the Ground): the depth-only pipeline recordGround uses. */
    bool ensureGroundPipeline(QRhi *rhi, const FrameContext &frame);
    void writeUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame);
    /*! \brief The first uniform slot of the ground draw's chunks (unbiased depth). */
    [[nodiscard]] quint32 groundSlot() const
    {
        return quint32(m_ranges.size()) * (m_drawFields ? 2u : 1u);
    }
    /*! \brief Draws \p count chunks from \p firstSlot with the pipeline and viewport set. */
    void drawRanges(QRhiCommandBuffer *commands, QRhiShaderResourceBindings *bindings,
                    quint32 firstSlot, std::size_t count, quint32 instances);
    /*!
     * \brief The draws with \p cells and \p fields: the cells, under fields the fields and then
     *        the edges and the selection, \p instances per triangle, the first \p ranges chunks.
     */
    void drawCells(QRhiCommandBuffer *commands, const FrameContext &frame,
                   QRhiGraphicsPipeline *cells, QRhiGraphicsPipeline *fields, quint32 instances,
                   std::size_t ranges);

    std::shared_ptr<const MeshSnapshot> m_mesh;
    std::shared_ptr<const MeshColorsSnapshot> m_colors;
    std::shared_ptr<const MeshSelectionSnapshot> m_selection;
    std::shared_ptr<const MeshFieldsSnapshot> m_fields;
    std::shared_ptr<const MeshLocatorSnapshot> m_locator; ///< S2: the per-pixel cell locator.
    bool m_culling = true;                                ///< S4b: setCullingForTests.
    std::vector<quint32> m_drawnLeaves;    ///< S4b: the leaves this frame draws, increasing.
    bool m_far = true;                     ///< S4c: setFarForTests.
    std::vector<quint32> m_farLeaves;      ///< S4c: the drawn leaves drawn far, increasing.
    std::vector<quint32> m_backstopLeaves; ///< S4c: the near ones with a backstop grid, increasing.
    bool m_forwardAllowed = true;          ///< B-F: setForwardForTests.
    std::vector<quint32> m_forwardLeaves;  ///< B-F: the drawn leaves forward-shaded, increasing.
    bool m_visibilityAllowed = true;       ///< Lever B: setVisibilityForTests.
    bool m_rimWallsAllowed = true;         ///< Rim walls: setRimWallsForTests.
    /// S4c: the list as last uploaded: every drawn leaf (the top bit set for one meeting a far
    /// one, itself included), then the near ones, the far ones and the near backstops.
    std::vector<quint32> m_leafUpload;
    std::shared_ptr<const MeshLocatorBands> m_bands;      ///< S2: the leaves' ground bands.
    std::shared_ptr<const MeshValuesSnapshot> m_values;   ///< S3: the step's values.
    qint64 m_uploadBudget = kUploadBudgetBytes;           ///< S3: bytes of values a frame.
    bool m_prismOnly = false; ///< S2: SWMMVIS_MESH_GROUND=prism keeps the prism decal.
    double m_edgeWidth = kDefaultEdgeWidth;
    QColor m_edgeColor{0, 0, 0, 90};
    bool m_edgeFade = true; ///< W: the edges fade under kEdgeFadePixels.

    quint64 m_geometryRevision = 0;  ///< Mesh revision whose vertices are on the GPU.
    quint64 m_colorsRevision = 0;    ///< Colors revision on the GPU (0: none).
    quint64 m_selectionRevision = 0; ///< Selection revision on the GPU (0: none).
    quint64 m_fieldsRevision = 0;    ///< Phase D: fields revision on the GPU (0: none).
    quint64 m_oversizeRevision = 0;  ///< Scalability S1: the mesh revision warned about.

    QRhi *m_rhi = nullptr;
    QRhiRenderPassDescriptor *m_descriptor = nullptr;
    std::vector<quint32> m_descriptorFormat;
    int m_sampleCount = 0;

    std::unique_ptr<QRhiBuffer> m_vertices;
    std::unique_ptr<QRhiBuffer> m_uniforms;
    std::unique_ptr<QRhiTexture> m_colorTexture;     ///< RGBA8, kCellTextureWidth wide.
    std::unique_ptr<QRhiTexture> m_flagTexture;      ///< R8, kCellTextureWidth wide.
    std::unique_ptr<QRhiTexture> m_edgeColorTexture; ///< C6b: RGBA8 per edge, 2,048 wide.
    std::unique_ptr<QRhiTexture> m_edgeWidthTexture; ///< C6b: R32F per edge, 2,048 wide.
    std::unique_ptr<QRhiTexture> m_edgeFlagTexture;  ///< Owner 2026-12-10: R8 per edge, selected.
    std::unique_ptr<QRhiSampler> m_sampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_fieldPipeline; ///< Phase D: mesh_field.frag.
    /// Owner 2026-12-10 (imagery on the Ground): the cells' depth alone (mesh_cells.frag, no
    /// color written), under the imagery decal.
    std::unique_ptr<QRhiGraphicsPipeline> m_groundPipeline;
    std::vector<FieldGpu> m_fieldGpu;                      ///< Phase D: per field layer.
    /// Owner 2026-12-10 (M5): the decal: the corners of each display triangle (RGBA32F, three
    /// texels per triangle, anchor-relative; 1 x 1 off the ground), a 1 x 1 stand-in for the
    /// terrain's depth off the ground, the pipelines against the decal target.
    std::unique_ptr<QRhiTexture> m_cornerTexture;
    std::unique_ptr<QRhiTexture> m_depthPlaceholder;
    std::unique_ptr<QRhiGraphicsPipeline> m_decalPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_decalFieldPipeline;
    QRhiRenderPassDescriptor *m_decalDescriptor = nullptr;
    std::vector<quint32> m_decalDescriptorFormat;
    QRhiTexture *m_boundDepth = nullptr; ///< M5: the terrain depth the bindings hold (or null).
    QRhiTexture *m_locateDepth = nullptr; ///< S4: the ground depth the locator reads (or null).
    quint64 m_cornerRevision = 0;        ///< M5: the mesh revision the corners were written for.
    int m_cornerRows = 0;                ///< M5: rows of m_cornerTexture (0: the placeholder).
    float m_longestEdge = 0.0f;          ///< M5: of the display triangles, anchor-relative.
    bool m_decal = false;                ///< M5: this frame the cells draw as the decal.
    /// Scalability S2: the locator's tables (Slice D: two leaf vertex entries per RGBA32F texel;
    /// one RGBA32UI texel per record; RG32UI bins; two leaf-local candidates per R32UI texel;
    /// R32UI leafTables; 16 RGBA32F texels per leaf), its uniform slots (one Locate block per
    /// draw), its bindings per draw and its pipeline; placeholders for the field slots a draw
    /// leaves empty.
    bool m_locate = false;             ///< S2: this frame the decal is the locator's.
    /// S4 (2026-12-12): this frame the cells' bed is drawn from the locator's tables (a bare
    /// geometry owning its depth, MeshSnapshot::ownDepth) and the locator paints them.
    bool m_bedLocate = false;
    qint64 m_locatorRecords = 0;       ///< S4: the locator's records (its leaves' triangles).
    quint64 m_locatorRevision = 0;     ///< S2: the locator revision whose tables are uploaded.
    /// Long frames Step 2 (2026-12-20): the locator revision whose tables are going up (0: none),
    /// the table going up (6: all up), its next row, and the bands its leaves were written with.
    quint64 m_locatorFilling = 0;
    int m_locatorFillTable = 0;
    int m_locatorFillRow = 0;
    quint64 m_locatorFillBands = 0;
    qint64 m_locatorBytes = 0;         ///< S2: the tables' bytes.
    quint64 m_bandsRevision = 0;       ///< S2: the bands revision the leaves hold (0: their own).
    std::vector<float> m_leafTexels;   ///< S2: the leaves' texels as uploaded.
    quint64 m_locatorBindingsMade = 0; ///< S2: m_bindingsMade the locator bindings follow.
    quint64 m_fieldObjectsMade = 0;    ///< S2: counts the field textures' and blocks' remakes.
    quint64 m_locatorFieldObjects = 0; ///< S2: m_fieldObjectsMade the locator bindings hold.
    int m_locatorBoundLayers = -1;     ///< S2: the field layers the locator bindings hold.
    QRhiTexture *m_locatorBoundDepth = nullptr; ///< S2: the depth they hold.
    std::unique_ptr<QRhiTexture> m_locatorVertices;
    std::unique_ptr<QRhiTexture> m_locatorTriangles;
    std::unique_ptr<QRhiTexture> m_locatorBins;
    std::unique_ptr<QRhiTexture> m_locatorCandidates;
    std::unique_ptr<QRhiTexture> m_locatorLeaves;
    std::unique_ptr<QRhiTexture> m_locatorTables; ///< Slice D: MeshLocatorSnapshot::leafTables.
    /// S4b: the drawn leaves' indices, one per instance of the leaves' draws (a Dynamic vertex
    /// buffer: a leaf index per instance needs no sampler and no first instance).
    std::unique_ptr<QRhiBuffer> m_leafList;
    qint64 m_drawnRecords = 0; ///< S4b: the drawn leaves' triangles.
    /// S3: the values on the GPU, kCellTextureWidth wide. The cells: one R32F word per cell, the
    /// sign bit set where the cell is hidden, the magnitude its depth (at least 0) or +infinity
    /// for none (never a NaN: Metal's fast math may fold isnan; the shader reads the bits). The
    /// vertices: one R32F depth per vertex (a NaN where the surface has none). The front pair is
    /// what the locator binds (null until a step is whole); the back pair takes the pending
    /// step's rows.
    std::unique_ptr<QRhiTexture> m_cellValues;
    std::unique_ptr<QRhiTexture> m_vertexDepth;
    std::unique_ptr<QRhiTexture> m_cellValuesBack;
    std::unique_ptr<QRhiTexture> m_vertexDepthBack;
    quint64 m_valuesRevision = 0;  ///< S3: the values revision the front pair holds (0: none).
    quint64 m_valuesUploading = 0; ///< S3: the revision going into the back pair (0: none).
    int m_valuesCursor = 0;   ///< S3: rows of it uploaded so far (cells' rows, then vertices').
    qint64 m_valuesBytes = 0; ///< S3: the four textures' bytes.
    std::unique_ptr<QRhiTexture> m_fieldValuePlaceholder; ///< S2: RGBA32F 1 x 1.
    std::unique_ptr<QRhiTexture> m_fieldColorPlaceholder; ///< S2: RGBA8 1 x 1.
    std::unique_ptr<QRhiBuffer> m_fieldBlockPlaceholder;  ///< S2: an empty Field block.
    std::unique_ptr<QRhiBuffer> m_locatorUniforms;
    quint32 m_locatorUniformStride = 0;
    quint32 m_locatorUniformSlots = 0;
    std::vector<std::unique_ptr<QRhiShaderResourceBindings>> m_locatorBindings;
    /// Metal sampler binding (2026-12-19): the bed's depth and id draws' bindings, the vertex
    /// stage's alone (0, 3, 4, 6, 18). Their fragment shaders use no resources, and for a stage
    /// without a binding map Qt's Metal and Direct3D 11 backends bind each resource in the slot of
    /// its binding number: the locator bindings put samplers in slots up to 18, past both APIs' 16.
    std::unique_ptr<QRhiShaderResourceBindings> m_bedBindings;
    /// S4c: the far grids' draw's own copy of m_bedBindings. Under the same bindings with a
    /// dynamic offset, QRhi 6.11 (Metal, D3D11) takes a pipeline change for an offset change and
    /// keeps the last pipeline's texture slots, which mesh_bed_far.vert's differ from
    /// mesh_bed.vert's; other bindings make it bind them anew.
    std::unique_ptr<QRhiShaderResourceBindings> m_bedFarBindings;
    /// Bed fix B-F: the forward paint's own copies of the locator bindings, one per draw (the
    /// far grids' reason above: it alternates with the locator's pipeline).
    std::vector<std::unique_ptr<QRhiShaderResourceBindings>> m_forwardBindings;
    /// B-F: mesh_bed_forward.vert + mesh_locate_forward.frag, the locator pipeline's state.
    std::unique_ptr<QRhiGraphicsPipeline> m_forwardPipeline;
    bool m_forward = false;      ///< B-F: this frame forward-shades its near leaves at the bed.
    quint32 m_boxedFirst = 0;    ///< B-F: where the list's fifth run (the boxed leaves) starts.
    quint32 m_boxedCount = 0;    ///< B-F: the fifth run's length.
    quint32 m_forwardCount = 0;  ///< B-F: the forward leaves: the near ones, the second run.
    qint64 m_forwardRecords = 0; ///< B-F: the forward leaves' triangles.
    /// Rim walls (G-D2b R, 2026-12-16): this frame the near leaves at their bed draw their rim
    /// walls (mesh_bed.vert; B-F's or Lever B's paint, a wall's id 0x80000000 | leaf << 12 |
    /// wall) and the old skirt does not draw. The near leaves with walls follow the near run in
    /// the list (the wall bit set), drawn after the near run, six vertices a wall.
    bool m_walls = false;
    quint32 m_wallCount = 0; ///< Rim walls: the near leaves with walls drawn.
    qint64 m_drawnWalls = 0; ///< Rim walls: their walls.
    quint32 m_maxWalls = 0;  ///< Rim walls: the most walls one of them has.
    /// Lever B (2026-12-16): the visibility buffer. At the bed (B-F's leaf lists) the near
    /// leaves' triangles are drawn once, before the frame's main pass, into the pass's own target
    /// (an R32UI id, leaf * kLeafTriangles + slot + 1, 0 none, and its D32F depth; recordBefore);
    /// recordBed writes that depth into the frame's with one full-screen draw (depth_copy.frag,
    /// GreaterOrEqual), and recordDecal paints each pixel from its triangle with another
    /// (mesh_locate_visible.frag); the far leaves keep their boxes.
    bool m_visible = false;            ///< Lever B: this frame paints the near leaves so.
    bool m_visibleUnsupported = false; ///< Lever B: no shaders or textures for it (said once).
    bool m_visibleFailForTests = false; ///< Windows readiness: setVisibilityFailureForTests.
    std::unique_ptr<QRhiTexture> m_visibleIds;   ///< Lever B: R32UI, the frame's size.
    std::unique_ptr<QRhiTexture> m_visibleDepth; ///< Lever B: its D32F depth.
    std::unique_ptr<QRhiTextureRenderTarget> m_visibleTarget;
    std::unique_ptr<QRhiRenderPassDescriptor> m_visibleDescriptor;
    /// Lever B: mesh_bed_visible.vert/.frag into the own target (the locator's first bindings).
    std::unique_ptr<QRhiGraphicsPipeline> m_visibleIdPipeline;
    /// Lever B: depth_copy.vert/.frag into the frame's target, the own depth at slot 0.
    std::unique_ptr<QRhiShaderResourceBindings> m_visibleDepthBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_visibleDepthPipeline;
    QRhiRenderPassDescriptor *m_visibleDepthDescriptor = nullptr;
    std::vector<quint32> m_visibleDepthFormat;
    /// Metal sampler binding (2026-12-19): each locator draw's bindings with the fragment stage
    /// alone, the paint's below: its vertex shader (depth_copy.vert) uses no resources, so the
    /// locator's vertex-visible ones would take the slots of their binding numbers there
    /// (m_bedBindings says why).
    std::vector<std::vector<QRhiShaderResourceBinding>> m_visibleLists;
    /// Lever B: the paint's bindings, one per locator draw (m_visibleLists' with the ids at 19),
    /// and its pipeline (depth_copy.vert, mesh_locate_visible.frag).
    std::vector<std::unique_ptr<QRhiShaderResourceBindings>> m_visibleBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_visiblePipeline;
    quint64 m_locatorBindingsUpdates = 0; ///< Lever B: counts the locator bindings' changes.
    quint64 m_visibleBindingsSeen = 0;    ///< Lever B: the count the paint's bindings follow.
    std::unique_ptr<QRhiGraphicsPipeline> m_locatorPipeline;
    QRhiRenderPassDescriptor *m_locatorDescriptor = nullptr;
    std::vector<quint32> m_locatorDescriptorFormat;
    int m_locatorSampleCount = 0;
    bool m_locatorGround = false; ///< 4K quads fps: the pipeline was built for the ground.
    /// Step F (2026-12-17): the locator's paint pipelines were built to take each pixel once
    /// (the decal target's stencil, FrameContext::decalStencil).
    bool m_decalStencil = false;
    int m_locatorShader = 0;      ///< Stats::locatorShader of the pipeline built.
    std::unique_ptr<QRhiGraphicsPipeline> m_bedPipeline; ///< S4: mesh_bed.vert, the frame's target.
    std::unique_ptr<QRhiGraphicsPipeline> m_bedFarPipeline; ///< S4c: mesh_bed_far.vert, likewise.
    QRhiRenderPassDescriptor *m_bedDescriptor = nullptr;
    std::vector<quint32> m_bedDescriptorFormat;
    int m_bedSampleCount = 0;
    int m_textureRows = 0;
    int m_textureCells = 0;
    int m_edgeTextureRows = 0;  ///< C6b: rows of the edge textures.
    int m_edgeTextureEdges = 0; ///< C6b: the edges they were sized for.
    bool m_perEdge = false;     ///< C6b: the uploaded colors carry per-edge strokes.
    /// S5e E3'(b): the uploaded colors' slope rule (on: the shaders draw it), and whether the
    /// width texture holds m_mesh's edge slopes (the rule reads them there).
    MeshColorsSnapshot::SlopeStrokes m_slopeRule;
    bool m_slopesUp = false;
    bool m_edgesSelected = false; ///< Owner 2026-12-10: the uploaded selection flags edges.
    bool m_ringed = false;        ///< Owner 2026-12-12: the uploaded edge flags carry ring codes.
    /// Scalability S1: what the flag textures hold (empty: nothing written yet), so a selection
    /// change writes only the rows it changed.
    std::vector<quint8> m_uploadedFlags;
    std::vector<quint8> m_uploadedEdgeFlags;
    /// Long frames Step 3 (2026-12-20): the colors texture holds m_colorsRevision's colors; the
    /// per-cell textures' fill (ensureTextures): rows still to go, its cursor (the piece, then
    /// its row), what it writes (another: it starts over), the per-cell textures made so far (a
    /// new one starts it over), and the flags it wrote (m_uploadedFlags once all are up).
    bool m_colorsUp = false;
    bool m_cellsPending = false;
    int m_cellFillPiece = 0;
    int m_cellFillRow = 0;
    std::array<quint64, 4> m_cellFillKey{};
    quint64 m_cellTexturesMade = 0;
    std::vector<quint8> m_fillFlags;
    std::vector<quint8> m_fillEdgeFlags;
    quint32 m_uniformStride = 0;
    quint32 m_uniformSlots = 0;
    bool m_bindingsChanged = false;
    quint64 m_bindingsMade = 0;  ///< Counts m_bindings' remakes (the field bindings follow).
    quint64 m_fieldBindings = 0; ///< Phase D: the remake the field bindings were made with.

    std::vector<Range> m_ranges;
    std::size_t m_cellRanges = 0;  ///< Phase D: the ranges of the cells (the skirt's follow).
    /*! \brief Rim walls: whether the first \p ranges of m_ranges hold any of the skirt's. */
    [[nodiscard]] bool skirtIn(std::size_t ranges) const;
    quint32 m_vertexCount = 0;     ///< Cells and skirt.
    quint32 m_cellVertexCount = 0; ///< The cells alone (P5.3).
    bool m_draw = false;           ///< prepare() left something to record.
    bool m_drawFields = false;     ///< Phase D: fields fit the mesh and draw over it.
    Stats m_stats;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_MESHPASS_H
