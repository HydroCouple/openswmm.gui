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
#include "core/swmmunits.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "layers/traceanalysislayer.h"
#include "render/linkstroke.h"
#include "render/markershape.h"
#include "render/selectioncasing.h"
#include "render/subcatchmentgeometry.h"
#include "render/sublayers/feature/featuresublayer.h"
#include "render/sublayers/feature/featuresublayerstyle.h"
#include "render/sublayers/surchargesublayer.h"
#include "scene/geoframe.h"
#include "scene/scenecameramodel.h"
#include "ui/sectionview/xsectsampler.h" // linkFullDepth, linkSectionExtent (N1), as the Profile Plot

#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_output.h>

#include <QBrush>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPen>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <tuple>

namespace openswmmvis::scene
{

namespace
{

constexpr int kMaxPiecesPerSegment = 64; ///< Pieces one straight segment is split into, at most.
constexpr double kMinLinkWidth = 3.0;    ///< Thinnest link, logical pixels (R20).
constexpr double kMinNodeRadius = 1.0;        ///< Smaller glyphs are not drawn (kMinPx in 2D).
constexpr double kStemWidth = 2.0;            ///< Node stem (R4, R20), logical pixels.
constexpr double kSelectedStemWidth = 3.0;    ///< Selected node stem, logical pixels.
constexpr double kMinBodyDiameter = 1.2;      ///< P4.8 (R25): a node body's least diameter, meters.
constexpr double kBodyOverSection = 1.25;     ///< A body over the deepest section that joins it.
constexpr double kMinStubHeight = 0.5;        ///< A body without a depth (an outfall), meters.
constexpr double kStemTolerance = 0.05;  ///< No stem where the rim is this near the terrain, m.
constexpr double kOutletLineWidth = 3.0; ///< R12: the 2D outlet line (1.5), R20's 3D minimum.
constexpr double kSelectedOutletLineWidth = 3.0; ///< The 2D 2.0, no thinner than the line.
constexpr double kMinGageRadius = 1.0;     ///< SWMMLayerQSGRenderer draws no smaller gage, pixels.
constexpr double kArrowAheadMeters = 10.0; ///< R13: how far ahead an arrow's toward point lies.

/*!
 * \brief PF8: a pen style as NetworkSegment::pattern's code, Qt's own value (2 Dash, 3 Dot,
 *        4 DashDot, 5 DashDotDot; PF9: 6 Custom with a drawable \p custom list); 1 (solid) for
 *        any other.
 */
int strokeCode(Qt::PenStyle style, const QList<qreal> &custom)
{
    if (style == Qt::CustomDashLine)
        return OpenSWMM::Render::isDrawableDashPattern(custom) ? int(style) : int(Qt::SolidLine);
    return style >= Qt::DashLine && style <= Qt::DashDotDotLine ? int(style) : int(Qt::SolidLine);
}

/*!
 * \brief PF8: the length of \p code's pattern in line widths ({4, 2} dashes, {1, 2} dots,
 *        {4, 2, 1, 2}, {4, 2, 1, 2, 1, 2}; PF9: a custom stroke's \p custom list), as
 *        network_line.vert's; 0: solid.
 */
double strokeUnits(int code, const QList<qreal> &custom)
{
    switch (code) {
    case Qt::CustomDashLine:
        return std::accumulate(custom.cbegin(), custom.cend(), 0.0);
    case Qt::DashLine:
        return 6.0;
    case Qt::DotLine:
        return 3.0;
    case Qt::DashDotLine:
        return 9.0;
    case Qt::DashDotDotLine:
        return 12.0;
    default:
        return 0.0;
    }
}

/*! \brief PF8: a pen cap as NetworkSegment::dashCap: 0 flat, 1 square, 2 round. */
float strokeCap(Qt::PenCapStyle cap)
{
    return cap == Qt::SquareCap ? 1.0f : cap == Qt::RoundCap ? 2.0f : 0.0f;
}

/*! \brief PF9: \p custom into NetworkSegment::custom when it is a drawable list, zeros after its
 *         last length; all zeros otherwise. */
void putCustom(NetworkSegment &segment, const QList<qreal> &custom)
{
    std::fill(std::begin(segment.custom), std::end(segment.custom), 0.0f);
    if (!OpenSWMM::Render::isDrawableDashPattern(custom))
        return;
    for (qsizetype i = 0; i < custom.size(); ++i)
        segment.custom[i] = float(custom[i]);
}

/*!
 * \brief PF9: Qt's 8x8 pattern of \p style as PipeFillPiece::hatch: rows 0 to 3 in the first
 *        word, 4 to 7 in the second, bit (row % 4) * 8 + column where Qt paints. Read from Qt's own
 *        raster (its brush over an 8x8 image from the origin, once per style), so the 3D water is
 *        hatched as QPainter fills. Solid and any other style: none.
 */
std::array<quint32, 2> hatchMask(Qt::BrushStyle style)
{
    using Masks = std::array<std::array<quint32, 2>, std::size_t(Qt::DiagCrossPattern) + 1>;
    static const Masks masks = [] {
        Masks all{};
        for (int s = Qt::Dense1Pattern; s <= Qt::DiagCrossPattern; ++s) {
            QImage image(8, 8, QImage::Format_ARGB32);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            painter.fillRect(QRect(0, 0, 8, 8), QBrush(Qt::black, Qt::BrushStyle(s)));
            painter.end();
            for (int row = 0; row < 8; ++row)
                for (int column = 0; column < 8; ++column)
                    if (qAlpha(image.pixel(column, row)) > 0)
                        all[std::size_t(s)][std::size_t(row / 4)] |= 1u << ((row % 4) * 8 + column);
        }
        return all;
    }();
    return style > Qt::SolidPattern && style <= Qt::DiagCrossPattern ? masks[std::size_t(style)]
                                                                     : std::array<quint32, 2>{};
}

/*! \brief C2: a results row's marker shape as the network marker's (the same five values). */
int rowMarkerShape(OpenSWMM::Render::PointFeatureSublayerStyle::MarkerShape shape)
{
    using Row = OpenSWMM::Render::PointFeatureSublayerStyle;
    using Shape = OpenSWMM::Render::MarkerShape;
    static_assert(int(Row::Circle) == int(Shape::Circle) &&
                  int(Row::Square) == int(Shape::Square) &&
                  int(Row::Triangle) == int(Shape::Triangle) &&
                  int(Row::Diamond) == int(Shape::Diamond) && int(Row::Star) == int(Shape::Star));
    return int(shape);
}
constexpr double kMinGlyphSize = 8.0; ///< R20: node and gage glyphs drawn at least this across, px.
constexpr double kFudgeFeet = 0.0001; ///< R40: SWMM's FUDGE, the surcharge test's tolerance, feet.
/// Pipe fullness: the water's radius over the tube's, so the wall shows a rim at the water line.
constexpr double kFillShare = 0.97;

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
 * \brief Pipe fullness: where water stands in a link drawn as a tube, by the Profile Plot's rules
 *        (hglInletOutletInv, hglEdgeCrown), project length units (NetworkConduit).
 * \param type The link's type: 0 a conduit, 2 an orifice, 3 a weir.
 * \param crest A weir's crest height over its from-node's invert.
 * \param openTop The section is open (an open channel or a street): no crown.
 */
NetworkConduit conduitLevels(int type, double invertFrom, double invertTo, double offsetUp,
                             double offsetDown, double crest, double yFull, bool openTop)
{
    NetworkConduit conduit;
    if (type == 0) {
        conduit.floor[0] = invertFrom + offsetUp;
        conduit.floor[1] = invertTo + offsetDown;
    } else {
        // An orifice's sill or a weir's crest: over the from-node's invert, at both ends.
        conduit.floor[0] = conduit.floor[1] = invertFrom + (type == 2 ? offsetUp : crest);
    }
    for (int end = 0; end < 2; ++end) {
        conduit.axis[end] = conduit.floor[end] + 0.5 * yFull;
        if (type != 3 && !openTop)
            conduit.crown[end] = conduit.floor[end] + yFull;
    }
    conduit.yFull = yFull;
    return conduit;
}

/*!
 * \class Accumulator
 * \brief Places instances in the world and files them by canvas square (R32).
 */
class Accumulator
{
public:
    /*! \param origin The canvas point the kNetworkCellMeters squares count from. */
    Accumulator(const GeoFrame &frame, const HeightField *heights, NetworkSnapshot &out,
                const QPointF &origin)
        : m_frame(frame), m_heights(heights), m_out(out),
          m_span(frame.isGlobe() ? GeoFrame::kAnchorSpan
                                 : GeoFrame::kAnchorSpan / std::max(frame.metersPerUnit(), 1e-12)),
          m_origin(origin), m_cell(kNetworkCellMeters / std::max(frame.metersPerUnit(), 1e-12))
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
     * \param heightA, heightB The ends' heights over the ellipsoid, meters, both or neither
     *        (D14: a model elevation); the points between are interpolated. None: on the terrain.
     * \param conduitPieces Pipe fullness: where to record each piece, with its share of the
     *        link's length between \p tA at \p a and \p tB at \p b; null: nowhere.
     */
    void segment(const QPointF &a, const QPointF &b, quint32 feature, const NetworkSegment &style,
                 bool outline, std::optional<double> heightA = {},
                 std::optional<double> heightB = {},
                 std::vector<NetworkConduitPiece> *conduitPieces = nullptr, double tA = 0.0,
                 double tB = 1.0)
    {
        if (!heightA || !heightB)
            heightA = heightB = std::nullopt;
        Vec3d start;
        Vec3d end;
        if (!world(a, heightA, start) || !world(b, heightB, end))
            return;
        int pieces = 1;
        if (m_frame.isGlobe())
            pieces = std::clamp(
                int(std::ceil((end - start).length() /
                              (heightA ? kMaxElevatedSegmentMeters : kMaxSegmentMeters))),
                1, kMaxPiecesPerSegment);
        Vec3d from = start;
        for (int i = 1; i <= pieces; ++i) {
            Vec3d to = end;
            if (i < pieces) {
                const double t = double(i) / pieces;
                std::optional<double> height;
                if (heightA)
                    height = *heightA + (*heightB - *heightA) * t;
                if (!world(a + (b - a) * t, height, to))
                    return;
            }
            NetworkChunk &chunk = chunkFor(from, a + (b - a) * (double(i - 1) / pieces));
            NetworkSegment piece = style;
            put(piece.a, from - chunk.anchor);
            put(piece.b, to - chunk.anchor);
            if (style.caps != kBodyCaps && style.caps != kStemCaps)
                piece.caps = float((i == 1 ? 1 : 0) + (i == pieces ? 2 : 0));
            if (style.tube > 0.0f) { // N1: a run-on to a mitre is at the segment's own ends
                if (i > 1)
                    piece.runOn[0] = 0.0f;
                if (i < pieces)
                    piece.runOn[1] = 0.0f;
            }
            const auto at = outline ? chunk.segments.begin() + std::ptrdiff_t(chunk.outlineSegments)
                                    : chunk.segments.end();
            const auto featureAt =
                outline ? chunk.segmentFeatures.begin() + std::ptrdiff_t(chunk.outlineSegments)
                        : chunk.segmentFeatures.end();
            chunk.segments.insert(at, piece);
            chunk.segmentFeatures.insert(featureAt, feature);
            if (outline)
                ++chunk.outlineSegments;
            if (conduitPieces) {
                NetworkConduitPiece record;
                record.chunk = quint32(&chunk - m_out.chunks.data());
                std::copy(piece.a, piece.a + 3, record.a);
                std::copy(piece.b, piece.b + 3, record.b);
                record.t0 = float(i == 1 ? tA : tA + (tB - tA) * double(i - 1) / pieces);
                record.t1 = float(i == pieces ? tB : tA + (tB - tA) * double(i) / pieces);
                conduitPieces->push_back(record);
            }
            from = to;
        }
    }

