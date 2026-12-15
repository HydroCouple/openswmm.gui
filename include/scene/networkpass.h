/**
 * @file      networkpass.h
 * @brief     Draws the model's network on the globe: subcatchment outlines, links and node glyphs,
 *            with the selection on top.
 * @details   Plan section 4.3, passes 6 (Network) and 9 (Selection), display only (P4a). Lines are
 *            screen-space quads of their width in logical pixels with round caps at the
 *            polyline's vertices; nodes are quads with the glyph's shape as a distance field. Both
 *            are instanced from the NetworkSnapshot and blend premultiplied without writing depth.
 *            Plan D14: on top of the surface without a terrain; with one (an elevated snapshot)
 *            depth-tested against the tiles, what they hide drawn first at the ghost alpha (D9),
 *            glyphs and outlines on the terrain moved toward the eye by a slope-scaled bias (P4
 *            sub-plan R5, R6). The geometry uploads when the network's revision changes; each
 *            instance's flags (selected, and P4.6a's result colors) when the selection's or the
 *            result colors' does, so a time step uploads colors only. P4.6c: links' flow-direction
 *            arrowheads draw over the links, under their selection (the 2D order). P4.7 (R19):
 *            lines get their contrast casing from a pass of their own under all of their paint, so
 *            a piece's casing never crosses the next piece at a joint; glyphs and arrowheads, one
 *            instance each, draw theirs under themselves.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_NETWORKPASS_H
#define OPENSWMMVIS_SCENE_NETWORKPASS_H

#include "scene/networksnapshot.h"
#include "scene/scenepass.h"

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
class QRhiTextureRenderTarget;

namespace openswmmvis::scene
{

/*!
 * \class NetworkPass
 * \brief The network's QRhi pass. Created and used on the render thread; the snapshots are set
 *        while the GUI thread is held (GlobeSceneItem's synchronize).
 */
class NetworkPass : public ScenePass
{
public:
    static constexpr float kCasingWidth = 1.0f;  ///< Selection casing, logical pixels.
    /// R19: every unselected line, glyph and arrowhead wears a casing this wide (logical pixels)
    /// in the contrast color of its own paint (OpenSWMM::Render::selectionCasingColor's rule) at
    /// kContrastCasingAlpha of the paint's alpha, so it reads on any ground.
    static constexpr float kContrastCasingWidth = 1.0f;
    static constexpr float kContrastCasingAlpha = 0.75f;
    static constexpr double kDepthBias = 1.0e-4; ///< Of the depth, toward the eye.
    static constexpr double kMaxTanTilt = 8.0; ///< R6: the slope bias stops growing past this.
    /// R33: device pixels the screen cannot show a node's body or stem under, nor an arrowhead's
    /// link shorter than its head by.
    static constexpr double kScreenLodPixels = 1.0;

    /*!
     * \struct Stats
     * \brief What the last prepare() found, for tests.
     */
    struct Stats {
        int chunks = 0;                ///< Anchors drawn.
        int segments = 0;              ///< Line instances.
        int markers = 0;               ///< Marker instances.
        int selected = 0;              ///< Instances of selected features.
        bool uploadedGeometry = false; ///< The network's buffers were (re)made this frame.
        bool uploadedFlags = false;    ///< The selection flags were uploaded this frame.
        int resultColored = 0;         ///< Instances drawn in a result color (P4.6a).
        int arrows = 0;                ///< Flow-direction arrowheads (P4.6c).
        bool solid = false;  ///< P4.8: the links and node bodies were drawn as solids in the layer.
        int fills = 0;       ///< Pipe fullness: water pieces drawn in the tubes.
        int hglSegments = 0; ///< Pipe fullness: grade line pieces.
        int walled = 0;      ///< Pipe fullness: link pieces drawn see-through.
        // C3: per-feature geometry from the results (sizes, shapes, widths, dashes).
        int resultSized = 0;   ///< Glyphs drawn at a result size or shape.
        int resultWidened = 0; ///< Link pieces drawn at a result width or dash.
        // R32: what the view saw of the chunks.
        int culled = 0;        ///< Chunks left out: beyond the horizon or outside the frustum.
        int segmentsDrawn = 0; ///< Line instances in the chunks drawn.
        int markersDrawn = 0;  ///< Marker instances in the chunks drawn.
        int arrowsDrawn = 0;   ///< Arrowheads in the chunks drawn.
        int prismTriangles = 0; ///< T3b: storage prisms' triangles drawn in the layer.
    };

    NetworkPass();
    ~NetworkPass() override;
    NetworkPass(const NetworkPass &) = delete;
    NetworkPass &operator=(const NetworkPass &) = delete;

