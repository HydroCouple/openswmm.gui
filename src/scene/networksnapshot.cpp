/**
 * @file      networksnapshot.cpp
 * @brief     Builds the 3D network pass's snapshots from SWMMModelLayer's scene cache.
 * @details   The styles follow SWMMLayerQSGRenderer::updatePaintNode, so the 3D view draws each
 *            object as the 2D view does: the kind's symbol or preference pen, the per-feature
 *            color, size and shape overrides, the kind's opacity, and the selection pen and brush.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/networksnapshot.h"

#include "scene/heightfield.h"

#include "core/preferencesmanager.h"
#include "layers/swmmmodellayer.h"
#include "render/markershape.h"
#include "render/selectioncasing.h"
#include "render/subcatchmentgeometry.h"
#include "scene/geoframe.h"

#include <QBrush>
#include <QPen>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>

namespace openswmmvis::scene
{

namespace
{

constexpr int kMaxPiecesPerSegment = 64; ///< Pieces one straight segment is split into, at most.
constexpr double kMinLinkWidth = 1.5;    ///< Thinnest link, logical pixels.
constexpr double kSelectedOutlineWidth = 3.0; ///< Selected subcatchment edge (selEdgeHW 1.5 in 2D).
constexpr double kMinNodeRadius = 1.0;        ///< Smaller glyphs are not drawn (kMinPx in 2D).

std::atomic<quint64> g_revision{0};

quint64 nextRevision()
{
    return ++g_revision;
}

/*! \brief Straight RGBA8, red in the lowest byte, with the alpha scaled by \p alphaScale. */
quint32 packColor(const QColor &color, double alphaScale)
{
    if (!color.isValid())
        return 0;
    const QColor rgb = color.toRgb();
    const int alpha = std::clamp(int(std::lround(rgb.alpha() * alphaScale)), 0, 255);
    return quint32(rgb.red()) | (quint32(rgb.green()) << 8) | (quint32(rgb.blue()) << 16) |
           (quint32(alpha) << 24);
}

QColor selectionPenColor(const char *kind)
{
    const auto *prefs = PreferencesManager::instance();
    return prefs ? prefs->selectionPen(QString::fromLatin1(kind)).color() : QColor(255, 255, 0);
}

QColor selectionBrushColor(const char *kind)
{
    const auto *prefs = PreferencesManager::instance();
    return prefs ? prefs->selectionBrush(QString::fromLatin1(kind)).color() : QColor(255, 255, 0);
}

/*! \brief The canvas position of a scene-cache point (the cache stores y flipped). */
QPointF canvasOf(const QPointF &scene)
{
    return {scene.x(), -scene.y()};
}

/*!
 * \class Accumulator
 * \brief Places instances in the world and files them by anchor cell.
 */
class Accumulator
{
public:
    Accumulator(const GeoFrame &frame, const HeightField *heights, NetworkSnapshot &out)
        : m_frame(frame), m_heights(heights), m_out(out),
          m_span(frame.isGlobe() ? GeoFrame::kAnchorSpan
                                 : GeoFrame::kAnchorSpan / std::max(frame.metersPerUnit(), 1e-12))
    {
    }

    /*! \brief Adds a feature to the table; its instances name the returned index. */
    quint32 feature(NetworkFeature::Kind kind, int index)
    {
        m_out.features.push_back({kind, index});
        return quint32(m_out.features.size() - 1);
    }

