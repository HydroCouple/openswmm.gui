/**
 * @file      test_view_controls.cpp
 * @brief     3D globe viewer P2.5: the view controls, the plan-lock chip, the view readout and the
 *            3D View commands (P2 sub-plan, section 4, `test_view_controls`; design spec sections 2,
 *            4, 5 and 9).
 * @details   - Geometry: the row and the compass at the map's bottom right (inset 14, 8 between),
 *              item sizes and gaps, the separator, the collapsed pill; the chip at the top center;
 *              the readout at the bottom left. Checked in light, dark and high contrast, with the
 *              card fills sampled from the real widgets against the theme's tokens.
 *            - States: mode segments, lock, the disabled Terrain button (R8), the compass needle.
 *            - R38 (owner 2026-12-08): the Sun button right of Terrain and its popover over the
 *              Preferences' lighting.
 *            - Collapse and Visible are kept in SWMMVis::ViewControls.
 *            - Keyboard: Left and Right move along the row, Enter activates, Esc returns to the map.
 *            - The on-map legend, when anchored, stays clear of the controls and their cards.
 *            - Accessible names.
 *            - The 3D View commands follow the active document and act on its camera.
 *            Settings live in tests/output/globe3d/p2/p2.5/settings (reviewable).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "core/preferencesmanager.h"
#include "map/mapcanvas.h"
#include "project/openswmmvisworkspace.h"
#include "render/legendoverlaystyle.h"
#include "scene/globesceneitem.h"
#include "scene/globeview.h"
#include "scene/scenecameramodel.h"
#include "scene/scenenavigationcontroller.h"
#include "scene/sceneviewactions.h"
#include "swmmvisprojectwindow.h"
#include "ui/models/maptoolsmodel.h"
#include "ui/theme/thememanager.h"
#include "ui/widgets/legendoverlay.h"
#include "ui/widgets/maptoolsoverlay.h"
#include "ui/widgets/overlaychrome.h"
#include "ui/widgets/planlockchip.h"
#include "ui/widgets/sunpopover.h"
#include "ui/widgets/terrainpopover.h"
#include "ui/widgets/viewcontrolsoverlay.h"
#include "ui/widgets/viewreadout.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFontMetricsF>
#include <QJsonObject>
#include <QLocale>
#include <QMenu>
#include <QPointer>
#include <QRegularExpression>
#include <QSettings>
#include <QSlider>
#include <QTest>
#include <QToolButton>

#include <cmath>

using openswmmvis::scene::GlobeView;
using openswmmvis::scene::SceneCameraModel;
using openswmmvis::scene::SceneViewActions;
using openswmmvis::ui::LegendOverlay;
using openswmmvis::ui::MapToolsModel;
using openswmmvis::ui::MapToolsOverlay;
using openswmmvis::ui::OverlayColors;
using openswmmvis::ui::PlanLockChip;
using openswmmvis::ui::SunPopover;
using openswmmvis::ui::ThemeManager;
using openswmmvis::ui::ViewControlsOverlay;
using openswmmvis::ui::ViewControlsState;
using openswmmvis::ui::ViewReadout;
using Mode = SceneCameraModel::Mode;

namespace
{

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."))).filePath(name);
}

/*! \brief A shown project window with the 3D Scene, framed on its model. */
struct Harness {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    MapCanvas *canvas = nullptr;
    GlobeView *globe = nullptr;

    bool open(const QSize &size = QSize(900, 700))
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window = new SWMMVisProjectWindow(
            ws, fixture(QStringLiteral("implicit_backward_euler.inp")), nullptr);
        QList<QString> warnings, errors;
        if (!window->loadModel(warnings, errors))
            return false;
        window->resize(size);
        window->show();
        if (!QTest::qWaitForWindowExposed(window))
            return false;
        QTest::qWait(100);
        canvas = window->canvas();
        // One straight line (a zero-height extent): frame it as a user would.
        canvas->setExtent(MapExtent(-200.0, -300.0, 566.0, 300.0), false);
        window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        globe = window->globeView();
        QTest::qWait(50);
        return globe && globe->viewControls() && globe->planLockChip() && globe->readout();
    }
    ~Harness()
    {
        delete window;
        delete ws;
    }
};

QAbstractButton *button(ViewControlsOverlay *controls, const char *name)
{
    return controls->findChild<QAbstractButton *>(QLatin1String(name));
}

/*! \brief The widget's own pixel at \p at (its coordinates), as painted with its children. */
QColor pixel(QWidget *widget, const QPoint &at)
{
    const QImage image = widget->grab(QRect(at, QSize(1, 1))).toImage();
    return image.pixelColor(0, 0);
}

bool near(const QColor &a, const QColor &b, int tolerance = 2)
{
    return std::abs(a.red() - b.red()) <= tolerance &&
           std::abs(a.green() - b.green()) <= tolerance &&
           std::abs(a.blue() - b.blue()) <= tolerance;
}

QString describe(const QColor &c)
{
    return c.name(QColor::HexArgb);
}

} // namespace

class TestViewControls : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanup();
    void geometryAndFillsInEveryTheme_data();
    void geometryAndFillsInEveryTheme();
    void modesLockAndCompass();
    void planLockChip();
    void collapseAndVisibleAreSaved();
    void keyboardAlongTheRow();
    void sunPopoverPerSpec();
    void anchoredLegendStaysClear();
    void legendMadeBeforeThe3DView();
    void legendLeavesTheToolWheelFree();
    void readoutByMode();
    void commandsFollowTheDocument();
};

