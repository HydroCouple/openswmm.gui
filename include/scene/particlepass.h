/**
 * @file      particlepass.h
 * @brief     Particle Tracer (PARTICLE_TRACER_PLAN_2026-12-09.md, 3D): draws the trace layers'
 *            particles in the 3D scene.
 * @details   The markers are ParticlesSnapshot's, drawn as the mesh overlays draw vertex markers:
 *            mesh_vertex.vert (a screen-facing square per instance, sized in logical pixels at the
 *            particle's depth) and network_marker.frag (a filled circle). Depth-tested against the
 *            cells, the water and the terrain without writing depth. The frame changes with every
 *            results step, so the instance buffer is rewritten in place while it is large enough.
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
        bool uploaded = false; ///< The instance buffer was written this frame.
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
    /*! \brief One chunk's markers (instances) in the buffer. */
    struct Range {
        Vec3d anchor;
        quint32 first = 0;
        quint32 count = 0;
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
    quint32 m_uniformStride = 0;
    quint32 m_uniformSlots = 0;
    std::vector<Range> m_ranges;
    Stats m_stats;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_PARTICLEPASS_H
