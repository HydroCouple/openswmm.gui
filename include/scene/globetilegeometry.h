/**
 * @file      globetilegeometry.h
 * @brief     Where the globe's shared tile grid lands on the ellipsoid, as the tile shader places it.
 * @details   Plan section 4.5: every tile draws one shared 65 x 65 grid and the vertex shader places
 *            its vertices from the tile's anchor. A float cannot hold an Earth-centered coordinate to
 *            better than about half a meter, so the shader never forms one: it computes each vertex's
 *            offset from the anchor, in a frame turned to the anchor's meridian, from small angles
 *            only, with every difference of large numbers rewritten as a product of small ones:
 *            - latitude from Mercator y by the Gudermannian difference
 *              tan(dphi / 2) = sinh(dy / 2) / cosh(y0 + dy / 2);
 *            - sin and cos of the latitude, and the prime vertical radius N, as differences from
 *              the anchor's values (half-angle forms);
 *            - the horizontal radius times (cos dlon - 1) as -2 R sin^2(dlon / 2).
 *            Small arguments use short series, so a fast-math sin on the GPU cannot cost precision.
 *            The anchor and the turn to its meridian go into the tile's matrix, composed in double.
 *
 *            tileVertex() is that computation in C++ over float (as the GPU runs it) or double;
 *            src/scene/shaders/globe_tile.vert is its transcription, and test_globe_renderer checks
 *            the float result against the closed-form position in double.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_GLOBETILEGEOMETRY_H
#define OPENSWMMVIS_SCENE_GLOBETILEGEOMETRY_H

#include "scene/geoframe.h"
#include "scene/scenemath.h"
#include "scene/tilepyramid.h"

#include <array>
#include <cmath>

namespace openswmmvis::scene
{

/*!
 * \struct TileShape
 * \brief The values the tile shader places a tile's grid with; computed in double, sent as float.
 */
struct TileShape {
    Vec3d anchor;            ///< Earth-centered position of the tile's center (on the ellipsoid).
    double lon0 = 0.0;       ///< Longitude of the center, radians.
    double lat0 = 0.0;       ///< Latitude of the center, radians.
    double spanLon = 0.0;    ///< Width in longitude, radians.
    double spanY = 0.0;      ///< Height in Mercator y, radians.
    double coshY0 = 1.0;     ///< cosh of the center's Mercator y.
    double sinhY0 = 0.0;     ///< sinh of the center's Mercator y.
    double sinLat0 = 0.0;    ///< sin of the center's latitude.
    double cosLat0 = 1.0;    ///< cos of the center's latitude.
    double n0 = 0.0;         ///< Prime vertical radius at the center, meters.
    double s0 = 1.0;         ///< sqrt(1 - e^2 sin^2 lat0).
    double edgeMeters = 0.0; ///< North-south extent along the surface, meters (skirt depth scale).

    /*! \brief The tile's frame (shader coordinates) to the world: the anchor, turned to its meridian. */
    [[nodiscard]] Mat4d frame() const
    {
        Mat4d r = Mat4d::translation(anchor);
        const double c = std::cos(lon0);
        const double s = std::sin(lon0);
        r.m[0][0] = c;
        r.m[0][1] = -s;
        r.m[1][0] = s;
        r.m[1][1] = c;
        return r;
    }
};

/*! \brief The shape of a Web Mercator tile. */
inline TileShape tileShape(const TileId &tile)
{
    const double n = double(TilePyramid::tilesAcross(tile.z));
    TileShape t;
    t.spanLon = 2.0 * kPi / n;
    t.spanY = 2.0 * kPi / n;
    t.lon0 = -kPi + (double(tile.x) + 0.5) * t.spanLon;
    const double y0 = kPi * (1.0 - 2.0 * (double(tile.y) + 0.5) / n);
    t.coshY0 = std::cosh(y0);
    t.sinhY0 = std::sinh(y0);
    t.lat0 = std::atan(t.sinhY0);
    t.sinLat0 = std::tanh(y0);
    t.cosLat0 = 1.0 / t.coshY0;
    t.s0 = std::sqrt(1.0 - GeoFrame::kEccentricity2 * t.sinLat0 * t.sinLat0);
    t.n0 = GeoFrame::kSemiMajor / t.s0;
    t.anchor = GeoFrame::ecefFromGeodetic(t.lon0 / kDegree, t.lat0 / kDegree);
    const TileBounds b = TilePyramid::bounds(tile);
    t.edgeMeters = (b.north - b.south) * kDegree * GeoFrame::kSemiMajor;
    return t;
}