void TestViewControls::initTestCase()
{
    QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMViewControlsTests"));
    QCoreApplication::setApplicationName(QStringLiteral("ViewControls"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/settings"));
    QSettings().clear();
    ViewControlsState::instance()->reload();
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates)); // grouped numbers
    // Camera and collapse moves land at once. The preference, not the bare flag: every theme change
    // re-reads the system settings, which would turn motion back on.
    ThemeManager::instance()->setMotionPreference(ThemeManager::Preference::On);
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

void TestViewControls::cleanup()
{
    ViewControlsState::instance()->setCollapsed(false);
    ViewControlsState::instance()->setVisible(true);
    ThemeManager::instance()->setContrastPreference(ThemeManager::Preference::Off);
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

void TestViewControls::geometryAndFillsInEveryTheme_data()
{
    QTest::addColumn<int>("mode");
    QTest::addColumn<bool>("contrast");
    QTest::newRow("light") << int(ThemeManager::Mode::Light) << false;
    QTest::newRow("dark") << int(ThemeManager::Mode::Dark) << false;
    QTest::newRow("high contrast") << int(ThemeManager::Mode::Light) << true;
}

void TestViewControls::geometryAndFillsInEveryTheme()
{
    QFETCH(int, mode);
    QFETCH(bool, contrast);
    ThemeManager::instance()->setMode(ThemeManager::Mode(mode));
    ThemeManager::instance()->setContrastPreference(contrast ? ThemeManager::Preference::On
                                                             : ThemeManager::Preference::Off);
    Harness h;
    QVERIFY(h.open());
    ViewControlsOverlay *controls = h.globe->viewControls();
    QVERIFY(controls->isVisible());
    QCOMPARE(controls->geometry(), h.globe->rect());
    QCOMPARE(h.globe->camera()->mode(), Mode::Plan);

    // The row: bottom right, inset 14; 26-high items in 3 px padding and a 1 px border.
    const QRect row = controls->rowRect();
    QCOMPARE(row.right(), h.globe->width() - 1 - ViewControlsOverlay::kInset);
    QCOMPARE(row.bottom(), h.globe->height() - 1 - ViewControlsOverlay::kInset);
    QCOMPARE(row.height(), 26 + 2 * 3 + 2);

    // The compass: 64 round, right-aligned, 8 above the row.
    const QRect compass = controls->compassRect();
    QCOMPARE(compass.size(), QSize(64, 64));
    QCOMPARE(compass.right(), row.right());
    QCOMPARE(row.top() - (compass.bottom() + 1), 8);
    QCOMPARE(controls->compassButton()->geometry(), compass);

    // Items left to right, 2 apart, with the separator (1 + 2 margins) between Lock and Terrain.
    QAbstractButton *perspective = controls->modeButton(Mode::Perspective);
    QAbstractButton *ortho = controls->modeButton(Mode::Ortho);
    QAbstractButton *plan = controls->modeButton(Mode::Plan);
    // Owner 2026-12-09: the modes are glyphs, 28 wide like the Lock button, named by their
    // accessible text and tooltips, so the row is as narrow as its icons.
    QCOMPARE(perspective->text(), QStringLiteral("Perspective"));
    QCOMPARE(ortho->text(), QStringLiteral("Ortho"));
    QCOMPARE(plan->text(), QStringLiteral("Plan"));
    QCOMPARE(perspective->toolTip(), QStringLiteral("Perspective view"));
    QCOMPARE(ortho->toolTip(), QStringLiteral("Orthographic view"));
    QCOMPARE(plan->toolTip(), QStringLiteral("Plan view: straight down, north up"));
    QCOMPARE(perspective->geometry().topLeft(), row.topLeft() + QPoint(1 + 3, 1 + 3));
    for (QAbstractButton *segment : {perspective, ortho, plan})
        QCOMPARE(segment->width(), ViewControlsOverlay::kSegmentWidth);
    QCOMPARE(row.width(), 2 + 2 * 3 + 3 * 28 + 28 + (1 + 2 * 2) + 28 + 28 + 22 + 7 * 2);
    // The glyphs paint: the current segment draws its glyph in the text tone, the others in the
    // hint tone, so each button has a pixel that is neither its own fill nor the row's.
    const OverlayColors tones = OverlayColors::current();
    for (QAbstractButton *segment : {perspective, ortho, plan}) {
        const QImage image = segment->grab().toImage();
        int inked = 0;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x) {
                const QColor c = image.pixelColor(x, y);
                if (c.alpha() > 0 && !near(c, tones.raised, 8) && !near(c, tones.sunken, 8))
                    ++inked;
            }
        QVERIFY2(inked > 20,
                 qPrintable(segment->objectName() + QStringLiteral(" paints no glyph")));
    }
    QAbstractButton *lock = controls->lockButton();
    QAbstractButton *terrain = controls->terrainButton();
    QAbstractButton *sun = controls->sunButton();
    QAbstractButton *collapse = controls->collapseButton();
    QCOMPARE(lock->size(), QSize(28, 26));
    QCOMPARE(terrain->size(), QSize(28, 26));
    QCOMPARE(sun->size(), QSize(28, 26));
    QCOMPARE(collapse->size(), QSize(22, 26));
    const QList<QAbstractButton *> items{perspective, ortho, plan, lock};
    for (int i = 1; i < items.size(); ++i)
        QCOMPARE(items[i]->x() - (items[i - 1]->geometry().right() + 1), 2);
    QCOMPARE(terrain->x() - (lock->geometry().right() + 1), 2 + 2 + 1 + 2 + 2);
    // R38: the Sun button right of Terrain.
    QCOMPARE(sun->x() - (terrain->geometry().right() + 1), 2);
    QCOMPARE(collapse->x() - (sun->geometry().right() + 1), 2);
    QCOMPARE(collapse->geometry().right() + 1 + 3 + 1, row.right() + 1);
    for (QAbstractButton *item : {perspective, ortho, plan, lock, terrain, sun, collapse})
        QCOMPARE(item->height(), 26);

    // Fills, sampled from the painted widgets: the row is sunken, the current segment raised.
    const OverlayColors colors = OverlayColors::current();
    QVERIFY2(colors.raised != colors.sunken, "the two card tokens must differ for this check");
    const QColor rowFill = pixel(controls, QPoint(row.left() + 2, row.center().y()));
    QVERIFY2(near(rowFill, colors.sunken),
             qPrintable(describe(rowFill) + QStringLiteral(" vs ") + describe(colors.sunken)));
    const QColor current = pixel(plan, plan->rect().center() + QPoint(plan->width() / 2 - 3, 0));
    QVERIFY2(near(current, colors.raised),
             qPrintable(describe(current) + QStringLiteral(" vs ") + describe(colors.raised)));
    const QColor compassFill = pixel(controls->compassButton(), QPoint(10, 32));
    QVERIFY2(near(compassFill, colors.raised),
             qPrintable(describe(compassFill) + QStringLiteral(" vs ") + describe(colors.raised)));
    QCOMPARE(colors.dark, mode == int(ThemeManager::Mode::Dark));

    // Accessible names.
    QCOMPARE(controls->compassButton()->accessibleName(),
             QStringLiteral("Compass. Drag to orbit, click to face north"));
    QCOMPARE(lock->accessibleName(), QStringLiteral("Lock plan view"));
    QCOMPARE(collapse->accessibleName(), QStringLiteral("Collapse view controls"));
    QVERIFY(terrain->isEnabled()); // P3: enabled once the document's terrain display is bound
    QCOMPARE(sun->accessibleName(), QStringLiteral("Sun and lighting"));
    QCOMPARE(sun->toolTip(), QStringLiteral("Sun and lighting"));
    QVERIFY(sun->isEnabled()); // the sun is the application's: always there
}

void TestViewControls::modesLockAndCompass()
{
    Harness h;
    QVERIFY(h.open());
    ViewControlsOverlay *controls = h.globe->viewControls();
    SceneCameraModel *camera = h.globe->camera();
    QVERIFY(controls->modeButton(Mode::Plan)->isChecked());
    QCOMPARE(controls->needleAngle(), 0.0);

    QTest::mouseClick(controls->modeButton(Mode::Perspective), Qt::LeftButton);
    QCOMPARE(camera->mode(), Mode::Perspective);
    QVERIFY(controls->modeButton(Mode::Perspective)->isChecked());
    QVERIFY(!controls->modeButton(Mode::Plan)->isChecked());
    // A glyph segment keeps its width when it becomes current.
    QCOMPARE(controls->modeButton(Mode::Perspective)->width(), ViewControlsOverlay::kSegmentWidth);

    // Orbit, then the needle points to north on screen; a click faces north.
    camera->orbitAbout(camera->target(), 40.0, 30.0);
    const double heading = camera->heading();
    QVERIFY(std::abs(heading) > 1.0);
    QVERIFY(std::abs(controls->needleAngle() - std::fmod(360.0 - heading, 360.0)) < 1e-6);
    QTest::mouseClick(controls->compassButton(), Qt::LeftButton);
    QVERIFY2(std::abs(std::remainder(camera->heading(), 360.0)) < 1e-3,
             qPrintable(QString::number(camera->heading())));
    QVERIFY(std::abs(camera->tilt() - 30.0) < 0.5);

    // Ortho keeps the orientation; Plan levels it.
    QTest::mouseClick(controls->modeButton(Mode::Ortho), Qt::LeftButton);
    QCOMPARE(camera->mode(), Mode::Ortho);
    QTest::mouseClick(controls->modeButton(Mode::Plan), Qt::LeftButton);
    QCOMPARE(camera->mode(), Mode::Plan);
    QVERIFY(camera->tilt() < 1e-6);

    // Lock from another mode switches to plan view and locks; Perspective unlocks.
    QTest::mouseClick(controls->modeButton(Mode::Perspective), Qt::LeftButton);
    QTest::mouseClick(controls->lockButton(), Qt::LeftButton);
    QCOMPARE(camera->mode(), Mode::Plan);
    QVERIFY(camera->isPlanLocked());
    QVERIFY(controls->lockButton()->isChecked());
    // Locked: the compass does nothing.
    const double locked = camera->heading();
    QTest::mouseClick(controls->compassButton(), Qt::LeftButton);
    QCOMPARE(camera->heading(), locked);
    QTest::mouseClick(controls->modeButton(Mode::Perspective), Qt::LeftButton);
    QCOMPARE(camera->mode(), Mode::Perspective);
    QVERIFY(!camera->isPlanLocked());
    QVERIFY(!controls->lockButton()->isChecked());
}

void TestViewControls::planLockChip()
{
    Harness h;
    QVERIFY(h.open());
    PlanLockChip *chip = h.globe->planLockChip();
    QVERIFY(!chip->isVisible());
    h.globe->navigation()->changeMode(Mode::Plan, true);
    QVERIFY(chip->isVisible());
    QCOMPARE(chip->label(), QStringLiteral("Plan view locked · grid north"));
    QCOMPARE(chip->keyText(), QKeySequence(Qt::Key_P).toString(QKeySequence::NativeText));
    const QRect r = chip->chipRect();
    QCOMPARE(r.top(), PlanLockChip::kTop);
    QCOMPARE(r.height(), 30);
    QVERIFY(std::abs((r.left() + r.right() + 1) - h.globe->width()) <= 1);
    // Its fill is accentSoft, sampled inside the round end before the glyph.
    const OverlayColors colors = OverlayColors::current();
    const QPoint inside = QPoint(r.left() + 6, r.center().y()) - chip->pos();
    const QColor fill = pixel(chip, inside);
    QVERIFY2(near(fill, colors.accentSoft, 6),
             qPrintable(describe(fill) + QStringLiteral(" vs ") + describe(colors.accentSoft)));
    // A click unlocks.
    QTest::mouseClick(chip, Qt::LeftButton, {}, r.center() - chip->pos());
    QVERIFY(!h.globe->camera()->isPlanLocked());
    QVERIFY(!chip->isVisible());

    // A narrow map shortens the words.
    Harness narrow;
    QVERIFY(narrow.open(QSize(480, 500)));
    narrow.globe->navigation()->changeMode(Mode::Plan, true);
    QVERIFY(narrow.globe->width() < PlanLockChip::kNarrowMap);
    QCOMPARE(narrow.globe->planLockChip()->label(), QStringLiteral("Plan locked"));
}

void TestViewControls::collapseAndVisibleAreSaved()
{
    Harness h;
    QVERIFY(h.open());
    ViewControlsOverlay *controls = h.globe->viewControls();
    QTest::mouseClick(controls->collapseButton(), Qt::LeftButton);
    QVERIFY(ViewControlsState::instance()->isCollapsed());
    QVERIFY(QSettings().value(QStringLiteral("SWMMVis::ViewControls/Collapsed")).toBool());
    QAbstractButton *pill = controls->expandPill();
    QVERIFY(pill->isVisible());
    QVERIFY(!controls->modeButton(Mode::Plan)->isVisible());
    QCOMPARE(pill->height(), 24);
    QCOMPARE(pill->geometry(), controls->rowRect());
    QCOMPARE(pill->geometry().right(), h.globe->width() - 1 - 14);
    QCOMPARE(pill->text(), QStringLiteral("Plan"));
    const int unlockedWidth = pill->width();
    // Locked, the pill carries the 13 px lock glyph and 5 px before the name.
    h.globe->navigation()->changeMode(Mode::Plan, true);
    QCOMPARE(pill->width(), unlockedWidth + 13 + 5);
    QVERIFY(controls->compassButton()->isVisible()); // the compass stays
    QCOMPARE(controls->compassRect().bottom() + 1 + 8, pill->y());
    QTest::mouseClick(pill, Qt::LeftButton);
    QVERIFY(!ViewControlsState::instance()->isCollapsed());
    QVERIFY(controls->modeButton(Mode::Plan)->isVisible());

    // View ▸ View Controls toggles Visible, saved.
    ViewControlsState::instance()->setVisible(false);
    QVERIFY(!controls->isVisible());
    QVERIFY(!QSettings().value(QStringLiteral("SWMMVis::ViewControls/Visible"), true).toBool());
    ViewControlsState::instance()->setVisible(true);
    QVERIFY(controls->isVisible());
}

void TestViewControls::keyboardAlongTheRow()
{
    Harness h;
    QVERIFY(h.open());
    h.window->activateWindow();
    ViewControlsOverlay *controls = h.globe->viewControls();
    controls->focusControls();
    QTRY_VERIFY(controls->compassButton()->hasFocus());
    QVERIFY(controls->hasFocusInside());
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Right);
    QVERIFY(controls->modeButton(Mode::Perspective)->hasFocus());
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Right);
    QVERIFY(controls->modeButton(Mode::Ortho)->hasFocus());
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
    QCOMPARE(h.globe->camera()->mode(), Mode::Ortho);
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Left);
    QVERIFY(controls->modeButton(Mode::Perspective)->hasFocus());
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Space);
    QCOMPARE(h.globe->camera()->mode(), Mode::Perspective);
    // Past Lock comes Terrain (enabled since P3), then Sun (R38), then Collapse.
    for (int i = 0; i < 4; ++i)
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Right);
    QVERIFY(controls->terrainButton()->hasFocus());
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Right);
    QVERIFY(controls->sunButton()->hasFocus());
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Right);
    QVERIFY(controls->collapseButton()->hasFocus());
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Escape);
    QVERIFY(h.globe->hasFocus());
    QVERIFY(!controls->hasFocusInside());
    // The canvas hands its focus to the view shown.
    controls->focusControls();
    QVERIFY(controls->hasFocusInside());
    h.canvas->setFocus(Qt::OtherFocusReason);
    QVERIFY(h.globe->hasFocus());
}

