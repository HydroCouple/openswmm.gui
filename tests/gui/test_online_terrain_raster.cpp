/**
 * @file      test_online_terrain_raster.cpp
 * @brief     Save Online Terrain as Raster (plan 2026-12-19): what is written equals the 3D ground,
 *            nothing is written when a tile is missing, and a 2D mesh can be made from it. With a
 *            terrain of the project (2026-12-20) the file is that terrain with its gaps filled; the
 *            area can be a box drawn on the map. The Terrain tab takes Mapterhorn as a DEM, and
 *            shows for any map on the Earth. A terrain profile without a raster reads Mapterhorn.
 * @details   Against a server on this machine (HeightTileServer); the internet is never used. The
 *            rasters, projects and settings are written to tests/output/globe3d/online/raster.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "heighttileserver.h"

#include "core/preferencesmanager.h"
#include "core/swmmunits.h"
#include "core/unitsystem.h"
#include "layers/gisrasterlayer.h"
#include "map/mapcanvas.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "map/tools/maptool.h"
#include "mesh/dtmraster.h"
#include "scene/geoframe.h"
#include "scene/globeview.h"
#include "scene/heightfield.h"
#include "scene/onlineterrainraster.h"
#include "scene/terraindisplaymodel.h"
#include "scene/terraintilesource.h"
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/meshgenerationdialog.h"
#include "ui/dialogs/onlineterrainrasterdialog.h"
#include "ui/dialogs/rasterprofileplotdialog.h"
#include "ui/toolbars/compacttoolbarcontroller.h"
#include "ui/toolbars/terraintoolbar.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMdiArea>
#include <QMessageBox>
#include <QPromise>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTest>
#include <QTimer>

#include <cpl_vsi.h>
#include <gdal_priv.h>

#include <cmath>
#include <memory>

using namespace openswmmvis::scene;
using openswmmvis::ui::CompactToolbarController;
using openswmmvis::ui::OnlineTerrainRasterDialog;

namespace
{

// Around scene_network.inp, south of Odense. Web Mercator meters.
constexpr double kX = 1147000.0;
constexpr double kY = 7430000.0;
const MapExtent kArea(kX, kY, kX + 4000.0, kY + 3000.0);

QString output(const QString &name)
{
    const QString dir = QStringLiteral(SWMMVIS_ONLINE_TEST_OUTPUT "/raster");
    QDir().mkpath(dir);
    return QDir(dir).filePath(name);
}

/*! \brief A path under the output folder that holds nothing yet. */
QString freshOutput(const QString &name)
{
    const QString path = output(name);
    for (const QString &suffix : {QString(), QStringLiteral(".partial"), QStringLiteral(".ovr"),
                                  QStringLiteral(".aux.xml")})
        QFile::remove(path + suffix);
    return path;
}

/*! \brief Hills a few kilometers wide: between two pixels the ground is straight within 1 cm. */
double hills(double lon, double lat)
{
    return 60.0 + 25.0 * std::sin(lon * 90.0) * std::cos(lat * 90.0);
}

QString wktOf(int epsg)
{
    const std::unique_ptr<SpatialReferenceSystem> srs(
        SpatialReferenceSystem::fromAuthCode(QStringLiteral("EPSG"), epsg));
    return srs->toWkt();
}

/*! \brief Saves and waits. \return What finished() said, or an empty pair when it never came. */
std::pair<bool, QString> save(const MapExtent &area, int epsg, int zoom, double addMeters,
                              const QString &path, int timeout = 20000,
                              const TerrainSource &terrain = {})
{
    const QString wkt = wktOf(epsg);
    const SpatialReferenceSystem srs(wkt, nullptr);
    const OnlineRasterPlan plan = planOnlineRaster(area, GeoFrame(&srs), zoom);
    if (!plan.problem.isEmpty())
        return {false, plan.problem};
    OnlineTerrainRaster raster;
    QSignalSpy finished(&raster, &OnlineTerrainRaster::finished);
    raster.start(plan, wkt, addMeters, path, terrain);
    if (finished.isEmpty() && !finished.wait(timeout))
        return {};
    return {finished.first().at(0).toBool(), finished.first().at(1).toString()};
}

/*! \brief The raster's height at a place, read as the mesher reads it. */
double heightAt(mesh::DTMRaster &raster, double x, double y)
{
    QVector<double> z;
    raster.sampleMany({QPointF(x, y)}, &z);
    return z.value(0, std::nan(""));
}

/*! \brief The project's own terrain: over the west half of kArea, in another coordinate system
 *  (EPSG:25832), in feet, at 5 m; a plane that rises to the east, 1 % up to its edge. */
struct OwnTerrain {
    static constexpr double kPixel = 5.0;
    static constexpr int kColumns = 800;
    static constexpr int kRows = 1000;

    SpatialReferenceSystem utm{wktOf(25832), nullptr};
    SpatialReferenceSystem mercator{wktOf(3857), nullptr};
    GeoFrame utmFrame{&utm};
    GeoFrame mapFrame{&mercator};
    double edge = 0.0; ///< The east edge's easting.
    TerrainSource source;

    bool make(const QString &name)
    {
        double north = 0.0;
        if (!toUtm(kX + 2000.0, kY + 1500.0, edge, north))
            return false;
        source.path = freshOutput(name);
        source.metersPerUnit = 0.3048;
        source.name = QStringLiteral("Survey");
        GDALDataset *ds = GetGDALDriverManager()->GetDriverByName("GTiff")->Create(
            qUtf8Printable(source.path), kColumns, kRows, 1, GDT_Float32, nullptr);
        if (!ds)
            return false;
        double transform[6] = {
            edge - kColumns * kPixel, kPixel, 0.0, north + kRows * kPixel / 2.0, 0.0, -kPixel};
        ds->SetGeoTransform(transform);
        ds->SetProjection(qUtf8Printable(wktOf(25832)));
        std::vector<float> row(kColumns);
        for (int c = 0; c < kColumns; ++c)
            row[size_t(c)] = float(meters(edge + (c + 0.5 - kColumns) * kPixel) / 0.3048);
        bool ok = true;
        for (int r = 0; r < kRows; ++r)
            ok = ok && ds->GetRasterBand(1)->RasterIO(GF_Write, 0, r, kColumns, 1, row.data(),
                                                      kColumns, 1, GDT_Float32, 0, 0) == CE_None;
        GDALClose(ds);
        return ok;
    }
    [[nodiscard]] double meters(double easting) const { return 200.0 + 0.01 * (easting - edge); }
    bool toUtm(double x, double y, double &east, double &north) const
    {
        double lon = 0.0, lat = 0.0;
        return mapFrame.canvasToGeodetic(x, y, lon, lat) &&
               utmFrame.geodeticToCanvas(lon, lat, east, north);
    }
};

} // namespace

class TestOnlineTerrainRaster : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void thePlanSaysWhatItTakes();
    void theRasterIsTheGroundShown_data();
    void theRasterIsTheGroundShown();
    void aFeetMapKeepsMeters();
    void aMissingTileWritesNothing_data();
    void aMissingTileWritesNothing();
    void anUnreachableServiceWritesNothing();
    void cancelLeavesNothing();
    void anExistingFileIsKept();
    void theProjectsTerrainIsFilled();
    void whatTheProjectCoversIsNotMissed();
    void aMeshIsMadeFromIt();
    void aMeshIsMadeFromADownload();
    void theDialogDownloadsOnlyOnSave();
    void theDialogOffersTheProjectsTerrain();
    void theCommandAddsTheLayer();
    void aBoxIsDrawnOnTheMap_data();
    void aBoxIsDrawnOnTheMap();
    void theTerrainTabTakesMapterhorn();
    void theTerrainTabComesWithAPlaceOnTheEarth();
    void aProfileWithoutARasterReadsMapterhorn_data();
    void aProfileWithoutARasterReadsMapterhorn();

