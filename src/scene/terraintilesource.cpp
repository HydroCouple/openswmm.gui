/**
 * @file      terraintilesource.cpp
 * @brief     3D globe viewer P3: the height tile source (include/scene/terraintilesource.h).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/terraintilesource.h"

#include "mesh/dtmraster.h"
#include "scene/basemaptilesource.h"
#include "scene/geoframe.h"
#include "scene/losslesswebp.h"
#include "scene/scenemath.h"

#include <QPointF>
#include <QThread>
#include <QThreadPool>
#include <QVector>

#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>

namespace openswmmvis::scene
{

namespace
{

/*!
 * \brief Registers GDAL's drivers once for every worker: GDALAllRegister is not thread-safe, and
 *        the samplers start together on the pool (a concurrent pair corrupted the heap, P3.6).
 */
void registerGdalOnce()
{
    static std::once_flag once;
    std::call_once(once, [] { GDALAllRegister(); });
}

} // namespace

namespace
{

constexpr int kSize = HeightTile::kSize;
constexpr int kPad = TerrainTileSource::kApronCells;
constexpr int kPadded = kSize + 2 * kPad;
constexpr qint64 kTileBytes = qint64(kSize) * kSize * HeightTile::kChannels * qint64(sizeof(float));
const double kNaN = std::numeric_limits<double>::quiet_NaN();

/*! \brief The pool every source samples on; one raster per worker. */
QThreadPool *samplePool()
{
    static QThreadPool *pool = [] {
        auto *p = new QThreadPool;
        p->setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 1, 4));
        return p;
    }();
    return pool;
}

/*! \brief Mercator y of a latitude in degrees. */
double mercatorY(double latDeg)
{
    return std::asinh(std::tan(latDeg * kDegree));
}

/*! \brief Latitude in degrees of a Mercator y. */
double latitudeOfY(double y)
{
    return std::atan(std::sinh(y)) / kDegree;
}

bool intersects(const TileBounds &a, const TileBounds &b)
{
    return a.west < b.east && b.west < a.east && a.south < b.north && b.south < a.north;
}

bool sameBounds(const std::optional<TileBounds> &a, const std::optional<TileBounds> &b)
{
    if (!a || !b)
        return !a && !b;
    return a->west == b->west && a->east == b->east && a->south == b->south && a->north == b->north;
}

/*! \brief A longitude and latitude as pixels of the whole world at an online zoom; a pixel's
 *         center is a whole number. */
double webColumn(double lon, int zoom)
{
    return (lon + 180.0) / 360.0 * double(TerrainTileSource::kWebTileSize << zoom) - 0.5;
}
double webRow(double lat, int zoom)
{
    return (0.5 - mercatorY(lat) / (2.0 * kPi)) * double(TerrainTileSource::kWebTileSize << zoom) -
           0.5;
}

/*! \brief The online zoom a height tile reads. */
int webZoomOf(const TileId &tile)
{
    return std::clamp(tile.z - TerrainTileSource::kWebZoomStep, 0, TerrainTileSource::kWebMaxZoom);
}

/*! \brief A tile's bounds with the apron's margin around them. */
TileBounds withApron(const TileId &tile)
{
    const TileBounds b = TilePyramid::bounds(tile);
    const double north = mercatorY(b.north);
    const double south = mercatorY(b.south);
    const double margin = double(kPad) / (kSize - 1);
    const double lon = margin * (b.east - b.west);
    const double y = margin * (north - south);
    return {b.west - lon, latitudeOfY(south - y), b.east + lon, latitudeOfY(north + y)};
}

/*! \brief Points spread evenly over the model's extent, for the base height. */
void extentSamples(const TileBounds &extent, std::vector<double> &lon, std::vector<double> &lat)
{
    constexpr int n = TerrainTileSource::kBaseSamples;
    lon.reserve(size_t(n * n));
    lat.reserve(size_t(n * n));
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            lon.push_back(extent.west + (i + 0.5) / n * (extent.east - extent.west));
            lat.push_back(extent.south + (j + 0.5) / n * (extent.north - extent.south));
        }
}

/*! \brief The lowest height of \p z; infinity when none is finite. */
double lowestOf(const QVector<double> &z)
{
    double low = std::numeric_limits<double>::infinity();
    for (double value : z)
        if (std::isfinite(value))
            low = std::min(low, value);
    return low;
}

/*! \brief A tile that has no data anywhere, or none yet (\p waiting). */
std::shared_ptr<const HeightTile> emptyTile(bool waiting)
{
    auto t = std::make_shared<HeightTile>();
    t->texels.assign(size_t(kSize * kSize * HeightTile::kChannels), 0.0f);
    t->waiting = waiting;
    return t;
}

} // namespace

