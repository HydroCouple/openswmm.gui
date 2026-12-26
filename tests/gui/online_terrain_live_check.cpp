/**
 * @file      online_terrain_live_check.cpp
 * @brief     Online terrain against the real service (plan 2026-12-19, step 5): run by hand.
 * @details   Uses the internet and the native display, so it is labeled "capture" and the gui suite
 *            never runs it:
 *              QT_QPA_PLATFORM=cocoa ctest --test-dir build -R online_terrain_live_check
 *            It asks the service for tiles at public places only.
 *            - places: scene_network.inp moved to Bellinge, Salt Lake City and Nairobi; the flat
 *              plane with the question, then online terrain; the time to the first relief.
 *            - unreachable: a closed port on this machine stands for a network that is off.
 *            - cities: heights.json holds the sampled heights of one tile at each of seven cities;
 *              tests/gui/data/online_terrain/compare_heights.py decodes the same tiles with another
 *              reader and compares.
 *            - beyondTheTerrain: a crop of SWMMVIS_LIVE_DEM (a raster that covers Bellinge, such as
 *              output_SRTMGL1.tif) as the project's terrain, with online terrain around it: in the
 *              3D view and saved as one raster, whose heights are compared by number with the
 *              crop's inside it and with a raster of online terrain only around it. Skipped
 *              without that variable.
 *            - frames: frame times of the online ground and of a DEM made of the same tile, by
 *              turns.
 *            Everything is written to tests/output/globe3d/online/live.
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "core/preferencesmanager.h"
#include "layers/gisrasterlayer.h"
#include "map/mapcanvas.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "project/openswmmvisworkspace.h"
#include "scene/globesceneitem.h"
#include "scene/globeview.h"
#include "scene/losslesswebp.h"
#include "scene/onlineterrainraster.h"
#include "scene/scenecameramodel.h"
#include "scene/terraindisplaymodel.h"
#include "scene/terraintilesource.h"
#include "scene/tilepyramid.h"
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/onlineterrainrasterdialog.h"
#include "ui/widgets/onlineterrainprompt.h"
#include "ui/widgets/viewreadout.h"

#include <cpl_string.h>
#include <gdal_priv.h>
#include <gdal_utils.h>
#include <ogr_spatialref.h>

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

using namespace openswmmvis::scene;
using Choice = PreferencesManager::OnlineTerrain;

namespace
{

constexpr double kHalfWorld = 20037508.342789244; ///< EPSG:3857.

QString output(const QString &name)
{
    const QString dir = QStringLiteral(SWMMVIS_ONLINE_TEST_OUTPUT) + QStringLiteral("/live");
    QDir().mkpath(dir);
    return QDir(dir).filePath(name);
}

/*! \brief A raster's first band, read whole, with its no-data cells as NaN. */
struct Band {
    int columns = 0;
    int rows = 0;
    double gt[6] = {};
    std::string wkt;
    std::vector<float> values;

    explicit Band(const QString &path)
    {
        const GDALDatasetUniquePtr file(
            GDALDataset::Open(qUtf8Printable(path), GDAL_OF_RASTER | GDAL_OF_READONLY));
        if (!file || file->GetGeoTransform(gt) != CE_None)
            return;
        columns = file->GetRasterXSize();
        rows = file->GetRasterYSize();
        wkt = file->GetProjectionRef();
        GDALRasterBand *band = file->GetRasterBand(1);
        values.resize(size_t(columns) * rows);
        if (band->RasterIO(GF_Read, 0, 0, columns, rows, values.data(), columns, rows, GDT_Float32,
                           0, 0) != CE_None) {
            values.clear();
            return;
        }
        int hasNoData = 0;
        const double noData = band->GetNoDataValue(&hasNoData);
        if (hasNoData)
            for (float &v : values)
                if (v == float(noData))
                    v = std::nanf("");
    }
    [[nodiscard]] bool ok() const { return !values.empty(); }
    [[nodiscard]] double at(int column, int row) const
    {
        return values[size_t(row) * columns + column];
    }
    /*! \brief Between the four nearest pixel centers, as GDALWarp's bilinear; NaN outside. */
    [[nodiscard]] double bilinear(double x, double y) const
    {
        const double px = (x - gt[0]) / gt[1] - 0.5;
        const double py = (y - gt[3]) / gt[5] - 0.5;
        const int c = int(std::floor(px));
        const int r = int(std::floor(py));
        if (c < 0 || r < 0 || c + 1 >= columns || r + 1 >= rows)
            return std::nan("");
        const double fx = px - c, fy = py - r;
        return (at(c, r) * (1.0 - fx) + at(c + 1, r) * fx) * (1.0 - fy) +
               (at(c, r + 1) * (1.0 - fx) + at(c + 1, r + 1) * fx) * fy;
    }
};

