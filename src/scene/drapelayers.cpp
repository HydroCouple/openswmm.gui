/**
 * @file      drapelayers.cpp
 * @brief     3D globe viewer P3.5: the document's area layers drawn onto the globe's imagery tiles.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/drapelayers.h"

#include "layers/gisrasterlayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "render/subcatchmentgeometry.h"
#include "scene/geoframe.h"
#include "scene/meshsnapshot.h"
#include "scene/networksnapshot.h"
#include "scene/scenemath.h"
#include "scene/tilepyramid.h"

#include <QBrush>
#include <QImage>
#include <QMutex>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QTransform>

#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace openswmmvis::scene
{

namespace
{

constexpr int kTexelsPerTile = 256; ///< An imagery tile's edge, for the raster's zoom.
constexpr int kVectorMaxZoom = 19;  ///< Polygons are crisp at any zoom; the XYZ default.

/*! \brief Mercator y of a latitude in degrees, on the unit sphere. */
double mercatorY(double latDeg)
{
    return std::asinh(std::tan(latDeg * kDegree));
}

/*! \brief The tile's extent in EPSG:3857 meters. */
MapExtent mercatorExtent(const TileBounds &b)
{
    const double a = GeoFrame::kSemiMajor;
    return MapExtent(b.west * kDegree * a, mercatorY(b.south) * a, b.east * kDegree * a,
                     mercatorY(b.north) * a);
}

/*! \brief Canvas (x, y) to the (longitude, Mercator y) plane; false when PROJ fails. */
bool toPlane(const GeoFrame &frame, double x, double y, QPointF &out)
{
    double lon = 0.0;
    double lat = 0.0;
    if (!frame.canvasToGeodetic(x, y, lon, lat))
        return false;
    lat = std::clamp(lat, -TilePyramid::kMaxLatitude, TilePyramid::kMaxLatitude);
    out = QPointF(lon, mercatorY(lat));
    return true;
}

/*!
 * \class Polygons
 * \brief Filled polygons in the plane, drawn into tiles on workers; immutable once built.
 */
class Polygons
{
public:
    struct Item {
        QRectF bounds;
        QPainterPath path;
        QBrush fill; ///< C4: its own fill (a results row's color), else the shared one.
    };

    std::vector<Item> items;
    QBrush fill;
    QPen outline = QPen(Qt::NoPen);

    void add(const QPainterPath &path) { add(path, fill); }
    void add(const QPainterPath &path, const QBrush &brush)
    {
        if (!path.isEmpty())
            items.push_back({path.boundingRect(), path, brush});
    }

    QImage render(const TileBounds &b, int size) const
    {
        const double yNorth = mercatorY(b.north);
        const double ySouth = mercatorY(b.south);
        const QRectF tile(b.west, ySouth, b.east - b.west, yNorth - ySouth);
        QImage out(size, size, QImage::Format_ARGB32_Premultiplied);
        out.fill(Qt::transparent);
        QPainter painter(&out);
        painter.setRenderHint(QPainter::Antialiasing);
        // (lon, y) to pixels: x east from the west edge, y down from the north edge.
        painter.setTransform(QTransform::fromTranslate(-b.west, -yNorth) *
                             QTransform::fromScale(size / tile.width(), -size / tile.height()));
        QPen pen = outline;
        pen.setCosmetic(true);
        for (const Item &item : items) {
            if (!item.bounds.intersects(tile))
                continue;
            painter.fillPath(item.path, item.fill);
            if (pen.style() != Qt::NoPen)
                painter.strokePath(item.path, pen);
        }
        painter.end(); // before the image is copied out
        return out;
    }
};

BasemapTileSource::Layer layerOf(std::shared_ptr<const Polygons> polygons, double opacity)
{
    BasemapTileSource::Layer out;
    out.render = [polygons](const TileBounds &b, int size) { return polygons->render(b, size); };
    out.opacity = opacity;
    out.maxZoom = kVectorMaxZoom;
    return out;
}