/*!
 * \struct TerrainTileSource::Sampler
 * \brief One worker's raster and its transformation from EPSG:4326 (lon, lat).
 */
struct TerrainTileSource::Sampler {
    mesh::DTMRaster raster;
    OGRCoordinateTransformation *toRaster = nullptr; ///< Null: the raster is in lon, lat.
    bool ok = false;
    double toPixel[6] = {0.0, 1.0, 0.0, 0.0, 0.0, 1.0}; ///< Raster CRS to pixel space.
    double width = 0.0;                                 ///< Pixels across and down: the
    double height = 0.0;                                ///< raster's edges in pixel space.

    ~Sampler()
    {
        if (toRaster)
            OGRCoordinateTransformation::DestroyCT(toRaster);
    }

    bool open(const TerrainSource &source)
    {
        registerGdalOnce();
        ok = raster.open(source.path, source.band);
        if (!ok)
            return false;
        // The raster's edges: DTMRaster clamps samples up to half a pixel beyond them, but the
        // terrain ends where the probe's bounds say it does, at the outer pixel edges.
        if (GDALDataset *ds = GDALDataset::Open(source.path.toUtf8().constData(),
                                                GDAL_OF_RASTER | GDAL_OF_READONLY)) {
            double geo[6] = {0.0, 1.0, 0.0, 0.0, 0.0, -1.0};
            ds->GetGeoTransform(geo);
            if (GDALInvGeoTransform(geo, toPixel)) {
                width = ds->GetRasterXSize();
                height = ds->GetRasterYSize();
            }
            GDALClose(ds);
        }
        const QString wkt = raster.crsWkt();
        if (wkt.isEmpty())
            return true; // No CRS: taken as lon, lat.
        OGRSpatialReference target;
        if (target.importFromWkt(wkt.toUtf8().constData()) != OGRERR_NONE)
            return true;
        target.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        OGRSpatialReference geodetic;
        geodetic.importFromEPSG(4326);
        geodetic.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        if (!geodetic.IsSame(&target))
            toRaster = OGRCreateCoordinateTransformation(&geodetic, &target);
        return true;
    }

    /*! \brief Samples the raster at lon, lat pairs: NaN outside, at nodata, or off the projection. */
    void sample(std::vector<double> &lon, std::vector<double> &lat, QVector<double> &out) const
    {
        const int n = int(lon.size());
        out.fill(kNaN, n);
        if (!ok)
            return;
        if (toRaster) {
            std::vector<int> success(size_t(n), 0);
            toRaster->Transform(size_t(n), lon.data(), lat.data(), nullptr, success.data());
            for (int i = 0; i < n; ++i)
                if (!success[size_t(i)])
                    lon[size_t(i)] = lat[size_t(i)] = kNaN;
        }
        QVector<QPointF> xy;
        xy.reserve(n);
        for (int i = 0; i < n; ++i) {
            const double x = lon[size_t(i)];
            const double y = lat[size_t(i)];
            const double col = toPixel[0] + x * toPixel[1] + y * toPixel[2];
            const double row = toPixel[3] + x * toPixel[4] + y * toPixel[5];
            const bool inside = col >= 0.0 && col <= width && row >= 0.0 && row <= height;
            xy.append(inside ? QPointF(x, y) : QPointF(kNaN, kNaN));
        }
        raster.sampleMany(xy, &out);
    }
};

// Coded as Terrarium does: meters = red * 256 + green + blue / 256 - 32768.
std::vector<float> TerrainTileSource::webHeights(const QByteArray &bytes)
{
    constexpr int size = kWebTileSize;
    const QImage image = decodeLosslessWebp(bytes);
    if (image.size() != QSize(size, size))
        return {};
    std::vector<float> heights(size_t(size) * size);
    for (int y = 0; y < size; ++y) {
        const auto *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        float *out = &heights[size_t(y) * size];
        for (int x = 0; x < size; ++x)
            out[x] = float(int(line[x] & 0xffffff) - (32768 << 8)) / 256.0f;
    }
    return heights;
}

QRect TerrainTileSource::webTileRect(const TileBounds &area, int zoom)
{
    const int across = TilePyramid::tilesAcross(zoom);
    const auto tileOf = [](double pixel) { return int(std::floor(pixel / kWebTileSize)); };
    const int west = tileOf(std::floor(webColumn(area.west, zoom)));
    const int east =
        std::min(tileOf(std::floor(webColumn(area.east, zoom)) + 1), west + across - 1);
    const int north = std::max(tileOf(std::floor(webRow(area.north, zoom))), 0);
    const int south = std::min(tileOf(std::floor(webRow(area.south, zoom)) + 1), across - 1);
    return QRect(QPoint(west, north), QPoint(east, south));
}

