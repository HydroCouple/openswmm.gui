/**
 * @file      test_terrain_drape.cpp
 * @brief     3D globe viewer P3.5: the document's polygon fills and rasters draped on the imagery.
 * @details   P3 sub-plan section 4 (test_terrain_drape). A real project window on scene_network.inp
 *            (EPSG:3857) with the 3D Scene shown; the composed tile images are read from the view's
 *            imagery source (GlobeView::imagery) at the pixel of a known canvas point, zoom 17:
 *            - The model's subcatchment S1 shows its symbol's fill color; beside it the bundled
 *              world; with the kind hidden the world again; at layer opacity 0.5 the mix of the two.
 *            - A GIS polygon layer the test writes (GeoPackage in EPSG:3857) shows its symbol's
 *              fill; hidden, it drapes nothing; where it overlaps S1 the layer order decides.
 *            - A 3-band raster the test writes in EPSG:25832 is draped in place: its marked block's
 *              color at the block's center, its ground color beside it, the world outside it.
 *            - The attribution names the tile layers only (none here).
 *            Fixtures go to tests/output/globe3d/p3/drape.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/gisrasterlayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "project/openswmmvisworkspace.h"
#include "scene/basemaptilesource.h"
#include "scene/geoframe.h"
#include "scene/globeview.h"
#include "scene/networksnapshot.h"
#include "scene/scenemath.h"
#include "scene/tilepyramid.h"
#include "swmmvisprojectwindow.h"

#include <QBrush>
#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QPen>
#include <QSettings>
#include <QTest>

#include <gdal_priv.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

using namespace openswmmvis::scene;

namespace
{

constexpr int kZoom = 17; ///< Tiles about 175 m wide over the model.
constexpr int kTileSize = 256;
constexpr int kTolerance = 6; ///< Per channel: resampling and premultiplied rounding.

/*! \brief scene_network.inp's subcatchment S1 (EPSG:3857). */
constexpr double kS1West = 1160800.0;
constexpr double kS1East = 1160950.0;
constexpr double kS1South = 7429800.0;
constexpr double kS1North = 7429950.0;
/*! \brief The GIS layer's squares: one clear of the model, one inside S1. */
const QRectF kSquareClear(1161000.0, 7429700.0, 100.0, 100.0);
const QRectF kSquareInS1(1160850.0, 7429850.0, 50.0, 50.0);

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."))).filePath(name);
}

QString outputDir()
{
    const QString dir = QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/drape");
    QDir().mkpath(dir);
    return dir;
}

/*! \brief A shown project window on scene_network.inp with the 3D Scene. */
struct Harness {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    MapCanvas *canvas = nullptr;
    GlobeView *globe = nullptr;
    SWMMModelLayer *model = nullptr;

    bool open()
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window =
            new SWMMVisProjectWindow(ws, fixture(QStringLiteral("scene_network.inp")), nullptr);
        QList<QString> warnings, errors;
        if (!window->loadModel(warnings, errors))
            return false;
        window->resize(900, 700);
        window->show();
        if (!QTest::qWaitForWindowExposed(window))
            return false;
        canvas = window->canvas();
        model = window->modelLayer();
        window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        globe = window->globeView();
        QTest::qWait(50);
        return canvas && model && globe && globe->frame() && globe->frame()->isGlobe();
    }
    ~Harness()
    {
        delete window;
        delete ws;
    }
};

/*! \brief The tile at kZoom under a canvas point and the point's pixel in its image. */
struct TilePixel {
    TileId tile;
    QPoint pixel;
};

std::optional<TilePixel> tilePixelOf(const GeoFrame &frame, double x, double y)
{
    double lon = 0.0;
    double lat = 0.0;
    if (!frame.canvasToGeodetic(x, y, lon, lat))
        return std::nullopt;
    const TileId tile = TilePyramid::tileAt(lon, lat, kZoom);
    const TileBounds b = TilePyramid::bounds(tile);
    const double yNorth = std::asinh(std::tan(b.north * kDegree));
    const double ySouth = std::asinh(std::tan(b.south * kDegree));
    const double yAt = std::asinh(std::tan(lat * kDegree));
    const int px = int((lon - b.west) / (b.east - b.west) * kTileSize);
    const int py = int((yNorth - yAt) / (yNorth - ySouth) * kTileSize);
    return TilePixel{tile,
                     QPoint(std::clamp(px, 0, kTileSize - 1), std::clamp(py, 0, kTileSize - 1))};
}

/*!
 * \brief The composed image's pixel at \p at, once the view's pending sync ran and the tile was
 *        composed; invalid after 15 s. The tile is asked for every turn: the scene's own frames may
 *        drop a queued ask.
 */