    /*!
     * \brief Adds the straight canvas segment \p a to \p b, split so no piece is longer than
     *        kMaxSegmentMeters on the globe. The caps go on the segment's own ends.
     * \param outline The segment is a subcatchment outline (they precede the links in a chunk).
     */
    void segment(const QPointF &a, const QPointF &b, quint32 feature, const NetworkSegment &style,
                 bool outline)
    {
        Vec3d start;
        Vec3d end;
        if (!world(a, start) || !world(b, end))
            return;
        int pieces = 1;
        if (m_frame.isGlobe())
            pieces = std::clamp(int(std::ceil((end - start).length() / kMaxSegmentMeters)), 1,
                                kMaxPiecesPerSegment);
        Vec3d from = start;
        for (int i = 1; i <= pieces; ++i) {
            Vec3d to = end;
            if (i < pieces) {
                const double t = double(i) / pieces;
                if (!world(a + (b - a) * t, to))
                    return;
            }
            NetworkChunk &chunk = chunkFor(from);
            NetworkSegment piece = style;
            put(piece.a, from - chunk.anchor);
            put(piece.b, to - chunk.anchor);
            piece.caps = float((i == 1 ? 1 : 0) + (i == pieces ? 2 : 0));
            const auto at = outline ? chunk.segments.begin() + std::ptrdiff_t(chunk.outlineSegments)
                                    : chunk.segments.end();
            const auto featureAt =
                outline ? chunk.segmentFeatures.begin() + std::ptrdiff_t(chunk.outlineSegments)
                        : chunk.segmentFeatures.end();
            chunk.segments.insert(at, piece);
            chunk.segmentFeatures.insert(featureAt, feature);
            if (outline)
                ++chunk.outlineSegments;
            from = to;
        }
    }

    /*! \brief Adds a node glyph at canvas position \p p. */
    void marker(const QPointF &p, quint32 feature, const NetworkMarker &style)
    {
        Vec3d position;
        if (!world(p, position))
            return;
        NetworkChunk &chunk = chunkFor(position);
        NetworkMarker marker = style;
        put(marker.position, position - chunk.anchor);
        chunk.markers.push_back(marker);
        chunk.markerFeatures.push_back(feature);
    }

private:
    bool world(const QPointF &canvas, Vec3d &out) const
    {
        // P3 (R3): on the terrain's displayed surface where there is one.
        double height = 0.0;
        double lon = 0.0;
        double lat = 0.0;
        if (m_heights && m_frame.isGlobe() &&
            m_frame.canvasToGeodetic(canvas.x(), canvas.y(), lon, lat))
            height = m_heights->heightAt(lon, lat);
        return m_frame.canvasToWorld(canvas.x(), canvas.y(), height, out) && std::isfinite(out.x) &&
               std::isfinite(out.y) && std::isfinite(out.z);
    }

    static void put(float (&dst)[3], const Vec3d &v)
    {
        dst[0] = float(v.x);
        dst[1] = float(v.y);
        dst[2] = float(v.z);
    }

    NetworkChunk &chunkFor(const Vec3d &p)
    {
        const std::array<long long, 3> cell = {(long long)std::floor(p.x / m_span),
                                               (long long)std::floor(p.y / m_span),
                                               (long long)std::floor(p.z / m_span)};
        const auto found = m_chunkOf.find(cell);
        if (found != m_chunkOf.end())
            return m_out.chunks[found->second];
        NetworkChunk chunk;
        chunk.anchor = Vec3d((double(cell[0]) + 0.5) * m_span, (double(cell[1]) + 0.5) * m_span,
                             (double(cell[2]) + 0.5) * m_span);
        m_out.chunks.push_back(std::move(chunk));
        m_chunkOf.emplace(cell, m_out.chunks.size() - 1);
        return m_out.chunks.back();
    }

    const GeoFrame &m_frame;
    const HeightField *m_heights; ///< The surface the points sit on; null for the ellipsoid.
    NetworkSnapshot &m_out;
    double m_span;
    std::map<std::array<long long, 3>, std::size_t> m_chunkOf;
};

} // namespace

/*!
 * \struct NetworkLayerAccess
 * \brief The builders' reads of SWMMModelLayer's private scene cache.
 */
struct NetworkLayerAccess {
    static std::shared_ptr<const NetworkSnapshot>
    build(const SWMMModelLayer &layer, const GeoFrame &frame, const HeightField *heights);
    static std::shared_ptr<const SelectionSnapshot> selection(const SWMMModelLayer &layer,
                                                              const NetworkSnapshot &network);
    static SubcatchmentFills fills(const SWMMModelLayer &layer);
};

