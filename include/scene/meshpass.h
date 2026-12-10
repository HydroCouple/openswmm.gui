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
 *            does it cut the cells between their corners.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_MESHPASS_H
#define OPENSWMMVIS_SCENE_MESHPASS_H

#include "scene/meshsnapshot.h"
#include "scene/scenepass.h"

#include <QColor>
#include <QtGlobal>

#include <memory>
#include <vector>

class QRhi;
class QRhiBuffer;
class QRhiCommandBuffer;
class QRhiGraphicsPipeline;
class QRhiRenderPassDescriptor;
class QRhiResourceUpdateBatch;
class QRhiSampler;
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
    static constexpr double kDefaultEdgeWidth = 1.0;   ///< Logical pixels.
    static constexpr double kSelectionEdgeWidth = 2.0; ///< The 2D highlight outline, logical px.
    /// Owner 2026-12-10: 2D's edge highlight stroke (SWMM2DMeshQSGRenderer's kSelEdgeHW), in
    /// logical px; mesh_cells.frag draws it in kSelectedEdge.
    static constexpr double kSelectedEdgeWidth = 3.2;
    static constexpr double kEdgeFadePixels = 6.0; ///< Edges fade out as cells shrink below this.
    static constexpr int kMaxFieldLevels = 256; ///< Phase D: mesh_field.frag's levels and colors.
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
        bool uploadedGeometry = false;  ///< The mesh's vertex buffer was (re)made this frame.
        bool uploadedColors = false;    ///< The colors texture was written this frame.
        bool uploadedSelection = false; ///< The flags texture was written this frame.
        bool uploadedEdges = false;     ///< C6b: the edge stroke textures were written.
        int styledEdges = 0; ///< C6b: edges drawn with their own stroke (0: the uniform one).
        int fieldLayers = 0; ///< Phase D: field layers drawn over the cells.
        bool uploadedFields = false; ///< Phase D: their textures and blocks were written.
        bool decal = false;          ///< Owner 2026-12-10 (M5): the cells drew as the ground decal.
    };

    MeshPass();
    ~MeshPass() override;
    MeshPass(const MeshPass &) = delete;
    MeshPass &operator=(const MeshPass &) = delete;

    /*! \brief What to draw; null draws nothing. */
    void setMesh(std::shared_ptr<const MeshSnapshot> mesh);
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
    [[nodiscard]] double edgeWidth() const { return m_edgeWidth; }
    [[nodiscard]] QColor edgeColor() const { return m_edgeColor; }

    bool prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame) override;
    void record(QRhiCommandBuffer *commands, const FrameContext &frame) override;
    /*! \brief Owner 2026-12-10 (M5): on the ground the cells ask for the decal. */
    [[nodiscard]] bool wantsDecal() const override;
    [[nodiscard]] bool drawsDecal() const override { return m_draw && m_decal; }
    void recordDecal(QRhiCommandBuffer *commands, const FrameContext &frame) override;
    void release() override;

    /*! \brief What the last prepare() found. */
    [[nodiscard]] const Stats &stats() const { return m_stats; }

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
        int valueRows = 0;
        int colorRows = 0; ///< 0: the 1 x 1 placeholder.
    };

    bool ensureGeometry(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    bool ensureTextures(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    bool ensureUniforms(QRhi *rhi);
    bool ensureFields(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    bool ensurePipeline(QRhi *rhi, const FrameContext &frame);
    bool ensureFieldPipeline(QRhi *rhi, const FrameContext &frame);
    bool ensureDecalPipelines(QRhi *rhi, const FrameContext &frame);
    void writeUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame);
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
    double m_edgeWidth = kDefaultEdgeWidth;
    QColor m_edgeColor{0, 0, 0, 90};

    quint64 m_geometryRevision = 0;  ///< Mesh revision whose vertices are on the GPU.
    quint64 m_colorsRevision = 0;    ///< Colors revision on the GPU (0: none).
    quint64 m_selectionRevision = 0; ///< Selection revision on the GPU (0: none).
    quint64 m_fieldsRevision = 0;    ///< Phase D: fields revision on the GPU (0: none).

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
    quint64 m_cornerRevision = 0;        ///< M5: the mesh revision the corners were written for.
    int m_cornerRows = 0;                ///< M5: rows of m_cornerTexture (0: the placeholder).
    float m_longestEdge = 0.0f;          ///< M5: of the display triangles, anchor-relative.
    bool m_decal = false;                ///< M5: this frame the cells draw as the decal.
    int m_textureRows = 0;
    int m_textureCells = 0;
    int m_edgeTextureRows = 0;  ///< C6b: rows of the edge textures.
    int m_edgeTextureEdges = 0; ///< C6b: the edges they were sized for.
    bool m_perEdge = false;     ///< C6b: the uploaded colors carry per-edge strokes.
    bool m_edgesSelected = false; ///< Owner 2026-12-10: the uploaded selection flags edges.
    quint32 m_uniformStride = 0;
    quint32 m_uniformSlots = 0;
    bool m_bindingsChanged = false;
    quint64 m_bindingsMade = 0;  ///< Counts m_bindings' remakes (the field bindings follow).
    quint64 m_fieldBindings = 0; ///< Phase D: the remake the field bindings were made with.

    std::vector<Range> m_ranges;
    std::size_t m_cellRanges = 0;  ///< Phase D: the ranges of the cells (the skirt's follow).
    quint32 m_vertexCount = 0;     ///< Cells and skirt.
    quint32 m_cellVertexCount = 0; ///< The cells alone (P5.3).
    bool m_draw = false;           ///< prepare() left something to record.
    bool m_drawFields = false;     ///< Phase D: fields fit the mesh and draw over it.
    Stats m_stats;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_MESHPASS_H