/*!
 * \class RasterDrape
 * \brief One raster's warps: a GDAL handle and an EPSG:3857 target per worker, kept between
 *        tiles and closed with the last snapshot that holds the drape.
 */
class RasterDrape
{
public:
    struct Handle {
        GDALDataset *dataset = nullptr;
        std::unique_ptr<SpatialReferenceSystem> mercator;
    };

    RasterDrape(QString path, GISRasterLayer::WarpParams params)
        : m_path(std::move(path)), m_params(std::move(params))
    {
    }
    ~RasterDrape()
    {
        for (Handle &handle : m_idle)
            GDALClose(handle.dataset);
    }
    RasterDrape(const RasterDrape &) = delete;
    RasterDrape &operator=(const RasterDrape &) = delete;

    /*! \brief A handle opened on the calling thread; a null dataset when the file does not open. */
    [[nodiscard]] Handle open() const
    {
        Handle handle;
        handle.dataset =
            GDALDataset::Open(m_path.toUtf8().constData(), GDAL_OF_RASTER | GDAL_OF_READONLY);
        if (handle.dataset)
            handle.mercator =
                std::make_unique<SpatialReferenceSystem>(QStringLiteral("EPSG"), 3857);
        return handle;
    }
    void give(Handle handle)
    {
        if (!handle.dataset)
            return;
        QMutexLocker lock(&m_mutex);
        m_idle.push_back(std::move(handle));
    }

    QImage render(const TileBounds &b, int size)
    {
        Handle handle = take();
        if (!handle.dataset)
            return {};
        QImage image = GISRasterLayer::warpToCanvas(handle.dataset, mercatorExtent(b),
                                                    handle.mercator.get(), size, size, m_params);
        give(std::move(handle));
        return image;
    }

private:
    Handle take()
    {
        {
            QMutexLocker lock(&m_mutex);
            if (!m_idle.empty()) {
                Handle handle = std::move(m_idle.back());
                m_idle.pop_back();
                return handle;
            }
        }
        return open();
    }

    QString m_path;
    GISRasterLayer::WarpParams m_params;
    QMutex m_mutex;
    std::vector<Handle> m_idle;
};

} // namespace

