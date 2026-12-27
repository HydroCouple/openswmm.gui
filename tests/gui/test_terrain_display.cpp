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
 *              surface color; owner 2026-12-09; the ground opacity, owner 2026-12-12) and the
 *              Terrain tab's Terrain Display group (ground opacity, hillshade, elevation tint)
 *              edit the same model as the popover. The ground opacity (default 0.4) is how much
 *              the ground hides what lies under it; the ground itself stays solid.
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
#include <QJsonArray>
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
    void groundKindAppliesItsDefaults();
    void theFirstTerrainAndMeshBecomeTheGround();
    void aMeshBackOnThePlaneKeepsItsPlacements();
    void groundComboListsTheChoices();
    void groundComboSetsTheActiveTerrain();
    void olderProjectFilesKeepTheirLook();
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
    QCOMPARE(model.opacity(), 0.4); // owner 2026-12-12: what the ground hides shows at 0.6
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
    // Owner 2026-12-10: the first terrain became the Ground and its going handed it back, each
    // one displayChanged (theFirstTerrainAndMeshBecomeTheGround).
    QCOMPARE(display.count(), 10);
    QVERIFY(model.isDefaultDisplay());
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
    QCOMPARE(popover->valueText(TerrainPopover::Opacity), QStringLiteral("40 %"));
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
    // Owner 2026-12-12: the ground opacity (how much the ground hides what lies under it) also
    // sits on the View tab, beside the Ground; both sliders edit the one model.
    QSlider *ground = view.groundOpacitySlider();
    auto *groundValue = view.findChild<QLabel *>(QStringLiteral("viewGroundOpacityValue"));
    auto *hint = toolbar.findChild<QLabel *>(QStringLiteral("terrainDisplayOpacityHint"));
    QVERIFY(spin && slider && ground && groundValue && hint && toolbar.hillshadeAction() &&
            toolbar.elevationTintAction());
    QCOMPARE(ground->objectName(), QStringLiteral("viewGroundOpacitySlider"));
    QCOMPARE(ground->width(), 96);
    QCOMPARE(ground->value(), 40);
    QCOMPARE(groundValue->text(), QStringLiteral("40 %"));
    QCOMPARE(hint->text(), QStringLiteral("Ground opacity"));
    QVERIFY(ground->toolTip().contains(QStringLiteral("hides what lies under it")));
    QVERIFY(slider->toolTip().contains(QStringLiteral("hides what lies under it")));
    QVERIFY(!toolbar.findChild<QDoubleSpinBox *>(QStringLiteral("terrainDisplayExaggerationSpin")));
    QCOMPARE(spin->size(), QSize(74, 26));
    QCOMPARE(spin->suffix(), QString::fromUtf8("×"));
    QCOMPARE(spin->minimum(), TerrainDisplayModel::kMinExaggeration);
    QCOMPARE(spin->maximum(), TerrainDisplayModel::kMaxExaggeration);
    QCOMPARE(spin->value(), 1.0);
    QCOMPARE(slider->width(), 96);
    QCOMPARE(slider->value(), 40);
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
    QCOMPARE(ground->value(), 30);
    QCOMPARE(groundValue->text(), QStringLiteral("30 %"));
    slider->setValue(70);
    QCOMPARE(model.opacity(), 0.7);
    QCOMPARE(ground->value(), 70);
    ground->setValue(55);
    QCOMPARE(model.opacity(), 0.55);
    QCOMPARE(slider->value(), 55);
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

/*! \brief Owner 2026-12-10 ("automatic does not make sense so be explicit"): a change of the
 *  Ground's kind applies that kind's default placements in one displayChanged; setDisplay takes
 *  the choices as given. */
void TestTerrainDisplay::groundKindAppliesItsDefaults()
{
    using namespace openswmmvis::scene;
    QVERIFY(defaultNetworkPlacement(HeightSource::Terrain) == NetworkPlacement::OnSurface);
    QVERIFY(defaultNetworkPlacement(HeightSource::MeshBed) == NetworkPlacement::OnSurface);
    QVERIFY(defaultNetworkPlacement(HeightSource::ReferencePlane) == NetworkPlacement::AtInverts);
    QVERIFY(defaultMeshPlacement(HeightSource::Terrain) == MeshPlacement::Draped);
    QVERIFY(defaultMeshPlacement(HeightSource::MeshBed) == MeshPlacement::AtBed);
    QVERIFY(defaultMeshPlacement(HeightSource::ReferencePlane) == MeshPlacement::AtBed);

    TerrainDisplayModel model;
    // A document with nothing: the flat plane, with the plane's placements.
    QVERIFY(model.heightSource() == HeightSource::ReferencePlane);
    QVERIFY(model.networkPlacement() == NetworkPlacement::AtInverts);
    QVERIFY(model.meshPlacement() == MeshPlacement::AtBed);
    QSignalSpy display(&model, &TerrainDisplayModel::displayChanged);
    model.setHeightSource(HeightSource::Terrain);
    QCOMPARE(display.count(), 1);
    QVERIFY(model.networkPlacement() == NetworkPlacement::OnSurface);
    QVERIFY(model.meshPlacement() == MeshPlacement::Draped);
    // The user's placements hold while the kind does.
    model.setNetworkPlacement(NetworkPlacement::AtInvertsSeeThrough);
    model.setMeshPlacement(MeshPlacement::AtBed);
    model.setHeightSource(HeightSource::Terrain);
    QVERIFY(model.networkPlacement() == NetworkPlacement::AtInvertsSeeThrough);
    QVERIFY(model.meshPlacement() == MeshPlacement::AtBed);
    QCOMPARE(display.count(), 3);
    model.setHeightSource(HeightSource::MeshBed);
    QCOMPARE(display.count(), 4);
    QVERIFY(model.networkPlacement() == NetworkPlacement::OnSurface);
    QVERIFY(model.meshPlacement() == MeshPlacement::AtBed);
    model.setMeshPlacement(MeshPlacement::Draped);
    model.setHeightSource(HeightSource::ReferencePlane);
    QVERIFY(model.networkPlacement() == NetworkPlacement::AtInverts);
    QVERIFY(model.meshPlacement() == MeshPlacement::AtBed);
    // setDisplay: as given (a project file's choices).
    TerrainDisplayModel::Display d;
    d.heightSource = HeightSource::Terrain;
    d.networkPlacement = NetworkPlacement::AtInverts;
    d.meshPlacement = MeshPlacement::AtBed;
    model.setDisplay(d);
    QVERIFY(model.heightSource() == HeightSource::Terrain);
    QVERIFY(model.networkPlacement() == NetworkPlacement::AtInverts);
    QVERIFY(model.meshPlacement() == MeshPlacement::AtBed);
}

