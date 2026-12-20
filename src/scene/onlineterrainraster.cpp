/**
 * @file      onlineterrainraster.cpp
 * @brief     An area of the online terrain saved as a GeoTIFF, for rough 2D meshes.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/onlineterrainraster.h"

#include "map/spatialreferencesystem.h"
#include "scene/basemaptilesource.h"
#include "scene/geoframe.h"
#include "scene/terraindisplaymodel.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPromise>
#include <QtConcurrent>

#include <cpl_string.h>
#include <gdal_priv.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>

namespace openswmmvis::scene
{

namespace
{

constexpr int kBlock = 256;         ///< Rows written at once, a row of the file's blocks.
constexpr int kStep = 16;           ///< Cells between two positions taken through PROJ.
constexpr int kFetchedPercent = 80; ///< Progress when the last tile is there.

/*! \brief Where an area lies, with two of the service's pixels around it. */
std::optional<TileBounds> boundsOf(const MapExtent &area, const GeoFrame &frame, int zoom)
{
    constexpr int kAlong = 32; // The area's edges are curves in longitude and latitude.
    TileBounds b{1.0e9, 1.0e9, -1.0e9, -1.0e9};
    for (int i = 0; i <= kAlong; ++i) {
        const double x = area.xMin() + area.width() * i / kAlong;
        const double y = area.yMin() + area.height() * i / kAlong;
        for (const auto &[px, py] : {std::pair{x, area.yMin()}, std::pair{x, area.yMax()},
                                     std::pair{area.xMin(), y}, std::pair{area.xMax(), y}}) {
            double lon = 0.0;
            double lat = 0.0;
            if (!frame.canvasToGeodetic(px, py, lon, lat) || !std::isfinite(lon) ||
                !std::isfinite(lat))
                return std::nullopt;
            b.west = std::min(b.west, lon);
            b.east = std::max(b.east, lon);
            b.south = std::min(b.south, lat);
            b.north = std::max(b.north, lat);
        }
    }
    const double margin = 2.0 * 360.0 / double(TerrainTileSource::kWebTileSize << zoom);
    b.west -= margin;
    b.east += margin;
    b.south -= margin;
    b.north += margin;
    if (b.south < -TilePyramid::kMaxLatitude || b.north > TilePyramid::kMaxLatitude)
        return std::nullopt;
    return b;
}

/*! \brief The longitudes and latitudes of one row's cell centers: every kStep-th through PROJ, the
 *         rest between them (off by less than 0.1 mm at 16 cells of 19 m). */
bool rowPositions(const OnlineRasterPlan &plan, const GeoFrame &frame, double row,
                  std::vector<double> &lon, std::vector<double> &lat)
{
    const double y = plan.top - (row + 0.5) * plan.cell;
    const auto at = [&](int column, double &atLon, double &atLat) {
        return frame.canvasToGeodetic(plan.left + (column + 0.5) * plan.cell, y, atLon, atLat);
    };
    lon.resize(size_t(plan.columns));
    lat.resize(size_t(plan.columns));
    double lon0 = 0.0, lat0 = 0.0, lon1 = 0.0, lat1 = 0.0;
    if (!at(0, lon0, lat0))
        return false;
    for (int c = 0; c < plan.columns; c += kStep, lon0 = lon1, lat0 = lat1) {
        if (!at(c + kStep, lon1, lat1))
            return false;
        const int n = std::min(kStep, plan.columns - c);
        for (int i = 0; i < n; ++i) {
            const double t = double(i) / kStep;
            lon[size_t(c + i)] = lon0 + t * (lon1 - lon0);
            lat[size_t(c + i)] = lat0 + t * (lat1 - lat0);
        }
    }
    return true;
}

