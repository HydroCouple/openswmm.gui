/**
 * @file      scenenavigationcontroller.h
 * @brief     Turns mouse, wheel and pinch input over the 3D scene into camera moves.
 * @details   Plan section 4.4. Navigation works under every tool:
 *            - the wheel or a pinch zooms about the cursor (range 0.5 m to 20,000 km);
 *            - a middle drag, or a left drag while the Pan tool is active, grabs the surface;
 *            - a right drag, or Alt + left drag, orbits about the pressed point; dragging right turns
 *              the scene right (the near side follows the cursor), dragging up tilts toward the
 *              horizon, as HydroCoupleComposer's navigation does;
 *            - a double click flies to the point, halving the range.
 *            Wheel steps and flights ease over 200 ms, and are instant when Reduce motion is set; a
 *            trackpad's scroll and pinch already move smoothly and apply at once. While plan view is
 *            locked an orbit drag pans instead. The controller writes only to the SceneCameraModel.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_SCENENAVIGATIONCONTROLLER_H
#define OPENSWMMVIS_SCENE_SCENENAVIGATIONCONTROLLER_H

#include "scene/scenecameramodel.h"

#include <QObject>
#include <QPointF>
#include <QPointer>

#include <functional>
#include <optional>

class QEvent;
class QMouseEvent;
class QNativeGestureEvent;
class QVariantAnimation;
class QWheelEvent;

namespace openswmmvis::scene
{

/*!
 * \class SceneNavigationController
 * \brief The navigation gestures of one 3D view; it edits only the view's camera model.
 */
class SceneNavigationController : public QObject
{
    Q_OBJECT

public:
    static constexpr double kZoomPerNotch = 1.25; ///< Range divides by this per wheel notch in.
    static constexpr double kOrbitDegreesPerPixel =
        0.25;                                      ///< Heading and tilt per pixel of an orbit drag.
    static constexpr int kEaseMilliseconds = 200;  ///< Length of an eased move.
    static constexpr double kFlyRangeFactor = 0.5; ///< A double click's range, relative to now.

    /*!
     * \brief A controller for \p camera, which must outlive it or be destroyed with it.
     */
    explicit SceneNavigationController(SceneCameraModel *camera, QObject *parent = nullptr);
    ~SceneNavigationController() override;

    /*! \brief Whether the Pan tool is active, so a left drag grabs the surface. */
    void setPanToolActive(bool active) { m_panTool = active; }
    /*! \brief Whether a left drag grabs the surface. */
    [[nodiscard]] bool isPanToolActive() const { return m_panTool; }

    /*!
     * \brief Handles a mouse press, move, release or double click, a wheel event or a pinch.
     * \param event Positions are the view's logical pixels.
     * \return True when the event was a navigation gesture, so a tool must not also act on it.
     */
    bool handleEvent(QEvent *event);

    /*! \brief True between a navigation press and its release. */
    [[nodiscard]] bool isDragging() const { return m_drag != Drag::None; }

    /*!
     * \brief Zooms by \p factor about \p pixel, eased unless motion is reduced.
     * \param factor New range over old; below 1 moves in. Successive calls add up.
     */
    void zoomAt(const QPointF &pixel, double factor);

    /*!
     * \brief Flies to look at \p target from \p range away, keeping heading and tilt; eased unless
     *        motion is reduced.
     */
    void flyTo(const Vec3d &target, double range);

    /*!
     * \brief Turns the view to \p heading and \p tilt about the target, keeping the range; eased
     *        unless motion is reduced.
     * \param done Runs when the turn ends, also when it completes at once or is finished early;
     *             not when a gesture stops it.
     */
    void turnTo(double heading, double tilt, std::function<void()> done = {});

    /*!
     * \brief Changes the camera's mode (design spec section 2).
     * \details Perspective and Ortho switch at once and unlock. Plan first turns to grid north
     *          and straight down, eased, then switches, and locks when \p lockPlan.
     */
    void changeMode(SceneCameraModel::Mode mode, bool lockPlan = false);

    /*! \brief Turns to face north, keeping the tilt; nothing in Plan or while plan view is locked. */
    void faceNorth();

    /*! \brief True while an eased zoom, flight or turn runs. */
    [[nodiscard]] bool isAnimating() const;
    /*! \brief Stops an eased move where it is (a new gesture takes over). */
    void stopAnimation();
    /*! \brief Completes an eased move at once. */
    void finishAnimation();

private:
    enum class Drag { None, Grab, Orbit };
    enum class Motion { None, Zoom, Fly, Turn };

    bool mousePress(QMouseEvent *event);
    bool mouseMove(QMouseEvent *event);
    bool mouseRelease(QMouseEvent *event);
    bool mouseDoubleClick(QMouseEvent *event);
    bool wheel(QWheelEvent *event);
    bool pinch(QNativeGestureEvent *event);
    void step(double progress);
    [[nodiscard]] Vec3d flightTarget(double progress) const;
    void runDone();

    QPointer<SceneCameraModel> m_camera;
    bool m_panTool = false;

    Drag m_drag = Drag::None;
    Qt::MouseButton m_dragButton = Qt::NoButton;
    std::optional<Vec3d> m_anchor; ///< Grab: the surface point held under the cursor.
    Vec3d m_pivot;                 ///< Orbit: the point turned about.
    QPointF m_last;                ///< Orbit: the previous cursor position.

    QVariantAnimation *m_animation = nullptr;
    Motion m_motion = Motion::None;
    double m_progress = 0.0; ///< Animation progress already applied.
    QPointF m_zoomPixel;     ///< Zoom: the cursor.
    double m_zoomLog = 0.0;  ///< Zoom: log of the whole factor.
    Vec3d m_flyFrom;         ///< Fly: target at the start.
    Vec3d m_flyTo;           ///< Fly: target at the end.
    double m_flyRangeFrom = 0.0;
    double m_flyRangeTo = 0.0;
    double m_flyHeading = 0.0;
    double m_flyTilt = 0.0;
    Vec3d m_turnTarget;              ///< Turn: the target kept.
    double m_turnRange = 0.0;        ///< Turn: the range kept.
    double m_turnHeadingFrom = 0.0;  ///< Turn: heading at the start.
    double m_turnHeadingDelta = 0.0; ///< Turn: heading change, the short way round.
    double m_turnTiltFrom = 0.0;     ///< Turn: tilt at the start.
    double m_turnTiltTo = 0.0;       ///< Turn: tilt at the end.
    std::function<void()> m_done;    ///< Runs when the turn ends.
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_SCENENAVIGATIONCONTROLLER_H