namespace tilegeometry
{
/*! \brief sin, exact in relative terms for small arguments. */
template <typename T> T sinSmall(T x)
{
    const T x2 = x * x;
    return std::abs(x) < T(0.05) ? x * (T(1) - x2 / T(6) * (T(1) - x2 / T(20))) : std::sin(x);
}
/*! \brief sinh, exact in relative terms for small arguments. */
template <typename T> T sinhSmall(T x)
{
    const T x2 = x * x;
    return std::abs(x) < T(0.05) ? x * (T(1) + x2 / T(6) * (T(1) + x2 / T(20))) : std::sinh(x);
}
/*! \brief atan, exact in relative terms for small arguments. */
template <typename T> T atanSmall(T t)
{
    const T t2 = t * t;
    return std::abs(t) < T(0.05) ? t * (T(1) - t2 * (T(1) / T(3) - t2 * (T(1) / T(5) - t2 / T(7))))
                                 : std::atan(t);
}
} // namespace tilegeometry

/*!
 * \brief A grid vertex's position in the tile's frame, as the tile shader computes it.
 * \param shape  The tile.
 * \param u      0 at the west edge, 1 at the east.
 * \param v      0 at the north edge, 1 at the south (image rows).
 * \param height Meters above the ellipsoid.
 * \param normal Receives the unit ellipsoid normal, in the tile's frame.
 * \return The offset from the anchor, in the tile's frame (x out from the axis, y east, z north).
 */
template <typename T>
std::array<T, 3> tileVertex(const TileShape &shape, T u, T v, T height, std::array<T, 3> &normal)
{
    using namespace tilegeometry;
    const T a = T(GeoFrame::kSemiMajor);
    const T e2 = T(GeoFrame::kEccentricity2);
    const T sinP0 = T(shape.sinLat0);
    const T cosP0 = T(shape.cosLat0);
    const T n0 = T(shape.n0);
    const T s0 = T(shape.s0);

    const T dLon = (u - T(0.5)) * T(shape.spanLon);
    const T dY = (T(0.5) - v) * T(shape.spanY);
    const T sh = sinhSmall(T(0.5) * dY);
    const T ch = std::sqrt(T(1) + sh * sh);
    const T dPhi = T(2) * atanSmall(sh / (T(shape.coshY0) * ch + T(shape.sinhY0) * sh));
    const T sHalf = sinSmall(T(0.5) * dPhi);
    const T sD = sinSmall(dPhi);
    const T dsin = cosP0 * sD - T(2) * sinP0 * sHalf * sHalf;
    const T dcos = -sinP0 * sD - T(2) * cosP0 * sHalf * sHalf;
    const T sinP = sinP0 + dsin;
    const T cosP = cosP0 + dcos;
    const T s = std::sqrt(T(1) - e2 * sinP * sinP);
    const T n = a / s;
    const T dN = a * e2 * dsin * (sinP + sinP0) / (s * s0 * (s0 + s));
    const T dR = n * dcos + dN * cosP0;
    const T dZ = (T(1) - e2) * (n * dsin + dN * sinP0);
    const T r = n0 * cosP0 + dR;
    const T sL = sinSmall(T(0.5) * dLon);
    const T sinL = sinSmall(dLon);
    const T cosL = T(1) - T(2) * sL * sL;
    normal = {cosP * cosL, cosP * sinL, sinP};
    return {-T(2) * r * sL * sL + dR + normal[0] * height, r * sinL + normal[1] * height,
            dZ + normal[2] * height};
}

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_GLOBETILEGEOMETRY_H
