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
 *            - Collapse and Visible are kept in SWMMVis::ViewControls.
 *            - Keyboard: Left and Right move along the row, Enter activates, Esc returns to the map.
 *            - Accessible names.
 *            - The 3D View commands follow the active document and act on its camera.
 *            Settings live in tests/output/globe3d/p2/p2.5/settings (reviewable).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/mapcanvas.h"
#include "project/openswmmvisworkspace.h"
#include "scene/globeview.h"
#include "scene/scenecameramodel.h"
#include "scene/scenenavigationcontroller.h"
#include "scene/sceneviewactions.h"
#include "swmmvisprojectwindow.h"
#include "ui/theme/thememanager.h"
#include "ui/widgets/overlaychrome.h"
#include "ui/widgets/planlockchip.h"
#include "ui/widgets/viewcontrolsoverlay.h"
#include "ui/widgets/viewreadout.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFontMetricsF>
#include <QLocale>
#include <QMenu>
#include <QPointer>
#include <QRegularExpression>
#include <QSettings>
#include <QTest>

#include <cmath>

using openswmmvis::scene::GlobeView;
using openswmmvis::scene::SceneCameraModel;
using openswmmvis::scene::SceneViewActions;
using openswmmvis::ui::OverlayColors;
using openswmmvis::ui::PlanLockChip;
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

int segmentWidth(const QString &text, bool current)
{
    const QFontMetricsF metrics(
        openswmmvis::ui::overlayFont(12.5, current ? QFont::DemiBold : QFont::Medium));
    return int(std::ceil(metrics.horizontalAdvance(text))) +
           2 * ViewControlsOverlay::kSegmentPadding;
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
    QCOMPARE(perspective->text(), QStringLiteral("Perspective"));
    QCOMPARE(ortho->text(), QStringLiteral("Ortho"));
    QCOMPARE(plan->text(), QStringLiteral("Plan"));
    QCOMPARE(perspective->geometry().topLeft(), row.topLeft() + QPoint(1 + 3, 1 + 3));
    QCOMPARE(perspective->width(), segmentWidth(QStringLiteral("Perspective"), false));
    QCOMPARE(ortho->width(), segmentWidth(QStringLiteral("Ortho"), false));
    QCOMPARE(plan->width(), segmentWidth(QStringLiteral("Plan"), true));
    QAbstractButton *lock = controls->lockButton();
    QAbstractButton *terrain = controls->terrainButton();
    QAbstractButton *collapse = controls->collapseButton();
    QCOMPARE(lock->size(), QSize(28, 26));
    QCOMPARE(terrain->size(), QSize(28, 26));
    QCOMPARE(collapse->size(), QSize(22, 26));
    const QList<QAbstractButton *> items{perspective, ortho, plan, lock};
    for (int i = 1; i < items.size(); ++i)
        QCOMPARE(items[i]->x() - (items[i - 1]->geometry().right() + 1), 2);
    QCOMPARE(terrain->x() - (lock->geometry().right() + 1), 2 + 2 + 1 + 2 + 2);
    QCOMPARE(collapse->x() - (terrain->geometry().right() + 1), 2);
    QCOMPARE(collapse->geometry().right() + 1 + 3 + 1, row.right() + 1);
    for (QAbstractButton *item : {perspective, ortho, plan, lock, terrain, collapse})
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
    // The current segment is semibold, so it widens.
    QCOMPARE(controls->modeButton(Mode::Perspective)->width(),
             segmentWidth(QStringLiteral("Perspective"), true));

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
    // Past Lock comes Terrain (enabled since P3), then Collapse.
    for (int i = 0; i < 4; ++i)
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Right);
    QVERIFY(controls->terrainButton()->hasFocus());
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
    for (QAction *a :
         {perspective, plan, lockPlan, northUp, toggle, renderer2D, renderer3D, viewControls})
        QVERIFY(a);
    // Three modes, separator, lock, north, then the O toggle (owner, 2026-12-07).
    QCOMPARE(actions->view3DMenu()->actions().size(), 7);
    QCOMPARE(actions->view3DMenu()->actions().last(), toggle);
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

    // The 2D Canvas: the 3D commands and View Controls are disabled.
    renderer2D->trigger();
    QCOMPARE(h.window->mapRenderer(), SWMMVisProjectWindow::MapRenderer::Canvas2D);
    QVERIFY(renderer2D->isChecked());
    for (QAction *a : {perspective, plan, lockPlan, northUp, toggle, viewControls})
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
