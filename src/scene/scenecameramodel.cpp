/**
 * @file      scenecameramodel.cpp
 * @brief     The 3D scene's one camera model: where the eye is, how it looks, and the view mode.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/scenecameramodel.h"

#include "scene/heightfield.h"

#include <algorithm>
#include <cmath>

namespace openswmmvis::scene
{

namespace
{
/*! \brief The frame used before a view sets one: flat, in meters. */
const GeoFrame &flatFrame()
{
    static const GeoFrame frame;
    return frame;
}

/*! \brief Wraps degrees into [0, 360). */
double wrapDegrees(double degrees)
{
    double d = std::fmod(degrees, 360.0);
    return d < 0.0 ? d + 360.0 : d;
}
} // namespace

SceneCameraModel::SceneCameraModel(QObject *parent) : QObject(parent) {}

void SceneCameraModel::setFrame(const GeoFrame *frame)
{
    m_frame = frame;
    emit changed();
}

void SceneCameraModel::setViewportSize(const QSize &size)
{
    if (size == m_viewport || size.isEmpty())
        return;
    m_viewport = size;
    emit changed();
}

Vec3d SceneCameraModel::target() const
{
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    if (const auto hit = f.intersectSurface(m_eye, m_forward))
        return *hit;
    if (!f.isGlobe())
        return m_eye + m_forward * std::max(1.0, m_eye.z);
    // The view axis misses the Earth: the ellipsoid point under its closest approach to the center.
    const Vec3d closest = m_eye + m_forward * std::max(0.0, -m_eye.dot(m_forward));
    const GeoPoint g = GeoFrame::geodeticFromEcef(closest);
    return GeoFrame::ecefFromGeodetic(g.lon, g.lat, 0.0);
}

double SceneCameraModel::range() const
{
    return (target() - m_eye).length();
}

double SceneCameraModel::heading() const
{
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    const Vec3d t = target();
    const Vec3d upT = f.upAt(t);
    // forward + up points along the view's horizontal heading at every tilt, 0 included.
    Vec3d h = m_forward + m_up;
    h = h - upT * h.dot(upT);
    return wrapDegrees(std::atan2(h.dot(f.eastAt(t)), h.dot(f.northAt(t))) / kDegree);
}

double SceneCameraModel::tilt() const
{
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    const double c = std::clamp((-m_forward).dot(f.upAt(target())), -1.0, 1.0);
    return std::acos(c) / kDegree;
}

double SceneCameraModel::eyeAltitude() const
{
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    return f.isGlobe() ? GeoFrame::geodeticFromEcef(m_eye).height : m_eye.z;
}

double SceneCameraModel::orthoHalfHeight() const
{
    return range() * std::tan(0.5 * kFieldOfView * kDegree);
}

double SceneCameraModel::minRange() const
{
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    return kMinRangeMeters / (f.isGlobe() ? 1.0 : f.metersPerUnit());
}

double SceneCameraModel::maxRange() const
{
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    return kMaxRangeMeters / (f.isGlobe() ? 1.0 : f.metersPerUnit());
}

SceneCameraModel::State SceneCameraModel::state() const
{
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    State s;
    const Vec3d t = target();
    if (f.isGlobe()) {
        const GeoPoint g = GeoFrame::geodeticFromEcef(t);
        s.targetX = g.lon;
        s.targetY = g.lat;
        s.targetHeight = g.height;
    } else {
        s.targetX = t.x;
        s.targetY = t.y;
        s.targetHeight = t.z;
    }
    s.range = range();
    s.heading = heading();
    s.tilt = tilt();
    s.mode = m_mode;
    s.planLocked = m_planLocked;
    return s;
}

void SceneCameraModel::setOrientation(const Vec3d &eye, const Vec3d &forward, const Vec3d &up)
{
    m_eye = eye;
    m_forward = forward.normalized();
    // Re-orthonormalize: many rotations accumulate rounding.
    m_up = (up - m_forward * up.dot(m_forward)).normalized();
}

