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
#include <iterator>

namespace openswmmvis::scene
{

namespace
{

constexpr quint32 kSegmentBytes = sizeof(NetworkSegment);
constexpr quint32 kMarkerBytes = sizeof(NetworkMarker);
constexpr quint32 kArrowBytes = sizeof(NetworkArrow);
constexpr quint32 kFillBytes = sizeof(PipeFillPiece);
/*!
 * \brief Beside each segment: selected (1), its result color (P4.6a; 0: its own), its wall's
 *        opacity when it is a see-through tube (pipe fullness; 0: opaque), and C3's result width
 *        (logical px; 0: its own) and dash (a Qt::PenStyle code; -1: its own).
 */
struct SegmentFlags {
    float selected = 0.0f;
    quint32 color = 0;
    float wall = 0.0f;
    float width = 0.0f;
    float dash = -1.0f;
};
/*! \brief Beside each marker: selected (1), its result fill and outline (0: its own), and C3's
 *         result size (logical px; 0: its own) and MarkerShape (-1: its own). */
struct MarkerFlags {
    float selected = 0.0f;
    quint32 fill = 0;
    quint32 outline = 0;
    float size = 0.0f;
    float shape = -1.0f;
};
/*! \brief T3b: beside each prism vertex: selected (1) and its result color (0: its own). */
struct PrismFlags {
    float selected = 0.0f;
    quint32 color = 0;
};
constexpr quint32 kSegmentFlagBytes = sizeof(SegmentFlags);
constexpr quint32 kMarkerFlagBytes = sizeof(MarkerFlags);
constexpr quint32 kPrismBytes = sizeof(NetworkPrismVertex);
constexpr quint32 kPrismFlagBytes = sizeof(PrismFlags);
static_assert(kSegmentFlagBytes == 20 && kMarkerFlagBytes == 20 && kPrismFlagBytes == 8,
              "the vertex layouts below");
/// network_marker.vert's Draw block; the line and arrow shaders read its first 64 + 4 * 16.
constexpr quint32 kUniformBytes = 64 + 6 * 16;
constexpr quint32 kSlotsPerChunk = 6; ///< (Paint, selection, line casing) x ghost pass.
constexpr quint32 kSolidUniformBytes = 2 * 64 + 6 * 16; ///< network_solid.*'s Solid block.
/// Solid blocks per chunk: the opaque solids, then the see-through walls' depth and color passes
/// (pipe fullness).
constexpr quint32 kSolidSlotsPerChunk = 3;
constexpr quint32 kLayerUniformBytes = 16; ///< network_layer.frag's Layer block.

/*! \brief A chunk's uniform slot for a pass; R19's line casing pass is never a selection pass. */
quint32 slotOf(std::size_t chunk, bool selectionPass, bool ghost, bool casingPass = false)
{
    return quint32(chunk * kSlotsPerChunk + (casingPass ? 4 : (selectionPass ? 2 : 0)) +
                   (ghost ? 1 : 0));
}

/*! \brief A glyph's outline for a result fill: darker(130), as the 2D results layer draws it. */
quint32 outlineFor(quint32 fill)
{
    const QColor darker =
        QColor(int(fill & 0xff), int((fill >> 8) & 0xff), int((fill >> 16) & 0xff), int(fill >> 24))
            .darker(130);
    return quint32(darker.red()) | (quint32(darker.green()) << 8) | (quint32(darker.blue()) << 16) |
           (quint32(darker.alpha()) << 24);
}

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

void NetworkPass::setResultColors(std::shared_ptr<const ResultColorsSnapshot> colors)
{
    m_resultColors = std::move(colors);
}

void NetworkPass::setFullness(std::shared_ptr<const PipeFullnessSnapshot> fullness)
{
    m_fullness = std::move(fullness);
}

void NetworkPass::release()
{
    for (auto &pipeline : m_linePipelines)
        pipeline.reset();
    for (auto &pipeline : m_markerPipelines)
        pipeline.reset();
    for (auto &pipeline : m_arrowPipelines)
        pipeline.reset();
    for (auto &pipeline : m_layerPipelines)
        pipeline.reset();
    m_solidPipeline.reset();
    m_fillPipeline.reset();
    m_shellDepthPipeline.reset();
    m_shellPipeline.reset();
    m_prismPipeline.reset();
    m_prisms.reset();
    m_prismFlags.reset();
    m_prismCount = 0;
    m_prismUnsupported = false;
    m_fills.reset();
    m_hgl.reset();
    m_hglFlags.reset();
    m_fillCapacity = 0;
    m_hglCapacity = 0;
    m_fillUnsupported = false;
    m_fullnessRanges.clear();
    m_fillCount = 0;
    m_hglCount = 0;
    m_walledCount = 0;
    m_wallsRevision = 0;
    m_fullnessRevision = 0;
    m_layerBindings.reset();
    m_solidBindings.reset();
    m_layerUniforms.reset();
    m_solidUniforms.reset();
    m_layerSampler.reset();
    m_layerTarget.reset();
    m_layerDescriptor.reset();
    m_layerDepth.reset();
    m_layerColor.reset();
    m_solidStride = 0;
    m_solidSlots = 0;
    m_layerStride = 0;
    m_layerUnsupported = false;
    m_solid = false;
    m_bindings.reset();
    m_uniforms.reset();
    m_markerFlags.reset();
    m_segmentFlags.reset();
    m_markers.reset();
    m_arrows.reset();
    m_segments.reset();
    m_uniformStride = 0;
    m_uniformSlots = 0;
    m_ranges.clear();
    m_segmentCount = 0;
    m_markerCount = 0;
    m_arrowCount = 0;
    m_selectedCount = 0;
    m_resultColoredCount = 0;
    m_resultSizedCount = 0;
    m_resultWidenedCount = 0;
    m_geometryRevision = 0;
    m_flagsRevision = 0;
    m_colorsRevision = 0;
    m_flagsNetwork = 0;
    m_descriptor = nullptr;
    m_descriptorFormat.clear();
    m_sampleCount = 0;
    m_rhi = nullptr;
    m_draw = false;
    m_onTop = true;
}

bool NetworkPass::prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame)
{
    m_stats = Stats();
    m_draw = false;
    m_solid = false;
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
    if (!ensureFullness(rhi, updates))
        return false;
    if (!ensureUniforms(rhi, quint32(m_ranges.size()) * kSlotsPerChunk))
        return false;
    if (!ensurePipelines(rhi, frame))
        return false;
    writeUniforms(rhi, updates, frame);
    // P4.8 (R26, R27): at its inverts the network's links and node bodies are solids in a layer.
    if (m_network->elevated && ensureLayer(rhi, frame)) {
        writeLayerUniforms(rhi, updates, frame);
        m_solid = true;
    }
    m_stats.solid = m_solid;
    if (m_solid && m_prismPipeline) // T3b: in the chunks the view sees
        for (std::size_t c = 0; c < m_ranges.size(); ++c)
            if (c >= m_chunkCulled.size() || !m_chunkCulled[c])
                m_stats.prismTriangles += int(m_ranges[c].prisms / 3);
    m_stats.fills = m_solid && m_fillPipeline ? int(m_fillCount) : 0;
    m_stats.hglSegments = int(m_hglCount);
    m_stats.walled = m_solid ? m_walledCount : 0;
    m_stats.chunks = int(m_ranges.size());
    m_stats.segments = int(m_segmentCount);
    m_stats.markers = int(m_markerCount);
    m_stats.arrows = int(m_arrowCount);
    m_stats.selected = m_selectedCount;
    m_stats.resultColored = m_resultColoredCount;
    m_stats.resultSized = m_resultSizedCount;
    m_stats.resultWidened = m_resultWidenedCount;
    m_onTop = m_network->onTop;
    m_draw = true;
    return true;
}

bool NetworkPass::ensureGeometry(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    if (m_geometryRevision == m_network->revision)
        return true;
    m_geometryRevision = 0;
    m_flagsRevision = 0;
    m_colorsRevision = 0;
    m_flagsNetwork = 0;
    m_wallsRevision = 0;
    m_fullnessRevision = 0;
    m_segments.reset();
    m_markers.reset();
    m_arrows.reset();
    m_segmentFlags.reset();
    m_markerFlags.reset();
    m_prisms.reset();
    m_prismFlags.reset();

    std::vector<NetworkSegment> segments;
    std::vector<NetworkMarker> markers;
    std::vector<NetworkArrow> arrows;
    std::vector<NetworkPrismVertex> prisms;
    segments.reserve(m_network->segmentCount());
    markers.reserve(m_network->markerCount());
    arrows.reserve(m_network->arrowCount());
    m_ranges.clear();
    m_ranges.reserve(m_network->chunks.size());
    for (const NetworkChunk &chunk : m_network->chunks) {
        Range range;
        range.firstSegment = quint32(segments.size());
        range.outlines = quint32(std::min(chunk.outlineSegments, chunk.segments.size()));
        range.segments = quint32(chunk.segments.size());
        range.firstMarker = quint32(markers.size());
        range.markers = quint32(chunk.markers.size());
        range.firstArrow = quint32(arrows.size());
        range.arrows = quint32(chunk.arrows.size());
        range.firstPrism = quint32(prisms.size());
        range.prisms = quint32(std::min(chunk.prisms.size(), 3 * chunk.prismFeatures.size()));
        range.bounds = networkChunkBounds(chunk);
        segments.insert(segments.end(), chunk.segments.cbegin(), chunk.segments.cend());
        markers.insert(markers.end(), chunk.markers.cbegin(), chunk.markers.cend());
        arrows.insert(arrows.end(), chunk.arrows.cbegin(), chunk.arrows.cend());
        prisms.insert(prisms.end(), chunk.prisms.cbegin(), chunk.prisms.cbegin() + range.prisms);
        m_ranges.push_back(range);
    }
    m_segmentCount = quint32(segments.size());
    m_markerCount = quint32(markers.size());
    m_arrowCount = quint32(arrows.size());
    m_prismCount = quint32(prisms.size());

    if (m_segmentCount > 0) {
        m_segments.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                        m_segmentCount * kSegmentBytes));
        m_segmentFlags.reset(rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::VertexBuffer,
                                            m_segmentCount * kSegmentFlagBytes));
        if (!m_segments->create() || !m_segmentFlags->create())
            return false;
        updates->uploadStaticBuffer(m_segments.get(), segments.data());
    }
    if (m_markerCount > 0) {
        m_markers.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                       m_markerCount * kMarkerBytes));
        m_markerFlags.reset(rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::VertexBuffer,
                                           m_markerCount * kMarkerFlagBytes));
        if (!m_markers->create() || !m_markerFlags->create())
            return false;
        updates->uploadStaticBuffer(m_markers.get(), markers.data());
    }
    if (m_arrowCount > 0) {
        m_arrows.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                      m_arrowCount * kArrowBytes));
        if (!m_arrows->create())
            return false;
        updates->uploadStaticBuffer(m_arrows.get(), arrows.data());
    }
    if (m_prismCount > 0) {
        m_prisms.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                      m_prismCount * kPrismBytes));
        m_prismFlags.reset(rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::VertexBuffer,
                                          m_prismCount * kPrismFlagBytes));
        if (!m_prisms->create() || !m_prismFlags->create())
            return false;
        updates->uploadStaticBuffer(m_prisms.get(), prisms.data());
    }
    m_geometryRevision = m_network->revision;
    m_stats.uploadedGeometry = true;
    return true;
}