/*! \brief What the file says about itself (its TIFF and GDAL tags). */
void describe(GDALDataset *out, const OnlineRasterPlan &plan, double addMeters)
{
    const QDateTime now = QDateTime::currentDateTime();
    const QString added = addMeters == 0.0
                              ? QString()
                              : QStringLiteral(" %1 m was added to every height.").arg(addMeters);
    const QString about =
        QStringLiteral(
            "Online terrain from Mapterhorn, zoom %1, downloaded %2. Heights in meters.%3 "
            "For rough models only: much of the world is a 30 m surface model, with "
            "buildings and trees, and heights may be meters off another datum.")
            .arg(plan.zoom)
            .arg(now.toString(QStringLiteral("yyyy-MM-dd")), added);
    const auto tag = [out](const char *name, const QString &value) {
        out->SetMetadataItem(name, value.toUtf8().constData());
    };
    tag("TIFFTAG_IMAGEDESCRIPTION", about);
    tag("TIFFTAG_COPYRIGHT",
        QStringLiteral("Terrain (c) Mapterhorn, Copernicus and the national sources listed at "
                       "https://mapterhorn.com/attribution"));
    tag("TIFFTAG_DATETIME", now.toString(QStringLiteral("yyyy:MM:dd HH:mm:ss")));
    tag("ONLINE_TERRAIN_ZOOM", QString::number(plan.zoom));
    tag("ONLINE_TERRAIN_ADDED_METERS", QString::number(addMeters));
}

/*! \brief Writes the raster to a partial file and renames it. \return What went wrong. */
QString writeRaster(const OnlineRasterPlan &plan, const TerrainTileSource::WebTiles &tiles,
                    const QString &wkt, double addMeters, const QString &path,
                    const std::atomic_bool &canceled, const std::function<void(int)> &progress)
{
    const QString cannot = OnlineTerrainRaster::tr("The file cannot be written: %1").arg(path);
    GDALAllRegister();
    GDALDriver *driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    if (!driver)
        return cannot;
    const QString partial = path + QStringLiteral(".partial");
    CPLStringList options;
    for (const char *option : {"TILED=YES", "BLOCKXSIZE=256", "BLOCKYSIZE=256", "COMPRESS=DEFLATE",
                               "PREDICTOR=3", "BIGTIFF=IF_SAFER"})
        options.AddString(option);
    GDALDataset *out = driver->Create(partial.toUtf8().constData(), plan.columns, plan.rows, 1,
                                      GDT_Float32, options.List());
    if (!out)
        return cannot;
    double transform[6] = {plan.left, plan.cell, 0.0, plan.top, 0.0, -plan.cell};
    GDALRasterBand *band = out->GetRasterBand(1);
    bool ok = out->SetGeoTransform(transform) == CE_None &&
              out->SetProjection(wkt.toUtf8().constData()) == CE_None;
    band->SetUnitType("m"); // A map in feet does not make these feet.
    band->SetDescription("Elevation");
    describe(out, plan, addMeters);

    const SpatialReferenceSystem srs(wkt, nullptr);
    const GeoFrame frame(&srs); // This thread's own: its PROJ objects are not shared.
    const size_t columns = size_t(plan.columns);
    std::vector<double> lon0, lat0, lon1, lat1;
    std::vector<double> lon(columns), lat(columns);
    std::vector<float> block(columns * kBlock);
    QVector<double> z;
    bool holes = false;
    ok = ok && rowPositions(plan, frame, 0.0, lon1, lat1);
    for (int top = 0; ok && !holes && !canceled && top < plan.rows; top += kBlock) {
        const int rows = std::min(kBlock, plan.rows - top);
        for (int r = 0; ok && r < rows; ++r) {
            if (r % kStep == 0) {
                lon0.swap(lon1);
                lat0.swap(lat1);
                ok = rowPositions(plan, frame, top + r + kStep, lon1, lat1);
                if (!ok)
                    break;
            }
            const double t = double(r % kStep) / kStep;
            for (size_t c = 0; c < columns; ++c)
                lon[c] = lon0[c] + t * (lon1[c] - lon0[c]);
            for (size_t c = 0; c < columns; ++c)
                lat[c] = lat0[c] + t * (lat1[c] - lat0[c]);
            TerrainTileSource::sampleWeb(tiles, plan.zoom, lon, lat, z);
            float *to = &block[size_t(r) * columns];
            for (size_t c = 0; c < columns; ++c)
                to[c] = float(z[qsizetype(c)] + addMeters);
            holes =
                holes || !std::all_of(to, to + columns, [](float v) { return std::isfinite(v); });
        }
        ok = ok && band->RasterIO(GF_Write, 0, top, plan.columns, rows, block.data(), plan.columns,
                                  rows, GDT_Float32, 0, 0) == CE_None;
        progress(int(100.0 * (top + rows) / plan.rows));
    }
    ok = GDALClose(out) == CE_None && ok;
    if (!ok || holes || canceled || QFileInfo::exists(path) || !QFile::rename(partial, path)) {
        QFile::remove(partial);
        return holes
                   ? OnlineTerrainRaster::tr("Part of the area has no terrain. Nothing was saved.")
                   : cannot;
    }
    return {};
}

} // namespace

