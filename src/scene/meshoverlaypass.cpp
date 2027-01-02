/**
 * @file      meshoverlaypass.cpp
 * @brief     The QRhi pass of what lies on a 2D mesh in 3D: its vertex markers (P5.8a),
 *            velocity arrows (P5.8b) and flow streaks (P5.8c).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/meshoverlaypass.h"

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
constexpr quint32 kArrowCornerBytes = sizeof(MeshArrowVertex);
constexpr quint32 kStreakPieceBytes = sizeof(MeshStreakPiece);
constexpr quint32 kUniformBytes = 64 + 3 * 16; ///< The Draw block (mesh_vertex/arrow/streak).
constexpr double kDepthBias = 1.0e-4;          ///< Of the depth, toward the eye (the network's).
constexpr double kMaxTanTilt = 8.0;            ///< The slope bias stops growing past this.

QShader loadShader(const char *name)
{
    QFile file(QStringLiteral(":/scene/shaders/%1.qsb").arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
}

/*! \brief Premultiplied source over the target, as the network and the haze. */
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

/*!
 * \brief A pipeline of the pass: on the cells and the terrain (reversed depth: nearer is
 *        greater), nothing written, premultiplied over, no culling. Null when it cannot be made.
 */
std::unique_ptr<QRhiGraphicsPipeline>
makePipeline(QRhi *rhi, const char *vertex, const char *fragment,
             const QRhiVertexInputLayout &layout, QRhiShaderResourceBindings *bindings,
             QRhiRenderPassDescriptor *descriptor, int sampleCount)
{
    const QShader vert = loadShader(vertex);
    const QShader frag = loadShader(fragment);
    if (!vert.isValid() || !frag.isValid())
        return nullptr;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
    pipeline->setShaderStages({{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
    pipeline->setVertexInputLayout(layout);
    pipeline->setShaderResourceBindings(bindings);
    pipeline->setRenderPassDescriptor(descriptor);
    pipeline->setSampleCount(sampleCount);
    pipeline->setDepthTest(true);
    pipeline->setDepthOp(QRhiGraphicsPipeline::GreaterOrEqual);
    pipeline->setDepthWrite(false);
    pipeline->setCullMode(QRhiGraphicsPipeline::None);
    pipeline->setTargetBlends({premultipliedOver()});
    return pipeline->create() ? std::move(pipeline) : nullptr;
}

} // namespace

MeshOverlayPass::MeshOverlayPass() = default;

MeshOverlayPass::~MeshOverlayPass()
{
    release();
}

void MeshOverlayPass::setVertices(std::shared_ptr<const MeshVerticesSnapshot> vertices)
{
    m_vertices = std::move(vertices);
}

void MeshOverlayPass::setArrows(std::shared_ptr<const MeshArrowsSnapshot> arrows)
{
    m_arrows = std::move(arrows);
}

void MeshOverlayPass::setStreaks(std::shared_ptr<const MeshStreaksSnapshot> streaks)
{
    m_streaks = std::move(streaks);
}

void MeshOverlayPass::release()
{
    m_pipeline.reset();
    m_arrowPipeline.reset();
    m_streakPipeline.reset();
    m_streakPieces.reset();
    m_streakCapacity = 0;
    m_streakRevision = 0;
    m_streakRanges.clear();
    m_bindings.reset();
    m_uniforms.reset();
    m_markers.reset();
    m_arrowCorners.reset();
    m_markerRevision = 0;
    m_arrowRevision = 0;
    m_descriptor = nullptr;
    m_descriptorFormat.clear();
    m_sampleCount = 0;
    m_uniformStride = 0;
    m_uniformSlots = 0;
    m_ranges.clear();
    m_arrowRanges.clear();
    m_rhi = nullptr;
}

bool MeshOverlayPass::prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates,
                              const FrameContext &frame)
{
    m_stats = Stats();
    if (rhi != m_rhi) {
        release();
        m_rhi = rhi;
    }
    const bool markers = m_vertices && m_vertices->count > 0;
    const bool arrows = m_arrows && m_arrows->count > 0;
    const bool streaks = m_streaks && m_streaks->pieces > 0;
    if (!markers) {
        m_ranges.clear();
        m_markerRevision = 0;
    }
    if (!arrows) {
        m_arrowRanges.clear();
        m_arrowRevision = 0;
    }
    if (!streaks) {
        m_streakRanges.clear();
        m_streakRevision = 0;
    }
    if (!markers && !arrows && !streaks)
        return true;
    if (!rhi || !updates || !frame.descriptor)
        return false;

    // The markers: one instance buffer, a range per anchor.
    if (markers && (!m_markers || m_markerRevision != m_vertices->revision)) {
        m_markers.reset();
        m_ranges.clear();
        std::vector<NetworkMarker> all;
        all.reserve(std::size_t(m_vertices->count));
        for (const MeshMarkerChunk &chunk : m_vertices->chunks) {
            if (chunk.markers.empty())
                continue;
            m_ranges.push_back({chunk.anchor, quint32(all.size()), quint32(chunk.markers.size())});
            all.insert(all.end(), chunk.markers.cbegin(), chunk.markers.cend());
        }
        if (!all.empty()) {
            m_markers.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                           quint32(all.size()) * kMarkerBytes));
            if (!m_markers->create())
                return false;
            updates->uploadStaticBuffer(m_markers.get(), all.data());
            m_markerRevision = m_vertices->revision;
            m_stats.uploadedMarkers = true;
        }
    }

    // The arrows: one vertex buffer of their corners, a range per anchor.
    if (arrows && (!m_arrowCorners || m_arrowRevision != m_arrows->revision)) {
        m_arrowCorners.reset();
        m_arrowRanges.clear();
        std::vector<MeshArrowVertex> all;
        all.reserve(std::size_t(m_arrows->count) * kMeshArrowCorners);
        for (const MeshArrowChunk &chunk : m_arrows->chunks) {
            if (chunk.vertices.empty())
                continue;
            m_arrowRanges.push_back(
                {chunk.anchor, quint32(all.size()), quint32(chunk.vertices.size())});
            all.insert(all.end(), chunk.vertices.cbegin(), chunk.vertices.cend());
        }
        if (!all.empty()) {
            m_arrowCorners.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                                quint32(all.size()) * kArrowCornerBytes));
            if (!m_arrowCorners->create())
                return false;
            updates->uploadStaticBuffer(m_arrowCorners.get(), all.data());
            m_arrowRevision = m_arrows->revision;
            m_stats.uploadedArrows = true;
        }
    }

    // P5.8c: the streaks change every tick: one buffer, rewritten in place while it holds them.
    if (streaks && (!m_streakPieces || m_streakRevision != m_streaks->revision)) {
        m_streakRanges.clear();
        std::vector<MeshStreakPiece> all;
        all.reserve(std::size_t(m_streaks->pieces));
        for (const MeshStreakChunk &chunk : m_streaks->chunks) {
            if (chunk.pieces.empty())
                continue;
            m_streakRanges.push_back(
                {chunk.anchor, quint32(all.size()), quint32(chunk.pieces.size())});
            all.insert(all.end(), chunk.pieces.cbegin(), chunk.pieces.cend());
        }
        if (!all.empty()) {
            if (!m_streakPieces || m_streakCapacity < all.size()) {
                m_streakCapacity = quint32(std::max<std::size_t>(all.size(), 2 * m_streakCapacity));
                m_streakPieces.reset(rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::VertexBuffer,
                                                    m_streakCapacity * kStreakPieceBytes));
                if (!m_streakPieces->create())
                    return false;
            }
            updates->uploadStaticBuffer(m_streakPieces.get(), 0,
                                        quint32(all.size()) * kStreakPieceBytes, all.data());
            m_streakRevision = m_streaks->revision;
            m_stats.uploadedStreaks = true;
        }
    }

    // One uniform slot per anchor: the markers', the arrows', then the streaks'.
    const quint32 needed = quint32(m_ranges.size() + m_arrowRanges.size() + m_streakRanges.size());
    if (needed == 0)
        return true;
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
        m_arrowPipeline.reset();
        m_streakPipeline.reset();
    }

    // The pipelines.
    const std::vector<quint32> format = [&] {
        const QVector<quint32> f = frame.descriptor->serializedFormat();
        return std::vector<quint32>(f.cbegin(), f.cend());
    }();
    const int sampleCount = std::max(1, frame.sampleCount);
    if (frame.descriptor != m_descriptor || format != m_descriptorFormat ||
        sampleCount != m_sampleCount) {
        m_pipeline.reset();
        m_arrowPipeline.reset();
        m_streakPipeline.reset();
        m_descriptor = frame.descriptor;
        m_descriptorFormat = format;
        m_sampleCount = sampleCount;
    }
    if (!m_ranges.empty() && !m_pipeline) {
        QRhiVertexInputLayout layout;
        layout.setBindings({{kMarkerBytes, QRhiVertexInputBinding::PerInstance}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::UNormByte4, 12},
                              {0, 2, QRhiVertexInputAttribute::UNormByte4, 16},
                              {0, 3, QRhiVertexInputAttribute::Float4, 28}});
        m_pipeline = makePipeline(rhi, "mesh_vertex.vert", "network_marker.frag", layout,
                                  m_bindings.get(), frame.descriptor, sampleCount);
        if (!m_pipeline)
            return false;
    }
    if (!m_arrowRanges.empty() && !m_arrowPipeline) {
        QRhiVertexInputLayout layout;
        layout.setBindings({{kArrowCornerBytes}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::UNormByte4, 12}});
        m_arrowPipeline = makePipeline(rhi, "mesh_arrow.vert", "mesh_arrow.frag", layout,
                                       m_bindings.get(), frame.descriptor, sampleCount);
        if (!m_arrowPipeline)
            return false;
    }
    if (!m_streakRanges.empty() && !m_streakPipeline) {
        QRhiVertexInputLayout layout;
        layout.setBindings({{kStreakPieceBytes, QRhiVertexInputBinding::PerInstance}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::Float3, 12},
                              {0, 2, QRhiVertexInputAttribute::UNormByte4, 24},
                              {0, 3, QRhiVertexInputAttribute::UNormByte4, 28},
                              {0, 4, QRhiVertexInputAttribute::Float2, 32}});
        m_streakPipeline = makePipeline(rhi, "mesh_streak.vert", "mesh_streak.frag", layout,
                                        m_bindings.get(), frame.descriptor, sampleCount);
        if (!m_streakPipeline)
            return false;
    }

    // The uniforms, as the network's glyphs take them.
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
    // Orthographic: over at least MeshPass's share of the depth range, as the cells under these
    // take theirs (twice the cells' bias, so the markers and arrows stay over them).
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
    for (std::size_t c = 0; c < std::size_t(needed); ++c) {
        const std::size_t arrowsFrom = m_ranges.size();
        const std::size_t streaksFrom = arrowsFrom + m_arrowRanges.size();
        const Vec3d &anchor = c < arrowsFrom    ? m_ranges[c].anchor
                              : c < streaksFrom ? m_arrowRanges[c - arrowsFrom].anchor
                                                : m_streakRanges[c - streaksFrom].anchor;
        const QMatrix4x4 mvp =
            view.clipFromAnchor(anchor, DepthConvention::Reversed, zeroToOne, !yUp);
        std::memcpy(block, mvp.constData(), 64);
        updates->updateDynamicBuffer(m_uniforms.get(), quint32(c) * m_uniformStride, kUniformBytes,
                                     block);
    }
    m_stats.chunks = int(m_ranges.size());
    m_stats.markers = markers ? m_vertices->count : 0;
    m_stats.arrowChunks = int(m_arrowRanges.size());
    m_stats.arrows = arrows ? m_arrows->count : 0;
    m_stats.streakChunks = int(m_streakRanges.size());
    m_stats.streakPieces = streaks ? m_streaks->pieces : 0;
    return true;
}

