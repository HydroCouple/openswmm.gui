/**
 * @file      waterpass.cpp
 * @brief     The water surface's QRhi pass: levels texture, ripples' clock, sky, sun and depth.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/waterpass.h"

#include "scene/geoframe.h"
#include "scene/meshpass.h"
#include "scene/scenecameramodel.h"

#include <QFile>

#include <rhi/qrhi.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace openswmmvis::scene
{

namespace
{

constexpr quint32 kVertexBytes = sizeof(WaterVertex);
constexpr quint32 kUniformBytes = 2 * 64 + 24 * 16; ///< mesh_water.vert's Water block.
constexpr quint32 kTableUniformBytes = 2 * 64 + 4 * 16; ///< mesh_gwtable.vert's Table block.
constexpr double kGravity = 9.81;

/*! \brief One directional ripple: a deep-water wave of the given length, heading and steepness. */
struct Wave {
    double wavelength; ///< Meters.
    double headingDeg; ///< Counterclockwise from east.
    double steepness;  ///< The slope's amplitude.
};

/*!
 * \brief The ripples (P5 sub-plan, P5.7c): long swell to short wavelets, crossing headings. Their
 *        slope variance with the chop's is about a light breeze's (Cox and Munk: 0.003 + 0.005 U).
 */
constexpr Wave kWaves[4] = {
    {3.4, 38.0, 0.055}, {2.6, 20.0, 0.065}, {1.5, 48.0, 0.04}, {1.1, 12.0, 0.035}};
constexpr double kChopLength = 0.7;            ///< The chop's noise cell, meters.
constexpr double kChopSlope = 0.072;           ///< The chop's slope per unit noise gradient.
constexpr double kChopDrift[2] = {0.35, 0.2};  ///< The chop's drift, m/s east and north.
constexpr double kNoiseCells = 4096.0;         ///< mesh_water.frag's noise lattice repeats.
constexpr double kChopPeriod = kNoiseCells * kChopLength; ///< The chop's drift wraps here.
/*!
 * rief The wind's gusts (owner 2026-12-09, true-size optics): patches of rougher water about
 *        a gust cell across, drifting downwind, that scale the ripples between 1 - contrast and
 *        1 + contrast; at a distance they are what the eye sees of the wind.
 */
constexpr double kGustCell = 45.0;           ///< Meters.
constexpr double kGustDrift[2] = {0.9, 0.5}; ///< m/s east and north (a light breeze).
constexpr double kGustContrast = 0.6;
constexpr double kGustPeriod = kNoiseCells * kGustCell; ///< The gusts' drift wraps here.
/*! rief The current: the ripples' strength doubles by this speed (m/s), smoothly from still. */
constexpr double kFlowRoughGain = 1.0;
constexpr double kFlowRoughSpeed = 1.5;
/*! rief Turbidity: the body's in-scatter varies by this share over cells of this size, along
 *         the flow. */
constexpr double kTurbidityCell = 4.0;
constexpr double kTurbidityContrast = 0.07;
/*! \brief Owner 2026-12-25: the far glitter twinkles: a cell's turns a second, about. */
constexpr double kTwinkleRate = 1.6;

QShader loadShader(const char *name)
{
    QFile file(QStringLiteral(":/scene/shaders/%1.qsb").arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
}

/*! \brief Premultiplied source over the target, as the network, the mesh and the haze. */
QRhiGraphicsPipeline::TargetBlend premultipliedOver()
{
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    return blend;
}

void putColor(float *dst, const QColor &color)
{
    const QColor rgb = color.toRgb();
    dst[0] = float(rgb.redF());
    dst[1] = float(rgb.greenF());
    dst[2] = float(rgb.blueF());
    dst[3] = float(rgb.alphaF());
}

/*! \brief \p v in the view's eye space (x right, y up, z toward the eye). */
void putEye(float *dst, const CameraView &view, const Vec3d &v)
{
    dst[0] = float(view.right().dot(v));
    dst[1] = float(view.up.dot(v));
    dst[2] = float(-view.forward.dot(v));
}

/*! \brief \p value wrapped into [0, \p period): the GPU's floats keep their precision. */
double wrapped(double value, double period)
{
    const double w = std::fmod(value, period);
    return w < 0.0 ? w + period : w;
}

} // namespace

WaterPass::WaterPass() = default;

WaterPass::~WaterPass()
{
    release();
}