OnlineRasterPlan planOnlineRaster(const MapExtent &area, const GeoFrame &frame, int zoom)
{
    OnlineRasterPlan plan;
    plan.zoom = zoom;
    const auto refuse = [&plan](const QString &why) {
        plan.problem = why;
        return plan;
    };
    if (area.isNull() || !(area.width() > 0.0) || !(area.height() > 0.0))
        return refuse(OnlineTerrainRaster::tr("There is no area to save."));
    const std::optional<TileBounds> bounds =
        frame.isGlobe() ? boundsOf(area, frame, zoom) : std::nullopt;
    if (!bounds)
        return refuse(OnlineTerrainRaster::tr("The area has no place in the online terrain."));

    // The service's pixel at the middle of the area, in map units.
    double lon = 0.0, lat = 0.0, x = 0.0, y = 0.0, eastX = 0.0, eastY = 0.0, northX = 0.0,
           northY = 0.0;
    const double step = 360.0 / double(TerrainTileSource::kWebTileSize << zoom);
    bool ok = frame.canvasToGeodetic(area.centerX(), area.centerY(), lon, lat);
    const double shrink = std::cos(lat * M_PI / 180.0);
    ok = ok && frame.geodeticToCanvas(lon, lat, x, y) &&
         frame.geodeticToCanvas(lon + step, lat, eastX, eastY) &&
         frame.geodeticToCanvas(lon, lat + step * shrink, northX, northY);
    plan.cell = std::sqrt(std::abs((eastX - x) * (northY - y) - (eastY - y) * (northX - x)));
    plan.cellMeters = step * M_PI / 180.0 * GeoFrame::kSemiMajor * shrink;
    if (!ok || !std::isfinite(plan.cell) || !(plan.cell > 0.0))
        return refuse(OnlineTerrainRaster::tr("The area has no place in the online terrain."));

    const QRect rect = TerrainTileSource::webTileRect(*bounds, zoom);
    const qint64 count = qint64(rect.width()) * rect.height();
    if (count > OnlineRasterPlan::kMaxTiles)
        return refuse(OnlineTerrainRaster::tr("This area takes %L1 tiles, and one raster may take "
                                              "%2. Choose coarser detail or a smaller area.")
                          .arg(count)
                          .arg(OnlineRasterPlan::kMaxTiles));
    plan.left = area.xMin();
    plan.top = area.yMax();
    plan.columns = int(std::ceil(area.width() / plan.cell));
    plan.rows = int(std::ceil(area.height() / plan.cell));
    for (int row = rect.top(); row <= rect.bottom(); ++row)
        for (int column = rect.left(); column <= rect.right(); ++column)
            plan.tiles.push_back(TerrainTileSource::webTileAt(column, row, zoom));
    return plan;
}

OnlineTerrainRaster::OnlineTerrainRaster(QObject *parent) : QObject(parent)
{
    m_again.setInterval(1000);
    connect(&m_again, &QTimer::timeout, this, &OnlineTerrainRaster::fetch);
    connect(&m_writer, &QFutureWatcher<QString>::progressValueChanged, this, [this](int percent) {
        if (m_writing)
            emit progressed(kFetchedPercent + percent * (100 - kFetchedPercent) / 100);
    });
    connect(&m_writer, &QFutureWatcher<QString>::finished, this, [this] {
        if (!m_writing)
            return; // Canceled.
        const QString wrong = m_writer.result();
        finish(wrong.isEmpty(), wrong.isEmpty() ? tr("Saved %1.").arg(m_path) : wrong);
    });
}