void TestViewControls::sunPopoverPerSpec()
{
    // R38 (owner 2026-12-08: "a sun icon for configuring position of the sun, brightness, etc
    // from a pop up panel like the terrain settings"): the Sun button opens a card like the
    // terrain popover over the Preferences' lighting (one model, both ways): a header with Reset,
    // then Azimuth, Altitude, Shading and Brightness sliders.
    PreferencesManager *prefs = PreferencesManager::instance();
    prefs->resetLighting();
    Harness h;
    QVERIFY(h.open());
    ViewControlsOverlay *controls = h.globe->viewControls();
    QAbstractButton *sun = controls->sunButton();
    SunPopover *popover = controls->sunPopover();
    QVERIFY(popover);
    QVERIFY(!popover->isVisible());
    QVERIFY(!sun->isChecked());
    QCOMPARE(popover->accessibleName(), QStringLiteral("Sun and lighting"));
    QTest::mouseClick(sun, Qt::LeftButton);
    QVERIFY(popover->isVisible());
    QVERIFY(sun->isChecked());

    // The card: 252 wide, five 26-high rows 8 apart in the 12 padding, right edges aligned with
    // the row, 8 above it.
    const QRect row = controls->rowRect();
    const QRect card = popover->cardRect().translated(popover->pos());
    QCOMPARE(card.width(), 252);
    QCOMPARE(card.height(), 2 * 12 + 5 * 26 + 4 * 8);
    QCOMPARE(card.right(), row.right());
    QCOMPARE(row.top() - (card.bottom() + 1), 8);
    QCOMPARE(popover->rowRect(0).topLeft() - popover->cardRect().topLeft(), QPoint(12, 12));
    for (int r = 1; r < SunPopover::kRows; ++r)
        QCOMPARE(popover->rowRect(r).top() - (popover->rowRect(r - 1).bottom() + 1), 8);
    QCOMPARE(popover->labelText(SunPopover::Header), QStringLiteral("Sun"));
    QCOMPARE(popover->labelText(SunPopover::Azimuth), QStringLiteral("Azimuth"));
    QCOMPARE(popover->labelText(SunPopover::Altitude), QStringLiteral("Altitude"));
    QCOMPARE(popover->labelText(SunPopover::Shading), QStringLiteral("Shading"));
    QCOMPARE(popover->labelText(SunPopover::Brightness), QStringLiteral("Brightness"));
    QCOMPARE(popover->valueText(SunPopover::Azimuth), QString::fromUtf8("315°"));
    QCOMPARE(popover->valueText(SunPopover::Altitude), QString::fromUtf8("45°"));
    QCOMPARE(popover->valueText(SunPopover::Shading), QStringLiteral("65 %"));
    QCOMPARE(popover->valueText(SunPopover::Brightness), QStringLiteral("100 %"));
    // Slider rows as the terrain popover's: an 86 label, the slider, a 40 value.
    for (int r : {int(SunPopover::Azimuth), int(SunPopover::Altitude), int(SunPopover::Shading),
                  int(SunPopover::Brightness)}) {
        QSlider *slider = popover->slider(r);
        QVERIFY(slider);
        QCOMPARE(slider->geometry().left(), popover->rowRect(r).left() + 86 + 8);
        QCOMPARE(slider->geometry().right(), popover->rowRect(r).right() - 40 - 8);
    }
    QCOMPARE(popover->slider(SunPopover::Azimuth)->minimum(), 0);
    QCOMPARE(popover->slider(SunPopover::Azimuth)->maximum(), 359);
    QCOMPARE(popover->slider(SunPopover::Altitude)->maximum(), 90);
    QCOMPARE(popover->slider(SunPopover::Shading)->maximum(), 100);
    QCOMPARE(popover->slider(SunPopover::Brightness)->minimum(), 50);
    QCOMPARE(popover->slider(SunPopover::Brightness)->maximum(), 150);
    QVERIFY(popover->resetButton());
    QCOMPARE(popover->resetButton()->text(), QStringLiteral("Reset"));
    QVERIFY(popover->resetButton()->geometry().right() <= popover->rowRect(0).right());
    {
        const QRect corner = card.united(row).adjusted(-30, -30, 30, 30);
        h.globe->grab(corner.intersected(h.globe->rect()))
            .save(QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/sun_popover.png"));
    }

    // Live, both ways: the preferences move the sliders, the sliders the preferences.
    prefs->setSunAzimuth(90.0);
    QCOMPARE(popover->slider(SunPopover::Azimuth)->value(), 90);
    QCOMPARE(popover->valueText(SunPopover::Azimuth), QString::fromUtf8("90°"));
    popover->slider(SunPopover::Altitude)->setValue(20);
    QCOMPARE(prefs->sunAltitude(), 20.0);
    popover->slider(SunPopover::Shading)->setValue(100);
    QCOMPARE(prefs->shadingStrength(), 1.0);
    popover->slider(SunPopover::Brightness)->setValue(130);
    QCOMPARE(prefs->sunBrightness(), 1.3);
    QCOMPARE(popover->valueText(SunPopover::Brightness), QStringLiteral("130 %"));
    QCOMPARE(h.globe->sceneItem()->lighting().brightness, 1.3);
    // Reset: R30's sun and full brightness.
    QTest::mouseClick(popover->resetButton(), Qt::LeftButton);
    QCOMPARE(prefs->sunAzimuth(), 315.0);
    QCOMPARE(prefs->sunAltitude(), 45.0);
    QCOMPARE(prefs->shadingStrength(), 0.65);
    QCOMPARE(prefs->sunBrightness(), 1.0);
    QCOMPARE(popover->slider(SunPopover::Azimuth)->value(), 315);
    QVERIFY(popover->isVisible()); // Reset keeps the card open

    // Esc closes it and releases the button; a press outside closes; the button toggles; the
    // Terrain popover and this one take turns; collapsing the row closes it.
    QTest::keyClick(popover, Qt::Key_Escape);
    QVERIFY(!popover->isVisible());
    QVERIFY(!sun->isChecked());
    QTest::mouseClick(sun, Qt::LeftButton);
    QVERIFY(popover->isVisible());
    QTest::mouseClick(h.globe, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
    QVERIFY(!popover->isVisible());
    QVERIFY(!sun->isChecked());
    QTest::mouseClick(sun, Qt::LeftButton);
    QVERIFY(popover->isVisible());
    QTest::mouseClick(sun, Qt::LeftButton);
    QVERIFY(!popover->isVisible());
    QTest::mouseClick(controls->terrainButton(), Qt::LeftButton);
    QVERIFY(controls->terrainPopover()->isVisible());
    QTest::mouseClick(sun, Qt::LeftButton);
    QVERIFY(popover->isVisible());
    QVERIFY(!controls->terrainPopover()->isVisible());
    QVERIFY(!controls->terrainButton()->isChecked());
    ViewControlsState::instance()->setCollapsed(true);
    QVERIFY(!popover->isVisible());
    QVERIFY(!sun->isChecked());

    // Owner 2026-12-09: the menu and ribbon commands open the same popover through
    // openSunPopover(): while collapsed it sits above the pill; expanding keeps it, above the row;
    // with the controls hidden it still opens, at the row's place.
    controls->openSunPopover();
    QVERIFY(popover->isVisible());
    QVERIFY(sun->isChecked());
    QRect opened = popover->cardRect().translated(popover->pos());
    QCOMPARE(opened.right(), controls->rowRect().right());
    QCOMPARE(controls->rowRect().top() - (opened.bottom() + 1), 8);
    QCOMPARE(controls->rowRect().height(), ViewControlsOverlay::kPillHeight);
    ViewControlsState::instance()->setCollapsed(false);
    QVERIFY(popover->isVisible());
    opened = popover->cardRect().translated(popover->pos());
    QCOMPARE(controls->rowRect().top() - (opened.bottom() + 1), 8);
    controls->openSunPopover(); // a second command keeps it open
    QVERIFY(popover->isVisible() && sun->isChecked());
    QTest::keyClick(popover, Qt::Key_Escape);
    QVERIFY(!popover->isVisible());
    ViewControlsState::instance()->setVisible(false);
    QVERIFY(!controls->isVisible());
    controls->openSunPopover();
    QVERIFY(popover->isVisible());
    QTest::keyClick(popover, Qt::Key_Escape);
    ViewControlsState::instance()->setVisible(true);
    prefs->resetLighting();
}

/*! \brief The compass, the row and an open card: what the legend must not cover. */
static QRegion controlsArea(const ViewControlsOverlay *controls)
{
    QRegion area = QRegion(controls->compassRect()) | controls->rowRect();
    if (const SunPopover *sun = controls->sunPopover(); sun && sun->isVisible())
        area |= sun->cardRect().translated(sun->pos());
    return area;
}

void TestViewControls::anchoredLegendStaysClear()
{
    using Style = OpenSWMM::Render::LegendOverlayStyle;
    Harness h;
    QVERIFY(h.open());
    ViewControlsOverlay *controls = h.globe->viewControls();
    LegendOverlay legend(h.canvas);
    Style *style = legend.style();
    style->setTitle(QStringLiteral("A legend wide enough to reach over the buttons"));
    style->setShowTitle(true);
    style->setExplicitHeight(200);
    legend.show();
    const auto clear = [&] { return !controlsArea(controls).intersects(legend.geometry()); };
    const auto corner = [&] { // where the bottom-right anchor puts it without the controls
        return QPoint(h.canvas->width() - 12 - legend.width(), h.canvas->height() - 12 - 200);
    };

    QCOMPARE(style->anchor(), Style::Anchor::BottomRight);
    const QJsonObject saved = style->toJson();
    QVERIFY2(clear(), "bottom right");
    QCOMPARE(legend.x(), corner().x()); // still on the right edge
    QCOMPARE(legend.height(), 200);
    const QPoint above = legend.pos();

    // It follows the compass, which drops a little when the row turns into the lower pill; an open
    // card moves it further up, until the card closes.
    const auto gap = [&] { return controls->compassRect().top() - (legend.geometry().bottom() + 1); };
    QCOMPARE(gap(), 8);
    ViewControlsState::instance()->setCollapsed(true);
    QCOMPARE(gap(), 8);
    ViewControlsState::instance()->setCollapsed(false);
    QCOMPARE(legend.pos(), above);
    QTest::mouseClick(controls->sunButton(), Qt::LeftButton);
    QVERIFY(controls->sunPopover()->isVisible());
    QVERIFY2(clear(), "an open card");
    controls->sunPopover()->dismiss();
    QCOMPARE(legend.pos(), above);

    // Without the controls, and on the 2D map, it is in its corner.
    ViewControlsState::instance()->setVisible(false);
    QCOMPARE(legend.pos(), corner());
    ViewControlsState::instance()->setVisible(true);
    QCOMPARE(legend.pos(), above);
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    QCOMPARE(legend.pos(), corner());
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    QCOMPARE(legend.pos(), above);

    // It follows the window, and scrolls when there is no room for all of it.
    for (const QSize &size : {QSize(700, 420), QSize(1100, 800)}) {
        h.window->resize(size);
        QTRY_VERIFY2(clear(), qPrintable(QStringLiteral("%1 px high").arg(size.height())));
        QVERIFY(h.canvas->rect().contains(legend.geometry()));
    }
    QCOMPARE(style->toJson(), saved); // only the place on screen changed

    // Every other anchor: a legend that reaches the controls ends above them, one that does not
    // stays where it was.
    style->setExplicitHeight(2000);
    for (const auto anchor : {Style::Anchor::TopRight, Style::Anchor::Right}) {
        style->setAnchor(anchor);
        QVERIFY2(clear(), "a tall legend on the right");
        QCOMPARE(legend.y(), 12);
    }
    style->setExplicitHeight(100);
    style->setAnchor(Style::Anchor::TopRight);
    QCOMPARE(legend.y(), 12);
    style->setAnchor(Style::Anchor::BottomLeft);
    QCOMPARE(legend.pos(), QPoint(12, h.canvas->height() - 12 - 100));

    // Where the user dragged it, it stays, also over the controls.
    const QPoint dragged(h.canvas->width() - legend.width() - 20, controls->compassRect().top());
    style->setAnchor(Style::Anchor::Free);
    legend.move(dragged);
    QVERIFY(!clear());
    ViewControlsState::instance()->setCollapsed(true);
    ViewControlsState::instance()->setCollapsed(false);
    QCOMPARE(legend.pos(), dragged);
}

void TestViewControls::legendMadeBeforeThe3DView()
{
    // A project opened on the 2D map with its legend shown, then switched to 3D.
    MapCanvas canvas;
    canvas.resize(900, 700);
    LegendOverlay legend(&canvas);
    legend.style()->setTitle(QStringLiteral("Made first"));
    legend.style()->setShowTitle(true);
    legend.show();
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));
    GlobeView globe(&canvas);
    globe.setShownOverCanvas(true);
    QTRY_VERIFY(!controlsArea(globe.viewControls()).intersects(legend.geometry()));
}