bool writeJson(const QString &name, const QJsonObject &json)
{
    QFile file(output(name));
    return file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(json).toJson()) > 0;
}

double mercatorY(double lat)
{
    return std::asinh(std::tan(lat * kDegree)) / std::numbers::pi * kHalfWorld;
}

/*! \brief scene_network.inp moved so that its junction J1 is at (lon, lat). */
QString modelAt(const QString &name, double lon, double lat)
{
    QFile in(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
                 .filePath(QStringLiteral("scene_network.inp")));
    if (!in.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    const double dx = lon / 180.0 * kHalfWorld - 1161000.0;
    const double dy = mercatorY(lat) - 7430000.0;
    static const QRegularExpression row(QStringLiteral("^(\\S+)\\s+(116\\d{4})\\s+(74\\d{5})$"));
    QString text;
    while (!in.atEnd()) {
        QString line = QString::fromUtf8(in.readLine()).trimmed();
        if (const auto m = row.match(line); m.hasMatch())
            line = QStringLiteral("%1 %2 %3")
                       .arg(m.captured(1))
                       .arg(m.captured(2).toDouble() + dx, 0, 'f', 2)
                       .arg(m.captured(3).toDouble() + dy, 0, 'f', 2);
        text += line + QLatin1Char('\n');
    }
    const QString path = output(name + QStringLiteral(".inp"));
    QFile out(path);
    return out.open(QIODevice::WriteOnly) && out.write(text.toUtf8()) > 0 ? path : QString();
}

struct Window {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    GlobeView *globe = nullptr;

    bool open(const QString &model)
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window = new SWMMVisProjectWindow(ws, model, nullptr);
        QList<QString> warnings, errors;
        if (model.isEmpty() || !window->loadModel(warnings, errors))
            return false;
        window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        window->resize(1200, 800);
        window->show();
        if (!QTest::qWaitForWindowExposed(window))
            return false;
        globe = window->globeView();
        return globe && globe->frame() && globe->frame()->isGlobe();
    }
    /*! \brief Looks over the model from \p range meters. */
    void look(double range, double heading = 318.0, double tilt = 70.0)
    {
        globe->camera()->lookAt(globe->camera()->target(), range, heading, tilt);
        globe->setCameraOwned();
    }
    /*! \brief Waits until every tile drawn has its own heights. */
    bool settle(int timeoutMs = 30000)
    {
        GlobeSceneItem *item = globe->sceneItem();
        QElapsedTimer clock;
        for (clock.start(); clock.elapsed() < timeoutMs;) {
            item->update();
            QTest::qWait(50);
            const GlobeRenderer::Stats s = item->lastStats();
            if (s.tilesSelected > 0 && s.heightTilesOwn == s.tilesSelected && !s.pending)
                return true;
        }
        return false;
    }
    ~Window()
    {
        delete window;
        delete ws;
    }
};

double median(std::vector<double> v)
{
    if (v.empty())
        return 0.0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

} // namespace