void WaterPass::setWater(std::shared_ptr<const WaterSnapshot> water)
{
    m_water = std::move(water);
}

void WaterPass::setLevels(std::shared_ptr<const WaterLevelsSnapshot> levels)
{
    m_levels = std::move(levels);
}

void WaterPass::setTable(std::shared_ptr<const WaterLevelsSnapshot> table)
{
    m_table = std::move(table);
}

void WaterPass::release()
{
    m_pipeline.reset();
    m_bindings.reset();
    m_vertices.reset();
    m_uniforms.reset();
    m_levelsTexture.reset();
    m_levelsBack.reset(); // Long frames Step 2
    m_levelsFilling = 0;
    m_levelsCursor = 0;
    m_levelsSwapped = false;
    m_geometryFilling = 0;
    m_filledVertices = 0;
    m_fillChunk = 0;
    m_flush.reset();
    m_sampler.reset();
    m_geometryRevision = 0;
    m_levelsRevision = 0;
    m_descriptor = nullptr;
    m_descriptorFormat.clear();
    m_sampleCount = 0;
    m_textureRows = 0;
    m_uniformStride = 0;
    m_uniformSlots = 0;
    m_bindingsChanged = false;
    m_tableVisible.reset();
    m_tableHidden.reset();
    m_tableBindings.reset();
    m_tableUniforms.reset();
    m_tableTexture.reset();
    m_tableRevision = 0;
    m_tableDescriptor = nullptr;
    m_tableDescriptorFormat.clear();
    m_tableSampleCount = 0;
    m_tableUniformStride = 0;
    m_tableUniformSlots = 0;
    m_drawTable = false;
    m_ranges.clear();
    m_vertexCount = 0;
    m_draw = false;
    m_rhi = nullptr;
}

bool WaterPass::prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame)
{
    m_stats = Stats();
    m_draw = false;
    m_drawTable = false;
    if (rhi != m_rhi) {
        release();
        m_rhi = rhi;
    }
    if (!m_water || m_water->chunks.empty())
        return true;
    const bool wantWater = m_levels && m_levels->vertexCount == m_water->vertexCount &&
                           m_levels->texels.size() >= std::size_t(m_levels->vertexCount) * 4 &&
                           m_look.opacity > 0.0;
    // The groundwater table rides the same triangles (its own levels and pipelines).
    const bool wantTable = m_table && m_table->vertexCount == m_water->vertexCount &&
                           m_table->texels.size() >= std::size_t(m_table->vertexCount) * 4 &&
                           m_tableLook.opacity > 0.0;
    if (!wantWater && !wantTable)
        return true;
    if (!rhi || !updates || !frame.descriptor)
        return false;
    // The vertex shader reads the levels as floats; a device without them draws no water.
    if (!rhi->isTextureFormatSupported(QRhiTexture::RGBA32F))
        return true;
    // C-6 M2 (2026-12-25): a slim copy holds no vertices: one of a revision the GPU lacks the
    // vertices of (after a release) draws no water, and the view is asked for the whole copy.
    if (m_water->slim && m_water->revision != m_geometryRevision) {
        m_stats.wantsFull = true;
        return true;
    }
    // Long frames Step 2 (2026-12-20): the vertices go up first, then the levels with what the
    // vertices left of the frame's budget; the water draws once its vertices and a whole step
    // are up.
    if (!ensureGeometry(rhi, updates))
        return false;
    m_stats.geometryRevision = m_geometryRevision; // C-6 M2
    const bool vertices = m_geometryRevision == m_water->revision;
    if (!vertices) {
        m_stats.uploadsPending = true;
        return true;
    }
    if (wantWater) {
        if (!ensureLevels(rhi, updates))
            return false;
        m_stats.uploadsPending = m_levelsRevision != m_levels->revision;
        if (m_levelsRevision != 0) {
            if (!ensureUniforms(rhi) || !ensurePipeline(rhi, frame))
                return false;
            writeUniforms(rhi, updates, frame);
            m_stats.chunks = int(m_ranges.size());
            m_stats.triangles = int(m_vertexCount / 3);
            m_draw = m_vertexCount > 0;
        }
    }
    if (wantTable) {
        if (!ensureTable(rhi, updates, frame))
            return false;
        writeTableUniforms(updates, frame);
        m_drawTable = m_vertexCount > 0;
        m_stats.tableDrawn = m_drawTable;
        m_stats.tableGhost = m_drawTable && m_tableGhostAlpha > 0.0f;
    }
    return true;
}