TileId TerrainTileSource::webTileAt(int column, int row, int zoom)
{
    const int across = TilePyramid::tilesAcross(zoom);
    return TileId{zoom, ((column % across) + across) % across, row};
}

void TerrainTileSource::sampleWeb(const WebTiles &tiles, int zoom, const std::vector<double> &lon,
                                  const std::vector<double> &lat, QVector<double> &out)
{
    constexpr int size = kWebTileSize;
    const int world = size << zoom;
    const auto pixel = [&](int x, int y) {
        x = ((x % world) + world) % world;
        y = std::clamp(y, 0, world - 1);
        const auto tile = tiles.constFind(TileId{zoom, x / size, y / size});
        if (tile == tiles.cend() || (*tile)->heights.empty())
            return kNaN;
        return double((*tile)->heights[size_t(y % size) * size + size_t(x % size)]);
    };
    out.resize(qsizetype(lon.size()));
    for (size_t i = 0; i < lon.size(); ++i) {
        const double column = webColumn(lon[i], zoom);
        const double row = webRow(lat[i], zoom);
        const int x = int(std::floor(column));
        const int y = int(std::floor(row));
        const double u = column - x;
        const double v = row - y;
        out[qsizetype(i)] = (1.0 - v) * ((1.0 - u) * pixel(x, y) + u * pixel(x + 1, y)) +
                            v * ((1.0 - u) * pixel(x, y + 1) + u * pixel(x + 1, y + 1));
    }
}

std::vector<int> TerrainTileSource::cellsFromGap(const QVector<double> &z, int columns)
{
    const int rows = int(z.size()) / columns;
    std::vector<int> distance(size_t(z.size()), kPad);
    bool gaps = false;
    for (qsizetype k = 0; k < z.size(); ++k)
        if (!std::isfinite(z[k])) {
            distance[size_t(k)] = 0;
            gaps = true;
        }
    for (int step = 1; gaps && step < kPad; ++step)
        for (int j = 0; j < rows; ++j)
            for (int i = 0; i < columns; ++i) {
                int &d = distance[size_t(j) * columns + i];
                if (d < step)
                    continue;
                bool near = false;
                for (int dj = -1; dj <= 1 && !near; ++dj)
                    for (int di = -1; di <= 1 && !near; ++di) {
                        const int ii = i + di;
                        const int jj = j + dj;
                        if (ii >= 0 && jj >= 0 && ii < columns && jj < rows &&
                            distance[size_t(jj) * columns + ii] == step - 1)
                            near = true;
                    }
                if (near)
                    d = step;
            }
    return distance;
}

void TerrainTileSource::fillGaps(QVector<double> &z, const QVector<double> &online, int columns)
{
    const std::vector<int> distance = cellsFromGap(z, columns);
    for (qsizetype k = 0; k < z.size(); ++k) {
        const int d = distance[size_t(k)];
        if (d < kPad && std::isfinite(online[k]))
            z[k] = d == 0 ? online[k] : (d * z[k] + (kPad - d) * online[k]) / kPad;
    }
}

TerrainTileSource::TerrainTileSource(QObject *parent) : QObject(parent)
{
    m_webRetry.setSingleShot(true);
    m_webRetry.setInterval(BasemapTileSource::kRetryAfterMs);
    connect(&m_webRetry, &QTimer::timeout, this, [this] {
        probeWeb();
        const bool gaps = !source().beyond.isEmpty();
        if (m_webProbing || gaps)
            emit probed();
        if (gaps)
            emit tileReady(); // The next frame asks again for what its gaps wait for.
    });
}

TerrainTileSource::~TerrainTileSource()
{
    // Sampling jobs hold a pointer to the source: let them finish first.
    {
        QMutexLocker lock(&m_mutex);
        m_revision.fetch_add(1);
    }
    samplePool()->waitForDone();
    delete m_web;
}

bool TerrainTileSource::setSource(const TerrainSource &source)
{
    quint64 revision = 0;
    {
        QMutexLocker lock(&m_mutex);
        if (source == m_source)
            return false;
        m_source = source;
        revision = m_revision.fetch_add(1) + 1;
        ++m_modelRevision;
        ++m_drapeRevision;
        m_probe = Probe{};
        m_baseHeight = 0.0;
        m_cache.clear();
        m_cacheBytes = 0;
        m_asks.clear();
        m_asked.clear();
        m_sampling.clear();
        m_idleSamplers.clear();
        m_anyWaiting = false;
    }
    m_queue.clear();
    m_webProbing = false;
    m_webUsed = false;
    m_webRetry.stop();
    const QString service = source.online ? source.path : source.beyond;
    if (!service.isEmpty() && !m_web) {
        m_web = new BasemapTileSource(this);
        connect(m_web, &BasemapTileSource::tileReady, this, [this] {
            probeWeb();
            emit tileReady(); // The next frame asks again for the tiles that waited.
        });
    }
    if (m_web) {
        QList<BasemapTileSource::Layer> layers; // None: nothing is fetched, the tiles go.
        if (!service.isEmpty()) {
            BasemapTileSource::Layer layer;
            layer.urlTemplate = service;
            layer.maxZoom = kWebMaxZoom;
            layer.heights = webHeights;
            layers.append(layer);
        }
        m_web->setLayers(layers);
        m_webFailures = m_web->counters().networkFailures;
    }
    if (!source.path.isEmpty())
        startProbe(revision);
    emit tileReady();
    return true;
}