/*! \brief The first terrain a document gets becomes its Ground, the first mesh that of a document
 *  on the plane; what goes away hands the Ground on. A project file's choices, settled with a
 *  terrain or a mesh on offer (terrainSeen, meshSeen), hold when those load after it. */
void TestTerrainDisplay::theFirstTerrainAndMeshBecomeTheGround()
{
    using namespace openswmmvis::scene;
    TerrainSource a;
    a.path = QStringLiteral("/dem/a.tif");
    a.name = QStringLiteral("A");
    TerrainSource b = a;
    b.path = QStringLiteral("/dem/b.tif");
    b.name = QStringLiteral("B");
    const auto is = [](const TerrainDisplayModel &m, HeightSource ground, NetworkPlacement network,
                       MeshPlacement mesh) {
        return m.heightSource() == ground && m.networkPlacement() == network &&
               m.meshPlacement() == mesh;
    };
    {
        TerrainDisplayModel model;
        QSignalSpy choices(&model, &TerrainDisplayModel::groundChoicesChanged);
        // The first mesh of a document on the plane.
        model.setMeshAvailable(true);
        QCOMPARE(choices.count(), 1);
        QVERIFY(model.meshAvailable());
        QVERIFY(
            is(model, HeightSource::MeshBed, NetworkPlacement::OnSurface, MeshPlacement::AtBed));
        QVERIFY(model.display().meshSeen && !model.display().terrainSeen);
        // The first terrain wins over the mesh bed, as Automatic chose.
        QSignalSpy display(&model, &TerrainDisplayModel::displayChanged);
        model.setSource(a);
        QCOMPARE(display.count(), 1);
        QVERIFY(
            is(model, HeightSource::Terrain, NetworkPlacement::OnSurface, MeshPlacement::Draped));
        QVERIFY(model.display().terrainSeen);
        // Another terrain in its place keeps the user's placements.
        model.setNetworkPlacement(NetworkPlacement::AtInverts);
        model.setSource(b);
        QVERIFY(
            is(model, HeightSource::Terrain, NetworkPlacement::AtInverts, MeshPlacement::Draped));
        // The terrain goes: the mesh bed takes over, with its defaults.
        model.setSource(TerrainSource{});
        QVERIFY(
            is(model, HeightSource::MeshBed, NetworkPlacement::OnSurface, MeshPlacement::AtBed));
        QVERIFY(!model.display().terrainSeen);
        // The mesh goes: the plane.
        model.setMeshAvailable(false);
        QCOMPARE(choices.count(), 2);
        QVERIFY(is(model, HeightSource::ReferencePlane, NetworkPlacement::AtInverts,
                   MeshPlacement::AtBed));
        QVERIFY(model.isDefaultDisplay());
    }
    {
        // The plane, chosen with a terrain there: its going changes nothing, and a mesh arriving
        // beside a terrain leaves the plane alone.
        TerrainDisplayModel model;
        model.setSource(a);
        model.setHeightSource(HeightSource::ReferencePlane);
        model.setMeshAvailable(true);
        QVERIFY(is(model, HeightSource::ReferencePlane, NetworkPlacement::AtInverts,
                   MeshPlacement::AtBed));
        model.setSource(TerrainSource{});
        QVERIFY(model.heightSource() == HeightSource::ReferencePlane);
        // The mesh bed with a terrain there: the mesh going hands the Ground to the terrain.
        model.setSource(a);
        QVERIFY(model.heightSource() == HeightSource::Terrain); // a first terrain again
        model.setHeightSource(HeightSource::MeshBed);
        model.setMeshAvailable(false);
        QVERIFY(
            is(model, HeightSource::Terrain, NetworkPlacement::OnSurface, MeshPlacement::Draped));
    }
    {
        // A project file's choices: the plane with the network on it, saved with a terrain and a
        // mesh in the project. Both load after the display and move nothing.
        TerrainDisplayModel model;
        TerrainDisplayModel::Display d;
        d.networkPlacement = NetworkPlacement::OnSurface;
        d.terrainSeen = d.meshSeen = true;
        model.setDisplay(d);
        model.setMeshAvailable(true);
        model.setSource(a);
        QVERIFY(is(model, HeightSource::ReferencePlane, NetworkPlacement::OnSurface,
                   MeshPlacement::AtBed));
        // The terrain as the Ground, the network at its inverts: the raster landing keeps them.
        TerrainDisplayModel saved;
        d.heightSource = HeightSource::Terrain;
        d.networkPlacement = NetworkPlacement::AtInverts;
        d.meshPlacement = MeshPlacement::Draped;
        saved.setDisplay(d);
        saved.setSource(a);
        QVERIFY(
            is(saved, HeightSource::Terrain, NetworkPlacement::AtInverts, MeshPlacement::Draped));
        // What is there when choices are set was on offer for them.
        TerrainDisplayModel live;
        live.setSource(a);
        live.setMeshAvailable(true);
        live.setDisplay(TerrainDisplayModel::Display{});
        QVERIFY(live.display().terrainSeen && live.display().meshSeen);
    }
}

