/**
 * @file      test_imagery_surface.cpp
 * @brief     Stream I2 (owner 2026-12-11): an imagery layer's surface in the 3D view.
 * @details   The owner asked for the basemap, WMTS and WMS imagery to be draped on the ground of
 *            their choice, configured in each imagery layer's Symbology tab. The choice is a value
 *            on the layer (OpenSWMMVisLayer::sceneSurface, SceneSurface): follow the 3D Display's
 *            Ground (the default), a named terrain, the 2D mesh bed, the flat plane, or not shown
 *            in 3D. The Layer Properties dialog's Symbology tab and the Layer Styling dock show the
 *            same "Drape on" drop-down (ImagerySymbologyPanel) for XYZ, WMTS and WMS layers, fed
 *            by the document's TerrainDisplayModel; the project file keeps the choice; a layer not
 *            shown in 3D leaves the globe's imagery.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/openswmmvislayer.h"
#include "layers/scenesurface.h"
#include "layers/wmslayer.h"
#include "layers/wmtslayer.h"
#include "layers/xyztilelayer.h"
#include "map/mapcanvas.h"
#include "project/openswmmvisworkspace.h"
#include "project/projectserializer.h"
#include "scene/basemaptilesource.h"
#include "scene/globeview.h"
#include "scene/terraindisplaymodel.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/layerstyledialog.h"
#include "ui/panels/imagerysymbologypanel.h"
#include "ui/panels/layerstylingdock.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTest>
#include <QUrl>

#include <algorithm>

using openswmmvis::scene::GlobeView;
using openswmmvis::scene::TerrainDisplayModel;
using openswmmvis::ui::ImagerySymbologyPanel;
using openswmmvis::ui::LayerStyleDialog;
using openswmmvis::ui::LayerStylingDock;
using openswmmvis::scene::BasemapTileSource;
using Kind = SceneSurface::Kind;

namespace
{

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."))).filePath(name);
}

QString output(const QString &name)
{
    const QString dir = QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT);
    QDir().mkpath(dir);
    return QDir(dir).filePath(name);
}

/*! \brief The surface of the terrain at \p path (a braced value has a comma: not for a macro). */
SceneSurface terrain(const QString &path)
{
    return SceneSurface{Kind::Terrain, path};
}

/*! \brief A tile URL nothing answers (the discard port refuses the connection at once). */
QString deadUrl(const QString &name)
{
    return QStringLiteral("http://127.0.0.1:9/%1/{z}/{x}/{y}.png").arg(name);
}

/*! \brief A shown project window, with the 3D Scene when \p scene. */
struct Harness {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    MapCanvas *canvas = nullptr;
    GlobeView *globe = nullptr;

    bool open(bool scene)
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window = new SWMMVisProjectWindow(
            ws, fixture(QStringLiteral("implicit_backward_euler.inp")), nullptr);
        QList<QString> warnings, errors;
        if (!window->loadModel(warnings, errors))
            return false;
        window->resize(900, 700);
        window->show();
        if (!QTest::qWaitForWindowExposed(window))
            return false;
        QTest::qWait(100);
        canvas = window->canvas();
        if (!scene)
            return canvas != nullptr;
        window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        globe = window->globeView();
        QTest::qWait(50);
        return globe != nullptr;
    }
    ~Harness()
    {
        delete window;
        delete ws;
    }
};

bool rowEnabled(const QComboBox *combo, int row)
{
    return bool(combo->model()->flags(combo->model()->index(row, 0)) & Qt::ItemIsEnabled);
}

QString rowTip(const QComboBox *combo, int row)
{
    return combo->itemData(row, Qt::ToolTipRole).toString();
}

QStringList rowTexts(const QComboBox *combo)
{
    QStringList out;
    for (int row = 0; row < combo->count(); ++row)
        out << combo->itemText(row);
    return out;
}

QJsonArray basemapsOf(const QString &oswp)
{
    QFile file(oswp);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll())
        .object()
        .value(QStringLiteral("basemaps"))
        .toArray();
}

QJsonObject basemapNamed(const QJsonArray &basemaps, const QString &name)
{
    for (const QJsonValue &v : basemaps)
        if (v.toObject().value(QStringLiteral("name")).toString() == name)
            return v.toObject();
    return {};
}

