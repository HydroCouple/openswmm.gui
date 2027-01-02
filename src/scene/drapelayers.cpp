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
#include "layers/wmslayer.h"
#include "layers/wmtslayer.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "scene/geoframe.h"
#include "scene/meshsnapshot.h"
#include "scene/scenemath.h"
#include "scene/tilepyramid.h"

#include <QBrush>
#include <QEventLoop>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QTimer>
#include <QTransform>
#include <QUrl>

#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <list>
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

// ---------------------------------------------------------------------------------------------
// I1 (owner 2026-12-11): WMTS and WMS layers.

constexpr double kOgcPixel = 0.00028;              ///< OGC's pixel, meters.
constexpr double kMetersPerDegree = 111319.49;     ///< At the equator (the 2D WMTS layer's rule).
constexpr double kMercatorHalf = 20037508.3427892; ///< Web Mercator's extent, meters.
constexpr double kMercatorScale0 = 559082264.0287178; ///< Zoom 0's scale denominator.
constexpr int kGrid = 16;                ///< Resampling grid cells along a tile's edge.
constexpr int kMaxServiceTiles = 36;     ///< Service tiles fetched for one globe tile, at most.
constexpr int kFetchTimeoutMs = 15000;   ///< A service image's transfer.
constexpr int kCachedServiceTiles = 256; ///< Service tiles kept a drape (64 MB at 256 x 256).

/*! \brief A CRS identifier's authority and code: EPSG:3857, urn:ogc:def:crs:EPSG::3857, a URI. */
struct CrsId {
    QString authority;
    int code = 0; ///< 0: not understood.
};

CrsId crsIdOf(const QString &id)
{
    const QChar separator = id.contains(QLatin1String("://")) ? QLatin1Char('/') : QLatin1Char(':');
    const QStringList parts = id.split(separator, Qt::SkipEmptyParts);
    CrsId out;
    if (parts.size() < 2)
        return out;
    bool ok = false;
    const int code = parts.last().toInt(&ok);
    if (!ok || code <= 0)
        return out;
    for (int i = parts.size() - 2; i >= 0; --i) { // past version tokens such as "6.18" or "0"
        bool numeric = false;
        parts[i].toDouble(&numeric);
        if (!numeric) {
            out.authority = parts[i].toUpper();
            out.code = code;
            break;
        }
    }
    return out;
}

bool isWebMercator(const CrsId &id)
{
    return id.code == 3857 || id.code == 900913 || id.code == 3785 || id.code == 102100 ||
           id.code == 102113 || id.code == 41001;
}

/*! \brief Longitude and latitude in degrees as a plane, x east: EPSG:4326 or CRS:84. */
bool isLonLat(const CrsId &id)
{
    return (id.authority == QLatin1String("EPSG") && id.code == 4326) ||
           (id.authority == QLatin1String("CRS") && id.code == 84) ||
           (id.authority == QLatin1String("OGC") && id.code == 84);
}

/*! \brief The zoom of a Web Mercator matrix on the standard 256-pixel pyramid; -1 off it. */
int mercatorZoomOf(const WMTSTileMatrix &m)
{
    if (m.tileWidth != 256 || m.tileHeight != 256 || m.scaleDenominator <= 0.0)
        return -1;
    if (std::abs(m.topLeftX + kMercatorHalf) > 1.0 || std::abs(m.topLeftY - kMercatorHalf) > 1.0)
        return -1;
    const double z = std::log2(kMercatorScale0 / m.scaleDenominator);
    const int zoom = int(std::lround(z));
    if (zoom < 0 || zoom > TilePyramid::kMaxZoom || std::abs(z - zoom) > 0.01)
        return -1;
    return zoom;
}

/*! \brief The zoom whose texel is \p meters at \p latitudeDeg (as drapeRaster's for a raster). */
int zoomOfTexel(double meters, double latitudeDeg)
{
    const double circumference = 2.0 * kPi * GeoFrame::kSemiMajor * std::cos(latitudeDeg * kDegree);
    const double zoom =
        std::log2(circumference / (double(kTexelsPerTile) * std::max(meters, 1e-3)));
    return std::isfinite(zoom) ? std::clamp(int(std::lround(zoom)), 0, TilePyramid::kMaxZoom)
                               : TilePyramid::kMaxZoom;
}

/*!
 * \brief One image fetched over HTTP on the calling worker, premultiplied; null on any failure.
 *        A QNetworkAccessManager a worker thread; a local event loop waits for the reply.
 */