/*! \brief Owner 2026-12-13: a rerun replaces the saved 2D results' layer with a live one, the
 *  document without a mesh in between. Back on the plane, the mesh bed is the Ground again with
 *  the placements it had, not its defaults; once (a later return takes the defaults again). */
void TestTerrainDisplay::aMeshBackOnThePlaneKeepsItsPlacements()
{
    using namespace openswmmvis::scene;
    const auto is = [](const TerrainDisplayModel &m, HeightSource ground, NetworkPlacement network,
                       MeshPlacement mesh) {
        return m.heightSource() == ground && m.networkPlacement() == network &&
               m.meshPlacement() == mesh;
    };
    TerrainDisplayModel model;
    model.setMeshAvailable(true);
    QVERIFY(is(model, HeightSource::MeshBed, NetworkPlacement::OnSurface, MeshPlacement::AtBed));
    model.setMeshPlacement(MeshPlacement::Draped);
    model.setNetworkPlacement(NetworkPlacement::AtInverts);
    model.setMeshAvailable(false);
    QVERIFY(
        is(model, HeightSource::ReferencePlane, NetworkPlacement::AtInverts, MeshPlacement::AtBed));
    model.setMeshAvailable(true);
    QVERIFY(is(model, HeightSource::MeshBed, NetworkPlacement::AtInverts, MeshPlacement::Draped));
    QVERIFY(model.display().meshSeen);
    // The plane chosen with the mesh there: the mesh going and coming back takes the mesh bed's
    // defaults (the placements kept were for the last mesh's going alone).
    model.setHeightSource(HeightSource::ReferencePlane);
    model.setMeshAvailable(false);
    model.setMeshAvailable(true);
    QVERIFY(is(model, HeightSource::MeshBed, NetworkPlacement::OnSurface, MeshPlacement::AtBed));
}

/*! \brief The View tab's Ground combo: a row per terrain by name, the 2D mesh bed and the flat
 *  plane; what cannot apply is grayed and says why; both ways through the model. */