    /*! \brief What to draw; null draws nothing. */
    void setNetwork(std::shared_ptr<const NetworkSnapshot> network);
    /*! \brief What is selected; null or another network's selection selects nothing. */
    void setSelection(std::shared_ptr<const SelectionSnapshot> selection);
    /*! \brief The results' colors (P4.6a); null or another network's colors keep the snapshot's. */
    void setResultColors(std::shared_ptr<const ResultColorsSnapshot> colors);
    /*!
     * \brief How full the tubes are (owner 2026-12-09): the water in them, their walls
     *        see-through and the grade line over the crowns; null or another network's: none.
     */
    void setFullness(std::shared_ptr<const PipeFullnessSnapshot> fullness);
    /*!
     * \brief R32: whether chunks outside the frustum are left out (on by default; tests and the
     *        scale measurement turn it off to compare). Chunks beyond the horizon always are.
     */
    void setCulling(bool on) { m_culling = on; }
    /*!
     * \brief R33: whether what the screen cannot show is left out (on by default): arrowheads on
     *        links shorter on the screen than the head, and unselected node bodies and stems
     *        under a device pixel whole. Tests turn it off to compare.
     */
    void setScreenLod(bool on) { m_screenLod = on; }

    bool prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame) override;
    /*! \brief P4.8 (R27): the elevated links and node bodies go into the pass's own layer first. */
    [[nodiscard]] bool drawsBefore() const override { return m_draw && m_solid; }
    void recordBefore(QRhiCommandBuffer *commands, const FrameContext &frame) override;
    void record(QRhiCommandBuffer *commands, const FrameContext &frame) override;
    void release() override;

    /*! \brief What the last prepare() found. */
    [[nodiscard]] const Stats &stats() const { return m_stats; }