QColor composedPixel(GlobeView &globe, const TilePixel &at)
{
    QTest::qWait(20); // the imagery sync timer (0 ms)
    BasemapTileSource *imagery = globe.imagery();
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < 15000) {
        if (const auto image = imagery->tileImage(at.tile, true); image && !image->levels.empty())
            return image->levels[0].pixelColor(at.pixel);
        imagery->endFrame();
        QTest::qWait(10);
    }
    return {};
}

/*! \brief The composed pixel under canvas point (x, y); invalid when not placed or composed. */
QColor pixelAt(GlobeView &globe, double x, double y)
{
    const auto at = tilePixelOf(*globe.frame(), x, y);
    return at ? composedPixel(globe, *at) : QColor();
}

bool near(const QColor &a, const QColor &b, int tolerance = kTolerance)
{
    return a.isValid() && b.isValid() && std::abs(a.red() - b.red()) <= tolerance &&
           std::abs(a.green() - b.green()) <= tolerance &&
           std::abs(a.blue() - b.blue()) <= tolerance;
}

QString describe(const QColor &c)
{
    return c.isValid() ? QStringLiteral("(%1, %2, %3, %4)")
                             .arg(c.red())
                             .arg(c.green())
                             .arg(c.blue())
                             .arg(c.alpha())
                       : QStringLiteral("invalid");
}

QByteArray mismatch(const char *what, const QColor &got, const QColor &expected)
{
    return QStringLiteral("%1: %2, expected %3")
        .arg(QLatin1String(what), describe(got), describe(expected))
        .toUtf8();
}

QString wktOf(int epsg)
{
    OGRSpatialReference srs;
    srs.importFromEPSG(epsg);
    char *wkt = nullptr;
    srs.exportToWkt(&wkt);
    const QString out = QString::fromUtf8(wkt);
    CPLFree(wkt);
    return out;
}

/*! \brief A GeoPackage in EPSG:3857 holding \p squares as polygons; empty on failure. */
QString writeSquares(const QString &name, const QList<QRectF> &squares)
{
    GDALAllRegister();
    GDALDriver *driver = GetGDALDriverManager()->GetDriverByName("GPKG");
    if (!driver)
        return {};
    const QString path = outputDir() + QLatin1Char('/') + name + QStringLiteral(".gpkg");
    QFile::remove(path);
    GDALDataset *ds = driver->Create(path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr);
    if (!ds)
        return {};
    OGRSpatialReference srs;
    srs.importFromEPSG(3857);
    srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    OGRLayer *layer = ds->CreateLayer("squares", &srs, wkbPolygon, nullptr);
    bool ok = layer != nullptr;
    for (const QRectF &r : squares) {
        if (!ok)
            break;
        OGRLinearRing ring;
        ring.addPoint(r.left(), r.top());
        ring.addPoint(r.right(), r.top());
        ring.addPoint(r.right(), r.bottom());
        ring.addPoint(r.left(), r.bottom());
        ring.addPoint(r.left(), r.top());
        OGRPolygon polygon;
        polygon.addRing(&ring);
        OGRFeature *feature = OGRFeature::CreateFeature(layer->GetLayerDefn());
        feature->SetGeometry(&polygon);
        ok = layer->CreateFeature(feature) == OGRERR_NONE;
        OGRFeature::DestroyFeature(feature);
    }
    GDALClose(ds);
    return ok ? path : QString();
}

/*!
 * \brief A 3-band byte GeoTIFF in EPSG:25832, \p size pixels of \p meters each, centered on
 *        (cx, cy): \p ground everywhere but the central 8 x 8 block, which is \p mark.
 */
QString writeRgbRaster(const QString &name, double cx, double cy, int size, double meters,
                       const QColor &ground, const QColor &mark)
{
    GDALAllRegister();
    GDALDriver *driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    if (!driver)
        return {};
    const QString path = outputDir() + QLatin1Char('/') + name;
    GDALDataset *ds = driver->Create(path.toUtf8().constData(), size, size, 3, GDT_Byte, nullptr);
    if (!ds)
        return {};
    const double half = size * meters / 2.0;
    double geo[6] = {cx - half, meters, 0.0, cy + half, 0.0, -meters};
    ds->SetGeoTransform(geo);
    ds->SetProjection(wktOf(25832).toUtf8().constData());
    const int low = size / 2 - 4;
    const int high = size / 2 + 4;
    std::vector<GByte> buffer(size_t(size) * size_t(size));
    CPLErr written = CE_None;
    for (int band = 1; band <= 3 && written == CE_None; ++band) {
        const auto channel = [band](const QColor &c) {
            return GByte(band == 1 ? c.red() : band == 2 ? c.green() : c.blue());
        };
        for (int r = 0; r < size; ++r)
            for (int c = 0; c < size; ++c)
                buffer[size_t(r) * size_t(size) + size_t(c)] =
                    channel(r >= low && r < high && c >= low && c < high ? mark : ground);
        written = ds->GetRasterBand(band)->RasterIO(GF_Write, 0, 0, size, size, buffer.data(), size,
                                                    size, GDT_Byte, 0, 0);
    }
    GDALClose(ds);
    return written == CE_None ? path : QString();
}

