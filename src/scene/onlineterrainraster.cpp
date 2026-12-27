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
#include <QFileInfo>
#include <QPromise>
#include <QtConcurrent>

#include <cpl_string.h>
#include <cpl_vsi.h>
#include <gdal_priv.h>
#include <gdal_utils.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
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

/*! \brief The project's terrain on the cells of a plan. */
struct Resampled {
    GDALDatasetUniquePtr file;
    GDALDatasetUniquePtr cells; ///< Reads \ref file as it is read itself; NaN without data.
};

Resampled resample(const TerrainSource &terrain, const OnlineRasterPlan &plan, const QString &wkt)
{
    Resampled out;
    out.file.reset(GDALDataset::Open(terrain.path.toUtf8().constData(),
                                     GDAL_OF_RASTER | GDAL_OF_READONLY));
    if (!out.file)
        return out;
    CPLStringList arguments;
    const auto add = [&arguments](const QString &argument) {
        arguments.AddString(argument.toUtf8().constData());
    };
    const auto number = [](double value) { return QString::number(value, 'g', 17); };
    for (const char *fixed : {"-of", "VRT", "-ot", "Float32", "-r", "bilinear", "-dstnodata", "nan",
                              "-novshift", "-et", "0.01", "-b"})
        arguments.AddString(fixed);
    add(QString::number(terrain.band));
    if (!out.file->GetSpatialRef()) { // As the 3D ground takes it.
        arguments.AddString("-s_srs");
        arguments.AddString("EPSG:4326");
    }
    arguments.AddString("-t_srs");
    add(wkt);
    arguments.AddString("-te");
    for (const double edge : {plan.left, plan.top - plan.rows * plan.cell,
                              plan.left + plan.columns * plan.cell, plan.top})
        add(number(edge));
    arguments.AddString("-ts");
    add(QString::number(plan.columns));
    add(QString::number(plan.rows));
    GDALWarpAppOptions *options = GDALWarpAppOptionsNew(arguments.List(), nullptr);
    GDALDatasetH file = GDALDataset::ToHandle(out.file.get());
    if (options)
        out.cells.reset(
            GDALDataset::FromHandle(GDALWarp("", nullptr, 1, &file, options, nullptr)));
    GDALWarpAppOptionsFree(options);
    return out;
}

/*! \brief Why part of an area cannot be saved. */
QString noTerrain(int zoom)
{
    return zoom > TerrainTileSource::kWebMaxZoom
               ? OnlineTerrainRaster::tr("Mapterhorn has no terrain this fine for part of the "
                                         "area. Choose coarser detail. Nothing was saved.")
               : OnlineTerrainRaster::tr("Mapterhorn has no terrain for part of the area. Nothing "
                                         "was saved.");
}

/*! \brief What the file says about itself (its TIFF and GDAL tags). */
void describe(GDALDataset *out, const OnlineRasterPlan &plan, double addMeters,
              const TerrainSource &terrain)
{
    const QDateTime now = QDateTime::currentDateTime();
    const bool filled = !terrain.path.isEmpty();
    const QString added = addMeters == 0.0
                              ? QString()
                              : QStringLiteral(" %1 m was added to every %2height.")
                                    .arg(addMeters)
                                    .arg(filled ? QStringLiteral("online ") : QString());
    const QString what =
        filled ? QStringLiteral("%1, resampled, with online terrain from Mapterhorn in its gaps")
                     .arg(terrain.name)
               : QStringLiteral("Online terrain from Mapterhorn");
    const QString about =
        QStringLiteral(
            "%1, zoom %2, downloaded %3. Heights in meters.%4 "
            "For rough models only: much of the world is a 30 m surface model, with "
            "buildings and trees, and heights may be meters off another datum.")
            .arg(what)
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
    if (filled)
        tag("ONLINE_TERRAIN_FILLS", terrain.name);
}

/*! \brief Whether \p path names a file, on disk or in GDAL's memory (/vsimem/). */
bool exists(const QString &path)
{
    VSIStatBufL stat;
    return VSIStatL(path.toUtf8().constData(), &stat) == 0;
}

