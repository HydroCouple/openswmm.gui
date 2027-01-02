/**
 * @file      scenenavigationcontroller.cpp
 * @brief     Turns mouse, wheel and pinch input over the 3D scene into camera moves.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/scenenavigationcontroller.h"

#include "scene/geoframe.h"
#include "ui/theme/reducedmotion.h"

#include <QEasingCurve>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QVariantAnimation>
#include <QWheelEvent>

#include <cmath>
#include <utility>

namespace openswmmvis::scene
{

SceneNavigationController::SceneNavigationController(SceneCameraModel *camera, QObject *parent)
    : QObject(parent), m_camera(camera), m_animation(new QVariantAnimation(this))
{
    m_animation->setStartValue(0.0);
    m_animation->setEndValue(1.0);
    m_animation->setDuration(kEaseMilliseconds);
    m_animation->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_animation, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &value) { step(value.toDouble()); });
    connect(m_animation, &QVariantAnimation::finished, this, [this]() {
        step(1.0);
        m_motion = Motion::None;
        runDone();
    });
}

SceneNavigationController::~SceneNavigationController() = default;

bool SceneNavigationController::handleEvent(QEvent *event)
{
    if (!m_camera || !event)
        return false;
    switch (event->type()) {
    case QEvent::MouseButtonPress:
        return mousePress(static_cast<QMouseEvent *>(event));
    case QEvent::MouseMove:
        return mouseMove(static_cast<QMouseEvent *>(event));
    case QEvent::MouseButtonRelease:
        return mouseRelease(static_cast<QMouseEvent *>(event));
    case QEvent::MouseButtonDblClick:
        return mouseDoubleClick(static_cast<QMouseEvent *>(event));
    case QEvent::Wheel:
        return wheel(static_cast<QWheelEvent *>(event));
    case QEvent::NativeGesture:
        return pinch(static_cast<QNativeGestureEvent *>(event));
    default:
        return false;
    }
}

bool SceneNavigationController::mousePress(QMouseEvent *event)
{
    if (m_drag != Drag::None)
        return true; // A second button during a drag belongs to the drag.
    const Qt::MouseButton button = event->button();
    const bool alt = event->modifiers().testFlag(Qt::AltModifier);
    const bool grab = button == Qt::MiddleButton || (button == Qt::LeftButton && m_panTool && !alt);
    const bool orbit = button == Qt::RightButton || (button == Qt::LeftButton && alt);
    if (!grab && !orbit)
        return false;
    stopAnimation();
    const QPointF pos = event->position();
    m_dragButton = button;
    // Plan view locked: the drag that would orbit pans.
    if (grab || m_camera->isPlanLocked()) {
        m_drag = Drag::Grab;
        m_anchor = m_camera->worldAt(pos);
    } else {
        m_drag = Drag::Orbit;
        m_pivot = m_camera->worldAt(pos).value_or(m_camera->target());
        m_last = pos;
    }
    return true;
}

bool SceneNavigationController::mouseMove(QMouseEvent *event)
{
    if (m_drag == Drag::None)
        return false;
    const QPointF pos = event->position();
    if (m_drag == Drag::Grab) {
        if (m_anchor)
            m_camera->grab(*m_anchor, pos);
        else
            m_anchor =
                m_camera->worldAt(pos); // Pressed on the sky: hold the first surface point met.
        return true;
    }
    const QPointF d = pos - m_last;
    m_last = pos;
    m_camera->orbitAbout(m_pivot, d.x() * kOrbitDegreesPerPixel, -d.y() * kOrbitDegreesPerPixel);
    return true;
}

bool SceneNavigationController::mouseRelease(QMouseEvent *event)
{
    if (m_drag == Drag::None)
        return false;
    if (event->button() == m_dragButton) {
        m_drag = Drag::None;
        m_dragButton = Qt::NoButton;
        m_anchor.reset();
    }
    return true;
}

bool SceneNavigationController::mouseDoubleClick(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || m_drag != Drag::None)
        return false;
    const auto point = m_camera->worldAt(event->position());
    if (!point)
        return false;
    flyTo(*point, m_camera->range() * kFlyRangeFactor);
    return true;
}

bool SceneNavigationController::wheel(QWheelEvent *event)
{
    const double notches = double(event->angleDelta().y()) / 120.0;
    if (notches == 0.0)
        return false;
    // Wheel forward moves in.
    const double factor = std::pow(1.0 / kZoomPerNotch, notches);
    const bool trackpad = event->phase() != Qt::NoScrollPhase || !event->pixelDelta().isNull();
    if (trackpad) {
        finishAnimation();
        m_camera->zoomAbout(event->position(), factor);
    } else {
        zoomAt(event->position(), factor);
    }
    return true;
}

bool SceneNavigationController::pinch(QNativeGestureEvent *event)
{
    if (event->gestureType() != Qt::ZoomNativeGesture)
        return false;
    // value() is the change in scale since the last event: spreading the fingers moves in.
    const double scale = 1.0 + event->value();
    if (!(scale > 0.0))
        return true;
    finishAnimation();
    m_camera->zoomAbout(event->position(), 1.0 / scale);
    return true;
}

void SceneNavigationController::zoomAt(const QPointF &pixel, double factor)
{
    if (!m_camera || !(factor > 0.0))
        return;
    if (ui::motionReduced()) {
        finishAnimation();
        m_camera->zoomAbout(pixel, factor);
        return;
    }
    double remaining = 0.0;
    if (m_motion == Motion::Zoom)
        remaining = m_zoomLog * (1.0 - m_progress);
    else
        finishAnimation();
    m_animation->stop();
    m_motion = Motion::Zoom;
    m_zoomPixel = pixel;
    m_zoomLog = remaining + std::log(factor);
    m_progress = 0.0;
    m_animation->start();
}

void SceneNavigationController::flyTo(const Vec3d &target, double range)
{
    if (!m_camera)
        return;
    finishAnimation();
    m_flyFrom = m_camera->target();
    m_flyTo = target;
    m_flyRangeFrom = m_camera->range();
    m_flyRangeTo = range;
    m_flyHeading = m_camera->heading();
    m_flyTilt = m_camera->tilt();
    if (ui::motionReduced()) {
        m_camera->lookAt(target, range, m_flyHeading, m_flyTilt);
        return;
    }
    m_motion = Motion::Fly;
    m_progress = 0.0;
    m_animation->start();
}

bool SceneNavigationController::isAnimating() const
{
    return m_motion != Motion::None;
}

void SceneNavigationController::stopAnimation()
{
    m_animation->stop();
    m_motion = Motion::None;
    m_done = nullptr;
}

void SceneNavigationController::finishAnimation()
{
    if (m_motion == Motion::None)
        return;
    m_animation->stop();
    step(1.0);
    m_motion = Motion::None;
    runDone();
}

void SceneNavigationController::runDone()
{
    std::function<void()> done = std::exchange(m_done, nullptr);
    if (done)
        done();
}

void SceneNavigationController::turnTo(double heading, double tilt, std::function<void()> done)
{
    if (!m_camera)
        return;
    finishAnimation();
    m_turnTarget = m_camera->target();
    m_turnRange = m_camera->range();
    m_turnHeadingFrom = m_camera->heading();
    double delta = std::fmod(heading - m_turnHeadingFrom, 360.0);
    if (delta > 180.0)
        delta -= 360.0;
    else if (delta < -180.0)
        delta += 360.0;
    m_turnHeadingDelta = delta;
    m_turnTiltFrom = m_camera->tilt();
    m_turnTiltTo = tilt;
    m_done = std::move(done);
    if (ui::motionReduced()) {
        m_camera->lookAt(m_turnTarget, m_turnRange, heading, tilt);
        runDone();
        return;
    }
    m_motion = Motion::Turn;
    m_progress = 0.0;
    m_animation->start();
}

void SceneNavigationController::changeMode(SceneCameraModel::Mode mode, bool lockPlan)
{
    using Mode = SceneCameraModel::Mode;
    if (!m_camera)
        return;
    if (mode != Mode::Plan) {
        // The last choice wins: an unfinished turn into Plan does not arrive.
        stopAnimation();
        m_camera->setMode(mode);
        return;
    }
    const QPointer<SceneCameraModel> camera = m_camera;
    auto arrive = [camera, lockPlan] {
        if (!camera)
            return;
        camera->setMode(Mode::Plan);
        if (lockPlan)
            camera->setPlanLocked(true);
    };
    if (m_camera->mode() == Mode::Plan) {
        finishAnimation();
        arrive();
        return;
    }
    // The orientation eases; the projection switches when the camera arrives.
    turnTo(m_camera->planHeading(), 0.0, std::move(arrive));
}

void SceneNavigationController::faceNorth()
{
    if (!m_camera || m_camera->isPlanLocked() || m_camera->mode() == SceneCameraModel::Mode::Plan)
        return;
    finishAnimation();
    turnTo(0.0, m_camera->tilt());
}

Vec3d SceneNavigationController::flightTarget(double progress) const
{
    const GeoFrame *frame = m_camera->frame();
    if (!frame || !frame->isGlobe())
        return m_flyFrom + (m_flyTo - m_flyFrom) * progress;
    // Along the surface: longitude the short way round, latitude and height linearly.
    const GeoPoint a = GeoFrame::geodeticFromEcef(m_flyFrom);
    const GeoPoint b = GeoFrame::geodeticFromEcef(m_flyTo);
    double dLon = b.lon - a.lon;
    if (dLon > 180.0)
        dLon -= 360.0;
    else if (dLon < -180.0)
        dLon += 360.0;
    return GeoFrame::ecefFromGeodetic(a.lon + dLon * progress, a.lat + (b.lat - a.lat) * progress,
                                      a.height + (b.height - a.height) * progress);
}

void SceneNavigationController::step(double progress)
{
    if (!m_camera || m_motion == Motion::None || progress <= m_progress)
        return;
    if (m_motion == Motion::Zoom) {
        m_camera->zoomAbout(m_zoomPixel, std::exp(m_zoomLog * (progress - m_progress)));
    } else if (m_motion == Motion::Turn) {
        m_camera->lookAt(m_turnTarget, m_turnRange,
                         m_turnHeadingFrom + m_turnHeadingDelta * progress,
                         m_turnTiltFrom + (m_turnTiltTo - m_turnTiltFrom) * progress);
    } else {
        const double range =
            std::exp(std::log(m_flyRangeFrom) +
                     (std::log(m_flyRangeTo) - std::log(m_flyRangeFrom)) * progress);
        m_camera->lookAt(flightTarget(progress), range, m_flyHeading, m_flyTilt);
    }
    m_progress = progress;
}

} // namespace openswmmvis::scene