void TestViewControls::legendLeavesTheToolWheelFree()
{
    // On a short map a legend above the controls would reach the tool wheel, a quarter of the way
    // down the right edge: it sits to the left of the controls instead.
    Harness h;
    QVERIFY(h.open());
    const ViewControlsOverlay *controls = h.globe->viewControls();
    MapToolsModel tools;
    MapToolsOverlay wheel(h.canvas, &tools);
    QVERIFY(wheel.isVisible());
    LegendOverlay legend(h.canvas);
    legend.style()->setTitle(QStringLiteral("A legend over the buttons"));
    legend.style()->setShowTitle(true);
    legend.style()->setExplicitHeight(200);
    legend.show();
    const auto overHub = [&] { return legend.geometry().intersects(wheel.hub()->geometry()); };
    const auto besideTheControls = [&] {
        return legend.geometry().right() + 1 == controls->rowRect().left() - 8 &&
               legend.geometry().bottom() + 1 == h.canvas->height() - 12;
    };
    // Room for both: above the controls, on the right edge.
    QVERIFY(!overHub());
    QCOMPARE(legend.geometry().right() + 1, h.canvas->width() - 12);
    QCOMPARE(controls->compassRect().top() - (legend.geometry().bottom() + 1), 8);
    // No room: beside them, at its full height.
    legend.style()->setExplicitHeight(h.canvas->height() - 200);
    QVERIFY(!overHub());
    QVERIFY(!controlsArea(controls).intersects(legend.geometry()));
    QVERIFY(besideTheControls());
    QCOMPARE(legend.height(), h.canvas->height() - 200);
    // The wheel hidden: above again.
    tools.setVisible(false);
    legend.style()->setExplicitHeight(h.canvas->height() - 201);
    QCOMPARE(legend.geometry().right() + 1, h.canvas->width() - 12);
}

