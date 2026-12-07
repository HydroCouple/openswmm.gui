/**
 * @file      networkpass.h
 * @brief     Draws the model's network on the globe: subcatchment outlines, links and node glyphs,
 *            with the selection on top.
 * @details   Plan section 4.3, passes 6 (Network) and 9 (Selection), display only (P4a). Lines are
 *            screen-space quads of their width in logical pixels with round caps at the
 *            polyline's vertices; nodes are quads with the glyph's shape as a distance field. Both
 *            are instanced from the NetworkSnapshot, test depth against the tiles without writing
 *            it, and blend premultiplied. The geometry uploads when the network's revision
 *            changes, the selection flags when the selection's does.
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
class QRhiShaderResourceBindings;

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
    static constexpr double kDepthBias = 1.0e-4; ///< Of the depth, toward the eye.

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
    };

    NetworkPass();
    ~NetworkPass() override;
    NetworkPass(const NetworkPass &) = delete;
    NetworkPass &operator=(const NetworkPass &) = delete;

    /*! \brief What to draw; null draws nothing. */
    void setNetwork(std::shared_ptr<const NetworkSnapshot> network);
    /*! \brief What is selected; null or another network's selection selects nothing. */
    void setSelection(std::shared_ptr<const SelectionSnapshot> selection);

    bool prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame) override;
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
    };

    bool ensurePipelines(QRhi *rhi, const FrameContext &frame);
    bool ensureGeometry(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    bool ensureUniforms(QRhi *rhi, quint32 needed);
    void writeFlags(QRhiResourceUpdateBatch *updates);
    void writeUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame);
    void drawLines(QRhiCommandBuffer *commands, bool selectionPass, bool outlines);
    void drawMarkers(QRhiCommandBuffer *commands, bool selectionPass);

    std::shared_ptr<const NetworkSnapshot> m_network;
    std::shared_ptr<const SelectionSnapshot> m_selection;
    quint64 m_geometryRevision = 0; ///< Network revision whose instances are on the GPU.
    quint64 m_flagsRevision = 0;    ///< Selection revision whose flags are on the GPU.
    quint64 m_flagsNetwork = 0;     ///< Network revision those flags were written for.

    QRhi *m_rhi = nullptr;
    QRhiRenderPassDescriptor *m_descriptor = nullptr;
    std::vector<quint32> m_descriptorFormat;
    int m_sampleCount = 0;

    std::unique_ptr<QRhiBuffer> m_segments;
    std::unique_ptr<QRhiBuffer> m_markers;
    std::unique_ptr<QRhiBuffer> m_segmentFlags;
    std::unique_ptr<QRhiBuffer> m_markerFlags;
    std::unique_ptr<QRhiBuffer> m_uniforms;
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_linePipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_markerPipeline;
    quint32 m_uniformStride = 0;
    quint32 m_uniformSlots = 0;

    std::vector<Range> m_ranges;
    std::vector<char> m_chunkBehind; ///< Per chunk this frame: its anchor is beyond the horizon.
    quint32 m_segmentCount = 0;
    quint32 m_markerCount = 0;
    int m_selectedCount = 0;
    bool m_draw = false; ///< prepare() left something to record.
    Stats m_stats;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_NETWORKPASS_H