    /*!
     * \brief Adds a node glyph at canvas position \p p, \p height over the ellipsoid (none: on the
     *        surface).
     */
    void marker(const QPointF &p, quint32 feature, const NetworkMarker &style,
                std::optional<double> height = std::nullopt)
    {
        Vec3d position;
        if (!world(p, height, position))
            return;
        NetworkChunk &chunk = chunkFor(position, p);
        NetworkMarker marker = style;
        put(marker.position, position - chunk.anchor);
        chunk.markers.push_back(marker);
        chunk.markerFeatures.push_back(feature);
    }

    /*!
     * \brief T3b: a storage unit's prism on its footprint \p polygon (canvas): the cap's
     *        \p triangles (SubcatchmentGeometry::triangulate) at \p top, and two triangles per
     *        edge of its \p rings from \p top down to \p bottom (heights over the ellipsoid,
     *        meters), filed with the node at canvas \p at.
     * \return False, and nothing added, when a corner cannot be placed.
     */
    bool prism(const QPointF &at, quint32 feature, const QVector<QPointF> &polygon,
               const QVector<OpenSWMM::Render::SubcatchmentGeometry::RingRange> &rings,
               const QVector<QPointF> &triangles, double top, double bottom,
               const NetworkPrismVertex &style)
    {
        Vec3d node;
        if (!world(at, top, node))
            return false;
        std::vector<Vec3d> corners;
        const auto add = [&](const QPointF &p, double height) {
            Vec3d w;
            if (!world(p, height, w))
                return false;
            corners.push_back(w);
            return true;
        };
        for (qsizetype t = 0; t + 2 < triangles.size(); t += 3)
            for (qsizetype k = 0; k < 3; ++k)
                if (!add(triangles[t + k], top))
                    return false;
        for (const auto &ring : rings)
            for (int j = 0; j < ring.count; ++j) {
                const QPointF &a = polygon[ring.first + j];
                const QPointF &b = polygon[ring.first + (j + 1) % ring.count];
                if (!add(a, top) || !add(b, top) || !add(b, bottom) || !add(a, top) ||
                    !add(b, bottom) || !add(a, bottom))
                    return false;
            }
        NetworkChunk &chunk = chunkFor(node, at);
        for (std::size_t v = 0; v < corners.size(); ++v) {
            NetworkPrismVertex vertex = style;
            put(vertex.position, corners[v] - chunk.anchor);
            chunk.prisms.push_back(vertex);
            if (v % 3 == 0)
                chunk.prismFeatures.push_back(feature);
        }
        return true;
    }

    /*!
     * \brief R40: a node's station at canvas position \p p, \p height over the ellipsoid (none:
     *        where its glyph sits, on the terrain).
     */
    void station(const QPointF &p, quint32 feature, double surchargeHead,
                 std::optional<double> height)
    {
        NetworkStation station;
        if (!world(p, height, station.ground))
            return;
        station.feature = feature;
        station.surchargeHead = surchargeHead;
        m_out.stations.push_back(station);
    }

    /*!
     * \brief Adds a link's arrowhead at canvas position \p at, its tip toward canvas \p toward,
     *        both at \p height over the ellipsoid (none: on the terrain).
     */
    void arrow(const QPointF &at, const QPointF &toward, std::optional<double> height,
               const NetworkArrow &style)
    {
        Vec3d position;
        Vec3d ahead;
        if (!world(at, height, position) || !world(toward, height, ahead))
            return;
        NetworkChunk &chunk = chunkFor(position, at);
        NetworkArrow arrow = style;
        put(arrow.position, position - chunk.anchor);
        put(arrow.toward, ahead - chunk.anchor);
        chunk.arrows.push_back(arrow);
    }

    /*!
     * \brief The surface's displayed height under canvas position \p p, meters: the terrain, the
     *        mesh bed or the datum plane (HeightField::heightAt); 0 without a field or a globe.
     */
    [[nodiscard]] double surfaceAt(const QPointF &p) const
    {
        double lon = 0.0;
        double lat = 0.0;
        if (m_heights && m_frame.isGlobe() && m_frame.canvasToGeodetic(p.x(), p.y(), lon, lat))
            return m_heights->heightAt(lon, lat);
        return 0.0;
    }

    /*!
     * \brief The ground under canvas position \p p where there is one (HeightField::groundAt):
     *        nothing over the datum plane, so stems and ground rings have nothing to meet there.
     */
    [[nodiscard]] std::optional<double> groundAt(const QPointF &p) const
    {
        double lon = 0.0;
        double lat = 0.0;
        if (m_heights && m_frame.isGlobe() && m_frame.canvasToGeodetic(p.x(), p.y(), lon, lat))
            return m_heights->groundAt(lon, lat);
        return std::nullopt;
    }

private:
    /*! \brief \p canvas at \p height over the ellipsoid, or on the terrain (P3, R3) without one. */
    bool world(const QPointF &canvas, std::optional<double> height, Vec3d &out) const
    {
        return m_frame.canvasToWorld(canvas.x(), canvas.y(), height ? *height : surfaceAt(canvas),
                                     out) &&
               std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
    }

    static void put(float (&dst)[3], const Vec3d &v)
    {
        dst[0] = float(v.x);
        dst[1] = float(v.y);
        dst[2] = float(v.z);
    }

    /*!
     * \brief The chunk of the canvas square holding \p canvas (R32), \p p its world position: a
     *        new one when the square has none or its chunk is full. A new chunk's anchor is the
     *        center of the kAnchorSpan cube holding \p p, so its offsets stay small.
     */
    NetworkChunk &chunkFor(const Vec3d &p, const QPointF &canvas)
    {
        const std::array<long long, 2> cell = {
            (long long)std::floor((canvas.x() - m_origin.x()) / m_cell),
            (long long)std::floor((canvas.y() - m_origin.y()) / m_cell)};
        const auto found = m_chunkOf.find(cell);
        if (found != m_chunkOf.end()) {
            NetworkChunk &chunk = m_out.chunks[found->second];
            if (chunk.segments.size() + chunk.markers.size() + chunk.arrows.size() <
                kMaxNetworkChunkInstances)
                return chunk;
        }
        NetworkChunk chunk;
        chunk.anchor = Vec3d((std::floor(p.x / m_span) + 0.5) * m_span,
                             (std::floor(p.y / m_span) + 0.5) * m_span,
                             (std::floor(p.z / m_span) + 0.5) * m_span);
        m_out.chunks.push_back(std::move(chunk));
        m_chunkOf[cell] = m_out.chunks.size() - 1;
        return m_out.chunks.back();
    }