void TestViewControls::readoutByMode()
{
    QCOMPARE(ViewReadout::formatAltitude(850.0, true), QStringLiteral("850 m"));
    QCOMPARE(ViewReadout::formatAltitude(1240.0, true), QStringLiteral("1.24 km"));
    QCOMPARE(ViewReadout::formatAltitude(12345.0, true), QStringLiteral("12.3 km"));
    QCOMPARE(ViewReadout::formatAltitude(500.0, false), QStringLiteral("1,640 ft"));
    QCOMPARE(ViewReadout::formatAltitude(2000.0, false), QStringLiteral("1.24 mi"));

    Harness h;
    QVERIFY(h.open());
    ViewReadout *readout = h.globe->readout();
    QCOMPARE(readout->geometry(), h.globe->rect());
    // Plan: the scale bar only.
    QVERIFY(readout->showsScaleBar());
    QVERIFY(readout->chipText().isEmpty());
    QVERIFY(readout->scaleBarPixels() > 0);
    // Ortho: the scale bar, then "Heading · tilt".
    h.globe->navigation()->changeMode(Mode::Ortho);
    SceneCameraModel *camera = h.globe->camera();
    camera->orbitAbout(camera->target(), 30.0, 40.0);
    QVERIFY(readout->showsScaleBar());
    const QString ortho = readout->chipText();
    QVERIFY2(
        QRegularExpression(QStringLiteral("^Heading \\d+° · tilt \\d+°$")).match(ortho).hasMatch(),
        qPrintable(ortho));
    QRect chip = readout->chipRect();
    QCOMPARE(chip.bottom(), h.globe->height() - 1 - ViewReadout::kBottom);
    QVERIFY(chip.left() > ViewReadout::kLeft + readout->scaleBarPixels());
    // Perspective: the eye chip at the left, no scale bar.
    h.globe->navigation()->changeMode(Mode::Perspective);
    QVERIFY(!readout->showsScaleBar());
    const QString perspective = readout->chipText();
    QVERIFY2(QRegularExpression(
                 QStringLiteral("^Eye [\\d.,]+ (m|km|ft|mi) · heading \\d+° · tilt \\d+°$"))
                 .match(perspective)
                 .hasMatch(),
             qPrintable(perspective));
    chip = readout->chipRect();
    QCOMPARE(chip.left(), ViewReadout::kLeft);
    QCOMPARE(chip.bottom(), h.globe->height() - 1 - ViewReadout::kBottom);
}