std::shared_ptr<const NetworkSnapshot> NetworkLayerAccess::build(const SWMMModelLayer &layer,
                                                                 const GeoFrame &frame,
                                                                 const HeightField *heights)
{
    auto out = std::make_shared<NetworkSnapshot>();
    out->revision = nextRevision();
    if (!layer.isVisible())
        return out;
    const double layerOpacity = std::clamp(layer.opacity(), 0.0, 1.0);
    Accumulator accumulator(frame, heights, *out);

    // Subcatchment outlines: the kind's outline color and width; selected, the selection pen.
    if (layer.showSubcatchments()) {
        const SWMMElementSymbol symbol = layer.subcatchmentSymbol();
        const double kindOpacity = layer.categoryOpacity(SWMMModelLayer::CatSubcatchments);
        NetworkSegment style;
        style.width = float(std::max(0.0, symbol.outlineWidth));
        style.color =
            style.width > 0.0f ? packColor(symbol.outlineColor, kindOpacity * layerOpacity) : 0;
        style.selectedColor = packColor(selectionPenColor("subcatchment"), layerOpacity);
        style.selectedWidth = float(kSelectedOutlineWidth);
        const auto &hidden = layer.m_catchHiddenFlag;
        const auto &polygons = layer.m_catchScenePts;
        for (int i = 0; i < polygons.size(); ++i) {
            if (size_t(i) < hidden.size() && hidden[size_t(i)])
                continue;
            const QVector<QPointF> &polygon = polygons[i];
            if (polygon.size() < 3)
                continue;
            const quint32 feature = accumulator.feature(NetworkFeature::Subcatchment, i);
            for (const auto &ring : OpenSWMM::Render::SubcatchmentGeometry::rings(polygon))
                for (int j = 0; j < ring.count; ++j)
                    accumulator.segment(canvasOf(polygon[ring.first + j]),
                                        canvasOf(polygon[ring.first + (j + 1) % ring.count]),
                                        feature, style, true);
        }
    }

    // Links: the kind's preference pen, its symbol's color and size over it (outlets keep the
    // pen), the feature's color and width over those. The 2D renderer passes the size as a
    // half-width, so a link is twice its size wide; selected, twice the conduit size plus 1.
    if (layer.showLinks()) {
        static constexpr SWMMModelLayer::Category kCategory[5] = {
            SWMMModelLayer::CatConduits, SWMMModelLayer::CatPumps, SWMMModelLayer::CatOrifices,
            SWMMModelLayer::CatWeirs, SWMMModelLayer::CatOutlets};
        const auto *prefs = PreferencesManager::instance();
        struct KindStyle {
            QColor color;
            double size = 1.0;
        };
        const auto kindStyle = [&](const char *kind, const SWMMElementSymbol *symbol) {
            const QPen pen = prefs ? prefs->linkPen(QString::fromLatin1(kind)) : QPen(Qt::blue);
            KindStyle style{pen.color(), pen.widthF()};
            if (symbol) {
                if (symbol->fillColor.isValid())
                    style.color = symbol->fillColor;
                if (symbol->size > 0.0)
                    style.size = symbol->size;
            }
            if (style.size <= 0.0)
                style.size = 1.0;
            return style;
        };
        const SWMMElementSymbol conduit = layer.conduitSymbol();
        const SWMMElementSymbol pump = layer.pumpSymbol();
        const SWMMElementSymbol orifice = layer.orificeSymbol();
        const SWMMElementSymbol weir = layer.weirSymbol();
        const KindStyle kinds[5] = {kindStyle("conduit", &conduit), kindStyle("pump", &pump),
                                    kindStyle("orifice", &orifice), kindStyle("weir", &weir),
                                    kindStyle("outlet", nullptr)};
        const double selectedWidth = 2.0 * ((conduit.size > 0.0 ? conduit.size : 1.0) + 1.0);
        const quint32 selectedColor = packColor(selectionPenColor("link"), layerOpacity);

        const auto &links = layer.m_links;
        const auto &hidden = layer.m_linkHiddenFlag;
        const auto &flat = layer.m_linkSceneFlat;
        const auto &offsets = layer.m_linkVertexOffset;
        const auto &counts = layer.m_linkVertexCount;
        for (size_t i = 0; i < counts.size() && i < offsets.size(); ++i) {
            if (i < hidden.size() && hidden[i])
                continue;
            const uint32_t count = counts[i];
            if (count < 2 || (size_t(offsets[i]) + count) * 2 > flat.size())
                continue;
            const int type =
                (int(i) < links.size() && links[int(i)].linkType >= 0 && links[int(i)].linkType < 5)
                    ? links[int(i)].linkType
                    : 0;
            const SWMMModelLayer::Category category = kCategory[type];
            const QColor colorOverride = layer.featureColor(category, int(i));
            const double sizeOverride = layer.featureSize(category, int(i));
            NetworkSegment style;
            style.color = packColor(colorOverride.isValid() ? colorOverride : kinds[type].color,
                                    layer.categoryOpacity(category) * layerOpacity);
            style.width = float(std::max(
                kMinLinkWidth, 2.0 * (sizeOverride > 0.0 ? sizeOverride : kinds[type].size)));
            style.selectedColor = selectedColor;
            style.selectedWidth = float(selectedWidth);
            const quint32 feature = accumulator.feature(NetworkFeature::Link, int(i));
            const double *p = flat.data() + size_t(offsets[i]) * 2;
            for (uint32_t v = 0; v + 1 < count; ++v)
                accumulator.segment(QPointF(p[2 * v], -p[2 * v + 1]),
                                    QPointF(p[2 * v + 2], -p[2 * v + 3]), feature, style, false);
        }
    }

    // Nodes: the kind's symbol (inlet and virtual junctions their own), the feature's size,
    // shape and color over it; selected, the selection brush and an outline in the selection
    // pen, or the casing tone when the pen and brush agree.
    if (layer.showNodes()) {
        static constexpr SWMMModelLayer::Category kCategory[4] = {
            SWMMModelLayer::CatJunctions, SWMMModelLayer::CatOutfalls, SWMMModelLayer::CatStorage,
            SWMMModelLayer::CatDividers};
        const SWMMElementSymbol symbols[4] = {layer.junctionSymbol(), layer.outfallSymbol(),
                                              layer.storageSymbol(), layer.dividerSymbol()};
        const SWMMElementSymbol inletJunction = layer.inletJunctionSymbol();
        const SWMMElementSymbol virtualJunction = layer.virtualJunctionSymbol();
        const QColor selectedFill = selectionBrushColor("node");
        const QPen selectionPen =
            PreferencesManager::instance()
                ? PreferencesManager::instance()->selectionPen(QStringLiteral("node"))
                : QPen(selectedFill);
        const QColor selectedOutline = selectionPen.color() == selectedFill
                                           ? OpenSWMM::Render::selectionCasingColor(selectedFill)
                                           : selectionPen.color();
        const float selectedOutlineWidth = float(std::max(selectionPen.widthF(), 1.5));

        const auto &nodes = layer.m_nodes;
        const auto &points = layer.m_nodeScenePts;
        const auto &hidden = layer.m_nodeHiddenFlag;
        for (int i = 0; i < nodes.size() && i < points.size(); ++i) {
            if (size_t(i) < hidden.size() && hidden[size_t(i)])
                continue;
            const int type =
                (nodes[i].nodeType >= 0 && nodes[i].nodeType < 4) ? nodes[i].nodeType : 0;
            const bool inlet = type == 0 && nodes[i].isInlet;
            const bool isVirtual = type == 0 && nodes[i].isVirtual && !inlet;
            const SWMMElementSymbol &symbol =
                inlet ? inletJunction : (isVirtual ? virtualJunction : symbols[type]);
            const SWMMModelLayer::Category category = kCategory[type];
            const double sizeOverride = layer.featureSize(category, i);
            const double size = sizeOverride > 0.0 ? sizeOverride : symbol.size;
            if (0.5 * size < kMinNodeRadius)
                continue;
            const int shapeOverride = layer.featureShape(category, i);
            const QColor colorOverride = layer.featureColor(category, i);
            const double kindOpacity = layer.categoryOpacity(category);
            NetworkMarker marker;
            marker.fill = packColor(colorOverride.isValid() ? colorOverride : symbol.fillColor,
                                    kindOpacity * layerOpacity);
            marker.outline = packColor(symbol.outlineColor, kindOpacity * layerOpacity);
            marker.outlineWidth = float(std::max(0.0, symbol.outlineWidth));
            marker.selectedFill = packColor(selectedFill, layerOpacity);
            marker.selectedOutline = packColor(selectedOutline, layerOpacity);
            marker.selectedOutlineWidth = selectedOutlineWidth;
            marker.size = float(size);
            marker.shape = float(shapeOverride >= 0 ? shapeOverride : int(symbol.markerShape));
            accumulator.marker(canvasOf(points[i]), accumulator.feature(NetworkFeature::Node, i),
                               marker);
        }
    }
    return out;
}