bool WaterPass::ensureTable(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame)
{
    if (!m_sampler) {
        m_sampler.reset(rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                        QRhiSampler::None, QRhiSampler::ClampToEdge,
                                        QRhiSampler::ClampToEdge));
        if (!m_sampler->create())
            return false;
    }
    bool rebind = false;
    // A step's table goes up whole (one float4 a vertex, a step's worth).
    const int rows = std::max(1, int(m_table->texels.size() / (std::size_t(kWaterLevelsWidth) * 4)));
    if (!m_tableTexture || m_tableTexture->pixelSize() != QSize(kWaterLevelsWidth, rows)) {
        m_tableTexture.reset(rhi->newTexture(QRhiTexture::RGBA32F, QSize(kWaterLevelsWidth, rows)));
        if (!m_tableTexture->create())
            return false;
        m_tableRevision = 0;
        rebind = true;
    }
    if (m_tableRevision != m_table->revision) {
        const qint64 bytes = qint64(rows) * kWaterLevelsWidth * 4 * qint64(sizeof(float));
        QRhiTextureSubresourceUploadDescription whole(QByteArray::fromRawData(
            reinterpret_cast<const char *>(m_table->texels.data()), qsizetype(bytes)));
        whole.setSourceSize(QSize(kWaterLevelsWidth, rows));
        updates->uploadTexture(m_tableTexture.get(), QRhiTextureUploadEntry(0, 0, whole));
        m_tableRevision = m_table->revision;
        m_stats.uploadedBytes += bytes;
    }
    // Two slots a chunk: the part in front of the ground, then the part behind it.
    const quint32 needed = quint32(m_ranges.size()) * 2u;
    if (!m_tableUniforms || m_tableUniformSlots < needed) {
        m_tableUniformStride = quint32(rhi->ubufAligned(kTableUniformBytes));
        m_tableUniformSlots = std::max<quint32>(needed, 8u);
        m_tableUniforms.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                             m_tableUniformSlots * m_tableUniformStride));
        if (!m_tableUniforms->create())
            return false;
        rebind = true;
    }
    if (!m_tableBindings || rebind) {
        m_tableBindings.reset(rhi->newShaderResourceBindings());
        m_tableBindings->setBindings(
            {QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                 0,
                 QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
                 m_tableUniforms.get(), kTableUniformBytes),
             QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::VertexStage,
                                                       m_tableTexture.get(), m_sampler.get())});
        if (!m_tableBindings->create())
            return false;
        m_tableVisible.reset(); // built against the bindings' layout
        m_tableHidden.reset();
    }

    const std::vector<quint32> format = [&] {
        const QVector<quint32> f = frame.descriptor->serializedFormat();
        return std::vector<quint32>(f.cbegin(), f.cend());
    }();
    const int sampleCount = std::max(1, frame.sampleCount);
    if (m_tableVisible && m_tableHidden && frame.descriptor == m_tableDescriptor &&
        format == m_tableDescriptorFormat && sampleCount == m_tableSampleCount)
        return true;
    m_tableDescriptor = frame.descriptor;
    m_tableDescriptorFormat = format;
    m_tableSampleCount = sampleCount;
    const QShader vert = loadShader("mesh_gwtable.vert");
    const QShader frag = loadShader("mesh_gwtable.frag");
    if (!vert.isValid() || !frag.isValid())
        return false;
    const auto build = [&](QRhiGraphicsPipeline::CompareOp op) {
        std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
        pipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
        QRhiVertexInputLayout layout;
        layout.setBindings({{kVertexBytes}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::UInt, 12}});
        pipeline->setVertexInputLayout(layout);
        pipeline->setShaderResourceBindings(m_tableBindings.get());
        pipeline->setRenderPassDescriptor(frame.descriptor);
        pipeline->setSampleCount(sampleCount);
        // As the network's pieces (reversed depth: nearer is greater): the visible pipeline draws
        // where the table is in front of the ground, the hidden one exactly the rest, through it.
        pipeline->setDepthTest(true);
        pipeline->setDepthOp(op);
        pipeline->setDepthWrite(false);
        pipeline->setCullMode(QRhiGraphicsPipeline::None);
        pipeline->setTargetBlends({premultipliedOver()});
        return pipeline->create() ? std::move(pipeline) : nullptr;
    };
    m_tableVisible = build(QRhiGraphicsPipeline::GreaterOrEqual);
    m_tableHidden = build(QRhiGraphicsPipeline::Less);
    return m_tableVisible && m_tableHidden;
}