void TestTerrainDisplay::groundComboListsTheChoices()
{
    using namespace openswmmvis::scene;
    TerrainDisplayModel model;
    openswmmvis::ui::ViewToolbar toolbar(QStringLiteral("View"));
    toolbar.setDisplayModel(&model);
    QComboBox *ground = toolbar.surfaceCombo();
    QComboBox *mesh = toolbar.meshPlacementCombo();
    QVERIFY(ground && mesh);
    const auto enabled = [](const QComboBox *combo, int row) {
        return bool(combo->model()->flags(combo->model()->index(row, 0)) & Qt::ItemIsEnabled);
    };
    const auto tip = [](const QComboBox *combo, int row) {
        return combo->itemData(row, Qt::ToolTipRole).toString();
    };
    const QList<QLabel *> labels = toolbar.displayGroup()->findChildren<QLabel *>();
    for (const QString &text :
         {QStringLiteral("Ground"), QStringLiteral("Network"), QStringLiteral("2D mesh")})
        QVERIFY2(std::any_of(labels.cbegin(), labels.cend(),
                             [&](const QLabel *label) { return label->text() == text; }),
                 qPrintable(text));
    QVERIFY(!ground->toolTip().contains(QStringLiteral("Automatic")));

    // Nothing in the document: the plane, the others grayed with their reasons.
    QCOMPARE(ground->count(), 4);
    QCOMPARE(ground->itemText(0), QStringLiteral("Terrain"));
    QCOMPARE(ground->itemText(1), QStringLiteral("2D mesh bed"));
    QCOMPARE(ground->itemText(2), QStringLiteral("Online terrain (Mapterhorn)"));
    QCOMPARE(ground->itemText(3), QStringLiteral("Flat plane (lowest model elevation)"));
    QCOMPARE(ground->currentIndex(), 3);
    QVERIFY(!enabled(ground, 0) && !enabled(ground, 1) && !enabled(ground, 2) &&
            enabled(ground, 3));
    QVERIFY2(tip(ground, 0).contains(QStringLiteral("no terrain")), qPrintable(tip(ground, 0)));
    QVERIFY2(tip(ground, 1).contains(QStringLiteral("no 2D mesh")), qPrintable(tip(ground, 1)));
    QVERIFY2(tip(ground, 2).contains(QStringLiteral("no real-world coordinate system")),
             qPrintable(tip(ground, 2)));
    model.setOnlineAvailable(true);
    QVERIFY(enabled(ground, 2));
    QVERIFY2(tip(ground, 2).contains(QStringLiteral("sent to Mapterhorn")),
             qPrintable(tip(ground, 2)));
    QVERIFY(enabled(mesh, int(MeshPlacement::Draped)) && enabled(mesh, int(MeshPlacement::AtBed)));

    // A mesh and two terrains: every row by name; the mesh bed is the Ground (the first mesh).
    model.setMeshAvailable(true);
    model.setTerrainChoices({{QStringLiteral("City DEM"), QStringLiteral("/dem/city.tif")},
                             {QStringLiteral("Lidar 2024"), QStringLiteral("/dem/lidar.tif")}});
    QCOMPARE(ground->count(), 5);
    QCOMPARE(ground->itemText(0), QStringLiteral("Terrain: City DEM"));
    QCOMPARE(ground->itemText(1), QStringLiteral("Terrain: Lidar 2024"));
    QCOMPARE(ground->itemText(2), QStringLiteral("2D mesh bed"));
    QCOMPARE(ground->itemText(3), QStringLiteral("Online terrain (Mapterhorn)"));
    QCOMPARE(ground->itemText(4), QStringLiteral("Flat plane (lowest model elevation)"));
    for (int row = 0; row < 5; ++row)
        QVERIFY2(enabled(ground, row), qPrintable(ground->itemText(row)));
    QCOMPARE(ground->currentIndex(), 2);
    // On a Ground that is the mesh's own bed the mesh cannot go "on the ground".
    QVERIFY(!enabled(mesh, int(MeshPlacement::Draped)));
    QVERIFY2(tip(mesh, int(MeshPlacement::Draped)).contains(QStringLiteral("bed is the ground")),
             qPrintable(tip(mesh, int(MeshPlacement::Draped))));
    QVERIFY(enabled(mesh, int(MeshPlacement::AtBed)));

    // Choosing a terrain's row asks the document for that terrain and makes it the Ground, with
    // a terrain's placements shown in the other two combos.
    QSignalSpy requested(&model, &TerrainDisplayModel::terrainRequested);
    ground->setCurrentIndex(1);
    QCOMPARE(requested.count(), 1);
    QCOMPARE(requested.at(0).at(0).toString(), QStringLiteral("/dem/lidar.tif"));
    QVERIFY(model.heightSource() == HeightSource::Terrain);
    QCOMPARE(toolbar.networkPlacementCombo()->currentIndex(), int(NetworkPlacement::OnSurface));
    QCOMPARE(mesh->currentIndex(), int(MeshPlacement::Draped));
    QVERIFY(enabled(mesh, int(MeshPlacement::Draped)));
    QVERIFY(tip(mesh, int(MeshPlacement::Draped)).isEmpty());
    // The document answers: the row of the active terrain is the current one.
    TerrainSource lidar;
    lidar.path = QStringLiteral("/dem/lidar.tif");
    lidar.name = QStringLiteral("Lidar 2024");
    model.setSource(lidar);
    QCOMPARE(ground->currentIndex(), 1);
    // The same terrain again asks for nothing.
    model.chooseTerrain(lidar.path);
    QCOMPARE(requested.count(), 1);
    // The plane from the combo; the mesh bed from the model.
    ground->setCurrentIndex(4);
    QVERIFY(model.heightSource() == HeightSource::ReferencePlane);
    QCOMPARE(toolbar.networkPlacementCombo()->currentIndex(), int(NetworkPlacement::AtInverts));
    // Online terrain from the combo, with a terrain's placements.
    ground->setCurrentIndex(3);
    QVERIFY(model.heightSource() == HeightSource::Online);
    QCOMPARE(ground->currentIndex(), 3);
    QCOMPARE(toolbar.networkPlacementCombo()->currentIndex(), int(NetworkPlacement::OnSurface));
    QCOMPARE(mesh->currentIndex(), int(MeshPlacement::Draped));
    model.setHeightSource(HeightSource::MeshBed);
    QCOMPARE(ground->currentIndex(), 2);
    // An active terrain the document has not listed still has its row.
    model.setTerrainChoices({});
    QCOMPARE(ground->count(), 4);
    QCOMPARE(ground->itemText(0), QStringLiteral("Terrain: Lidar 2024"));
    QVERIFY(enabled(ground, 0));
    // The mesh gone: its row grays, the Ground moves to the terrain.
    model.setMeshAvailable(false);
    QVERIFY(!enabled(ground, 1));
    QCOMPARE(ground->currentIndex(), 0);
    QVERIFY(model.heightSource() == HeightSource::Terrain);
}

/*! \brief In a document, the Ground combo's terrain rows are its rasters by name, and choosing
 *  one makes that raster the active terrain (the Terrain tab's choice), so both stay in step. */
