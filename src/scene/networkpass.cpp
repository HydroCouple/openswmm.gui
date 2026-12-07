/**
 * @file      networkpass.cpp
 * @brief     Draws the model's network on the globe: subcatchment outlines, links and node glyphs,
 *            with the selection on top.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/networkpass.h"

#include "scene/geoframe.h"
#include "scene/globerenderer.h"

#include <QFile>
#include <QMatrix4x4>

#include <rhi/qrhi.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace openswmmvis::scene
{

namespace
{

constexpr quint32 kSegmentBytes = sizeof(NetworkSegment);
constexpr quint32 kMarkerBytes = sizeof(NetworkMarker);
constexpr quint32 kFlagBytes = sizeof(float);
constexpr quint32 kUniformBytes = 64 + 3 * 16; ///< network_*.vert's Draw block.

QShader loadShader(const char *name)
{
    QFile file(QStringLiteral(":/scene/shaders/%1.qsb").arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
}

/*! \brief Premultiplied source over the target, as the haze. */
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
 * \brief Whether every point within \p reach of the surface under \p anchor is beyond the horizon.
 * \details Drawn on top, a chunk beyond the horizon would show through the globe. The anchor is a
 *          cell center, not a surface point, so the test is made at the ellipsoid point under it
 *          and widened by the reach: a surface point is visible when the eye is above its tangent
 *          plane (parallel rays: when its normal faces the view), and across the reach the plane
 *          turns by at most reach / kLeastCurvatureRadius.
 */
bool beyondHorizon(const CameraView &view, const Vec3d &anchor, double reach)
{
    constexpr double kLeastCurvatureRadius =
        GeoFrame::kSemiMajor * (1.0 - GeoFrame::kEccentricity2); // Meridional, at the equator.
    const GeoPoint under = GeoFrame::geodeticFromEcef(anchor);
    const Vec3d normal = GeoFrame::normalAt(under.lon, under.lat);
    reach += std::abs(under.height);
    if (view.orthographic)
        return normal.dot(-view.forward) + reach / kLeastCurvatureRadius < 0.0;
    const Vec3d toEye = view.eye - anchor;
    const double overPlane = toEye.dot(normal) + under.height;
    return overPlane + reach * (1.0 + (toEye.length() + 2.0 * reach) / kLeastCurvatureRadius) < 0.0;
}

} // namespace

NetworkPass::NetworkPass() = default;

NetworkPass::~NetworkPass()
{
    release();
}

void NetworkPass::setNetwork(std::shared_ptr<const NetworkSnapshot> network)
{
    m_network = std::move(network);
}

void NetworkPass::setSelection(std::shared_ptr<const SelectionSnapshot> selection)
{
    m_selection = std::move(selection);
}

void NetworkPass::release()
{
    m_linePipeline.reset();
    m_markerPipeline.reset();
    m_bindings.reset();
    m_uniforms.reset();
    m_markerFlags.reset();
    m_segmentFlags.reset();
    m_markers.reset();
    m_segments.reset();
    m_uniformStride = 0;
    m_uniformSlots = 0;
    m_ranges.clear();
    m_segmentCount = 0;
    m_markerCount = 0;
    m_selectedCount = 0;
    m_geometryRevision = 0;
    m_flagsRevision = 0;
    m_flagsNetwork = 0;
    m_descriptor = nullptr;
    m_descriptorFormat.clear();
    m_sampleCount = 0;
    m_rhi = nullptr;
    m_draw = false;
}

bool NetworkPass::prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame)
{
    m_stats = Stats();
    m_draw = false;
    if (rhi != m_rhi) {
        release();
        m_rhi = rhi;
    }
    if (!m_network || (m_network->segmentCount() == 0 && m_network->markerCount() == 0))
        return true;
    if (!rhi || !updates || !frame.descriptor)
        return false;
    if (!ensureGeometry(rhi, updates))
        return false;
    writeFlags(updates);
    if (!ensureUniforms(rhi, quint32(m_ranges.size()) * 2))
        return false;
    if (!ensurePipelines(rhi, frame))
        return false;
    writeUniforms(rhi, updates, frame);
    m_stats.chunks = int(m_ranges.size());
    m_stats.segments = int(m_segmentCount);
    m_stats.markers = int(m_markerCount);
    m_stats.selected = m_selectedCount;
    m_draw = true;
    return true;
}