void WaterPass::writeTableUniforms(QRhiResourceUpdateBatch *updates, const FrameContext &frame)
{
    const GlobeRenderer::FrameInput &input = frame.input;
    const CameraView &view = input.view;
    const bool zeroToOne = m_rhi->isClipDepthZeroToOne();
    const bool yUp = m_rhi->isYUpInNDC();
    float block[kTableUniformBytes / sizeof(float)] = {};
    const QMatrix4x4 projection =
        view.projectionMatrix(DepthConvention::Reversed, zeroToOne, !yUp).toFloat();
    std::memcpy(block + 16, projection.constData(), 64);
    block[35] = float(m_water->heightScale);
    const QColor rgb = m_tableLook.color.toRgb();
    block[36] = float(rgb.redF());
    block[37] = float(rgb.greenF());
    block[38] = float(rgb.blueF());
    {
        // The sun in eye space, as the water takes it.
        const Vec3d up = input.zenith;
        Vec3d north = input.globe ? Vec3d(0.0, 0.0, 1.0) - up * up.z : Vec3d(0.0, 1.0, 0.0);
        if (north.length() < 1e-9)
            north = Vec3d(0.0, 1.0, 0.0);
        north = north.normalized();
        const Vec3d east = north.cross(up);
        const Vec3d local = GlobeRenderer::sunDirection(input);
        putEye(block + 40, view, east * local.x + north * local.y + up * local.z);
        block[43] = m_tableLook.shaded ? 0.85f : 0.0f;
    }
    // 44-45: no depth bias, so the ground in front of the table hides it (the hidden draw); 46
    // tells that draw from the one in front, per draw below.
    const float opacity = float(std::clamp(m_tableLook.opacity, 0.0, 1.0));
    // The ground's opacity hides the part under it (owner 2026-12-12, as buried pipes).
    m_tableGhostAlpha = opacity * float(1.0 - std::clamp(input.opacity, 0.0, 1.0));
    const Mat4d viewMatrix = view.viewMatrix();
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        const Range &range = m_ranges[c];
        const QMatrix4x4 viewFromAnchor = (viewMatrix * Mat4d::translation(range.anchor)).toFloat();
        std::memcpy(block, viewFromAnchor.constData(), 64);
        block[32] = float(range.up.x);
        block[33] = float(range.up.y);
        block[34] = float(range.up.z);
        for (const bool hidden : {false, true}) {
            block[39] = hidden ? m_tableGhostAlpha : opacity;
            block[46] = hidden ? 1.0f : 0.0f; // the ground over it hides more the thicker it is
            updates->updateDynamicBuffer(m_tableUniforms.get(),
                                         (quint32(c) * 2u + (hidden ? 1u : 0u)) * m_tableUniformStride,
                                         kTableUniformBytes, block);
        }
    }
}

bool WaterPass::ensureGeometry(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    if (m_geometryRevision == m_water->revision && (m_vertices || m_vertexCount == 0))
        return true;
    if (m_vertices && m_geometryFilling == m_water->revision)
        return fillVertices(rhi, updates);
    // A new surface (a newer one part way starts over); the levels shown were the old one's.
    m_geometryRevision = 0;
    m_geometryFilling = 0;
    m_levelsRevision = 0;
    m_tableRevision = 0;
    m_levelsFilling = 0;
    m_vertices.reset();
    m_ranges.clear();
    quint32 vertices = 0;
    for (const WaterChunk &chunk : m_water->chunks) {
        Range range;
        range.anchor = chunk.anchor;
        range.up = chunk.up;
        range.planar = chunk.planar;
        range.firstVertex = vertices;
        range.vertices = quint32(chunk.vertices.size());
        vertices += range.vertices;
        m_ranges.push_back(range);
    }
    m_vertexCount = vertices;
    if (m_vertexCount == 0) {
        m_geometryRevision = m_water->revision;
        return true;
    }
    // Long frames (2026-12-19): Qt's Metal backend keeps a vertex buffer once per frame in flight
    // and writes each copy at its first bind (two frames of ~960 MB copies at 10M quads); a
    // storage buffer it keeps once. Written once, before its first draw, so one is enough.
    QRhiBuffer::UsageFlags usage = QRhiBuffer::VertexBuffer;
    if (rhi->backend() == QRhi::Metal && rhi->isFeatureSupported(QRhi::Compute))
        usage |= QRhiBuffer::StorageBuffer;
    m_vertices.reset(rhi->newBuffer(QRhiBuffer::Immutable, usage, m_vertexCount * kVertexBytes));
    if (!m_vertices->create())
        return false;
    m_geometryFilling = m_water->revision;
    m_filledVertices = 0;
    m_fillChunk = 0;
    return fillVertices(rhi, updates);
}

