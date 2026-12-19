/**
 * @file      globe3d_fidelity_capture.cpp
 * @brief     3D globe viewer P2.7: captures the real main window's 3D view in the states of the
 *            design mocks, for the fidelity review (P2 sub-plan section 5, item 4); P3.6 adds the
 *            Terrain popover and the Terrain tab's 3D Display group (P3 sub-plan section 5, item 3).
 * @details   Runs on the native display (QT_QPA_PLATFORM=cocoa), because the scene is drawn by
 *            QRhi and reads back blank offscreen; it is labeled "capture", not "gui", so the gui
 *            suite never runs it. The main window is 1440 x 900, as the mocks
 *            (workplans/artifacts/3d-globe-viewer-2026-12-05/mock, drawn at 1.5x). Every state is
 *            reached through the real controls (segments, lock, collapse); the camera's heading
 *            and tilt are set on its model, as a restored project sets them. The model is
 *            docs/manual/tutorials/models/coupled_plaza.inp (CRS EPSG:3857), copied first, or with
 *            GLOBE_FIDELITY_MODEL=bellinge the P0 Bellinge fixture, whose project names its SRTM
 *            raster as the active terrain (so the popover's header has a name and the Terrain tab
 *            is shown).
 *
 *            Output, per theme (light, dark, hc-light, hc-dark), in
 *            <GLOBE_FIDELITY_OUTPUT or tests/output/globe3d/p2/fidelity>/<theme>/: the window
 *            (<state>.png) and the chrome cropped from it, plus rects.json with every chrome
 *            rectangle in logical pixels.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/mapcanvas.h"
#include "scene/globeview.h"
#include "scene/modelmarker.h"
#include "scene/scenecameramodel.h"
#include "scene/scenenavigationcontroller.h"
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "ui/theme/chromestyle.h"
#include "ui/theme/thememanager.h"
#include "ui/toolbars/compacttoolbarcontroller.h"
#include "ui/toolbars/ribbongroup.h"
#include "ui/toolbars/terraintoolbar.h"
#include "ui/toolbars/viewtoolbar.h"
#include "ui/widgets/planlockchip.h"
#include "ui/widgets/terrainpopover.h"
#include "ui/widgets/viewcontrolsoverlay.h"
#include "ui/widgets/viewreadout.h"

#include <QAbstractButton>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QGuiApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QPair>
#include <QScreen>
#include <QSettings>
#include <QSlider>
#include <QStyleFactory>
#include <QTest>
#include <QToolButton>

using openswmmvis::scene::GlobeView;
using openswmmvis::scene::SceneCameraModel;
using openswmmvis::scene::TerrainDisplayModel;
using openswmmvis::ui::CompactToolbarController;
using openswmmvis::ui::RibbonGroup;
using openswmmvis::ui::TerrainPopover;
using openswmmvis::ui::ThemeManager;
using openswmmvis::ui::ViewControlsOverlay;
using openswmmvis::ui::ViewControlsState;
using Mode = SceneCameraModel::Mode;

namespace
{

QString outputDir()
{
    static const QString dir = qEnvironmentVariable("GLOBE_FIDELITY_OUTPUT",
                                                    QStringLiteral(SWMMVIS_GLOBE_FIDELITY_OUTPUT));
    return dir;
}

QJsonArray rectJson(const QRect &r)
{
    return {r.x(), r.y(), r.width(), r.height()};
}

} // namespace

class Globe3dFidelityCapture : public QObject
{
    Q_OBJECT

private:
    SWMMVis *m_win = nullptr;
    SWMMVisProjectWindow *m_project = nullptr;
    GlobeView *m_globe = nullptr;
    QJsonObject m_rects;

    /*! \brief The camera at \p heading and \p tilt over the model, \p range away, in \p mode. */
    void aim(Mode mode, double heading, double tilt, double range)
    {
        setCollapsed(false); // the segments are on the expanded row
        ViewControlsOverlay *controls = m_globe->viewControls();
        SceneCameraModel *camera = m_globe->camera();
        if (camera->isPlanLocked())
            QTest::mouseClick(controls->lockButton(), Qt::LeftButton); // unlock through the UI
        SceneCameraModel::State s = camera->state();
        s.targetX = m_center.x();
        s.targetY = m_center.y();
        s.range = range;
        s.heading = heading;
        s.tilt = tilt;
        s.mode = mode == Mode::Plan ? Mode::Plan : Mode::Perspective;
        s.planLocked = false;
        QVERIFY(camera->setState(s));
        m_globe->setCameraOwned();
        // The mode itself through its segment, as a user picks it.
        QTest::mouseClick(controls->modeButton(mode), Qt::LeftButton);
        QCOMPARE(camera->mode(), mode);
    }

    void setCollapsed(bool collapsed)
    {
        ViewControlsOverlay *controls = m_globe->viewControls();
        if (ViewControlsState::instance()->isCollapsed() == collapsed)
            return;
        QTest::mouseClick(collapsed ? controls->collapseButton() : controls->expandPill(),
                          Qt::LeftButton);
        QCOMPARE(ViewControlsState::instance()->isCollapsed(), collapsed);
    }

    void applyTheme(const QString &theme)
    {
        ThemeManager *themes = ThemeManager::instance();
        themes->setMode(theme.endsWith(QStringLiteral("dark")) ? ThemeManager::Mode::Dark
                                                               : ThemeManager::Mode::Light);
        themes->setContrastPreference(theme.startsWith(QStringLiteral("hc"))
                                          ? ThemeManager::Preference::On
                                          : ThemeManager::Preference::Off);
    }

    /*!
     * \brief Saves the window and the chrome crops of \p state under \p theme; \p extras are
     *        further widgets to crop (8 px around each), by name.
     */
    void capture(const QString &theme, const QString &state,
                 const QList<QPair<QString, QWidget *>> &extras = {})
    {
        QTest::qWait(700); // frames, tiles and the theme repaint settle
        const QString dir = outputDir() + QLatin1Char('/') + theme;
        QDir().mkpath(dir);
        const QPixmap window = m_win->grab();
        QVERIFY(window.save(dir + QLatin1Char('/') + state + QStringLiteral(".png")));
        const qreal dpr = window.devicePixelRatio();
        auto crop = [&](const QString &name, QWidget *widget, const QRect &local, int margin) {
            if (!widget || !widget->isVisible() || local.isEmpty())
                return;
            const QRect r(widget->mapTo(m_win, local.topLeft()), local.size());
            const QRect padded = r.adjusted(-margin, -margin, margin, margin);
            QJsonObject entry;
            entry[QStringLiteral("rect")] = rectJson(r);
            entry[QStringLiteral("crop")] = rectJson(padded);
            QJsonObject stateRects = m_rects.value(theme).toObject().value(state).toObject();
            stateRects[name] = entry;
            QJsonObject themeRects = m_rects.value(theme).toObject();
            themeRects[state] = stateRects;
            m_rects[theme] = themeRects;
            const QRect device(QPoint(qRound(padded.x() * dpr), qRound(padded.y() * dpr)),
                               QSize(qRound(padded.width() * dpr), qRound(padded.height() * dpr)));
            QVERIFY(window.copy(device).save(dir + QLatin1Char('/') + state + QLatin1Char('_') +
                                             name + QStringLiteral(".png")));
        };
        ViewControlsOverlay *controls = m_globe->viewControls();
        crop(QStringLiteral("controls"), controls,
             controls->compassRect().united(controls->rowRect()), 24);
        crop(QStringLiteral("row"), controls, controls->rowRect(), 0);
        crop(QStringLiteral("compass"), controls, controls->compassRect(), 0);
        if (m_globe->planLockChip()->isVisible())
            crop(QStringLiteral("chip"), m_globe, m_globe->planLockChip()->chipRect(), 24);
        openswmmvis::ui::ViewReadout *readout = m_globe->readout();
        if (!readout->chipRect().isEmpty())
            crop(QStringLiteral("readout_chip"), readout, readout->chipRect(), 0);
        crop(QStringLiteral("readout"), readout, QRect(0, readout->height() - 80, 640, 80), 0);
        if (m_globe->markerCard()->isVisible())
            crop(QStringLiteral("marker"), m_globe,
                 m_globe->markerCard()->geometry().adjusted(-90, -60, 20, 20), 0);
        // P3: the Terrain popover (spec section 3) while it is open, and its rows.
        if (TerrainPopover *popover = controls->terrainPopover(); popover && popover->isVisible()) {
            crop(QStringLiteral("popover"), popover, popover->cardRect(), 24);
            for (int r = 0; r < TerrainPopover::kRows; ++r)
                crop(QStringLiteral("popover_row%1").arg(r), popover, popover->rowRect(r), 0);
            crop(QStringLiteral("terrain_button"), controls, controls->terrainButton()->geometry(),
                 0);
        }
        for (const auto &extra : extras)
            crop(extra.first, extra.second, extra.second ? extra.second->rect() : QRect(), 8);
    }

    QPointF m_center;