void NetworkPass::writeFlags(QRhiResourceUpdateBatch *updates)
{
    const quint64 network = m_network->revision;
    const bool selection = m_selection && m_selection->networkRevision == network;
    const bool colored = m_resultColors && m_resultColors->networkRevision == network;
    const bool walled = m_fullness && m_fullness->networkRevision == network;
    const quint64 selectionRevision = selection ? m_selection->revision : 0;
    const quint64 colorsRevision = colored ? m_resultColors->revision : 0;
    const quint64 wallsRevision = walled ? m_fullness->revision : 0;
    if (m_flagsNetwork == network && m_flagsRevision == selectionRevision &&
        m_colorsRevision == colorsRevision && m_wallsRevision == wallsRevision)
        return;
    std::vector<SegmentFlags> segmentFlags(m_segmentCount);
    std::vector<MarkerFlags> markerFlags(m_markerCount);
    std::vector<PrismFlags> prismFlags(m_prismCount);
    const auto isSelected = [&](quint32 feature) {
        return selection && feature < m_selection->flags.size() && m_selection->flags[feature] != 0;
    };
    const auto colorOf = [&](quint32 feature) {
        return colored && feature < m_resultColors->colors.size() ? m_resultColors->colors[feature]
                                                                  : 0u;
    };
    // Pipe fullness: a tube whose water is drawn is see-through (its stems and bodies are not).
    const auto wallOf = [&](quint32 feature) {
        return walled && feature < m_fullness->walls.size() && m_fullness->walls[feature] != 0
                   ? m_fullness->wallOpacity
                   : 0.0f;
    };
    // C3: the result geometry channels travel with the colors (null when those are stale).
    const std::vector<float> *sizes = colored ? &m_resultColors->sizes : nullptr;
    const std::vector<float> *shapes = colored ? &m_resultColors->shapes : nullptr;
    const std::vector<float> *widths = colored ? &m_resultColors->widths : nullptr;
    const std::vector<float> *dashes = colored ? &m_resultColors->dashes : nullptr;
    const auto channel = [](const std::vector<float> *values, quint32 feature, float none) {
        return values && feature < values->size() ? (*values)[feature] : none;
    };
    int selected = 0;
    int recolored = 0;
    int walls = 0;
    int sized = 0;
    int widened = 0;
    float resultPixels = 0.0f; // R32: how far a result size or width reaches past its point
    std::size_t s = 0;
    std::size_t m = 0;
    std::size_t p = 0;
    for (const NetworkChunk &chunk : m_network->chunks) {
        // T3b: a storage unit's prism, selected or result-colored as its node's body was.
        for (std::size_t t = 0; t < chunk.prismFeatures.size() && 3 * t + 2 < chunk.prisms.size() &&
                                p + 3 <= prismFlags.size();
             ++t, p += 3) {
            const quint32 feature = chunk.prismFeatures[t];
            const PrismFlags flags{isSelected(feature) ? 1.0f : 0.0f,
                                   (colorOf(feature) >> 24) != 0 ? colorOf(feature) : 0u};
            std::fill(prismFlags.begin() + std::ptrdiff_t(p),
                      prismFlags.begin() + std::ptrdiff_t(p + 3), flags);
        }
        for (std::size_t i = 0; i < chunk.segmentFeatures.size() && s < segmentFlags.size();
             ++i, ++s) {
            const quint32 feature = chunk.segmentFeatures[i];
            if (isSelected(feature)) {
                segmentFlags[s].selected = 1.0f;
                ++selected;
            }
            // R11: subcatchment outlines keep their colors.
            if (i >= chunk.outlineSegments && (colorOf(feature) >> 24) != 0) {
                segmentFlags[s].color = colorOf(feature);
                ++recolored;
            }
            if (i >= chunk.outlineSegments && i < chunk.segments.size() &&
                chunk.segments[i].tube > 0.0f && wallOf(feature) > 0.0f) {
                segmentFlags[s].wall = wallOf(feature);
                ++walls;
            }
            // C3: the row's renderer or size channel widens or dashes the link's pieces.
            if (i >= chunk.outlineSegments) {
                const float width = channel(widths, feature, 0.0f);
                const float dash = channel(dashes, feature, -1.0f);
                if (width > 0.0f || dash >= 0.0f) {
                    segmentFlags[s].width = width;
                    segmentFlags[s].dash = dash;
                    resultPixels = std::max(resultPixels, 0.5f * width);
                    ++widened;
                }
            }
        }
        for (std::size_t i = 0; i < chunk.markerFeatures.size() && m < markerFlags.size();
             ++i, ++m) {
            const quint32 feature = chunk.markerFeatures[i];
            if (isSelected(feature)) {
                markerFlags[m].selected = 1.0f;
                ++selected;
            }
            // R39 (owner 2026-12-09): a ring where a node meets the ground keeps its ground style:
            // no result color, size or shape (C3). The glyph, the body and the stem take them.
            if (i < chunk.markers.size() && chunk.markers[i].ground > 0.5f)
                continue;
            if ((colorOf(feature) >> 24) != 0) {
                markerFlags[m].fill = colorOf(feature);
                markerFlags[m].outline = outlineFor(markerFlags[m].fill);
                ++recolored;
            }
            // C3: the row's renderer or size channel sizes or reshapes the glyph.
            const float size = channel(sizes, feature, 0.0f);
            const float shape = channel(shapes, feature, -1.0f);
            if (size > 0.0f || shape >= 0.0f) {
                markerFlags[m].size = size;
                markerFlags[m].shape = shape;
                resultPixels = std::max(resultPixels, 0.5f * size + chunk.markers[i].outlineWidth);
                ++sized;
            }
        }
    }
    if (m_segmentFlags)
        updates->uploadStaticBuffer(m_segmentFlags.get(), segmentFlags.data());
    if (m_markerFlags)
        updates->uploadStaticBuffer(m_markerFlags.get(), markerFlags.data());
    if (m_prismFlags)
        updates->uploadStaticBuffer(m_prismFlags.get(), prismFlags.data());
    m_selectedCount = selected;
    m_resultColoredCount = recolored;
    m_resultSizedCount = sized;
    m_resultWidenedCount = widened;
    m_resultPixels = resultPixels;
    m_walledCount = walls;
    m_flagsNetwork = network;
    m_flagsRevision = selectionRevision;
    m_colorsRevision = colorsRevision;
    m_wallsRevision = wallsRevision;
    m_stats.uploadedFlags = true;
}

