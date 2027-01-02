/**
 * @file      particlepass.cpp
 * @brief     Particle Tracer (3D): the QRhi pass of the trace layers' particles.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/particlepass.h"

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

constexpr quint32 kMarkerBytes = sizeof(NetworkMarker);
constexpr quint32 kPieceBytes = sizeof(MeshStreakPiece);
constexpr quint32 kCellBytes = sizeof(ParticleCellVertex);
constexpr quint32 kUniformBytes = 64 + 3 * 16; ///< The Draw block of mesh_vertex/streak.vert.
constexpr double kDepthBias = 1.0e-4;          ///< Of the depth, toward the eye (the network's).
constexpr double kMaxTanTilt = 8.0;            ///< The slope bias stops growing past this.

QShader loadShader(const char *name)
{
    QFile file(QStringLiteral(":/scene/shaders/%1.qsb").arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
}

/*! \brief What a snapshot draws: particles, release rings and pieces, concentration triangles. */
int drawnIn(const ParticlesSnapshot *particles)
{
    return particles ? particles->count + particles->releasePoints + particles->releasePieces +
                           particles->cellTriangles
                     : 0;
}

/*! \brief Premultiplied source over the target, as the mesh overlays. */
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

} // namespace

ParticlePass::ParticlePass() = default;

ParticlePass::~ParticlePass()
{
    release();
}

void ParticlePass::setParticles(std::shared_ptr<const ParticlesSnapshot> particles)
{
    m_particles = std::move(particles);
}

void ParticlePass::release()
{
    m_cellPipeline.reset();
    m_cells.reset();
    m_cellCapacity = 0;
    m_linePipeline.reset();
    m_pieces.reset();
    m_pieceCapacity = 0;
    m_pipeline.reset();
    m_bindings.reset();
    m_uniforms.reset();
    m_markers.reset();
    m_capacity = 0;
    m_revision = 0;
    m_descriptor = nullptr;
    m_descriptorFormat.clear();
    m_sampleCount = 0;
    m_uniformStride = 0;
    m_uniformSlots = 0;
    m_ranges.clear();
    m_rhi = nullptr;
}