std::optional<BasemapTileSource::Layer> drapeRaster(const GISRasterLayer &layer,
                                                    const MapExtent &extent, const GeoFrame &frame)
{
    auto drape = std::make_shared<RasterDrape>(layer.filePath(), layer.snapshotWarpParams());
    RasterDrape::Handle handle = drape->open();
    if (!handle.dataset)
        return std::nullopt;
    // The zoom whose texel is the raster's pixel, in meters at the layer's center (as R8).
    double geo[6] = {0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    handle.dataset->GetGeoTransform(geo);
    double pixel = std::min(std::abs(geo[1]), std::abs(geo[5]));
    double centerLat = 0.0;
    if (extent.isValid()) {
        double lon = 0.0;
        if (!frame.canvasToGeodetic((extent.xMin() + extent.xMax()) / 2.0,
                                    (extent.yMin() + extent.yMax()) / 2.0, lon, centerLat))
            centerLat = 0.0;
    }
    if (const OGRSpatialReference *srs = handle.dataset->GetSpatialRef(); srs && srs->IsProjected())
        pixel *= srs->GetLinearUnits();
    else
        pixel *= kDegree * GeoFrame::kSemiMajor * std::cos(centerLat * kDegree);
    const double circumference = 2.0 * kPi * GeoFrame::kSemiMajor * std::cos(centerLat * kDegree);
    const double zoom = std::log2(circumference / (double(kTexelsPerTile) * std::max(pixel, 1e-3)));
    drape->give(std::move(handle));

    BasemapTileSource::Layer out;
    out.render = [drape](const TileBounds &b, int size) { return drape->render(b, size); };
    out.opacity = layer.opacity();
    out.maxZoom = std::isfinite(zoom) ? std::clamp(int(std::lround(zoom)), 0, TilePyramid::kMaxZoom)
                                      : TilePyramid::kMaxZoom;
    return out;
}

std::optional<BasemapTileSource::Layer> drapePolygons(const GISVectorLayer &layer,
                                                      const GeoFrame &frame)
{
    QPainterPath scene;
    layer.appendScenePolygonsTo(scene);
    if (scene.isEmpty())
        return std::nullopt;
    // Scene coordinates are the canvas's with y down; rings are closed subpaths.
    QPainterPath plane;
    plane.setFillRule(Qt::OddEvenFill);
    for (int i = 0; i < scene.elementCount(); ++i) {
        const QPainterPath::Element e = scene.elementAt(i);
        QPointF p;
        if (!toPlane(frame, e.x, -e.y, p))
            return std::nullopt;
        if (e.isMoveTo()) {
            if (!plane.isEmpty())
                plane.closeSubpath();
            plane.moveTo(p);
        } else {
            plane.lineTo(p);
        }
    }
    plane.closeSubpath();
    const GISVectorSymbol symbol = layer.symbol();
    auto polygons = std::make_shared<Polygons>();
    polygons->fill = symbol.polygonFill;
    polygons->outline = symbol.polygonOutline;
    polygons->add(plane);
    return layerOf(polygons, layer.opacity());
}

std::optional<BasemapTileSource::Layer>
drapeSubcatchments(const SWMMModelLayer &layer, const GeoFrame &frame, SWMMResultsLayer *results)
{
    const SubcatchmentFills fills = subcatchmentFills(layer, results);
    if (fills.polygons.isEmpty())
        return std::nullopt;
    auto polygons = std::make_shared<Polygons>();
    polygons->fill = fills.color;
    for (int i = 0; i < fills.polygons.size(); ++i) {
        // C4: the results row's color where it paints one, the kind's fill elsewhere.
        const QColor color = fills.colors.value(i).isValid() ? fills.colors.at(i) : fills.color;
        if (color.alpha() == 0)
            continue;
        const QVector<QPointF> &polygon = fills.polygons.at(i);
        QPainterPath path;
        path.setFillRule(Qt::OddEvenFill);
        bool placed = true;
        for (const auto &ring : OpenSWMM::Render::SubcatchmentGeometry::rings(polygon)) {
            for (int j = 0; j < ring.count && placed; ++j) {
                const QPointF &scene = polygon[ring.first + j];
                QPointF p;
                placed = toPlane(frame, scene.x(), -scene.y(), p);
                if (j == 0)
                    path.moveTo(p);
                else
                    path.lineTo(p);
            }
            path.closeSubpath();
        }
        if (placed)
            polygons->add(path, QBrush(color));
    }
    if (polygons->items.empty())
        return std::nullopt;
    return layerOf(polygons, layer.opacity());
}

std::optional<BasemapTileSource::Layer> drapeMeshMask(const MeshSnapshot &mesh,
                                                      const GeoFrame &frame)
{
    // Every loop is one subpath; odd-even leaves the holes (inner loops) out of the mask.
    QPainterPath plane;
    plane.setFillRule(Qt::OddEvenFill);
    for (const std::vector<QPointF> &loop : mesh.boundaryLoopsCanvas) {
        if (loop.size() < 3)
            continue;
        bool placed = true;
        for (std::size_t i = 0; i < loop.size() && placed; ++i) {
            QPointF p;
            placed = toPlane(frame, loop[i].x(), loop[i].y(), p);
            if (i == 0)
                plane.moveTo(p);
            else
                plane.lineTo(p);
        }
        if (!placed)
            return std::nullopt;
        plane.closeSubpath();
    }
    if (plane.isEmpty())
        return std::nullopt;
    auto polygons = std::make_shared<Polygons>();
    polygons->fill = QBrush(Qt::white);
    polygons->add(plane);
    BasemapTileSource::Layer out = layerOf(polygons, 1.0);
    out.mask = true;
    out.renderRevision = mesh.revision;
    return out;
}

} // namespace openswmmvis::scene