void MeshOverlayPass::record(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    if (!commands)
        return;
    const QRhiViewport viewport(0.0f, 0.0f, float(frame.pixelSize.width()),
                                float(frame.pixelSize.height()));
    // The arrows lie on the water; the markers draw over them.
    if (m_arrowCorners && m_arrowPipeline && !m_arrowRanges.empty() && m_arrows &&
        m_arrows->count > 0) {
        commands->setGraphicsPipeline(m_arrowPipeline.get());
        commands->setViewport(viewport);
        for (std::size_t c = 0; c < m_arrowRanges.size(); ++c) {
            const QRhiCommandBuffer::DynamicOffset offset(0, quint32(m_ranges.size() + c) *
                                                                 m_uniformStride);
            // The resources before the vertex input: Metal places the vertex buffers after the
            // bound resources' highest binding.
            commands->setShaderResources(m_bindings.get(), 1, &offset);
            const QRhiCommandBuffer::VertexInput input(m_arrowCorners.get(), 0);
            commands->setVertexInput(0, 1, &input);
            commands->draw(m_arrowRanges[c].count, 1, m_arrowRanges[c].first, 0);
        }
    }
    // P5.8c: the streaks over the arrows, under the markers.
    if (m_streakPieces && m_streakPipeline && !m_streakRanges.empty() && m_streaks &&
        m_streaks->pieces > 0) {
        commands->setGraphicsPipeline(m_streakPipeline.get());
        commands->setViewport(viewport);
        const quint32 first = quint32(m_ranges.size() + m_arrowRanges.size());
        for (std::size_t c = 0; c < m_streakRanges.size(); ++c) {
            const QRhiCommandBuffer::DynamicOffset offset(0,
                                                          (first + quint32(c)) * m_uniformStride);
            commands->setShaderResources(m_bindings.get(), 1, &offset);
            const QRhiCommandBuffer::VertexInput input(m_streakPieces.get(),
                                                       m_streakRanges[c].first * kStreakPieceBytes);
            commands->setVertexInput(0, 1, &input);
            commands->draw(6, m_streakRanges[c].count);
        }
    }
    if (m_markers && m_pipeline && !m_ranges.empty() && m_vertices && m_vertices->count > 0) {
        commands->setGraphicsPipeline(m_pipeline.get());
        commands->setViewport(viewport);
        for (std::size_t c = 0; c < m_ranges.size(); ++c) {
            const QRhiCommandBuffer::DynamicOffset offset(0, quint32(c) * m_uniformStride);
            commands->setShaderResources(m_bindings.get(), 1, &offset);
            const QRhiCommandBuffer::VertexInput input(m_markers.get(),
                                                       m_ranges[c].first * kMarkerBytes);
            commands->setVertexInput(0, 1, &input);
            commands->draw(6, m_ranges[c].count);
        }
    }
}

} // namespace openswmmvis::scene