void SceneCameraModel::lookAt(const Vec3d &target, double range, double heading, double tilt)
{
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    const double r = std::clamp(range, minRange(), maxRange());
    // Plan view is level and grid-north up whatever is asked.
    const bool plan = m_mode == Mode::Plan;
    const double h = (plan ? f.gridNorthHeading(target) : heading) * kDegree;
    const double t = plan ? 0.0 : std::clamp(tilt, 0.0, kMaxTilt) * kDegree;
    const Vec3d upT = f.upAt(target);
    const Vec3d along = f.northAt(target) * std::cos(h) + f.eastAt(target) * std::sin(h);
    const Vec3d forward = upT * -std::cos(t) + along * std::sin(t);
    const Vec3d up = upT * std::sin(t) + along * std::cos(t);
    setOrientation(target - forward * r, forward, up);
    emit changed();
}

Vec3d SceneCameraModel::aimFor(const Vec3d &target) const
{
    if (!isOrthographic())
        return target;
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    const double t = tilt() * kDegree;
    const double turned = heading() - f.gridNorthHeading(this->target());
    Vec3d aim = target;
    // Twice: the vertical at the point differs a little from the one at the target.
    for (int i = 0; i < 2; ++i) {
        const double h = (f.gridNorthHeading(aim) + turned) * kDegree;
        const Vec3d along = f.northAt(aim) * std::cos(h) + f.eastAt(aim) * std::sin(h);
        const Vec3d forward = f.upAt(aim) * -std::cos(t) + along * std::sin(t);
        // From far outside, so a target below 0 meets the near side of the globe.
        aim = f.intersectSurface(target - forward * maxRange(), forward).value_or(target);
    }
    return aim;
}

bool SceneCameraModel::setState(const State &s)
{
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    const Vec3d t = f.isGlobe() ? GeoFrame::ecefFromGeodetic(s.targetX, s.targetY, s.targetHeight)
                                : Vec3d{s.targetX, s.targetY, s.targetHeight};
    if (!std::isfinite(t.x) || !std::isfinite(t.y) || !std::isfinite(t.z))
        return false;
    const Mode oldMode = m_mode;
    const bool oldLocked = m_planLocked;
    m_mode = s.planLocked ? Mode::Plan : s.mode;
    m_planLocked = s.planLocked;
    if (m_mode == Mode::Plan)
        lookAt(t, s.range, f.gridNorthHeading(t), 0.0);
    else
        lookAt(t, s.range, s.heading, s.tilt);
    if (m_mode != oldMode)
        emit modeChanged(m_mode);
    if (m_planLocked != oldLocked)
        emit planLockedChanged(m_planLocked);
    return true;
}

double SceneCameraModel::planHeading() const
{
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    return f.gridNorthHeading(target());
}

void SceneCameraModel::levelToPlan()
{
    lookAt(target(), range(), planHeading(), 0.0);
}

void SceneCameraModel::setMode(Mode mode)
{
    const bool unlock = mode != Mode::Plan && m_planLocked;
    if (mode == m_mode && !unlock)
        return;
    const Mode oldMode = m_mode;
    m_mode = mode;
    if (unlock)
        m_planLocked = false;
    if (mode == Mode::Plan)
        levelToPlan();
    else
        emit changed();
    if (oldMode != m_mode)
        emit modeChanged(m_mode);
    if (unlock)
        emit planLockedChanged(false);
}

void SceneCameraModel::setPlanLocked(bool locked)
{
    if (locked == m_planLocked)
        return;
    const Mode oldMode = m_mode;
    m_planLocked = locked;
    if (locked) {
        m_mode = Mode::Plan;
        levelToPlan();
    }
    if (oldMode != m_mode)
        emit modeChanged(m_mode);
    emit planLockedChanged(m_planLocked);
}

void SceneCameraModel::keepOrthographicRange(double range)
{
    // The orthographic scale is the range; sliding the eye along the view moves no pixel.
    if (isOrthographic())
        m_eye = target() - m_forward * range;
}

