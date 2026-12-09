/**
 * @file      meshdrape.cpp
 * @brief     Mesh drape (owner 2026-12-09): a 2D mesh and its results painted onto the globe's
 *            imagery.
 * @author    Caleb Buahin
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/meshdrape.h"

#include "scene/geoframe.h"
#include "scene/meshpass.h"
#include "scene/meshsnapshot.h"
#include "scene/scenemath.h"
#include "scene/tilepyramid.h"

#include <QColor>
#include <QImage>
#include <QLineF>
#include <QPainter>
#include <QPen>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <map>
#include <tuple>
#include <utility>

namespace openswmmvis::scene
{

namespace
{

constexpr int kDrapeMaxZoom = 19; ///< Painted geometry is crisp at any zoom (drapelayers.cpp's).
constexpr int kMaxGridSide = 2048;

/*! \brief Mercator y of a latitude, in degrees, so the plane is isotropic with longitude. */
double mercatorDegrees(double latDeg)
{
    return std::asinh(std::tan(latDeg * kDegree)) / kDegree;
}

/*! \brief A scene point (canvas CRS, y down) in the drape plane; false when it cannot be placed. */
bool toPlane(const GeoFrame &frame, const QPointF &scene, QPointF &out)
{
    double lon = 0.0;
    double lat = 0.0;
    if (!frame.canvasToGeodetic(scene.x(), -scene.y(), lon, lat) || !std::isfinite(lon) ||
        !std::isfinite(lat))
        return false;
    lat = std::clamp(lat, -TilePyramid::kMaxLatitude, TilePyramid::kMaxLatitude);
    out = QPointF(lon, mercatorDegrees(lat));
    return true;
}

bool placed(const QPointF &p)
{
    return std::isfinite(p.x()) && std::isfinite(p.y());
}

/*! \brief A straight RGBA8, red in the lowest byte (MeshColorsSnapshot's layout). */
QColor unpack(quint32 c)
{
    return QColor(int(c & 0xffu), int((c >> 8) & 0xffu), int((c >> 16) & 0xffu), int(c >> 24));
}

/*! \brief The grid column of plane x (or row of plane y). */
int binOf(double at, double origin, double extent, int count)
{
    if (!(extent > 0.0))
        return 0;
    return std::clamp(int((at - origin) / extent * count), 0, count - 1);
}

/*!
 * \brief Calls \p visit(x, y) for each pixel of a \p size square image whose center lies in the
 *        triangle \p p: a center on a side two triangles share goes to one of them (the
 *        top-left rule), so no pixel is shaded twice; a triangle within a pixel visits the pixel
 *        of its center.
 */
template <typename Visit>
void forEachPixel(const std::array<QPointF, 3> &p, int size, Visit &&visit)
{
    const auto [xMin, xMax] = std::minmax({p[0].x(), p[1].x(), p[2].x()});
    const auto [yMin, yMax] = std::minmax({p[0].y(), p[1].y(), p[2].y()});
    if (xMax < 0.0 || yMax < 0.0 || xMin > size || yMin > size)
        return;
    if (xMax - xMin < 1.0 && yMax - yMin < 1.0) {
        const int x = int(std::floor(0.5 * (xMin + xMax)));
        const int y = int(std::floor(0.5 * (yMin + yMax)));
        if (x >= 0 && y >= 0 && x < size && y < size)
            visit(x, y);
        return;
    }
    const double area = (p[1].x() - p[0].x()) * (p[2].y() - p[0].y()) -
                        (p[2].x() - p[0].x()) * (p[1].y() - p[0].y());
    if (!(std::abs(area) > 0.0))
        return;
    // Side k, corner k to corner k + 1: a x + b y + c, positive inside.
    struct Side {
        double a, b, c;
        bool ownsTies;
    };
    std::array<Side, 3> sides;
    for (std::size_t k = 0; k < 3; ++k) {
        const QPointF &from = p[k];
        const QPointF &to = p[(k + 1) % 3];
        const double a = (area > 0.0 ? 1.0 : -1.0) * (from.y() - to.y());
        const double b = (area > 0.0 ? 1.0 : -1.0) * (to.x() - from.x());
        // The two triangles of a shared side see it with opposite normals: one owns its ties.
        sides[k] = Side{a, b, -(a * from.x() + b * from.y()), a > 0.0 || (a == 0.0 && b > 0.0)};
    }
    const int x0 = std::max(0, int(std::floor(xMin)));
    const int x1 = std::min(size - 1, int(std::ceil(xMax)));
    const int y0 = std::max(0, int(std::floor(yMin)));
    const int y1 = std::min(size - 1, int(std::ceil(yMax)));
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            const double cx = x + 0.5;
            const double cy = y + 0.5;
            bool inside = true;
            for (const Side &side : sides) {
                const double e = side.a * cx + side.b * cy + side.c;
                if (e < 0.0 || (e == 0.0 && !side.ownsTies)) {
                    inside = false;
                    break;
                }
            }
            if (inside)
                visit(x, y);
        }
}

