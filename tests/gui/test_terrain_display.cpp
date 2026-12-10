/**
 * @file      test_terrain_display.cpp
 * @brief     3D globe viewer P3.1: the terrain-display model and its chrome (P3 sub-plan section 4,
 *            `test_terrain_display`; design spec sections 3, 7 and 8).
 * @details   - The model: defaults, clamps, one signal per change, the source.
 *            - The popover: opens from the Terrain button, right edges aligned, 8 above the row;
 *              252 wide, padding 12, four 26-high rows 8 apart; labels, value texts, the slider
 *              layout, the 30 x 16 toggle, the raised fill (light, dark, high contrast); edits
 *              reach the model and the model's changes show; Esc, a press outside and the button
 *              close it.
 *            - The View tab's 3D Display group (exaggeration, surface, network, world basemap,
 *              surface color; owner 2026-12-09) and the Terrain tab's Terrain Display group
 *              (opacity, hillshade, elevation tint) edit the same model as the popover.
 *            - The Layers dock tags the active terrain's row "terrain"; the document's model
 *              source follows the active terrain and its vertical unit.
 *            - The display values survive save and reopen; defaults are not written.
 *            - P4.7 (R23): the world basemap (off by default) and the surface color (by default the
 *              2D map's background): the model, the 3D Display group's World Basemap and Surface
 *              Color, and what the 3D view hands its renderer and imagery.
 *            - P4.7 (R17): the network placement (On surface by default): the model, the 3D
 *              Display group's Network list, save and reopen.
 *            Settings live in tests/output/globe3d/p3/p3.1/settings (reviewable).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/gisrasterlayer.h"
#include "map/mapcanvas.h"
#include "project/openswmmvisworkspace.h"
#include "project/projectserializer.h"
#include "scene/basemaptilesource.h"
#include "scene/globesceneitem.h"
#include "scene/globeview.h"
#include "scene/terraindisplaymodel.h"
#include "swmmvisprojectwindow.h"
#include "ui/panels/layertreepanel.h"
#include "ui/theme/thememanager.h"
#include "ui/toolbars/ribbongroup.h"
#include "ui/toolbars/terraintoolbar.h"
#include "ui/toolbars/viewtoolbar.h"
#include "ui/widgets/overlaychrome.h"
#include "ui/widgets/terrainpopover.h"
#include "ui/widgets/viewcontrolsoverlay.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QColorDialog>
#include <QMenu>
#include <QComboBox>
#include <QCheckBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QSettings>
#include <QSignalSpy>
#include <QSlider>
#include <QTimer>
#include <QSortFilterProxyModel>
#include <QTest>
#include <QTreeView>

#include <algorithm>
#include <cmath>

using openswmmvis::scene::GlobeView;
using openswmmvis::scene::TerrainDisplayModel;
using openswmmvis::scene::TerrainSource;
using openswmmvis::ui::OverlayColors;
using openswmmvis::ui::TerrainPopover;
using openswmmvis::ui::ThemeManager;
using openswmmvis::ui::ViewControlsOverlay;
using openswmmvis::ui::ViewControlsState;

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

/*! \brief A shown project window with the 3D Scene. */
struct Harness {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    MapCanvas *canvas = nullptr;
    GlobeView *globe = nullptr;

    bool open(bool scene = true)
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
        canvas->setExtent(MapExtent(-200.0, -300.0, 566.0, 300.0), false);
        if (!scene)
            return canvas != nullptr;
        window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        globe = window->globeView();
        QTest::qWait(50);
        return globe && globe->viewControls();
    }
    ~Harness()
    {
        delete window;
        delete ws;
    }
};

/*! \brief The widget's own pixel at \p at (its coordinates), as painted with its children. */
QColor pixel(QWidget *widget, const QPoint &at)
{
    return widget->grab(QRect(at, QSize(1, 1))).toImage().pixelColor(0, 0);
}

int colorDistance(const QColor &a, const QColor &b)
{
    return std::max({std::abs(a.red() - b.red()), std::abs(a.green() - b.green()),
                     std::abs(a.blue() - b.blue())});
}

QString describe(const QColor &c)
{
    return c.name();
}

/*! \brief The proxy index of \p layer's own row in the tree, searching under every category. */
QModelIndex layerRow(QTreeView *tree, const LayerTreePanel &panel, OpenSWMMVisLayer *layer,
                     const QModelIndex &parent = QModelIndex())
{
    const QAbstractItemModel *model = tree->model();
    const auto *proxy = qobject_cast<const QSortFilterProxyModel *>(model);
    for (int row = 0; row < model->rowCount(parent); ++row) {
        const QModelIndex index = model->index(row, 0, parent);
        const QModelIndex source = proxy ? proxy->mapToSource(index) : index;
        if (source.internalPointer() == layer && panel.model()->layerForIndex(source) == layer)
            return index;
        if (const QModelIndex below = layerRow(tree, panel, layer, index); below.isValid())
            return below;
    }
    return {};
}