void TestTerrainDisplay::groundComboSetsTheActiveTerrain()
{
    using namespace openswmmvis::scene;
    Harness h;
    QVERIFY(h.open(false));
    TerrainDisplayModel *model = h.window->terrainDisplay();
    QVERIFY(model->terrainChoices().isEmpty());
    const QString file = fixture(QStringLiteral(
        "hydrothermal_gis_2026-10-17/rasterUsesChosenBandAndRejectsOutside/values.tif"));
    const QString copy = output(QStringLiteral("ground_combo_second.tif"));
    QFile::remove(copy);
    QVERIFY(QFile::copy(file, copy));
    auto *first = new GISRasterLayer(file, h.ws);
    first->setName(QStringLiteral("First"));
    auto *second = new GISRasterLayer(copy, h.ws);
    second->setName(QStringLiteral("Second"));
    h.canvas->addLayer(first, false);
    h.canvas->addLayer(second, false);
    QCOMPARE(model->terrainChoices().size(), 2);
    QCOMPARE(model->terrainChoices().at(0).name, QStringLiteral("First"));
    QCOMPARE(model->terrainChoices().at(1).path, second->filePath());
    // A raster in the map is on offer; the Ground changes when one becomes the active terrain.
    QVERIFY(model->heightSource() == HeightSource::ReferencePlane);
    h.window->setActiveTerrain(first, false);
    QVERIFY(model->heightSource() == HeightSource::Terrain);
    model->setNetworkPlacement(NetworkPlacement::AtInverts);

    openswmmvis::ui::ViewToolbar toolbar(QStringLiteral("View"));
    toolbar.setDisplayModel(model);
    QComboBox *ground = toolbar.surfaceCombo();
    QCOMPARE(ground->itemText(0), QStringLiteral("Terrain: First"));
    QCOMPARE(ground->itemText(1), QStringLiteral("Terrain: Second"));
    QCOMPARE(ground->currentIndex(), 0);
    QSignalSpy active(h.window, &SWMMVisProjectWindow::activeTerrainChanged);
    h.window->setTerrainVerticalUnit(QStringLiteral("ft"), false);
    ground->setCurrentIndex(1);
    QCOMPARE(h.window->activeTerrain(), second);
    QVERIFY(active.count() >= 1);
    QCOMPARE(model->source().path, second->filePath());
    QCOMPARE(ground->currentIndex(), 1);
    // The chosen terrain comes in its own vertical unit, as the Terrain tab sets it.
    QCOMPARE(second->detectVerticalUnit(), QStringLiteral("m"));
    QCOMPARE(h.window->terrainVerticalUnit(), QStringLiteral("m"));
    QCOMPARE(model->source().metersPerUnit, 1.0);
    // One terrain for another keeps the placements.
    QVERIFY(model->networkPlacement() == NetworkPlacement::AtInverts);
    // The Terrain tab's choice (the window's active terrain) reaches the Ground combo.
    h.window->setActiveTerrain(first, false);
    QCOMPARE(ground->currentIndex(), 0);
    h.window->setActiveTerrain(second, false);
    QCOMPARE(ground->currentIndex(), 1);
    // The plane, then a terrain's row again: that terrain, and a terrain's placements.
    ground->setCurrentIndex(ground->count() - 1);
    QVERIFY(model->heightSource() == HeightSource::ReferencePlane);
    QCOMPARE(h.window->activeTerrain(), second); // the Terrain tab keeps its terrain
    ground->setCurrentIndex(0);
    QCOMPARE(h.window->activeTerrain(), first);
    QVERIFY(model->heightSource() == HeightSource::Terrain);
    QVERIFY(model->networkPlacement() == NetworkPlacement::OnSurface);
    // A rename and a removal reach the rows.
    second->setName(QStringLiteral("Lidar"));
    QCOMPARE(ground->itemText(1), QStringLiteral("Terrain: Lidar"));
    delete h.canvas->takeLayer(int(h.canvas->layers().indexOf(second)), false);
    QTRY_COMPARE(model->terrainChoices().size(), 1);
    QCOMPARE(ground->itemText(0), QStringLiteral("Terrain: First"));
    QCOMPARE(ground->itemText(1), QStringLiteral("2D mesh bed"));
}

/*! \brief Owner 2026-12-09: without a ground (the reference plane) the network stands at its
 *  inverts whatever the placement says, so the Network combo is disabled until the view reports
 *  a terrain or a mesh bed. */