void TestViewControls::commandsFollowTheDocument()
{
    Harness h;
    QVERIFY(h.open());
    QWidget host;
    QPointer<SWMMVisProjectWindow> active = h.window;
    auto *actions = new SceneViewActions(&host, nullptr, [&active] { return active.data(); });
    auto action = [&host](const char *name) {
        return host.findChild<QAction *>(QLatin1String(name));
    };
    QAction *perspective = action("actionView3DPerspective");
    QAction *plan = action("actionView3DPlan");
    QAction *lockPlan = action("actionView3DLockPlan");
    QAction *northUp = action("actionView3DNorthUp");
    QAction *toggle = action("actionView3DToggleProjection");
    QAction *renderer2D = action("actionMapRenderer2D");
    QAction *renderer3D = action("actionMapRenderer3D");
    QAction *viewControls = action("actionShowViewControls");
    QAction *lighting = action("actionView3DLighting");
    for (QAction *a : {perspective, plan, lockPlan, northUp, toggle, renderer2D, renderer3D,
                       viewControls, lighting})
        QVERIFY(a);
    // Three modes, separator, lock, north, the O toggle (owner, 2026-12-07), then a separator and
    // Sun and Lighting (owner, 2026-12-09: the sun is system-wide, so it has a menu home).
    QCOMPARE(actions->view3DMenu()->actions().size(), 9);
    QCOMPARE(actions->view3DMenu()->actions().at(6), toggle);
    QCOMPARE(actions->view3DMenu()->actions().last(), lighting);
    QCOMPARE(lighting->text(), QString::fromUtf8("&Sun and Lighting…"));
    QCOMPARE(lighting->iconText(), QStringLiteral("Lighting")); // the ribbon face's label
    QVERIFY(!lighting->isCheckable()); // its icon: test_icon_factory renders every catalog alias
    QCOMPARE(actions->rendererMenu()->actions().size(), 2);
    // The map carries the single-key commands, scoped to it.
    QVERIFY(h.canvas->actions().contains(lockPlan));
    QCOMPARE(lockPlan->shortcutContext(), Qt::WidgetWithChildrenShortcut);

    // 3D shown: enabled and checked from the camera.
    QVERIFY(perspective->isEnabled() && lockPlan->isEnabled() && viewControls->isEnabled());
    QVERIFY(plan->isChecked());
    QVERIFY(renderer3D->isChecked());
    QVERIFY(!northUp->isEnabled()); // plan view is already grid north up
    lockPlan->trigger();
    QVERIFY(h.globe->camera()->isPlanLocked());
    QVERIFY(lockPlan->isChecked());
    perspective->trigger();
    QCOMPARE(h.globe->camera()->mode(), Mode::Perspective);
    QVERIFY(!lockPlan->isChecked());
    QVERIFY(northUp->isEnabled());
    toggle->trigger();
    QCOMPARE(h.globe->camera()->mode(), Mode::Ortho);
    toggle->trigger();
    QCOMPARE(h.globe->camera()->mode(), Mode::Perspective);
    // Sun and Lighting opens the view controls' sun popover and checks its button.
    QVERIFY(lighting->isEnabled());
    ViewControlsOverlay *controls = h.globe->viewControls();
    QVERIFY(!controls->sunPopover()->isVisible());
    lighting->trigger();
    QVERIFY(controls->sunPopover()->isVisible());
    QVERIFY(controls->sunButton()->isChecked());
    QTest::keyClick(controls->sunPopover(), Qt::Key_Escape);
    QVERIFY(!controls->sunPopover()->isVisible());

    // The 2D Canvas: the 3D commands and View Controls are disabled.
    renderer2D->trigger();
    QCOMPARE(h.window->mapRenderer(), SWMMVisProjectWindow::MapRenderer::Canvas2D);
    QVERIFY(renderer2D->isChecked());
    for (QAction *a : {perspective, plan, lockPlan, northUp, toggle, viewControls, lighting})
        QVERIFY(!a->isEnabled());
    renderer3D->trigger();
    QVERIFY(perspective->isEnabled());

    // No document: nothing to act on.
    active = nullptr;
    actions->refresh();
    QVERIFY(!renderer2D->isEnabled() && !renderer3D->isEnabled() && !perspective->isEnabled());
}

QTEST_MAIN(TestViewControls)
#include "test_view_controls.moc"