bool WaterPass::fillVertices(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    // Long frames Step 2 (2026-12-20): at most the upload budget a frame (whole vertices, one at
    // least), each chunk's vertices at their place from the chunk's own memory (they were joined
    // into one copy on the GUI thread first).
    quint32 left = quint32(
        std::clamp<qint64>(m_uploadBudget / kVertexBytes, 1, std::numeric_limits<quint32>::max()));
    const quint32 first = m_filledVertices;
    while (left > 0 && m_fillChunk < m_ranges.size()) {
        const Range &range = m_ranges[m_fillChunk];
        const quint32 done = m_filledVertices - range.firstVertex;
        const quint32 n = std::min(left, range.vertices - done);
        if (n > 0)
            updates->uploadStaticBuffer(m_vertices.get(), m_filledVertices * kVertexBytes,
                                        n * kVertexBytes,
                                        m_water->chunks[m_fillChunk].vertices.data() + done);
        m_filledVertices += n;
        left -= n;
        if (m_filledVertices == range.firstVertex + range.vertices)
            ++m_fillChunk;
    }
    const quint32 written = m_filledVertices - first;
    // Metal: Qt writes a static buffer's pieces at the buffer's first use (a bind or a readback),
    // so without one every piece would be written in the frame that first draws the water. A
    // 4-byte readback of this frame's last piece writes them as this frame's updates go in.
    if (written > 0 && rhi->backend() == QRhi::Metal &&
        rhi->isFeatureSupported(QRhi::ReadBackNonUniformBuffer)) {
        if (!m_flush)
            m_flush = std::make_unique<QRhiReadbackResult>();
        updates->readBackBuffer(m_vertices.get(), (m_filledVertices - 1) * kVertexBytes, 4,
                                m_flush.get());
    }
    m_stats.uploadedGeometry = written > 0;
    m_stats.uploadedBytes += qint64(written) * kVertexBytes;
    if (m_filledVertices == m_vertexCount) {
        m_geometryRevision = m_water->revision;
        m_geometryFilling = 0;
    }
    return true;
}

bool WaterPass::ensureLevels(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    const int rows =
        std::max(1, int(m_levels->texels.size() / (std::size_t(kWaterLevelsWidth) * 4)));
    if (!m_sampler) {
        m_sampler.reset(rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                        QRhiSampler::None, QRhiSampler::ClampToEdge,
                                        QRhiSampler::ClampToEdge));
        if (!m_sampler->create())
            return false;
    }
    if (m_levelsTexture && m_levelsRevision == m_levels->revision) {
        m_levelsFilling = 0; // a step that went back to the one shown drops its rows
        return true;
    }
    // Long frames Step 2 (2026-12-20): a step goes up over frames into the back texture, at most
    // the upload budget a frame (whole rows, one at least), from the snapshot's own memory (whole
    // rows: it pads its texels so, no water the flag 0); the step shown stays until it is whole,
    // then the two swap. A newer step part way starts over: it wins. (It was copied twice on the
    // GUI thread, 160 MB at 10M vertices, and went up whole.)
    if (m_levelsFilling != m_levels->revision) {
        if (!m_levelsBack || m_levelsBack->pixelSize() != QSize(kWaterLevelsWidth, rows)) {
            m_levelsBack.reset(
                rhi->newTexture(QRhiTexture::RGBA32F, QSize(kWaterLevelsWidth, rows)));
            if (!m_levelsBack->create())
                return false;
        }
        m_levelsFilling = m_levels->revision;
        m_levelsCursor = 0;
    }
    const qint64 rowBytes = qint64(kWaterLevelsWidth) * 4 * qint64(sizeof(float));
    // The vertices, when they went up this frame, had the budget first: whole rows of what is
    // left, or the next frame.
    const qint64 left = m_uploadBudget - m_stats.uploadedBytes;
    if (m_stats.uploadedBytes > 0 && left < rowBytes)
        return true;
    const int count =
        int(std::clamp<qint64>(std::max(left, rowBytes) / rowBytes, 1, rows - m_levelsCursor));
    QRhiTextureSubresourceUploadDescription piece(QByteArray::fromRawData(
        reinterpret_cast<const char *>(m_levels->texels.data()) + m_levelsCursor * rowBytes,
        qsizetype(count * rowBytes)));
    piece.setSourceSize(QSize(kWaterLevelsWidth, count));
    piece.setDestinationTopLeft(QPoint(0, m_levelsCursor));
    updates->uploadTexture(m_levelsBack.get(), QRhiTextureUploadEntry(0, 0, piece));
    m_levelsCursor += count;
    m_stats.uploadedLevels = true;
    m_stats.uploadedBytes += qint64(count) * rowBytes;
    if (m_levelsCursor < rows)
        return true;
    std::swap(m_levelsTexture, m_levelsBack);
    m_textureRows = rows;
    m_levelsRevision = m_levels->revision;
    m_levelsFilling = 0;
    m_levelsSwapped = true;
    return true;
}