private:
    static MeshGenerationDialog::PipelineResult meshOver(const QString &raster, double x, double y);

    std::unique_ptr<HeightTileServer> m_server;
};

void TestOnlineTerrainRaster::initTestCase()
{
    QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMOnlineTerrainTests"));
    QCoreApplication::setApplicationName(QStringLiteral("OnlineTerrainRaster"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       output(QStringLiteral("settings")));
    QSettings().clear();
    GDALAllRegister();
}

void TestOnlineTerrainRaster::init()
{
    m_server = std::make_unique<HeightTileServer>(hills);
    setOnlineTerrainAddressForTests(m_server->address());
}

void TestOnlineTerrainRaster::cleanup()
{
    setOnlineTerrainAddressForTests({});
    m_server.reset();
}

/*! \brief Cells as large as the service's pixels, enough tiles and not more, and areas that cannot
 *  be saved refused before anything is asked for. */
void TestOnlineTerrainRaster::thePlanSaysWhatItTakes()
{
    const SpatialReferenceSystem mercator(wktOf(3857), nullptr);
    const GeoFrame frame(&mercator);
    double lastCell = 0.0;
    for (int zoom : {14, 13, 12}) {
        const OnlineRasterPlan plan = planOnlineRaster(kArea, frame, zoom);
        QVERIFY2(plan.problem.isEmpty(), qPrintable(plan.problem));
        const double pixel = 2.0 * M_PI * GeoFrame::kSemiMajor / double(512 << zoom);
        QVERIFY(std::abs(plan.cell - pixel) < pixel * 0.005);
        QVERIFY2(plan.cellMeters < plan.cell * 0.6, "Web Mercator meters are not ground meters");
        QCOMPARE(plan.columns, int(std::ceil(4000.0 / plan.cell)));
        QCOMPARE(plan.rows, int(std::ceil(3000.0 / plan.cell)));
        const double tile = pixel * 512.0;
        const int across = int(std::ceil(4000.0 / tile)) + 1;
        const int down = int(std::ceil(3000.0 / tile)) + 1;
        QVERIFY(!plan.tiles.empty() && int(plan.tiles.size()) <= across * down);
        QVERIFY(plan.cellMeters > lastCell);
        lastCell = plan.cellMeters;
    }
    // US feet: a cell is as large on the ground, in feet. Boston, State Plane.
    const SpatialReferenceSystem feet(wktOf(2249), nullptr);
    const OnlineRasterPlan inFeet =
        planOnlineRaster(MapExtent(770000, 2950000, 780000, 2960000), GeoFrame(&feet), 12);
    QVERIFY2(inFeet.problem.isEmpty(), qPrintable(inFeet.problem));
    QVERIFY(std::abs(inFeet.cell * 0.3048006 - inFeet.cellMeters) < 0.01 * inFeet.cellMeters);

    // Too large, no area, and no place on the Earth.
    QVERIFY(!planOnlineRaster(MapExtent(0, 0, 5e6, 5e6), frame, 14).problem.isEmpty());
    QVERIFY(!planOnlineRaster(MapExtent(), frame, 12).problem.isEmpty());
    QVERIFY(!planOnlineRaster(kArea, GeoFrame(), 12).problem.isEmpty());
    QVERIFY(m_server->requests.isEmpty());
}

void TestOnlineTerrainRaster::theRasterIsTheGroundShown_data()
{
    QTest::addColumn<int>("zoom");
    QTest::newRow("as the 3D view") << 12;
    QTest::newRow("finer") << 13;
    QTest::newRow("finest") << 14;
}

/*! \brief The file's heights are the service's, and at the 3D view's detail those of its ground. */
void TestOnlineTerrainRaster::theRasterIsTheGroundShown()
{
    QFETCH(int, zoom);
    const QString path = freshOutput(QStringLiteral("ground_z%1.tif").arg(zoom));
    const auto [saved, message] = save(kArea, 3857, zoom, 0.0, path);
    QVERIFY2(saved, qPrintable(message));
    QCOMPARE(m_server->zooms(), QList<int>{zoom});
    QVERIFY(!QFile::exists(path + QStringLiteral(".partial")));

    mesh::DTMRaster raster;
    QVERIFY2(raster.open(path), qPrintable(raster.errorMsg()));
    const SpatialReferenceSystem srs(wktOf(3857), nullptr);
    const GeoFrame frame(&srs);
    double worst = 0.0;
    for (int j = 1; j < 30; ++j)
        for (int i = 1; i < 40; ++i) {
            const double x = kX + i * 100.0;
            const double y = kY + j * 100.0;
            double lon = 0.0, lat = 0.0;
            QVERIFY(frame.canvasToGeodetic(x, y, lon, lat));
            const double z = heightAt(raster, x, y);
            QVERIFY(std::isfinite(z));
            worst = std::max(worst, std::abs(z - hills(lon, lat)));
        }
    QVERIFY2(worst < 0.05, qPrintable(QStringLiteral("off by %1 m").arg(worst)));

    if (zoom != TerrainTileSource::kWebMaxZoom)
        return;
    TerrainTileSource ground;
    QVERIFY(ground.setSource(onlineTerrainSource()));
    double lon = 0.0, lat = 0.0;
    QVERIFY(frame.canvasToGeodetic(kX + 2000.0, kY + 1500.0, lon, lat));
    const TileId tile = TilePyramid::tileAt(
        lon, lat, TerrainTileSource::kWebMaxZoom + TerrainTileSource::kWebZoomStep);
    std::shared_ptr<const HeightTile> heights;
    QTRY_VERIFY_WITH_TIMEOUT(
        (heights = ground.heightTile(tile, true), ground.endFrame(), heights != nullptr), 20000);
    HeightField field;
    field.setProvider(&ground);
    field.setRelief(1.0, 0.0);
    const TileBounds b = TilePyramid::bounds(tile);
    int compared = 0;
    worst = 0.0;
    for (int j = 1; j < 16; ++j)
        for (int i = 1; i < 16; ++i) {
            const double atLon = b.west + (b.east - b.west) * i / 16.0;
            const double atLat = b.south + (b.north - b.south) * j / 16.0;
            double x = 0.0, y = 0.0;
            QVERIFY(frame.geodeticToCanvas(atLon, atLat, x, y));
            const double z = heightAt(raster, x, y);
            const std::optional<double> shown = field.groundAt(atLon, atLat);
            if (!std::isfinite(z) || !shown)
                continue;
            ++compared;
            worst = std::max(worst, std::abs(z - *shown));
        }
    QVERIFY(compared > 100);
    QVERIFY2(worst < 0.05, qPrintable(QStringLiteral("off the ground by %1 m").arg(worst)));
}

/*! \brief On a map in US feet the file's heights are still meters, SWMMVis reads them as meters,
 *  and the file says where they come from and what was added. */
void TestOnlineTerrainRaster::aFeetMapKeepsMeters()
{
    const QString path = freshOutput(QStringLiteral("feet_map.tif"));
    const MapExtent boston(770000, 2950000, 776000, 2956000);
    const auto [saved, message] = save(boston, 2249, 12, 3.25, path);
    QVERIFY2(saved, qPrintable(message));

    const SpatialReferenceSystem srs(wktOf(2249), nullptr);
    double lon = 0.0, lat = 0.0;
    QVERIFY(GeoFrame(&srs).canvasToGeodetic(773000, 2953000, lon, lat));
    mesh::DTMRaster raster;
    QVERIFY2(raster.open(path), qPrintable(raster.errorMsg()));
    QVERIFY(std::abs(heightAt(raster, 773000, 2953000) - (hills(lon, lat) + 3.25)) < 0.05);

    const GISRasterLayer layer(path);
    QCOMPARE(layer.detectVerticalUnit(), QStringLiteral("m"));
    QString about;
    for (const auto &[name, value] : layer.extendedMetadata())
        about += name + QStringLiteral(": ") + value + QLatin1Char('\n');
    for (const char *word : {"Mapterhorn", "Copernicus", "zoom 12", "3.25", "surface"})
        QVERIFY2(about.contains(QLatin1String(word)), qPrintable(about));
    // A raster that declares nothing is still read by its map's unit.
    const QString plain = freshOutput(QStringLiteral("feet_undeclared.tif"));
    {
        auto *source = static_cast<GDALDataset *>(GDALOpen(qUtf8Printable(path), GA_ReadOnly));
        auto *driver = GetGDALDriverManager()->GetDriverByName("GTiff");
        auto *copy = driver->Create(qUtf8Printable(plain), 4, 4, 1, GDT_Float32, nullptr);
        QVERIFY(source && copy);
        copy->SetProjection(source->GetProjectionRef());
        GDALClose(copy);
        GDALClose(source);
    }
    QCOMPARE(GISRasterLayer(plain).detectVerticalUnit(), QStringLiteral("ft"));
}

void TestOnlineTerrainRaster::aMissingTileWritesNothing_data()
{
    QTest::addColumn<int>("zoom");
    QTest::addColumn<bool>("garbage");
    QTest::newRow("no finer data here") << 14 << false;
    QTest::newRow("a hole") << 12 << false;
    QTest::newRow("not a tile") << 12 << true;
}

/*! \brief One tile of the area missing: no file, and the message says what to do. */
void TestOnlineTerrainRaster::aMissingTileWritesNothing()
{
    QFETCH(int, zoom);
    QFETCH(bool, garbage);
    const SpatialReferenceSystem srs(wktOf(3857), nullptr);
    const OnlineRasterPlan plan = planOnlineRaster(kArea, GeoFrame(&srs), zoom);
    const TileId last = plan.tiles.back();
    if (garbage)
        m_server->answer = HeightTileServer::Answer::Garbage;
    else
        m_server->missing = {QStringLiteral("/%1/%2/%3.webp").arg(last.z).arg(last.x).arg(last.y)};
    const QString path = freshOutput(QStringLiteral("missing.tif"));
    const auto [saved, message] = save(kArea, 3857, zoom, 0.0, path);
    QVERIFY(!saved);
    QVERIFY2(message.contains(QStringLiteral("Nothing was saved")), qPrintable(message));
    QCOMPARE(message.contains(QStringLiteral("coarser")), zoom > 12);
    QVERIFY(!QFile::exists(path) && !QFile::exists(path + QStringLiteral(".partial")));
}

void TestOnlineTerrainRaster::anUnreachableServiceWritesNothing()
{
    m_server->answer = HeightTileServer::Answer::Unavailable;
    const QString path = freshOutput(QStringLiteral("unreachable.tif"));
    const auto [saved, message] =
        save(kArea, 3857, 12, 0.0, path, OnlineTerrainRaster::kGiveUpMs * 2);
    QVERIFY(!saved);
    QVERIFY2(message.contains(QStringLiteral("cannot be reached")), qPrintable(message));
    QVERIFY(!QFile::exists(path) && !QFile::exists(path + QStringLiteral(".partial")));
}

void TestOnlineTerrainRaster::cancelLeavesNothing()
{
    m_server->answer = HeightTileServer::Answer::Nothing;
    const QString path = freshOutput(QStringLiteral("canceled.tif"));
    const QString wkt = wktOf(3857);
    const SpatialReferenceSystem srs(wkt, nullptr);
    OnlineTerrainRaster raster;
    QSignalSpy finished(&raster, &OnlineTerrainRaster::finished);
    raster.start(planOnlineRaster(kArea, GeoFrame(&srs), 12), wkt, 0.0, path);
    QTRY_VERIFY(!m_server->requests.isEmpty());
    QVERIFY(raster.isRunning());
    raster.cancel();
    QVERIFY(!raster.isRunning());
    m_server->release();
    QTest::qWait(400); // the answers that were on their way
    QVERIFY(finished.isEmpty());
    QVERIFY(!QFile::exists(path) && !QFile::exists(path + QStringLiteral(".partial")));
}

void TestOnlineTerrainRaster::anExistingFileIsKept()
{
    const QString path = freshOutput(QStringLiteral("existing.tif"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.write("the user's") > 0);
    file.close();
    const auto [saved, message] = save(kArea, 3857, 12, 0.0, path);
    QVERIFY(!saved);
    QVERIFY2(message.contains(QStringLiteral("another name")), qPrintable(message));
    QVERIFY(m_server->requests.isEmpty());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("the user's"));
}

/*! \brief One raster to mesh from: the project's terrain where it has data, in meters on the map's
 *  cells, online terrain where it has none, and between them a slope instead of a cliff. The added
 *  height moves the online part only. */
void TestOnlineTerrainRaster::theProjectsTerrainIsFilled()
{
    OwnTerrain own;
    QVERIFY(own.make(QStringLiteral("own_terrain.tif")));
    const QString path = freshOutput(QStringLiteral("filled.tif"));
    const double added = 2.5;
    const auto [saved, message] = save(kArea, 3857, 12, added, path, 20000, own.source);
    QVERIFY2(saved, qPrintable(message));
    mesh::DTMRaster raster;
    QVERIFY2(raster.open(path), qPrintable(raster.errorMsg()));
    const double blend = TerrainTileSource::kApronCells * 12.0; // Cells of 10.9 m on the ground.
    int mine = 0, online = 0, between = 0;
    double worstMine = 0.0, worstOnline = 0.0, steepest = 0.0;
    for (int j = 1; j < 30; ++j) {
        double last = std::nan("");
        for (int i = 4; i < 396; ++i) {
            const double x = kX + i * 10.0;
            const double y = kY + j * 100.0;
            double east = 0.0, north = 0.0, lon = 0.0, lat = 0.0;
            QVERIFY(own.toUtm(x, y, east, north) && own.mapFrame.canvasToGeodetic(x, y, lon, lat));
            const double z = heightAt(raster, x, y);
            QVERIFY(std::isfinite(z));
            if (east < own.edge - blend - 12.0) {
                ++mine;
                worstMine = std::max(worstMine, std::abs(z - own.meters(east)));
            } else if (east > own.edge + 24.0) {
                ++online;
                worstOnline = std::max(worstOnline, std::abs(z - (hills(lon, lat) + added)));
            } else {
                ++between;
            }
            if (std::isfinite(last))
                steepest = std::max(steepest, std::abs(z - last));
            last = z;
        }
    }
    QVERIFY(mine > 1000 && online > 1000 && between > 100);
    QVERIFY2(worstMine < 0.05, qPrintable(QStringLiteral("own off by %1 m").arg(worstMine)));
    QVERIFY2(worstOnline < 0.05, qPrintable(QStringLiteral("online off by %1").arg(worstOnline)));
    // The two are about 130 m apart here; a step of 10 map units is half a cell.
    QVERIFY2(steepest < 30.0, qPrintable(QStringLiteral("a step of %1 m").arg(steepest)));
    const GISRasterLayer layer(path);
    QCOMPARE(layer.detectVerticalUnit(), QStringLiteral("m"));
    QString about;
    for (const auto &[name, value] : layer.extendedMetadata())
        about += name + QStringLiteral(": ") + value + QLatin1Char('\n');
    for (const char *word : {"Survey", "Mapterhorn", "2.5 m was added to every online height"})
        QVERIFY2(about.contains(QLatin1String(word)), qPrintable(about));
}

/*! \brief A tile the service lacks matters only where the project has no terrain either. */
void TestOnlineTerrainRaster::whatTheProjectCoversIsNotMissed()
{
    OwnTerrain own;
    QVERIFY(own.make(QStringLiteral("own_terrain.tif")));
    const MapExtent west(kX + 100, kY + 500, kX + 1500, kY + 2500);
    const QString covered = freshOutput(QStringLiteral("filled_covered.tif"));
    m_server->answer = HeightTileServer::Answer::NotFound;
    const auto [saved, message] = save(west, 3857, 12, 0.0, covered, 20000, own.source);
    QVERIFY2(saved, qPrintable(message));
    const QString open = freshOutput(QStringLiteral("filled_open.tif"));
    const auto [also, why] = save(kArea, 3857, 12, 0.0, open, 20000, own.source);
    QVERIFY(!also);
    QVERIFY2(why.contains(QStringLiteral("Nothing was saved")), qPrintable(why));
    QVERIFY(!QFile::exists(open) && !QFile::exists(open + QStringLiteral(".partial")));
    // A terrain whose file is gone is said, not left out.
    own.source.path = output(QStringLiteral("gone.tif"));
    m_server->answer = HeightTileServer::Answer::Tile;
    const auto [gone, told] = save(kArea, 3857, 12, 0.0, open, 20000, own.source);
    QVERIFY(!gone);
    QVERIFY2(told.contains(QStringLiteral("gone.tif")), qPrintable(told));
}

/*! \brief The mesher's own pipeline on an 800 m square of \p raster from (x, y), EPSG:3857. */
MeshGenerationDialog::PipelineResult TestOnlineTerrainRaster::meshOver(const QString &raster,
                                                                       double x, double y)
{
    MeshGenerationDialog::PipelineInputs in;
    in.inpPath = output(QStringLiteral("for_mesh.inp"));
    QFile deck(in.inpPath);
    if (!deck.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return {};
    deck.write("[OPTIONS]\nFLOW_UNITS CMS\n\n[JUNCTIONS]\nJ1 0 1 0 0 0\n\n[OUTFALLS]\nO1 -1 FREE "
               "NO\n\n[CONDUITS]\nC1 J1 O1 30 0.013 0 0 0\n\n[XSECTIONS]\nC1 CIRCULAR 0.3 0 0 0 "
               "1\n");
    deck.close();
    in.dtmPath = raster;
    in.meshCRSWkt = wktOf(3857);
    in.modelExtent = MapExtent(x, y, x + 800.0, y + 800.0);
    in.domains = {
        QPolygonF(QVector<QPointF>{{x, y}, {x + 800, y}, {x + 800, y + 800}, {x, y + 800}})};
    in.meshLinearUnitName = QStringLiteral("metre");
    in.mapNodesAfterGen = false;
    in.quadMode = 0;
    in.outputMode = mesh::MeshOutputMode::External;
    mesh::ResolutionSettings r;
    r.minimumM = 60.0;
    r.maximumM = 60.0;
    r.alignTerrain = false;
    r.terrain = mesh::ResolutionSettings::Terrain::Off;
    in.resolution = r;

    QPromise<MeshGenerationDialog::PipelineResult> promise;
    auto future = promise.future();
    promise.start();
    MeshGenerationDialog::runMeshPipeline(promise, in);
    promise.finish();
    return future.resultCount() > 0 ? future.result() : MeshGenerationDialog::PipelineResult();
}

/*! \brief A mesh from a saved raster: every vertex has the ground's height. */
void TestOnlineTerrainRaster::aMeshIsMadeFromIt()
{
    const QString path = freshOutput(QStringLiteral("for_mesh.tif"));
    const auto [saved, message] = save(kArea, 3857, 12, 0.0, path);
    QVERIFY2(saved, qPrintable(message));

    const auto result = meshOver(path, kX + 1000.0, kY + 1000.0);
    QVERIFY2(result.ok, qPrintable(result.errorMsg));
    QVERIFY(result.meshResult.vertices.size() > 100);
    const SpatialReferenceSystem srs(wktOf(3857), nullptr);
    const GeoFrame frame(&srs);
    double worst = 0.0;
    for (const auto &vertex : result.meshResult.vertices) {
        double lon = 0.0, lat = 0.0;
        QVERIFY(frame.canvasToGeodetic(vertex.xy.x(), vertex.xy.y(), lon, lat));
        QVERIFY(std::isfinite(vertex.z));
        worst = std::max(worst, std::abs(vertex.z - hills(lon, lat)));
    }
    // The mesher averages the raster over a cell of 60 m, so the hills are a little lower there.
    QVERIFY2(worst < 0.5, qPrintable(QStringLiteral("off by %1 m").arg(worst)));
}

/*! \brief The same with the rasters that online_terrain_live_check downloaded, when it has. */
void TestOnlineTerrainRaster::aMeshIsMadeFromADownload()
{
    const QDir live(QStringLiteral(SWMMVIS_ONLINE_TEST_OUTPUT) + QStringLiteral("/live"));
    const QStringList files = live.entryList({QStringLiteral("*_z1?.tif")}, QDir::Files);
    if (files.isEmpty())
        QSKIP("Run online_terrain_live_check first; it needs the internet.");
    for (const QString &name : files) {
        const GISRasterLayer raster(live.filePath(name));
        const MapExtent all = raster.extent();
        const auto result = meshOver(live.filePath(name), all.centerX(), all.centerY());
        QVERIFY2(result.ok, qPrintable(name + QStringLiteral(": ") + result.errorMsg));
        QVERIFY(result.meshResult.vertices.size() > 100);
        double low = 1e9, high = -1e9;
        for (const auto &vertex : result.meshResult.vertices) {
            QVERIFY2(std::isfinite(vertex.z), qPrintable(name));
            low = std::min(low, vertex.z);
            high = std::max(high, vertex.z);
        }
        qInfo("%s: %d vertices, %.2f to %.2f m", qPrintable(name),
              int(result.meshResult.vertices.size()), low, high);
    }
}

/*! \brief The dialog shows what it takes as the choices change, and asks the service for nothing
 *  until Save. */
void TestOnlineTerrainRaster::theDialogDownloadsOnlyOnSave()
{
    OnlineTerrainRasterDialog::Context context;
    context.model = MapExtent(kX + 1000, kY + 1000, kX + 1400, kY + 1300);
    context.view = kArea;
    context.wkt = wktOf(3857);
    context.folder = output(QString());
    QVERIFY2(!UnitSystem::instance()->isSI(), "no project: US customary units");
    OnlineTerrainRasterDialog dialog(context);
    dialog.show();
    const auto child = [&dialog](auto *type, const char *name) {
        return dialog.findChild<std::remove_pointer_t<decltype(type)> *>(QLatin1String(name));
    };
    auto *area = child((QComboBox *)nullptr, "onlineRasterArea");
    auto *margin = child((QDoubleSpinBox *)nullptr, "onlineRasterMargin");
    auto *detail = child((QComboBox *)nullptr, "onlineRasterDetail");
    auto *add = child((QDoubleSpinBox *)nullptr, "onlineRasterAdd");
    auto *path = child((QLineEdit *)nullptr, "onlineRasterPath");
    auto *size = child((QLabel *)nullptr, "onlineRasterSize");
    auto *status = child((QLabel *)nullptr, "onlineRasterStatus");
    auto *saveButton = child((QPushButton *)nullptr, "onlineRasterSave");
    QVERIFY(area && margin && detail && add && path && size && status && saveButton);

    QCOMPARE(area->count(), 3);
    QCOMPARE(detail->currentData().toInt(), 12);
    QCOMPARE(add->value(), 0.0);
    QVERIFY(saveButton->isEnabled() && margin->isEnabled());
    QVERIFY(add->suffix().contains(QStringLiteral("ft")) &&
            margin->suffix().contains(QStringLiteral("ft")));
    const QString coarse = size->text();
    detail->setCurrentIndex(detail->findData(14));
    QVERIFY(size->text() != coarse);
    const QString small = size->text();
    margin->setValue(margin->value() * 2.0);
    QVERIFY(size->text() != small);
    area->setCurrentIndex(1);
    QVERIFY(!margin->isEnabled());
    detail->setCurrentIndex(detail->findData(12));
    QTest::qWait(400);
    QVERIFY2(m_server->requests.isEmpty(), "asked before Save");
    QVERIFY(dialog.grab().save(output(QStringLiteral("dialog.png"))));

    // A name in use is refused, and the dialog stays.
    QFile taken(freshOutput(QStringLiteral("taken.tif")));
    QVERIFY(taken.open(QIODevice::WriteOnly));
    taken.close();
    path->setText(taken.fileName());
    QSignalSpy saved(&dialog, &OnlineTerrainRasterDialog::saved);
    QTest::mouseClick(saveButton, Qt::LeftButton);
    QVERIFY(status->text().contains(QStringLiteral("another name")) && dialog.isVisible());

    const QString target = freshOutput(QStringLiteral("from_dialog.tif"));
    path->setText(target);
    add->setValue(10.0); // feet
    QTest::mouseClick(saveButton, Qt::LeftButton);
    QVERIFY(saved.count() == 1 || saved.wait(20000));
    QCOMPARE(saved.first().first().toString(), target);
    QVERIFY(!dialog.isVisible());
    const SpatialReferenceSystem srs(context.wkt, nullptr);
    double lon = 0.0, lat = 0.0;
    QVERIFY(GeoFrame(&srs).canvasToGeodetic(kX + 2000, kY + 1500, lon, lat));
    mesh::DTMRaster raster;
    QVERIFY2(raster.open(target), qPrintable(raster.errorMsg()));
    QVERIFY(std::abs(heightAt(raster, kX + 2000, kY + 1500) - (hills(lon, lat) + 3.048)) < 0.05);

    // Without a network, only what the map shows.
    context.model = MapExtent();
    OnlineTerrainRasterDialog empty(context);
    QCOMPARE(empty.findChild<QComboBox *>(QStringLiteral("onlineRasterArea"))->count(), 2);
}

/*! \brief With a terrain in the project the dialog asks what the file holds, online terrain alone
 *  unless told otherwise; and the area can be a box drawn on the map. */
void TestOnlineTerrainRaster::theDialogOffersTheProjectsTerrain()
{
    OwnTerrain own;
    QVERIFY(own.make(QStringLiteral("own_terrain.tif")));
    OnlineTerrainRasterDialog::Context context;
    context.view = MapExtent(kX, kY, kX + 100000.0, kY + 100000.0);
    context.wkt = wktOf(3857);
    context.folder = output(QString());
    QVERIFY(!OnlineTerrainRasterDialog(context).findChild<QComboBox *>(
        QStringLiteral("onlineRasterContents")));
    context.terrain = own.source;
    OnlineTerrainRasterDialog dialog(context);
    dialog.show();
    auto *contents = dialog.findChild<QComboBox *>(QStringLiteral("onlineRasterContents"));
    auto *area = dialog.findChild<QComboBox *>(QStringLiteral("onlineRasterArea"));
    auto *size = dialog.findChild<QLabel *>(QStringLiteral("onlineRasterSize"));
    auto *saveButton = dialog.findChild<QPushButton *>(QStringLiteral("onlineRasterSave"));
    QVERIFY(contents && contents->count() == 2 && contents->currentIndex() == 0);
    QVERIFY(contents->itemText(1).contains(own.source.name));

    QSignalSpy asked(&dialog, &OnlineTerrainRasterDialog::drawRequested);
    QTest::mouseClick(dialog.findChild<QPushButton *>(QStringLiteral("onlineRasterDraw")),
                      Qt::LeftButton);
    QCOMPARE(asked.count(), 1);
    QVERIFY(!saveButton->isEnabled()); // There is no box yet.
    dialog.setDrawnArea(MapExtent());
    QVERIFY2(!saveButton->isEnabled() && size->text().contains(QStringLiteral("Draw")),
             qPrintable(size->text()));
    dialog.setDrawnArea(kArea);
    QVERIFY(saveButton->isEnabled());
    const QString told = size->text();
    dialog.setDrawnArea(MapExtent()); // Another try given up keeps the box.
    QCOMPARE(size->text(), told);
    QCOMPARE(area->currentIndex(), area->count() - 1);

    contents->setCurrentIndex(1);
    QVERIFY(dialog.grab().save(output(QStringLiteral("dialog_filled.png"))));
    const QString target = freshOutput(QStringLiteral("filled_from_dialog.tif"));
    dialog.findChild<QLineEdit *>(QStringLiteral("onlineRasterPath"))->setText(target);
    QSignalSpy saved(&dialog, &OnlineTerrainRasterDialog::saved);
    QTest::mouseClick(saveButton, Qt::LeftButton);
    QVERIFY(saved.count() == 1 || saved.wait(20000));
    mesh::DTMRaster raster;
    QVERIFY2(raster.open(target), qPrintable(raster.errorMsg()));
    double east = 0.0, north = 0.0;
    QVERIFY(own.toUtm(kX + 1000, kY + 1500, east, north));
    QVERIFY(std::abs(heightAt(raster, kX + 1000, kY + 1500) - own.meters(east)) < 0.05);
    QVERIFY(std::isfinite(heightAt(raster, kX + 3500, kY + 1500)));
}

/*! \brief The real main window: the Terrain tab's command saves a raster beside the project, which
 *  joins it as a layer, is read in meters and becomes the project's terrain and Ground. */
void TestOnlineTerrainRaster::theCommandAddsTheLayer()
{
    const QString model = output(QStringLiteral("command.inp"));
    QFile::remove(model);
    for (const QString &old :
         QDir(output(QString())).entryList({QStringLiteral("online_terrain*")}, QDir::Files))
        QFile::remove(output(old));
    QVERIFY(QFile::copy(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
                            .filePath(QStringLiteral("scene_network.inp")),
                        model));
    SWMMVis app(nullptr);
    app.resize(1200, 800);
    app.show();
    QVERIFY(QTest::qWaitForWindowExposed(&app));
    auto *command = app.findChild<QAction *>(QStringLiteral("actionSaveOnlineTerrain"));
    QVERIFY(command);
    QVERIFY2(!command->isEnabled(), "there is no project yet");
    qputenv("SWMMVIS_OPEN_ON_STARTUP", model.toUtf8());
    SWMMVis opened(nullptr);
    qunsetenv("SWMMVIS_OPEN_ON_STARTUP");
    opened.resize(1200, 800);
    opened.show();
    QTRY_COMPARE_WITH_TIMEOUT(opened.findChildren<SWMMVisProjectWindow *>().size(), 1, 20000);
    auto *window = opened.findChildren<SWMMVisProjectWindow *>().first();
    command = opened.findChild<QAction *>(QStringLiteral("actionSaveOnlineTerrain"));
    QTRY_VERIFY_WITH_TIMEOUT(command->isEnabled(), 20000);
    // The map is on the Earth: the Terrain tab is there before any raster, whatever the Ground.
    const auto terrainTab = [&opened] {
        return opened.findChild<CompactToolbarController *>()->isTabVisible(
            QStringLiteral("terrain"));
    };
    QVERIFY(terrainTab());
    window->terrainDisplay()->setHeightSource(HeightSource::Online);
    QVERIFY(terrainTab());
    window->terrainDisplay()->setHeightSource(HeightSource::ReferencePlane);
    QVERIFY(terrainTab());
    window->terrainDisplay()->setHeightSource(HeightSource::Online);
    command->trigger();
    OnlineTerrainRasterDialog *dialog = nullptr;
    QTRY_VERIFY((dialog = opened.findChild<OnlineTerrainRasterDialog *>()) != nullptr);
    const QString path = dialog->findChild<QLineEdit *>(QStringLiteral("onlineRasterPath"))->text();
    QCOMPARE(QFileInfo(path).absolutePath(), QFileInfo(model).absolutePath());
    QTest::mouseClick(dialog->findChild<QPushButton *>(QStringLiteral("onlineRasterSave")),
                      Qt::LeftButton);
    const auto rasters = [window] {
        QList<GISRasterLayer *> out;
        for (OpenSWMMVisLayer *layer : window->canvas()->layers())
            if (auto *raster = qobject_cast<GISRasterLayer *>(layer))
                out.append(raster);
        return out;
    };
    QTRY_COMPARE_WITH_TIMEOUT(rasters().size(), 1, 30000);
    QCOMPARE(rasters().first()->filePath(), QFileInfo(path).absoluteFilePath());
    QTRY_COMPARE(window->activeTerrainLayerPath(), rasters().first()->filePath());
    QCOMPARE(window->terrainVerticalUnit(), QStringLiteral("m"));
    const auto layers = window->canvas()->layers();
    QVERIFY2(layers.indexOf(rasters().first()) < layers.indexOf(window->modelLayer()),
             "the raster covers the network");
    QVERIFY(window->terrainDisplay()->heightSource() == HeightSource::Terrain);
    opened.findChild<CompactToolbarController *>()->setCurrentTab(QStringLiteral("terrain"));
    QTest::qWait(300);
    QVERIFY(opened.grab().save(output(QStringLiteral("terrain_tab.png"))));
    window->setHasChanges(false); // closes without asking to save
}

void TestOnlineTerrainRaster::aBoxIsDrawnOnTheMap_data()
{
    QTest::addColumn<bool>("in3D");
    QTest::newRow("2D map") << false;
    QTest::newRow("3D view") << true;
}

/*! \brief The dialog steps aside for a box on the map, in either view, and comes back with it; the
 *  map has its own tool again. Escape or another tool brings it back without one. */
void TestOnlineTerrainRaster::aBoxIsDrawnOnTheMap()
{
    QFETCH(bool, in3D);
    const QString model = output(QStringLiteral("box.inp"));
    QFile::remove(model);
    QVERIFY(QFile::copy(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
                            .filePath(QStringLiteral("scene_network.inp")),
                        model));
    qputenv("SWMMVIS_OPEN_ON_STARTUP", model.toUtf8());
    SWMMVis app(nullptr);
    qunsetenv("SWMMVIS_OPEN_ON_STARTUP");
    app.resize(1200, 800);
    app.show();
    QTRY_COMPARE_WITH_TIMEOUT(app.findChildren<SWMMVisProjectWindow *>().size(), 1, 20000);
    auto *window = app.findChildren<SWMMVisProjectWindow *>().first();
    auto *command = app.findChild<QAction *>(QStringLiteral("actionSaveOnlineTerrain"));
    QTRY_VERIFY_WITH_TIMEOUT(command->isEnabled(), 20000);
    window->setMapRenderer(in3D ? SWMMVisProjectWindow::MapRenderer::Scene3D
                                : SWMMVisProjectWindow::MapRenderer::Canvas2D);
    MapCanvas *canvas = window->canvas();
    auto *map = in3D ? static_cast<QWidget *>(window->globeView()) : canvas;
    IMapSurface *surface = in3D ? static_cast<IMapSurface *>(window->globeView()) : canvas;
    QTRY_VERIFY(map->isVisible() && map->width() > 200 && map->height() > 200);
    QTest::qWait(300);
    OpenSWMMVisMapTool *before = canvas->activeTool();

    command->trigger();
    OnlineTerrainRasterDialog *dialog = nullptr;
    QTRY_VERIFY((dialog = app.findChild<OnlineTerrainRasterDialog *>()) != nullptr);
    auto *draw = dialog->findChild<QPushButton *>(QStringLiteral("onlineRasterDraw"));
    auto *size = dialog->findChild<QLabel *>(QStringLiteral("onlineRasterSize"));
    const auto drawing = [&] {
        return !dialog->isVisible() && canvas->activeTool() &&
               canvas->activeTool()->toolName() == QStringLiteral("Draw Box");
    };
    QTest::mouseClick(draw, Qt::LeftButton);
    QTRY_VERIFY(drawing());
    const QPoint middle = map->rect().center();
    const QPoint from = middle - QPoint(60, 40);
    const QPoint to = middle + QPoint(60, 40);
    QTest::mousePress(map, Qt::LeftButton, {}, from);
    QTest::mouseMove(map, middle);
    QTest::mouseMove(map, to);
    QTest::qWait(50);
    QVERIFY(map->grab().save(output(in3D ? QStringLiteral("box_3d.png")
                                         : QStringLiteral("box_2d.png"))));
    QVERIFY(drawing());
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
    surface->toMapCoords(from.x(), from.y(), x0, y0);
    surface->toMapCoords(to.x(), to.y(), x1, y1);
    QTest::mouseRelease(map, Qt::LeftButton, {}, to);
    QTRY_VERIFY(dialog->isVisible());
    QCOMPARE(canvas->activeTool(), before);
    const SpatialReferenceSystem srs(canvas->canvasSRS()->toWkt(), nullptr);
    const OnlineRasterPlan plan =
        planOnlineRaster(MapExtent(std::min(x0, x1), std::min(y0, y1), std::max(x0, x1),
                                   std::max(y0, y1)),
                         GeoFrame(&srs), 12);
    QVERIFY2(plan.problem.isEmpty(), qPrintable(plan.problem));
    const QString expected = QStringLiteral("%1 × %2 cells")
                                 .arg(QLocale().toString(plan.columns))
                                 .arg(QLocale().toString(plan.rows));
    QVERIFY2(size->text().startsWith(expected), qPrintable(size->text() + u' ' + expected));

    QTest::mouseClick(draw, Qt::LeftButton);
    QTRY_VERIFY(drawing());
    QTest::keyClick(map, Qt::Key_Escape);
    QTRY_VERIFY(dialog->isVisible());
    QCOMPARE(canvas->activeTool(), before);
    QVERIFY(size->text().startsWith(expected));

    QTest::mouseClick(draw, Qt::LeftButton);
    QTRY_VERIFY(drawing());
    command->trigger(); // Chosen again: the same dialog, not a second one.
    QTRY_VERIFY(dialog->isVisible());
    QCOMPARE(canvas->activeTool(), before);
    QCOMPARE(app.findChildren<OnlineTerrainRasterDialog *>().size(), 1);

    QTest::mouseClick(draw, Qt::LeftButton);
    QTRY_VERIFY(drawing());
    canvas->setActiveTool(nullptr); // The user takes another tool.
    QTRY_VERIFY(dialog->isVisible());
    QVERIFY(!canvas->activeTool());
    QVERIFY(m_server->requests.isEmpty());
    // Closed while it waits for a box, the dialog gives the map back.
    canvas->setActiveTool(before);
    QTest::mouseClick(draw, Qt::LeftButton);
    QTRY_VERIFY(drawing());
    delete dialog;
    QCOMPARE(canvas->activeTool(), before);
    window->setHasChanges(false); // closes without asking to save
}

/*! \brief The Terrain tab offers Mapterhorn as a DEM. Picked, the model's area and a margin are
 *  saved beside the project and become its terrain; picked again, a fresh download takes the place
 *  of the first. Not offered without a real-world map; a failure keeps the terrain there is. */
void TestOnlineTerrainRaster::theTerrainTabTakesMapterhorn()
{
    const QString model = output(QStringLiteral("dem.inp"));
    QFile::remove(model);
    for (const QString &old :
         QDir(output(QString())).entryList({QStringLiteral("dem_mapterhorn*")}, QDir::Files))
        QFile::remove(output(old));
    QVERIFY(QFile::copy(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
                            .filePath(QStringLiteral("scene_network.inp")),
                        model));
    qputenv("SWMMVIS_OPEN_ON_STARTUP", model.toUtf8());
    SWMMVis app(nullptr);
    qunsetenv("SWMMVIS_OPEN_ON_STARTUP");
    app.resize(1200, 800);
    app.show();
    QTRY_COMPARE_WITH_TIMEOUT(app.findChildren<SWMMVisProjectWindow *>().size(), 1, 20000);
    auto *window = app.findChildren<SWMMVisProjectWindow *>().first();
    QTRY_VERIFY_WITH_TIMEOUT(window->terrainDisplay()->onlineAvailable(), 20000);
    auto *tab = app.findChild<TerrainToolbar *>();
    auto *dem = tab->findChild<QComboBox *>(QStringLiteral("terrainDemCombo"));
    QVERIFY(dem);
    const auto online = [dem] {
        return qobject_cast<QStandardItemModel *>(dem->model())->item(dem->count() - 1);
    };
    QTRY_COMPARE(online()->text(), QStringLiteral("Online terrain (Mapterhorn)"));
    QVERIFY(online()->isEnabled());
    QCOMPARE(dem->currentIndex(), 0); // "(none)": nothing is downloaded unasked
    window->terrainDisplay()->setOnlineAvailable(false);
    QVERIFY(!online()->isEnabled());
    window->terrainDisplay()->setOnlineAvailable(true);
    QVERIFY(online()->isEnabled());
    QVERIFY(m_server->requests.isEmpty());

    const auto rasters = [window] {
        QList<GISRasterLayer *> out;
        for (OpenSWMMVisLayer *layer : window->canvas()->layers())
            if (auto *raster = qobject_cast<GISRasterLayer *>(layer))
                out.append(raster);
        return out;
    };
    const auto pick = [dem] { dem->setCurrentIndex(dem->count() - 1); };
    pick();
    QCOMPARE(dem->currentIndex(), 0); // the tab waits for the file
    const QString first = output(QStringLiteral("dem_mapterhorn.tif"));
    QTRY_COMPARE_WITH_TIMEOUT(window->activeTerrainLayerPath(), first, 30000);
    QCOMPARE(rasters().size(), 1);
    QCOMPARE(rasters().first()->name(), QStringLiteral("Mapterhorn"));
    QCOMPARE(window->terrainVerticalUnit(), QStringLiteral("m"));
    QTRY_COMPARE(tab->activeTerrain(), rasters().first());
    QCOMPARE(dem->currentText(), QStringLiteral("Mapterhorn"));
    // It covers the model and the export's margin around it.
    const SpatialReferenceSystem srs(window->canvas()->canvasSRS()->toWkt(), nullptr);
    const MapExtent wanted = grownByMeters(
        window->canvas()->layerExtentInCanvasCRS(window->modelLayer()),
        UnitSystem::instance()->isSI() ? OnlineTerrainRasterDialog::kMarginMeters
                                       : OnlineTerrainRasterDialog::kMarginFeet * 0.3048,
        GeoFrame(&srs));
    {
        GDALDatasetUniquePtr file(GDALDataset::Open(first.toUtf8().constData(), GDAL_OF_RASTER));
        QVERIFY(file);
        double g[6] = {};
        QCOMPARE(file->GetGeoTransform(g), CE_None);
        const double right = g[0] + g[1] * file->GetRasterXSize();
        const double bottom = g[3] + g[5] * file->GetRasterYSize();
        QVERIFY2(g[0] <= wanted.xMin() && right >= wanted.xMax() && bottom <= wanted.yMin() &&
                     g[3] >= wanted.yMax(),
                 "the raster leaves out part of the model and its margin");
    }

    pick(); // again: downloaded afresh, in place of the first
    QCOMPARE(dem->currentIndex(), 1);
    const QString second = output(QStringLiteral("dem_mapterhorn_2.tif"));
    QTRY_COMPARE_WITH_TIMEOUT(window->activeTerrainLayerPath(), second, 30000);
    QCOMPARE(rasters().size(), 1);
    QTRY_COMPARE(tab->activeTerrain(), rasters().first());
    QCOMPARE(dem->count(), 3); // (none), Mapterhorn, and the choice to download again

    m_server->answer = HeightTileServer::Answer::NotFound;
    pick();
    QMessageBox *box = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT((box = app.findChild<QMessageBox *>()) && box->isVisible(), 30000);
    box->close();
    QCOMPARE(window->activeTerrainLayerPath(), second);
    QCOMPARE(rasters().size(), 1);
    QCOMPARE(QDir(output(QString())).entryList({QStringLiteral("dem_mapterhorn*.tif")}).size(), 2);
    window->setHasChanges(false); // closes without asking to save
}

/*! \brief Owner 2026-12-20: the Terrain tab shows for a project whose map is on the Earth, with no
 *  raster, so Mapterhorn can be its first DEM. A new map is nowhere on the Earth and has no Terrain
 *  tab until it gets a real-world coordinate system. Showing it downloads nothing. Mapterhorn
 *  picked there, in a project never saved, opens the export instead of downloading. */
void TestOnlineTerrainRaster::theTerrainTabComesWithAPlaceOnTheEarth()
{
    SWMMVis app(nullptr);
    app.resize(1200, 800);
    app.show();
    QVERIFY(QTest::qWaitForWindowExposed(&app));
    QVERIFY(QMetaObject::invokeMethod(&app, "onNewProject", Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(app.findChildren<SWMMVisProjectWindow *>().size(), 1, 20000);
    auto *window = app.findChildren<SWMMVisProjectWindow *>().first();
    auto *tabs = app.findChild<CompactToolbarController *>();
    const auto terrainTab = [tabs] { return tabs->isTabVisible(QStringLiteral("terrain")); };
    QVERIFY(!window->terrainDisplay()->onlineAvailable());
    QVERIFY2(!terrainTab(), "a new map is nowhere on the Earth");

    window->canvas()->setCanvasSRS(
        SpatialReferenceSystem::fromAuthCode(QStringLiteral("EPSG"), 3857, window->canvas()),
        true);
    QTRY_VERIFY(window->terrainDisplay()->onlineAvailable());
    QVERIFY2(terrainTab(), "no raster, but a place on the Earth");
    auto *dem = app.findChild<TerrainToolbar *>()->findChild<QComboBox *>(
        QStringLiteral("terrainDemCombo"));
    QVERIFY(dem);
    QVERIFY(qobject_cast<QStandardItemModel *>(dem->model())->item(dem->count() - 1)->isEnabled());
    QVERIFY(m_server->requests.isEmpty());

    // Never saved, the project has no folder to download beside: the export asks where and what.
    dem->setCurrentIndex(dem->count() - 1);
    OnlineTerrainRasterDialog *dialog = nullptr;
    QTRY_VERIFY((dialog = app.findChild<OnlineTerrainRasterDialog *>()) != nullptr);
    QVERIFY(dialog->isVisible());
    QCOMPARE(dem->currentIndex(), 0);
    QVERIFY(!window->findChild<OnlineTerrainRaster *>(QStringLiteral("onlineDemDownload")));
    QVERIFY(m_server->requests.isEmpty());
    dialog->close();
    window->setHasChanges(false); // closes without asking to save
}

void TestOnlineTerrainRaster::aProfileWithoutARasterReadsMapterhorn_data()
{
    using Choice = PreferencesManager::OnlineTerrain;
    QTest::addColumn<int>("use");    // the online terrain preference
    QTest::addColumn<int>("answer"); // to the question, or 0 for none
    QTest::addColumn<bool>("plotted");
    QTest::newRow("Always: at once") << int(Choice::Always) << 0 << true;
    QTest::newRow("Ask, yes") << int(Choice::Ask) << int(QMessageBox::Yes) << true;
    QTest::newRow("Ask, no: nothing asked of Mapterhorn")
        << int(Choice::Ask) << int(QMessageBox::No) << false;
    QTest::newRow("Never: a DEM is asked for") << int(Choice::Never) << 0 << false;
}

/*! \brief Owner 2026-12-21: a terrain profile traced with no terrain raster, on a map on the Earth,
 *  plots Mapterhorn's heights, asked for as the online terrain preference says. They are held in
 *  memory while the plot is open: nothing is written beside the project or added to the map, and
 *  the terrain stays as it was. */
void TestOnlineTerrainRaster::aProfileWithoutARasterReadsMapterhorn()
{
    using Choice = PreferencesManager::OnlineTerrain;
    QFETCH(int, use);
    QFETCH(int, answer);
    QFETCH(bool, plotted);
    PreferencesManager::instance()->setOnlineTerrain(Choice(use));
    const auto restore =
        qScopeGuard([] { PreferencesManager::instance()->setOnlineTerrain(Choice::Ask); });
    const QString model = output(QStringLiteral("profile.inp"));
    QFile::remove(model);
    QVERIFY(QFile::copy(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
                            .filePath(QStringLiteral("scene_network.inp")),
                        model));
    const QStringList rastersBefore =
        QDir(output(QString())).entryList({QStringLiteral("*.tif")}, QDir::Files);
    qputenv("SWMMVIS_OPEN_ON_STARTUP", model.toUtf8());
    SWMMVis app(nullptr);
    qunsetenv("SWMMVIS_OPEN_ON_STARTUP");
    app.resize(1200, 800);
    app.show();
    QTRY_COMPARE_WITH_TIMEOUT(app.findChildren<SWMMVisProjectWindow *>().size(), 1, 20000);
    auto *window = app.findChildren<SWMMVisProjectWindow *>().first();
    QTRY_VERIFY_WITH_TIMEOUT(window->terrainDisplay()->onlineAvailable(), 20000);
    // The application takes the window's traces once it is the active one.
    QTRY_COMPARE_WITH_TIMEOUT(app.findChild<QMdiArea *>()->activeSubWindow(), window, 20000);
    QVERIFY(window->activeTerrainLayerPath().isEmpty());

    // Across the network, in scene coordinates (the map's, y flipped), as the tool traces it.
    const MapExtent network = window->canvas()->layerExtentInCanvasCRS(window->modelLayer());
    const double y = (network.yMin() + network.yMax()) / 2.0;
    QString told; // a message that waits for an answer, closed as it comes (no title on macOS)
    QTimer closer;
    connect(&closer, &QTimer::timeout, &closer, [&told] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (box && box->objectName() != QLatin1String("onlineTerrainProfileQuestion")) {
            told = box->text();
            box->close();
        }
    });
    closer.start(50);
    emit window->terrainProfileTraced({QPointF(network.xMin(), -y), QPointF(network.xMax(), -y)});
    if (answer) {
        QMessageBox *question = nullptr;
        QTRY_VERIFY(question = app.findChild<QMessageBox *>(
                        QStringLiteral("onlineTerrainProfileQuestion")));
        QVERIFY(m_server->requests.isEmpty()); // nothing before the answer
        question->button(QMessageBox::StandardButton(answer))->click();
    }
    if (!plotted) {
        QTest::qWait(1000);
        QVERIFY(!app.findChild<RasterProfilePlotDialog *>());
        QVERIFY(m_server->requests.isEmpty());
        if (use == int(Choice::Never))
            QVERIFY2(told.startsWith(QLatin1String("Pick a DEM")), qPrintable(told));
        else
            QVERIFY2(told.isEmpty(), qPrintable(told));
        window->setHasChanges(false); // closes without asking to save
        return;
    }
    RasterProfilePlotDialog *profile = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT((profile = app.findChild<RasterProfilePlotDialog *>()) != nullptr,
                             30000);
    QCOMPARE(profile->windowTitle(), QStringLiteral("Terrain — Mapterhorn"));
    QVERIFY(!m_server->requests.isEmpty());
    const GeoFrame frame(window->canvas()->canvasSRS());
    const double toModel =
        UnitSystem::instance()->isSI() ? 1.0 : 1.0 / openswmmvis::core::units::kFtToM;
    double worst = 0.0;
    int compared = 0;
    for (const auto &sample : profile->profile().samples) {
        double lon = 0.0;
        double lat = 0.0;
        QVERIFY(frame.canvasToGeodetic(sample.scenePt.x(), -sample.scenePt.y(), lon, lat));
        QVERIFY2(std::isfinite(sample.ground), qPrintable(QString::number(sample.chainage)));
        worst = std::max(worst, std::abs(sample.ground - hills(lon, lat) * toModel));
        ++compared;
    }
    QVERIFY2(compared > 10, qPrintable(QString::number(compared)));
    QVERIFY2(worst < 0.05 * toModel, qPrintable(QString::number(worst)));

    // Nothing on the map or beside the project, and the terrain is as it was.
    for (OpenSWMMVisLayer *layer : window->canvas()->layers())
        QVERIFY(!qobject_cast<GISRasterLayer *>(layer));
    QVERIFY(window->activeTerrainLayerPath().isEmpty());
    QCOMPARE(QDir(output(QString())).entryList({QStringLiteral("*.tif")}, QDir::Files),
             rastersBefore);
    // The heights go with the plot.
    const auto held = [] {
        const CPLStringList names(VSIReadDir("/vsimem/"));
        int count = 0;
        for (int i = 0; i < names.size(); ++i)
            count += QString::fromUtf8(names[i]).contains(QStringLiteral("mapterhorn_profile"));
        return count;
    };
    QCOMPARE(held(), 1);
    delete profile;
    QCOMPARE(held(), 0);
    window->setHasChanges(false); // closes without asking to save
}

QTEST_MAIN(TestOnlineTerrainRaster)
#include "test_online_terrain_raster.moc"