void TestTerrainDisplay::networkComboStaysLiveOverThePlane()
{
    // Owner 2026-12-09: the placement is always selectable; over the plane At invert elevations
    // stands the network up and On the ground lays it flat there, so no surface kind disables it
    // or grays a row.
    using openswmmvis::scene::SurfaceKind;
    TerrainDisplayModel model;
    openswmmvis::ui::ViewToolbar toolbar(QStringLiteral("View"));
    QComboBox *network = toolbar.networkPlacementCombo();
    QVERIFY(network);
    toolbar.setDisplayModel(&model);
    QVERIFY(toolbar.displayGroup()->isEnabled());
    QVERIFY2(network->isEnabled(), "over the plane the combo must stay live");
    QVERIFY(network->toolTip().contains(QStringLiteral("flat on the plane")));
    for (const SurfaceKind kind :
         {SurfaceKind::Mesh, SurfaceKind::Terrain, SurfaceKind::Reference}) {
        model.setSurfaceKind(kind);
        QVERIFY(network->isEnabled());
    }
    using openswmmvis::scene::HeightSource;
    for (const HeightSource ground :
         {HeightSource::Terrain, HeightSource::MeshBed, HeightSource::ReferencePlane}) {
        model.setHeightSource(ground);
        for (int row = 0; row < network->count(); ++row)
            QVERIFY2(network->model()->flags(network->model()->index(row, 0)) & Qt::ItemIsEnabled,
                     qPrintable(network->itemText(row)));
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
        d.meshPlacement = openswmmvis::scene::MeshPlacement::Draped;
        d.terrainSeen = true; // chosen with a terrain in the project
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
        QVERIFY(d.meshPlacement == openswmmvis::scene::MeshPlacement::Draped);
        QVERIFY(d.terrainSeen && !d.meshSeen);
        TerrainDisplayModel::Display surface;
        surface.heightSource = openswmmvis::scene::HeightSource::Terrain;
        surface.networkPlacement = openswmmvis::scene::NetworkPlacement::OnSurface;
        h.window->terrainDisplay()->setDisplay(surface);
        QVERIFY2(ProjectSerializer::saveToFile(flat, h.window, &error), qPrintable(error));
        h.window->terrainDisplay()->setDisplay(TerrainDisplayModel::Display{});
        QVERIFY2(ProjectSerializer::saveToFile(plain, h.window, &error), qPrintable(error));
    }
    // Owner 2026-12-10: every choice is written, by name; nothing is left to a default.
    const auto saved = [](const QString &file, const QString &key) {
        return canvasBlock(file)
            .value(QStringLiteral("terrainDisplay"))
            .toObject()
            .value(key)
            .toVariant();
    };
    QCOMPARE(saved(oswp, QStringLiteral("heightSource")).toString(), QStringLiteral("mesh"));
    QCOMPARE(saved(oswp, QStringLiteral("networkPlacement")).toString(),
             QStringLiteral("seeThrough"));
    QCOMPARE(saved(oswp, QStringLiteral("meshPlacement")).toString(), QStringLiteral("draped"));
    QCOMPARE(saved(oswp, QStringLiteral("terrainSeen")), QVariant(true));
    QCOMPARE(saved(oswp, QStringLiteral("meshSeen")), QVariant(false));
    QCOMPARE(saved(flat, QStringLiteral("heightSource")).toString(), QStringLiteral("terrain"));
    QCOMPARE(saved(flat, QStringLiteral("networkPlacement")).toString(), QStringLiteral("surface"));
    QCOMPARE(saved(flat, QStringLiteral("meshPlacement")).toString(), QStringLiteral("bed"));
    QCOMPARE(saved(plain, QStringLiteral("heightSource")).toString(), QStringLiteral("reference"));
    QCOMPARE(saved(plain, QStringLiteral("networkPlacement")).toString(),
             QStringLiteral("inverts"));
    QCOMPARE(saved(plain, QStringLiteral("meshPlacement")).toString(), QStringLiteral("bed"));
    QCOMPARE(saved(plain, QStringLiteral("terrainSeen")), QVariant(false));
    QCOMPARE(saved(plain, QStringLiteral("opacity")).toDouble(), 0.4); // owner 2026-12-12
    {
        Harness h;
        QVERIFY(h.open());
        QVERIFY2(ProjectSerializer::applyFromFile(flat, h.window, &error), qPrintable(error));
        const TerrainDisplayModel::Display &d = h.window->terrainDisplay()->display();
        QVERIFY(d.heightSource == openswmmvis::scene::HeightSource::Terrain);
        QVERIFY(d.networkPlacement == openswmmvis::scene::NetworkPlacement::OnSurface);
        QVERIFY(d.meshPlacement == openswmmvis::scene::MeshPlacement::AtBed);
    }
}

/*! \brief Owner 2026-12-10: a project saved before the choices were explicit opens with what
 *  Automatic resolved to, and keeps the placements it did choose when its terrain loads. */