QImage fetchImage(const QString &url, const BasemapHttpHeaders &headers)
{
    thread_local std::unique_ptr<QNetworkAccessManager> network;
    if (!network)
        network = std::make_unique<QNetworkAccessManager>();
    QNetworkRequest get{QUrl(url)};
    get.setTransferTimeout(kFetchTimeoutMs);
    get.setRawHeader("User-Agent", BasemapTileSource::kUserAgent);
    for (auto it = headers.cbegin(); it != headers.cend(); ++it) {
        if (it.key().compare(QStringLiteral("referer"), Qt::CaseInsensitive) == 0)
            get.setRawHeader("Referer", it.value().toUtf8());
        else
            get.setRawHeader(it.key().toUtf8(), it.value().toUtf8());
    }
    std::unique_ptr<QNetworkReply> reply(network->get(get));
    QEventLoop loop;
    QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QTimer::singleShot(kFetchTimeoutMs + 1000, &loop, &QEventLoop::quit);
    if (!reply->isFinished())
        loop.exec();
    if (!reply->isFinished()) {
        reply->abort();
        return {};
    }
    if (reply->error() != QNetworkReply::NoError)
        return {};
    QImage image;
    if (!image.loadFromData(reply->readAll()))
        return {};
    return image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

/*! \brief Service tiles kept for a drawn layer, shared by the workers: a bounded LRU. */
class ServiceTileCache
{
public:
    std::optional<QImage> find(const QString &key)
    {
        QMutexLocker lock(&m_mutex);
        const auto it = m_index.find(key);
        if (it == m_index.end())
            return std::nullopt;
        m_order.splice(m_order.begin(), m_order, it.value());
        return it.value()->second;
    }
    void put(const QString &key, const QImage &image)
    {
        QMutexLocker lock(&m_mutex);
        if (m_index.contains(key))
            return;
        m_order.emplace_front(key, image);
        m_index.insert(key, m_order.begin());
        while (int(m_order.size()) > kCachedServiceTiles) {
            m_index.remove(m_order.back().first);
            m_order.pop_back();
        }
    }

private:
    using Entry = std::pair<QString, QImage>;
    QMutex m_mutex;
    std::list<Entry> m_order; ///< Most recently used first.
    QHash<QString, std::list<Entry>::iterator> m_index;
};

/*!
 * \class CrsMapper
 * \brief Longitude and latitude to a CRS: one OGR transformation a worker, kept between tiles
 *        (a transformation is not thread-safe). Longitude and latitude themselves map to nothing.
 */
class CrsMapper
{
public:
    explicit CrsMapper(CrsId id) : m_id(std::move(id)), m_lonLat(isLonLat(m_id)) {}
    ~CrsMapper()
    {
        for (OGRCoordinateTransformation *t : m_idle)
            OGRCoordinateTransformation::DestroyCT(t);
    }
    CrsMapper(const CrsMapper &) = delete;
    CrsMapper &operator=(const CrsMapper &) = delete;

    /*! \brief Maps \p count (longitude, latitude) pairs in place; false when the CRS or a point
     *  fails. */
    bool map(int count, double *x, double *y)
    {
        if (m_lonLat)
            return true;
        OGRCoordinateTransformation *t = take();
        if (!t)
            return false;
        std::vector<int> success(size_t(count), 0);
        const bool ok = t->Transform(size_t(count), x, y, nullptr, success.data()) != 0 &&
                        std::all_of(success.begin(), success.end(), [](int s) { return s != 0; });
        give(t);
        return ok;
    }

private:
    OGRCoordinateTransformation *take()
    {
        {
            QMutexLocker lock(&m_mutex);
            if (!m_idle.empty()) {
                OGRCoordinateTransformation *t = m_idle.back();
                m_idle.pop_back();
                return t;
            }
        }
        OGRSpatialReference wgs84;
        OGRSpatialReference target;
        const QByteArray name =
            (m_id.authority + QLatin1Char(':') + QString::number(m_id.code)).toUtf8();
        if (wgs84.importFromEPSG(4326) != OGRERR_NONE ||
            target.SetFromUserInput(name.constData()) != OGRERR_NONE)
            return nullptr;
        wgs84.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        target.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        return OGRCreateCoordinateTransformation(&wgs84, &target);
    }
    void give(OGRCoordinateTransformation *t)
    {
        QMutexLocker lock(&m_mutex);
        m_idle.push_back(t);
    }

    CrsId m_id;
    bool m_lonLat;
    QMutex m_mutex;
    std::vector<OGRCoordinateTransformation *> m_idle;
};

/*!
 * \struct TileGrid
 * \brief A globe tile's (kGrid + 1)^2 nodes at its pixel edges mapped into a CRS; a pixel's CRS
 *        point is interpolated in its cell (GDAL's approximate transformer, 16-pixel cells).
 */
struct TileGrid {
    static constexpr int kNodes = kGrid + 1;
    std::vector<double> x; ///< Row-major from the north-west node.
    std::vector<double> y;
    double minX = 0.0; ///< The nodes' box.
    double minY = 0.0;
    double maxX = 0.0;
    double maxY = 0.0;

    static std::optional<TileGrid> of(const TileBounds &b, CrsMapper &mapper)
    {
        const double yNorth = mercatorY(b.north);
        const double ySouth = mercatorY(b.south);
        TileGrid g;
        g.x.resize(size_t(kNodes) * kNodes);
        g.y.resize(g.x.size());
        for (int j = 0; j < kNodes; ++j) {
            const double lat =
                std::atan(std::sinh(yNorth - (yNorth - ySouth) * j / kGrid)) / kDegree;
            for (int i = 0; i < kNodes; ++i) {
                g.x[size_t(j) * kNodes + i] = b.west + (b.east - b.west) * i / kGrid;
                g.y[size_t(j) * kNodes + i] = lat;
            }
        }
        if (!mapper.map(int(g.x.size()), g.x.data(), g.y.data()))
            return std::nullopt;
        const auto [xMin, xMax] = std::minmax_element(g.x.begin(), g.x.end());
        const auto [yMin, yMax] = std::minmax_element(g.y.begin(), g.y.end());
        g.minX = *xMin;
        g.maxX = *xMax;
        g.minY = *yMin;
        g.maxY = *yMax;
        if (!std::isfinite(g.minX) || !std::isfinite(g.maxX) || !std::isfinite(g.minY) ||
            !std::isfinite(g.maxY) || g.maxX <= g.minX || g.maxY <= g.minY)
            return std::nullopt;
        return g;
    }

    /*! \brief The CRS point of pixel position (\p px, \p py) of a \p size tile. */
    void at(double px, double py, int size, double &outX, double &outY) const
    {
        const double u = px / size * kGrid;
        const double v = py / size * kGrid;
        const int i = std::clamp(int(std::floor(u)), 0, kGrid - 1);
        const int j = std::clamp(int(std::floor(v)), 0, kGrid - 1);
        const double fu = u - i;
        const double fv = v - j;
        const size_t nw = size_t(j) * kNodes + size_t(i);
        const auto lerp = [&](const std::vector<double> &c) {
            const double north = c[nw] + (c[nw + 1] - c[nw]) * fu;
            const double south = c[nw + kNodes] + (c[nw + kNodes + 1] - c[nw + kNodes]) * fu;
            return north + (south - north) * fv;
        };
        outX = lerp(x);
        outY = lerp(y);
    }
};

/*! \brief An image over an axis-aligned box of a CRS: pixel (0, 0)'s corner at (left, top). */
struct CrsImage {
    QImage image; ///< ARGB32 premultiplied.
    double left = 0.0;
    double top = 0.0;
    double resolutionX = 1.0; ///< CRS units a pixel.
    double resolutionY = 1.0;
};

/*! \brief The globe tile sampled from \p source through \p grid, bilinear; transparent off it. */
QImage resample(const CrsImage &source, const TileGrid &grid, int size)
{
    QImage out(size, size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    const QImage &img = source.image;
    const int w = img.width();
    const int h = img.height();
    if (w <= 0 || h <= 0 || source.resolutionX <= 0.0 || source.resolutionY <= 0.0)
        return out;
    const auto texel = [&](int px, int py) {
        const QRgb *row =
            reinterpret_cast<const QRgb *>(img.constScanLine(std::clamp(py, 0, h - 1)));
        return row[std::clamp(px, 0, w - 1)];
    };
    for (int j = 0; j < size; ++j) {
        QRgb *row = reinterpret_cast<QRgb *>(out.scanLine(j));
        for (int i = 0; i < size; ++i) {
            double x = 0.0;
            double y = 0.0;
            grid.at(i + 0.5, j + 0.5, size, x, y);
            const double sx = (x - source.left) / source.resolutionX - 0.5;
            const double sy = (source.top - y) / source.resolutionY - 0.5;
            if (sx < -0.5 || sy < -0.5 || sx > w - 0.5 || sy > h - 0.5)
                continue;
            const int x0 = int(std::floor(sx));
            const int y0 = int(std::floor(sy));
            const double fx = sx - x0;
            const double fy = sy - y0;
            const QRgb p00 = texel(x0, y0);
            const QRgb p10 = texel(x0 + 1, y0);
            const QRgb p01 = texel(x0, y0 + 1);
            const QRgb p11 = texel(x0 + 1, y0 + 1);
            const auto channel = [&](int (*get)(QRgb)) {
                const double top = get(p00) + (get(p10) - get(p00)) * fx;
                const double bottom = get(p01) + (get(p11) - get(p01)) * fx;
                return int(std::lround(top + (bottom - top) * fy));
            };
            row[i] = qRgba(channel(qRed), channel(qGreen), channel(qBlue), channel(qAlpha));
        }
    }
    return out;
}

/*!
 * \class WmtsDrape
 * \brief A WMTS set off the Web Mercator pyramid, drawn a globe tile from the set's tiles that
 *        cover it at the level whose pixel matches the tile's texel (or the finest coarser one),
 *        resampled through the set's CRS.
 */
class WmtsDrape
{
public:
    struct Level {
        QString id;              ///< TILEMATRIX, percent-encoded.
        double resolution = 1.0; ///< CRS units a pixel.
        double left = 0.0;
        double top = 0.0;
        int tileWidth = 256;
        int tileHeight = 256;
        int columns = 1;
        int rows = 1;
    };

    WmtsDrape(QString urlTemplate, std::vector<Level> levels, CrsId crs, BasemapHttpHeaders headers)
        : m_url(std::move(urlTemplate)), m_levels(std::move(levels)), m_mapper(std::move(crs)),
          m_headers(std::move(headers))
    {
        std::sort(m_levels.begin(), m_levels.end(),
                  [](const Level &a, const Level &b) { return a.resolution < b.resolution; });
    }

    QImage render(const TileBounds &b, int size)
    {
        const auto grid = TileGrid::of(b, m_mapper);
        if (!grid || m_levels.empty())
            return {};
        // The level whose pixel is the tile's texel, else the finest coarser one; coarser still
        // while the covering tiles exceed kMaxServiceTiles.
        const double texel = ((grid->maxX - grid->minX) + (grid->maxY - grid->minY)) / (2.0 * size);
        size_t k = 0;
        while (k + 1 < m_levels.size() && m_levels[k].resolution < texel * (1.0 - 1e-9))
            ++k;
        Cover cover = coverOf(m_levels[k], *grid);
        while (cover.count() > kMaxServiceTiles && k + 1 < m_levels.size())
            cover = coverOf(m_levels[++k], *grid);
        if (cover.count() <= 0 || cover.count() > kMaxServiceTiles)
            return {};
        const Level &level = m_levels[k];
        CrsImage mosaic;
        mosaic.left = level.left + double(cover.colMin) * level.tileWidth * level.resolution;
        mosaic.top = level.top - double(cover.rowMin) * level.tileHeight * level.resolution;
        mosaic.resolutionX = level.resolution;
        mosaic.resolutionY = level.resolution;
        mosaic.image = QImage((cover.colMax - cover.colMin + 1) * level.tileWidth,
                              (cover.rowMax - cover.rowMin + 1) * level.tileHeight,
                              QImage::Format_ARGB32_Premultiplied);
        mosaic.image.fill(Qt::transparent);
        bool any = false;
        {
            QPainter painter(&mosaic.image);
            for (int row = cover.rowMin; row <= cover.rowMax; ++row) {
                for (int col = cover.colMin; col <= cover.colMax; ++col) {
                    const QImage tile = serviceTile(level, col, row);
                    if (tile.isNull())
                        continue;
                    any = true;
                    painter.drawImage(QRect((col - cover.colMin) * level.tileWidth,
                                            (row - cover.rowMin) * level.tileHeight,
                                            level.tileWidth, level.tileHeight),
                                      tile);
                }
            }
        }
        return any ? resample(mosaic, *grid, size) : QImage();
    }

private:
    struct Cover {
        int colMin = 0;
        int colMax = -1;
        int rowMin = 0;
        int rowMax = -1;
        [[nodiscard]] int count() const { return (colMax - colMin + 1) * (rowMax - rowMin + 1); }
    };

    static Cover coverOf(const Level &level, const TileGrid &grid)
    {
        const double w = level.tileWidth * level.resolution;
        const double h = level.tileHeight * level.resolution;
        Cover c;
        c.colMin = std::clamp(int(std::floor((grid.minX - level.left) / w)), 0, level.columns - 1);
        c.colMax = std::clamp(int(std::floor((grid.maxX - level.left) / w)), 0, level.columns - 1);
        c.rowMin = std::clamp(int(std::floor((level.top - grid.maxY) / h)), 0, level.rows - 1);
        c.rowMax = std::clamp(int(std::floor((level.top - grid.minY) / h)), 0, level.rows - 1);
        return c;
    }

    QImage serviceTile(const Level &level, int col, int row)
    {
        const QString key = level.id + QLatin1Char('/') + QString::number(col) + QLatin1Char('/') +
                            QString::number(row);
        if (const auto cached = m_cache.find(key))
            return *cached;
        QString url = m_url;
        url.replace(QStringLiteral("{m}"), level.id);
        url.replace(QStringLiteral("{x}"), QString::number(col));
        url.replace(QStringLiteral("{y}"), QString::number(row));
        const QImage image = fetchImage(url, m_headers);
        if (!image.isNull())
            m_cache.put(key, image);
        return image;
    }

    QString m_url;
    std::vector<Level> m_levels; ///< Finest first.
    CrsMapper m_mapper;
    BasemapHttpHeaders m_headers;
    ServiceTileCache m_cache;
};

/*!
 * \class WmsDrape
 * \brief A WMS drawn one GetMap a globe tile: the tile's own extent in Web Mercator, else the
 *        tile's box in the CRS at the tile's size, resampled through the CRS.
 */
class WmsDrape
{
public:
    WmsDrape(QString urlTemplate, CrsId crs, bool latitudeFirst, BasemapHttpHeaders headers)
        : m_url(std::move(urlTemplate)), m_mercator(isWebMercator(crs)),
          m_latitudeFirst(latitudeFirst), m_mapper(std::move(crs)), m_headers(std::move(headers))
    {
    }

    QImage render(const TileBounds &b, int size)
    {
        if (m_mercator) {
            QImage image = fetchImage(urlOf(mercatorExtent(b), size, size), m_headers);
            if (image.isNull() || image.size() == QSize(size, size))
                return image;
            return image.scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
        const auto grid = TileGrid::of(b, m_mapper);
        if (!grid)
            return {};
        CrsImage source;
        source.left = grid->minX;
        source.top = grid->maxY;
        source.resolutionX = (grid->maxX - grid->minX) / size;
        source.resolutionY = (grid->maxY - grid->minY) / size;
        source.image =
            fetchImage(urlOf(MapExtent(grid->minX, grid->minY, grid->maxX, grid->maxY), size, size),
                       m_headers);
        if (source.image.isNull())
            return {};
        if (source.image.size() != QSize(size, size))
            source.image =
                source.image.scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        return resample(source, *grid, size);
    }

private:
    [[nodiscard]] QString urlOf(const MapExtent &e, int width, int height) const
    {
        const auto n = [](double v) { return QString::number(v, 'f', 6); };
        const QString bbox = m_latitudeFirst
                                 ? n(e.yMin()) + QLatin1Char(',') + n(e.xMin()) + QLatin1Char(',') +
                                       n(e.yMax()) + QLatin1Char(',') + n(e.xMax())
                                 : n(e.xMin()) + QLatin1Char(',') + n(e.yMin()) + QLatin1Char(',') +
                                       n(e.xMax()) + QLatin1Char(',') + n(e.yMax());
        QString url = m_url;
        url.replace(QStringLiteral("{bbox}"), bbox);
        url.replace(QStringLiteral("{width}"), QString::number(width));
        url.replace(QStringLiteral("{height}"), QString::number(height));
        return url;
    }

    QString m_url;
    bool m_mercator;
    bool m_latitudeFirst;
    CrsMapper m_mapper;
    BasemapHttpHeaders m_headers;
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

std::optional<BasemapTileSource::Layer> drapeWmts(const WMTSLayer &layer, double latitudeDeg)
{
    if (!layer.capabilitiesReady() || layer.activeLayerId().isEmpty())
        return std::nullopt;
    const WMTSServiceInfo info = layer.serviceInfo();
    const WMTSTileMatrixSet *set = nullptr;
    for (const WMTSTileMatrixSet &candidate : info.tileMatrixSets)
        if (candidate.identifier == layer.activeTileMatrixSet())
            set = &candidate;
    if (!set || set->matrices.isEmpty())
        return std::nullopt;
    const CrsId crs = crsIdOf(set->crsIdentifier);
    if (crs.code == 0)
        return std::nullopt;
    BasemapTileSource::Layer out;
    out.opacity = layer.opacity();
    out.headers = layer.httpHeaders();
    if (isWebMercator(crs)) {
        // The standard pyramid: the globe fetches the set's tiles itself, {m} the set's identifier
        // of each zoom (a zoom the set lacks keeps an empty identifier).
        QStringList ids;
        int deepest = -1;
        for (const WMTSTileMatrix &m : set->matrices) {
            const int z = mercatorZoomOf(m);
            if (z < 0) {
                deepest = -1;
                break;
            }
            while (ids.size() <= z)
                ids.append(QString());
            ids[z] = QString::fromUtf8(QUrl::toPercentEncoding(m.identifier));
            deepest = std::max(deepest, z);
        }
        if (deepest >= 0) {
            out.urlTemplate = layer.tileUrlTemplate();
            out.zoomIds = ids;
            out.maxZoom = deepest;
            return out;
        }
    }
    // Any other set is drawn. OGC: a level's scale denominator times the 0.28 mm pixel is its
    // pixel in meters; a geographic set's is taken in the equator's degrees (as the 2D layer).
    const bool lonLat = isLonLat(crs);
    std::vector<WmtsDrape::Level> levels;
    double finestMeters = std::numeric_limits<double>::infinity();
    for (const WMTSTileMatrix &m : set->matrices) {
        if (m.scaleDenominator <= 0.0 || m.tileWidth <= 0 || m.tileHeight <= 0)
            continue;
        const double meters = m.scaleDenominator * kOgcPixel;
        WmtsDrape::Level level;
        level.id = QString::fromUtf8(QUrl::toPercentEncoding(m.identifier));
        level.resolution = lonLat ? meters / kMetersPerDegree : meters;
        level.left = m.topLeftX;
        level.top = m.topLeftY;
        level.tileWidth = m.tileWidth;
        level.tileHeight = m.tileHeight;
        level.columns = std::max(1, m.matrixWidth);
        level.rows = std::max(1, m.matrixHeight);
        levels.push_back(level);
        finestMeters = std::min(finestMeters, meters);
    }
    if (levels.empty())
        return std::nullopt;
    auto drape = std::make_shared<WmtsDrape>(layer.tileUrlTemplate(), std::move(levels), crs,
                                             layer.httpHeaders());
    out.render = [drape](const TileBounds &b, int size) { return drape->render(b, size); };
    out.maxZoom = zoomOfTexel(finestMeters, latitudeDeg);
    return out;
}

std::optional<BasemapTileSource::Layer> drapeWms(const WMSLayer &layer)
{
    if (layer.activeLayerName().isEmpty())
        return std::nullopt;
    // The request CRS: Web Mercator when the service offers it (the tile's own extent, nothing
    // resampled), else longitude and latitude, else the first offered; before the capabilities,
    // the layer's own.
    QStringList offered;
    for (const WMSLayerInfo &info : layer.serviceInfo().layers)
        if (info.name == layer.activeLayerName())
            offered = info.crsIdentifiers;
    const auto first = [&offered](bool (*wanted)(const CrsId &)) {
        for (const QString &id : offered)
            if (wanted(crsIdOf(id)))
                return id;
        return QString();
    };
    QString crs = first(isWebMercator);
    if (crs.isEmpty())
        crs = first(isLonLat);
    if (crs.isEmpty())
        crs = offered.isEmpty() ? layer.crs() : offered.first();
    const CrsId id = crsIdOf(crs);
    if (id.code == 0)
        return std::nullopt;
    // WMS 1.3.0 orders a geographic EPSG CRS's BBOX latitude first (CRS:84 stays x first).
    bool latitudeFirst = false;
    if (layer.wmsVersion() == QLatin1String("1.3.0") && id.authority == QLatin1String("EPSG")) {
        OGRSpatialReference srs;
        latitudeFirst = srs.importFromEPSG(id.code) == OGRERR_NONE && srs.IsGeographic();
    }
    auto drape = std::make_shared<WmsDrape>(layer.getMapUrlTemplate(crs), id, latitudeFirst,
                                            layer.httpHeaders());
    BasemapTileSource::Layer out;
    out.render = [drape](const TileBounds &b, int size) { return drape->render(b, size); };
    out.opacity = layer.opacity();
    out.maxZoom = kVectorMaxZoom;
    return out;
}

} // namespace openswmmvis::scene