private:
    /*! \brief The instances of one chunk in the shared buffers. */
    struct Range {
        quint32 firstSegment = 0;
        quint32 outlines = 0; ///< Leading segments that are subcatchment outlines.
        quint32 segments = 0;
        quint32 firstMarker = 0;
        quint32 markers = 0;
        quint32 firstArrow = 0;
        quint32 arrows = 0;
        quint32 firstPrism = 0;    ///< T3b: the chunk's first prism vertex.
        quint32 prisms = 0;        ///< T3b: its prism vertices, three a triangle.
        NetworkChunkBounds bounds; ///< R32: what the chunk can cover.
    };

    /*! \brief A network chunk's water and grade line pieces in their buffers. */
    struct FullnessRange {
        std::size_t chunk = 0; ///< The network chunk (its anchor and uniform slots).
        quint32 firstFill = 0;
        quint32 fills = 0;
        quint32 firstHgl = 0;
        quint32 hgls = 0;
    };

    /*! \brief How a pipeline meets the tiles' depth (D14). */
    enum DepthMode { OnTop = 0, Visible = 1, Ghost = 2, DepthModes = 3 };

    bool ensurePipelines(QRhi *rhi, const FrameContext &frame);
    bool ensureGeometry(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    bool ensureUniforms(QRhi *rhi, quint32 needed);
    /*! \brief Uploads each instance's selected flag and result colors when either changed. */
    void writeFlags(QRhiResourceUpdateBatch *updates);
    void writeUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame);
    /*! \brief \p casingPass: R19's contrast casings of the unselected lines, not their paint. */
    void drawLines(QRhiCommandBuffer *commands, bool selectionPass, bool outlines, bool ghost,
                   bool casingPass = false);
    void drawMarkers(QRhiCommandBuffer *commands, bool selectionPass, bool ghost);
    void drawArrows(QRhiCommandBuffer *commands, bool ghost);
    /*! \brief Pipe fullness: uploads the water and grade line pieces when the snapshot changed. */
    bool ensureFullness(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    void drawHgl(QRhiCommandBuffer *commands, bool ghost);
    /*!
     * \brief P4.8 (R27): the layer's color and depth targets at the frame's size, the solid
     *        pipeline that draws into them and the pipelines that put the layer over the scene.
     * \return False where the device cannot (no sampled 32-bit float depth): the links are then
     *         drawn as lines in the scene's pass.
     */
    bool ensureLayer(QRhi *rhi, const FrameContext &frame);
    void writeLayerUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame);

    std::shared_ptr<const NetworkSnapshot> m_network;
    std::shared_ptr<const SelectionSnapshot> m_selection;
    std::shared_ptr<const ResultColorsSnapshot> m_resultColors;
    std::shared_ptr<const PipeFullnessSnapshot> m_fullness;
    quint64 m_geometryRevision = 0; ///< Network revision whose instances are on the GPU.
    quint64 m_flagsRevision = 0;    ///< Selection revision whose flags are on the GPU.
    quint64 m_colorsRevision = 0;   ///< Result colors revision on the GPU (0: none).
    quint64 m_flagsNetwork = 0;     ///< Network revision those flags were written for.
    quint64 m_wallsRevision = 0;    ///< Fullness revision whose walls the flags hold (0: none).
    quint64 m_fullnessRevision = 0; ///< Fullness revision whose pieces are on the GPU (0: none).

    QRhi *m_rhi = nullptr;
    QRhiRenderPassDescriptor *m_descriptor = nullptr;
    std::vector<quint32> m_descriptorFormat;
    int m_sampleCount = 0;

    std::unique_ptr<QRhiBuffer> m_segments;
    std::unique_ptr<QRhiBuffer> m_markers;
    std::unique_ptr<QRhiBuffer> m_arrows;
    std::unique_ptr<QRhiBuffer> m_segmentFlags;
    std::unique_ptr<QRhiBuffer> m_markerFlags;
    std::unique_ptr<QRhiBuffer> m_uniforms;
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_linePipelines[DepthModes];   ///< By DepthMode.
    std::unique_ptr<QRhiGraphicsPipeline> m_markerPipelines[DepthModes]; ///< By DepthMode.
    std::unique_ptr<QRhiGraphicsPipeline> m_arrowPipelines[DepthModes];  ///< By DepthMode.
    quint32 m_uniformStride = 0;
    quint32 m_uniformSlots = 0;

    // P4.8 (R26, R27): the layer the elevated links and node bodies are drawn into as solids.
    std::unique_ptr<QRhiTexture> m_layerColor;
    std::unique_ptr<QRhiTexture> m_layerDepth;
    std::unique_ptr<QRhiTextureRenderTarget> m_layerTarget;
    std::unique_ptr<QRhiRenderPassDescriptor> m_layerDescriptor;
    std::unique_ptr<QRhiSampler> m_layerSampler;
    std::unique_ptr<QRhiBuffer> m_solidUniforms; ///< One Solid block per chunk.
    std::unique_ptr<QRhiShaderResourceBindings> m_solidBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_solidPipeline;
    // Pipe fullness: the water, and the see-through walls' depth and color passes.
    std::unique_ptr<QRhiGraphicsPipeline> m_fillPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_shellDepthPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_shellPipeline;
    std::unique_ptr<QRhiBuffer> m_fills;    ///< PipeFillPiece instances.
    std::unique_ptr<QRhiBuffer> m_hgl;      ///< The grade line's NetworkSegment instances.
    std::unique_ptr<QRhiBuffer> m_hglFlags; ///< Zero flags beside them.
    // T3b: the storage units' prisms, solids in the layer, with their selected flags and colors.
    std::unique_ptr<QRhiGraphicsPipeline> m_prismPipeline;
    std::unique_ptr<QRhiBuffer> m_prisms;     ///< NetworkPrismVertex vertices.
    std::unique_ptr<QRhiBuffer> m_prismFlags; ///< One per vertex: selected, result color.
    quint32 m_prismCount = 0;                 ///< Prism vertices.
    bool m_prismUnsupported = false; ///< network_prism.* did not load: no prisms, the rest drawn.
    quint32 m_fillCapacity = 0;
    quint32 m_hglCapacity = 0;
    bool m_fillUnsupported = false; ///< network_fill.* did not load: no water, the rest drawn.
    std::unique_ptr<QRhiBuffer> m_layerUniforms; ///< network_layer.frag's block: whole, ghosted.
    std::unique_ptr<QRhiShaderResourceBindings> m_layerBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_layerPipelines[DepthModes]; ///< By DepthMode.
    quint32 m_solidStride = 0;
    quint32 m_solidSlots = 0;
    quint32 m_layerStride = 0;
    bool m_layerUnsupported = false; ///< This device cannot: do not try again.
    bool m_solid = false;            ///< This frame's links and bodies are solids in the layer.

    std::vector<Range> m_ranges;
    std::vector<FullnessRange> m_fullnessRanges;
    quint32 m_fillCount = 0;
    quint32 m_hglCount = 0;
    int m_walledCount = 0;
    /// Per chunk this frame: left out, beyond the horizon or (R32) outside the frustum.
    std::vector<char> m_chunkCulled;
    bool m_culling = true;       ///< R32: chunks outside the frustum are left out.
    bool m_screenLod = true;     ///< R33: what the screen cannot show is left out.
    float m_resultPixels = 0.0f; ///< R32: the most a result size or width reaches, logical px.
    quint32 m_segmentCount = 0;
    quint32 m_markerCount = 0;
    quint32 m_arrowCount = 0;
    int m_selectedCount = 0;
    int m_resultColoredCount = 0; ///< Instances with a result color.
    int m_resultSizedCount = 0;   ///< C3: glyphs with a result size or shape.
    int m_resultWidenedCount = 0; ///< C3: link pieces with a result width or dash.
    bool m_draw = false;          ///< prepare() left something to record.
    bool m_onTop = true; ///< The snapshot prepare() uploaded draws on top (R17), not depth-tested.
    /// R5; owner 2026-12-12: what the ground hides draws at 1 - the ground's opacity
    /// (FrameInput::opacity), set by prepare(); at 0 the ghost draws are skipped.
    float m_ghostAlpha = 0.6f;
    Stats m_stats;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_NETWORKPASS_H