std::shared_ptr<const SelectionSnapshot>
NetworkLayerAccess::selection(const SWMMModelLayer &layer, const NetworkSnapshot &network)
{
    auto out = std::make_shared<SelectionSnapshot>();
    out->revision = nextRevision();
    out->networkRevision = network.revision;
    out->flags.assign(network.features.size(), 0);
    for (size_t f = 0; f < network.features.size(); ++f) {
        const NetworkFeature &feature = network.features[f];
        const std::vector<uint8_t> &flags =
            feature.kind == NetworkFeature::Node
                ? layer.m_nodeSelectedFlag
                : (feature.kind == NetworkFeature::Link ? layer.m_linkSelectedFlag
                                                        : layer.m_catchSelectedFlag);
        out->flags[f] = feature.index >= 0 && size_t(feature.index) < flags.size() &&
                                flags[size_t(feature.index)]
                            ? 1
                            : 0;
    }
    return out;
}

std::size_t NetworkSnapshot::segmentCount() const
{
    std::size_t n = 0;
    for (const NetworkChunk &chunk : chunks)
        n += chunk.segments.size();
    return n;
}

std::size_t NetworkSnapshot::markerCount() const
{
    std::size_t n = 0;
    for (const NetworkChunk &chunk : chunks)
        n += chunk.markers.size();
    return n;
}