bool NetworkPass::ensureFullness(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    const bool current = m_fullness && m_fullness->networkRevision == m_network->revision;
    const quint64 revision = current ? m_fullness->revision : 0;
    if (revision == m_fullnessRevision)
        return true;
    m_fullnessRevision = 0;
    m_fullnessRanges.clear();
    m_fillCount = 0;
    m_hglCount = 0;
    std::vector<PipeFillPiece> fills;
    std::vector<NetworkSegment> hgl;
    if (current)
        for (const PipeFullnessChunk &chunk : m_fullness->chunks) {
            if (chunk.networkChunk >= m_ranges.size())
                continue;
            FullnessRange range;
            range.chunk = chunk.networkChunk;
            range.firstFill = quint32(fills.size());
            range.fills = quint32(chunk.fills.size());
            range.firstHgl = quint32(hgl.size());
            range.hgls = quint32(chunk.hgl.size());
            fills.insert(fills.end(), chunk.fills.cbegin(), chunk.fills.cend());
            hgl.insert(hgl.end(), chunk.hgl.cbegin(), chunk.hgl.cend());
            m_fullnessRanges.push_back(range);
        }
    // Static buffers kept while the pieces fit: a step changes the water, not the network.
    const auto fit = [rhi](std::unique_ptr<QRhiBuffer> &buffer, quint32 &capacity, quint32 count,
                           quint32 bytes) {
        if (count == 0 || (buffer && count <= capacity))
            return 0; // kept
        capacity = std::max(count, capacity * 2);
        buffer.reset(
            rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::VertexBuffer, capacity * bytes));
        return buffer->create() ? 1 : -1;
    };
    if (fit(m_fills, m_fillCapacity, quint32(fills.size()), kFillBytes) < 0)
        return false;
    const int made = fit(m_hgl, m_hglCapacity, quint32(hgl.size()), kSegmentBytes);
    if (made < 0)
        return false;
    if (made > 0) {
        // The grade line is never selected, result-colored or see-through: zero flags.
        m_hglFlags.reset(rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::VertexBuffer,
                                        m_hglCapacity * kSegmentFlagBytes));
        if (!m_hglFlags->create())
            return false;
        const std::vector<SegmentFlags> zeros(m_hglCapacity);
        updates->uploadStaticBuffer(m_hglFlags.get(), zeros.data());
    }
    if (!fills.empty())
        updates->uploadStaticBuffer(m_fills.get(), 0, quint32(fills.size()) * kFillBytes,
                                    fills.data());
    if (!hgl.empty())
        updates->uploadStaticBuffer(m_hgl.get(), 0, quint32(hgl.size()) * kSegmentBytes,
                                    hgl.data());
    m_fillCount = quint32(fills.size());
    m_hglCount = quint32(hgl.size());
    m_fullnessRevision = revision;
    return true;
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
    for (auto &pipeline : m_linePipelines)
        pipeline.reset();
    for (auto &pipeline : m_markerPipelines)
        pipeline.reset();
    for (auto &pipeline : m_arrowPipelines)
        pipeline.reset();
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
    const bool built = std::all_of(std::cbegin(m_linePipelines), std::cend(m_linePipelines),
                                   [](const auto &p) { return bool(p); }) &&
                       std::all_of(std::cbegin(m_markerPipelines), std::cend(m_markerPipelines),
                                   [](const auto &p) { return bool(p); }) &&
                       std::all_of(std::cbegin(m_arrowPipelines), std::cend(m_arrowPipelines),
                                   [](const auto &p) { return bool(p); });
    if (built && frame.descriptor == m_descriptor && format == m_descriptorFormat &&
        sampleCount == m_sampleCount)
        return true;
    for (auto &pipeline : m_linePipelines)
        pipeline.reset();
    for (auto &pipeline : m_markerPipelines)
        pipeline.reset();
    for (auto &pipeline : m_arrowPipelines)
        pipeline.reset();
    for (auto &pipeline : m_layerPipelines) // against the same render pass (P4.8)
        pipeline.reset();
    m_descriptor = frame.descriptor;
    m_descriptorFormat = format;
    m_sampleCount = sampleCount;

    const QShader lineVert = loadShader("network_line.vert");
    const QShader lineFrag = loadShader("network_line.frag");
    const QShader markerVert = loadShader("network_marker.vert");
    const QShader markerFrag = loadShader("network_marker.frag");
    const QShader arrowVert = loadShader("network_arrow.vert");
    const QShader arrowFrag = loadShader("network_arrow.frag");
    if (!lineVert.isValid() || !lineFrag.isValid() || !markerVert.isValid() ||
        !markerFrag.isValid() || !arrowVert.isValid() || !arrowFrag.isValid())
        return false;

    const auto common = [&](QRhiGraphicsPipeline *pipeline, DepthMode mode) {
        pipeline->setShaderResourceBindings(m_bindings.get());
        pipeline->setRenderPassDescriptor(frame.descriptor);
        pipeline->setSampleCount(sampleCount);
        // Plan D14 (owner, 2026-12-07): without a terrain the network sits on top of the surface,
        // so there is no depth test against the tiles (a line's quad carries its center's depth
        // across its width, and in a tilted view the surface under it is nearer by metres, which
        // cut every line and glyph in half). Chunks beyond the eye's horizon are skipped instead
        // (writeUniforms). With a terrain the visible pipeline keeps what is not behind the tiles
        // (reversed depth: nearer is greater) and the ghost pipeline exactly the rest; glyphs and
        // outlines on the terrain carry a slope-scaled bias (the shaders). Nothing is written,
        // so later passes still see the tiles' depth.
        pipeline->setDepthTest(mode != OnTop);
        pipeline->setDepthOp(mode == Ghost ? QRhiGraphicsPipeline::Less
                                           : QRhiGraphicsPipeline::GreaterOrEqual);
        pipeline->setDepthWrite(false);
        pipeline->setTargetBlends({premultipliedOver()});
    };

    QRhiVertexInputLayout lineLayout;
    lineLayout.setBindings({{kSegmentBytes, QRhiVertexInputBinding::PerInstance},
                            {kSegmentFlagBytes, QRhiVertexInputBinding::PerInstance}});
    lineLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::Float3, 12},
                              {0, 2, QRhiVertexInputAttribute::UNormByte4, 24},
                              {0, 3, QRhiVertexInputAttribute::UNormByte4, 28},
                              {0, 4, QRhiVertexInputAttribute::Float4, 32},
                              {1, 5, QRhiVertexInputAttribute::Float, 0},
                              {0, 6, QRhiVertexInputAttribute::Float, 48},
                              {1, 7, QRhiVertexInputAttribute::UNormByte4, 4},
                              {0, 8, QRhiVertexInputAttribute::Float, 52},
                              {0, 9, QRhiVertexInputAttribute::Float2, 56},
                              {0, 10, QRhiVertexInputAttribute::Float4, 64}, // PF9: custom
                              {1, 11, QRhiVertexInputAttribute::Float, 12},
                              {1, 12, QRhiVertexInputAttribute::Float, 16},
                              {0, 13, QRhiVertexInputAttribute::Float4, 80}});
    QRhiVertexInputLayout markerLayout;
    markerLayout.setBindings({{kMarkerBytes, QRhiVertexInputBinding::PerInstance},
                              {kMarkerFlagBytes, QRhiVertexInputBinding::PerInstance}});
    markerLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                                {0, 1, QRhiVertexInputAttribute::UNormByte4, 12},
                                {0, 2, QRhiVertexInputAttribute::UNormByte4, 16},
                                {0, 3, QRhiVertexInputAttribute::UNormByte4, 20},
                                {0, 4, QRhiVertexInputAttribute::UNormByte4, 24},
                                {0, 5, QRhiVertexInputAttribute::Float4, 28},
                                {1, 6, QRhiVertexInputAttribute::Float, 0},
                                {1, 7, QRhiVertexInputAttribute::UNormByte4, 4},
                                {1, 8, QRhiVertexInputAttribute::UNormByte4, 8},
                                {0, 9, QRhiVertexInputAttribute::Float, 44},
                                {1, 10, QRhiVertexInputAttribute::Float, 12},
                                {1, 11, QRhiVertexInputAttribute::Float, 16}});
    QRhiVertexInputLayout arrowLayout;
    arrowLayout.setBindings({{kArrowBytes, QRhiVertexInputBinding::PerInstance}});
    arrowLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                               {0, 1, QRhiVertexInputAttribute::Float3, 12},
                               {0, 2, QRhiVertexInputAttribute::UNormByte4, 24},
                               {0, 3, QRhiVertexInputAttribute::Float2, 28},
                               {0, 4, QRhiVertexInputAttribute::Float, 36}});

    for (const DepthMode mode : {OnTop, Visible, Ghost}) {
        std::unique_ptr<QRhiGraphicsPipeline> lines(rhi->newGraphicsPipeline());
        lines->setShaderStages(
            {{QRhiShaderStage::Vertex, lineVert}, {QRhiShaderStage::Fragment, lineFrag}});
        lines->setVertexInputLayout(lineLayout);
        common(lines.get(), mode);
        std::unique_ptr<QRhiGraphicsPipeline> markers(rhi->newGraphicsPipeline());
        markers->setShaderStages(
            {{QRhiShaderStage::Vertex, markerVert}, {QRhiShaderStage::Fragment, markerFrag}});
        markers->setVertexInputLayout(markerLayout);
        common(markers.get(), mode);
        std::unique_ptr<QRhiGraphicsPipeline> arrows(rhi->newGraphicsPipeline());
        arrows->setShaderStages(
            {{QRhiShaderStage::Vertex, arrowVert}, {QRhiShaderStage::Fragment, arrowFrag}});
        arrows->setVertexInputLayout(arrowLayout);
        common(arrows.get(), mode);
        if (!lines->create() || !markers->create() || !arrows->create())
            return false;
        m_linePipelines[mode] = std::move(lines);
        m_markerPipelines[mode] = std::move(markers);
        m_arrowPipelines[mode] = std::move(arrows);
    }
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
    block[22] = kContrastCasingAlpha;
    block[25] = kCasingWidth;
    block[27] = kContrastCasingWidth;
    // R6: the slope factor (1 + tan of the tilt at the view's target), what a device pixel spans
    // (per meter of distance in perspective), and the orthographic depth of a meter.
    const double cosTilt = std::clamp(-view.forward.dot(input.zenith), 0.0, 1.0);
    const double tanTilt =
        std::min(std::sqrt(1.0 - cosTilt * cosTilt) / std::max(cosTilt, 1e-9), kMaxTanTilt);
    const double pixelsPerUnit = view.pixelsPerUnitAt(1.0) * std::max(input.devicePixelRatio, 1e-9);
    block[28] = float(1.0 + tanTilt);
    block[29] = pixelsPerUnit > 0.0 ? float(1.0 / pixelsPerUnit) : 0.0f;
    block[31] =
        view.orthographic ? float(1.0 / std::max(view.farPlane - view.nearPlane, 1e-9)) : 0.0f;
    // R39: east and north in the ground plane under the eye, where the nodes' rings lie (the
    // zenith turns by well under a degree across a model). A projected frame's z is up.
    Vec3d east = Vec3d(0.0, 0.0, 1.0).cross(input.zenith);
    east = east.length() > 1e-9 ? east.normalized() : Vec3d(1.0, 0.0, 0.0);
    const Vec3d north = input.zenith.cross(east).normalized();
    block[32] = float(east.x);
    block[33] = float(east.y);
    block[34] = float(east.z);
    block[35] = m_screenLod ? float(kScreenLodPixels) : 0.0f; // R33
    block[36] = float(north.x);
    block[37] = float(north.y);
    block[38] = float(north.z);
    // R5; owner 2026-12-12: what the ground hides draws at 1 - the ground's opacity (the ground
    // itself is solid): nothing at full opacity, whole at none.
    m_ghostAlpha = float(1.0 - std::clamp(input.opacity, 0.0, 1.0));
    const float ghostAlpha = m_ghostAlpha;
    // R32: a chunk the view does not see is left out: beyond the horizon (drawn on top it would
    // show through the globe) or outside the frustum, its glyphs' and lines' pixels counted. A
    // section is drawn taller with the exaggeration.
    const double exaggeration = std::max(input.exaggeration, 1.0);
    const double casingPixels = std::max(kCasingWidth, kContrastCasingWidth) + 2.0;
    m_chunkCulled.assign(m_network->chunks.size(), 0);
    for (std::size_t c = 0; c < m_network->chunks.size() && c < m_ranges.size(); ++c) {
        const Range &range = m_ranges[c];
        const NetworkChunkBounds &bounds = range.bounds;
        const double radius = bounds.radius + 0.65 * bounds.tube * exaggeration;
        const double pixels = std::max(bounds.pixels, double(m_resultPixels)) + casingPixels;
        if ((input.globe && beyondHorizon(view, bounds.center, radius)) ||
            (m_culling && view.outsideFrustum(bounds.center, radius, pixels))) {
            m_chunkCulled[c] = 1;
            ++m_stats.culled;
            continue;
        }
        m_stats.segmentsDrawn += int(range.segments);
        m_stats.markersDrawn += int(range.markers);
        m_stats.arrowsDrawn += int(range.arrows);
        const Vec3d &anchor = m_network->chunks[c].anchor;
        const QMatrix4x4 mvp =
            view.clipFromAnchor(anchor, DepthConvention::Reversed, zeroToOne, !yUp);
        std::memcpy(block, mvp.constData(), 64);
        for (const int kind : {0, 1, 2}) // paint, selection, line casing
            for (const bool ghost : {false, true}) {
                block[24] = kind == 1 ? 1.0f : 0.0f;
                block[26] = kind == 2 ? 1.0f : 0.0f;
                block[30] = ghost ? ghostAlpha : 1.0f;
                updates->updateDynamicBuffer(
                    m_uniforms.get(), slotOf(c, kind == 1, ghost, kind == 2) * m_uniformStride,
                    kUniformBytes, block);
            }
    }
}