template <class Layer> Layer *layerNamed(const MapCanvas *canvas, const QString &name)
{
    for (OpenSWMMVisLayer *layer : canvas->layers())
        if (auto *typed = qobject_cast<Layer *>(layer); typed && typed->name() == name)
            return typed;
    return nullptr;
}

bool globeHas(const GlobeView *globe, const QString &urlTemplate)
{
    const QList<BasemapTileSource::Layer> layers = globe->imagery()->layers();
    return std::any_of(layers.cbegin(), layers.cend(), [&](const BasemapTileSource::Layer &l) {
        return l.urlTemplate == urlTemplate;
    });
}

} // namespace

class TestImagerySurface : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void theSurfaceIsALayerValue();
    void thePanelListsTheChoices();
    void theDialogAndTheDockShowThePanel();
    void theSurfaceSurvivesSaveAndReopen();
    void aHiddenLayerLeavesTheGlobe();
};

void TestImagerySurface::initTestCase()
{
    QDir().mkpath(QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT));
}

void TestImagerySurface::theSurfaceIsALayerValue()
{
    // The value: follow the Ground unless told otherwise; equal by kind and terrain.
    SceneSurface surface;
    QVERIFY(surface.kind == Kind::FollowGround);
    QVERIFY(surface.terrainPath.isEmpty());
    const SceneSurface city{Kind::Terrain, QStringLiteral("/dem/city.tif")};
    const SceneSurface lidar{Kind::Terrain, QStringLiteral("/dem/lidar.tif")};
    QVERIFY(city == city);
    QVERIFY(!(city == lidar));
    QVERIFY(!(city == SceneSurface{Kind::MeshBed}));

    // The project file's form, by name, round-tripped; an empty or unknown record is the default.
    for (const SceneSurface &s : {SceneSurface{}, city, SceneSurface{Kind::MeshBed},
                                  SceneSurface{Kind::FlatPlane}, SceneSurface{Kind::Hidden}})
        QVERIFY2(SceneSurface::fromJson(s.toJson()) == s,
                 qPrintable(QJsonDocument(s.toJson()).toJson()));
    QCOMPARE(city.toJson().value(QStringLiteral("kind")).toString(), QStringLiteral("terrain"));
    QCOMPARE(city.toJson().value(QStringLiteral("terrain")).toString(),
             QStringLiteral("/dem/city.tif"));
    QCOMPARE(SceneSurface{Kind::MeshBed}.toJson().value(QStringLiteral("kind")).toString(),
             QStringLiteral("meshBed"));
    QCOMPARE(SceneSurface{Kind::Hidden}.toJson().value(QStringLiteral("kind")).toString(),
             QStringLiteral("hidden"));
    QVERIFY(SceneSurface::fromJson(QJsonObject()) == SceneSurface{});
    QJsonObject odd;
    odd.insert(QStringLiteral("kind"), QStringLiteral("moon"));
    QVERIFY(SceneSurface::fromJson(odd) == SceneSurface{});

    // On a layer: a change is one signal; the same value again is none.
    XYZTileLayer layer(deadUrl(QStringLiteral("value")));
    QVERIFY(layer.sceneSurface() == SceneSurface{});
    QSignalSpy changed(&layer, &OpenSWMMVisLayer::sceneSurfaceChanged);
    layer.setSceneSurface(SceneSurface{Kind::MeshBed});
    QCOMPARE(changed.count(), 1);
    QVERIFY(layer.sceneSurface() == SceneSurface{Kind::MeshBed});
    layer.setSceneSurface(SceneSurface{Kind::MeshBed});
    QCOMPARE(changed.count(), 1);
    layer.setSceneSurface(city);
    layer.setSceneSurface(lidar); // another terrain of the same kind is a change
    QCOMPARE(changed.count(), 3);
    QVERIFY(layer.sceneSurface() == lidar);
}