std::shared_ptr<const NetworkSnapshot>
buildNetworkSnapshot(const SWMMModelLayer &layer, const GeoFrame &frame, const HeightField *heights)
{
    return NetworkLayerAccess::build(layer, frame, heights);
}

std::shared_ptr<const SelectionSnapshot> buildSelectionSnapshot(const SWMMModelLayer &layer,
                                                                const NetworkSnapshot &network)
{
    return NetworkLayerAccess::selection(layer, network);
}

SubcatchmentFills NetworkLayerAccess::fills(const SWMMModelLayer &layer)
{
    SubcatchmentFills out;
    if (!layer.isVisible() || !layer.showSubcatchments())
        return out;
    out.color = layer.subcatchmentSymbol().fillColor;
    out.color.setAlphaF(
        out.color.alphaF() *
        std::clamp<double>(layer.categoryOpacity(SWMMModelLayer::CatSubcatchments), 0.0, 1.0));
    const auto &hidden = layer.m_catchHiddenFlag;
    const auto &polygons = layer.m_catchScenePts;
    for (int i = 0; i < polygons.size(); ++i) {
        if (size_t(i) < hidden.size() && hidden[size_t(i)])
            continue;
        if (polygons[i].size() >= 3)
            out.polygons.append(polygons[i]);
    }
    return out;
}

SubcatchmentFills subcatchmentFills(const SWMMModelLayer &layer)
{
    return NetworkLayerAccess::fills(layer);
}

} // namespace openswmmvis::scene