    const GeoFrame &m_frame;
    const HeightField *m_heights; ///< The surface the points sit on; null for the ellipsoid.
    NetworkSnapshot &m_out;
    double m_span;
    QPointF m_origin; ///< R32: where the canvas squares count from.
    double m_cell;    ///< R32: their side, canvas units.
    std::map<std::array<long long, 2>, std::size_t> m_chunkOf; ///< A square's newest chunk.
};

/*! \brief Meters per project length unit of \p layer's model, by its FLOW_UNITS. */
double metersPerProjectLength(const SWMMModelLayer &layer)
{
    const QString flowUnits =
        layer.getOption(QByteArrayLiteral("FLOW_UNITS"), QStringLiteral("CFS")).toUpper();
    return (flowUnits == QLatin1String("CMS") || flowUnits == QLatin1String("LPS") ||
            flowUnits == QLatin1String("MLD"))
               ? 1.0
               : core::units::kFtToM;
}

} // namespace

/*!
 * \struct NetworkLayerAccess
 * \brief The builders' reads of SWMMModelLayer's private scene cache.
 */
struct NetworkLayerAccess {
    static std::shared_ptr<const NetworkSnapshot>
    build(const SWMMModelLayer &layer, const GeoFrame &frame, const HeightField *heights,
          NetworkPlacement placement, bool resultsOnly, const SWMMResultsLayer *results);
    static std::shared_ptr<const SelectionSnapshot> selection(const SWMMModelLayer &layer,
                                                              const NetworkSnapshot &network);
    static QString name(const SWMMModelLayer &layer, const NetworkFeature &feature);
    static std::optional<double> lowestElevation(const SWMMModelLayer &layer);
};

QString NetworkLayerAccess::name(const SWMMModelLayer &layer, const NetworkFeature &feature)
{
    const auto rowName = [&](const auto &rows) {
        return feature.index >= 0 && feature.index < rows.size() ? rows[feature.index].name
                                                                 : QString();
    };
    switch (feature.kind) {
    case NetworkFeature::Node:
        return rowName(layer.m_nodes);
    case NetworkFeature::Link:
        return rowName(layer.m_links);
    case NetworkFeature::Subcatchment:
        return rowName(layer.m_catchments);
    case NetworkFeature::Gage:
        return rowName(layer.m_gages);
    case NetworkFeature::Vector:
        break; // P4.6d: a GIS layer's, not the model's
    }
    return {};
}

std::shared_ptr<const NetworkSnapshot>
NetworkLayerAccess::build(const SWMMModelLayer &layer, const GeoFrame &frame,
                          const HeightField *heights, NetworkPlacement placement, bool resultsOnly,
                          const SWMMResultsLayer *results)
{
    auto out = std::make_shared<NetworkSnapshot>();
    out->revision = nextRevision();
    if (!layer.isVisible() && !resultsOnly)
        return out;
    // R34: for the results alone every model color is transparent.
    const double layerOpacity = resultsOnly ? 0.0 : std::clamp(layer.opacity(), 0.0, 1.0);
    // R32: the chunks' canvas squares count from the nodes' south-west corner.
    QPointF origin(std::numeric_limits<double>::infinity(),
                   std::numeric_limits<double>::infinity());
    for (const QPointF &scene : layer.m_nodeScenePts) {
        const QPointF canvas = canvasOf(scene);
        if (std::isfinite(canvas.x()) && std::isfinite(canvas.y()))
            origin = QPointF(std::min(origin.x(), canvas.x()), std::min(origin.y(), canvas.y()));
    }
    if (!std::isfinite(origin.x()))
        origin = QPointF(0.0, 0.0);
    Accumulator accumulator(frame, heights, *out, origin);
    // C2: a shown results row replaces its kind's static style (the 2D results layer paints its
    // items over the model's); the per-step colors stay ResultColorsSnapshot's.
    const double resultsOpacity = results ? std::clamp(results->opacity(), 0.0, 1.0) : 0.0;
    const auto shownRow =
        [&](SWMMModelLayer::Category category) -> const OpenSWMM::Render::FeatureSublayer * {
        const OpenSWMM::Render::FeatureSublayer *row =
            results ? results->featureSublayer(category) : nullptr;
        return row && row->isVisible() && row->opacity() > 0.0 ? row : nullptr;
    };

    // Plan D14: with a terrain the model's elevations. The engine's lengths are project units.
    SWMM_Engine engine = layer.engine();
    // P4.7 (R17): On surface keeps every point on the ground (no stems, no tubes); see-through
    // elevates the network but draws it on top of the ground. Datum (owner, 2026-12-09): the
    // ground is the terrain or the 2D mesh's bed; over the datum plane alone On surface lays the
    // network flat on the plane and everything draws on top: nothing can hide it. The placement
    // is explicit (owner 2026-12-10): a Ground's default comes from the display model.
    const bool ground = heights && heights->hasSurface();
    out->elevated =
        heights && frame.isGlobe() && engine && placement != NetworkPlacement::OnSurface;
    out->onTop = !out->elevated || !ground || placement == NetworkPlacement::AtInvertsSeeThrough;
    const double metersPerLength = metersPerProjectLength(layer);
    out->metersPerLength = metersPerLength;
    // P4.8 (R25): the deepest section that joins each node, meters, for a stub's height; N1: the
    // widest, for its body's width.
    std::vector<double> joinedDepth(out->elevated ? std::size_t(layer.m_nodes.size()) : 0, 0.0);
    std::vector<double> joinedWidth(joinedDepth.size(), 0.0);
    // A node's invert as displayed (R2, R3).
    const auto displayedInvert = [&](int node, double offset) {
        double invert = 0.0;
        swmm_node_get_invert_elev(engine, node, &invert);
        return heights->relief((invert + offset) * metersPerLength);
    };
    // R40: the head (project length units) at or over which each node carries a surcharge cone
    // (NetworkStation). Owner 2026-12-12 ("they only need to be shown when surcharged as is shown
    // in the 1d profiles"): the Profile Plot's flooding test, invert + max depth + surcharge depth
    // (ProfilePlotWidget; a virtual junction's rim depth stands in for its max depth, as the
    // profile's renderRimDepth), for every node but an outfall, under any routing. The crown rule
    // the engine's surcharge statistic uses stood a cone on every node whose head was over its
    // highest pipe crown, which in a surcharged sewer is most of them.
    std::vector<double> surchargeHead(std::size_t(layer.m_nodes.size()),
                                      std::numeric_limits<double>::quiet_NaN());
    if (engine) {
        const auto &nodes = layer.m_nodes;
        const double fudge = kFudgeFeet * (metersPerLength == 1.0 ? core::units::kFtToM : 1.0);
        for (int n = 0; n < nodes.size(); ++n) {
            if (nodes[n].nodeType == 1)
                continue; // An outfall is never surcharged (an open boundary).
            double invert = 0.0, maxDepth = 0.0, surchargeDepth = 0.0, rimDepth = 0.0;
            int isVirtual = 0;
            swmm_node_get_invert_elev(engine, n, &invert);
            swmm_node_get_max_depth(engine, n, &maxDepth);
            swmm_node_get_surcharge_depth(engine, n, &surchargeDepth);
            swmm_node_is_virtual(engine, n, &isVirtual);
            swmm_node_get_rim_depth(engine, n, &rimDepth);
            const double rim = (isVirtual != 0 && rimDepth > 0.0) ? rimDepth : maxDepth;
            if (!std::isfinite(invert) || !std::isfinite(rim))
                continue;
            // Less SWMM's FUDGE, so a head the engine holds at the rim (a flooding node under
            // kinematic wave) counts, as the profile's "at or over" does.
            surchargeHead[std::size_t(n)] =
                invert + rim + std::max(0.0, std::isfinite(surchargeDepth) ? surchargeDepth : 0.0) -
                fudge;
        }
    }

    // Subcatchments: the fill and the outline are the ground decal's (catchmentsnapshot.h, owner
    // 2026-12-10, W); extruded, the prism's (ExtrusionPass). The network keeps the outlet lines.
    if (layer.showSubcatchments()) {
        const auto &hidden = layer.m_catchHiddenFlag;
        std::vector<int> features(std::size_t(layer.m_catchScenePts.size()), -1);
        // R12: each one's outlet line, from inside it to its outlet, among the outlines in the 2D
        // outlet-line pens (solid: the line pipeline draws no dashes).
        NetworkSegment outlet;
        outlet.color = packColor(QColor(110, 110, 110, 200), layerOpacity);
        outlet.width = float(kOutletLineWidth);
        outlet.selectedColor = packColor(QColor(255, 140, 0, 230), layerOpacity);
        outlet.selectedWidth = float(kSelectedOutletLineWidth);
        outlet.onSurface = 1.0f;
        for (const auto &line : layer.m_catchOutletLines) {
            const int i = line.catchIdx;
            if (i < 0 || std::size_t(i) >= features.size() ||
                (size_t(i) < hidden.size() && hidden[size_t(i)]))
                continue;
            if (features[std::size_t(i)] < 0)
                features[std::size_t(i)] =
                    int(accumulator.feature(NetworkFeature::Subcatchment, i));
            accumulator.segment(canvasOf(line.line.p1()), canvasOf(line.line.p2()),
                                quint32(features[std::size_t(i)]), outlet, true);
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
        // R13: each kind's flow-direction arrowheads, as SWMMLayerQSGRenderer draws them (outlets
        // by their own symbol), faded by the kind's opacity.
        const SWMMElementSymbol *arrowSymbols[5] = {&conduit, &pump, &orifice, &weir,
                                                    &layer.m_outletSym};
        const double aheadUnits = kArrowAheadMeters / std::max(frame.metersPerUnit(), 1e-12);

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
            // C2: a shown results row's line width and dash; none when it draws a dot instead.
            const OpenSWMM::Render::FeatureSublayer *resultRow = shownRow(category);
            const OpenSWMM::Render::LineFeatureSublayerStyle *lineRow =
                resultRow ? resultRow->lineStyle() : nullptr;
            if (lineRow && lineRow->renderAsLine()) {
                style.width =
                    float(std::max(kMinLinkWidth, 2.0 * std::max(0.5, lineRow->lineWidthPx())));
                const QList<qreal> custom = lineRow->customDash();
                const int code = strokeCode(lineRow->dashPattern(), custom);
                style.pattern = float(code);
                style.dash = float(strokeUnits(code, custom) * style.width);
                // PF9: the row's list (a custom stroke's, or a custom class's under C3's flag)
                // and its caps, round by default as 2D draws the row.
                putCustom(style, custom);
                style.dashCap = strokeCap(lineRow->capStyle());
            }
            style.selectedColor = selectedColor;
            style.selectedWidth = std::max(float(selectedWidth), style.width);
            const quint32 feature = accumulator.feature(NetworkFeature::Link, int(i));
            const double *p = flat.data() + size_t(offsets[i]) * 2;
            // R1, P4.8: elevated by the Profile Plot's rules (profileplotwidget.cpp), along the
            // canvas length: a conduit from the from-node's invert plus the inlet offset to the
            // to-node's plus the outlet offset; an orifice level at the from-node's invert plus
            // its offset (its sill); a weir and an outlet level at the from-node's invert plus
            // the crest height; a pump from invert to invert. P4.4: on the axis, half the
            // section's full depth higher (linkFullDepth, as the profile: geom1 is a table index
            // for irregular and street sections), as a tube of that diameter; pumps, outlets and
            // dummies have no section: lines.
            std::optional<double> up;
            std::optional<double> down;
            NetworkSegment linkStyle = style;
            NetworkConduit *tubeLevels = nullptr; // Pipe fullness: the tube's levels and pieces.
            if (out->elevated && int(i) < links.size() && links[int(i)].fromNodeIdx >= 0 &&
                links[int(i)].toNodeIdx >= 0) {
                double offsetUp = 0.0;
                double offsetDown = 0.0;
                swmm_link_get_offset_up(engine, int(i), &offsetUp);
                swmm_link_get_offset_dn(engine, int(i), &offsetDown);
                int shape = SWMM_XSECT_DUMMY;
                double g1 = 0.0, g2 = 0.0, g3 = 0.0, g4 = 0.0;
                openswmmvis::sectionview::SectionExtent section; // N1: depth 0 without one
                if (type != 1 && type != 4 &&
                    swmm_link_get_xsect(engine, int(i), &shape, &g1, &g2, &g3, &g4) == SWMM_OK &&
                    shape != SWMM_XSECT_DUMMY)
                    section = openswmmvis::sectionview::linkSectionExtent(
                        engine, int(i), shape, g1, g2, g3, g4, metersPerLength == 1.0);
                const double depth = section.depth;
                const bool openTop = section.openTop;
                const int from = links[int(i)].fromNodeIdx;
                const int to = links[int(i)].toNodeIdx;
                if (type == 0) {
                    up = displayedInvert(from, offsetUp + 0.5 * depth);
                    down = displayedInvert(to, offsetDown + 0.5 * depth);
                } else if (type == 1) {
                    up = displayedInvert(from, 0.0);
                    down = displayedInvert(to, 0.0);
                } else {
                    double level = offsetUp; // an orifice's sill
                    if (type != 2)
                        swmm_link_get_crest_height(engine, int(i), &level);
                    up = down = displayedInvert(from, level + 0.5 * depth);
                }
                linkStyle.tube = float(depth * metersPerLength);
                // N1: a tube's section: its kind, its width (a trough's at its top) and a
                // trough's floor, meters; each piece's run-on to a bend's mitre is below.
                if (depth > 0.0 && section.solid != openswmmvis::sectionview::SectionSolid::Round) {
                    linkStyle.section[0] = float(int(section.solid));
                    linkStyle.section[1] = float(section.top * metersPerLength);
                    linkStyle.section[2] = float(section.bottom * metersPerLength);
                }
                // Pipe fullness: where water stands in the tube, by the Profile Plot's rules.
                if (depth > 0.0) {
                    double invert[2] = {0.0, 0.0};
                    swmm_node_get_invert_elev(engine, from, &invert[0]);
                    swmm_node_get_invert_elev(engine, to, &invert[1]);
                    double crest = 0.0;
                    if (type == 3)
                        swmm_link_get_crest_height(engine, int(i), &crest);
                    out->conduits.push_back(conduitLevels(type, invert[0], invert[1], offsetUp,
                                                          offsetDown, crest, depth, openTop));
                    tubeLevels = &out->conduits.back();
                    tubeLevels->feature = feature;
                    tubeLevels->node[0] = from;
                    tubeLevels->node[1] = to;
                    tubeLevels->tube = linkStyle.tube;
                    std::copy(linkStyle.section, linkStyle.section + 3, tubeLevels->section); // N1
                }
                for (const int node : {from, to})
                    if (std::size_t(node) < joinedDepth.size()) {
                        joinedDepth[std::size_t(node)] =
                            std::max(joinedDepth[std::size_t(node)], depth * metersPerLength);
                        joinedWidth[std::size_t(node)] =
                            std::max(joinedWidth[std::size_t(node)], section.top * metersPerLength);
                    }
            }
            double total = 0.0;
            for (uint32_t v = 0; v + 1 < count; ++v)
                total += std::hypot(p[2 * v + 2] - p[2 * v], p[2 * v + 3] - p[2 * v + 1]);
            const auto heightAlong = [&](double run) -> std::optional<double> {
                if (!up || !down)
                    return std::nullopt;
                return *up + (*down - *up) * (total > 0.0 ? run / total : 0.0);
            };
            // N1: a box or trough runs on past a bend's vertex to the mitre with the next piece,
            // half its width times the tangent of half the turn (at most its width), so their outer
            // corners meet; a node's end does not.
            const bool mitred =
                linkStyle.tube > 0.0f &&
                (linkStyle.section[0] == float(int(openswmmvis::sectionview::SectionSolid::Box)) ||
                 linkStyle.section[0] ==
                     float(int(openswmmvis::sectionview::SectionSolid::Trough)));
            const auto runOn = [&](uint32_t v) -> float {
                if (!mitred || v == 0 || v + 1 >= count)
                    return 0.0f;
                const double ax = p[2 * v] - p[2 * v - 2];
                const double ay = p[2 * v + 1] - p[2 * v - 1];
                const double bx = p[2 * v + 2] - p[2 * v];
                const double by = p[2 * v + 3] - p[2 * v + 1];
                const double la = std::hypot(ax, ay);
                const double lb = std::hypot(bx, by);
                if (!(la > 0.0) || !(lb > 0.0))
                    return 0.0f;
                const double c = std::clamp((ax * bx + ay * by) / (la * lb), -1.0, 1.0);
                const double tanHalf = std::sqrt((1.0 - c) / std::max(1.0 + c, 1e-12));
                const double width = linkStyle.section[1];
                return float(std::min(0.5 * width * tanHalf, width));
            };
            double run = 0.0;
            for (uint32_t v = 0; v + 1 < count; ++v) {
                const double next =
                    run + std::hypot(p[2 * v + 2] - p[2 * v], p[2 * v + 3] - p[2 * v + 1]);
                NetworkSegment pieceStyle = linkStyle;
                pieceStyle.runOn[0] = runOn(v);
                pieceStyle.runOn[1] = runOn(v + 1);
                accumulator.segment(
                    QPointF(p[2 * v], -p[2 * v + 1]), QPointF(p[2 * v + 2], -p[2 * v + 3]), feature,
                    pieceStyle, false, heightAlong(run), heightAlong(next),
                    tubeLevels ? &tubeLevels->pieces : nullptr, total > 0.0 ? run / total : 0.0,
                    total > 0.0 ? next / total : 0.0);
                run = next;
            }

            // R13: the arrowhead at half the length, along the piece that reaches it (from the
            // from-node toward the to-node), on the link's axis when elevated.
            const auto arrowAtHalfLength = [&](const NetworkArrow &arrow) {
                double reached = 0.0;
                for (uint32_t v = 0; v + 1 < count; ++v) {
                    const QPointF a(p[2 * v], -p[2 * v + 1]);
                    const QPointF b(p[2 * v + 2], -p[2 * v + 3]);
                    const double piece = std::hypot(b.x() - a.x(), b.y() - a.y());
                    if (reached + piece < 0.5 * total || piece <= 0.0) {
                        reached += piece;
                        continue;
                    }
                    const QPointF at = a + (b - a) * ((0.5 * total - reached) / piece);
                    const double ahead = std::min(0.5, aheadUnits / piece);
                    NetworkArrow placed = arrow;
                    placed.span = float(total / (piece * ahead)); // R33
                    accumulator.arrow(at, at + (b - a) * ahead, heightAlong(0.5 * total), placed);
                    break;
                }
            };
            const SWMMElementSymbol &arrowSymbol = *arrowSymbols[type];
            if (arrowSymbol.showArrows && total > 0.0 &&
                !(arrowSymbol.arrowOnlyWhenFlowPos && layer.linkFlow(int(i)) <= 0.0)) {
                NetworkArrow arrow;
                arrow.color = packColor(arrowSymbol.arrowColor,
                                        layer.categoryOpacity(category) * layerOpacity);
                arrow.length = float(arrowSymbol.arrowSize);
                arrow.width = float(arrowSymbol.arrowWidth > 0.0 ? arrowSymbol.arrowWidth
                                                                 : 1.2 * arrowSymbol.arrowSize);
                arrowAtHalfLength(arrow);
            }
            // C2: the row's own arrowheads beside the model's, as the 2D results layer draws them
            // (downstream; the step's flow sign and size scaling come with C3).
            if (lineRow && lineRow->showFlowArrows() && total > 0.0) {
                NetworkArrow arrow;
                arrow.color =
                    packColor(lineRow->arrowColor(), resultRow->opacity() * resultsOpacity);
                arrow.length = float(std::max(2.0, lineRow->arrowLengthPx()));
                arrow.width = float(std::max(1.0, lineRow->arrowWidthPx()));
                arrowAtHalfLength(arrow);
            }
            // C2: a row not drawn as a line puts a dot at the link's middle vertex (2D:
            // elementPosition), on the terrain, with its own feature entry after the link's: so
            // buildResultColors (the last entry of an index wins) colors the dot, and the line
            // keeps the model's color, as in 2D.
            if (lineRow && !lineRow->renderAsLine()) {
                NetworkMarker dot;
                dot.fill = packColor(lineRow->color(), resultRow->opacity() * resultsOpacity);
                dot.outline = 0;
                dot.outlineWidth = 0.0f;
                dot.selectedFill = selectedColor;
                dot.selectedOutline = selectedColor;
                dot.size = float(std::max(2.0, 2.0 * std::max(0.5, lineRow->lineWidthPx())));
                dot.shape = float(int(OpenSWMM::Render::MarkerShape::Circle));
                const uint32_t middle = count / 2;
                accumulator.marker(QPointF(p[2 * middle], -p[2 * middle + 1]),
                                   accumulator.feature(NetworkFeature::Link, int(i)), dot);
            }
        }
    }

    // B3 (owner 2026-12-09): the inlet connectors, as the 2D map draws them (SWMMLayerItem): a
    // dashed line from each inlet's host (a street conduit's midpoint, or the inlet junction) to
    // its capture node, in the Inlet Connectors symbol's color and width, over the links and
    // under the nodes, on the surface. Not a feature: never selected or picked.
    {
        const auto &connectors = layer.inletConnectors();
        if (!connectors.isEmpty()) {
            const SWMMElementSymbol symbol = layer.inletConnectorSymbol();
            NetworkSegment style;
            style.width = float(
                std::max(kMinLinkWidth, symbol.outlineWidth > 0.0 ? symbol.outlineWidth : 1.5));
            style.color = packColor(symbol.fillColor, layerOpacity);
            style.selectedColor = 0;
            style.selectedWidth = style.width;
            style.dash = 7.0f * style.width; // Qt's {4, 3} pattern, in pen widths
            style.onSurface = 1.0f;
            const quint32 feature = accumulator.feature(NetworkFeature::Node, -1);
            for (const auto &connector : connectors)
                accumulator.segment(canvasOf(connector.host), canvasOf(connector.capture), feature,
                                    style, false);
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
            marker.size = float(std::max(size, kMinGlyphSize));
            marker.shape = float(shapeOverride >= 0 ? shapeOverride : int(symbol.markerShape));
            const quint32 feature = accumulator.feature(NetworkFeature::Node, i);
            const QPointF at = canvasOf(points[i]);
            // R40 (owner 2026-12-09): elevated, the station is on the node's top, the higher of
            // its rim (its invert without a body) and the ground; flat, at the glyph.
            std::optional<double> top;
            // Datum (owner 2026-12-09): the ground under the node, none over the plane (no terrain
            // and no mesh there): then the glyph stands on the node's top, with no stem and no
            // ground ring, since there is no ground to meet.
            std::optional<double> surface;
            if (out->elevated) {
                NetworkSegment stem;
                stem.caps = kStemCaps;
                stem.color = marker.fill;
                stem.width = float(kStemWidth);
                stem.selectedColor = packColor(selectionPen.color(), layerOpacity);
                stem.selectedWidth = float(kSelectedStemWidth);
                surface = accumulator.groundAt(at);
                if (isVirtual || type == 1) {
                    // A virtual junction is a break point in a pipe, not a manhole (the profile
                    // draws none), and an outfall is a spill point (owner, 2026-12-08): no body,
                    // R4's stem from the glyph down to the invert.
                    if (surface)
                        accumulator.segment(at, at, feature, stem, false, surface,
                                            displayedInvert(i, 0.0));
                    top = displayedInvert(i, 0.0);
                } else {
                    // P4.8 (R25): a body from the invert to the rim (the profile's manhole), wide
                    // enough that every section that joins it ends inside; a node without a
                    // depth gets a stub over its links. A stem joins the glyph on the terrain
                    // and the rim where they differ.
                    const double joined =
                        std::size_t(i) < joinedDepth.size() ? joinedDepth[std::size_t(i)] : 0.0;
                    const double widest =
                        std::size_t(i) < joinedWidth.size() ? joinedWidth[std::size_t(i)] : 0.0;
                    double depth = 0.0;
                    swmm_node_get_max_depth(engine, i, &depth);
                    depth *= metersPerLength;
                    if (!std::isfinite(depth) || !(depth > 0.0))
                        depth = std::max(kBodyOverSection * joined, kMinStubHeight);
                    const double rim = displayedInvert(i, depth / metersPerLength);
                    NetworkSegment body = stem;
                    body.caps = kBodyCaps;
                    double across = std::max(kMinBodyDiameter, kBodyOverSection * widest);
                    if (type == SWMM_NODE_STORAGE) {
                        // T1 (owner 2026-12-10): a storage unit without a footprint is a cylinder
                        // a little wider than a junction's body there (the symbol's bodyScale),
                        // in the symbol's body color; its surface area no longer sizes it.
                        across *= std::max(1.0, symbol.bodyScale);
                        if (!colorOverride.isValid() && symbol.bodyColor.isValid())
                            body.color = packColor(symbol.bodyColor, kindOpacity * layerOpacity);
                    }
                    body.tube = float(across);
                    // T3b (owner 2026-12-14): a storage unit with a footprint is a prism on it
                    // from its invert to its rim, among the solids in the cylinder's place, in
                    // the cylinder's colors.
                    bool prism = false;
                    if (type == SWMM_NODE_STORAGE && nodes[i].footprintScene.size() >= 3) {
                        namespace Geometry = OpenSWMM::Render::SubcatchmentGeometry;
                        QVector<QPointF> polygon;
                        polygon.reserve(nodes[i].footprintScene.size());
                        for (const QPointF &p : nodes[i].footprintScene)
                            polygon.append(canvasOf(p));
                        const QVector<Geometry::RingRange> rings = Geometry::rings(polygon);
                        const QVector<QPointF> triangles = Geometry::triangulate(polygon);
                        NetworkPrismVertex style;
                        style.color = body.color;
                        style.selectedColor = body.selectedColor;
                        prism = !rings.isEmpty() && triangles.size() >= 3 &&
                                accumulator.prism(at, feature, polygon, rings, triangles, rim,
                                                  displayedInvert(i, 0.0), style);
                    }
                    if (!prism)
                        accumulator.segment(at, at, feature, body, false, displayedInvert(i, 0.0),
                                            rim);
                    if (surface && std::abs(*surface - rim) > kStemTolerance)
                        accumulator.segment(at, at, feature, stem, false, surface, rim);
                    top = rim;
                }
                if (surface)
                    top = std::max(*top, *surface);
            }
            accumulator.station(at, feature,
                                std::size_t(i) < surchargeHead.size()
                                    ? surchargeHead[std::size_t(i)]
                                    : std::numeric_limits<double>::quiet_NaN(),
                                top);
            // R39: with a ground, where the node meets it: its type's ground marker (a ring lying
            // on the ground in the type's shape, or the glyph) or nothing. The stem and body above
            // keep the symbol's color.
            const bool onGround = out->elevated && surface.has_value();
            if (onGround && !symbol.showGroundMarker)
                continue;
            if (onGround && symbol.groundMarker == SWMMElementSymbol::GroundMarker::Ring) {
                const double groundOpacity =
                    std::clamp(symbol.groundOpacity, 0.0, 1.0) * kindOpacity * layerOpacity;
                marker.fill = packColor(symbol.groundFillColor, groundOpacity);
                marker.outline = packColor(symbol.groundOutlineColor, groundOpacity);
                marker.outlineWidth = float(std::max(0.0, symbol.groundOutlineWidth));
                marker.size = float(std::max(symbol.groundSize, kMinGlyphSize));
                marker.ground = 1.0f;
            } else if (const OpenSWMM::Render::FeatureSublayer *row = shownRow(category)) {
                // C2: a shown results row's marker size and shape (its item draws over the
                // model's). A ring keeps its ground style (R39's editor; owner 2026-12-09): the
                // results reach the glyph, the body and the stem.
                if (const OpenSWMM::Render::PointFeatureSublayerStyle *pointRow =
                        row->pointStyle()) {
                    marker.size = float(std::max(2.0, pointRow->markerSizePx()));
                    marker.shape = float(rowMarkerShape(pointRow->shape()));
                }
            }
            // Over the plane the glyph stands on the node's top; elsewhere on the surface.
            accumulator.marker(at, feature, marker, out->elevated && !surface ? top : std::nullopt);
        }
    }

    // R12: rain gages on the terrain, as the 2D renderer draws them: the kind's symbol, the
    // feature's color and size over it; selected, the gage selection brush in its casing tone.
    if (layer.showRainGages()) {
        const SWMMElementSymbol symbol = layer.rainGageSymbol();
        const double kindOpacity = layer.categoryOpacity(SWMMModelLayer::CatRainGages);
        const QColor selectedFill = selectionBrushColor("gage");
        const auto &gages = layer.m_gages;
        const auto &points = layer.m_gageScenePts;
        const auto &hidden = layer.m_gageHiddenFlag;
        for (int i = 0; i < gages.size() && i < points.size(); ++i) {
            if (size_t(i) < hidden.size() && hidden[size_t(i)])
                continue;
            const double sizeOverride = layer.featureSize(SWMMModelLayer::CatRainGages, i);
            const double size = sizeOverride > 0.0 ? sizeOverride : symbol.size;
            if (0.5 * size < kMinGageRadius)
                continue;
            const QColor colorOverride = layer.featureColor(SWMMModelLayer::CatRainGages, i);
            NetworkMarker marker;
            marker.fill = packColor(colorOverride.isValid() ? colorOverride : symbol.fillColor,
                                    kindOpacity * layerOpacity);
            marker.outline = packColor(symbol.outlineColor, kindOpacity * layerOpacity);
            marker.outlineWidth = float(std::max(0.0, symbol.outlineWidth));
            marker.selectedFill = packColor(selectedFill, layerOpacity);
            marker.selectedOutline =
                packColor(OpenSWMM::Render::selectionCasingColor(selectedFill), layerOpacity);
            marker.selectedOutlineWidth = 1.5f * OpenSWMM::Render::kSelectionCasingPx;
            marker.size = float(std::max(size, kMinGlyphSize));
            const int shapeOverride = layer.featureShape(SWMMModelLayer::CatRainGages, i);
            marker.shape = float(shapeOverride >= 0 ? shapeOverride : int(symbol.markerShape));
            // C2: the rain gage row's marker size and shape.
            if (const OpenSWMM::Render::FeatureSublayer *row =
                    shownRow(SWMMModelLayer::CatRainGages)) {
                if (const OpenSWMM::Render::PointFeatureSublayerStyle *pointRow =
                        row->pointStyle()) {
                    marker.size = float(std::max(2.0, pointRow->markerSizePx()));
                    marker.shape = float(rowMarkerShape(pointRow->shape()));
                }
            }
            accumulator.marker(canvasOf(points[i]), accumulator.feature(NetworkFeature::Gage, i),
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
            feature.kind == NetworkFeature::Node   ? layer.m_nodeSelectedFlag
            : feature.kind == NetworkFeature::Link ? layer.m_linkSelectedFlag
            : feature.kind == NetworkFeature::Gage ? layer.m_gageSelectedFlag
                                                   : layer.m_catchSelectedFlag;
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

std::size_t NetworkSnapshot::arrowCount() const
{
    std::size_t n = 0;
    for (const NetworkChunk &chunk : chunks)
        n += chunk.arrows.size();
    return n;
}

std::shared_ptr<const NetworkSnapshot>
buildNetworkSnapshot(const SWMMModelLayer &layer, const GeoFrame &frame, const HeightField *heights,
                     NetworkPlacement placement, bool resultsOnly, const SWMMResultsLayer *results)
{
    // C2: only a shown results layer of this model styles its rows.
    if (results &&
        (!results->isVisible() || results->opacity() <= 0.0 || results->modelLayer() != &layer))
        results = nullptr;
    return NetworkLayerAccess::build(layer, frame, heights, placement, resultsOnly, results);
}

std::optional<double> NetworkLayerAccess::lowestElevation(const SWMMModelLayer &layer)
{
    SWMM_Engine engine = layer.engine();
    if (!engine)
        return std::nullopt;
    const double metersPerLength = metersPerProjectLength(layer);
    std::optional<double> lowest;
    for (int i = 0; i < layer.m_nodes.size(); ++i) {
        double invert = 0.0;
        if (swmm_node_get_invert_elev(engine, i, &invert) != SWMM_OK || !std::isfinite(invert))
            continue;
        const double meters = invert * metersPerLength;
        if (!lowest || meters < *lowest)
            lowest = meters;
    }
    return lowest;
}

std::optional<double> lowestNetworkElevation(const SWMMModelLayer &layer)
{
    return NetworkLayerAccess::lowestElevation(layer);
}

std::shared_ptr<const SelectionSnapshot> buildSelectionSnapshot(const SWMMModelLayer &layer,
                                                                const NetworkSnapshot &network)
{
    return NetworkLayerAccess::selection(layer, network);
}

namespace
{
/*!
 * \brief Owner 2026-12-10: the shown flow balance / travel time rows of \p results color the links
 *        and nodes they reach as 2D paints their ribbons and circles: a link's color and its one
 *        width (no taper), solid; a node's color and diameter, round. Rows apply bottom first, so
 *        the topmost wins, and over a results row only from above it (\p rowPlace).
 */
void applyTraceRows(const SWMMResultsLayer &results, const SWMMModelLayer &layer,
                    const NetworkSnapshot &network,
                    const QList<OpenSWMM::Render::ISublayer *> &order, std::vector<int> &rowPlace,
                    ResultColorsSnapshot &out)
{
    QHash<QString, std::size_t> nodeByName, linkByName; // Made for the first shown row.
    for (int place = 0; place < order.size(); ++place) {
        const auto *row = dynamic_cast<const openswmmvis::trace::TraceSublayer *>(order[place]);
        if (!row || !row->isVisible() || row->opacity() <= 0.0)
            continue;
        const openswmmvis::trace::TraceAnalysisLayer &trace = *row->layer();
        const QList<OpenSWMM::Render::ISublayer *> parts = trace.sublayers(); // Links, nodes, ...
        if (parts.size() < 2 || !trace.result() || !trace.result()->dataset)
            continue;
        if (nodeByName.isEmpty() && linkByName.isEmpty())
            for (std::size_t f = 0; f < network.features.size(); ++f) {
                const NetworkFeature &feature = network.features[f];
                if (feature.kind == NetworkFeature::Node)
                    nodeByName.insert(featureName(layer, feature), f);
                else if (feature.kind == NetworkFeature::Link)
                    linkByName.insert(featureName(layer, feature), f);
            }
        const openswmmvis::trace::Snapshot &snapshot = trace.result()->dataset->snapshot;
        const double alpha = results.opacity() * row->opacity();
        for (int node = 0; node < 2; ++node) {
            const OpenSWMM::Render::ISublayer *part = parts[node];
            if (!part->isVisible() || part->opacity() <= 0.0)
                continue;
            const QVector<QColor> colors = trace.colors(node);
            const QVector<double> sizes = node ? trace.nodeSizes() : trace.linkWidths();
            const int count = node ? int(snapshot.nodes.size()) : int(snapshot.links.size());
            for (int i = 0; i < count && i < colors.size() && i < sizes.size(); ++i) {
                // 2D skips a node without geometry; a transparent color shows what lies below.
                if ((node && !snapshot.nodes[i].hasGeometry) || !trace.contributes(node, i) ||
                    !colors[i].isValid() || colors[i].alpha() == 0)
                    continue;
                const auto found = node ? nodeByName.constFind(snapshot.nodes[i].id)
                                        : linkByName.constFind(snapshot.links[i].id);
                if (found == (node ? nodeByName.cend() : linkByName.cend()) ||
                    rowPlace[*found] > place)
                    continue;
                const std::size_t f = *found;
                out.colors[f] = packColor(colors[i], alpha * part->opacity());
                if (node) {
                    out.sizes[f] = float(std::max(2.0, sizes[i]));
                    out.shapes[f] = float(int(OpenSWMM::Render::MarkerShape::Circle));
                } else {
                    out.widths[f] = float(std::max(kMinLinkWidth, 2.0 * std::max(0.5, sizes[i])));
                    out.sizes[f] = 0.0f;
                    out.dashes[f] = float(int(Qt::SolidLine));
                }
                rowPlace[f] = place;
            }
        }
    }
}
} // namespace

std::shared_ptr<const ResultColorsSnapshot> buildResultColors(SWMMResultsLayer &results,
                                                              const NetworkSnapshot &network)
{
    const SWMMModelLayer *layer = results.modelLayer();
    if (!layer || !results.isVisible() || results.opacity() <= 0.0)
        return nullptr;
    // The feature table index of each node, link and gage SoA index.
    std::vector<int> nodeFeature;
    std::vector<int> linkFeature;
    std::vector<int> gageFeature;
    for (std::size_t f = 0; f < network.features.size(); ++f) {
        const NetworkFeature &feature = network.features[f];
        std::vector<int> *byIndex = feature.kind == NetworkFeature::Node   ? &nodeFeature
                                    : feature.kind == NetworkFeature::Link ? &linkFeature
                                    : feature.kind == NetworkFeature::Gage ? &gageFeature
                                                                           : nullptr;
        if (!byIndex || feature.index < 0)
            continue;
        if (std::size_t(feature.index) >= byIndex->size())
            byIndex->resize(std::size_t(feature.index) + 1, -1);
        (*byIndex)[std::size_t(feature.index)] = int(f);
    }

    auto out = std::make_shared<ResultColorsSnapshot>();
    out->colors.assign(network.features.size(), 0u);
    out->sizes.assign(network.features.size(), 0.0f);
    out->shapes.assign(network.features.size(), -1.0f);
    out->widths.assign(network.features.size(), 0.0f);
    out->dashes.assign(network.features.size(), -1.0f);
    out->networkRevision = network.revision;
    out->revision = nextRevision();
    const double opacity = results.opacity();
    // The stack place (results.sublayers() index; 2D's z) of the row that colored each feature: a
    // flow balance / travel time row paints over it only from above.
    const QList<OpenSWMM::Render::ISublayer *> order = results.sublayers();
    std::vector<int> rowPlace(network.features.size(), -1);
    // Four node kinds, five link kinds, then the rain gages (C1: their row has no result feed,
    // so 2D paints every gage in the row's color; 3D follows). Subcatchment rows color the ground
    // decal (catchmentsnapshot.h, W), not the outlet lines (R11).
    static constexpr std::array<SWMMModelLayer::Category, 10> kKinds = {
        SWMMModelLayer::CatJunctions, SWMMModelLayer::CatOutfalls, SWMMModelLayer::CatStorage,
        SWMMModelLayer::CatDividers,  SWMMModelLayer::CatConduits, SWMMModelLayer::CatPumps,
        SWMMModelLayer::CatOrifices,  SWMMModelLayer::CatWeirs,    SWMMModelLayer::CatOutlets,
        SWMMModelLayer::CatRainGages};
    for (std::size_t k = 0; k < kKinds.size(); ++k) {
        const SWMMModelLayer::Category category = kKinds[k];
        const std::vector<int> &byIndex = k < 4 ? nodeFeature : k < 9 ? linkFeature : gageFeature;
        const QVector<QColor> colors = results.displayedColors(category);
        // C3: a link row drawn as dots (C2) puts the row's width into its dot's size, as 2D does.
        const OpenSWMM::Render::FeatureSublayer *lineRow =
            k >= 4 && k < 9 ? results.featureSublayer(category) : nullptr;
        const bool dots = lineRow && lineRow->lineStyle() && !lineRow->lineStyle()->renderAsLine();
        const int place = int(order.indexOf(results.featureSublayer(category)));
        for (int row = 0; row < colors.size(); ++row) {
            const int soa = layer->soaIndexAt(category, row);
            if (soa < 0 || std::size_t(soa) >= byIndex.size() || byIndex[std::size_t(soa)] < 0)
                continue;
            const std::size_t f = std::size_t(byIndex[std::size_t(soa)]);
            if (colors[row].isValid()) {
                out->colors[f] = packColor(colors[row], opacity);
                rowPlace[f] = place;
            }
            // C3: the row's renderer or size channel sizes, shapes, widens or dashes the feature,
            // as 2D paints it (restyleScene's override cache); the dash travels as its
            // Qt::PenStyle code, the shaders own the periods.
            if (k < 4 || k == 9) {
                const double size = results.featureSizeOverride(category, row);
                if (size > 0.0)
                    out->sizes[f] = float(std::max(2.0, size));
                const int shape = results.featureShapeOverride(category, row);
                if (shape >= 0)
                    out->shapes[f] = float(rowMarkerShape(
                        OpenSWMM::Render::PointFeatureSublayerStyle::MarkerShape(shape)));
            } else {
                const double width = results.featureWidthOverride(category, row);
                if (width > 0.0 && dots)
                    out->sizes[f] = float(std::max(2.0, 2.0 * std::max(0.5, width)));
                else if (width > 0.0)
                    out->widths[f] = float(std::max(kMinLinkWidth, 2.0 * std::max(0.5, width)));
                const int dash = results.featureDashOverride(category, row);
                if (dash >= 0 && !dots)
                    out->dashes[f] = float(dash);
            }
        }
    }
    applyTraceRows(results, *layer, network, order, rowPlace, *out);
    return out;
}

std::shared_ptr<const SurchargeSnapshot> buildSurcharge(const SWMMResultsLayer &results,
                                                        const NetworkSnapshot &network,
                                                        const GeoFrame &frame)
{
    const SWMMModelLayer *layer = results.modelLayer();
    const OpenSWMM::Render::SurchargeSublayer *row = results.surchargeSublayer();
    SWMM_Output handle = results.outputHandle();
    const int step = results.currentTimeStep();
    if (!layer || !row || !handle || !results.isVisible() || results.opacity() <= 0.0 ||
        !row->isVisible() || row->opacity() <= 0.0 || step < 0 || step >= results.totalTimeSteps())
        return nullptr;
    // R40b: the row's style: the color, the sizes and which nodes. Flooding reads the overflow
    // (the flooding rate), Surcharged the head.
    const OpenSWMM::Render::SurchargeStyle *style = row->surchargeStyle();
    const bool flooding = style && style->rule() == OpenSWMM::Render::SurchargeStyle::Flooding;
    // Every node's value at the step, in the file's order.
    const int nodeCount = swmm_output_get_node_count(handle);
    std::vector<float> values(std::size_t(std::max(nodeCount, 0)));
    if (nodeCount <= 0 || swmm_output_get_node_result(
                              handle, step, flooding ? SWMM_OUT_NODE_OVERFLOW : SWMM_OUT_NODE_HEAD,
                              values.data()) != 0)
        return nullptr;

    auto out = std::make_shared<SurchargeSnapshot>();
    out->networkRevision = network.revision;
    out->revision = nextRevision();
    if (style) {
        out->baseSize = float(style->baseSize());
        out->height = float(style->height());
    }
    const quint32 color = packColor(style ? style->color() : surchargeConeColor(),
                                    row->opacity() * results.opacity());
    // Anchors as the network's (Accumulator): cells of GeoFrame::kAnchorSpan.
    const double span = frame.isGlobe()
                            ? GeoFrame::kAnchorSpan
                            : GeoFrame::kAnchorSpan / std::max(frame.metersPerUnit(), 1e-12);
    std::map<std::array<long long, 3>, std::size_t> chunkOf;
    for (const NetworkStation &station : network.stations) {
        if (station.feature >= network.features.size() ||
            (!flooding && !std::isfinite(station.surchargeHead)))
            continue;
        const int index =
            results.nodeOutputIndex(featureName(*layer, network.features[station.feature]));
        if (index < 0 || index >= nodeCount)
            continue;
        const double value = values[std::size_t(index)];
        if (!std::isfinite(value) || (flooding ? !(value > 0.0) : value < station.surchargeHead))
            continue;
        const Vec3d &p = station.ground;
        const std::array<long long, 3> cell = {(long long)std::floor(p.x / span),
                                               (long long)std::floor(p.y / span),
                                               (long long)std::floor(p.z / span)};
        auto found = chunkOf.find(cell);
        if (found == chunkOf.end()) {
            SurchargeChunk chunk;
            chunk.anchor = Vec3d((double(cell[0]) + 0.5) * span, (double(cell[1]) + 0.5) * span,
                                 (double(cell[2]) + 0.5) * span);
            out->chunks.push_back(std::move(chunk));
            found = chunkOf.emplace(cell, out->chunks.size() - 1).first;
        }
        SurchargeChunk &chunk = out->chunks[found->second];
        SurchargeCone cone;
        const Vec3d offset = p - chunk.anchor;
        const Vec3d up = frame.upAt(p);
        cone.position[0] = float(offset.x);
        cone.position[1] = float(offset.y);
        cone.position[2] = float(offset.z);
        cone.color = color;
        cone.up[0] = float(up.x);
        cone.up[1] = float(up.y);
        cone.up[2] = float(up.z);
        chunk.cones.push_back(cone);
        chunk.features.push_back(station.feature);
        ++out->count;
    }
    return out;
}

std::shared_ptr<const PipeFullnessSnapshot> buildPipeFullness(const SWMMResultsLayer &results,
                                                              const NetworkSnapshot &network,
                                                              const GeoFrame &frame,
                                                              const HeightField *heights)
{
    using OpenSWMM::Render::PipeFullnessStyle;
    const SWMMModelLayer *layer = results.modelLayer();
    const OpenSWMM::Render::PipeFullnessSublayer *row = results.pipeFullnessSublayer();
    SWMM_Output handle = results.outputHandle();
    const int step = results.currentTimeStep();
    if (!layer || !row || !handle || !results.isVisible() || results.opacity() <= 0.0 ||
        !row->isVisible() || row->opacity() <= 0.0 || step < 0 ||
        step >= results.totalTimeSteps() || !network.elevated || network.conduits.empty())
        return nullptr;
    // Every node's head at the step, in the file's order.
    const int nodeCount = swmm_output_get_node_count(handle);
    std::vector<float> heads(std::size_t(std::max(nodeCount, 0)));
    if (nodeCount <= 0 ||
        swmm_output_get_node_result(handle, step, SWMM_OUT_NODE_HEAD, heads.data()) != 0)
        return nullptr;

    const PipeFullnessStyle *style = row->fullnessStyle();
    auto out = std::make_shared<PipeFullnessSnapshot>();
    out->networkRevision = network.revision;
    out->revision = nextRevision();
    out->walls.assign(network.features.size(), 0);
    if (style)
        out->wallOpacity = float(style->wallOpacity());
    const double opacity = row->opacity() * results.opacity();
    const quint32 fillColor =
        packColor(style ? style->fillColor() : PipeFullnessStyle::defaultFillColor(), opacity);
    const Qt::PenStyle hglStyle =
        style ? style->hglPenStyle() : PipeFullnessStyle::kDefaultHglPenStyle;
    const bool showHgl = (!style || style->showHgl()) && hglStyle != Qt::NoPen;
    NetworkSegment line; // Not a feature: never selected or picked.
    line.color =
        packColor(style ? style->hglColor() : PipeFullnessStyle::defaultHglColor(), opacity);
    line.width = float(style ? style->hglWidth() : PipeFullnessStyle::kDefaultHglWidth);
    line.selectedColor = 0;
    line.selectedWidth = line.width;
    // PF8: Qt's pattern at the line's width, times the dash scale, with the style's dash ends;
    // PF9: a custom stroke's own list.
    const QList<qreal> hglCustom = style ? style->hglCustomDash() : QList<qreal>();
    const int hglCode = strokeCode(hglStyle, hglCustom);
    line.pattern = float(hglCode);
    putCustom(line, hglCustom);
    line.dashCap = strokeCap(style ? style->hglCapStyle() : PipeFullnessStyle::kDefaultHglCapStyle);
    line.dash = float(strokeUnits(hglCode, hglCustom) * line.width *
                      (style ? style->hglDashScale() : PipeFullnessStyle::kDefaultHglDashScale));
    // PF9: the water's hatch, in its color at the water's opacities.
    const std::array<quint32, 2> hatch =
        hatchMask(style ? style->fillBrushStyle() : PipeFullnessStyle::kDefaultFillBrushStyle);
    const quint32 hatchColor =
        packColor(style ? style->hatchColor() : PipeFullnessStyle::defaultHatchColor(), opacity);
    const double metersPerLength = network.metersPerLength;
    const auto relief = [heights](double meters) {
        return heights ? heights->relief(meters) : meters;
    };
    std::map<std::size_t, std::size_t> chunkOf; // Network chunk -> out->chunks index.
    const auto chunkFor = [&](std::size_t networkChunk) -> PipeFullnessChunk & {
        auto found = chunkOf.find(networkChunk);
        if (found == chunkOf.end()) {
            PipeFullnessChunk chunk;
            chunk.networkChunk = networkChunk;
            out->chunks.push_back(std::move(chunk));
            found = chunkOf.emplace(networkChunk, out->chunks.size() - 1).first;
        }
        return out->chunks[found->second];
    };
    const auto put = [](float(&dst)[3], const Vec3d &v) {
        dst[0] = float(v.x);
        dst[1] = float(v.y);
        dst[2] = float(v.z);
    };

    for (const NetworkConduit &conduit : network.conduits) {
        if (conduit.feature < out->walls.size())
            out->walls[conduit.feature] = 1;
        // hglPolylineForLink: the higher of each end node's head and the end's floor.
        double hgl[2] = {0.0, 0.0};
        bool known = true;
        for (int end = 0; end < 2; ++end) {
            const int index = results.nodeOutputIndex(
                featureName(*layer, NetworkFeature{NetworkFeature::Node, conduit.node[end]}));
            const double head = index >= 0 && index < nodeCount
                                    ? double(heads[std::size_t(index)])
                                    : std::numeric_limits<double>::quiet_NaN();
            known = known && std::isfinite(head);
            hgl[end] = std::max(head, conduit.floor[end]);
        }
        if (!known)
            continue;
        // The water over the axis in true meters: the fill shader cuts the tube in the solids'
        // space, where heights are true and the tube is round, so the exaggeration never enters.
        // None when both ends are under the fill's bottom (buildHglFillTop's dry link).
        const double radius = kFillShare * 0.5 * double(conduit.tube);
        const double level[2] = {(hgl[0] - conduit.axis[0]) * metersPerLength,
                                 (hgl[1] - conduit.axis[1]) * metersPerLength};
        if (radius > 0.0 && (level[0] > -radius || level[1] > -radius))
            for (const NetworkConduitPiece &piece : conduit.pieces) {
                PipeFillPiece fill;
                std::copy(piece.a, piece.a + 3, fill.a);
                std::copy(piece.b, piece.b + 3, fill.b);
                fill.radius = float(radius);
                fill.levelA = float(level[0] + (level[1] - level[0]) * double(piece.t0));
                fill.levelB = float(level[0] + (level[1] - level[0]) * double(piece.t1));
                fill.color = fillColor;
                fill.hatchColor = hatchColor;
                fill.hatch[0] = hatch[0];
                fill.hatch[1] = hatch[1];
                // N1: the section, as far inside the link's as the radius is.
                fill.section[0] = conduit.section[0];
                fill.section[1] = float(kFillShare * double(conduit.section[1]));
                fill.section[2] = float(kFillShare * double(conduit.section[2]));
                chunkFor(piece.chunk).fills.push_back(fill);
                ++out->fillCount;
            }

        // The grade line where the head is over the crown, clipped where it crosses it
        // (buildHglFillTop's crossing); not crown-clamped, as the profile's line. None for a weir
        // or an open section (no crown).
        if (!showHgl || !std::isfinite(conduit.crown[0]) || !std::isfinite(conduit.crown[1]))
            continue;
        const bool over[2] = {hgl[0] > conduit.crown[0], hgl[1] > conduit.crown[1]};
        if (!over[0] && !over[1])
            continue;
        double lo = 0.0;
        double hi = 1.0;
        if (over[0] != over[1])
            (over[0] ? hi : lo) = (conduit.crown[0] - hgl[0]) /
                                  ((hgl[1] - hgl[0]) - (conduit.crown[1] - conduit.crown[0]));
        for (const NetworkConduitPiece &piece : conduit.pieces) {
            const double ta = std::max<double>(piece.t0, lo);
            const double tb = std::min<double>(piece.t1, hi);
            if (!(tb > ta) || piece.chunk >= network.chunks.size())
                continue;
            const Vec3d anchor = network.chunks[piece.chunk].anchor;
            const Vec3d a = anchor + Vec3d(piece.a[0], piece.a[1], piece.a[2]);
            const Vec3d b = anchor + Vec3d(piece.b[0], piece.b[1], piece.b[2]);
            // Over the axis at t by the head's height over it, as displayed.
            const auto lifted = [&](double t) {
                const Vec3d axis = a + (b - a) * ((t - piece.t0) / (piece.t1 - piece.t0));
                const double head = hgl[0] + (hgl[1] - hgl[0]) * t;
                const double center = conduit.axis[0] + (conduit.axis[1] - conduit.axis[0]) * t;
                return axis + frame.upAt(axis) * (relief(head * metersPerLength) -
                                                  relief(center * metersPerLength));
            };
            NetworkSegment segment = line;
            put(segment.a, lifted(ta) - anchor);
            put(segment.b, lifted(tb) - anchor);
            segment.caps = float((ta == lo ? 1 : 0) + (tb == hi ? 2 : 0));
            chunkFor(piece.chunk).hgl.push_back(segment);
            ++out->hglCount;
        }
    }
    return out;
}

NetworkChunkBounds networkChunkBounds(const NetworkChunk &chunk)
{
    NetworkChunkBounds bounds;
    bounds.center = chunk.anchor;
    constexpr double inf = std::numeric_limits<double>::infinity();
    Vec3d lo(inf, inf, inf);
    Vec3d hi(-inf, -inf, -inf);
    const auto grow = [&](const float(&p)[3]) {
        lo = Vec3d(std::min(lo.x, double(p[0])), std::min(lo.y, double(p[1])),
                   std::min(lo.z, double(p[2])));
        hi = Vec3d(std::max(hi.x, double(p[0])), std::max(hi.y, double(p[1])),
                   std::max(hi.z, double(p[2])));
    };
    for (const NetworkSegment &segment : chunk.segments) {
        grow(segment.a);
        grow(segment.b);
        // N1: a box, trough or elliptic tube reaches its width across and its run-ons along.
        const double section = segment.tube > 0.0f && segment.section[0] > 0.0f
                                   ? double(segment.section[1]) +
                                         2.0 * double(std::max(segment.runOn[0], segment.runOn[1]))
                                   : 0.0;
        bounds.tube = std::max({bounds.tube, double(segment.tube), section});
        bounds.pixels =
            std::max(bounds.pixels, 0.5 * double(std::max(segment.width, segment.selectedWidth)));
    }
    for (const NetworkMarker &marker : chunk.markers) {
        grow(marker.position);
        bounds.pixels = std::max(
            bounds.pixels, 0.5 * double(marker.size) +
                               double(std::max(marker.outlineWidth, marker.selectedOutlineWidth)));
    }
    for (const NetworkArrow &arrow : chunk.arrows) {
        grow(arrow.position);
        bounds.pixels =
            std::max(bounds.pixels, 0.5 * std::hypot(double(arrow.length), double(arrow.width)));
    }
    for (const NetworkPrismVertex &vertex : chunk.prisms) // T3b
        grow(vertex.position);
    if (!(lo.x <= hi.x))
        return bounds; // empty
    bounds.center = chunk.anchor + (lo + hi) * 0.5;
    bounds.radius = 0.5 * (hi - lo).length();
    return bounds;
}

bool beyondTheHorizon(const CameraView &view, const Vec3d &world)
{
    const GeoPoint at = GeoFrame::geodeticFromEcef(world);
    const Vec3d normal = GeoFrame::normalAt(at.lon, at.lat);
    if (view.orthographic)
        return normal.dot(view.forward) > 0.0;
    return (view.eye - world).dot(normal) + at.height < 0.0;
}

bool behindTheTerrain(const CameraView &view, const GeoFrame &frame, const HeightField &heights,
                      const Vec3d &world)
{
    // Nothing hides behind the datum plane: the network stands on it.
    if (!heights.hasSurface())
        return false;
    const std::optional<QPointF> at = view.pixelAt(world);
    if (!at)
        return false;
    Vec3d origin;
    Vec3d direction;
    view.rayAt(*at, origin, direction);
    const std::optional<Vec3d> ground = heights.hit(frame, origin, direction);
    if (!ground)
        return false;
    const double along = (world - origin).dot(direction);
    return (*ground - origin).dot(direction) < along - (1.0 + 1e-3 * along);
}

namespace
{

/*! \brief The parameter of the point of segment \p a \p b nearest the ray, in [0, 1]. */
double nearestOnSegment(const Vec3d &a, const Vec3d &b, const Vec3d &origin, const Vec3d &direction)
{
    const Vec3d u = b - a;
    const Vec3d w = a - origin;
    const double uu = u.dot(u);
    const double ud = u.dot(direction);
    const double denominator = uu - ud * ud; // |u|^2 sin^2 of the angle to the unit ray.
    if (denominator <= 1e-12 * uu || uu <= 0.0)
        return 0.0;
    return std::clamp((ud * direction.dot(w) - u.dot(w)) / denominator, 0.0, 1.0);
}

/*! \brief T3b: Moller-Trumbore, the ray's distance to triangle (a, b, c), or NaN (as
 *         extrusionsnapshot.cpp's). */
double rayTriangle(const Vec3d &origin, const Vec3d &dir, const Vec3d &a, const Vec3d &b,
                   const Vec3d &c)
{
    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    const Vec3d ab = b - a;
    const Vec3d ac = c - a;
    const Vec3d p = dir.cross(ac);
    const double det = ab.dot(p);
    if (std::abs(det) < 1e-18)
        return kNaN;
    const double inv = 1.0 / det;
    const Vec3d s = origin - a;
    const double u = s.dot(p) * inv;
    if (u < 0.0 || u > 1.0)
        return kNaN;
    const Vec3d q = s.cross(ab);
    const double v = dir.dot(q) * inv;
    if (v < 0.0 || u + v > 1.0)
        return kNaN;
    return ac.dot(q) * inv;
}

} // namespace

std::optional<NetworkPick> pickNetwork(const NetworkSnapshot &network, const CameraView &view,
                                       const QPointF &pixel, const GeoFrame &frame,
                                       const HeightField *heights)
{
    // Drawn on top (R17), nothing is behind the terrain.
    const bool terrain = network.elevated && !network.onTop && heights;

    struct Candidate {
        NetworkPick pick;
        bool line = false;
        double distance = 0.0;
    };
    std::optional<Candidate> best;
    const auto offer = [&](quint32 feature, const Vec3d &world, const QPointF &at, double reach,
                           bool line) {
        const double distance = std::hypot(at.x() - pixel.x(), at.y() - pixel.y());
        if (distance > reach + kPickSlackPixels)
            return;
        if (frame.isGlobe() && beyondTheHorizon(view, world))
            return;
        const Candidate candidate{
            {feature, world, terrain && behindTheTerrain(view, frame, *heights, world)},
            line,
            distance};
        const auto rank = [](const Candidate &c) {
            return std::tuple(c.pick.hidden, c.line, c.distance);
        };
        if (!best || rank(candidate) < rank(*best))
            best = candidate;
    };

    Vec3d origin;
    Vec3d direction;
    view.rayAt(pixel, origin, direction);
    for (const NetworkChunk &chunk : network.chunks) {
        for (std::size_t m = 0; m < chunk.markers.size(); ++m) {
            const NetworkMarker &marker = chunk.markers[m];
            const Vec3d world =
                chunk.anchor + Vec3d(marker.position[0], marker.position[1], marker.position[2]);
            if (const std::optional<QPointF> at = view.pixelAt(world))
                offer(chunk.markerFeatures[m], world, *at,
                      0.5 * (marker.size +
                             std::max(marker.outlineWidth, marker.selectedOutlineWidth)),
                      false);
        }
        // Outlines come first and are not picked; nor is what is no feature (B3: a connector).
        for (std::size_t s = chunk.outlineSegments; s < chunk.segments.size(); ++s) {
            if (network.features[chunk.segmentFeatures[s]].index < 0)
                continue;
            const NetworkSegment &segment = chunk.segments[s];
            const Vec3d a = chunk.anchor + Vec3d(segment.a[0], segment.a[1], segment.a[2]);
            const Vec3d b = chunk.anchor + Vec3d(segment.b[0], segment.b[1], segment.b[2]);
            const Vec3d world = a + (b - a) * nearestOnSegment(a, b, origin, direction);
            // P4.4: a tube is drawn as wide as its diameter at its distance, if that is wider;
            // N1: a box, trough or elliptic tube as wide as its section.
            const double depth = (world - view.eye).dot(view.forward);
            const double across = segment.tube > 0.0f && segment.section[0] > 0.0f
                                      ? std::max(segment.tube, segment.section[1])
                                      : segment.tube;
            if (const std::optional<QPointF> at = view.pixelAt(world))
                offer(chunk.segmentFeatures[s], world, *at,
                      0.5 * std::max({double(segment.width), double(segment.selectedWidth),
                                      across * view.pixelsPerUnitAt(depth)}),
                      true);
        }
    }
    // T3b: a storage unit's prism, where the ray meets it first: the pixel itself.
    double nearestPrism = std::numeric_limits<double>::infinity();
    quint32 prismFeature = 0;
    for (const NetworkChunk &chunk : network.chunks)
        for (std::size_t t = 0; t < chunk.prismFeatures.size() && 3 * t + 2 < chunk.prisms.size();
             ++t) {
            Vec3d corner[3];
            for (std::size_t k = 0; k < 3; ++k) {
                const float(&p)[3] = chunk.prisms[3 * t + k].position;
                corner[k] = chunk.anchor + Vec3d(p[0], p[1], p[2]);
            }
            const double along = rayTriangle(origin, direction, corner[0], corner[1], corner[2]);
            if (std::isfinite(along) && along > 0.0 && along < nearestPrism) {
                nearestPrism = along;
                prismFeature = chunk.prismFeatures[t];
            }
        }
    if (std::isfinite(nearestPrism))
        offer(prismFeature, origin + direction * nearestPrism, pixel, 0.0, false);
    if (!best)
        return std::nullopt;
    return best->pick;
}

QString featureName(const SWMMModelLayer &layer, const NetworkFeature &feature)
{
    return NetworkLayerAccess::name(layer, feature);
}

std::shared_ptr<const NetworkSnapshot> buildVectorSnapshot(const QList<GISVectorLayer *> &layers,
                                                           const GeoFrame &frame,
                                                           const SpatialReferenceSystem *canvasSRS,
                                                           const HeightField *heights)
{
    // The shown layers' parts, bottom first; the canvas squares (R32) count from their south-west
    // corner.
    std::vector<std::pair<const GISVectorLayer *, QVector<GISVectorLayer::CanvasPart>>> shown;
    QPointF origin(std::numeric_limits<double>::max(), std::numeric_limits<double>::max());
    for (const GISVectorLayer *layer : layers) {
        if (!layer || !layer->isVisible() || layer->opacity() <= 0.0)
            continue;
        QVector<GISVectorLayer::CanvasPart> parts = layer->canvasLinesAndPoints(canvasSRS);
        for (const GISVectorLayer::CanvasPart &part : parts)
            for (const QPointF &p : part.points)
                origin = QPointF(std::min(origin.x(), p.x()), std::min(origin.y(), p.y()));
        if (!parts.isEmpty())
            shown.emplace_back(layer, std::move(parts));
    }
    if (shown.empty())
        return nullptr;

    auto out = std::make_shared<NetworkSnapshot>();
    out->revision = nextRevision();
    out->elevated = false;
    out->onTop = true;
    Accumulator accumulator(frame, heights, *out, origin);
    // populateScene's selection color: the node selection pen's, yellow without one.
    QColor selection = selectionPenColor("node");
    if (!selection.isValid())
        selection = QColor(Qt::yellow);
    for (const auto &[layer, parts] : shown) {
        const GISVectorSymbol symbol = layer->symbol();
        const double opacity = std::clamp(layer->opacity(), 0.0, 1.0);
        const QPen &pen = symbol.linePen;
        NetworkSegment line;
        line.width = float(pen.widthF() > 0.0 ? pen.widthF() : 1.0); // a cosmetic 0 is one pixel
        line.color = packColor(pen.color(), opacity);
        line.onSurface = 1.0f;
        const QList<qreal> custom =
            pen.style() == Qt::CustomDashLine ? pen.dashPattern() : QList<qreal>{};
        const int code = strokeCode(pen.style(), custom);
        line.pattern = float(code);
        line.dash = float(strokeUnits(code, custom) * line.width);
        putCustom(line, custom);
        line.dashCap = strokeCap(pen.capStyle());
        NetworkSegment selectedLine; // QPen(selection, width + 2): solid
        selectedLine.color = packColor(selection, opacity);
        selectedLine.width = float(pen.widthF() + 2.0);
        selectedLine.onSurface = 1.0f;
        selectedLine.pattern = float(Qt::SolidLine);
        NetworkMarker point;
        point.size = float(symbol.markerSize);
        point.fill = packColor(symbol.markerFill, opacity);
        point.outline = packColor(symbol.markerOutline, opacity);
        point.outlineWidth = float(symbol.markerOutlineW);
        point.shape = float(int(symbol.markerShape)); // MarkerShape's first six values
        NetworkMarker selectedPoint = point;
        selectedPoint.fill = packColor(selection, opacity);
        const QSet<long long> selected = layer->selectedFeatureIds();
        for (const GISVectorLayer::CanvasPart &part : parts) {
            const quint32 feature =
                accumulator.feature(NetworkFeature::Vector, int(out->features.size()));
            const bool isSelected = selected.contains(part.fid);
            if (!part.line) {
                accumulator.marker(part.points.front(), feature,
                                   isSelected ? selectedPoint : point);
                continue;
            }
            for (qsizetype i = 1; i < part.points.size(); ++i)
                accumulator.segment(part.points[i - 1], part.points[i], feature,
                                    isSelected ? selectedLine : line, false);
        }
    }
    return out;
}

} // namespace openswmmvis::scene