TerrainSource TerrainTileSource::source() const
{
    QMutexLocker lock(&m_mutex);
    return m_source;
}

bool TerrainTileSource::setModelExtent(const std::optional<TileBounds> &extent)
{
    quint64 revision = 0;
    {
        QMutexLocker lock(&m_mutex);
        if (sameBounds(extent, m_extent))
            return false;
        m_extent = extent;
        if (m_source.path.isEmpty())
            return true;
        revision = m_revision.load();
    }
    startProbe(revision); // The base height follows the extent.
    return true;
}

double TerrainTileSource::baseHeight() const
{
    QMutexLocker lock(&m_mutex);
    return m_baseHeight;
}

TerrainTileSource::Probe TerrainTileSource::probe() const
{
    QMutexLocker lock(&m_mutex);
    return m_probe;
}

bool TerrainTileSource::showsOnline() const
{
    return source().online ? probe().ok : m_webUsed;
}

bool TerrainTileSource::onlineUnavailable() const
{
    const TerrainSource source = this->source();
    if (source.beyond.isEmpty() && !source.online)
        return false;
    const bool failed = m_web->counters().networkFailures > m_webFailures;
    return source.online ? !probe().ok && (!m_webProbing || failed) : !m_webUsed && failed;
}

double TerrainTileSource::maxCachedHeight() const
{
    QMutexLocker lock(&m_mutex);
    return m_maxCachedHeight;
}

int TerrainTileSource::maxDataZoom() const
{
    QMutexLocker lock(&m_mutex);
    return m_probe.ok ? m_probe.maxDataZoom : -1;
}

bool TerrainTileSource::isIdle() const
{
    QMutexLocker lock(&m_mutex);
    return m_queue.empty() && m_sampling.isEmpty() && m_inFlight == 0;
}

int TerrainTileSource::cachedTiles() const
{
    QMutexLocker lock(&m_mutex);
    return int(m_cache.size());
}

int TerrainTileSource::sampledTiles() const
{
    QMutexLocker lock(&m_mutex);
    return m_sampled;
}

quint64 TerrainTileSource::modelRevision() const
{
    QMutexLocker lock(&m_mutex);
    return m_modelRevision;
}

bool TerrainTileSource::setDrapeExtent(const std::optional<TileBounds> &extent)
{
    QMutexLocker lock(&m_mutex);
    if (sameBounds(extent, m_drapeExtent))
        return false;
    m_drapeExtent = extent;
    return true;
}

quint64 TerrainTileSource::drapeRevision() const
{
    QMutexLocker lock(&m_mutex);
    return m_drapeRevision;
}

std::shared_ptr<const HeightTile> TerrainTileSource::heightTile(const TileId &tile, bool request)
{
    QMutexLocker lock(&m_mutex);
    std::shared_ptr<const HeightTile> found;
    auto it = m_cache.find(tile);
    if (it != m_cache.end()) {
        it->lastUse = ++m_useClock;
        found = it->tile;
    }
    if (request && (!found || found->waiting) && m_probe.ok && !m_asked.contains(tile)) {
        m_asked.insert(tile);
        m_asks.push_back(tile);
    }
    return found;
}

void TerrainTileSource::endFrame()
{
    std::vector<TileId> asks;
    bool waiting = false;
    {
        QMutexLocker lock(&m_mutex);
        asks.swap(m_asks);
        m_asked.clear();
        waiting = m_anyWaiting;
    }
    if (asks.empty() && !waiting)
        return;
    QMetaObject::invokeMethod(
        this, [this, asks = std::move(asks)]() { scheduleFrame(asks); }, Qt::QueuedConnection);
}