void SceneCameraModel::applyRotation(const Vec3d &center, const Vec3d &axis, double radians)
{
    setOrientation(center + rotated(m_eye - center, axis, radians),
                   rotated(m_forward, axis, radians), rotated(m_up, axis, radians));
}

void SceneCameraModel::zoomAbout(const QPointF &pixel, double factor)
{
    if (!(factor > 0.0))
        return;
    const double r = range();
    const double s = std::clamp(r * factor, minRange(), maxRange()) / r;
    if (s == 1.0)
        return;
    const Vec3d p = worldAt(pixel).value_or(target());
    if (!isOrthographic()) {
        // The eye slides along the line to p: p keeps its direction from the eye, so its pixel.
        setOrientation(p + (m_eye - p) * s, m_forward, m_up);
    } else {
        // The view center moves toward p by (1 - s) of its offset while the half height scales
        // by s, so p keeps its place relative to the center.
        const Vec3d toP = p - m_eye;
        const Vec3d offset = toP - m_forward * toP.dot(m_forward);
        const Vec3d center = m_eye + offset * (1.0 - s);
        const GeoFrame &f = m_frame ? *m_frame : flatFrame();
        const Vec3d t = f.intersectSurface(center, m_forward).value_or(center + m_forward * r);
        setOrientation(t - m_forward * (r * s), m_forward, m_up);
        // On the globe the new target's vertical differs a little from the old one's.
        if (m_mode == Mode::Plan) {
            levelToPlan();
            return;
        }
    }
    emit changed();
}

void SceneCameraModel::grab(const Vec3d &anchor, const QPointF &pixel)
{
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    Vec3d o;
    Vec3d d;
    rayAt(pixel, o, d);
    if (!f.isGlobe()) {
        if (std::abs(d.z) < 1.0e-12)
            return;
        const double t = (anchor.z - o.z) / d.z;
        if (t <= 0.0)
            return;
        const Vec3d q = o + d * t;
        setOrientation(m_eye + (anchor - q), m_forward, m_up);
        emit changed();
        return;
    }
    // Hit the sphere through the anchor, then turn the camera about the Earth's center so that hit
    // becomes the anchor: the ray turns with the camera.
    const double radius = anchor.length();
    const double b = o.dot(d);
    const double c = o.dot(o) - radius * radius;
    const double disc = b * b - c;
    if (disc < 0.0)
        return;
    const double root = std::sqrt(disc);
    const double t = (-b - root) > 0.0 ? (-b - root) : (-b + root);
    if (t <= 0.0)
        return;
    const Vec3d q = o + d * t;
    const Vec3d axis = q.cross(anchor);
    const double sinPart = axis.length();
    if (sinPart < 1.0e-12 * radius * radius)
        return;
    const double range0 = range();
    applyRotation(Vec3d{}, axis / sinPart, std::atan2(sinPart, q.dot(anchor)));
    keepOrthographicRange(range0);
    if (m_mode == Mode::Plan)
        levelToPlan();
    else
        emit changed();
}

void SceneCameraModel::orbitAbout(const Vec3d &pivot, double headingDelta, double tiltDelta)
{
    if (m_planLocked)
        return;
    if (m_mode == Mode::Plan) {
        m_mode = Mode::Ortho;
        emit modeChanged(m_mode);
    }
    const double range0 = range();
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    const Vec3d upP = f.upAt(pivot);
    // Clockwise seen from above is a negative turn about up.
    if (headingDelta != 0.0)
        applyRotation(pivot, upP, -headingDelta * kDegree);
    if (tiltDelta != 0.0) {
        const double current = std::acos(std::clamp((-m_forward).dot(upP), -1.0, 1.0)) / kDegree;
        const double wanted = std::clamp(current + tiltDelta, 0.0, kMaxTilt);
        // A positive turn about the screen's right lifts the view toward the horizon.
        applyRotation(pivot, right(), (wanted - current) * kDegree);
    }
    keepOrthographicRange(range0);
    emit changed();
}