void TestImagerySurface::thePanelListsTheChoices()
{
    TerrainDisplayModel model;
    XYZTileLayer layer(deadUrl(QStringLiteral("panel")));
    ImagerySymbologyPanel panel(&layer);
    panel.setTerrainDisplay(&model);
    QComboBox *combo = panel.surfaceCombo();
    QVERIFY(combo);

    // Its words: a "3D display" group with the "Drape on" drop-down.
    const QList<QGroupBox *> groups = panel.findChildren<QGroupBox *>();
    QVERIFY2(
        std::any_of(groups.cbegin(), groups.cend(),
                    [](const QGroupBox *g) { return g->title() == QStringLiteral("3D display"); }),
        "no \"3D display\" group");
    const QList<QLabel *> labels = panel.findChildren<QLabel *>();
    QVERIFY2(std::any_of(labels.cbegin(), labels.cend(),
                         [](const QLabel *l) { return l->text() == QStringLiteral("Drape on"); }),
             "no \"Drape on\" label");

    // Nothing in the document: the Ground, the mesh bed grayed with its reason, the plane, hidden.
    QCOMPARE(rowTexts(combo),
             QStringList({QStringLiteral("Follow the 3D Display's Ground"),
                          QStringLiteral("2D mesh bed"), QStringLiteral("Flat plane"),
                          QStringLiteral("Not shown in 3D")}));
    QCOMPARE(combo->currentIndex(), 0);
    QVERIFY(rowEnabled(combo, 0) && !rowEnabled(combo, 1) && rowEnabled(combo, 2) &&
            rowEnabled(combo, 3));
    QVERIFY2(rowTip(combo, 1).contains(QStringLiteral("no 2D mesh")), qPrintable(rowTip(combo, 1)));

    // A mesh and two terrains: the terrains by name, every row selectable.
    model.setMeshAvailable(true);
    model.setTerrainChoices({{QStringLiteral("City DEM"), QStringLiteral("/dem/city.tif")},
                             {QStringLiteral("Lidar 2024"), QStringLiteral("/dem/lidar.tif")}});
    QCOMPARE(rowTexts(combo),
             QStringList({QStringLiteral("Follow the 3D Display's Ground"),
                          QStringLiteral("Terrain: City DEM"),
                          QStringLiteral("Terrain: Lidar 2024"), QStringLiteral("2D mesh bed"),
                          QStringLiteral("Flat plane"), QStringLiteral("Not shown in 3D")}));
    for (int row = 0; row < combo->count(); ++row)
        QVERIFY2(rowEnabled(combo, row), qPrintable(combo->itemText(row)));
    QCOMPARE(combo->currentIndex(), 0);

    // Choosing writes the layer.
    QSignalSpy changed(&layer, &OpenSWMMVisLayer::sceneSurfaceChanged);
    combo->setCurrentIndex(2);
    QVERIFY(layer.sceneSurface() == terrain(QStringLiteral("/dem/lidar.tif")));
    combo->setCurrentIndex(3);
    QVERIFY(layer.sceneSurface() == SceneSurface{Kind::MeshBed});
    combo->setCurrentIndex(5);
    QVERIFY(layer.sceneSurface() == SceneSurface{Kind::Hidden});
    QCOMPARE(changed.count(), 3);

    // The layer changed elsewhere (the other editor): the drop-down follows, writing nothing.
    layer.setSceneSurface(SceneSurface{Kind::FlatPlane});
    QCOMPARE(combo->currentIndex(), 4);
    layer.setSceneSurface(terrain(QStringLiteral("/dem/city.tif")));
    QCOMPARE(combo->currentIndex(), 1);
    QCOMPARE(changed.count(), 5);

    // The chosen terrain leaves the project: its row stays, grayed, so the choice is still
    // shown truthfully; choosing another row replaces it.
    model.setTerrainChoices({{QStringLiteral("Lidar 2024"), QStringLiteral("/dem/lidar.tif")}});
    QVERIFY(layer.sceneSurface() == terrain(QStringLiteral("/dem/city.tif")));
    QVERIFY2(combo->currentText().startsWith(QStringLiteral("Terrain: city.tif")),
             qPrintable(combo->currentText()));
    QVERIFY(!rowEnabled(combo, combo->currentIndex()));
    QVERIFY2(rowTip(combo, combo->currentIndex()).contains(QStringLiteral("not in this project")),
             qPrintable(rowTip(combo, combo->currentIndex())));
    QCOMPARE(combo->count(), 6);
    combo->setCurrentIndex(0);
    QVERIFY(layer.sceneSurface() == SceneSurface{});
    QCOMPARE(rowTexts(combo),
             QStringList({QStringLiteral("Follow the 3D Display's Ground"),
                          QStringLiteral("Terrain: Lidar 2024"), QStringLiteral("2D mesh bed"),
                          QStringLiteral("Flat plane"), QStringLiteral("Not shown in 3D")}));

    // The mesh leaves: its row grays; a layer on it keeps its choice, shown grayed.
    layer.setSceneSurface(SceneSurface{Kind::MeshBed});
    model.setMeshAvailable(false);
    QCOMPARE(combo->currentText(), QStringLiteral("2D mesh bed"));
    QVERIFY(!rowEnabled(combo, combo->currentIndex()));
    QVERIFY(layer.sceneSurface() == SceneSurface{Kind::MeshBed});
}