bool NetworkPass::ensureLayer(QRhi *rhi, const FrameContext &frame)
{
    if (m_layerUnsupported || frame.pixelSize.isEmpty())
        return false;
    if (!rhi->isTextureFormatSupported(QRhiTexture::D32F)) {
        m_layerUnsupported = true;
        return false;
    }
    const auto fail = [this] {
        m_layerUnsupported = true;
        return false;
    };
    if (!m_layerColor) {
        m_layerColor.reset(
            rhi->newTexture(QRhiTexture::RGBA8, frame.pixelSize, 1, QRhiTexture::RenderTarget));
        m_layerDepth.reset(
            rhi->newTexture(QRhiTexture::D32F, frame.pixelSize, 1, QRhiTexture::RenderTarget));
        if (!m_layerColor->create() || !m_layerDepth->create())
            return fail();
        QRhiTextureRenderTargetDescription description{QRhiColorAttachment(m_layerColor.get())};
        description.setDepthTexture(m_layerDepth.get());
        m_layerTarget.reset(rhi->newTextureRenderTarget(description));
        m_layerDescriptor.reset(m_layerTarget->newCompatibleRenderPassDescriptor());
        m_layerTarget->setRenderPassDescriptor(m_layerDescriptor.get());
        m_layerSampler.reset(rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                             QRhiSampler::None, QRhiSampler::ClampToEdge,
                                             QRhiSampler::ClampToEdge));
        if (!m_layerTarget->create() || !m_layerSampler->create())
            return fail();
    } else if (m_layerColor->pixelSize() != frame.pixelSize) {
        m_layerColor->setPixelSize(frame.pixelSize);
        m_layerDepth->setPixelSize(frame.pixelSize);
        if (!m_layerColor->create() || !m_layerDepth->create() || !m_layerTarget->create())
            return fail();
    }

    // Three Solid blocks per chunk (the opaque solids, the see-through walls' two passes); a new
    // buffer needs new bindings and pipelines against them.
    const quint32 needed = quint32(m_ranges.size()) * kSolidSlotsPerChunk;
    if (!m_solidUniforms || needed > m_solidSlots) {
        m_solidStride = quint32(rhi->ubufAligned(kSolidUniformBytes));
        const quint32 capacity = std::max({needed, m_solidSlots * 2, 4u});
        m_solidPipeline.reset();
        m_fillPipeline.reset();
        m_shellDepthPipeline.reset();
        m_shellPipeline.reset();
        m_prismPipeline.reset();
        m_solidUniforms.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                             capacity * m_solidStride));
        m_solidSlots = 0;
        if (!m_solidUniforms->create())
            return fail();
        m_solidBindings.reset(rhi->newShaderResourceBindings());
        m_solidBindings->setBindings({QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_solidUniforms.get(), kSolidUniformBytes)});
        if (!m_solidBindings->create())
            return fail();
        m_solidSlots = capacity;
    }
    if (!m_solidPipeline) {
        const QShader vert = loadShader("network_solid.vert");
        const QShader frag = loadShader("network_solid.frag");
        if (!vert.isValid() || !frag.isValid())
            return fail();
        QRhiVertexInputLayout layout;
        layout.setBindings({{kSegmentBytes, QRhiVertexInputBinding::PerInstance},
                            {kSegmentFlagBytes, QRhiVertexInputBinding::PerInstance}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::Float3, 12},
                              {0, 2, QRhiVertexInputAttribute::UNormByte4, 24},
                              {0, 3, QRhiVertexInputAttribute::UNormByte4, 28},
                              {0, 4, QRhiVertexInputAttribute::Float4, 32},
                              {1, 5, QRhiVertexInputAttribute::Float, 0},
                              {0, 6, QRhiVertexInputAttribute::Float, 48},
                              {1, 7, QRhiVertexInputAttribute::UNormByte4, 4},
                              {1, 8, QRhiVertexInputAttribute::Float, 8},
                              {0, 9, QRhiVertexInputAttribute::Float3, 96},     // N1: section
                              {0, 10, QRhiVertexInputAttribute::Float2, 108}}); // N1: run-ons
        m_solidPipeline.reset(rhi->newGraphicsPipeline());
        m_solidPipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
        m_solidPipeline->setVertexInputLayout(layout);
        m_solidPipeline->setShaderResourceBindings(m_solidBindings.get());
        m_solidPipeline->setRenderPassDescriptor(m_layerDescriptor.get());
        // Reversed depth: the nearest solid wins each pixel, whatever the order of the pieces.
        m_solidPipeline->setDepthTest(true);
        m_solidPipeline->setDepthOp(QRhiGraphicsPipeline::Greater);
        m_solidPipeline->setDepthWrite(true);
        m_solidPipeline->setTargetBlends({premultipliedOver()});
        if (!m_solidPipeline->create())
            return fail();
        // Pipe fullness: the see-through walls, after the opaque solids and the water. The depth
        // pass keeps each pixel's nearest wall; the color pass writes its depth one step nearer
        // (network_solid.frag) and must be nearer than what is there, so only that wall passes,
        // once, though the pieces' shared ends give their fragments the same depth; what is
        // behind a wall is never culled.
        m_shellDepthPipeline.reset(rhi->newGraphicsPipeline());
        m_shellPipeline.reset(rhi->newGraphicsPipeline());
        for (QRhiGraphicsPipeline *shell : {m_shellDepthPipeline.get(), m_shellPipeline.get()}) {
            const bool depthPass = shell == m_shellDepthPipeline.get();
            shell->setShaderStages(
                {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
            shell->setVertexInputLayout(layout);
            shell->setShaderResourceBindings(m_solidBindings.get());
            shell->setRenderPassDescriptor(m_layerDescriptor.get());
            shell->setDepthTest(true);
            shell->setDepthOp(QRhiGraphicsPipeline::Greater);
            shell->setDepthWrite(true);
            QRhiGraphicsPipeline::TargetBlend blend = premultipliedOver();
            if (depthPass)
                blend.colorWrite = {};
            shell->setTargetBlends({blend});
            if (!shell->create())
                return fail();
        }
    }
    if (!m_fillPipeline && !m_fillUnsupported) {
        // Pipe fullness: the water in the tubes; without its shaders the rest is still drawn.
        const QShader vert = loadShader("network_fill.vert");
        const QShader frag = loadShader("network_fill.frag");
        QRhiVertexInputLayout layout;
        layout.setBindings({{kFillBytes, QRhiVertexInputBinding::PerInstance}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::Float3, 12},
                              {0, 2, QRhiVertexInputAttribute::Float3, 24},
                              {0, 3, QRhiVertexInputAttribute::UNormByte4, 36},
                              {0, 4, QRhiVertexInputAttribute::UNormByte4, 40}, // PF9: hatch
                              {0, 5, QRhiVertexInputAttribute::UInt2, 44},
                              {0, 6, QRhiVertexInputAttribute::Float3, 52}}); // N1: section
        std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
        pipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
        pipeline->setVertexInputLayout(layout);
        pipeline->setShaderResourceBindings(m_solidBindings.get());
        pipeline->setRenderPassDescriptor(m_layerDescriptor.get());
        pipeline->setDepthTest(true);
        pipeline->setDepthOp(QRhiGraphicsPipeline::Greater);
        pipeline->setDepthWrite(true);
        pipeline->setTargetBlends({premultipliedOver()});
        if (vert.isValid() && frag.isValid() && pipeline->create())
            m_fillPipeline = std::move(pipeline);
        else
            m_fillUnsupported = true;
    }
    if (!m_prismPipeline && !m_prismUnsupported) {
        // T3b: the storage units' prisms, opaque solids among the others (the nearest wins each
        // pixel); without their shaders the rest is still drawn.
        const QShader vert = loadShader("network_prism.vert");
        const QShader frag = loadShader("network_prism.frag");
        QRhiVertexInputLayout layout;
        layout.setBindings({{kPrismBytes}, {kPrismFlagBytes}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::UNormByte4, 12},
                              {0, 2, QRhiVertexInputAttribute::UNormByte4, 16},
                              {1, 3, QRhiVertexInputAttribute::Float, 0},
                              {1, 4, QRhiVertexInputAttribute::UNormByte4, 4}});
        std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
        pipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
        pipeline->setVertexInputLayout(layout);
        pipeline->setShaderResourceBindings(m_solidBindings.get());
        pipeline->setRenderPassDescriptor(m_layerDescriptor.get());
        pipeline->setDepthTest(true);
        pipeline->setDepthOp(QRhiGraphicsPipeline::Greater);
        pipeline->setDepthWrite(true);
        pipeline->setTargetBlends({premultipliedOver()});
        if (vert.isValid() && frag.isValid() && pipeline->create())
            m_prismPipeline = std::move(pipeline);
        else
            m_prismUnsupported = true;
    }

    // The layer over the scene: against the scene's render pass, so rebuilt with the others
    // (ensurePipelines clears them when the descriptor changes).
    if (!m_layerUniforms) {
        m_layerStride = quint32(rhi->ubufAligned(kLayerUniformBytes));
        m_layerUniforms.reset(
            rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 2 * m_layerStride));
        m_layerBindings.reset(rhi->newShaderResourceBindings());
        if (!m_layerUniforms->create())
            return fail();
        m_layerBindings->setBindings(
            {QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                 0, QRhiShaderResourceBinding::FragmentStage, m_layerUniforms.get(),
                 kLayerUniformBytes),
             QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                       m_layerColor.get(), m_layerSampler.get()),
             QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage,
                                                       m_layerDepth.get(), m_layerSampler.get())});
        if (!m_layerBindings->create())
            return fail();
    }
    if (!m_layerPipelines[OnTop]) {
        const QShader vert = loadShader("network_layer.vert");
        const QShader frag = loadShader("network_layer.frag");
        if (!vert.isValid() || !frag.isValid())
            return fail();
        for (const DepthMode mode : {OnTop, Visible, Ghost}) {
            std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
            pipeline->setShaderStages(
                {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
            pipeline->setShaderResourceBindings(m_layerBindings.get());
            pipeline->setRenderPassDescriptor(frame.descriptor);
            pipeline->setSampleCount(std::max(1, frame.sampleCount));
            pipeline->setDepthTest(mode != OnTop);
            pipeline->setDepthOp(mode == Ghost ? QRhiGraphicsPipeline::Less
                                               : QRhiGraphicsPipeline::GreaterOrEqual);
            pipeline->setDepthWrite(false);
            pipeline->setTargetBlends({premultipliedOver()});
            if (!pipeline->create())
                return fail();
            m_layerPipelines[mode] = std::move(pipeline);
        }
    }
    return true;
}

void NetworkPass::writeLayerUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates,
                                     const FrameContext &frame)
{
    const GlobeRenderer::FrameInput &input = frame.input;
    const CameraView &view = input.view;
    const bool zeroToOne = rhi->isClipDepthZeroToOne();
    const bool yUp = rhi->isYUpInNDC();
    float block[kSolidUniformBytes / sizeof(float)] = {};
    const QMatrix4x4 projection =
        view.projectionMatrix(DepthConvention::Reversed, zeroToOne, !yUp).toFloat();
    std::memcpy(block + 16, projection.constData(), 64);
    const double pixelsPerUnit = view.pixelsPerUnitAt(1.0) * std::max(input.devicePixelRatio, 1e-9);
    block[32] = float(frame.pixelSize.width());
    block[33] = float(frame.pixelSize.height());
    block[34] = float(input.devicePixelRatio);
    block[35] = pixelsPerUnit > 0.0 ? float(1.0 / pixelsPerUnit) : 0.0f;
    // The zenith at the view's target, in eye space; heights (and so sections) are exaggerated
    // along it.
    const Vec3d right = view.right();
    block[36] = float(right.dot(input.zenith));
    block[37] = float(view.up.dot(input.zenith));
    block[38] = float(-view.forward.dot(input.zenith));
    block[39] = float(1.0 - 1.0 / std::max(input.exaggeration, 1e-3));
    block[40] = kCasingWidth;
    block[41] = kContrastCasingWidth;
    block[42] = kContrastCasingAlpha;
    block[43] = view.orthographic ? 1.0f : 0.0f;
    // Reversed depth is 0..1 in NDC on every backend; the window's is half of a -1..1 clip range.
    block[44] = zeroToOne ? 1.0f : 0.5f;
    block[45] = zeroToOne ? 0.0f : 0.5f;
    block[46] = view.orthographic ? -1.0f : float(view.nearPlane * 1.001);
    block[47] = m_screenLod ? float(kScreenLodPixels) : 0.0f; // R33
    // R30: the sun in eye space. North is the world's pole axis projected onto the horizon at the
    // eye (the flat frame's y); east = north x up.
    {
        const Vec3d up = input.zenith;
        Vec3d north = input.globe ? Vec3d(0.0, 0.0, 1.0) - up * up.z : Vec3d(0.0, 1.0, 0.0);
        if (north.length() < 1e-9)
            north = Vec3d(0.0, 1.0, 0.0);
        north = north.normalized();
        const Vec3d east = north.cross(up);
        const Vec3d local = GlobeRenderer::sunDirection(input);
        const Vec3d sun = east * local.x + north * local.y + up * local.z;
        block[48] = float(right.dot(sun));
        block[49] = float(view.up.dot(sun));
        block[50] = float(-view.forward.dot(sun));
        block[51] = float(std::clamp(input.shadingStrength, 0.0, 1.0));
        // R38: the sun's brightness; the sun lights the solids whatever the hillshade (R30).
        block[52] = float(std::max(input.sunBrightness, 0.0));
    }
    // PF9: network_fill.frag counts the hatch's rows from the target's top.
    block[54] = rhi->isYUpInFramebuffer() ? 1.0f : 0.0f;
    const Mat4d viewMatrix = view.viewMatrix();
    for (std::size_t c = 0; c < m_network->chunks.size(); ++c) {
        if (c < m_chunkCulled.size() && m_chunkCulled[c])
            continue; // R32: never drawn this frame
        const QMatrix4x4 viewFromAnchor =
            (viewMatrix * Mat4d::translation(m_network->chunks[c].anchor)).toFloat();
        std::memcpy(block, viewFromAnchor.constData(), 64);
        for (quint32 group = 0; group < kSolidSlotsPerChunk; ++group) {
            block[53] = float(group); // network_solid.*: 0 opaque, 1 walls' depth, 2 their color
            updates->updateDynamicBuffer(m_solidUniforms.get(),
                                         (quint32(c) * kSolidSlotsPerChunk + group) * m_solidStride,
                                         kSolidUniformBytes, block);
        }
    }
    // R5; owner 2026-12-12: what the ground hides draws at 1 - the ground's opacity
    // (m_ghostAlpha, set by writeUniforms() just before).
    const float alphas[2] = {1.0f, m_ghostAlpha};
    // A casing pixel lies within the casing's width and a pixel of antialiasing of its solid.
    const float reach = float(std::clamp(
        std::ceil(std::max(kCasingWidth, kContrastCasingWidth) * input.devicePixelRatio) + 1.0, 1.0,
        4.0));
    for (quint32 slot = 0; slot < 2; ++slot) {
        const float layer[4] = {alphas[slot], reach, 0.0f, 0.0f};
        updates->updateDynamicBuffer(m_layerUniforms.get(), slot * m_layerStride,
                                     kLayerUniformBytes, layer);
    }
}