private slots:
    void initTestCase()
    {
        QDir().mkpath(outputDir());
        QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMGlobeFidelity"));
        QCoreApplication::setApplicationName(QStringLiteral("GlobeFidelity"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           outputDir() + QStringLiteral("/settings"));
        QSettings().clear();
        ViewControlsState::instance()->reload();
        // The application's style (SWMMVisApplication): the chrome proxy over Fusion draws the
        // ribbon's controls and the popover's toggle; without it the captures showed Fusion's.
        qApp->setStyle(new openswmmvis::ui::ChromeStyle(QStyleFactory::create("Fusion")));
        // Every state lands at once; the preference survives the theme changes.
        ThemeManager::instance()->setMotionPreference(ThemeManager::Preference::On);

        // A working copy of the model; the tutorial's own folder is left alone. P3.6: the P0
        // Bellinge fixture (its .oswp, mesh, rain and SRTM raster) with GLOBE_FIDELITY_MODEL=bellinge.
        const QString model =
            qEnvironmentVariable("GLOBE_FIDELITY_MODEL", QStringLiteral("coupled_plaza"));
        const QString dir = outputDir() + QStringLiteral("/fixture");
        QDir(dir).removeRecursively();
        QDir().mkpath(dir);
        QString fixture;
        if (model == QLatin1String("bellinge")) {
            const QDir source(QStringLiteral(SWMMVIS_SOURCE_DIR) +
                              QStringLiteral("/tests/output/globe3d/p0/metal/fixture/bellinge_2d"));
            for (const QString &name : source.entryList(QDir::Files))
                QVERIFY(QFile::copy(source.filePath(name), dir + QLatin1Char('/') + name));
            fixture = dir + QStringLiteral("/BellingeSWMM_v021_nopervious.oswp");
        } else {
            fixture = dir + QStringLiteral("/coupled_plaza.inp");
            QVERIFY(
                QFile::copy(QStringLiteral(SWMMVIS_SOURCE_DIR) +
                                QStringLiteral("/docs/manual/tutorials/models/coupled_plaza.inp"),
                            fixture));
        }
        qputenv("SWMMVIS_MAP_RENDERER", "3d");
        qputenv("SWMMVIS_OPEN_ON_STARTUP", fixture.toUtf8());

        m_win = new SWMMVis(nullptr);
        m_win->resize(1440, 900);
        // On the densest screen (the built-in Retina one), wherever macOS would put the window.
        QScreen *screen = QGuiApplication::primaryScreen();
        for (QScreen *s : QGuiApplication::screens())
            if (s->devicePixelRatio() > screen->devicePixelRatio())
                screen = s;
        m_win->move(screen->availableGeometry().topLeft() + QPoint(20, 20));
        m_rects[QStringLiteral("screen")] =
            QJsonObject{{QStringLiteral("name"), screen->name()},
                        {QStringLiteral("devicePixelRatio"), screen->devicePixelRatio()},
                        {QStringLiteral("refreshRate"), screen->refreshRate()}};
        m_win->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_win));
        QTRY_COMPARE_WITH_TIMEOUT(m_win->findChildren<SWMMVisProjectWindow *>().size(), 1, 120000);
        m_project = m_win->findChildren<SWMMVisProjectWindow *>().first();
        m_project->showMaximized();
        QTRY_VERIFY_WITH_TIMEOUT(
            m_project->globeView() && m_project->globeView()->isShownOverCanvas(), 10000);
        m_globe = m_project->globeView();
        QVERIFY(m_globe->frame());
        QTest::qWait(500);
        const SceneCameraModel::State home = m_globe->camera()->state();
        m_center = QPointF(home.targetX, home.targetY);
    }

    void captureEveryState_data()
    {
        QTest::addColumn<QString>("theme");
        QTest::newRow("light") << QStringLiteral("light");
        QTest::newRow("dark") << QStringLiteral("dark");
        QTest::newRow("hc-light") << QStringLiteral("hc-light");
        QTest::newRow("hc-dark") << QStringLiteral("hc-dark");
    }

    void captureEveryState()
    {
        QFETCH(QString, theme);
        applyTheme(theme);
        ViewControlsOverlay *controls = m_globe->viewControls();

        // Expanded · Perspective (the main-window mock's camera: heading 318, tilt 73).
        setCollapsed(false);
        aim(Mode::Perspective, 318.0, 73.0, 260.0);
        capture(theme, QStringLiteral("perspective"));
        // Expanded · Ortho, and Ortho collapsed (main_window_3d_ortho_collapsed).
        aim(Mode::Ortho, 318.0, 62.0, 260.0);
        capture(theme, QStringLiteral("ortho"));
        setCollapsed(true);
        capture(theme, QStringLiteral("ortho_collapsed"));
        // Collapsed · Perspective.
        aim(Mode::Perspective, 318.0, 73.0, 260.0);
        setCollapsed(true);
        capture(theme, QStringLiteral("collapsed_perspective"));
        // Expanded · Plan, locked, with the plan-lock chip; then collapsed.
        aim(Mode::Plan, 0.0, 0.0, 120.0);
        QTest::mouseClick(controls->lockButton(), Qt::LeftButton);
        QVERIFY(m_globe->camera()->isPlanLocked());
        capture(theme, QStringLiteral("plan_locked"));
        setCollapsed(true);
        capture(theme, QStringLiteral("collapsed_plan_locked"));
        // Globe scale: the model marker and its card (viewport_orbit).
        aim(Mode::Perspective, 0.0, 0.0, 1.42e7);
        QTRY_VERIFY(m_globe->markerCard()->isVisible());
        capture(theme, QStringLiteral("orbit"));
    }

    void captureTerrainStates_data() { captureEveryState_data(); }

    /*!
     * \brief P3.6: the Terrain popover open from its button (spec section 3) with the spec's example
     *        values (3.0x, 45 %), then the Terrain tab's 3D Display group (spec section 8), the tab
     *        chosen as a user does.
     */
    void captureTerrainStates()
    {
        QFETCH(QString, theme);
        applyTheme(theme);
        ViewControlsOverlay *controls = m_globe->viewControls();
        TerrainDisplayModel *display = m_project->terrainDisplay();
        QVERIFY(display);
        display->setExaggeration(3.0);
        display->setOpacity(0.45);
        aim(Mode::Perspective, 318.0, 73.0, 260.0);
        QAbstractButton *terrain = controls->terrainButton();
        QVERIFY(terrain->isEnabled());
        QTest::mouseClick(terrain, Qt::LeftButton);
        TerrainPopover *popover = controls->terrainPopover();
        QVERIFY(popover && popover->isVisible());
        capture(theme, QStringLiteral("terrain_popover"));
        QTest::mouseClick(terrain, Qt::LeftButton);
        QVERIFY(!popover->isVisible());

        auto *tabs = m_win->findChild<CompactToolbarController *>();
        QVERIFY(tabs);
        const QString previous = tabs->currentTab();
        QVERIFY2(tabs->isTabVisible(QStringLiteral("terrain")), "the Terrain tab needs a raster");
        tabs->setCurrentTab(QStringLiteral("terrain"));
        auto *toolbar = m_win->findChild<TerrainToolbar *>();
        QVERIFY(toolbar && toolbar->displayGroup());
        RibbonGroup *group = toolbar->displayGroup();
        QTRY_VERIFY(group->isVisible());
        QList<QPair<QString, QWidget *>> extras;
        extras.append(qMakePair(QStringLiteral("display_group"), static_cast<QWidget *>(group)));
        extras.append(qMakePair(QStringLiteral("opacity_slider"),
                                static_cast<QWidget *>(toolbar->opacitySlider())));
        extras.append(
            qMakePair(QStringLiteral("hillshade"),
                      static_cast<QWidget *>(group->buttonForAction(toolbar->hillshadeAction()))));
        extras.append(qMakePair(
            QStringLiteral("elevation_tint"),
            static_cast<QWidget *>(group->buttonForAction(toolbar->elevationTintAction()))));
        capture(theme, QStringLiteral("terrain_tab"), extras);
        // Owner 2026-12-09: the exaggeration and the other 3D display settings sit on the View
        // tab, with or without a terrain.
        tabs->setCurrentTab(QStringLiteral("view"));
        auto *view = m_win->findChild<openswmmvis::ui::ViewToolbar *>();
        QVERIFY(view && view->displayGroup());
        QTRY_VERIFY(view->displayGroup()->isVisible());
        QList<QPair<QString, QWidget *>> viewExtras;
        viewExtras.append(qMakePair(QStringLiteral("display_group"),
                                    static_cast<QWidget *>(view->displayGroup())));
        viewExtras.append(qMakePair(QStringLiteral("exaggeration_spin"),
                                    static_cast<QWidget *>(view->exaggerationSpin())));
        viewExtras.append(qMakePair(QStringLiteral("surface_combo"),
                                    static_cast<QWidget *>(view->surfaceCombo())));
        capture(theme, QStringLiteral("view_tab"), viewExtras);
        tabs->setCurrentTab(previous);
        display->setDisplay(TerrainDisplayModel::Display{});
    }

    void cleanupTestCase()
    {
        QFile file(outputDir() + QStringLiteral("/rects.json"));
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            file.write(QJsonDocument(m_rects).toJson());
        ThemeManager::instance()->setContrastPreference(ThemeManager::Preference::Off);
        if (m_project)
            m_project->setHasChanges(false);
        m_win->close();
        delete m_win;
        m_win = nullptr;
    }
};

QTEST_MAIN(Globe3dFidelityCapture)
#include "globe3d_fidelity_capture.moc"
