/**
 * @file      geoframe.cpp
 * @brief     The 3D scene's world frame: canvas CRS to Earth-centered WGS84, or a flat plane.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/geoframe.h"

#include "map/spatialreferencesystem.h"

#include <ogr_spatialref.h>

#include <cmath>

namespace openswmmvis::scene
{

GeoFrame::GeoFrame() = default;

GeoFrame::GeoFrame(const SpatialReferenceSystem *canvasSrs)
{
    if (!canvasSrs || canvasSrs->isLocal() || !canvasSrs->ogrSpatialReference())
        return;
    const auto unit = canvasSrs->planarLinearUnit();
    if (unit.usable && unit.metresPerUnit > 0.0)
        m_metersPerUnit = unit.metresPerUnit;
    else if (canvasSrs->ogrSpatialReference()->IsGeographic())
        m_metersPerUnit = kSemiMajor * kDegree; // A degree along the equator.
    SpatialReferenceSystem wgs84(QStringLiteral("EPSG"), 4326);
    if (!wgs84.ogrSpatialReference())
        return;
    m_toGeodetic = canvasSrs->createTransformationTo(wgs84);
    m_fromGeodetic = wgs84.createTransformationTo(*canvasSrs);
    if (m_toGeodetic && m_fromGeodetic) {
        // A point outside the projection's domain is an answer (false), not an error to print.
        m_toGeodetic->SetEmitErrors(false);
        m_fromGeodetic->SetEmitErrors(false);
        m_kind = Kind::Globe;
        return;
    }
    if (m_toGeodetic)
        OGRCoordinateTransformation::DestroyCT(m_toGeodetic);
    if (m_fromGeodetic)
        OGRCoordinateTransformation::DestroyCT(m_fromGeodetic);
    m_toGeodetic = m_fromGeodetic = nullptr;
}

GeoFrame::~GeoFrame()
{
    if (m_toGeodetic)
        OGRCoordinateTransformation::DestroyCT(m_toGeodetic);
    if (m_fromGeodetic)
        OGRCoordinateTransformation::DestroyCT(m_fromGeodetic);
}

Vec3d GeoFrame::ecefFromGeodetic(double lonDeg, double latDeg, double height)
{
    const double lon = lonDeg * kDegree;
    const double lat = latDeg * kDegree;
    const double sinLat = std::sin(lat);
    const double cosLat = std::cos(lat);
    const double n = kSemiMajor / std::sqrt(1.0 - kEccentricity2 * sinLat * sinLat);
    return {(n + height) * cosLat * std::cos(lon), (n + height) * cosLat * std::sin(lon),
            (n * (1.0 - kEccentricity2) + height) * sinLat};
}

GeoPoint GeoFrame::geodeticFromEcef(const Vec3d &ecef)
{
    // Heikkinen (1982), exact closed form; sub-millimeter at every height the scene uses.
    constexpr double a = kSemiMajor;
    constexpr double b = kSemiMinor;
    constexpr double e2 = kEccentricity2;
    constexpr double ep2 = (a * a - b * b) / (b * b);
    const double p = std::sqrt(ecef.x * ecef.x + ecef.y * ecef.y);
    GeoPoint g;
    g.lon = std::atan2(ecef.y, ecef.x) / kDegree;
    if (p < 1.0e-9) {
        g.lat = ecef.z >= 0.0 ? 90.0 : -90.0;
        g.height = std::abs(ecef.z) - b;
        return g;
    }
    const double z = ecef.z;
    const double f = 54.0 * b * b * z * z;
    const double gg = p * p + (1.0 - e2) * z * z - e2 * (a * a - b * b);
    const double c = e2 * e2 * f * p * p / (gg * gg * gg);
    const double s = std::cbrt(1.0 + c + std::sqrt(c * c + 2.0 * c));
    const double k = s + 1.0 + 1.0 / s;
    const double pp = f / (3.0 * k * k * gg * gg);
    const double q = std::sqrt(1.0 + 2.0 * e2 * e2 * pp);
    const double r0 = -(pp * e2 * p) / (1.0 + q) +
                      std::sqrt(0.5 * a * a * (1.0 + 1.0 / q) -
                                pp * (1.0 - e2) * z * z / (q * (1.0 + q)) - 0.5 * pp * p * p);
    const double t = p - e2 * r0;
    const double u = std::sqrt(t * t + z * z);
    const double v = std::sqrt(t * t + (1.0 - e2) * z * z);
    const double z0 = b * b * z / (a * v);
    g.height = u * (1.0 - b * b / (a * v));
    g.lat = std::atan((z + ep2 * z0) / p) / kDegree;
    return g;
}

Vec3d GeoFrame::normalAt(double lonDeg, double latDeg)
{
    const double lon = lonDeg * kDegree;
    const double lat = latDeg * kDegree;
    return {std::cos(lat) * std::cos(lon), std::cos(lat) * std::sin(lon), std::sin(lat)};
}

Vec3d GeoFrame::eastAt(double lonDeg)
{
    const double lon = lonDeg * kDegree;
    return {-std::sin(lon), std::cos(lon), 0.0};
}

Vec3d GeoFrame::northAt(double lonDeg, double latDeg)
{
    const double lon = lonDeg * kDegree;
    const double lat = latDeg * kDegree;
    return {-std::sin(lat) * std::cos(lon), -std::sin(lat) * std::sin(lon), std::cos(lat)};
}

bool GeoFrame::canvasToGeodetic(double x, double y, double &lon, double &lat) const
{
    if (!m_toGeodetic)
        return false;
    double xs = x;
    double ys = y;
    if (!m_toGeodetic->Transform(1, &xs, &ys) || !std::isfinite(xs) || !std::isfinite(ys))
        return false;
    lon = xs;
    lat = ys;
    return true;
}

bool GeoFrame::geodeticToCanvas(double lon, double lat, double &x, double &y) const
{
    if (!m_fromGeodetic)
        return false;
    double xs = lon;
    double ys = lat;
    if (!m_fromGeodetic->Transform(1, &xs, &ys) || !std::isfinite(xs) || !std::isfinite(ys))
        return false;
    x = xs;
    y = ys;
    return true;
}

bool GeoFrame::canvasToWorld(double x, double y, double height, Vec3d &world) const
{
    if (!isGlobe()) {
        world = {x, y, height};
        return true;
    }
    double lon = 0.0;
    double lat = 0.0;
    if (!canvasToGeodetic(x, y, lon, lat))
        return false;
    world = ecefFromGeodetic(lon, lat, height);
    return true;
}

bool GeoFrame::worldToCanvas(const Vec3d &world, double &x, double &y, double &height) const
{
    if (!isGlobe()) {
        x = world.x;
        y = world.y;
        height = world.z;
        return true;
    }
    const GeoPoint g = geodeticFromEcef(world);
    height = g.height;
    return geodeticToCanvas(g.lon, g.lat, x, y);
}

Vec3d GeoFrame::upAt(const Vec3d &world) const
{
    if (!isGlobe())
        return {0.0, 0.0, 1.0};
    const GeoPoint g = geodeticFromEcef(world);
    return normalAt(g.lon, g.lat);
}

Vec3d GeoFrame::northAt(const Vec3d &world) const
{
    if (!isGlobe())
        return {0.0, 1.0, 0.0};
    const GeoPoint g = geodeticFromEcef(world);
    return northAt(g.lon, g.lat);
}

Vec3d GeoFrame::eastAt(const Vec3d &world) const
{
    if (!isGlobe())
        return {1.0, 0.0, 0.0};
    return eastAt(geodeticFromEcef(world).lon);
}

std::optional<Vec3d> GeoFrame::intersectSurface(const Vec3d &origin, const Vec3d &direction,
                                                double height) const
{
    if (!isGlobe()) {
        if (std::abs(direction.z) < 1.0e-15)
            return std::nullopt;
        const double t = (height - origin.z) / direction.z;
        if (t <= 0.0)
            return std::nullopt;
        return origin + direction * t;
    }
    // The ellipsoid raised by height, scaled to the unit sphere.
    const double ax = kSemiMajor + height;
    const double az = kSemiMinor + height;
    const Vec3d o{origin.x / ax, origin.y / ax, origin.z / az};
    const Vec3d d{direction.x / ax, direction.y / ax, direction.z / az};
    const double qa = d.dot(d);
    const double qb = 2.0 * o.dot(d);
    const double qc = o.dot(o) - 1.0;
    const double disc = qb * qb - 4.0 * qa * qc;
    if (disc < 0.0)
        return std::nullopt;
    const double root = std::sqrt(disc);
    // Stable form of the smaller root.
    const double q = -0.5 * (qb + (qb >= 0.0 ? root : -root));
    double t0 = q / qa;
    double t1 = q != 0.0 ? qc / q : t0;
    if (t0 > t1)
        std::swap(t0, t1);
    const double t = t0 > 0.0 ? t0 : t1;
    if (t <= 0.0)
        return std::nullopt;
    return origin + direction * t;
}

double GeoFrame::gridNorthHeading(const Vec3d &world) const
{
    if (!isGlobe())
        return 0.0;
    double x = 0.0;
    double y = 0.0;
    double h = 0.0;
    if (!worldToCanvas(world, x, y, h))
        return 0.0;
    // A step of about ten meters along the canvas's +Y.
    const double step = 10.0 / m_metersPerUnit;
    double lon1 = 0.0;
    double lat1 = 0.0;
    double lon2 = 0.0;
    double lat2 = 0.0;
    if (!canvasToGeodetic(x, y, lon1, lat1) || !canvasToGeodetic(x, y + step, lon2, lat2))
        return 0.0;
    const Vec3d d = ecefFromGeodetic(lon2, lat2) - ecefFromGeodetic(lon1, lat1);
    const double east = d.dot(eastAt(lon1));
    const double north = d.dot(northAt(lon1, lat1));
    return std::atan2(east, north) / kDegree;
}

} // namespace openswmmvis::scene