double SceneCameraModel::nearPlane() const
{
    return view().nearPlane;
}

double SceneCameraModel::farPlane() const
{
    return view().farPlane;
}

CameraView SceneCameraModel::view() const
{
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    CameraView v;
    v.eye = m_eye;
    v.forward = m_forward;
    v.up = m_up;
    v.viewport = m_viewport;
    v.fieldOfView = kFieldOfView;
    v.orthographic = isOrthographic();
    v.halfHeight = orthoHalfHeight();
    const double r = range();
    const double floorNear = 0.01 / (f.isGlobe() ? 1.0 : f.metersPerUnit());
    const double altitude = std::max(0.0, eyeAltitude());
    if (!v.orthographic) {
        v.nearPlane =
            std::max(floorNear, std::min(r * 1.0e-3, altitude > 0.0 ? altitude * 0.5 : floorNear));
        // Reversed depth needs no far plane; this one serves the standard convention.
        v.farPlane = f.isGlobe()
                         ? r + 2.0 * std::sqrt(altitude * (2.0 * GeoFrame::kSemiMajor + altitude))
                         : r * 20.0;
        v.farPlane = std::max(v.farPlane, v.nearPlane * 2.0);
        return v;
    }
    // The orthographic scale does not depend on the eye's distance. Back the eye off along the view
    // until the lowest ray on screen starts above the surface, so nothing in view is behind it.
    const double cosTilt = std::max(std::cos(tilt() * kDegree), 0.02);
    const double push = (v.halfHeight + 0.1 * r) / cosTilt;
    const double highest =
        m_heightField && f.isGlobe() ? std::max(0.0, m_heightField->maxHeight()) / cosTilt : 0.0;
    v.eye = m_eye - m_forward * (highest + push);
    v.nearPlane = std::max(floorNear, r * 1.0e-3);
    // The farthest surface a parallel ray can meet: over the horizon of the highest ray origin.
    const double top = altitude + push * cosTilt + v.halfHeight;
    v.farPlane = highest + push + r +
                 (f.isGlobe() ? 2.0 * std::sqrt(top * (2.0 * GeoFrame::kSemiMajor + top))
                              : 2.0 * top / cosTilt);
    return v;
}

double CameraView::aspect() const
{
    return viewport.height() > 0 ? double(viewport.width()) / double(viewport.height()) : 1.0;
}

double CameraView::pixelsPerUnitAt(double distance) const
{
    if (orthographic)
        return halfHeight > 0.0 ? 0.5 * viewport.height() / halfHeight : 0.0;
    const double focal = 0.5 * viewport.height() / std::tan(0.5 * fieldOfView * kDegree);
    return distance > 0.0 ? focal / distance : 0.0;
}

Mat4d CameraView::viewMatrix() const
{
    const Vec3d s = right();
    const Vec3d u = up;
    const Vec3d fw = forward;
    Mat4d v;
    v.m = {{{s.x, s.y, s.z, -s.dot(eye)},
            {u.x, u.y, u.z, -u.dot(eye)},
            {-fw.x, -fw.y, -fw.z, fw.dot(eye)},
            {0.0, 0.0, 0.0, 1.0}}};
    return v;
}