void TerrainTileSource::scheduleFrame(const std::vector<TileId> &asks)
{
    // The newest frame decides: a tile it did not ask for again leaves the queue; one already
    // sampling is not asked for twice. A tile wholly outside the raster is stored at once.
    m_queue.clear();
    dropWaiting(asks);
    std::vector<TileId> outside;
    std::vector<TileId> gaps; // Nothing to see before their online tiles are there.
    bool online = false;
    bool beyond = false;
    {
        QMutexLocker lock(&m_mutex);
        if (!m_probe.ok)
            return;
        online = m_source.online;
        beyond = !m_source.beyond.isEmpty();
        for (const TileId &tile : asks) {
            const auto cached = m_cache.constFind(tile);
            const bool waits = cached != m_cache.cend() && cached->tile->waiting;
            if ((cached != m_cache.cend() && !waits) || m_sampling.contains(tile))
                continue;
            if (!waits && intersects(TilePyramid::bounds(tile), m_probe.bounds)) {
                m_queue.push_back(tile);
                continue;
            }
            if (beyond)
                gaps.push_back(tile);
            if (!waits)
                outside.push_back(tile);
        }
    }
    if (online) {
        // A tile waits for the online tiles under it: their arrival brings the next frame.
        std::erase_if(m_queue, [this](const TileId &tile) {
            return !webTiles(withApron(tile), webZoomOf(tile), true);
        });
        m_web->endFrame();
    }
    if (beyond) {
        for (const TileId &tile : gaps) {
            if (webTiles(withApron(tile), webZoomOf(tile), true)) {
                m_queue.push_back(tile);
                std::erase(outside, tile);
            } else if (!m_webRetry.isActive()) {
                m_webRetry.start();
            }
        }
        m_web->endFrame();
    }
    const quint64 revision = m_revision.load();
    for (const TileId &tile : outside)
        store(tile, revision, emptyTile(beyond));
    pump();
}

void TerrainTileSource::dropWaiting(const std::vector<TileId> &asks)
{
    bool dropped = false;
    {
        QMutexLocker lock(&m_mutex);
        if (!m_anyWaiting)
            return;
        const auto under = [](const TileId &tile, const std::optional<TileBounds> &extent) {
            return extent && intersects(TilePyramid::bounds(tile), *extent);
        };
        m_anyWaiting = false;
        const QSet<TileId> asked(asks.cbegin(), asks.cend());
        for (auto it = m_cache.begin(); it != m_cache.end();) {
            if (!it->tile->waiting || asked.contains(it.key())) {
                m_anyWaiting = m_anyWaiting || it->tile->waiting;
                ++it;
                continue;
            }
            m_modelRevision += under(it.key(), m_extent);
            m_drapeRevision += under(it.key(), m_drapeExtent);
            it = m_cache.erase(it);
            m_cacheBytes -= kTileBytes;
            dropped = true;
        }
    }
    if (dropped)
        emit tileReady();
}

void TerrainTileSource::pump()
{
    while (!m_queue.empty() && m_inFlight < kMaxInFlight) {
        const TileId tile = m_queue.front();
        m_queue.pop_front();
        const TerrainSource source = this->source();
        WebTiles web;
        if (source.online || !source.beyond.isEmpty()) {
            std::optional<WebTiles> found = webTiles(withApron(tile), webZoomOf(tile), false);
            if (!found && source.online)
                continue;
            if (found)
                web = std::move(*found); // Else the raster alone: it never waits.
        }
        quint64 revision = 0;
        {
            QMutexLocker lock(&m_mutex);
            if (m_sampling.contains(tile))
                continue;
            m_sampling.insert(tile);
            revision = m_revision.load();
            ++m_inFlight;
            ++m_sampled;
        }
        samplePool()->start([this, tile, revision, source, web]() {
            sampleTile(tile, revision, source, web);
            QMetaObject::invokeMethod(
                this,
                [this] {
                    {
                        QMutexLocker lock(&m_mutex);
                        --m_inFlight;
                    }
                    pump();
                },
                Qt::QueuedConnection);
        });
    }
}

std::unique_ptr<TerrainTileSource::Sampler>
TerrainTileSource::takeSampler(quint64 revision, const TerrainSource &source)
{
    {
        QMutexLocker lock(&m_mutex);
        if (revision == m_revision.load() && !m_idleSamplers.empty()) {
            std::unique_ptr<Sampler> s = std::move(m_idleSamplers.back());
            m_idleSamplers.pop_back();
            return s;
        }
    }
    auto s = std::make_unique<Sampler>();
    s->open(source);
    return s;
}

void TerrainTileSource::giveSampler(std::unique_ptr<Sampler> sampler, quint64 revision)
{
    QMutexLocker lock(&m_mutex);
    if (revision == m_revision.load() && int(m_idleSamplers.size()) < kMaxInFlight)
        m_idleSamplers.push_back(std::move(sampler));
}