bool NetworkPass::ensureGeometry(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    if (m_geometryRevision == m_network->revision)
        return true;
    m_geometryRevision = 0;
    m_flagsRevision = 0;
    m_flagsNetwork = 0;
    m_segments.reset();
    m_markers.reset();
    m_segmentFlags.reset();
    m_markerFlags.reset();

    std::vector<NetworkSegment> segments;
    std::vector<NetworkMarker> markers;
    segments.reserve(m_network->segmentCount());
    markers.reserve(m_network->markerCount());
    m_ranges.clear();
    m_ranges.reserve(m_network->chunks.size());
    for (const NetworkChunk &chunk : m_network->chunks) {
        Range range;
        range.firstSegment = quint32(segments.size());
        range.outlines = quint32(std::min(chunk.outlineSegments, chunk.segments.size()));
        range.segments = quint32(chunk.segments.size());
        range.firstMarker = quint32(markers.size());
        range.markers = quint32(chunk.markers.size());
        segments.insert(segments.end(), chunk.segments.cbegin(), chunk.segments.cend());
        markers.insert(markers.end(), chunk.markers.cbegin(), chunk.markers.cend());
        m_ranges.push_back(range);
    }
    m_segmentCount = quint32(segments.size());
    m_markerCount = quint32(markers.size());

    if (m_segmentCount > 0) {
        m_segments.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                        m_segmentCount * kSegmentBytes));
        m_segmentFlags.reset(rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::VertexBuffer,
                                            m_segmentCount * kFlagBytes));
        if (!m_segments->create() || !m_segmentFlags->create())
            return false;
        updates->uploadStaticBuffer(m_segments.get(), segments.data());
    }
    if (m_markerCount > 0) {
        m_markers.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                       m_markerCount * kMarkerBytes));
        m_markerFlags.reset(rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::VertexBuffer,
                                           m_markerCount * kFlagBytes));
        if (!m_markers->create() || !m_markerFlags->create())
            return false;
        updates->uploadStaticBuffer(m_markers.get(), markers.data());
    }
    m_geometryRevision = m_network->revision;
    m_stats.uploadedGeometry = true;
    return true;
}

void NetworkPass::writeFlags(QRhiResourceUpdateBatch *updates)
{
    const bool matches = m_selection && m_selection->networkRevision == m_network->revision;
    const quint64 revision = matches ? m_selection->revision : 0;
    if (m_flagsNetwork == m_network->revision && m_flagsRevision == revision)
        return;
    std::vector<float> segmentFlags(m_segmentCount, 0.0f);
    std::vector<float> markerFlags(m_markerCount, 0.0f);
    int selected = 0;
    if (matches) {
        const std::vector<quint8> &flags = m_selection->flags;
        const auto isSelected = [&](quint32 feature) {
            return feature < flags.size() && flags[feature] != 0;
        };
        std::size_t s = 0;
        std::size_t m = 0;
        for (const NetworkChunk &chunk : m_network->chunks) {
            for (const quint32 feature : chunk.segmentFeatures) {
                if (s < segmentFlags.size() && isSelected(feature)) {
                    segmentFlags[s] = 1.0f;
                    ++selected;
                }
                ++s;
            }
            for (const quint32 feature : chunk.markerFeatures) {
                if (m < markerFlags.size() && isSelected(feature)) {
                    markerFlags[m] = 1.0f;
                    ++selected;
                }
                ++m;
            }
        }
    }
    if (m_segmentFlags)
        updates->uploadStaticBuffer(m_segmentFlags.get(), segmentFlags.data());
    if (m_markerFlags)
        updates->uploadStaticBuffer(m_markerFlags.get(), markerFlags.data());
    m_selectedCount = selected;
    m_flagsNetwork = m_network->revision;
    m_flagsRevision = revision;
    m_stats.uploadedFlags = true;
}

bool NetworkPass::ensureUniforms(QRhi *rhi, quint32 needed)
{
    if (m_uniforms && m_bindings && needed <= m_uniformSlots)
        return true;
    m_uniformStride = quint32(rhi->ubufAligned(kUniformBytes));
    const quint32 capacity = std::max({needed, m_uniformSlots * 2, 8u});
    m_uniforms.reset(
        rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, capacity * m_uniformStride));
    m_uniformSlots = 0;
    if (!m_uniforms->create())
        return false;
    // A new buffer needs new bindings, and the pipelines are rebuilt against them.
    m_linePipeline.reset();
    m_markerPipeline.reset();
    m_bindings.reset(rhi->newShaderResourceBindings());
    m_bindings->setBindings({QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
        0, QRhiShaderResourceBinding::VertexStage, m_uniforms.get(), kUniformBytes)});
    if (!m_bindings->create())
        return false;
    m_uniformSlots = capacity;
    return true;
}