Mat4d CameraView::projectionMatrix(DepthConvention convention, bool clipZeroToOne, bool yDown) const
{
    const double a = aspect();
    const double n = nearPlane;
    const double far = farPlane;
    Mat4d p;
    if (!orthographic) {
        const double focal = 1.0 / std::tan(0.5 * fieldOfView * kDegree);
        p.m[0][0] = focal / a;
        p.m[1][1] = focal;
        p.m[3][2] = -1.0;
        if (convention == DepthConvention::Reversed) {
            // depth = n / distance: 1 at the near plane, 0 at infinity.
            p.m[2][3] = n;
        } else {
            p.m[2][2] = -(far + n) / (far - n);
            p.m[2][3] = -2.0 * far * n / (far - n);
        }
    } else {
        p.m[0][0] = 1.0 / (halfHeight * a);
        p.m[1][1] = 1.0 / halfHeight;
        p.m[3][3] = 1.0;
        if (convention == DepthConvention::Reversed) {
            p.m[2][2] = 1.0 / (far - n);
            p.m[2][3] = far / (far - n);
        } else {
            p.m[2][2] = -2.0 / (far - n);
            p.m[2][3] = -(far + n) / (far - n);
        }
    }
    // The backend's correction: y down where its normalized y points down; a standard depth
    // moved from [-1, 1] to [0, 1] where clip depth is that.
    Mat4d c = Mat4d::identity();
    if (yDown)
        c.m[1][1] = -1.0;
    if (convention == DepthConvention::Standard && clipZeroToOne) {
        c.m[2][2] = 0.5;
        c.m[2][3] = 0.5;
    }
    return c * p;
}

QMatrix4x4 CameraView::clipFromAnchor(const Vec3d &anchor, DepthConvention convention,
                                      bool clipZeroToOne, bool yDown) const
{
    return (projectionMatrix(convention, clipZeroToOne, yDown) * viewMatrix() *
            Mat4d::translation(anchor))
        .toFloat();
}

std::optional<QPointF> CameraView::pixelAt(const Vec3d &world) const
{
    // In eye space: no projection matrix, so no precision lost to near and far.
    const Vec3d d = world - eye;
    const double depth = d.dot(forward);
    const double x = d.dot(right());
    const double y = d.dot(up);
    if (depth <= 0.0)
        return std::nullopt;
    const double ppu = pixelsPerUnitAt(depth);
    return QPointF(0.5 * viewport.width() + x * ppu, 0.5 * viewport.height() - y * ppu);
}

void CameraView::rayAt(const QPointF &pixel, Vec3d &origin, Vec3d &direction) const
{
    const Vec3d r = right();
    const double ppu = pixelsPerUnitAt(1.0);
    const double dx = (pixel.x() - 0.5 * viewport.width()) / ppu;
    const double dy = (0.5 * viewport.height() - pixel.y()) / ppu;
    if (!orthographic) {
        origin = eye;
        direction = (forward + r * dx + up * dy).normalized();
        return;
    }
    origin = eye + r * dx + up * dy;
    direction = forward;
}

bool CameraView::outsideFrustum(const Vec3d &center, double radius, double marginPixels) const
{
    const Vec3d d = center - eye;
    const double depth = d.dot(forward);
    if (depth < -radius)
        return true;
    if (marginPixels > 0.0) {
        const double ppu = pixelsPerUnitAt(std::max(depth + radius, nearPlane));
        if (ppu > 0.0)
            radius += marginPixels / ppu;
    }
    const Vec3d r = right();
    if (orthographic) {
        const double halfW = halfHeight * aspect();
        return std::abs(d.dot(r)) > halfW + radius || std::abs(d.dot(up)) > halfHeight + radius;
    }
    const double tanY = std::tan(0.5 * fieldOfView * kDegree);
    const double tanX = tanY * aspect();
    // Inward normals of the four side planes, all through the eye.
    const Vec3d planes[4] = {(r + forward * tanX).normalized(), (forward * tanX - r).normalized(),
                             (up + forward * tanY).normalized(),
                             (forward * tanY - up).normalized()};
    for (const Vec3d &n : planes)
        if (d.dot(n) < -radius)
            return true;
    return false;
}

std::optional<Vec3d> SceneCameraModel::worldAt(const QPointF &pixel, double height) const
{
    const GeoFrame &f = m_frame ? *m_frame : flatFrame();
    Vec3d o;
    Vec3d d;
    rayAt(pixel, o, d);
    if (m_heightField)
        return m_heightField->hit(f, o, d,
                                  height); // P3: the terrain, or the ellipsoid without one.
    return f.intersectSurface(o, d, height);
}

double SceneCameraModel::pixelsPerUnitAtTarget() const
{
    return view().pixelsPerUnitAt(range());
}

} // namespace openswmmvis::scene