void TestImagerySurface::theDialogAndTheDockShowThePanel()
{
    using openswmmvis::ui::LayerCapability;
    using openswmmvis::ui::layerCapabilities;
    TerrainDisplayModel model;
    model.setTerrainChoices({{QStringLiteral("City DEM"), QStringLiteral("/dem/city.tif")}});
    XYZTileLayer xyz(deadUrl(QStringLiteral("dialog")));
    WMTSLayer wmts(QUrl(QStringLiteral("http://127.0.0.1:9/wmts")));
    WMSLayer wms(QUrl(QStringLiteral("http://127.0.0.1:9/wms")));
    for (OpenSWMMVisLayer *layer :
         {static_cast<OpenSWMMVisLayer *>(&xyz), static_cast<OpenSWMMVisLayer *>(&wmts),
          static_cast<OpenSWMMVisLayer *>(&wms)}) {
        QVERIFY2(layerCapabilities(layer) & LayerCapability::Symbology,
                 qPrintable(layer->metaObject()->className()));
        LayerStyleDialog dialog(layer);
        dialog.setTerrainDisplay(&model);
        auto *tabs = dialog.findChild<QTabWidget *>(QStringLiteral("tabs"));
        QVERIFY(tabs);
        int symbology = -1;
        for (int i = 0; i < tabs->count(); ++i)
            if (tabs->tabText(i).remove(QLatin1Char('&')) == QStringLiteral("Symbology"))
                symbology = i;
        QVERIFY2(symbology >= 0, qPrintable(layer->metaObject()->className()));
        auto *panel = tabs->widget(symbology)->findChild<ImagerySymbologyPanel *>();
        QVERIFY2(panel, qPrintable(layer->metaObject()->className()));
        QVERIFY2(rowTexts(panel->surfaceCombo()).contains(QStringLiteral("Terrain: City DEM")),
                 qPrintable(rowTexts(panel->surfaceCombo()).join(QStringLiteral(" | "))));
        // The dialog's drop-down edits the layer like the dock's.
        panel->surfaceCombo()->setCurrentIndex(1);
        QVERIFY(layer->sceneSurface() == terrain(QStringLiteral("/dem/city.tif")));
        layer->setSceneSurface(SceneSurface{});
    }

    // The Layer Styling dock shows the same group for an imagery layer, nothing for no layer.
    LayerStylingDock dock;
    dock.setTerrainDisplay(&model);
    dock.setLayer(&xyz);
    auto *docked = dock.findChild<ImagerySymbologyPanel *>();
    QVERIFY(docked);
    QVERIFY(rowTexts(docked->surfaceCombo()).contains(QStringLiteral("Terrain: City DEM")));
    docked->surfaceCombo()->setCurrentIndex(1);
    QVERIFY(xyz.sceneSurface() == terrain(QStringLiteral("/dem/city.tif")));
    dock.setLayer(nullptr);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(!dock.findChild<ImagerySymbologyPanel *>());
    dock.setLayer(&wms);
    QVERIFY(dock.findChild<ImagerySymbologyPanel *>());
}