void TerrainTileSource::startProbe(quint64 revision)
{
    TerrainSource source;
    std::optional<TileBounds> extent;
    {
        QMutexLocker lock(&m_mutex);
        source = m_source;
        extent = m_extent;
    }
    m_webProbing = source.online;
    if (source.online) {
        QMetaObject::invokeMethod(this, &TerrainTileSource::probeWeb, Qt::QueuedConnection);
        return;
    }
    samplePool()->start([this, revision, source, extent]() { runProbe(revision, source, extent); });
}

void TerrainTileSource::runProbe(quint64 revision, const TerrainSource &source,
                                 const std::optional<TileBounds> &extent)
{
    if (revision != m_revision.load())
        return;
    Probe probe;
    double baseHeight = 0.0;
    bool modelBeyond = false; // The raster has no data under the model.
    std::unique_ptr<Sampler> sampler = takeSampler(revision, source);
    if (sampler->ok) {
        // The extent and the pixel size, from GDAL: the sampler keeps its dataset to itself.
        GDALDataset *ds =
            GDALDataset::Open(source.path.toUtf8().constData(), GDAL_OF_RASTER | GDAL_OF_READONLY);
        if (ds) {
            double geo[6] = {0.0, 1.0, 0.0, 0.0, 0.0, -1.0};
            ds->GetGeoTransform(geo);
            const double w = ds->GetRasterXSize();
            const double h = ds->GetRasterYSize();
            // The raster's corners to lon, lat; its bounds are their box.
            std::vector<double> xs, ys;
            for (const auto [c, r] : {std::pair{0.0, 0.0}, std::pair{w, 0.0}, std::pair{0.0, h},
                                      std::pair{w, h}, std::pair{0.5 * w, 0.5 * h}}) {
                xs.push_back(geo[0] + c * geo[1] + r * geo[2]);
                ys.push_back(geo[3] + c * geo[4] + r * geo[5]);
            }
            bool transformed = true;
            if (sampler->toRaster) {
                std::unique_ptr<OGRCoordinateTransformation> back(sampler->toRaster->GetInverse());
                std::vector<int> success(xs.size(), 0);
                transformed =
                    back &&
                    back->Transform(xs.size(), xs.data(), ys.data(), nullptr, success.data()) &&
                    std::all_of(success.begin(), success.end(), [](int s) { return s; });
            }
            if (transformed) {
                probe.bounds.west = *std::min_element(xs.begin(), xs.begin() + 4);
                probe.bounds.east = *std::max_element(xs.begin(), xs.begin() + 4);
                probe.bounds.south = *std::min_element(ys.begin(), ys.begin() + 4);
                probe.bounds.north = *std::max_element(ys.begin(), ys.begin() + 4);
                // R8: the pixel size in meters at the raster's center.
                const double centerLat = ys[4];
                double pixel = sampler->raster.pixelSize();
                if (const OGRSpatialReference *srs = ds->GetSpatialRef(); srs && srs->IsProjected())
                    pixel *= srs->GetLinearUnits();
                else
                    pixel *= kDegree * GeoFrame::kSemiMajor * std::cos(centerLat * kDegree);
                probe.pixelMeters = pixel;
                const double circumference =
                    2.0 * kPi * GeoFrame::kSemiMajor * std::cos(centerLat * kDegree);
                const double zoom =
                    std::log2(circumference / (double(kSize - 1) * std::max(pixel, 1e-3)));
                probe.maxDataZoom = std::clamp(int(std::lround(zoom)), 0, TilePyramid::kMaxZoom);
                if (!source.beyond.isEmpty()) // The gaps show what the service has.
                    probe.maxDataZoom = std::max(probe.maxDataZoom, kWebMaxZoom + kWebZoomStep);
                probe.ok = true;
            }
            GDALClose(ds);
        }
        // R6: the base height, the raster's minimum over the model's extent.
        if (probe.ok && extent) {
            std::vector<double> lon, lat;
            extentSamples(*extent, lon, lat);
            QVector<double> z;
            sampler->sample(lon, lat, z);
            const double low = lowestOf(z);
            baseHeight = std::isfinite(low) ? low * source.metersPerUnit : 0.0;
            modelBeyond = !std::isfinite(low);
        }
    }
    giveSampler(std::move(sampler), revision);
    finishProbe(revision, probe, baseHeight);
    if (modelBeyond && !source.beyond.isEmpty())
        QMetaObject::invokeMethod(
            this,
            [this, revision] {
                if (revision != m_revision.load())
                    return;
                m_webProbing = true;
                probeWeb();
            },
            Qt::QueuedConnection);
}