bool NetworkPass::ensurePipelines(QRhi *rhi, const FrameContext &frame)
{
    const std::vector<quint32> format = [&] {
        const QVector<quint32> f = frame.descriptor->serializedFormat();
        return std::vector<quint32>(f.cbegin(), f.cend());
    }();
    const int sampleCount = std::max(1, frame.sampleCount);
    if (m_linePipeline && m_markerPipeline && frame.descriptor == m_descriptor &&
        format == m_descriptorFormat && sampleCount == m_sampleCount)
        return true;
    m_linePipeline.reset();
    m_markerPipeline.reset();
    m_descriptor = frame.descriptor;
    m_descriptorFormat = format;
    m_sampleCount = sampleCount;

    const QShader lineVert = loadShader("network_line.vert");
    const QShader lineFrag = loadShader("network_line.frag");
    const QShader markerVert = loadShader("network_marker.vert");
    const QShader markerFrag = loadShader("network_marker.frag");
    if (!lineVert.isValid() || !lineFrag.isValid() || !markerVert.isValid() ||
        !markerFrag.isValid())
        return false;

    const auto common = [&](QRhiGraphicsPipeline *pipeline) {
        pipeline->setShaderResourceBindings(m_bindings.get());
        pipeline->setRenderPassDescriptor(frame.descriptor);
        pipeline->setSampleCount(sampleCount);
        // Plan D14 (owner, 2026-12-07): without a terrain the network sits on top of the surface,
        // so there is no depth test against the tiles (a line's quad carries its center's depth
        // across its width, and in a tilted view the surface under it is nearer by metres, which
        // cut every line and glyph in half). Chunks beyond the eye's horizon are skipped instead
        // (writeUniforms). With a terrain (P3) the test returns with a slope-scaled bias. Nothing
        // is written, so later passes still see the tiles' depth.
        pipeline->setDepthTest(false);
        pipeline->setDepthWrite(false);
        pipeline->setTargetBlends({premultipliedOver()});
    };

    std::unique_ptr<QRhiGraphicsPipeline> lines(rhi->newGraphicsPipeline());
    lines->setShaderStages(
        {{QRhiShaderStage::Vertex, lineVert}, {QRhiShaderStage::Fragment, lineFrag}});
    QRhiVertexInputLayout lineLayout;
    lineLayout.setBindings({{kSegmentBytes, QRhiVertexInputBinding::PerInstance},
                            {kFlagBytes, QRhiVertexInputBinding::PerInstance}});
    lineLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::Float3, 12},
                              {0, 2, QRhiVertexInputAttribute::UNormByte4, 24},
                              {0, 3, QRhiVertexInputAttribute::UNormByte4, 28},
                              {0, 4, QRhiVertexInputAttribute::Float4, 32},
                              {1, 5, QRhiVertexInputAttribute::Float, 0}});
    lines->setVertexInputLayout(lineLayout);
    common(lines.get());

    std::unique_ptr<QRhiGraphicsPipeline> markers(rhi->newGraphicsPipeline());
    markers->setShaderStages(
        {{QRhiShaderStage::Vertex, markerVert}, {QRhiShaderStage::Fragment, markerFrag}});
    QRhiVertexInputLayout markerLayout;
    markerLayout.setBindings({{kMarkerBytes, QRhiVertexInputBinding::PerInstance},
                              {kFlagBytes, QRhiVertexInputBinding::PerInstance}});
    markerLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                                {0, 1, QRhiVertexInputAttribute::UNormByte4, 12},
                                {0, 2, QRhiVertexInputAttribute::UNormByte4, 16},
                                {0, 3, QRhiVertexInputAttribute::UNormByte4, 20},
                                {0, 4, QRhiVertexInputAttribute::UNormByte4, 24},
                                {0, 5, QRhiVertexInputAttribute::Float4, 28},
                                {1, 6, QRhiVertexInputAttribute::Float, 0}});
    markers->setVertexInputLayout(markerLayout);
    common(markers.get());

    if (!lines->create() || !markers->create())
        return false;
    m_linePipeline = std::move(lines);
    m_markerPipeline = std::move(markers);
    return true;
}