void TestTerrainDisplay::olderProjectFilesKeepTheirLook()
{
    using namespace openswmmvis::scene;
    const QString raster = fixture(QStringLiteral(
        "hydrothermal_gis_2026-10-17/rasterUsesChosenBandAndRejectsOutside/values.tif"));
    const QString current = output(QStringLiteral("older_display_current.oswp"));
    QString error;
    {
        // A project of today with an active terrain: the source the older files are cut from.
        Harness h;
        QVERIFY(h.open());
        auto *ground = new GISRasterLayer(raster, h.ws);
        h.canvas->addLayer(ground, false);
        h.window->setActiveTerrain(ground, false);
        h.window->terrainDisplay()->setExaggeration(2.0);
        QVERIFY2(ProjectSerializer::saveToFile(current, h.window, &error), qPrintable(error));
    }
    QFile in(current);
    QVERIFY(in.open(QIODevice::ReadOnly));
    const QJsonObject root = QJsonDocument::fromJson(in.readAll()).object();
    in.close();
    QVERIFY(
        root.value(QStringLiteral("canvas")).toObject().contains(QStringLiteral("terrainDisplay")));
    /*! Writes \p name as an older build would have: the display block with the three choices and
     *  the seen flags removed, then \p keep's keys put back; \p terrain false also drops the
     *  session's active terrain. An empty \p keep with \p block false drops the whole block. */
    const auto older = [&](const QString &name, const QJsonObject &keep, bool terrain,
                           bool block = true) {
        QJsonObject file = root;
        QJsonObject canvas = file.value(QStringLiteral("canvas")).toObject();
        QJsonObject display = canvas.value(QStringLiteral("terrainDisplay")).toObject();
        for (const QString &key :
             {QStringLiteral("heightSource"), QStringLiteral("networkPlacement"),
              QStringLiteral("meshPlacement"), QStringLiteral("terrainSeen"),
              QStringLiteral("meshSeen")})
            display.remove(key);
        for (auto it = keep.constBegin(); it != keep.constEnd(); ++it)
            display.insert(it.key(), it.value());
        if (block)
            canvas.insert(QStringLiteral("terrainDisplay"), display);
        else
            canvas.remove(QStringLiteral("terrainDisplay"));
        file.insert(QStringLiteral("canvas"), canvas);
        if (!terrain) {
            // The session's terrain block, wherever this schema keeps it.
            const auto strip = [](QJsonObject session) {
                session.remove(QStringLiteral("terrain"));
                return session;
            };
            if (file.contains(QStringLiteral("sessions"))) {
                QJsonArray sessions = file.value(QStringLiteral("sessions")).toArray();
                for (int i = 0; i < sessions.size(); ++i)
                    sessions[i] = strip(sessions.at(i).toObject());
                file.insert(QStringLiteral("sessions"), sessions);
            }
            file = strip(file);
            file.remove(QStringLiteral("gisLayers"));
        }
        const QString path = output(name);
        QFile out(path);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return QString();
        out.write(QJsonDocument(file).toJson());
        return path;
    };
    const auto is = [](const TerrainDisplayModel *m, HeightSource ground, NetworkPlacement network,
                       MeshPlacement mesh) {
        return m->heightSource() == ground && m->networkPlacement() == network &&
               m->meshPlacement() == mesh;
    };
    const auto describe = [](const TerrainDisplayModel *m) {
        return QStringLiteral("ground %1, network %2, mesh %3")
            .arg(int(m->heightSource()))
            .arg(int(m->networkPlacement()))
            .arg(int(m->meshPlacement()));
    };
    {
        // Automatic ground with an active terrain, the network chosen At inverts (the owner's
        // Bellinge case): the terrain is the Ground before its raster loads, and the raster
        // landing keeps At inverts; the mesh, left to Automatic, is draped.
        const QString file =
            older(QStringLiteral("older_display_inverts.oswp"),
                  {{QStringLiteral("networkPlacement"), QStringLiteral("inverts")}}, true);
        QVERIFY(!file.isEmpty());
        Harness h;
        QVERIFY(h.open());
        QVERIFY2(ProjectSerializer::applyFromFile(file, h.window, &error), qPrintable(error));
        TerrainDisplayModel *model = h.window->terrainDisplay();
        QCOMPARE(model->exaggeration(), 2.0);
        QVERIFY2(
            is(model, HeightSource::Terrain, NetworkPlacement::AtInverts, MeshPlacement::Draped),
            qPrintable(describe(model)));
        auto *ground = new GISRasterLayer(raster, h.ws);
        h.canvas->addLayer(ground, false);
        h.window->setActiveTerrain(ground, false);
        QVERIFY(model->hasTerrain());
        QVERIFY2(
            is(model, HeightSource::Terrain, NetworkPlacement::AtInverts, MeshPlacement::Draped),
            qPrintable(describe(model)));
    }
    {
        // Everything on Automatic with an active terrain: the terrain with a terrain's
        // placements, before its raster loads and after.
        const QString file = older(QStringLiteral("older_display_terrain.oswp"), {}, true);
        QVERIFY(!file.isEmpty());
        Harness h;
        QVERIFY(h.open());
        QVERIFY2(ProjectSerializer::applyFromFile(file, h.window, &error), qPrintable(error));
        TerrainDisplayModel *model = h.window->terrainDisplay();
        QVERIFY2(
            is(model, HeightSource::Terrain, NetworkPlacement::OnSurface, MeshPlacement::Draped),
            qPrintable(describe(model)));
        QVERIFY(model->display().terrainSeen);
        auto *ground = new GISRasterLayer(raster, h.ws);
        h.canvas->addLayer(ground, false);
        h.window->setActiveTerrain(ground, false);
        QVERIFY2(
            is(model, HeightSource::Terrain, NetworkPlacement::OnSurface, MeshPlacement::Draped),
            qPrintable(describe(model)));
    }
    {
        // A forced ground ("Reference plane") with an active terrain: the plane stays when the
        // raster loads; the placements Automatic gave over the plane.
        const QString file =
            older(QStringLiteral("older_display_plane.oswp"),
                  {{QStringLiteral("heightSource"), QStringLiteral("reference")}}, true);
        QVERIFY(!file.isEmpty());
        Harness h;
        QVERIFY(h.open());
        QVERIFY2(ProjectSerializer::applyFromFile(file, h.window, &error), qPrintable(error));
        TerrainDisplayModel *model = h.window->terrainDisplay();
        auto *ground = new GISRasterLayer(raster, h.ws);
        h.canvas->addLayer(ground, false);
        h.window->setActiveTerrain(ground, false);
        QVERIFY2(is(model, HeightSource::ReferencePlane, NetworkPlacement::AtInverts,
                    MeshPlacement::AtBed),
                 qPrintable(describe(model)));
    }
    {
        // Everything on Automatic, no terrain: the plane; a terrain added afterwards is the
        // document's first and becomes its Ground, as Automatic chose it.
        const QString file = older(QStringLiteral("older_display_automatic.oswp"), {}, false);
        QVERIFY(!file.isEmpty());
        Harness h;
        QVERIFY(h.open());
        QVERIFY2(ProjectSerializer::applyFromFile(file, h.window, &error), qPrintable(error));
        TerrainDisplayModel *model = h.window->terrainDisplay();
        QCOMPARE(model->exaggeration(), 2.0);
        QVERIFY2(is(model, HeightSource::ReferencePlane, NetworkPlacement::AtInverts,
                    MeshPlacement::AtBed),
                 qPrintable(describe(model)));
        auto *ground = new GISRasterLayer(raster, h.ws);
        h.canvas->addLayer(ground, false);
        h.window->setActiveTerrain(ground, false);
        QVERIFY2(
            is(model, HeightSource::Terrain, NetworkPlacement::OnSurface, MeshPlacement::Draped),
            qPrintable(describe(model)));
    }
    {
        // No display block at all (an untouched display): the same.
        const QString file = older(QStringLiteral("older_display_none.oswp"), {}, false, false);
        QVERIFY(!file.isEmpty());
        Harness h;
        QVERIFY(h.open());
        QVERIFY2(ProjectSerializer::applyFromFile(file, h.window, &error), qPrintable(error));
        QVERIFY(h.window->terrainDisplay()->isDefaultDisplay());
    }
}