bool WaterPass::ensureUniforms(QRhi *rhi)
{
    const quint32 needed = quint32(m_ranges.size());
    if (!m_uniforms || m_uniformSlots < needed) {
        m_uniformStride = quint32(rhi->ubufAligned(kUniformBytes));
        m_uniformSlots = std::max<quint32>(needed, 4u);
        m_uniforms.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                        m_uniformSlots * m_uniformStride));
        if (!m_uniforms->create())
            return false;
        m_bindingsChanged = true;
    }
    const QRhiShaderResourceBinding bindings[] = {
        QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_uniforms.get(), kUniformBytes),
        QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::VertexStage,
                                                  m_levelsTexture.get(), m_sampler.get())};
    if (!m_bindings || m_bindingsChanged) {
        m_bindings.reset(rhi->newShaderResourceBindings());
        m_bindings->setBindings(std::cbegin(bindings), std::cend(bindings));
        if (!m_bindings->create())
            return false;
        m_bindingsChanged = false;
        m_levelsSwapped = false;
        m_pipeline.reset(); // Built against the bindings' layout.
    } else if (m_levelsSwapped) {
        // Long frames Step 2: the levels' textures swapped: the same layout, the front texture.
        m_bindings->setBindings(std::cbegin(bindings), std::cend(bindings));
        m_bindings->updateResources();
        m_levelsSwapped = false;
    }
    return true;
}