/*! \brief Calls \p visit for every item filed in \p bins whose box can meet \p area. */
template <typename Visit>
void visitBins(const MeshDrapeGeometry &g, const std::vector<std::vector<int>> &bins,
               const QRectF &area, const QPointF &reach, Visit &&visit)
{
    const double left = area.left() - reach.x();
    const double right = area.right() + reach.x();
    const double south = area.top() - reach.y(); // plane y grows north: top() is the least
    const double north = area.bottom() + reach.y();
    if (right < g.bounds.left() || left > g.bounds.right() || north < g.bounds.top() ||
        south > g.bounds.bottom())
        return;
    const int x0 = binOf(left, g.bounds.left(), g.bounds.width(), g.columns);
    const int x1 = binOf(right, g.bounds.left(), g.bounds.width(), g.columns);
    const int y0 = binOf(south, g.bounds.top(), g.bounds.height(), g.rows);
    const int y1 = binOf(north, g.bounds.top(), g.bounds.height(), g.rows);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x)
            for (int item : bins[std::size_t(y) * std::size_t(g.columns) + std::size_t(x)])
                visit(item);
}

/*!
 * \class MeshDrape
 * \brief One state of the mesh, drawn into tiles on workers; immutable once built.
 */
class MeshDrape
{
public:
    std::shared_ptr<const MeshDrapeGeometry> geometry;
    std::shared_ptr<const MeshColorsSnapshot> colors;
    std::shared_ptr<const MeshSelectionSnapshot> selection;
    std::shared_ptr<const MeshFieldsSnapshot> fields; ///< Phase D; null for none.