bool ParticlePass::prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame)
{
    m_stats = Stats();
    if (rhi != m_rhi) {
        release();
        m_rhi = rhi;
    }
    if (drawnIn(m_particles.get()) <= 0) {
        m_ranges.clear();
        m_revision = 0;
        return true;
    }
    if (!rhi || !updates || !frame.descriptor)
        return false;

    // The markers and pieces change with every step: an instance buffer each, rewritten in
    // place while it holds them, a range per anchor.
    if (m_revision != m_particles->revision) {
        m_ranges.clear();
        std::vector<NetworkMarker> all;
        all.reserve(std::size_t(m_particles->count + m_particles->releasePoints));
        std::vector<MeshStreakPiece> pieces;
        pieces.reserve(2 * std::size_t(m_particles->releasePieces));
        std::vector<ParticleCellVertex> cells;
        cells.reserve(3 * std::size_t(m_particles->cellTriangles));
        for (const ParticleChunk &chunk : m_particles->chunks) {
            if (chunk.markers.empty() && chunk.releasePoints.empty() &&
                chunk.releaseLines.empty() && chunk.cells.empty())
                continue;
            Range range;
            range.anchor = chunk.anchor;
            range.ringFirst = quint32(all.size());
            range.ringCount = quint32(chunk.releasePoints.size());
            all.insert(all.end(), chunk.releasePoints.cbegin(), chunk.releasePoints.cend());
            range.first = quint32(all.size());
            range.count = quint32(chunk.markers.size());
            all.insert(all.end(), chunk.markers.cbegin(), chunk.markers.cend());
            range.pieceFirst = quint32(pieces.size());
            range.pieceCount =
                quint32(std::min(chunk.releaseCasing.size(), chunk.releaseLines.size()));
            pieces.insert(pieces.end(), chunk.releaseCasing.cbegin(),
                          chunk.releaseCasing.cbegin() + range.pieceCount);
            pieces.insert(pieces.end(), chunk.releaseLines.cbegin(),
                          chunk.releaseLines.cbegin() + range.pieceCount);
            range.cellFirst = quint32(cells.size());
            range.cellCount = quint32(chunk.cells.size() / 3 * 3);
            cells.insert(cells.end(), chunk.cells.cbegin(), chunk.cells.cbegin() + range.cellCount);
            m_ranges.push_back(range);
        }
        if (!all.empty()) {
            if (!m_markers || m_capacity < all.size()) {
                m_capacity = quint32(std::max<std::size_t>(all.size(), 2 * m_capacity));
                m_markers.reset(rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::VertexBuffer,
                                               m_capacity * kMarkerBytes));
                if (!m_markers->create())
                    return false;
            }
            updates->uploadStaticBuffer(m_markers.get(), 0, quint32(all.size()) * kMarkerBytes,
                                        all.data());
        }
        if (!pieces.empty()) {
            if (!m_pieces || m_pieceCapacity < pieces.size()) {
                m_pieceCapacity =
                    quint32(std::max<std::size_t>(pieces.size(), 2 * m_pieceCapacity));
                m_pieces.reset(rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::VertexBuffer,
                                              m_pieceCapacity * kPieceBytes));
                if (!m_pieces->create())
                    return false;
            }
            updates->uploadStaticBuffer(m_pieces.get(), 0, quint32(pieces.size()) * kPieceBytes,
                                        pieces.data());
        }
        if (!cells.empty()) {
            if (!m_cells || m_cellCapacity < cells.size()) {
                m_cellCapacity = quint32(std::max<std::size_t>(cells.size(), 2 * m_cellCapacity));
                m_cells.reset(rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::VertexBuffer,
                                             m_cellCapacity * kCellBytes));
                if (!m_cells->create())
                    return false;
            }
            updates->uploadStaticBuffer(m_cells.get(), 0, quint32(cells.size()) * kCellBytes,
                                        cells.data());
        }
        m_revision = m_particles->revision;
        m_stats.uploaded = true;
    }
    const quint32 needed = quint32(m_ranges.size());
    if (needed == 0)
        return true;

    // One uniform slot per anchor.
    if (!m_uniforms || m_uniformSlots < needed) {
        m_uniformStride = quint32(rhi->ubufAligned(kUniformBytes));
        m_uniformSlots = std::max<quint32>(needed, 4u);
        m_uniforms.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                        m_uniformSlots * m_uniformStride));
        if (!m_uniforms->create())
            return false;
        m_bindings.reset();
    }
    if (!m_bindings) {
        m_bindings.reset(rhi->newShaderResourceBindings());
        m_bindings->setBindings({QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
            0, QRhiShaderResourceBinding::VertexStage, m_uniforms.get(), kUniformBytes)});
        if (!m_bindings->create())
            return false;
        m_pipeline.reset(); // Built against the bindings' layout.
        m_linePipeline.reset();
        m_cellPipeline.reset();
    }

    // The pipeline: on the cells, the water and the terrain (reversed depth: nearer is greater),
    // nothing written, premultiplied over, no culling.
    const std::vector<quint32> format = [&] {
        const QVector<quint32> f = frame.descriptor->serializedFormat();
        return std::vector<quint32>(f.cbegin(), f.cend());
    }();
    const int sampleCount = std::max(1, frame.sampleCount);
    if (frame.descriptor != m_descriptor || format != m_descriptorFormat ||
        sampleCount != m_sampleCount) {
        m_pipeline.reset();
        m_linePipeline.reset();
        m_cellPipeline.reset();
        m_descriptor = frame.descriptor;
        m_descriptorFormat = format;
        m_sampleCount = sampleCount;
    }
    if (!m_pipeline) {
        const QShader vert = loadShader("mesh_vertex.vert");
        const QShader frag = loadShader("network_marker.frag");
        if (!vert.isValid() || !frag.isValid())
            return false;
        QRhiVertexInputLayout layout;
        layout.setBindings({{kMarkerBytes, QRhiVertexInputBinding::PerInstance}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::UNormByte4, 12},
                              {0, 2, QRhiVertexInputAttribute::UNormByte4, 16},
                              {0, 3, QRhiVertexInputAttribute::Float4, 28}});
        std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
        pipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
        pipeline->setVertexInputLayout(layout);
        pipeline->setShaderResourceBindings(m_bindings.get());
        pipeline->setRenderPassDescriptor(frame.descriptor);
        pipeline->setSampleCount(sampleCount);
        pipeline->setDepthTest(true);
        pipeline->setDepthOp(QRhiGraphicsPipeline::GreaterOrEqual);
        pipeline->setDepthWrite(false);
        pipeline->setCullMode(QRhiGraphicsPipeline::None);
        pipeline->setTargetBlends({premultipliedOver()});
        if (!pipeline->create())
            return false;
        m_pipeline = std::move(pipeline);
    }
    if (m_particles->releasePieces > 0 && !m_linePipeline) {
        // The release lines: the water streaks' quads, with the same states as the markers.
        const QShader vert = loadShader("mesh_streak.vert");
        const QShader frag = loadShader("mesh_streak.frag");
        if (!vert.isValid() || !frag.isValid())
            return false;
        QRhiVertexInputLayout layout;
        layout.setBindings({{kPieceBytes, QRhiVertexInputBinding::PerInstance}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::Float3, 12},
                              {0, 2, QRhiVertexInputAttribute::UNormByte4, 24},
                              {0, 3, QRhiVertexInputAttribute::UNormByte4, 28},
                              {0, 4, QRhiVertexInputAttribute::Float2, 32}});
        std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
        pipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
        pipeline->setVertexInputLayout(layout);
        pipeline->setShaderResourceBindings(m_bindings.get());
        pipeline->setRenderPassDescriptor(frame.descriptor);
        pipeline->setSampleCount(sampleCount);
        pipeline->setDepthTest(true);
        pipeline->setDepthOp(QRhiGraphicsPipeline::GreaterOrEqual);
        pipeline->setDepthWrite(false);
        pipeline->setCullMode(QRhiGraphicsPipeline::None);
        pipeline->setTargetBlends({premultipliedOver()});
        if (!pipeline->create())
            return false;
        m_linePipeline = std::move(pipeline);
    }
    if (m_particles->cellTriangles > 0 && !m_cellPipeline) {
        // The concentration's cells: plain triangles, with the same states as the markers.
        const QShader vert = loadShader("particle_cells.vert");
        const QShader frag = loadShader("particle_cells.frag");
        if (!vert.isValid() || !frag.isValid())
            return false;
        QRhiVertexInputLayout layout;
        layout.setBindings({{kCellBytes}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::UNormByte4, 12}});
        std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
        pipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
        pipeline->setVertexInputLayout(layout);
        pipeline->setShaderResourceBindings(m_bindings.get());
        pipeline->setRenderPassDescriptor(frame.descriptor);
        pipeline->setSampleCount(sampleCount);
        pipeline->setDepthTest(true);
        pipeline->setDepthOp(QRhiGraphicsPipeline::GreaterOrEqual);
        pipeline->setDepthWrite(false);
        pipeline->setCullMode(QRhiGraphicsPipeline::None);
        pipeline->setTargetBlends({premultipliedOver()});
        if (!pipeline->create())
            return false;
        m_cellPipeline = std::move(pipeline);
    }

    // The uniforms, as the mesh overlays take them.
    const GlobeRenderer::FrameInput &input = frame.input;
    const CameraView &view = input.view;
    const bool zeroToOne = rhi->isClipDepthZeroToOne();
    const bool yUp = rhi->isYUpInNDC();
    float block[kUniformBytes / sizeof(float)] = {};
    block[16] = float(frame.pixelSize.width());
    block[17] = float(frame.pixelSize.height());
    block[18] = float(input.devicePixelRatio);
    block[19] = yUp ? 1.0f : -1.0f;
    block[20] = view.orthographic ? 0.0f : float(kDepthBias);
    const double depthRange = std::max(view.farPlane - view.nearPlane, 1e-9);
    block[21] =
        view.orthographic
            ? float(kDepthBias * std::max(input.range, MeshPass::kOrthoBiasShare * depthRange) /
                    depthRange)
            : 0.0f;
    block[23] = view.orthographic ? -1.0f : float(view.nearPlane * 1.001);
    const double cosTilt = std::clamp(-view.forward.dot(input.zenith), 0.0, 1.0);
    const double tanTilt =
        std::min(std::sqrt(1.0 - cosTilt * cosTilt) / std::max(cosTilt, 1e-9), kMaxTanTilt);
    const double pixelsPerUnit = view.pixelsPerUnitAt(1.0) * std::max(input.devicePixelRatio, 1e-9);
    block[24] = float(1.0 + tanTilt);
    block[25] = pixelsPerUnit > 0.0 ? float(1.0 / pixelsPerUnit) : 0.0f;
    block[27] =
        view.orthographic ? float(1.0 / std::max(view.farPlane - view.nearPlane, 1e-9)) : 0.0f;
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        const QMatrix4x4 mvp =
            view.clipFromAnchor(m_ranges[c].anchor, DepthConvention::Reversed, zeroToOne, !yUp);
        std::memcpy(block, mvp.constData(), 64);
        updates->updateDynamicBuffer(m_uniforms.get(), quint32(c) * m_uniformStride, kUniformBytes,
                                     block);
    }
    m_stats.chunks = int(m_ranges.size());
    m_stats.markers = m_particles->count;
    m_stats.releasePieces = m_particles->releasePieces;
    m_stats.releasePoints = m_particles->releasePoints;
    m_stats.cellTriangles = m_particles->cellTriangles;
    return true;
}