/*! \brief EPSG:25832 and EPSG:3857 either way (x east, y north). */
bool transformPoint(int fromEpsg, int toEpsg, double &x, double &y)
{
    OGRSpatialReference from;
    OGRSpatialReference to;
    from.importFromEPSG(fromEpsg);
    to.importFromEPSG(toEpsg);
    from.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    to.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    const std::unique_ptr<OGRCoordinateTransformation> t(
        OGRCreateCoordinateTransformation(&from, &to));
    return t && t->Transform(1, &x, &y);
}

} // namespace

class TestTerrainDrape : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void subcatchmentFillsShowTheirColor();
    void extrudedFillsLeaveTheDrape();
    void polygonLayerFillsHideAndOrder();
    void rasterInUtmDrapesInPlace();
};

void TestTerrainDrape::initTestCase()
{
    QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMTerrainDrapeTests"));
    QCoreApplication::setApplicationName(QStringLiteral("TerrainDrape"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/settings"));
    QSettings().clear();
}

void TestTerrainDrape::subcatchmentFillsShowTheirColor()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.model->showSubcatchments());
    // The fills over the bundled world's land (P4.7 R23: the world is off by default).
    h.window->terrainDisplay()->setWorldBasemap(true);
    // A fill unlike the world's land. Kind symbol setters emit only repaintRequested (as the P4a
    // network): the show toggle is the style change the drape waits for.
    SWMMElementSymbol symbol = h.model->subcatchmentSymbol();
    symbol.fillColor = QColor(230, 40, 40);
    h.model->setSubcatchmentSymbol(symbol);
    h.model->setShowSubcatchments(false);
    h.model->setShowSubcatchments(true);
    const QColor fill = symbol.fillColor;
    const double cx = (kS1West + kS1East) / 2.0;
    const double cy = (kS1South + kS1North) / 2.0;

    const QColor inside = pixelAt(*h.globe, cx, cy);
    QVERIFY2(near(inside, fill), mismatch("inside S1", inside, fill));
    const QColor beside = pixelAt(*h.globe, kS1West - 100.0, cy);
    QVERIFY2(beside.isValid() && !near(beside, fill),
             qPrintable(QStringLiteral("beside S1: ") + describe(beside)));

    h.model->setShowSubcatchments(false);
    const QColor hidden = pixelAt(*h.globe, cx, cy);
    QVERIFY2(near(hidden, beside), mismatch("subcatchments hidden", hidden, beside));

    h.model->setShowSubcatchments(true);
    h.model->setOpacity(0.5);
    const QColor mixed = pixelAt(*h.globe, cx, cy);
    const QColor expected((fill.red() + beside.red()) / 2, (fill.green() + beside.green()) / 2,
                          (fill.blue() + beside.blue()) / 2);
    QVERIFY2(near(mixed, expected), mismatch("layer opacity 0.5", mixed, expected));

    QVERIFY(h.globe->imageryNames().isEmpty()); // attribution: the tile layers only
}

void TestTerrainDrape::extrudedFillsLeaveTheDrape()
{
    // Owner 2026-12-09 (EX5): an extruded subcatchment's cap carries its fill (the extrusion
    // pass), so the drape leaves it out, through the symbol change alone (B1); off, it is back.
    Harness h;
    QVERIFY(h.open());
    h.window->terrainDisplay()->setWorldBasemap(true);
    SWMMElementSymbol symbol = h.model->subcatchmentSymbol();
    symbol.fillColor = QColor(230, 40, 40);
    h.model->setSubcatchmentSymbol(symbol);
    h.model->setShowSubcatchments(false);
    h.model->setShowSubcatchments(true);
    const QColor fill = symbol.fillColor;
    const double cx = (kS1West + kS1East) / 2.0;
    const double cy = (kS1South + kS1North) / 2.0;
    const QColor flat = pixelAt(*h.globe, cx, cy);
    QVERIFY2(near(flat, fill), mismatch("inside S1", flat, fill));
    const QColor beside = pixelAt(*h.globe, kS1West - 100.0, cy);
    QVERIFY2(beside.isValid() && !near(beside, fill),
             qPrintable(QStringLiteral("beside S1: ") + describe(beside)));

    symbol.extrusionEnabled = true;
    h.model->setSubcatchmentSymbol(symbol);
    QVERIFY(subcatchmentFills(*h.model).polygons.isEmpty());
    const QColor extruded = pixelAt(*h.globe, cx, cy);
    QVERIFY2(near(extruded, beside), mismatch("extruded", extruded, beside));

    symbol.extrusionEnabled = false;
    h.model->setSubcatchmentSymbol(symbol);
    QCOMPARE(subcatchmentFills(*h.model).polygons.size(), 1);
    const QColor back = pixelAt(*h.globe, cx, cy);
    QVERIFY2(near(back, fill), mismatch("extrusion off", back, fill));
}

