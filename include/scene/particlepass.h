/**
 * @file      particlepass.h
 * @brief     Particle Tracer (PARTICLE_TRACER_PLAN_2026-12-09.md, 3D): draws the trace layers'
 *            particles in the 3D scene.
 * @details   The markers are ParticlesSnapshot's, drawn as the mesh overlays draw vertex markers:
 *            mesh_vertex.vert (a screen-facing square per instance, sized in logical pixels at the
 *            particle's depth) and network_marker.frag (a filled circle). Depth-tested against the
 *            cells, the water and the terrain without writing depth. The frame changes with every
 *            results step, so the instance buffer is rewritten in place while it is large enough.
 *            The release geometry goes under them: its lines' casings, then its lines
 *            (mesh_streak.vert and mesh_streak.frag, the water streaks' pipeline, sharing the
 *            markers' uniform slot per anchor), then its point rings. Under all of them the
 *            concentration's cells (particle_cells.vert and particle_cells.frag: plain triangles
 *            in their class colors, with the same states and uniform slots).
 *            Added after the mesh overlays and before the extrusion and the network.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_PARTICLEPASS_H
#define OPENSWMMVIS_SCENE_PARTICLEPASS_H

#include "scene/particlesnapshot.h"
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
 * \class ParticlePass
 * \brief The particles' QRhi pass. Created and used on the render thread; the snapshot is set
 *        while the GUI thread is held (GlobeSceneItem's synchronize).
 */
class ParticlePass : public ScenePass
{
public:
    /*! \struct Stats \brief What the last prepare() found, for tests. */
    struct Stats {
        int markers = 0;       ///< Particles drawn.
        int chunks = 0;        ///< Anchors drawn.
        bool uploaded = false; ///< The instance buffers were written this frame.
        int releasePieces = 0; ///< Release line pieces drawn (each with its casing).
        int releasePoints = 0; ///< Release point rings drawn.
        int cellTriangles = 0; ///< Concentration triangles drawn.
    };

    ParticlePass();
    ~ParticlePass() override;
    ParticlePass(const ParticlePass &) = delete;
    ParticlePass &operator=(const ParticlePass &) = delete;

    /*! \brief The particles; null draws none. */
    void setParticles(std::shared_ptr<const ParticlesSnapshot> particles);

    bool prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame) override;
    void record(QRhiCommandBuffer *commands, const FrameContext &frame) override;
    void release() override;

    /*! \brief What the last prepare() found. */
    [[nodiscard]] const Stats &stats() const { return m_stats; }

private:
    /*! \brief One chunk's instances in the buffers: in m_markers its rings, then its particles;
     *  in m_pieces its casings, then its lines; in m_cells its triangles' corners. */
    struct Range {
        Vec3d anchor;
        quint32 first = 0; ///< Particles.
        quint32 count = 0;
        quint32 ringFirst = 0;
        quint32 ringCount = 0;
        quint32 pieceFirst = 0; ///< Casings; the lines follow them.
        quint32 pieceCount = 0;
        quint32 cellFirst = 0; ///< Corners, three per triangle.
        quint32 cellCount = 0;
    };

    std::shared_ptr<const ParticlesSnapshot> m_particles;
    quint64 m_revision = 0; ///< Snapshot revision whose markers are on the GPU.

    QRhi *m_rhi = nullptr;
    QRhiRenderPassDescriptor *m_descriptor = nullptr;
    std::vector<quint32> m_descriptorFormat;
    int m_sampleCount = 0;

    std::unique_ptr<QRhiBuffer> m_markers;  ///< Rewritten in place while it is large enough.
    quint32 m_capacity = 0;                 ///< Markers m_markers holds.
    std::unique_ptr<QRhiBuffer> m_uniforms; ///< A slot per range.
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
    std::unique_ptr<QRhiBuffer> m_pieces; ///< Release casings and lines; rewritten in place too.
    quint32 m_pieceCapacity = 0;          ///< Pieces m_pieces holds.
    std::unique_ptr<QRhiGraphicsPipeline> m_linePipeline;
    std::unique_ptr<QRhiBuffer> m_cells; ///< Concentration corners; rewritten in place too.
    quint32 m_cellCapacity = 0;          ///< Corners m_cells holds.
    std::unique_ptr<QRhiGraphicsPipeline> m_cellPipeline;
    quint32 m_uniformStride = 0;
    quint32 m_uniformSlots = 0;
    std::vector<Range> m_ranges;
    Stats m_stats;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_PARTICLEPASS_H