void ParticlePass::record(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    if (!commands || !m_pipeline || m_ranges.empty() || drawnIn(m_particles.get()) <= 0)
        return;
    const QRhiViewport viewport(0.0f, 0.0f, float(frame.pixelSize.width()),
                                float(frame.pixelSize.height()));
    // Draws \p count instances of \p buffer from \p first with chunk \p c's uniform slot.
    const auto draw = [&](std::size_t c, QRhiBuffer *buffer, quint32 bytes, quint32 first,
                          quint32 count) {
        if (count == 0)
            return;
        const QRhiCommandBuffer::DynamicOffset offset(0, quint32(c) * m_uniformStride);
        // The resources before the vertex input: Metal places the vertex buffers after the bound
        // resources' highest binding.
        commands->setShaderResources(m_bindings.get(), 1, &offset);
        const QRhiCommandBuffer::VertexInput input(buffer, first * bytes);
        commands->setVertexInput(0, 1, &input);
        commands->draw(6, count);
    };
    // The concentration under everything else: each chunk's triangles.
    if (m_cells && m_cellPipeline) {
        commands->setGraphicsPipeline(m_cellPipeline.get());
        commands->setViewport(viewport);
        for (std::size_t c = 0; c < m_ranges.size(); ++c) {
            if (m_ranges[c].cellCount == 0)
                continue;
            const QRhiCommandBuffer::DynamicOffset offset(0, quint32(c) * m_uniformStride);
            commands->setShaderResources(m_bindings.get(), 1, &offset);
            const QRhiCommandBuffer::VertexInput input(m_cells.get(),
                                                       m_ranges[c].cellFirst * kCellBytes);
            commands->setVertexInput(0, 1, &input);
            commands->draw(m_ranges[c].cellCount);
        }
    }
    // The release lines under the markers: every casing, then every line, so a casing never
    // covers a line where two chunks meet.
    if (m_pieces && m_linePipeline) {
        commands->setGraphicsPipeline(m_linePipeline.get());
        commands->setViewport(viewport);
        for (std::size_t c = 0; c < m_ranges.size(); ++c)
            draw(c, m_pieces.get(), kPieceBytes, m_ranges[c].pieceFirst, m_ranges[c].pieceCount);
        for (std::size_t c = 0; c < m_ranges.size(); ++c)
            draw(c, m_pieces.get(), kPieceBytes, m_ranges[c].pieceFirst + m_ranges[c].pieceCount,
                 m_ranges[c].pieceCount);
    }
    if (!m_markers)
        return;
    commands->setGraphicsPipeline(m_pipeline.get());
    commands->setViewport(viewport);
    for (std::size_t c = 0; c < m_ranges.size(); ++c)
        draw(c, m_markers.get(), kMarkerBytes, m_ranges[c].ringFirst, m_ranges[c].ringCount);
    for (std::size_t c = 0; c < m_ranges.size(); ++c)
        draw(c, m_markers.get(), kMarkerBytes, m_ranges[c].first, m_ranges[c].count);
}

} // namespace openswmmvis::scene
