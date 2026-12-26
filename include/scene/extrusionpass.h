/**
 * @file      extrusionpass.h
 * @brief     Draws the subcatchments' prisms: each cap at its height in its fill color, walls lit
 *            by the sun, the kind's outline along the rims.
 * @details   workplans/3D_GLOBE_VIEWER_FULLNESS_EXTRUSION_2026-12-09.md, EX4. Modeled on MeshPass:
 *            the ExtrusionSnapshot's triangles in one immutable buffer, one dynamic-offset uniform
 *            slot per anchor. The vertex shader lifts the caps and the walls' tops by their
 *            feature's lift, read from an RGBA32F texture (up.xyz, lift; the WaterPass precedent),
 *            so a time step uploads two small textures only. The fragment shader fetches the
 *            feature's color (RGBA8), lights the face by the sun through the hillshade's
 *            normalization (a level cap keeps its exact color) and draws the rims. Depth-tested
 *            and written among the tiles, with MeshPass's bias (a 0 m cap wins over the terrain).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_EXTRUSIONPASS_H
#define OPENSWMMVIS_SCENE_EXTRUSIONPASS_H

#include "scene/extrusionsnapshot.h"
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

namespace openswmmvis::scene
{

/*!
 * \class ExtrusionPass
 * \brief The prisms' QRhi pass. Created and used on the render thread; the snapshots are set while
 *        the GUI thread is held (GlobeSceneItem's synchronize).
 */
class ExtrusionPass : public ScenePass
{
public:
    /*!
     * \struct Stats
     * \brief What the last prepare() found, for tests.
     */
    struct Stats {
        int chunks = 0;                ///< Anchors drawn.
        int triangles = 0;             ///< Triangles drawn (caps and walls).
        int features = 0;              ///< Prisms drawn.
        bool uploadedGeometry = false; ///< The vertex buffer was (re)made this frame.
        bool uploadedValues = false;   ///< The lifts and colors were written this frame.
    };

    ExtrusionPass();
    ~ExtrusionPass() override;
    ExtrusionPass(const ExtrusionPass &) = delete;
    ExtrusionPass &operator=(const ExtrusionPass &) = delete;

    /*! \brief What to draw; null draws nothing. */
    void setGeometry(std::shared_ptr<const ExtrusionSnapshot> geometry);
    /*! \brief The lifts and colors; null, or another geometry's, draws nothing. */
    void setValues(std::shared_ptr<const ExtrusionValuesSnapshot> values);

    bool prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame) override;
    void record(QRhiCommandBuffer *commands, const FrameContext &frame) override;
    void release() override;

    /*! \brief What the last prepare() found. */
    [[nodiscard]] const Stats &stats() const { return m_stats; }

private:
    /*! \brief One chunk's vertices in the shared buffer. */
    struct Range {
        Vec3d anchor;
        quint32 firstVertex = 0;
        quint32 vertices = 0;
    };

    bool ensureGeometry(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    bool ensureTextures(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    bool ensureUniforms(QRhi *rhi);
    bool ensurePipeline(QRhi *rhi, const FrameContext &frame);
    void writeUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame);

    std::shared_ptr<const ExtrusionSnapshot> m_geometry;
    std::shared_ptr<const ExtrusionValuesSnapshot> m_values;
    quint64 m_geometryRevision = 0; ///< Geometry revision whose vertices are on the GPU.
    quint64 m_valuesRevision = 0;   ///< Values revision on the GPU (0: none).

    QRhi *m_rhi = nullptr;
    QRhiRenderPassDescriptor *m_descriptor = nullptr;
    std::vector<quint32> m_descriptorFormat;
    int m_sampleCount = 0;
    std::unique_ptr<QRhiBuffer> m_vertices;
    std::unique_ptr<QRhiBuffer> m_uniforms;
    std::unique_ptr<QRhiTexture> m_dataTexture;  ///< RGBA32F: up.xyz, lift per feature.
    std::unique_ptr<QRhiTexture> m_colorTexture; ///< RGBA8: the color per feature.
    std::unique_ptr<QRhiSampler> m_sampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
    int m_textureRows = 0;
    quint32 m_uniformStride = 0;
    quint32 m_uniformSlots = 0;
    bool m_bindingsChanged = false;
    std::vector<Range> m_ranges;
    quint32 m_vertexCount = 0;
    bool m_draw = false; ///< prepare() left something to record.
    Stats m_stats;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_EXTRUSIONPASS_H