    QImage render(const TileBounds &b, int size) const
    {
        QImage out(size, size, QImage::Format_ARGB32_Premultiplied);
        out.fill(Qt::transparent);
        const MeshDrapeGeometry &g = *geometry;
        const double north = mercatorDegrees(b.north);
        const double south = mercatorDegrees(b.south);
        const double scale = size / (b.east - b.west); // pixels per plane degree, both ways
        const QRectF area(b.west, south, b.east - b.west, north - south);
        const auto pixel = [&](const QPointF &p) {
            return QPointF((p.x() - b.west) * scale, (north - p.y()) * scale);
        };
        QPainter painter(&out);
        painter.setPen(Qt::NoPen);
        const auto cornersOf = [&](int t) {
            const std::array<int, 3> &tri = g.triangles[std::size_t(t)];
            return std::array<QPointF, 3>{pixel(g.plane[std::size_t(tri[0])]),
                                          pixel(g.plane[std::size_t(tri[1])]),
                                          pixel(g.plane[std::size_t(tri[2])])};
        };
        // Fills triangle t aliased in a painter set to replace its pixels; one under a pixel
        // fills its pixel.
        const auto fill = [&](QPainter &into, int t, const QColor &color) {
            const std::array<QPointF, 3> corners = cornersOf(t);
            const auto [xMin, xMax] = std::minmax({corners[0].x(), corners[1].x(), corners[2].x()});
            const auto [yMin, yMax] = std::minmax({corners[0].y(), corners[1].y(), corners[2].y()});
            if (xMax < 0.0 || yMax < 0.0 || xMin > size || yMin > size)
                return;
            if (xMax - xMin < 1.0 && yMax - yMin < 1.0) { // under a pixel: its pixel
                into.fillRect(QRectF(std::floor(0.5 * (xMin + xMax)),
                                     std::floor(0.5 * (yMin + yMax)), 1.0, 1.0),
                              color);
                return;
            }
            into.setBrush(color);
            into.drawPolygon(corners.data(), 3);
        };

        // The cells, aliased so that the triangles of one color leave no seam, each pixel
        // replaced, so that a side two triangles share is never covered twice (a translucent
        // color would darken along it).
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        const bool selectable = selection && selection->cellCount == g.cellCount &&
                                selection->flags.size() >= std::size_t(g.cellCount);
        std::vector<int> selectedTriangles;
        visitBins(g, g.triangleBins, area, g.triangleReach, [&](int t) {
            const int cell = g.triangleCell[std::size_t(t)];
            if (selectable && (selection->flags[std::size_t(cell)] & 1u))
                selectedTriangles.push_back(t);
            const QColor color = unpack(colors->colors[std::size_t(cell)]);
            if (color.alpha() > 0)
                fill(painter, t, color);
        });
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

        // Phase D: the displays 2D draws per pixel, bottom first, each over the ones under it;
        // a pixel takes its triangle's shade at its center.
        if (fields) {
            QImage shade(size, size, QImage::Format_ARGB32_Premultiplied);
            for (const MeshFieldLayer &layer : fields->layers) {
                shade.fill(Qt::transparent);
                bool shaded = false;
                visitBins(g, g.triangleBins, area, g.triangleReach, [&](int t) {
                    const std::array<QPointF, 3> corners = cornersOf(t);
                    forEachPixel(corners, size, [&](int x, int y) {
                        const QRgb color = shadeMeshField(layer, std::size_t(t), corners,
                                                          QPointF(x + 0.5, y + 0.5));
                        if (color == 0)
                            return;
                        reinterpret_cast<QRgb *>(shade.scanLine(y))[x] = color;
                        shaded = true;
                    });
                });
                if (shaded)
                    painter.drawImage(0, 0, shade);
            }
        }

        // The selection's fill over them (MeshPass's color), its cells replaced in an image of
        // their own so that a shared side is not filled twice.
        if (!selectedTriangles.empty()) {
            QImage selected(size, size, QImage::Format_ARGB32_Premultiplied);
            selected.fill(Qt::transparent);
            QPainter fillPainter(&selected);
            fillPainter.setPen(Qt::NoPen);
            fillPainter.setCompositionMode(QPainter::CompositionMode_Source);
            for (int t : selectedTriangles)
                fill(fillPainter, t, MeshPass::kSelectionFill);
            fillPainter.end();
            painter.drawImage(0, 0, selected);
        }

        // The edges, as the cell pass draws them: only while the row draws edges, each its own
        // stroke when the colors carry one per edge (C6b), fading as the cells shrink.
        painter.setRenderHint(QPainter::Antialiasing);
        const bool edges =
            colors->edgeWidth > 0.0 && colors->edgeColor.isValid() && colors->edgeColor.alpha() > 0;
        const bool perEdge = colors->edgeColors.size() == g.edges.size() &&
                             colors->edgeWidths.size() == g.edges.size();
        if (edges) {
            visitBins(g, g.edgeBins, area, g.edgeReach, [&](int e) {
                QColor color =
                    perEdge ? unpack(colors->edgeColors[std::size_t(e)]) : colors->edgeColor;
                const double width =
                    perEdge ? double(colors->edgeWidths[std::size_t(e)]) : colors->edgeWidth;
                if (color.alpha() == 0 || !(width > 0.0))
                    return;
                const std::array<int, 2> &ends = g.edges[std::size_t(e)];
                const QLineF line(pixel(g.plane[std::size_t(ends[0])]),
                                  pixel(g.plane[std::size_t(ends[1])]));
                const double fade =
                    std::clamp(line.length() / MeshPass::kEdgeFadePixels - 0.5, 0.0, 1.0);
                if (!(fade > 0.0))
                    return;
                color.setAlphaF(float(color.alphaF() * fade));
                painter.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(line);
            });
        }

        // The selected cells' outline: their triangles' sides that no other triangle of the cell
        // shares (a quad's diagonal is shared), as the cell pass outlines them.
        if (!selectedTriangles.empty()) {
            std::map<std::tuple<int, int, int>, int> sides;
            for (int t : selectedTriangles) {
                const std::array<int, 3> &tri = g.triangles[std::size_t(t)];
                const int cell = g.triangleCell[std::size_t(t)];
                for (int k = 0; k < 3; ++k) {
                    const int from = tri[std::size_t(k)];
                    const int to = tri[std::size_t((k + 1) % 3)];
                    ++sides[{cell, std::min(from, to), std::max(from, to)}];
                }
            }
            painter.setPen(QPen(MeshPass::kSelectionEdge, MeshPass::kSelectionEdgeWidth,
                                Qt::SolidLine, Qt::RoundCap));
            for (const auto &[side, count] : sides)
                if (count == 1)
                    painter.drawLine(pixel(g.plane[std::size_t(std::get<1>(side))]),
                                     pixel(g.plane[std::size_t(std::get<2>(side))]));
        }
        painter.end(); // before the image is copied out
        return out;
    }
};

/*! \brief A plane box: its item, center and half size. */
struct Box {
    int item;
    QPointF center;
    QPointF half;
};

Box boxOf(const MeshDrapeGeometry &g, int item, std::initializer_list<int> vertices)
{
    double left = std::numeric_limits<double>::infinity();
    double right = -left;
    double south = left;
    double north = -left;
    for (int v : vertices) {
        const QPointF &p = g.plane[std::size_t(v)];
        left = std::min(left, p.x());
        right = std::max(right, p.x());
        south = std::min(south, p.y());
        north = std::max(north, p.y());
    }
    return Box{item, QPointF(0.5 * (left + right), 0.5 * (south + north)),
               QPointF(0.5 * (right - left), 0.5 * (north - south))};
}