void NetworkPass::recordBefore(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    if (!m_draw || !m_solid || !commands)
        return;
    commands->beginPass(m_layerTarget.get(), QColor(0, 0, 0, 0), {0.0f, 0});
    const QRhiViewport viewport(0.0f, 0.0f, float(frame.pixelSize.width()),
                                float(frame.pixelSize.height()));
    const auto behind = [this](std::size_t c) {
        return c < m_chunkCulled.size() && m_chunkCulled[c] != 0;
    };
    // Pipe fullness: the water in the tubes first.
    if (m_fillCount > 0 && m_fillPipeline && m_fills) {
        commands->setGraphicsPipeline(m_fillPipeline.get());
        commands->setViewport(viewport);
        for (const FullnessRange &range : m_fullnessRanges) {
            if (range.fills == 0 || behind(range.chunk))
                continue;
            const QRhiCommandBuffer::DynamicOffset offset(
                0, quint32(range.chunk) * kSolidSlotsPerChunk * m_solidStride);
            commands->setShaderResources(m_solidBindings.get(), 1, &offset);
            const QRhiCommandBuffer::VertexInput input(m_fills.get(), range.firstFill * kFillBytes);
            commands->setVertexInput(0, 1, &input);
            commands->draw(6, range.fills);
        }
    }
    // The solids: the opaque ones (group 0), then the see-through walls in their depth (1) and
    // color (2) passes.
    const auto drawSolids = [&](QRhiGraphicsPipeline *pipeline, quint32 group) {
        commands->setGraphicsPipeline(pipeline);
        commands->setViewport(viewport);
        for (std::size_t c = 0; c < m_ranges.size(); ++c) {
            const Range &range = m_ranges[c];
            const quint32 first = range.firstSegment + range.outlines;
            const quint32 count = range.segments - range.outlines;
            if (count == 0 || behind(c))
                continue;
            const QRhiCommandBuffer::DynamicOffset offset(
                0, (quint32(c) * kSolidSlotsPerChunk + group) * m_solidStride);
            commands->setShaderResources(m_solidBindings.get(), 1, &offset);
            const QRhiCommandBuffer::VertexInput inputs[2] = {
                {m_segments.get(), first * kSegmentBytes},
                {m_segmentFlags.get(), first * kSegmentFlagBytes}};
            commands->setVertexInput(0, 2, inputs);
            commands->draw(6, count);
        }
    };
    drawSolids(m_solidPipeline.get(), 0);
    // T3b: the storage units' prisms, opaque, before the see-through walls (group 0's blocks).
    if (m_prismCount > 0 && m_prismPipeline && m_prisms && m_prismFlags) {
        commands->setGraphicsPipeline(m_prismPipeline.get());
        commands->setViewport(viewport);
        for (std::size_t c = 0; c < m_ranges.size(); ++c) {
            const Range &range = m_ranges[c];
            if (range.prisms == 0 || behind(c))
                continue;
            const QRhiCommandBuffer::DynamicOffset offset(0, quint32(c) * kSolidSlotsPerChunk *
                                                                 m_solidStride);
            commands->setShaderResources(m_solidBindings.get(), 1, &offset);
            const QRhiCommandBuffer::VertexInput inputs[2] = {
                {m_prisms.get(), range.firstPrism * kPrismBytes},
                {m_prismFlags.get(), range.firstPrism * kPrismFlagBytes}};
            commands->setVertexInput(0, 2, inputs);
            commands->draw(range.prisms);
        }
    }
    if (m_walledCount > 0) {
        drawSolids(m_shellDepthPipeline.get(), 1);
        drawSolids(m_shellPipeline.get(), 2);
    }
    commands->endPass();
}