void TerrainTileSource::probeWeb()
{
    if (!m_webProbing)
        return;
    std::optional<TileBounds> extent;
    quint64 revision = 0;
    bool online = false;
    Probe probe; // A raster's own stays; only the base height is missing.
    {
        QMutexLocker lock(&m_mutex);
        extent = m_extent;
        revision = m_revision.load();
        online = m_source.online;
        probe = m_probe;
    }
    if (online) {
        probe.ok = true;
        probe.maxDataZoom = kWebMaxZoom + kWebZoomStep;
        probe.bounds = {-180.0, -TilePyramid::kMaxLatitude, 180.0, TilePyramid::kMaxLatitude};
        probe.pixelMeters = 2.0 * kPi * GeoFrame::kSemiMajor / double(kWebTileSize << kWebMaxZoom);
    }
    double baseHeight = 0.0;
    if (extent) {
        // The deepest zoom that covers the model's extent with a tile or two each way.
        int zoom = kWebMaxZoom;
        while (zoom > 0 &&
               std::max(webColumn(extent->east, zoom) - webColumn(extent->west, zoom),
                        webRow(extent->south, zoom) - webRow(extent->north, zoom)) > kWebTileSize)
            --zoom;
        const std::optional<WebTiles> tiles = webTiles(*extent, zoom, true);
        m_web->endFrame();
        if (!tiles) {
            m_webRetry.start();
            return;
        }
        std::vector<double> lon, lat;
        extentSamples(*extent, lon, lat);
        QVector<double> z;
        sampleWeb(*tiles, zoom, lon, lat, z);
        const double low = lowestOf(z);
        if (online)
            probe.ok = std::isfinite(low); // No data under the model: no terrain, the plane stays.
        baseHeight = std::isfinite(low) ? low : 0.0;
    }
    m_webProbing = false;
    m_webRetry.stop();
    finishProbe(revision, probe, baseHeight);
}

std::optional<TerrainTileSource::WebTiles> TerrainTileSource::webTiles(const TileBounds &area,
                                                                       int zoom, bool request)
{
    const QRect rect = webTileRect(area, zoom);
    WebTiles tiles;
    bool complete = true;
    for (int y = rect.top(); y <= rect.bottom(); ++y)
        for (int x = rect.left(); x <= rect.right(); ++x) {
            const TileId tile = webTileAt(x, y, zoom);
            std::shared_ptr<const TileImage> found = m_web->tileImage(tile, request);
            complete = complete && found;
            tiles.insert(tile, std::move(found));
        }
    if (!complete)
        return std::nullopt;
    return tiles;
}

void TerrainTileSource::finishProbe(quint64 revision, const Probe &probe, double baseHeight)
{
    bool baseChanged = false;
    {
        QMutexLocker lock(&m_mutex);
        if (revision != m_revision.load())
            return;
        m_probe = probe;
        ++m_modelRevision;
        ++m_drapeRevision;
        baseChanged = baseHeight != m_baseHeight;
        m_baseHeight = baseHeight;
    }
    emit probed();
    if (baseChanged)
        emit baseHeightChanged(baseHeight);
    emit tileReady(); // The renderer asks for tiles now that maxDataZoom is known.
}