OnlineTerrainRaster::~OnlineTerrainRaster()
{
    cancel();
}

void OnlineTerrainRaster::start(const OnlineRasterPlan &plan, const QString &wkt, double addMeters,
                                const QString &path)
{
    cancel();
    m_plan = plan;
    m_wkt = wkt;
    m_addMeters = addMeters;
    m_path = path;
    m_running = true;
    if (!plan.problem.isEmpty())
        return finish(false, plan.problem);
    if (QFileInfo::exists(path))
        return finish(false, tr("%1 exists. Choose another name.").arg(QFileInfo(path).fileName()));
    if (!QFileInfo(path).dir().exists())
        return finish(false, tr("The folder does not exist: %1").arg(QFileInfo(path).path()));

    BasemapTileSource::Layer layer;
    layer.urlTemplate = onlineTerrainSource().path;
    layer.maxZoom = plan.zoom;
    layer.heights = TerrainTileSource::webHeights;
    m_web = std::make_unique<BasemapTileSource>();
    m_web->setLayers({layer});
    connect(m_web.get(), &BasemapTileSource::tileReady, this, &OnlineTerrainRaster::fetch,
            Qt::QueuedConnection);
    m_failures = 0;
    m_sinceTile.start();
    m_again.start();
    emit progressed(0);
    fetch();
}

void OnlineTerrainRaster::cancel()
{
    m_running = false;
    m_writing = false;
    if (m_canceled)
        m_canceled->store(true);
    m_writer.waitForFinished(); // At most one block of rows.
    m_again.stop();
    m_web.reset();
    m_tiles.clear();
}

void OnlineTerrainRaster::fetch()
{
    if (!m_running || !m_web)
        return;
    const qsizetype before = m_tiles.size();
    for (const TileId &tile : m_plan.tiles) {
        if (m_tiles.contains(tile))
            continue;
        std::shared_ptr<const TileImage> image = m_web->tileImage(tile, true);
        if (!image)
            continue;
        if (image->heights.empty())
            return finish(false, m_plan.zoom > TerrainTileSource::kWebMaxZoom
                                     ? tr("Mapterhorn has no terrain this fine for part of the "
                                          "area. Choose coarser detail. Nothing was saved.")
                                     : tr("Mapterhorn has no terrain for part of the area. Nothing "
                                          "was saved."));
        m_tiles.insert(tile, std::move(image)); // Held here: the source drops older ones.
    }
    m_web->endFrame();
    if (m_tiles.size() > before) {
        m_sinceTile.start();
        m_failures = m_web->counters().networkFailures;
        emit progressed(int(kFetchedPercent * m_tiles.size() / qsizetype(m_plan.tiles.size())));
    }
    if (m_tiles.size() == qsizetype(m_plan.tiles.size()))
        write();
    else if (m_sinceTile.elapsed() > kGiveUpMs && m_web->counters().networkFailures > m_failures)
        finish(false, tr("Mapterhorn cannot be reached. Nothing was saved."));
}

void OnlineTerrainRaster::write()
{
    m_again.stop();
    m_web.reset();
    m_writing = true;
    m_canceled = std::make_shared<std::atomic_bool>(false);
    m_writer.setFuture(QtConcurrent::run([plan = m_plan, tiles = std::exchange(m_tiles, {}),
                                          wkt = m_wkt, add = m_addMeters, path = m_path,
                                          canceled = m_canceled](QPromise<QString> &promise) {
        promise.setProgressRange(0, 100);
        promise.addResult(
            writeRaster(plan, tiles, wkt, add, path, *canceled,
                        [&promise](int percent) { promise.setProgressValue(percent); }));
    }));
}

void OnlineTerrainRaster::finish(bool saved, const QString &message)
{
    m_running = false;
    m_writing = false;
    m_again.stop();
    m_web.reset(); // Never inside its signal: fetch() is queued.
    m_tiles.clear();
    emit finished(saved, message);
}

} // namespace openswmmvis::scene
