/**
 * @file      surchargepass.h
 * @brief     Draws the 3D view's surcharge cones: an upside-down red cone on each node SWMM counts
 *            surcharged at the results' step.
 * @details   3D globe viewer P5 sub-plan, R40. One instanced cone mesh (24 sides and a base) per
 *            SurchargeSnapshot chunk, drawn by surcharge_cone.vert and surcharge_cone.frag: the
 *            axis is the node's local up, the base 14 and the height 24 logical pixels at any
 *            distance, lit by the sun as the network's solids (R30, R38). Depth-tested against the
 *            scene with the markers' bias toward the eye, back faces culled. Added after the
 *            network.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_SURCHARGEPASS_H
#define OPENSWMMVIS_SCENE_SURCHARGEPASS_H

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
 * \class SurchargePass
 * \brief The surcharge cones' QRhi pass. Created and used on the render thread; the snapshot is
 *        set while the GUI thread is held (GlobeSceneItem's synchronize).
 */
class SurchargePass : public ScenePass
{
public:
    static constexpr int kSides = 24; ///< Facets around the cone.

    /*! \struct Stats \brief What the last prepare() found, for tests. */
    struct Stats {
        int cones = 0;         ///< Cones drawn.
        int chunks = 0;        ///< Anchors drawn.
        bool uploaded = false; ///< The cone instances were (re)made this frame.
    };

    SurchargePass();
    ~SurchargePass() override;
    SurchargePass(const SurchargePass &) = delete;
    SurchargePass &operator=(const SurchargePass &) = delete;

    /*! \brief The cones; null draws none. */
    void setSurcharge(std::shared_ptr<const SurchargeSnapshot> surcharge);

    bool prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame) override;
    void record(QRhiCommandBuffer *commands, const FrameContext &frame) override;
    void release() override;

    /*! \brief What the last prepare() found. */
    [[nodiscard]] const Stats &stats() const { return m_stats; }

private:
    /*! \brief One chunk's cones in the instance buffer. */
    struct Range {
        Vec3d anchor;
        quint32 first = 0;
        quint32 count = 0;
    };

    std::shared_ptr<const SurchargeSnapshot> m_surcharge;
    quint64 m_revision = 0; ///< Snapshot revision whose cones are on the GPU.

    QRhi *m_rhi = nullptr;
    QRhiRenderPassDescriptor *m_descriptor = nullptr;
    std::vector<quint32> m_descriptorFormat;
    int m_sampleCount = 0;

    std::unique_ptr<QRhiBuffer> m_mesh;      ///< The unit cone's vertices.
    std::unique_ptr<QRhiBuffer> m_instances; ///< Every chunk's cones.
    std::unique_ptr<QRhiBuffer> m_uniforms;  ///< A slot per chunk.
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
    quint32 m_meshVertices = 0;
    quint32 m_uniformStride = 0;
    quint32 m_uniformSlots = 0;
    std::vector<Range> m_ranges;
    Stats m_stats;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_SURCHARGEPASS_H