void NetworkPass::writeUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates,
                                const FrameContext &frame)
{
    const GlobeRenderer::FrameInput &input = frame.input;
    const CameraView &view = input.view;
    const bool zeroToOne = rhi->isClipDepthZeroToOne();
    const bool yUp = rhi->isYUpInNDC();
    // Perspective (reversed, infinite far): depth = near / distance, so a share of the depth is a
    // share of the distance at any range. Orthographic depth is linear in the distance: the same
    // share of the eye's range, as depth.
    float relativeBias = float(kDepthBias);
    float additiveBias = 0.0f;
    float leastW = float(view.nearPlane * 1.001);
    if (view.orthographic) {
        relativeBias = 0.0f;
        additiveBias =
            float(kDepthBias * input.range / std::max(view.farPlane - view.nearPlane, 1e-9));
        leastW = -1.0f;
    }

    float block[kUniformBytes / sizeof(float)] = {};
    block[16] = float(frame.pixelSize.width());
    block[17] = float(frame.pixelSize.height());
    block[18] = float(input.devicePixelRatio);
    block[19] = yUp ? 1.0f : -1.0f;
    block[20] = relativeBias;
    block[21] = additiveBias;
    block[23] = leastW;
    block[25] = kCasingWidth;
    // A chunk's content lies in its kAnchorSpan cell, plus the piece whose start the cell holds.
    const double reach = 0.5 * GeoFrame::kAnchorSpan * std::sqrt(3.0) + kMaxSegmentMeters;
    m_chunkBehind.assign(m_network->chunks.size(), 0);
    for (std::size_t c = 0; c < m_network->chunks.size(); ++c) {
        const Vec3d &anchor = m_network->chunks[c].anchor;
        if (input.globe && beyondHorizon(view, anchor, reach))
            m_chunkBehind[c] = 1;
        const QMatrix4x4 mvp =
            view.clipFromAnchor(anchor, DepthConvention::Reversed, zeroToOne, !yUp);
        std::memcpy(block, mvp.constData(), 64);
        for (int pass = 0; pass < 2; ++pass) {
            block[24] = float(pass);
            updates->updateDynamicBuffer(m_uniforms.get(),
                                         quint32(c * 2 + std::size_t(pass)) * m_uniformStride,
                                         kUniformBytes, block);
        }
    }
}

void NetworkPass::record(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    if (!m_draw || !commands)
        return;
    const QRhiViewport viewport(0.0f, 0.0f, float(frame.pixelSize.width()),
                                float(frame.pixelSize.height()));
    // The 2D renderer's order: outlines, then links, then nodes, each with its selection over it.
    for (const bool outlines : {true, false})
        for (const bool selectionPass : {false, true}) {
            if (selectionPass && m_selectedCount == 0)
                continue;
            commands->setGraphicsPipeline(m_linePipeline.get());
            commands->setViewport(viewport);
            drawLines(commands, selectionPass, outlines);
        }
    for (const bool selectionPass : {false, true}) {
        if (selectionPass && m_selectedCount == 0)
            continue;
        commands->setGraphicsPipeline(m_markerPipeline.get());
        commands->setViewport(viewport);
        drawMarkers(commands, selectionPass);
    }
}

void NetworkPass::drawLines(QRhiCommandBuffer *commands, bool selectionPass, bool outlines)
{
    if (!m_segments || !m_segmentFlags)
        return;
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        const Range &range = m_ranges[c];
        if (c < m_chunkBehind.size() && m_chunkBehind[c])
            continue;
        const quint32 first = outlines ? range.firstSegment : range.firstSegment + range.outlines;
        const quint32 count = outlines ? range.outlines : range.segments - range.outlines;
        if (count == 0)
            continue;
        const QRhiCommandBuffer::DynamicOffset offset(0, quint32(c * 2 + (selectionPass ? 1 : 0)) *
                                                             m_uniformStride);
        commands->setShaderResources(m_bindings.get(), 1, &offset);
        const QRhiCommandBuffer::VertexInput inputs[2] = {
            {m_segments.get(), first * kSegmentBytes}, {m_segmentFlags.get(), first * kFlagBytes}};
        commands->setVertexInput(0, 2, inputs);
        commands->draw(6, count);
    }
}

void NetworkPass::drawMarkers(QRhiCommandBuffer *commands, bool selectionPass)
{
    if (!m_markers || !m_markerFlags)
        return;
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        const Range &range = m_ranges[c];
        if (range.markers == 0 || (c < m_chunkBehind.size() && m_chunkBehind[c]))
            continue;
        const QRhiCommandBuffer::DynamicOffset offset(0, quint32(c * 2 + (selectionPass ? 1 : 0)) *
                                                             m_uniformStride);
        commands->setShaderResources(m_bindings.get(), 1, &offset);
        const QRhiCommandBuffer::VertexInput inputs[2] = {
            {m_markers.get(), range.firstMarker * kMarkerBytes},
            {m_markerFlags.get(), range.firstMarker * kFlagBytes}};
        commands->setVertexInput(0, 2, inputs);
        commands->draw(6, range.markers);
    }
}

} // namespace openswmmvis::scene