class OnlineTerrainLiveCheck : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMOnlineTerrainLive"));
        QCoreApplication::setApplicationName(QStringLiteral("OnlineTerrainLive"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           output(QStringLiteral("settings")));
        QSettings().clear();
    }
    void init() { PreferencesManager::instance()->setOnlineTerrain(Choice::Ask); }
    void cleanup() { setOnlineTerrainAddressForTests({}); }

    void places_data()
    {
        QTest::addColumn<double>("lon");
        QTest::addColumn<double>("lat");
        QTest::addColumn<double>("low"); ///< The ground there, roughly.
        QTest::addColumn<double>("high");
        QTest::newRow("bellinge") << 10.32 << 55.34 << 0.0 << 60.0;
        QTest::newRow("salt_lake_city") << -111.85 << 40.78 << 1280.0 << 1900.0;
        QTest::newRow("nairobi") << 36.82 << -1.29 << 1600.0 << 1800.0;
    }

    void places()
    {
        QFETCH(double, lon);
        QFETCH(double, lat);
        QFETCH(double, low);
        QFETCH(double, high);
        const QString name = QString::fromUtf8(QTest::currentDataTag());
        Window w;
        QVERIFY(w.open(modelAt(name, lon, lat)));
        w.window->offerOnlineTerrain();
        QVERIFY(w.globe->onlineTerrainPrompt()->isVisible());
        w.look(6000.0);
        QTest::qWait(500);
        QVERIFY(w.window->grab().save(output(name + QStringLiteral("_asks.png"))));
        QVERIFY(!w.globe->showsOnlineTerrain());

        QElapsedTimer clock;
        clock.start();
        QTest::mouseClick(w.globe->onlineTerrainPrompt()->showButton(), Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(w.globe->showsOnlineTerrain(), 30000);
        const qint64 first = clock.elapsed();
        QVERIFY(w.settle());
        const qint64 all = clock.elapsed();
        const double ground = w.globe->heightField().heightAt(lon, lat);
        QVERIFY2(ground > low && ground < high, qPrintable(QString::number(ground)));
        QVERIFY(w.window->grab().save(output(name + QStringLiteral("_online.png"))));
        QString error;
        const QPixmap picture = w.window->canvas()->captureMap(&error);
        QVERIFY2(!picture.isNull(), qPrintable(error));
        QVERIFY(picture.save(output(name + QStringLiteral("_exported.png"))));
        m_places[name] = QJsonObject{{QStringLiteral("groundMeters"), ground},
                                     {QStringLiteral("firstReliefMs"), first},
                                     {QStringLiteral("everyTileMs"), all}};
        QVERIFY(writeJson(QStringLiteral("places.json"), m_places));
    }

    void unreachable()
    {
        setOnlineTerrainAddressForTests(QStringLiteral("http://127.0.0.1:9/{z}/{x}/{y}.webp"));
        PreferencesManager::instance()->setOnlineTerrain(Choice::Always);
        Window w;
        QVERIFY(w.open(modelAt(QStringLiteral("bellinge"), 10.32, 55.34)));
        w.window->offerOnlineTerrain();
        w.look(6000.0);
        QTRY_VERIFY_WITH_TIMEOUT(w.globe->onlineTerrainUnavailable(), 30000);
        QTest::qWait(300);
        QVERIFY(w.window->grab().save(output(QStringLiteral("unreachable.png"))));
    }

    void cities()
    {
        const struct {
            const char *name;
            double lon, lat;
        } kCities[] = {{"Odense", 10.39, 55.40},  {"Salt Lake City", -111.89, 40.76},
                       {"Nairobi", 36.82, -1.29}, {"Zurich", 8.54, 47.38},
                       {"Tokyo", 139.69, 35.69},  {"Sao Paulo", -46.63, -23.55},
                       {"Amsterdam", 4.90, 52.37}};
        TerrainTileSource source;
        source.setSource(onlineTerrainSource());
        QJsonArray out;
        for (const auto &city : kCities) {
            const TileId tile = TilePyramid::tileAt(city.lon, city.lat, 15);
            std::shared_ptr<const HeightTile> heights;
            QElapsedTimer clock;
            for (clock.start(); !heights && clock.elapsed() < 30000; QTest::qWait(25)) {
                heights = source.heightTile(tile, true);
                source.endFrame();
            }
            QVERIFY2(heights && heights->anyValid, city.name);
            const TileBounds b = TilePyramid::bounds(tile);
            const double north = std::asinh(std::tan(b.north * kDegree));
            const double south = std::asinh(std::tan(b.south * kDegree));
            const double n = HeightTile::kSize - 1;
            QJsonArray samples;
            for (int j = 0; j < HeightTile::kSize; j += 4)
                for (int i = 0; i < HeightTile::kSize; i += 4)
                    samples.append(
                        QJsonArray{b.west + i / n * (b.east - b.west),
                                   std::atan(std::sinh(north + j / n * (south - north))) / kDegree,
                                   double(heights->height(i, j))});
            out.append(QJsonObject{{QStringLiteral("city"), QLatin1String(city.name)},
                                   {QStringLiteral("samples"), samples}});
        }
        QVERIFY(writeJson(QStringLiteral("heights.json"),
                          {{QStringLiteral("zoom"), 12}, {QStringLiteral("cities"), out}}));
    }

    /*! \brief Save Online Terrain as Raster around two models, and the cells that
     *  compare_heights.py checks against Pillow's reading of the same tiles. */
    void savedRasters()
    {
        QJsonObject out;
        const std::unique_ptr<SpatialReferenceSystem> srs(
            SpatialReferenceSystem::fromAuthCode(QStringLiteral("EPSG"), 3857));
        const GeoFrame frame(srs.get());
        const struct {
            const char *name;
            double lon, lat;
            int zoom;
            bool there; ///< The service has tiles this fine.
        } kAreas[] = {{"bellinge", 10.32, 55.34, 12, true},
                      {"bellinge", 10.32, 55.34, 14, true},
                      {"nairobi", 36.82, -1.29, 12, true},
                      {"nairobi", 36.82, -1.29, 14, false}};
        for (const auto &area : kAreas) {
            const QString name =
                QStringLiteral("%1_z%2").arg(QLatin1String(area.name)).arg(area.zoom);
            const QString path = output(name + QStringLiteral(".tif"));
            QFile::remove(path);
            double x = 0.0, y = 0.0;
            QVERIFY(frame.geodeticToCanvas(area.lon, area.lat, x, y));
            const OnlineRasterPlan plan = planOnlineRaster(
                MapExtent(x - 4000.0, y - 4000.0, x + 4000.0, y + 4000.0), frame, area.zoom);
            QVERIFY2(plan.problem.isEmpty(), qPrintable(plan.problem));
            OnlineTerrainRaster raster;
            QSignalSpy finished(&raster, &OnlineTerrainRaster::finished);
            QElapsedTimer clock;
            clock.start();
            raster.start(plan, srs->toWkt(), 0.0, path);
            QVERIFY(!finished.isEmpty() || finished.wait(120000));
            const bool saved = finished.first().at(0).toBool();
            out[name] = QJsonObject{{QStringLiteral("saved"), saved},
                                    {QStringLiteral("message"), finished.first().at(1).toString()},
                                    {QStringLiteral("ms"), clock.elapsed()},
                                    {QStringLiteral("tiles"), int(plan.tiles.size())},
                                    {QStringLiteral("cellMeters"), plan.cellMeters},
                                    {QStringLiteral("columns"), plan.columns},
                                    {QStringLiteral("rows"), plan.rows},
                                    {QStringLiteral("bytes"), QFileInfo(path).size()}};
            QVERIFY(writeJson(QStringLiteral("rasters.json"), out));
            QVERIFY2(saved == area.there, qPrintable(finished.first().at(1).toString()));
            QCOMPARE(QFile::exists(path), area.there);
            if (!saved)
                continue;
            GDALAllRegister();
            auto *file = static_cast<GDALDataset *>(GDALOpen(qUtf8Printable(path), GA_ReadOnly));
            QVERIFY(file);
            QJsonArray samples;
            for (int j = 0; j < 20; ++j)
                for (int i = 0; i < 20; ++i) {
                    const int column = i * (plan.columns - 1) / 19;
                    const int row = j * (plan.rows - 1) / 19;
                    float z = 0.0f;
                    QCOMPARE(file->GetRasterBand(1)->RasterIO(GF_Read, column, row, 1, 1, &z, 1, 1,
                                                              GDT_Float32, 0, 0),
                             CE_None);
                    double lon = 0.0, lat = 0.0;
                    QVERIFY(frame.canvasToGeodetic(plan.left + (column + 0.5) * plan.cell,
                                                   plan.top - (row + 0.5) * plan.cell, lon, lat));
                    samples.append(QJsonArray{lon, lat, double(z)});
                }
            GDALClose(file);
            QVERIFY(writeJson(QStringLiteral("raster_heights_%1.json").arg(name),
                              {{QStringLiteral("zoom"), area.zoom},
                               {QStringLiteral("cities"),
                                QJsonArray{QJsonObject{{QStringLiteral("city"), name},
                                                       {QStringLiteral("samples"), samples}}}}}));
        }
    }

    void beyondTheTerrain()
    {
        const QString dem = qEnvironmentVariable("SWMMVIS_LIVE_DEM");
        if (dem.isEmpty())
            QSKIP("SWMMVIS_LIVE_DEM is not set");
        const double lon = 10.32, lat = 55.34, half = 1500.0;
        GDALAllRegister();
        // The project's terrain: 3 km around the model.
        const QString survey = output(QStringLiteral("survey.tif"));
        const GDALDatasetUniquePtr whole(
            GDALDataset::Open(qUtf8Printable(dem), GDAL_OF_RASTER | GDAL_OF_READONLY));
        QVERIFY(whole);
        // In degrees, whatever the raster's own coordinate system is.
        const double north = half / 111320.0;
        const double east = north / std::cos(lat * kDegree);
        CPLStringList arguments;
        arguments.AddString("-projwin_srs");
        arguments.AddString("EPSG:4326");
        arguments.AddString("-projwin");
        for (const double edge : {lon - east, lat + north, lon + east, lat - north})
            arguments.AddString(qUtf8Printable(QString::number(edge, 'f', 6)));
        GDALTranslateOptions *options = GDALTranslateOptionsNew(arguments.List(), nullptr);
        const GDALDatasetH crop = GDALTranslate(
            qUtf8Printable(survey), GDALDataset::ToHandle(whole.get()), options, nullptr);
        GDALTranslateOptionsFree(options);
        QVERIFY(crop);
        GDALClose(crop);

        Window w;
        QVERIFY(w.open(modelAt(QStringLiteral("bellinge"), lon, lat)));
        auto *layer = new GISRasterLayer(survey, w.ws);
        w.window->canvas()->addLayer(layer, false);
        w.window->setActiveTerrain(layer, false);
        layer->setVisible(false); // The ground itself, without its colors.
        TerrainDisplayModel *ground = w.window->terrainDisplay();
        QCOMPARE(ground->heightSource(), HeightSource::Terrain);
        w.look(9000.0, 318.0, 60.0);
        QVERIFY(w.settle());
        QVERIFY(!w.globe->showsOnlineTerrain());
        QVERIFY(w.window->grab().save(output(QStringLiteral("beyond_off.png"))));
        QElapsedTimer clock;
        clock.start();
        ground->setOnlineBeyond(true);
        QTRY_VERIFY_WITH_TIMEOUT(w.globe->showsOnlineTerrain(), 30000);
        const qint64 first = clock.elapsed();
        QTRY_VERIFY_WITH_TIMEOUT(w.settle(1000), 30000);
        QTest::qWait(2000); // For the finer tiles, seen in the picture only.
        QVERIFY(w.window->grab().save(output(QStringLiteral("beyond_on.png"))));

        const GeoFrame map(w.window->canvas()->canvasSRS());
        double x = 0.0, y = 0.0;
        QVERIFY(map.geodeticToCanvas(lon, lat, x, y));
        const OnlineRasterPlan plan = planOnlineRaster(
            MapExtent(x - 6000.0, y - 6000.0, x + 6000.0, y + 6000.0), map, 12);
        QVERIFY2(plan.problem.isEmpty(), qPrintable(plan.problem));
        const QString path = output(QStringLiteral("beyond_filled.tif"));
        QFile::remove(path);
        OnlineTerrainRaster raster;
        QSignalSpy finished(&raster, &OnlineTerrainRaster::finished);
        clock.start();
        raster.start(plan, w.window->canvas()->canvasSRS()->toWkt(), 0.0, path, ground->source());
        QVERIFY(!finished.isEmpty() || finished.wait(120000));
        QVERIFY2(finished.first().at(0).toBool(), qPrintable(finished.first().at(1).toString()));
        const qint64 saved = clock.elapsed();

        // The same area of online terrain only.
        const QString onlinePath = output(QStringLiteral("beyond_online.tif"));
        QFile::remove(onlinePath);
        OnlineTerrainRaster onlineOnly;
        QSignalSpy onlineFinished(&onlineOnly, &OnlineTerrainRaster::finished);
        onlineOnly.start(plan, w.window->canvas()->canvasSRS()->toWkt(), 0.0, onlinePath);
        QVERIFY(!onlineFinished.isEmpty() || onlineFinished.wait(120000));
        QVERIFY2(onlineFinished.first().at(0).toBool(),
                 qPrintable(onlineFinished.first().at(1).toString()));
        const Band filled(path), online(onlinePath), own(survey);
        QVERIFY(filled.ok() && online.ok() && own.ok());
        QCOMPARE(filled.columns, online.columns);
        QCOMPARE(filled.rows, online.rows);
        OGRSpatialReference degrees, ownSrs;
        degrees.importFromEPSG(4326);
        degrees.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        QCOMPARE(ownSrs.importFromWkt(own.wkt.c_str()), OGRERR_NONE);
        ownSrs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        const std::unique_ptr<OGRCoordinateTransformation> toOwn(
            OGRCreateCoordinateTransformation(&degrees, &ownSrs));
        QVERIFY(toOwn);
        // Away from the crop's edge, in degrees of latitude: where the two are blended, and where
        // the crop's edge was moved to the survey's pixels.
        const double apart = 10.0 * plan.cellMeters / 111320.0;
        int ownCells = 0, onlineCells = 0;
        double ownMax = 0.0, ownSum = 0.0, onlineMax = 0.0;
        for (int r = 0; r < filled.rows; ++r)
            for (int c = 0; c < filled.columns; ++c) {
                double cellLon = 0.0, cellLat = 0.0;
                if (!map.canvasToGeodetic(filled.gt[0] + (c + 0.5) * filled.gt[1],
                                          filled.gt[3] + (r + 0.5) * filled.gt[5], cellLon,
                                          cellLat))
                    continue;
                const double across =
                    std::max(std::abs(cellLon - lon) * std::cos(lat * kDegree),
                             std::abs(cellLat - lat));
                if (across < north - apart) {
                    double sx = cellLon, sy = cellLat;
                    const double expected =
                        toOwn->Transform(1, &sx, &sy) ? own.bilinear(sx, sy) : std::nan("");
                    if (!std::isfinite(expected))
                        continue; // The survey has no height there.
                    const double difference = std::abs(filled.at(c, r) - expected);
                    ownMax = std::max(ownMax, difference);
                    ownSum += difference;
                    ++ownCells;
                } else if (across > north + apart) {
                    onlineMax = std::max(onlineMax, std::abs(filled.at(c, r) - online.at(c, r)));
                    ++onlineCells;
                }
            }
        QVERIFY(writeJson(QStringLiteral("beyond.json"),
                          {{QStringLiteral("firstOnlineMs"), first},
                           {QStringLiteral("savedMs"), saved},
                           {QStringLiteral("columns"), plan.columns},
                           {QStringLiteral("rows"), plan.rows},
                           {QStringLiteral("ownCells"), ownCells},
                           {QStringLiteral("ownMaxDifferenceM"), ownMax},
                           {QStringLiteral("ownMeanDifferenceM"),
                            ownCells ? ownSum / ownCells : 0.0},
                           {QStringLiteral("onlineCells"), onlineCells},
                           {QStringLiteral("onlineMaxDifferenceM"), onlineMax}}));
        QVERIFY2(ownCells > 1000 && onlineCells > 1000, "too few cells to compare");
        QVERIFY2(ownMax < 0.25, qPrintable(QString::number(ownMax)));
        QVERIFY2(onlineMax < 0.01, qPrintable(QString::number(onlineMax)));
        w.window->setHasChanges(false);
    }

    /*! \brief The command in the main window, on the 2D map, with the service's finest detail. */
    void theCommand()
    {
        const QString model = modelAt(QStringLiteral("command"), 10.32, 55.34);
        QFile::remove(output(QStringLiteral("online_terrain.tif")));
        qputenv("SWMMVIS_OPEN_ON_STARTUP", model.toUtf8());
        SWMMVis app(nullptr);
        qunsetenv("SWMMVIS_OPEN_ON_STARTUP");
        app.resize(1400, 900);
        app.show();
        QTRY_COMPARE_WITH_TIMEOUT(app.findChildren<SWMMVisProjectWindow *>().size(), 1, 20000);
        auto *window = app.findChildren<SWMMVisProjectWindow *>().first();
        auto *command = app.findChild<QAction *>(QStringLiteral("actionSaveOnlineTerrain"));
        QTRY_VERIFY_WITH_TIMEOUT(command->isEnabled(), 20000);
        QTest::qWait(1000);
        QVERIFY(window->canvas()->captureMap().save(output(QStringLiteral("command_before.png"))));
        command->trigger();
        auto *dialog = app.findChild<openswmmvis::ui::OnlineTerrainRasterDialog *>();
        QVERIFY(dialog);
        auto *detail = dialog->findChild<QComboBox *>(QStringLiteral("onlineRasterDetail"));
        detail->setCurrentIndex(detail->findData(14));
        QTest::qWait(300);
        QVERIFY(dialog->grab().save(output(QStringLiteral("command_dialog.png"))));
        QTest::mouseClick(dialog->findChild<QPushButton *>(QStringLiteral("onlineRasterSave")),
                          Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!window->activeTerrainLayerPath().isEmpty(), 60000);
        QTest::qWait(2000);
        QVERIFY(window->canvas()->captureMap().save(output(QStringLiteral("command_after.png"))));
        QVERIFY(app.grab().save(output(QStringLiteral("command_window.png"))));
        window->setHasChanges(false); // closes without asking to save
    }

    void frames()
    {
        // The web tile under the model, as a raster of the same cells.
        const double lon = -111.85, lat = 40.78;
        const int z = 12;
        const int x = int((lon / 360.0 + 0.5) * (1 << z));
        const int y = int((0.5 - mercatorY(lat) / (2.0 * kHalfWorld)) * (1 << z));
        QNetworkAccessManager network;
        const std::unique_ptr<QNetworkReply> reply(network.get(
            QNetworkRequest(QUrl(onlineTerrainSource()
                                     .path.replace(QStringLiteral("{z}"), QString::number(z))
                                     .replace(QStringLiteral("{x}"), QString::number(x))
                                     .replace(QStringLiteral("{y}"), QString::number(y))))));
        QTRY_VERIFY_WITH_TIMEOUT(reply->isFinished(), 30000);
        const QImage image =
            decodeLosslessWebp(reply->readAll()).convertToFormat(QImage::Format_RGB32);
        QCOMPARE(image.size(), QSize(512, 512));
        std::vector<float> heights;
        for (int j = 0; j < 512; ++j)
            for (int i = 0; i < 512; ++i) {
                const QRgb c = image.pixel(i, j);
                heights.push_back(float(qRed(c) * 256.0 + qGreen(c) + qBlue(c) / 256.0 - 32768.0));
            }
        const double cell = 2.0 * kHalfWorld / (512.0 * (1 << z));
        double transform[6] = {-kHalfWorld + x * 512 * cell, cell, 0.0,
                               kHalfWorld - y * 512 * cell,  0.0,  -cell};
        const QString dem = output(QStringLiteral("same_tile.tif"));
        GDALAllRegister();
        GDALDataset *raster = GetGDALDriverManager()->GetDriverByName("GTiff")->Create(
            dem.toUtf8().constData(), 512, 512, 1, GDT_Float32, nullptr);
        QVERIFY(raster);
        raster->SetGeoTransform(transform);
        OGRSpatialReference srs;
        srs.importFromEPSG(3857);
        raster->SetSpatialRef(&srs);
        QCOMPARE(raster->GetRasterBand(1)->RasterIO(GF_Write, 0, 0, 512, 512, heights.data(), 512,
                                                    512, GDT_Float32, 0, 0),
                 CE_None);
        GDALClose(raster);

        Window w;
        QVERIFY(w.open(modelAt(QStringLiteral("salt_lake_city"), lon, lat)));
        auto *layer = new GISRasterLayer(dem, w.ws);
        w.window->canvas()->addLayer(layer, false);
        w.window->setActiveTerrain(layer, false);
        layer->setVisible(false); // its colors would be painted on one ground and not the other
        TerrainDisplayModel *ground = w.window->terrainDisplay();
        std::vector<double> record[2], gpu[2];
        GlobeSceneItem *item = w.globe->sceneItem();
        for (int round = 0; round < 6; ++round) {
            const int online = round % 2;
            ground->setHeightSource(online ? HeightSource::Online : HeightSource::Terrain);
            w.look(3000.0, 0.0, 65.0);
            QVERIFY(w.settle());
            int drawn = 0;
            const auto conn = connect(item, &GlobeSceneItem::frameRendered, this, [&] {
                const GlobeRenderer::Stats s = item->lastStats();
                if (++drawn > 10) {
                    record[online].push_back(s.recordMs);
                    if (s.gpuMs > 0.0)
                        gpu[online].push_back(s.gpuMs);
                }
                w.look(3000.0, drawn * 1.0, 65.0);
            });
            w.look(3000.0, 0.5, 65.0);
            QTRY_VERIFY_WITH_TIMEOUT(drawn >= 130, 30000);
            disconnect(conn);
        }
        QJsonObject out;
        for (const int online : {0, 1})
            out[online ? QStringLiteral("online") : QStringLiteral("sameTileDem")] =
                QJsonObject{{QStringLiteral("frames"), int(record[online].size())},
                            {QStringLiteral("recordCpuMsMedian"), median(record[online])},
                            {QStringLiteral("gpuMsMedian"), median(gpu[online])}};
        QVERIFY(writeJson(QStringLiteral("frames.json"), out));
    }

private:
    QJsonObject m_places;
};

QTEST_MAIN(OnlineTerrainLiveCheck)
#include "online_terrain_live_check.moc"