void TestImagerySurface::theSurfaceSurvivesSaveAndReopen()
{
    const QString oswp = output(QStringLiteral("imagery_surface.oswp"));
    const QString bed = deadUrl(QStringLiteral("bed"));
    const QString ground = deadUrl(QStringLiteral("ground"));
    QString error;
    {
        Harness h;
        QVERIFY(h.open(false));
        auto *onBed = new XYZTileLayer(bed, 256, h.canvas);
        onBed->setName(QStringLiteral("On the bed"));
        onBed->setSceneSurface(SceneSurface{Kind::MeshBed});
        auto *onGround = new XYZTileLayer(ground, 256, h.canvas);
        onGround->setName(QStringLiteral("On the Ground"));
        auto *wmts = new WMTSLayer(QUrl(QStringLiteral("http://127.0.0.1:9/wmts")), h.ws);
        wmts->setName(QStringLiteral("On the city"));
        wmts->setSceneSurface(terrain(QStringLiteral("/dem/city.tif")));
        auto *wms = new WMSLayer(QUrl(QStringLiteral("http://127.0.0.1:9/wms")), h.ws);
        wms->setName(QStringLiteral("Not in 3D"));
        wms->setSceneSurface(SceneSurface{Kind::Hidden});
        for (OpenSWMMVisLayer *layer :
             {static_cast<OpenSWMMVisLayer *>(onBed), static_cast<OpenSWMMVisLayer *>(onGround),
              static_cast<OpenSWMMVisLayer *>(wmts), static_cast<OpenSWMMVisLayer *>(wms)})
            h.canvas->addLayer(layer, false);
        QVERIFY2(ProjectSerializer::saveToFile(oswp, h.window, &error), qPrintable(error));
    }
    // The file: the choice by name on each layer that has one; none on the default.
    const QJsonArray basemaps = basemapsOf(oswp);
    QCOMPARE(basemaps.size(), 4);
    const auto surfaceOf = [&](const QString &name) {
        return basemapNamed(basemaps, name).value(QStringLiteral("sceneSurface")).toObject();
    };
    QCOMPARE(surfaceOf(QStringLiteral("On the bed")).value(QStringLiteral("kind")).toString(),
             QStringLiteral("meshBed"));
    QCOMPARE(surfaceOf(QStringLiteral("On the city")).value(QStringLiteral("kind")).toString(),
             QStringLiteral("terrain"));
    QCOMPARE(surfaceOf(QStringLiteral("On the city")).value(QStringLiteral("terrain")).toString(),
             QStringLiteral("/dem/city.tif"));
    QCOMPARE(surfaceOf(QStringLiteral("Not in 3D")).value(QStringLiteral("kind")).toString(),
             QStringLiteral("hidden"));
    QVERIFY(!basemapNamed(basemaps, QStringLiteral("On the Ground"))
                 .contains(QStringLiteral("sceneSurface")));
    {
        Harness h;
        QVERIFY(h.open(false));
        QVERIFY2(ProjectSerializer::applyFromFile(oswp, h.window, &error), qPrintable(error));
        auto *onBed = layerNamed<XYZTileLayer>(h.canvas, QStringLiteral("On the bed"));
        auto *onGround = layerNamed<XYZTileLayer>(h.canvas, QStringLiteral("On the Ground"));
        auto *wmts = layerNamed<WMTSLayer>(h.canvas, QStringLiteral("On the city"));
        auto *wms = layerNamed<WMSLayer>(h.canvas, QStringLiteral("Not in 3D"));
        QVERIFY(onBed && onGround && wmts && wms);
        QVERIFY(onBed->sceneSurface() == SceneSurface{Kind::MeshBed});
        QVERIFY(onGround->sceneSurface() == SceneSurface{});
        QVERIFY(wmts->sceneSurface() == terrain(QStringLiteral("/dem/city.tif")));
        QVERIFY(wms->sceneSurface() == SceneSurface{Kind::Hidden});
    }
}

void TestImagerySurface::aHiddenLayerLeavesTheGlobe()
{
    Harness h;
    QVERIFY(h.open(true));
    const QString url = deadUrl(QStringLiteral("globe"));
    auto *layer = new XYZTileLayer(url, 256, h.canvas);
    layer->setName(QStringLiteral("Imagery"));
    h.canvas->addLayer(layer, false);
    QTRY_VERIFY2(globeHas(h.globe, url), "the visible imagery layer is not in the globe");

    // Not shown in 3D: out of the globe's imagery; the 2D map is not this test's concern.
    layer->setSceneSurface(SceneSurface{Kind::Hidden});
    QTRY_VERIFY2(!globeHas(h.globe, url), "a layer not shown in 3D stayed in the globe");
    layer->setSceneSurface(SceneSurface{});
    QTRY_VERIFY2(globeHas(h.globe, url), "the layer did not come back to the globe");
}

QTEST_MAIN(TestImagerySurface)
#include "test_imagery_surface.moc"