/*! \brief The height source is a saved display value (one displayChanged); the resolved surface
 *  kind is the view's report to the model (its own signal, not a display value). */
void TestTerrainDisplay::heightSourceAndSurfaceKind()
{
    using openswmmvis::scene::HeightSource;
    using openswmmvis::scene::SurfaceKind;
    TerrainDisplayModel model;
    QVERIFY(model.heightSource() == HeightSource::ReferencePlane);
    QVERIFY(model.surfaceKind() == SurfaceKind::Reference);
    QVERIFY(model.isDefaultDisplay());
    QSignalSpy display(&model, &TerrainDisplayModel::displayChanged);
    QSignalSpy kind(&model, &TerrainDisplayModel::surfaceKindChanged);
    model.setHeightSource(HeightSource::MeshBed);
    QCOMPARE(display.count(), 1);
    QVERIFY(model.heightSource() == HeightSource::MeshBed);
    QVERIFY(!model.isDefaultDisplay());
    model.setHeightSource(HeightSource::MeshBed);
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
    // Mesh drape (owner 2026-12-09): the View tab's 2D mesh combo, beside Network. Explicit
    // (owner 2026-12-10): on the ground, or at its bed elevations (a document without a terrain).
    using openswmmvis::scene::MeshPlacement;
    TerrainDisplayModel model;
    QVERIFY(model.meshPlacement() == MeshPlacement::AtBed);
    QSignalSpy display(&model, &TerrainDisplayModel::displayChanged);
    model.setMeshPlacement(MeshPlacement::Draped);
    QCOMPARE(display.count(), 1);
    model.setMeshPlacement(MeshPlacement::Draped);
    QCOMPARE(display.count(), 1);
    QVERIFY(!model.isDefaultDisplay());

    openswmmvis::ui::ViewToolbar toolbar(QStringLiteral("View"));
    toolbar.setDisplayModel(&model);
    QComboBox *mesh = toolbar.meshPlacementCombo();
    QVERIFY(mesh && mesh->isEnabled());
    QCOMPARE(mesh->objectName(), QStringLiteral("viewMeshPlacementCombo"));
    QCOMPARE(mesh->count(), 2);
    QCOMPARE(mesh->itemText(0), QStringLiteral("On the ground"));
    QCOMPARE(mesh->itemText(1), QStringLiteral("At its bed elevations"));
    QVERIFY(mesh->toolTip().contains(QStringLiteral("terrain")));
    QVERIFY(!mesh->toolTip().contains(QStringLiteral("Automatic")));
    QCOMPARE(mesh->currentIndex(), 0);
    mesh->setCurrentIndex(1);
    QVERIFY(model.meshPlacement() == MeshPlacement::AtBed);
    QVERIFY(model.isDefaultDisplay());
    model.setMeshPlacement(MeshPlacement::Draped);
    QCOMPARE(mesh->currentIndex(), 0);
    // Its label, as every control of the group.
    const QList<QLabel *> labels = toolbar.displayGroup()->findChildren<QLabel *>();
    QVERIFY(std::any_of(labels.cbegin(), labels.cend(), [](const QLabel *label) {
        return label->text() == QStringLiteral("2D mesh");
    }));
}

void TestTerrainDisplay::networkPlacementChoosesTheMode()
{
    using openswmmvis::scene::NetworkPlacement;
    TerrainDisplayModel model;
    QVERIFY(model.networkPlacement() == NetworkPlacement::AtInverts); // the flat plane's
    QSignalSpy display(&model, &TerrainDisplayModel::displayChanged);
    model.setNetworkPlacement(NetworkPlacement::OnSurface);
    QCOMPARE(display.count(), 1);
    model.setNetworkPlacement(NetworkPlacement::OnSurface);
    QCOMPARE(display.count(), 1);
    QVERIFY(!model.isDefaultDisplay());

    openswmmvis::ui::ViewToolbar toolbar(QStringLiteral("View"));
    toolbar.setDisplayModel(&model);
    QComboBox *network = toolbar.networkPlacementCombo();
    QVERIFY(network && network->isEnabled());
    QCOMPARE(network->count(), 3);
    QCOMPARE(network->itemText(0), QStringLiteral("On the ground"));
    QCOMPARE(network->itemText(1), QStringLiteral("At invert elevations"));
    QCOMPARE(network->itemText(2), QStringLiteral("At invert elevations, ground see-through"));
    QVERIFY(!network->toolTip().contains(QStringLiteral("Automatic")));
    QCOMPARE(network->currentIndex(), 0);
    network->setCurrentIndex(2);
    QVERIFY(model.networkPlacement() == NetworkPlacement::AtInvertsSeeThrough);
    model.setNetworkPlacement(NetworkPlacement::OnSurface);
    QCOMPARE(network->currentIndex(), 0);
    network->setCurrentIndex(1);
    QVERIFY(model.networkPlacement() == NetworkPlacement::AtInverts);
    QVERIFY(model.isDefaultDisplay());
}

QTEST_MAIN(TestTerrainDisplay)
#include "test_terrain_display.moc"