void NetworkPass::record(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    if (!m_draw || !commands)
        return;
    const QRhiViewport viewport(0.0f, 0.0f, float(frame.pixelSize.width()),
                                float(frame.pixelSize.height()));
    // The 2D renderer's order: outlines, then links and their arrowheads, then nodes, each with its
    // selection over it. D14: on top without a terrain; with one, what the surface hides
    // (ghosted; owner 2026-12-12: not drawn at all at full ground opacity), then the rest; P4.7
    // (R17): on top when the placement says so.
    const std::vector<DepthMode> modes = m_onTop ? std::vector<DepthMode>{OnTop}
                                         : m_ghostAlpha > 0.0f
                                             ? std::vector<DepthMode>{Ghost, Visible}
                                             : std::vector<DepthMode>{Visible};
    for (const bool outlines : {true, false}) {
        if (!outlines && m_solid) {
            // P4.8 (R27): the layer over the scene, by the tiles' depth; then the arrowheads.
            for (const DepthMode mode : modes) {
                commands->setGraphicsPipeline(m_layerPipelines[mode].get());
                commands->setViewport(viewport);
                const QRhiCommandBuffer::DynamicOffset offset(0, (mode == Ghost ? 1u : 0u) *
                                                                     m_layerStride);
                commands->setShaderResources(m_layerBindings.get(), 1, &offset);
                commands->draw(3);
            }
            if (m_arrowCount > 0)
                for (const DepthMode mode : modes) {
                    commands->setGraphicsPipeline(m_arrowPipelines[mode].get());
                    commands->setViewport(viewport);
                    drawArrows(commands, mode == Ghost);
                }
            continue;
        }
        // R19: the contrast casing of every unselected line of the kind, under all of their paint.
        for (const DepthMode mode : modes) {
            commands->setGraphicsPipeline(m_linePipelines[mode].get());
            commands->setViewport(viewport);
            drawLines(commands, false, outlines, mode == Ghost, true);
        }
        for (const bool selectionPass : {false, true}) {
            if (!outlines && selectionPass && m_arrowCount > 0)
                for (const DepthMode mode : modes) {
                    commands->setGraphicsPipeline(m_arrowPipelines[mode].get());
                    commands->setViewport(viewport);
                    drawArrows(commands, mode == Ghost);
                }
            if (selectionPass && m_selectedCount == 0)
                continue;
            for (const DepthMode mode : modes) {
                commands->setGraphicsPipeline(m_linePipelines[mode].get());
                commands->setViewport(viewport);
                drawLines(commands, selectionPass, outlines, mode == Ghost);
            }
        }
    }
    // Pipe fullness: the dashed grade line over the links and under the nodes.
    if (m_hglCount > 0)
        for (const DepthMode mode : modes) {
            commands->setGraphicsPipeline(m_linePipelines[mode].get());
            commands->setViewport(viewport);
            drawHgl(commands, mode == Ghost);
        }
    for (const bool selectionPass : {false, true}) {
        if (selectionPass && m_selectedCount == 0)
            continue;
        for (const DepthMode mode : modes) {
            commands->setGraphicsPipeline(m_markerPipelines[mode].get());
            commands->setViewport(viewport);
            drawMarkers(commands, selectionPass, mode == Ghost);
        }
    }
}

