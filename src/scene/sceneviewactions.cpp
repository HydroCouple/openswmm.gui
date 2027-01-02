/**
 * @file      sceneviewactions.cpp
 * @brief     The 3D view's menu commands, kept in step with the active document.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/sceneviewactions.h"

#include "map/mapcanvas.h"
#include "scene/globeview.h"
#include "scene/scenecameramodel.h"
#include "scene/scenenavigationcontroller.h"
#include "swmmvisprojectwindow.h"
#include "ui/theme/iconfactory.h"
#include "ui/widgets/viewcontrolsoverlay.h"

#include <QAction>
#include <QActionGroup>
#include <QMdiArea>
#include <QMenu>

namespace openswmmvis::scene
{

using Mode = SceneCameraModel::Mode;

SceneViewActions::SceneViewActions(QWidget *mainWindow, QMdiArea *area, WindowProvider activeWindow)
    : QObject(mainWindow), m_activeWindow(std::move(activeWindow))
{
    setObjectName(QStringLiteral("sceneViewActions"));
    auto make = [this](const QString &text, const char *name, const QString &tip, bool checkable) {
        auto *action = new QAction(text, this);
        action->setObjectName(QLatin1String(name));
        action->setToolTip(tip);
        action->setStatusTip(tip);
        action->setCheckable(checkable);
        return action;
    };
    m_perspective = make(tr("&Perspective"), "actionView3DPerspective",
                         tr("Show the 3D view in perspective"), true);
    m_ortho = make(tr("&Orthographic"), "actionView3DOrtho",
                   tr("Show the 3D view without perspective"), true);
    m_plan = make(tr("P&lan"), "actionView3DPlan", tr("Look straight down, grid north up"), true);
    m_lockPlan = make(tr("Lock Plan &View"), "actionView3DLockPlan",
                      tr("Keep the 3D view in plan view, grid north up"), true);
    m_northUp =
        make(tr("&North Up"), "actionView3DNorthUp", tr("Turn the 3D view to face north"), false);
    m_toggleProjection =
        make(tr("&Toggle Perspective / Orthographic"), "actionView3DToggleProjection",
             tr("Switch the 3D view between perspective and orthographic"), false);
    m_showViewControls = make(tr("&View Controls"), "actionShowViewControls",
                              tr("Show the 3D view controls on every 3D map"), true);
    m_lighting =
        make(tr("&Sun and Lighting…"), "actionView3DLighting",
             tr("Set the sun's direction, shading and brightness for every 3D view"), false);
    m_lighting->setIcon(ui::IconFactory::icon(QStringLiteral("Lighting")));
    m_lighting->setIconText(tr("Lighting"));
    m_renderer2D = make(tr("&2D Canvas"), "actionMapRenderer2D",
                        tr("Show this document's map on the 2D canvas"), true);
    m_renderer3D = make(tr("&3D Scene"), "actionMapRenderer3D",
                        tr("Show this document's map in the 3D scene"), true);

    // The single-key shortcuts act only while the focus is in a map (see the file description).
    for (QAction *action :
         {m_perspective, m_ortho, m_plan, m_lockPlan, m_northUp, m_toggleProjection})
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);

    auto *modes = new QActionGroup(this);
    for (QAction *action : {m_perspective, m_ortho, m_plan})
        modes->addAction(action);
    auto *renderers = new QActionGroup(this);
    renderers->addAction(m_renderer2D);
    renderers->addAction(m_renderer3D);

    m_view3DMenu = new QMenu(tr("&3D View"), mainWindow);
    m_view3DMenu->setObjectName(QStringLiteral("menuView3D"));
    m_view3DMenu->addAction(m_perspective);
    m_view3DMenu->addAction(m_ortho);
    m_view3DMenu->addAction(m_plan);
    m_view3DMenu->addSeparator();
    m_view3DMenu->addAction(m_lockPlan);
    m_view3DMenu->addAction(m_northUp);
    m_view3DMenu->addAction(m_toggleProjection);
    m_view3DMenu->addSeparator();
    m_view3DMenu->addAction(m_lighting);
    m_rendererMenu = new QMenu(tr("Map &Renderer"), mainWindow);
    m_rendererMenu->setObjectName(QStringLiteral("menuMapRenderer"));
    m_rendererMenu->addAction(m_renderer2D);
    m_rendererMenu->addAction(m_renderer3D);

    auto changeMode = [this](Mode mode) {
        if (GlobeView *globe = shownGlobe())
            globe->navigation()->changeMode(mode);
        refresh();
    };
    connect(m_perspective, &QAction::triggered, this,
            [changeMode] { changeMode(Mode::Perspective); });
    connect(m_ortho, &QAction::triggered, this, [changeMode] { changeMode(Mode::Ortho); });
    connect(m_plan, &QAction::triggered, this, [changeMode] { changeMode(Mode::Plan); });
    connect(m_toggleProjection, &QAction::triggered, this, [this, changeMode] {
        if (GlobeView *globe = shownGlobe())
            changeMode(globe->camera()->mode() == Mode::Perspective ? Mode::Ortho
                                                                    : Mode::Perspective);
    });
    connect(m_lockPlan, &QAction::triggered, this, [this](bool lock) {
        if (GlobeView *globe = shownGlobe()) {
            if (lock)
                globe->navigation()->changeMode(Mode::Plan, true);
            else
                globe->camera()->setPlanLocked(false);
        }
        refresh();
    });
    connect(m_northUp, &QAction::triggered, this, [this] {
        if (GlobeView *globe = shownGlobe())
            globe->navigation()->faceNorth();
    });
    connect(m_lighting, &QAction::triggered, this, [this] {
        GlobeView *globe = shownGlobe();
        if (globe && globe->viewControls())
            globe->viewControls()->openSunPopover();
    });

    ui::ViewControlsState *state = ui::ViewControlsState::instance();
    m_showViewControls->setChecked(state->isVisible());
    connect(m_showViewControls, &QAction::toggled, state, &ui::ViewControlsState::setVisible);
    connect(state, &ui::ViewControlsState::visibleChanged, m_showViewControls,
            &QAction::setChecked);

    connect(m_renderer2D, &QAction::triggered, this, [this] {
        if (m_window)
            m_window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    });
    connect(m_renderer3D, &QAction::triggered, this, [this] {
        if (m_window)
            m_window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    });

    // The main window updates its active document on the same signal; read it afterwards.
    if (area)
        connect(area, &QMdiArea::subWindowActivated, this, &SceneViewActions::refresh,
                Qt::QueuedConnection);
    refresh();
}

GlobeView *SceneViewActions::shownGlobe() const
{
    GlobeView *globe = m_window ? m_window->globeView() : nullptr;
    return globe && globe->isShownOverCanvas() ? globe : nullptr;
}

void SceneViewActions::track(SWMMVisProjectWindow *window)
{
    if (window == m_window)
        return;
    for (const QMetaObject::Connection &connection : std::as_const(m_windowConnections))
        disconnect(connection);
    m_windowConnections.clear();
    m_window = window;
    if (!window)
        return;
    // The map carries the 3D commands so their keys work while it has the focus.
    if (MapCanvas *canvas = window->canvas())
        canvas->addActions(
            {m_perspective, m_ortho, m_plan, m_lockPlan, m_northUp, m_toggleProjection});
    m_windowConnections << connect(window, &SWMMVisProjectWindow::mapRendererChanged, this,
                                   &SceneViewActions::refresh);
}

void SceneViewActions::watchGlobe()
{
    GlobeView *globe = m_window ? m_window->globeView() : nullptr;
    if (globe == m_globe)
        return;
    for (const QMetaObject::Connection &connection : std::as_const(m_globeConnections))
        disconnect(connection);
    m_globeConnections.clear();
    m_globe = globe;
    if (!globe)
        return;
    SceneCameraModel *camera = globe->camera();
    m_globeConnections << connect(camera, &SceneCameraModel::modeChanged, this,
                                  &SceneViewActions::refresh);
    m_globeConnections << connect(camera, &SceneCameraModel::planLockedChanged, this,
                                  &SceneViewActions::refresh);
}

void SceneViewActions::refresh()
{
    track(m_activeWindow ? m_activeWindow() : nullptr);
    watchGlobe();

    const bool document = m_window != nullptr;
    const bool scene =
        document && m_window->mapRenderer() == SWMMVisProjectWindow::MapRenderer::Scene3D;
    m_renderer2D->setEnabled(document);
    m_renderer3D->setEnabled(document);
    m_renderer2D->setChecked(document && !scene);
    m_renderer3D->setChecked(scene);

    GlobeView *globe = shownGlobe();
    const SceneCameraModel *camera = globe ? globe->camera() : nullptr;
    const Mode mode = camera ? camera->mode() : Mode::Plan;
    const bool locked = camera && camera->isPlanLocked();
    for (QAction *action : {m_perspective, m_ortho, m_plan, m_lockPlan, m_toggleProjection,
                            m_showViewControls, m_lighting})
        action->setEnabled(camera != nullptr);
    m_northUp->setEnabled(camera && !locked && mode != Mode::Plan);
    m_perspective->setChecked(camera && mode == Mode::Perspective);
    m_ortho->setChecked(camera && mode == Mode::Ortho);
    m_plan->setChecked(camera && mode == Mode::Plan);
    m_lockPlan->setChecked(locked);
}

} // namespace openswmmvis::scene