/*! \brief Files each box in the grid cell of its center; \p reach takes the largest half box. */
void fileBoxes(const MeshDrapeGeometry &g, const std::vector<Box> &boxes,
               std::vector<std::vector<int>> &grid, QPointF &reach)
{
    grid.assign(std::size_t(g.columns) * std::size_t(g.rows), {});
    for (const Box &box : boxes) {
        const int x = binOf(box.center.x(), g.bounds.left(), g.bounds.width(), g.columns);
        const int y = binOf(box.center.y(), g.bounds.top(), g.bounds.height(), g.rows);
        grid[std::size_t(y) * std::size_t(g.columns) + std::size_t(x)].push_back(box.item);
        reach.setX(std::max(reach.x(), box.half.x()));
        reach.setY(std::max(reach.y(), box.half.y()));
    }
}

} // namespace

std::shared_ptr<const MeshDrapeGeometry> buildMeshDrapeGeometry(const MeshTopology &topology,
                                                                const GeoFrame &frame)
{
    auto out = std::make_shared<MeshDrapeGeometry>();
    const int vertexCount = int(topology.scene.size());
    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    out->plane.assign(std::size_t(vertexCount), QPointF(kNaN, kNaN));
    double left = std::numeric_limits<double>::infinity();
    double south = left;
    double right = -left;
    double north = -left;
    for (int v = 0; v < vertexCount; ++v) {
        QPointF p;
        if (!toPlane(frame, topology.scene[v], p))
            continue;
        out->plane[std::size_t(v)] = p;
        left = std::min(left, p.x());
        right = std::max(right, p.x());
        south = std::min(south, p.y());
        north = std::max(north, p.y());
    }
    out->triangles = topology.triangles;
    out->triangleCell = topology.triangleCell;
    out->edges = topology.edges;
    out->cellCount = topology.cellCount;
    out->geomRevision = topology.geomRevision;
    const auto ok = [&](int v) {
        return v >= 0 && v < vertexCount && placed(out->plane[std::size_t(v)]);
    };

    // What can be drawn: every placed triangle of a known cell, every placed edge.
    std::vector<Box> triangles;
    for (std::size_t t = 0; t < out->triangles.size() && t < out->triangleCell.size(); ++t) {
        const std::array<int, 3> &tri = out->triangles[t];
        const int cell = out->triangleCell[t];
        if (cell >= 0 && cell < out->cellCount && ok(tri[0]) && ok(tri[1]) && ok(tri[2]))
            triangles.push_back(boxOf(*out, int(t), {tri[0], tri[1], tri[2]}));
    }
    if (triangles.empty())
        return nullptr;
    std::vector<Box> edges;
    for (std::size_t e = 0; e < out->edges.size(); ++e) {
        const std::array<int, 2> &ends = out->edges[e];
        if (ok(ends[0]) && ok(ends[1]))
            edges.push_back(boxOf(*out, int(e), {ends[0], ends[1]}));
    }

    // The grid: about four triangles a bin, its sides in the plane's proportions.
    out->bounds = QRectF(left, south, right - left, north - south);
    const double bins = std::clamp(double(triangles.size()) / 4.0, 1.0, double(1 << 20));
    const double aspect =
        std::max(out->bounds.width(), 1.0e-12) / std::max(out->bounds.height(), 1.0e-12);
    out->columns = std::clamp(int(std::lround(std::sqrt(bins * aspect))), 1, kMaxGridSide);
    out->rows = std::clamp(int(std::lround(bins / out->columns)), 1, kMaxGridSide);
    fileBoxes(*out, triangles, out->triangleBins, out->triangleReach);
    fileBoxes(*out, edges, out->edgeBins, out->edgeReach);
    return out;
}

std::optional<BasemapTileSource::Layer>
drapeMesh(std::shared_ptr<const MeshDrapeGeometry> geometry,
          std::shared_ptr<const MeshColorsSnapshot> colors,
          std::shared_ptr<const MeshSelectionSnapshot> selection,
          std::shared_ptr<const MeshFieldsSnapshot> fields)
{
    if (!geometry || !colors || colors->cellCount != geometry->cellCount ||
        colors->colors.size() < std::size_t(geometry->cellCount))
        return std::nullopt;
    auto drape = std::make_shared<MeshDrape>();
    if (fields && fields->triangles == geometry->triangles.size() && !fields->layers.empty())
        drape->fields = std::move(fields);
    drape->geometry = std::move(geometry);
    drape->colors = std::move(colors);
    drape->selection = std::move(selection);
    BasemapTileSource::Layer out;
    out.render = [drape](const TileBounds &b, int size) { return drape->render(b, size); };
    out.opacity = 1.0; // as the 3D cells: the rows' opacities are in the colors
    out.maxZoom = kDrapeMaxZoom;
    return out;
}

} // namespace openswmmvis::scene