void NetworkPass::drawLines(QRhiCommandBuffer *commands, bool selectionPass, bool outlines,
                            bool ghost, bool casingPass)
{
    if (!m_segments || !m_segmentFlags)
        return;
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        const Range &range = m_ranges[c];
        if (c < m_chunkCulled.size() && m_chunkCulled[c])
            continue;
        const quint32 first = outlines ? range.firstSegment : range.firstSegment + range.outlines;
        const quint32 count = outlines ? range.outlines : range.segments - range.outlines;
        if (count == 0)
            continue;
        const QRhiCommandBuffer::DynamicOffset offset(
            0, slotOf(c, selectionPass, ghost, casingPass) * m_uniformStride);
        commands->setShaderResources(m_bindings.get(), 1, &offset);
        const QRhiCommandBuffer::VertexInput inputs[2] = {
            {m_segments.get(), first * kSegmentBytes},
            {m_segmentFlags.get(), first * kSegmentFlagBytes}};
        commands->setVertexInput(0, 2, inputs);
        commands->draw(6, count);
    }
}

void NetworkPass::drawMarkers(QRhiCommandBuffer *commands, bool selectionPass, bool ghost)
{
    if (!m_markers || !m_markerFlags)
        return;
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        const Range &range = m_ranges[c];
        if (range.markers == 0 || (c < m_chunkCulled.size() && m_chunkCulled[c]))
            continue;
        const QRhiCommandBuffer::DynamicOffset offset(0, slotOf(c, selectionPass, ghost) *
                                                             m_uniformStride);
        commands->setShaderResources(m_bindings.get(), 1, &offset);
        const QRhiCommandBuffer::VertexInput inputs[2] = {
            {m_markers.get(), range.firstMarker * kMarkerBytes},
            {m_markerFlags.get(), range.firstMarker * kMarkerFlagBytes}};
        commands->setVertexInput(0, 2, inputs);
        commands->draw(6, range.markers);
    }
}