void TestTerrainDrape::polygonLayerFillsHideAndOrder()
{
    Harness h;
    QVERIFY(h.open());
    const QString path = writeSquares(QStringLiteral("squares"), {kSquareClear, kSquareInS1});
    QVERIFY2(!path.isEmpty(), "the GeoPackage");
    auto *vector = new GISVectorLayer(path, {}, h.ws);
    h.canvas->addLayer(vector, false);
    const QColor blue(30, 60, 230);
    GISVectorSymbol symbol = vector->symbol();
    symbol.polygonFill = QBrush(blue);
    symbol.polygonOutline = QPen(Qt::NoPen);
    vector->setSymbol(symbol);

    const QPointF clear = kSquareClear.center();
    const QColor filled = pixelAt(*h.globe, clear.x(), clear.y());
    QVERIFY2(near(filled, blue), mismatch("the square's center", filled, blue));
    vector->setVisible(false);
    const QColor hidden = pixelAt(*h.globe, clear.x(), clear.y());
    QVERIFY2(hidden.isValid() && !near(hidden, blue),
             qPrintable(QStringLiteral("hidden layer: ") + describe(hidden)));
    vector->setVisible(true);

    // Where the second square lies inside S1, the upper layer's fill shows.
    const QColor fill = h.model->subcatchmentSymbol().fillColor;
    const int vectorIndex = h.canvas->layers().indexOf(vector);
    const int modelIndex = h.canvas->layers().indexOf(h.model);
    QVERIFY(vectorIndex >= 0 && modelIndex >= 0);
    const bool vectorAbove = vectorIndex > modelIndex;
    const QPointF overlap = kSquareInS1.center();
    const QColor upper = pixelAt(*h.globe, overlap.x(), overlap.y());
    QVERIFY2(near(upper, vectorAbove ? blue : fill),
             mismatch("the upper layer", upper, vectorAbove ? blue : fill));
    h.canvas->moveLayer(vectorIndex, modelIndex, false);
    const QColor swapped = pixelAt(*h.globe, overlap.x(), overlap.y());
    QVERIFY2(near(swapped, vectorAbove ? fill : blue),
             mismatch("after the move", swapped, vectorAbove ? fill : blue));
}

void TestTerrainDrape::rasterInUtmDrapesInPlace()
{
    Harness h;
    QVERIFY(h.open());
    // The raster's center, north-east of the nodes, in EPSG:25832.
    double ux = 1161200.0;
    double uy = 7430100.0;
    QVERIFY(transformPoint(3857, 25832, ux, uy));
    const QColor ground(0, 160, 0);
    const QColor mark(200, 0, 200);
    const QString path =
        writeRgbRaster(QStringLiteral("rgb_25832.tif"), ux, uy, 40, 2.5, ground, mark);
    QVERIFY2(!path.isEmpty(), "the GeoTIFF");
    auto *raster = new GISRasterLayer(path, h.ws);
    h.canvas->addLayer(raster, false);
    const auto at = [&](double eastMeters) {
        double x = ux + eastMeters;
        double y = uy;
        return transformPoint(25832, 3857, x, y) ? pixelAt(*h.globe, x, y) : QColor();
    };

    const QColor center = at(0.0);
    QVERIFY2(near(center, mark), mismatch("the marked block", center, mark));
    const QColor beside = at(30.0);
    QVERIFY2(near(beside, ground), mismatch("the ground", beside, ground));
    const QColor outside = at(80.0);
    QVERIFY2(outside.isValid() && !near(outside, ground) && !near(outside, mark),
             qPrintable(QStringLiteral("outside the raster: ") + describe(outside)));
    raster->setVisible(false);
    const QColor hidden = at(0.0);
    QVERIFY2(near(hidden, outside), mismatch("raster hidden", hidden, outside));
}

QTEST_MAIN(TestTerrainDrape)
#include "test_terrain_drape.moc"