bool WaterPass::ensurePipeline(QRhi *rhi, const FrameContext &frame)
{
    const std::vector<quint32> format = [&] {
        const QVector<quint32> f = frame.descriptor->serializedFormat();
        return std::vector<quint32>(f.cbegin(), f.cend());
    }();
    const int sampleCount = std::max(1, frame.sampleCount);
    if (m_pipeline && frame.descriptor == m_descriptor && format == m_descriptorFormat &&
        sampleCount == m_sampleCount)
        return true;
    m_pipeline.reset();
    m_descriptor = frame.descriptor;
    m_descriptorFormat = format;
    m_sampleCount = sampleCount;

    const QShader vert = loadShader("mesh_water.vert");
    const QShader frag = loadShader("mesh_water.frag");
    if (!vert.isValid() || !frag.isValid())
        return false;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
    pipeline->setShaderStages({{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
    QRhiVertexInputLayout layout;
    layout.setBindings({{kVertexBytes}});
    layout.setAttributes(
        {{0, 0, QRhiVertexInputAttribute::Float3, 0}, {0, 1, QRhiVertexInputAttribute::UInt, 12}});
    pipeline->setVertexInputLayout(layout);
    pipeline->setShaderResourceBindings(m_bindings.get());
    pipeline->setRenderPassDescriptor(frame.descriptor);
    pipeline->setSampleCount(sampleCount);
    // Over the bed and the terrain where it stands above them (reversed depth: nearer is
    // greater); translucent, so it writes no depth and what is under it stays the depth.
    pipeline->setDepthTest(true);
    pipeline->setDepthOp(QRhiGraphicsPipeline::GreaterOrEqual);
    pipeline->setDepthWrite(false);
    pipeline->setCullMode(QRhiGraphicsPipeline::None);
    pipeline->setTargetBlends({premultipliedOver()});
    if (!pipeline->create())
        return false;
    m_pipeline = std::move(pipeline);
    return true;
}

void WaterPass::writeUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates,
                              const FrameContext &frame)
{
    const GlobeRenderer::FrameInput &input = frame.input;
    const CameraView &view = input.view;
    const bool zeroToOne = rhi->isClipDepthZeroToOne();
    const bool yUp = rhi->isYUpInNDC();
    float block[kUniformBytes / sizeof(float)] = {};
    const QMatrix4x4 projection =
        view.projectionMatrix(DepthConvention::Reversed, zeroToOne, !yUp).toFloat();
    std::memcpy(block + 16, projection.constData(), 64);
    const double dpr = std::max(input.devicePixelRatio, 1e-9);
    block[32] = float(frame.pixelSize.width());
    block[33] = float(frame.pixelSize.height());
    block[34] = float(dpr);
    block[35] = view.orthographic ? 1.0f : 0.0f;
    // 36-39: the chunk's up (world) and the height scale; below.
    const WaterSnapshot &water = *m_water;
    block[39] = float(water.heightScale);
    block[40] = float(water.east.x);
    block[41] = float(water.east.y);
    block[42] = float(water.east.z);
    block[43] = float(water.metersPerUnit);
    block[44] = float(water.north.x);
    block[45] = float(water.north.y);
    block[46] = float(water.north.z);
    // 48-49: the chunk's planar offset; below.
    block[50] = float(std::max(0.0, m_look.waves));
    block[51] = float(std::max(0.0, m_look.glint));
    // 52-54: the chunk's up in eye space; below.
    block[55] = float(std::max(1e-3, m_look.clarity));
    putEye(block + 56, view, water.east);
    block[59] = m_look.shoreline ? float(std::max(0.0, m_look.shorelineWidth)) : 0.0f;
    putEye(block + 60, view, water.north);
    block[63] = float(std::clamp(m_look.opacity, 0.0, 1.0));
    // R30: the sun in eye space, as the mesh's cells take it; the body's shading is the
    // hillshade's, the glint the sun's whatever the hillshade.
    {
        const Vec3d up = input.zenith;
        Vec3d north = input.globe ? Vec3d(0.0, 0.0, 1.0) - up * up.z : Vec3d(0.0, 1.0, 0.0);
        if (north.length() < 1e-9)
            north = Vec3d(0.0, 1.0, 0.0);
        north = north.normalized();
        const Vec3d east = north.cross(up);
        const Vec3d local = GlobeRenderer::sunDirection(input);
        putEye(block + 64, view, east * local.x + north * local.y + up * local.z);
        block[67] = input.hillshade ? float(std::clamp(input.shadingStrength, 0.0, 1.0)) : 0.0f;
    }
    putColor(block + 68, m_look.shallow);
    putColor(block + 72, m_look.deep);
    // The ripples: the four waves' directions east, their directions north, their wavenumbers and
    // their steepnesses (the shader takes the four at once), and each one's phase on the clock
    // (deep-water dispersion), wrapped on the CPU so the shader's floats stay exact.
    for (int w = 0; w < 4; ++w) {
        const Wave &wave = kWaves[w];
        const double k = 2.0 * kPi / wave.wavelength;
        const double heading = wave.headingDeg * kPi / 180.0;
        block[76 + w] = float(std::cos(heading));
        block[80 + w] = float(std::sin(heading));
        block[84 + w] = float(k);
        block[88 + w] = float(wave.steepness);
        block[92 + w] = float(wrapped(std::sqrt(kGravity * k) * m_time, 2.0 * kPi));
    }
    // The flow map: two phases a half period apart, each advecting the ripples along the velocity
    // for its age and weighted to vanish as it restarts.
    {
        const double phase0 = wrapped(m_time / kFlowPeriod, 1.0);
        const double phase1 = wrapped(phase0 + 0.5, 1.0);
        const double weight0 = 1.0 - std::abs(2.0 * phase0 - 1.0);
        block[96] = float(phase0 * kFlowPeriod);
        block[97] = float(phase1 * kFlowPeriod);
        block[98] = float(weight0);
        block[99] = float(1.0 - weight0);
    }
    block[100] = float(wrapped(kChopDrift[0] * m_time, kChopPeriod));
    block[101] = float(wrapped(kChopDrift[1] * m_time, kChopPeriod));
    block[102] = float(kChopLength);
    block[103] = float(kChopSlope);
    // R37: the boundary: the minimum depth, the line's width in device pixels, the least opacity;
    // the line's color.
    block[104] = float(std::max(0.0, m_look.minimumDepth));
    block[105] = float(std::max(0.0, m_look.edgeWidth) * dpr);
    block[106] = float(std::clamp(m_look.minimumOpacity, 0.0, 1.0));
    putColor(block + 108, m_look.edgeColor);
    // The cells' depth bias: the water stays over the cells it stands on (the mesh on the
    // terrain, owner 2026-12-08).
    MeshPass::putDepthBias(block + 112, input);
    // R38: the sun's brightness, while the sun lights the water (the hillshade, as block[67]).
    block[116] = input.hillshade ? float(std::max(input.sunBrightness, 0.0)) : 1.0f;
    // The far glitter's twinkle: its clock in turns, wrapped where the noise lattice does.
    block[117] = float(wrapped(kTwinkleRate * m_time, kNoiseCells));
    // The wind's heading (the gusts' drift's): the chop's crests lie across it.
    {
        const double speed = std::hypot(kGustDrift[0], kGustDrift[1]);
        block[118] = float(kGustDrift[0] / speed);
        block[119] = float(kGustDrift[1] / speed);
    }
    // The wind's gusts and the current's roughness and turbidity (mesh_water.frag), the gusts'
    // drift wrapped at the noise lattice's period.
    block[120] = float(wrapped(kGustDrift[0] * m_time, kGustPeriod));
    block[121] = float(wrapped(kGustDrift[1] * m_time, kGustPeriod));
    block[122] = float(kGustCell);
    block[123] = float(kGustContrast);
    block[124] = float(kFlowRoughGain);
    block[125] = float(kFlowRoughSpeed);
    block[126] = float(kTurbidityCell);
    block[127] = float(kTurbidityContrast);
    const Mat4d viewMatrix = view.viewMatrix();
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        const Range &range = m_ranges[c];
        const QMatrix4x4 viewFromAnchor = (viewMatrix * Mat4d::translation(range.anchor)).toFloat();
        std::memcpy(block, viewFromAnchor.constData(), 64);
        block[36] = float(range.up.x);
        block[37] = float(range.up.y);
        block[38] = float(range.up.z);
        block[48] = float(range.planar.x());
        block[49] = float(range.planar.y());
        putEye(block + 52, view, range.up);
        updates->updateDynamicBuffer(m_uniforms.get(), quint32(c) * m_uniformStride, kUniformBytes,
                                     block);
    }
}

void WaterPass::record(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    if (!commands)
        return;
    const QRhiCommandBuffer::VertexInput vertices(m_vertices.get(), 0);
    if (m_drawTable) {
        // The table first (it lies under the water): the part behind the ground, seen through it,
        // then the part in front.
        for (const bool hidden : {true, false}) {
            if (hidden && m_tableGhostAlpha <= 0.0f)
                continue;
            commands->setGraphicsPipeline(hidden ? m_tableHidden.get() : m_tableVisible.get());
            commands->setViewport(QRhiViewport(0.0f, 0.0f, float(frame.pixelSize.width()),
                                               float(frame.pixelSize.height())));
            for (std::size_t c = 0; c < m_ranges.size(); ++c) {
                if (m_ranges[c].vertices == 0)
                    continue;
                const QRhiCommandBuffer::DynamicOffset offset(
                    0, (quint32(c) * 2u + (hidden ? 1u : 0u)) * m_tableUniformStride);
                commands->setShaderResources(m_tableBindings.get(), 1, &offset);
                commands->setVertexInput(0, 1, &vertices);
                commands->draw(m_ranges[c].vertices, 1, m_ranges[c].firstVertex);
            }
        }
    }
    if (!m_draw)
        return;
    commands->setGraphicsPipeline(m_pipeline.get());
    commands->setViewport(
        QRhiViewport(0.0f, 0.0f, float(frame.pixelSize.width()), float(frame.pixelSize.height())));
    const QRhiCommandBuffer::VertexInput vertexInput(m_vertices.get(), 0);
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        if (m_ranges[c].vertices == 0)
            continue;
        const QRhiCommandBuffer::DynamicOffset offset(0, quint32(c) * m_uniformStride);
        commands->setShaderResources(m_bindings.get(), 1, &offset);
        commands->setVertexInput(0, 1, &vertexInput);
        commands->draw(m_ranges[c].vertices, 1, m_ranges[c].firstVertex);
    }
}

} // namespace openswmmvis::scene