void NetworkPass::drawHgl(QRhiCommandBuffer *commands, bool ghost)
{
    if (!m_hgl || !m_hglFlags)
        return;
    for (const FullnessRange &range : m_fullnessRanges) {
        if (range.hgls == 0 || (range.chunk < m_chunkCulled.size() && m_chunkCulled[range.chunk]))
            continue;
        const QRhiCommandBuffer::DynamicOffset offset(0, slotOf(range.chunk, false, ghost) *
                                                             m_uniformStride);
        commands->setShaderResources(m_bindings.get(), 1, &offset);
        const QRhiCommandBuffer::VertexInput inputs[2] = {
            {m_hgl.get(), range.firstHgl * kSegmentBytes},
            {m_hglFlags.get(), range.firstHgl * kSegmentFlagBytes}};
        commands->setVertexInput(0, 2, inputs);
        commands->draw(6, range.hgls);
    }
}

void NetworkPass::drawArrows(QRhiCommandBuffer *commands, bool ghost)
{
    if (!m_arrows)
        return;
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        const Range &range = m_ranges[c];
        if (range.arrows == 0 || (c < m_chunkCulled.size() && m_chunkCulled[c]))
            continue;
        const QRhiCommandBuffer::DynamicOffset offset(0, slotOf(c, false, ghost) * m_uniformStride);
        commands->setShaderResources(m_bindings.get(), 1, &offset);
        const QRhiCommandBuffer::VertexInput input(m_arrows.get(), range.firstArrow * kArrowBytes);
        commands->setVertexInput(0, 1, &input);
        commands->draw(6, range.arrows);
    }
}

} // namespace openswmmvis::scene