QJsonObject canvasBlock(const QString &oswp)
{
    QFile file(oswp);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll())
        .object()
        .value(QStringLiteral("canvas"))
        .toObject();
}

} // namespace

class TestTerrainDisplay : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanup();

    void modelClampsAndSignals();
    void popoverPerSpec_data();
    void popoverPerSpec();
    void tabGroupAndPopoverShareTheModel();
    void layersTagAndTheDocumentsSource();
    void displaySurvivesSaveAndReopen();
    void worldBasemapAndSurfaceColor();
    void meshPlacementChoosesTheMode();
    void networkPlacementChoosesTheMode();
    void heightSourceAndSurfaceKind();
    void surfaceComboSetsTheHeightSource();
    void networkComboStaysLiveOverThePlane();
};

void TestTerrainDisplay::initTestCase()
{
    QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMTerrainDisplayTests"));
    QCoreApplication::setApplicationName(QStringLiteral("TerrainDisplay"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/settings"));
    QSettings().clear();
    ViewControlsState::instance()->reload();
    ThemeManager::instance()->setMotionPreference(ThemeManager::Preference::On);
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

void TestTerrainDisplay::cleanup()
{
    ThemeManager::instance()->setContrastPreference(ThemeManager::Preference::Off);
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

void TestTerrainDisplay::modelClampsAndSignals()
{
    TerrainDisplayModel model;
    QCOMPARE(model.exaggeration(), 1.0);
    QCOMPARE(model.opacity(), 1.0);
    QVERIFY(model.hillshade());
    QVERIFY(!model.elevationTint());
    QVERIFY(model.isDefaultDisplay());
    QVERIFY(!model.hasTerrain());
    QCOMPARE(TerrainDisplayModel::kSunAzimuth, 315.0);
    QCOMPARE(TerrainDisplayModel::kSunAltitude, 45.0);

    QSignalSpy display(&model, &TerrainDisplayModel::displayChanged);
    model.setExaggeration(3.0);
    QCOMPARE(display.count(), 1);
    model.setExaggeration(3.0); // no change, no signal
    QCOMPARE(display.count(), 1);
    QVERIFY(!model.isDefaultDisplay());
    model.setExaggeration(500.0);
    QCOMPARE(model.exaggeration(), TerrainDisplayModel::kMaxExaggeration);
    model.setExaggeration(0.0);
    QCOMPARE(model.exaggeration(), TerrainDisplayModel::kMinExaggeration);
    model.setOpacity(-1.0);
    QCOMPARE(model.opacity(), 0.0);
    model.setOpacity(2.0);
    QCOMPARE(model.opacity(), 1.0);
    model.setHillshade(false);
    model.setElevationTint(true);
    QCOMPARE(display.count(), 7);
    model.setDisplay(TerrainDisplayModel::Display{});
    QCOMPARE(display.count(), 8);
    QVERIFY(model.isDefaultDisplay());

    QSignalSpy source(&model, &TerrainDisplayModel::sourceChanged);
    TerrainSource s;
    s.path = QStringLiteral("/dem/srtm.tif");
    s.name = QStringLiteral("SRTM");
    s.metersPerUnit = 0.3048;
    model.setSource(s);
    QCOMPARE(source.count(), 1);
    QVERIFY(model.hasTerrain());
    QCOMPARE(model.source().name, QStringLiteral("SRTM"));
    model.setSource(s);
    QCOMPARE(source.count(), 1);
    model.setSource(TerrainSource{});
    QCOMPARE(source.count(), 2);
    QVERIFY(!model.hasTerrain());
    QCOMPARE(display.count(), 8);
}

void TestTerrainDisplay::popoverPerSpec_data()
{
    QTest::addColumn<int>("mode");
    QTest::addColumn<bool>("contrast");
    QTest::newRow("light") << int(ThemeManager::Mode::Light) << false;
    QTest::newRow("dark") << int(ThemeManager::Mode::Dark) << false;
    QTest::newRow("high contrast") << int(ThemeManager::Mode::Light) << true;
}

void TestTerrainDisplay::popoverPerSpec()
{
    QFETCH(int, mode);
    QFETCH(bool, contrast);
    ThemeManager::instance()->setMode(ThemeManager::Mode(mode));
    ThemeManager::instance()->setContrastPreference(contrast ? ThemeManager::Preference::On
                                                             : ThemeManager::Preference::Off);
    Harness h;
    QVERIFY(h.open());
    ViewControlsOverlay *controls = h.globe->viewControls();
    QAbstractButton *terrain = controls->terrainButton();
    TerrainDisplayModel *model = h.window->terrainDisplay();
    QVERIFY(model);
    // The document's model enables the button (R8 lifted) and backs the popover.
    QVERIFY(terrain->isEnabled());
    TerrainPopover *popover = controls->terrainPopover();
    QVERIFY(popover);
    QCOMPARE(popover->model(), model);
    QVERIFY(!popover->isVisible());
    QVERIFY(!terrain->isChecked());
    QCOMPARE(popover->accessibleName(), QStringLiteral("Terrain display"));

    QTest::mouseClick(terrain, Qt::LeftButton);
    QVERIFY(popover->isVisible());
    QVERIFY(terrain->isChecked());
    // The card: 252 wide, right edges aligned with the row, 8 above it.
    const QRect row = controls->rowRect();
    const QRect card = popover->cardRect().translated(popover->pos());
    QCOMPARE(card.width(), TerrainPopover::kWidth);
    QCOMPARE(card.width(), 252);
    QCOMPARE(card.height(), 152);
    QCOMPARE(card.right(), row.right());
    QCOMPARE(row.top() - (card.bottom() + 1), 8);
    // Four 26-high rows inside the 12 padding, 8 apart.
    QCOMPARE(popover->rowRect(0).topLeft() - popover->cardRect().topLeft(), QPoint(12, 12));
    for (int r = 0; r < TerrainPopover::kRows; ++r) {
        QCOMPARE(popover->rowRect(r).height(), 26);
        QCOMPARE(popover->rowRect(r).width(), 252 - 24);
        if (r > 0)
            QCOMPARE(popover->rowRect(r).top() - (popover->rowRect(r - 1).bottom() + 1), 8);
    }
    QCOMPARE(popover->rowRect(3).bottom() + 1 + 12, popover->cardRect().bottom() + 1);
    QCOMPARE(popover->labelText(TerrainPopover::Header), QStringLiteral("Terrain"));
    QCOMPARE(popover->labelText(TerrainPopover::Exaggeration), QStringLiteral("Exaggeration"));
    QCOMPARE(popover->labelText(TerrainPopover::Opacity), QStringLiteral("Opacity"));
    QCOMPARE(popover->labelText(TerrainPopover::Hillshade), QStringLiteral("Hillshade"));
    QCOMPARE(popover->sourceText(), QStringLiteral("(none)"));
    QCOMPARE(popover->valueText(TerrainPopover::Exaggeration), QString::fromUtf8("1.0×"));
    QCOMPARE(popover->valueText(TerrainPopover::Opacity), QStringLiteral("100 %"));
    // Slider rows: an 86 label, the slider, a 40 value; the toggle is 30 x 16 at the row's end.
    const QRect r1 = popover->rowRect(TerrainPopover::Exaggeration);
    QCOMPARE(popover->exaggerationSlider()->geometry().left(), r1.left() + 86 + 8);
    QCOMPARE(popover->exaggerationSlider()->geometry().right(), r1.right() - 40 - 8);
    QCOMPARE(popover->opacitySlider()->geometry().left(),
             popover->rowRect(TerrainPopover::Opacity).left() + 86 + 8);
    QCOMPARE(popover->hillshadeToggle()->size(), QSize(30, 16));
    QCOMPARE(popover->hillshadeToggle()->geometry().right(),
             popover->rowRect(TerrainPopover::Hillshade).right());
    QVERIFY(popover->hillshadeToggle()->property("chromeToggle").toBool());
    QVERIFY(popover->hillshadeToggle()->isChecked());
    // The card is raised: sampled left of the header's text, between the header and row 1.
    const OverlayColors colors = OverlayColors::current();
    const QPoint spot(popover->rowRect(0).left() + 2, popover->rowRect(0).bottom() + 4);
    const QColor fill = pixel(popover, spot);
    QVERIFY2(colorDistance(fill, colors.raised) <= 2,
             qPrintable(describe(fill) + QStringLiteral(" vs ") + describe(colors.raised)));
    QCOMPARE(colors.dark, mode == int(ThemeManager::Mode::Dark));
    // For review: the popover over the controls' corner of the map.
    {
        const QRect corner = card.united(controls->rowRect()).adjusted(-30, -30, 30, 30);
        h.globe->grab(corner.intersected(h.globe->rect()))
            .save(output(QStringLiteral("popover_%1.png")
                             .arg(QString::fromLatin1(QTest::currentDataTag()).replace(' ', '_'))));
    }

    // Live, both ways.
    model->setExaggeration(3.0);
    QCOMPARE(popover->exaggerationSlider()->value(), 30);
    QCOMPARE(popover->valueText(TerrainPopover::Exaggeration), QString::fromUtf8("3.0×"));
    popover->opacitySlider()->setValue(45);
    QCOMPARE(model->opacity(), 0.45);
    QCOMPARE(popover->valueText(TerrainPopover::Opacity), QStringLiteral("45 %"));
    popover->hillshadeToggle()->setChecked(false);
    QVERIFY(!model->hillshade());
    model->setHillshade(true);
    QVERIFY(popover->hillshadeToggle()->isChecked());
    TerrainSource source;
    source.path = QStringLiteral("/dem/srtm.tif");
    source.name = QStringLiteral("SRTM");
    model->setSource(source);
    QCOMPARE(popover->sourceText(), QStringLiteral("SRTM"));

    // Esc closes it and releases the button; the button opens it again; a press outside closes.
    QTest::keyClick(popover, Qt::Key_Escape);
    QVERIFY(!popover->isVisible());
    QVERIFY(!terrain->isChecked());
    QTest::mouseClick(terrain, Qt::LeftButton);
    QVERIFY(popover->isVisible());
    QTest::mouseClick(h.globe, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
    QVERIFY(!popover->isVisible());
    QVERIFY(!terrain->isChecked());
    // The button toggles.
    QTest::mouseClick(terrain, Qt::LeftButton);
    QVERIFY(popover->isVisible());
    QTest::mouseClick(terrain, Qt::LeftButton);
    QVERIFY(!popover->isVisible());
    // Collapsing the row closes it.
    QTest::mouseClick(terrain, Qt::LeftButton);
    QVERIFY(popover->isVisible());
    ViewControlsState::instance()->setCollapsed(true);
    QVERIFY(!popover->isVisible());
    ViewControlsState::instance()->setCollapsed(false);
    model->setDisplay(TerrainDisplayModel::Display{});
}

void TestTerrainDisplay::tabGroupAndPopoverShareTheModel()
{
    TerrainDisplayModel model;
    TerrainToolbar toolbar(QStringLiteral("Terrain"));
    openswmmvis::ui::ViewToolbar view(QStringLiteral("View"));
    QVERIFY(toolbar.displayGroup() && view.displayGroup());
    QVERIFY2(!toolbar.displayGroup()->isEnabled() && !view.displayGroup()->isEnabled(),
             "no model, no edits");
    toolbar.setDisplayModel(&model);
    view.setDisplayModel(&model);
    QVERIFY(toolbar.displayGroup()->isEnabled() && view.displayGroup()->isEnabled());
    // Owner 2026-12-09: the exaggeration (and the other settings that apply without a terrain)
    // sit in the View tab's 3D Display group; the Terrain tab keeps Terrain Display.
    QCOMPARE(view.displayGroup()->caption(), QStringLiteral("3D Display"));
    QCOMPARE(toolbar.displayGroup()->caption(), QStringLiteral("Terrain Display"));
    // Spec section 8: a 74 x 26 spin box with the times suffix, a 96-wide slider, two checkable rows.
    QDoubleSpinBox *spin = view.exaggerationSpin();
    QSlider *slider = toolbar.opacitySlider();
    QVERIFY(spin && slider && toolbar.hillshadeAction() && toolbar.elevationTintAction());
    QVERIFY(!toolbar.findChild<QDoubleSpinBox *>(QStringLiteral("terrainDisplayExaggerationSpin")));
    QCOMPARE(spin->size(), QSize(74, 26));
    QCOMPARE(spin->suffix(), QString::fromUtf8("×"));
    QCOMPARE(spin->minimum(), TerrainDisplayModel::kMinExaggeration);
    QCOMPARE(spin->maximum(), TerrainDisplayModel::kMaxExaggeration);
    QCOMPARE(spin->value(), 1.0);
    QCOMPARE(slider->width(), 96);
    QCOMPARE(slider->value(), 100);
    QCOMPARE(toolbar.hillshadeAction()->text(), QStringLiteral("Hillshade"));
    QCOMPARE(toolbar.elevationTintAction()->text(), QStringLiteral("Elevation Tint"));
    QVERIFY(toolbar.hillshadeAction()->isCheckable() && toolbar.hillshadeAction()->isChecked());
    QVERIFY(toolbar.elevationTintAction()->isCheckable() &&
            !toolbar.elevationTintAction()->isChecked());
    QVERIFY(!toolbar.hillshadeAction()->icon().isNull());
    QVERIFY(!toolbar.elevationTintAction()->icon().isNull());

    spin->setValue(2.5);
    QCOMPARE(model.exaggeration(), 2.5);
    model.setOpacity(0.3);
    QCOMPARE(slider->value(), 30);
    slider->setValue(70);
    QCOMPARE(model.opacity(), 0.7);
    toolbar.hillshadeAction()->trigger();
    QVERIFY(!model.hillshade());
    toolbar.elevationTintAction()->trigger();
    QVERIFY(model.elevationTint());
    model.setElevationTint(false);
    QVERIFY(!toolbar.elevationTintAction()->isChecked());
    model.setExaggeration(12.0);
    QCOMPARE(spin->value(), 12.0);

    // With a document: the popover and both groups edit the same model.
    Harness h;
    QVERIFY(h.open());
    TerrainDisplayModel *document = h.window->terrainDisplay();
    toolbar.setDisplayModel(document);
    view.setDisplayModel(document);
    QCOMPARE(spin->value(), 1.0);
    ViewControlsOverlay *controls = h.globe->viewControls();
    QTest::mouseClick(controls->terrainButton(), Qt::LeftButton);
    TerrainPopover *popover = controls->terrainPopover();
    QVERIFY(popover->isVisible());
    popover->exaggerationSlider()->setValue(40);
    QCOMPARE(document->exaggeration(), 4.0);
    QCOMPARE(spin->value(), 4.0);
    spin->setValue(6.0);
    QCOMPARE(popover->exaggerationSlider()->value(), 60);
    QCOMPARE(popover->valueText(TerrainPopover::Exaggeration), QString::fromUtf8("6.0×"));
    toolbar.hillshadeAction()->trigger();
    QVERIFY(!popover->hillshadeToggle()->isChecked());
    toolbar.setDisplayModel(nullptr);
    view.setDisplayModel(nullptr);
    QVERIFY(!toolbar.displayGroup()->isEnabled() && !view.displayGroup()->isEnabled());
    document->setExaggeration(9.0);
    QCOMPARE(spin->value(), 6.0); // unbound
    // The old model no longer drives the group either.
    model.setExaggeration(20.0);
    QCOMPARE(spin->value(), 6.0);
}

/*! \brief The View tab's Surface combo is the height source: Automatic, Mesh bed, Reference
 *  plane, both ways through the model. */
void TestTerrainDisplay::surfaceComboSetsTheHeightSource()
{
    using openswmmvis::scene::HeightSource;
    TerrainDisplayModel model;
    openswmmvis::ui::ViewToolbar toolbar(QStringLiteral("View"));
    toolbar.setDisplayModel(&model);
    QComboBox *surface = toolbar.surfaceCombo();
    QVERIFY(surface);
    QCOMPARE(surface->count(), 3);
    QCOMPARE(surface->itemText(0), QStringLiteral("Automatic"));
    QCOMPARE(surface->itemText(1), QStringLiteral("Mesh bed"));
    QCOMPARE(surface->itemText(2), QStringLiteral("Reference plane"));
    QCOMPARE(surface->currentIndex(), 0);
    surface->setCurrentIndex(1);
    QVERIFY(model.heightSource() == HeightSource::MeshBed);
    model.setHeightSource(HeightSource::ReferencePlane);
    QCOMPARE(surface->currentIndex(), 2);
    model.setHeightSource(HeightSource::Automatic);
    QCOMPARE(surface->currentIndex(), 0);
}

/*! \brief Owner 2026-12-09: without a ground (the reference plane) the network stands at its
 *  inverts whatever the placement says, so the Network combo is disabled until the view reports
 *  a terrain or a mesh bed. */
void TestTerrainDisplay::networkComboStaysLiveOverThePlane()
{
    // Owner 2026-12-09: the placement is always selectable; Automatic stands the network at its
    // inverts over the plane and On surface lays it flat there, so no surface kind disables it.
    using openswmmvis::scene::SurfaceKind;
    TerrainDisplayModel model;
    openswmmvis::ui::ViewToolbar toolbar(QStringLiteral("View"));
    QComboBox *network = toolbar.networkPlacementCombo();
    QVERIFY(network);
    toolbar.setDisplayModel(&model);
    QVERIFY(toolbar.displayGroup()->isEnabled());
    QVERIFY2(network->isEnabled(), "over the plane the combo must stay live");
    QVERIFY(network->toolTip().contains(QStringLiteral("reference plane")));
    for (const SurfaceKind kind :
         {SurfaceKind::Mesh, SurfaceKind::Terrain, SurfaceKind::Reference}) {
        model.setSurfaceKind(kind);
        QVERIFY(network->isEnabled());
    }
    toolbar.setDisplayModel(nullptr);
    QVERIFY(!toolbar.displayGroup()->isEnabled());
}

void TestTerrainDisplay::layersTagAndTheDocumentsSource()
{
    Harness h;
    QVERIFY(h.open(false));
    auto *raster = new GISRasterLayer(
        fixture(QStringLiteral(
            "hydrothermal_gis_2026-10-17/rasterUsesChosenBandAndRejectsOutside/values.tif")),
        h.ws);
    raster->setName(QStringLiteral("Ground"));
    h.canvas->addLayer(raster, false);
    LayerTreePanel panel(h.canvas);
    panel.resize(360, 420);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QTest::qWait(50);
    auto *tree = panel.findChild<QTreeView *>();
    QVERIFY(tree);
    tree->expandAll();
    const QModelIndex row = layerRow(tree, panel, raster);
    QVERIFY2(row.isValid(), "the raster's row");
    const OverlayColors colors = OverlayColors::current();
    const auto flagPixels = [&] {
        const QRect r = tree->visualRect(row);
        const QImage image =
            tree->viewport()->grab(QRect(r.right() + 1 - 70, r.top(), 70, r.height())).toImage();
        int count = 0;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                if (colorDistance(image.pixelColor(x, y), colors.flag) <= 24)
                    ++count;
        return count;
    };
    QCOMPARE(panel.activeTerrain(), nullptr);
    QCOMPARE(flagPixels(), 0);
    panel.setActiveTerrain(raster);
    QCOMPARE(panel.activeTerrain(), raster);
    QVERIFY2(flagPixels() > 10, "the terrain tag at the row's right end");
    panel.grab().save(output(QStringLiteral("layers_terrain_tag.png"))); // for review
    panel.setActiveTerrain(nullptr);
    QCOMPARE(flagPixels(), 0);

    // The document's model source follows the active terrain and its vertical unit (R2).
    TerrainDisplayModel *model = h.window->terrainDisplay();
    QVERIFY(model);
    QVERIFY(!model->hasTerrain());
    QSignalSpy source(model, &TerrainDisplayModel::sourceChanged);
    h.window->setActiveTerrain(raster, false);
    QCOMPARE(source.count(), 1);
    QCOMPARE(model->source().path, raster->filePath());
    QCOMPARE(model->source().name, QStringLiteral("Ground"));
    QCOMPARE(model->source().band, 1);
    QCOMPARE(model->source().metersPerUnit, 1.0);
    h.window->setTerrainVerticalUnit(QStringLiteral("ft"), false);
    QVERIFY(std::abs(model->source().metersPerUnit - 0.3048) < 1e-9);
    h.window->setTerrainVerticalUnit(QStringLiteral("m"), false);
    QCOMPARE(model->source().metersPerUnit, 1.0);
    h.window->setActiveTerrain(nullptr, false);
    QVERIFY(!model->hasTerrain());
}

void TestTerrainDisplay::displaySurvivesSaveAndReopen()
{
    const QString oswp = output(QStringLiteral("terrain_display.oswp"));
    const QString plain = output(QStringLiteral("terrain_display_default.oswp"));
    const QString flat = output(QStringLiteral("terrain_display_surface.oswp"));
    QString error;
    {
        Harness h;
        QVERIFY(h.open());
        TerrainDisplayModel::Display d;
        d.exaggeration = 3.0;
        d.opacity = 0.45;
        d.hillshade = false;
        d.elevationTint = true;
        d.worldBasemap = true;
        d.surfaceColor = QColor(250, 240, 230);
        d.networkPlacement = openswmmvis::scene::NetworkPlacement::AtInvertsSeeThrough;
        d.heightSource = openswmmvis::scene::HeightSource::MeshBed;
        d.meshPlacement = openswmmvis::scene::MeshPlacement::AtBed;
        h.window->terrainDisplay()->setDisplay(d);
        QVERIFY2(ProjectSerializer::saveToFile(oswp, h.window, &error), qPrintable(error));
    }
    QVERIFY(canvasBlock(oswp).contains(QStringLiteral("terrainDisplay")));
    {
        Harness h;
        QVERIFY(h.open());
        QVERIFY2(ProjectSerializer::applyFromFile(oswp, h.window, &error), qPrintable(error));
        const TerrainDisplayModel::Display &d = h.window->terrainDisplay()->display();
        QCOMPARE(d.exaggeration, 3.0);
        QCOMPARE(d.opacity, 0.45);
        QVERIFY(!d.hillshade);
        QVERIFY(d.elevationTint);
        QVERIFY(d.worldBasemap);
        QCOMPARE(d.surfaceColor, QColor(250, 240, 230));
        QVERIFY(d.networkPlacement == openswmmvis::scene::NetworkPlacement::AtInvertsSeeThrough);
        QVERIFY(d.heightSource == openswmmvis::scene::HeightSource::MeshBed);
        QVERIFY(d.meshPlacement == openswmmvis::scene::MeshPlacement::AtBed);
        // Owner 2026-12-09: a chosen On surface is written; Automatic, the default, is not.
        TerrainDisplayModel::Display surface;
        surface.networkPlacement = openswmmvis::scene::NetworkPlacement::OnSurface;
        h.window->terrainDisplay()->setDisplay(surface);
        QVERIFY2(ProjectSerializer::saveToFile(flat, h.window, &error), qPrintable(error));
        // Defaults are not written.
        h.window->terrainDisplay()->setDisplay(TerrainDisplayModel::Display{});
        QVERIFY2(ProjectSerializer::saveToFile(plain, h.window, &error), qPrintable(error));
    }
    const QJsonObject chosen = canvasBlock(flat).value(QStringLiteral("terrainDisplay")).toObject();
    QCOMPARE(chosen.value(QStringLiteral("networkPlacement")).toString(),
             QStringLiteral("surface"));
    QVERIFY(!chosen.contains(QStringLiteral("heightSource")));
    QVERIFY(!chosen.contains(QStringLiteral("meshPlacement")));
    QCOMPARE(canvasBlock(oswp)
                 .value(QStringLiteral("terrainDisplay"))
                 .toObject()
                 .value(QStringLiteral("meshPlacement"))
                 .toString(),
             QStringLiteral("bed"));
    {
        Harness h;
        QVERIFY(h.open());
        QVERIFY2(ProjectSerializer::applyFromFile(flat, h.window, &error), qPrintable(error));
        QVERIFY(h.window->terrainDisplay()->networkPlacement() ==
                openswmmvis::scene::NetworkPlacement::OnSurface);
    }
    QVERIFY(!canvasBlock(plain).contains(QStringLiteral("terrainDisplay")));
}

/*! \brief The height source is a saved display value (one displayChanged); the resolved surface
 *  kind is the view's report to the model (its own signal, not a display value). */
void TestTerrainDisplay::heightSourceAndSurfaceKind()
{
    using openswmmvis::scene::HeightSource;
    using openswmmvis::scene::SurfaceKind;
    TerrainDisplayModel model;
    QVERIFY(model.heightSource() == HeightSource::Automatic);
    QVERIFY(model.surfaceKind() == SurfaceKind::Reference);
    QVERIFY(model.isDefaultDisplay());
    QSignalSpy display(&model, &TerrainDisplayModel::displayChanged);
    QSignalSpy kind(&model, &TerrainDisplayModel::surfaceKindChanged);
    model.setHeightSource(HeightSource::ReferencePlane);
    QCOMPARE(display.count(), 1);
    QVERIFY(model.heightSource() == HeightSource::ReferencePlane);
    QVERIFY(!model.isDefaultDisplay());
    model.setHeightSource(HeightSource::ReferencePlane);
    QCOMPARE(display.count(), 1);
    QCOMPARE(kind.count(), 0);
    model.setSurfaceKind(SurfaceKind::Mesh);
    QCOMPARE(kind.count(), 1);
    QVERIFY(model.surfaceKind() == SurfaceKind::Mesh);
    model.setSurfaceKind(SurfaceKind::Mesh);
    QCOMPARE(kind.count(), 1);
    QCOMPARE(display.count(), 1); // not a display value: the project file never stores it
    model.setDisplay(TerrainDisplayModel::Display{});
    QVERIFY(model.surfaceKind() == SurfaceKind::Mesh);
}

void TestTerrainDisplay::worldBasemapAndSurfaceColor()
{
    TerrainDisplayModel model;
    QVERIFY(!model.worldBasemap());
    QVERIFY(!model.surfaceColor().isValid());
    QSignalSpy display(&model, &TerrainDisplayModel::displayChanged);
    model.setWorldBasemap(true);
    QCOMPARE(display.count(), 1);
    model.setWorldBasemap(true);
    QCOMPARE(display.count(), 1);
    QVERIFY(!model.isDefaultDisplay());
    model.setSurfaceColor(QColor(250, 240, 230, 100)); // the surface is opaque
    QCOMPARE(display.count(), 2);
    QCOMPARE(model.surfaceColor(), QColor(250, 240, 230));
    model.setDisplay(TerrainDisplayModel::Display{});
    QVERIFY(model.isDefaultDisplay());
    QVERIFY(!model.surfaceColor().isValid());

    // The View tab's 3D Display group: World Basemap and Surface Color (Surface Color picks the
    // color).
    openswmmvis::ui::ViewToolbar toolbar(QStringLiteral("View"));
    toolbar.setDisplayModel(&model);
    QAction *world = toolbar.worldBasemapAction();
    QAction *surface = toolbar.surfaceColorAction();
    QVERIFY(world && surface);
    QCOMPARE(world->text(), QStringLiteral("World Basemap"));
    QCOMPARE(surface->text(), QStringLiteral("Surface Color"));
    QVERIFY(world->isCheckable() && !world->isChecked());
    QVERIFY(!surface->isCheckable());
    QVERIFY(!world->icon().isNull() && !surface->icon().isNull());
    world->trigger();
    QVERIFY(model.worldBasemap());
    model.setWorldBasemap(false);
    QVERIFY(!world->isChecked());
    const QColor picked(240, 248, 255);
    QTimer::singleShot(0, this, [picked] {
        auto *dialog = qobject_cast<QColorDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        dialog->setCurrentColor(picked);
        dialog->accept();
    });
    surface->trigger();
    QCOMPARE(model.surfaceColor(), picked);

    // Owner 2026-12-09 (R23 left no way back): the swatch's menu chooses a color or returns the
    // surface to the 2D map's background.
    QMenu *menu = surface->menu();
    QVERIFY2(menu, "Surface Color has no menu");
    auto *choose = toolbar.findChild<QAction *>(QStringLiteral("actionTerrainSurfaceChooseColor"));
    auto *follow = toolbar.findChild<QAction *>(QStringLiteral("actionTerrainSurfaceFollowMap"));
    QVERIFY(choose && follow);
    QCOMPARE(menu->actions(), (QList<QAction *>{choose, follow}));
    QVERIFY(follow->isCheckable() && !follow->isChecked());
    follow->trigger();
    QVERIFY(!model.surfaceColor().isValid());
    QVERIFY(follow->isChecked());
    follow->trigger(); // chosen again while following: it stays following
    QVERIFY(!model.surfaceColor().isValid());
    QVERIFY(follow->isChecked());
    QTimer::singleShot(0, this, [picked] {
        auto *dialog = qobject_cast<QColorDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        dialog->setCurrentColor(picked);
        dialog->accept();
    });
    choose->trigger();
    QCOMPARE(model.surfaceColor(), picked);
    QVERIFY(!follow->isChecked());

    // The 3D view: the world flag reaches the imagery; the surface follows the 2D map's background
    // until a color is chosen.
    Harness h;
    QVERIFY(h.open());
    TerrainDisplayModel *document = h.window->terrainDisplay();
    QVERIFY(document && document->isDefaultDisplay());
    QVERIFY(!h.globe->imagery()->worldBasemap());
    QVERIFY(!h.globe->sceneItem()->display().worldBasemap);
    QCOMPARE(h.globe->sceneItem()->display().surfaceColor, h.canvas->backgroundColor());
    h.canvas->setBackgroundColor(QColor(10, 20, 30));
    QCOMPARE(h.globe->sceneItem()->display().surfaceColor, QColor(10, 20, 30));
    document->setSurfaceColor(QColor(250, 240, 230));
    QCOMPARE(h.globe->sceneItem()->display().surfaceColor, QColor(250, 240, 230));
    document->setSurfaceColor(QColor()); // the menu's Follow the Map Background
    QCOMPARE(h.globe->sceneItem()->display().surfaceColor, QColor(10, 20, 30));
    document->setWorldBasemap(true);
    QVERIFY(h.globe->imagery()->worldBasemap());
    QVERIFY(h.globe->sceneItem()->display().worldBasemap);
}

void TestTerrainDisplay::meshPlacementChoosesTheMode()
{
    // Mesh drape (owner 2026-12-09): the View tab's Mesh combo, beside Network. Automatic, the
    // default, drapes the mesh on a terrain and stands it at its bed without one.
    using openswmmvis::scene::MeshPlacement;
    TerrainDisplayModel model;
    QVERIFY(model.meshPlacement() == MeshPlacement::Automatic);
    QSignalSpy display(&model, &TerrainDisplayModel::displayChanged);
    model.setMeshPlacement(MeshPlacement::AtBed);
    QCOMPARE(display.count(), 1);
    model.setMeshPlacement(MeshPlacement::AtBed);
    QCOMPARE(display.count(), 1);
    QVERIFY(!model.isDefaultDisplay());

    openswmmvis::ui::ViewToolbar toolbar(QStringLiteral("View"));
    toolbar.setDisplayModel(&model);
    QComboBox *mesh = toolbar.meshPlacementCombo();
    QVERIFY(mesh && mesh->isEnabled());
    QCOMPARE(mesh->objectName(), QStringLiteral("viewMeshPlacementCombo"));
    QCOMPARE(mesh->count(), 3);
    QCOMPARE(mesh->itemText(0), QStringLiteral("Automatic"));
    QCOMPARE(mesh->itemText(1), QStringLiteral("Draped"));
    QCOMPARE(mesh->itemText(2), QStringLiteral("At bed elevations"));
    QVERIFY(mesh->toolTip().contains(QStringLiteral("terrain")));
    QCOMPARE(mesh->currentIndex(), 2);
    mesh->setCurrentIndex(1);
    QVERIFY(model.meshPlacement() == MeshPlacement::Draped);
    model.setMeshPlacement(MeshPlacement::AtBed);
    QCOMPARE(mesh->currentIndex(), 2);
    mesh->setCurrentIndex(0);
    QVERIFY(model.meshPlacement() == MeshPlacement::Automatic);
    QVERIFY(model.isDefaultDisplay());
    // Its label, as every control of the group.
    const QList<QLabel *> labels = toolbar.displayGroup()->findChildren<QLabel *>();
    QVERIFY(std::any_of(labels.cbegin(), labels.cend(), [](const QLabel *label) {
        return label->text() == QStringLiteral("Mesh");
    }));
}

void TestTerrainDisplay::networkPlacementChoosesTheMode()
{
    using openswmmvis::scene::NetworkPlacement;
    TerrainDisplayModel model;
    QVERIFY(model.networkPlacement() == NetworkPlacement::Automatic); // owner 2026-12-09
    QSignalSpy display(&model, &TerrainDisplayModel::displayChanged);
    model.setNetworkPlacement(NetworkPlacement::AtInverts);
    QCOMPARE(display.count(), 1);
    model.setNetworkPlacement(NetworkPlacement::AtInverts);
    QCOMPARE(display.count(), 1);
    QVERIFY(!model.isDefaultDisplay());

    openswmmvis::ui::ViewToolbar toolbar(QStringLiteral("View"));
    toolbar.setDisplayModel(&model);
    QComboBox *network = toolbar.networkPlacementCombo();
    QVERIFY(network && network->isEnabled());
    QCOMPARE(network->count(), 4);
    QCOMPARE(network->itemText(0), QStringLiteral("Automatic"));
    QCOMPARE(network->itemText(1), QStringLiteral("On surface"));
    QCOMPARE(network->itemText(2), QStringLiteral("At inverts"));
    QCOMPARE(network->itemText(3), QStringLiteral("At inverts, see-through"));
    QCOMPARE(network->currentIndex(), 2);
    network->setCurrentIndex(3);
    QVERIFY(model.networkPlacement() == NetworkPlacement::AtInvertsSeeThrough);
    model.setNetworkPlacement(NetworkPlacement::OnSurface);
    QCOMPARE(network->currentIndex(), 1);
    network->setCurrentIndex(0);
    QVERIFY(model.networkPlacement() == NetworkPlacement::Automatic);
    QVERIFY(model.isDefaultDisplay());
}

QTEST_MAIN(TestTerrainDisplay)
#include "test_terrain_display.moc"
