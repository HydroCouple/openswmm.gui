/**
 * @file      waterpass.h
 * @brief     Draws the 2D results' water as a surface over the bed: depth color, sky, sun, ripples.
 * @details   3D globe viewer P5 sub-plan, P5.7c ("true water"). The surface is the mesh's display
 *            fan (WaterSnapshot), lifted in the vertex shader from the bed by each vertex's depth
 *            (WaterLevelsSnapshot, an RGBA32F texture, so a time step uploads the levels only).
 *            A triangle draws where its three vertices have water and the interpolated depth is
 *            positive, so the shoreline falls where the level meets the bed. Each fragment mixes
 *            the sky reflected by Schlick's Fresnel (F0 0.02) with the water's body: the bed shows
 *            through the transmittance exp(-depth / clarity), the rest scatters the shallow color
 *            tending to the deep one. Procedural ripples (four directional waves and a fine chop,
 *            advected by a two-phase flow map along the vertices' velocity) bend the normal; the
 *            sun mirrored into the eye glints; foam marks the shoreline. The row's opacity scales
 *            it all. Drawn after the mesh pass, depth-tested against it, writing no depth.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_WATERPASS_H
#define OPENSWMMVIS_SCENE_WATERPASS_H

#include "scene/meshsnapshot.h"
#include "scene/scenepass.h"

#include <QtGlobal>

#include <memory>
#include <vector>

class QRhi;
class QRhiBuffer;
struct QRhiReadbackResult;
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
 * \class WaterPass
 * \brief The water's QRhi pass. Created and used on the render thread; the snapshots, the look and
 *        the time are set while the GUI thread is held (GlobeSceneItem's synchronize).
 */
class WaterPass : public ScenePass
{
public:
    static constexpr double kFlowPeriod = 3.0; ///< Seconds of one flow-map phase.
    /// Long frames Step 2 (2026-12-20): the most bytes of vertices or levels a frame writes
    /// (as MeshPass::kUploadBudgetBytes).
    static constexpr qint64 kUploadBudgetBytes = 16 * 1024 * 1024;

    /*!
     * \struct Stats
     * \brief What the last prepare() found, for tests.
     */
    struct Stats {
        int chunks = 0;    ///< Anchors drawn.
        int triangles = 0; ///< Display triangles drawn (wet or not: the shader decides).
        bool uploadedGeometry = false; ///< Vertices were written this frame.
        bool uploadedLevels = false;   ///< The levels texture was written this frame.
        /// Long frames (2026-12-19): bytes the pass copied into its own buffers to hand to QRhi
        /// in the last prepare().
        qint64 stagedBytes = 0;
        /// Long frames Step 2 (2026-12-20): the vertices or a step's levels are not all up yet
        /// (another frame is needed); bytes of both written this frame.
        bool uploadsPending = false;
        qint64 uploadedBytes = 0;
        bool tableDrawn = false; ///< The groundwater table drew this frame.
        bool tableGhost = false; ///< Its part under the ground drew too (ground not opaque).
        /// C-6 M2 (2026-12-25): the water revision whose vertices are whole on the GPU.
        quint64 geometryRevision = 0;
        /// C-6 M2: the water given is a slim copy whose vertices the GPU lacks (it drew none).
        bool wantsFull = false;
    };

    WaterPass();
    ~WaterPass() override;
    WaterPass(const WaterPass &) = delete;
    WaterPass &operator=(const WaterPass &) = delete;

    /*! \brief The surface's triangles; null draws nothing. */
    void setWater(std::shared_ptr<const WaterSnapshot> water);
    /*! \brief C-6 M2 (2026-12-25): the water set (setWater); null without one. */
    [[nodiscard]] const std::shared_ptr<const WaterSnapshot> &water() const { return m_water; }
    /*! \brief The vertices' water; null, or another vertex count's, draws nothing. */
    void setLevels(std::shared_ptr<const WaterLevelsSnapshot> levels);
    /*! \brief How the water looks; an opacity of 0 draws nothing. */
    void setLook(const WaterLook &look) { m_look = look; }
    [[nodiscard]] const WaterLook &look() const { return m_look; }
    /*! \brief The aquifer's water table in the levels' layout (table less bed per vertex, flag
     *         1 where it has one), drawn on the water's own triangles; null draws none. */
    void setTable(std::shared_ptr<const WaterLevelsSnapshot> table);
    /*! \brief How the water table looks; an opacity of 0 draws none. */
    void setTableLook(const GroundwaterTableLook &look) { m_tableLook = look; }
    [[nodiscard]] const GroundwaterTableLook &tableLook() const { return m_tableLook; }
    /*! \brief Seconds on the ripples' clock (GlobeView advances it while the row animates). */
    void setTime(double seconds) { m_time = seconds; }
    [[nodiscard]] double time() const { return m_time; }