/*! \brief Writes the raster to a partial file and renames it. \return What went wrong. */
QString writeRaster(const OnlineRasterPlan &plan, const TerrainTileSource::WebTiles &tiles,
                    const QString &wkt, double addMeters, const QString &path,
                    const TerrainSource &terrain, const std::atomic_bool &canceled,
                    const std::function<void(int)> &progress)
{
    const QString cannot = OnlineTerrainRaster::tr("The file cannot be written: %1").arg(path);
    GDALAllRegister();
    Resampled own;
    if (!terrain.path.isEmpty()) {
        own = resample(terrain, plan, wkt);
        if (!own.cells)
            return OnlineTerrainRaster::tr("The project's terrain cannot be read: %1")
                .arg(terrain.path);
    }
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
    describe(out, plan, addMeters, terrain);

    const SpatialReferenceSystem srs(wkt, nullptr);
    const GeoFrame frame(&srs); // This thread's own: its PROJ objects are not shared.
    const size_t columns = size_t(plan.columns);
    std::vector<double> lon0, lat0, lon1, lat1;
    std::vector<double> lon(columns), lat(columns);
    std::vector<float> block(columns * kBlock);
    QVector<double> z;
    QVector<double> online; // The block's heights, with the rows that its blend looks at.
    QVector<double> mine;
    bool holes = false;
    ok = ok && rowPositions(plan, frame, 0.0, lon1, lat1);
    for (int top = 0; ok && !holes && !canceled && top < plan.rows; top += kBlock) {
        const int rows = std::min(kBlock, plan.rows - top);
        const int above = own.cells ? std::min(TerrainTileSource::kApronCells, top) : 0;
        const int below =
            own.cells ? std::min(TerrainTileSource::kApronCells, plan.rows - top - rows) : 0;
        online.fill(std::numeric_limits<double>::quiet_NaN(),
                    qsizetype(above + rows + below) * plan.columns);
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
            double *to = &online[qsizetype(above + r) * plan.columns];
            for (size_t c = 0; c < columns; ++c)
                to[c] = z[qsizetype(c)] + addMeters;
        }
        if (ok && own.cells) {
            mine.resize(online.size());
            ok = own.cells->GetRasterBand(1)->RasterIO(
                     GF_Read, 0, top - above, plan.columns, above + rows + below, mine.data(),
                     plan.columns, above + rows + below, GDT_Float64, 0, 0) == CE_None;
            for (double &height : mine)
                height *= terrain.metersPerUnit;
            TerrainTileSource::fillGaps(mine, online, plan.columns);
            online.swap(mine);
        }
        const double *from = &online[qsizetype(above) * plan.columns];
        for (size_t k = 0; k < columns * size_t(rows); ++k) {
            block[k] = float(from[k]);
            holes = holes || !std::isfinite(block[k]);
        }
        ok = ok && band->RasterIO(GF_Write, 0, top, plan.columns, rows, block.data(), plan.columns,
                                  rows, GDT_Float32, 0, 0) == CE_None;
        progress(int(100.0 * (top + rows) / plan.rows));
    }
    ok = GDALClose(out) == CE_None && ok;
    if (!ok || holes || canceled || exists(path) ||
        VSIRename(partial.toUtf8().constData(), path.toUtf8().constData()) != 0) {
        VSIUnlink(partial.toUtf8().constData());
        return holes ? noTerrain(plan.zoom) : cannot;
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

MapExtent grownByMeters(const MapExtent &area, double meters, const GeoFrame &frame)
{
    const auto grown = [&area](double by) {
        return MapExtent(area.xMin() - by, area.yMin() - by, area.xMax() + by, area.yMax() + by);
    };
    // Map units in a meter on the ground at the area.
    const OnlineRasterPlan here = planOnlineRaster(grown(1.0 / frame.metersPerUnit()), frame, 0);
    if (!(here.cellMeters > 0.0))
        return area;
    return grown(meters * here.cell / here.cellMeters);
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
                                const QString &path, const TerrainSource &terrain)
{
    cancel();
    m_plan = plan;
    m_wkt = wkt;
    m_addMeters = addMeters;
    m_path = path;
    m_terrain = terrain;
    m_running = true;
    if (!plan.problem.isEmpty())
        return finish(false, plan.problem);
    if (exists(path))
        return finish(false, tr("%1 exists. Choose another name.").arg(QFileInfo(path).fileName()));
    if (!path.startsWith(QLatin1String("/vsimem/")) && !QFileInfo(path).dir().exists())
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
        if (image->heights.empty() && m_terrain.path.isEmpty()) // Else the project's may cover it.
            return finish(false, noTerrain(m_plan.zoom));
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
                                          terrain = m_terrain,
                                          canceled = m_canceled](QPromise<QString> &promise) {
        promise.setProgressRange(0, 100);
        promise.addResult(
            writeRaster(plan, tiles, wkt, add, path, terrain, *canceled,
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