void TerrainTileSource::sampleTile(const TileId &tile, quint64 revision,
                                   const TerrainSource &source, const WebTiles &web)
{
    if (revision != m_revision.load())
        return;
    // The tile's vertices and a margin of kApronCells around them, as the shader places them:
    // u east across the longitude span, v south across the Mercator span.
    const TileBounds b = TilePyramid::bounds(tile);
    const double yNorth = mercatorY(b.north);
    const double ySouth = mercatorY(b.south);
    std::vector<double> lon, lat;
    lon.reserve(size_t(kPadded * kPadded));
    lat.reserve(lon.capacity());
    for (int j = -kPad; j < kSize + kPad; ++j)
        for (int i = -kPad; i < kSize + kPad; ++i) {
            const double u = double(i) / (kSize - 1);
            const double v = double(j) / (kSize - 1);
            lon.push_back(b.west + u * (b.east - b.west));
            lat.push_back(std::clamp(latitudeOfY(yNorth + v * (ySouth - yNorth)), -89.9, 89.9));
        }
    QVector<double> z; // Meters.
    QVector<double> online;
    if (!web.isEmpty())
        sampleWeb(web, webZoomOf(tile), lon, lat, source.online ? z : online);
    if (!source.online) {
        std::unique_ptr<Sampler> sampler = takeSampler(revision, source);
        sampler->sample(lon, lat, z);
        giveSampler(std::move(sampler), revision);
        for (double &height : z)
            height *= source.metersPerUnit;
    }
    if (revision != m_revision.load())
        return;
    const auto gapsIn = [](const QVector<double> &heights) {
        return std::count_if(heights.cbegin(), heights.cend(),
                             [](double height) { return !std::isfinite(height); });
    };
    const auto gaps = gapsIn(z);
    if (gaps > 0 && !online.isEmpty()) {
        fillGaps(z, online, kPadded);
        if (gapsIn(z) < gaps)
            QMetaObject::invokeMethod(
                this,
                [this, revision] {
                    if (m_webUsed || revision != m_revision.load())
                        return;
                    m_webUsed = true;
                    emit probed(); // showsOnline()
                },
                Qt::QueuedConnection);
    }

    // The apron: the relief feathers to the base over the cells beside one without data.
    const std::vector<int> distance = cellsFromGap(z, kPadded);

    // Slopes (m/m, east and north) for the hillshade: central differences over the margin, so
    // neighboring tiles shade alike along their edges; one-sided beside a cell without data.
    const double cellLon = (b.east - b.west) * kDegree / double(kSize - 1); // radians
    const double cellY = (yNorth - ySouth) / double(kSize - 1);             // Mercator, > 0
    const auto slope = [&](int k, int kLow, int kHigh, double spacing) -> float {
        const bool low = std::isfinite(z[kLow]);
        const bool high = std::isfinite(z[kHigh]);
        double rise = 0.0;
        double run = 0.0;
        if (low && high) {
            rise = z[kHigh] - z[kLow];
            run = 2.0 * spacing;
        } else if (low) {
            rise = z[k] - z[kLow];
            run = spacing;
        } else if (high) {
            rise = z[kHigh] - z[k];
            run = spacing;
        } else {
            return 0.0f;
        }
        return float(rise / run);
    };
    auto out = std::make_shared<HeightTile>();
    out->waiting = gaps > 0 && !source.beyond.isEmpty() && web.isEmpty();
    out->texels.assign(size_t(kSize * kSize * HeightTile::kChannels), 0.0f);
    float low = std::numeric_limits<float>::infinity();
    float high = -std::numeric_limits<float>::infinity();
    bool anyInvalid = false;
    for (int j = 0; j < kSize; ++j) {
        // Ground meters per cell at this row: the sphere's, enough for shading.
        const double latJ = latitudeOfY(yNorth + double(j) / (kSize - 1) * (ySouth - yNorth));
        const double ground = GeoFrame::kSemiMajor * std::cos(latJ * kDegree);
        const double eastMeters = cellLon * ground;
        const double northMeters = cellY * ground;
        for (int i = 0; i < kSize; ++i) {
            const int k = (j + kPad) * kPadded + (i + kPad);
            float *texel = &out->texels[size_t((j * kSize + i) * HeightTile::kChannels)];
            if (!std::isfinite(z[k])) {
                anyInvalid = true;
                continue;
            }
            const float height = float(z[k]);
            const float weight = float(distance[size_t(k)]) / float(kPad);
            texel[0] = height;
            texel[1] = weight;
            texel[2] = slope(k, k - 1, k + 1, eastMeters);
            texel[3] = slope(k, k + kPadded, k - kPadded, northMeters); // row j - 1 lies north
            out->anyValid = true;
            low = std::min(low, height * weight);
            high = std::max(high, height * weight);
        }
    }
    if (out->anyValid) {
        // Where a vertex has no data the surface is the ellipsoid: the range includes 0 there.
        out->minHeight = anyInvalid ? std::min(low, 0.0f) : low;
        out->maxHeight = anyInvalid ? std::max(high, 0.0f) : high;
    }
    store(tile, revision, std::move(out));
}

void TerrainTileSource::store(const TileId &tile, quint64 revision,
                              std::shared_ptr<const HeightTile> tile_)
{
    {
        QMutexLocker lock(&m_mutex);
        if (revision != m_revision.load())
            return;
        m_sampling.remove(tile);
        m_anyWaiting = m_anyWaiting || tile_->waiting;
        m_maxCachedHeight = std::max(m_maxCachedHeight, double(tile_->maxHeight));
        if (tile_->anyValid && m_extent && intersects(TilePyramid::bounds(tile), *m_extent))
            ++m_modelRevision;
        if (tile_->anyValid && m_drapeExtent &&
            intersects(TilePyramid::bounds(tile), *m_drapeExtent))
            ++m_drapeRevision;
        Entry &entry = m_cache[tile];
        if (entry.tile)
            m_cacheBytes -= kTileBytes;
        entry.tile = std::move(tile_);
        entry.lastUse = ++m_useClock;
        m_cacheBytes += kTileBytes;
        while (m_cacheBytes > kCacheBytes && m_cache.size() > 1) {
            auto oldest = m_cache.end();
            for (auto it = m_cache.begin(); it != m_cache.end(); ++it)
                if (oldest == m_cache.end() || it->lastUse < oldest->lastUse)
                    oldest = it;
            m_cacheBytes -= kTileBytes;
            m_cache.erase(oldest);
        }
    }
    emit tileReady();
}

} // namespace openswmmvis::scene