    bool prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame) override;
    void record(QRhiCommandBuffer *commands, const FrameContext &frame) override;
    void release() override;

    /*! \brief What the last prepare() found. */
    [[nodiscard]] const Stats &stats() const { return m_stats; }
    /*! \brief Long frames (2026-12-19): the vertex buffer (null before one is made). For tests. */
    [[nodiscard]] QRhiBuffer *verticesForTests() const { return m_vertices.get(); }
    /*! \brief Long frames Step 2 (2026-12-20): the levels texture the water draws with (null
     *         before one is). For tests. */
    [[nodiscard]] QRhiTexture *levelsForTests() const { return m_levelsTexture.get(); }
    /*! \brief Long frames Step 2: the most bytes a frame writes (kUploadBudgetBytes). For tests. */
    void setUploadBudget(qint64 bytes) { m_uploadBudget = bytes; }

private:
    /*! \brief One chunk's vertices in the shared buffer. */
    struct Range {
        Vec3d anchor;
        Vec3d up;       ///< The local vertical at the anchor (world).
        QPointF planar; ///< The anchor east and north of the snapshot's first one, meters.
        quint32 firstVertex = 0;
        quint32 vertices = 0;
    };

    bool ensureGeometry(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    /*! \brief Long frames Step 2 (2026-12-20): this frame's vertices, within the budget. */
    bool fillVertices(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    bool ensureLevels(QRhi *rhi, QRhiResourceUpdateBatch *updates);
    bool ensureUniforms(QRhi *rhi);
    bool ensurePipeline(QRhi *rhi, const FrameContext &frame);
    void writeUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame);
    /*! \brief The table's texture, uniforms, bindings and pipelines for this frame. */
    bool ensureTable(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame);
    void writeTableUniforms(QRhiResourceUpdateBatch *updates, const FrameContext &frame);

    std::shared_ptr<const WaterSnapshot> m_water;
    std::shared_ptr<const WaterLevelsSnapshot> m_levels;
    WaterLook m_look;
    double m_time = 0.0;

    quint64 m_geometryRevision = 0; ///< Water revision whose vertices are on the GPU.
    quint64 m_levelsRevision = 0;   ///< Levels revision on the GPU (0: none).

    QRhi *m_rhi = nullptr;
    QRhiRenderPassDescriptor *m_descriptor = nullptr;
    std::vector<quint32> m_descriptorFormat;
    int m_sampleCount = 0;

    std::unique_ptr<QRhiBuffer> m_vertices;
    std::unique_ptr<QRhiBuffer> m_uniforms;
    std::unique_ptr<QRhiTexture> m_levelsTexture; ///< RGBA32F, kWaterLevelsWidth wide.
    /// Long frames Step 2 (2026-12-20): the next step's levels going up (swapped in when whole),
    /// its revision (0: none) and its rows up; the bindings must take the front texture.
    std::unique_ptr<QRhiTexture> m_levelsBack;
    quint64 m_levelsFilling = 0;
    int m_levelsCursor = 0;
    bool m_levelsSwapped = false;
    /// Long frames Step 2: the water revision whose vertices are going up (0: none), how many
    /// are up and the chunk going up; Metal: the readback that writes a frame's vertices.
    quint64 m_geometryFilling = 0;
    quint32 m_filledVertices = 0;
    std::size_t m_fillChunk = 0;
    std::unique_ptr<QRhiReadbackResult> m_flush;
    std::unique_ptr<QRhiSampler> m_sampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
    int m_textureRows = 0;
    quint32 m_uniformStride = 0;
    quint32 m_uniformSlots = 0;
    bool m_bindingsChanged = false;

    // The groundwater table: its levels, look and own GPU state (the vertices are the water's).
    std::shared_ptr<const WaterLevelsSnapshot> m_table;
    GroundwaterTableLook m_tableLook;
    quint64 m_tableRevision = 0; ///< Table levels on the GPU (0: none).
    std::unique_ptr<QRhiTexture> m_tableTexture;
    std::unique_ptr<QRhiBuffer> m_tableUniforms;
    std::unique_ptr<QRhiShaderResourceBindings> m_tableBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_tableVisible; ///< In front of the ground.
    std::unique_ptr<QRhiGraphicsPipeline> m_tableHidden;  ///< Behind it, seen through it.
    QRhiRenderPassDescriptor *m_tableDescriptor = nullptr;
    std::vector<quint32> m_tableDescriptorFormat;
    int m_tableSampleCount = 0;
    quint32 m_tableUniformStride = 0;
    quint32 m_tableUniformSlots = 0;
    float m_tableGhostAlpha = 0.0f;
    bool m_drawTable = false;

    std::vector<Range> m_ranges;
    quint32 m_vertexCount = 0;
    bool m_draw = false; ///< prepare() left something to record.
    qint64 m_uploadBudget = kUploadBudgetBytes; ///< Long frames Step 2: bytes a frame.
    Stats m_stats;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_WATERPASS_H
