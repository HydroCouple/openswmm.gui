/**
 * @file      meshoverlaypass.h
 * @brief     Draws what lies on a 2D mesh in 3D: its vertex markers (P5.8a), velocity arrows
 *            (P5.8b) and flow streaks (P5.8c).
 * @details   3D globe viewer P5 sub-plan, P5.8. The markers are MeshVerticesSnapshot's, drawn by
 *            mesh_vertex.vert (a screen-facing square per instance, sized in logical pixels at the
 *            vertex's depth) and network_marker.frag (the network's glyph shapes and outlines). The
 *            arrows are MeshArrowsSnapshot's triangles lying on the water, drawn by mesh_arrow.vert
 *            and mesh_arrow.frag, before the markers. The streaks are MeshStreaksSnapshot's pieces,
 *            screen-wide quads on the water drawn by mesh_streak.vert and mesh_streak.frag after
 *            the arrows. All are depth-tested against the cells and the terrain without writing
 *            depth. Added after the water and before the network.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_MESHOVERLAYPASS_H
#define OPENSWMMVIS_SCENE_MESHOVERLAYPASS_H

#include "scene/meshsnapshot.h"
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
 * \class MeshOverlayPass
 * \brief The mesh overlays' QRhi pass. Created and used on the render thread; the snapshots are
 *        set while the GUI thread is held (GlobeSceneItem's synchronize).
 */
class MeshOverlayPass : public ScenePass
{
public:
    /*! \struct Stats \brief What the last prepare() found, for tests. */
    struct Stats {
        int markers = 0;              ///< Vertex markers drawn.
        int chunks = 0;               ///< Marker anchors drawn.
        bool uploadedMarkers = false; ///< The marker buffer was (re)made this frame.
        int arrows = 0;               ///< P5.8b: arrows drawn.
        int arrowChunks = 0;          ///< P5.8b: arrow anchors drawn.
        bool uploadedArrows = false;  ///< P5.8b: the arrow buffer was (re)made this frame.
        int streakPieces = 0;         ///< P5.8c: streak pieces drawn.
        int streakChunks = 0;         ///< P5.8c: streak anchors drawn.
        bool uploadedStreaks = false; ///< P5.8c: the streak buffer was written this frame.
    };

    MeshOverlayPass();
    ~MeshOverlayPass() override;
    MeshOverlayPass(const MeshOverlayPass &) = delete;
    MeshOverlayPass &operator=(const MeshOverlayPass &) = delete;

    /*! \brief The vertex markers; null draws none. */
    void setVertices(std::shared_ptr<const MeshVerticesSnapshot> vertices);
    /*! \brief P5.8b: the velocity arrows; null draws none. */
    void setArrows(std::shared_ptr<const MeshArrowsSnapshot> arrows);
    /*! \brief P5.8c: the flow streaks; null draws none. */
    void setStreaks(std::shared_ptr<const MeshStreaksSnapshot> streaks);

    bool prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame) override;
    void record(QRhiCommandBuffer *commands, const FrameContext &frame) override;
    void release() override;

    /*! \brief What the last prepare() found. */
    [[nodiscard]] const Stats &stats() const { return m_stats; }

private:
    /*! \brief One chunk's markers (instances) or arrow corners (vertices) in its buffer. */
    struct Range {
        Vec3d anchor;
        quint32 first = 0;
        quint32 count = 0;
    };

    std::shared_ptr<const MeshVerticesSnapshot> m_vertices;
    quint64 m_markerRevision = 0; ///< Vertices revision whose markers are on the GPU.
    std::shared_ptr<const MeshArrowsSnapshot> m_arrows;
    quint64 m_arrowRevision = 0; ///< Arrows revision whose triangles are on the GPU.
    std::shared_ptr<const MeshStreaksSnapshot> m_streaks;
    quint64 m_streakRevision = 0; ///< Streaks revision whose pieces are on the GPU.

    QRhi *m_rhi = nullptr;
    QRhiRenderPassDescriptor *m_descriptor = nullptr;
    std::vector<quint32> m_descriptorFormat;
    int m_sampleCount = 0;

    std::unique_ptr<QRhiBuffer> m_markers;
    std::unique_ptr<QRhiBuffer> m_arrowCorners;
    std::unique_ptr<QRhiBuffer> m_streakPieces; ///< Rewritten in place while it is large enough.
    quint32 m_streakCapacity = 0;               ///< Pieces m_streakPieces holds.
    std::unique_ptr<QRhiBuffer> m_uniforms;     ///< A slot per marker, arrow, then streak range.
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_arrowPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_streakPipeline;
    quint32 m_uniformStride = 0;
    quint32 m_uniformSlots = 0;
    std::vector<Range> m_ranges;
    std::vector<Range> m_arrowRanges;
    std::vector<Range> m_streakRanges;
    Stats m_stats;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_MESHOVERLAYPASS_H
