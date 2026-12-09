/**
 * @file      sceneviewactions.h
 * @brief     The 3D view's menu commands, kept in step with the active document (design spec
 *            section 9).
 * @details   View ▸ 3D View ▸ Perspective · Orthographic · Plan · Lock Plan View · North Up ·
 *            Toggle Perspective / Orthographic · Sun and Lighting, View ▸ View Controls and
 *            View ▸ Map Renderer ▸ 2D Canvas · 3D Scene. Sun and Lighting (also the Home
 *            ribbon's Lighting face) opens the view controls' sun popover, which edits the
 *            application's lighting preferences. The 3D View commands act on the active
 *            document's camera through its navigation controller, and are enabled only while that
 *            document shows the 3D scene. Their single-key shortcuts (P, O, N) work only while the
 *            keyboard focus is in the map: each project window's MapCanvas carries the actions
 *            with Qt::WidgetWithChildrenShortcut, so typing in a panel never moves the camera.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_SCENEVIEWACTIONS_H
#define OPENSWMMVIS_SCENE_SCENEVIEWACTIONS_H

#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QPointer>

#include <functional>

class QAction;
class QMdiArea;
class QMenu;
class QWidget;
class SWMMVisProjectWindow;

namespace openswmmvis::scene
{

class GlobeView;

/*!
 * \class SceneViewActions
 * \brief See the file description.
 */
class SceneViewActions : public QObject
{
    Q_OBJECT

public:
    /*! \brief Returns the active project window, or null. */
    using WindowProvider = std::function<SWMMVisProjectWindow *()>;

    /*!
     * \brief The actions, parented to \p mainWindow so the action registry finds them by name.
     * \param area The documents' MDI area; its activation re-reads \p activeWindow.
     */
    SceneViewActions(QWidget *mainWindow, QMdiArea *area, WindowProvider activeWindow);

    [[nodiscard]] QMenu *view3DMenu() const { return m_view3DMenu; }     ///< View ▸ 3D View.
    [[nodiscard]] QMenu *rendererMenu() const { return m_rendererMenu; } ///< View ▸ Map Renderer.
    [[nodiscard]] QAction *showViewControls() const { return m_showViewControls; }
    [[nodiscard]] QAction *lighting() const { return m_lighting; } ///< Sun and Lighting.

    /*! \brief Re-reads the active window and the enable and check states. */
    void refresh();

private:
    void track(SWMMVisProjectWindow *window);
    void watchGlobe();
    [[nodiscard]] GlobeView *shownGlobe() const;

    WindowProvider m_activeWindow;
    QPointer<SWMMVisProjectWindow> m_window;
    QPointer<GlobeView> m_globe;
    QList<QMetaObject::Connection> m_windowConnections;
    QList<QMetaObject::Connection> m_globeConnections;

    QMenu *m_view3DMenu = nullptr;
    QMenu *m_rendererMenu = nullptr;
    QAction *m_perspective = nullptr;
    QAction *m_ortho = nullptr;
    QAction *m_plan = nullptr;
    QAction *m_lockPlan = nullptr;
    QAction *m_northUp = nullptr;
    QAction *m_toggleProjection = nullptr;
    QAction *m_showViewControls = nullptr;
    QAction *m_lighting = nullptr;
    QAction *m_renderer2D = nullptr;
    QAction *m_renderer3D = nullptr;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_SCENEVIEWACTIONS_H
