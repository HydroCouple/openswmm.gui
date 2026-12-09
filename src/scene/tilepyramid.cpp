/**
 * @file      tilepyramid.cpp
 * @brief     The globe's Web Mercator tile quadtree and the choice of tiles a view draws.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/tilepyramid.h"

#include "scene/geoframe.h"

#include <algorithm>
#include <cmath>
#include <queue>
#include <tuple>

namespace openswmmvis::scene
{

namespace
{

constexpr double kFacingFloor = 0.5; ///< Least facing counted in a tile's screen extent.

/*! \brief Wraps a longitude into [-180, 180). */
double wrapLongitude(double lon)
{
    double l = std::fmod(lon + 180.0, 360.0);
    if (l < 0.0)
        l += 360.0;
    return l - 180.0;
}

/*! \brief Unit vector of a geodetic direction, for angles between points on the globe. */
Vec3d unitAt(double lon, double lat)
{
    return GeoFrame::normalAt(lon, lat);
}

/*! \brief Angle in radians between two unit vectors. */
double angleBetween(const Vec3d &a, const Vec3d &b)
{
    return std::atan2(a.cross(b).length(), a.dot(b));
}

/*!
 * \brief A sphere that holds a tile's patch of the ellipsoid, and its longest edge.
 */
struct TileHull {
    Vec3d center;
    double radius = 0.0;
    double edge = 0.0; ///< Longest edge chord, meters.
};

TileHull hullOf(const TileBounds &b)
{
    constexpr int n = 5;
    Vec3d points[n][n];
    Vec3d sum;
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) {
            const double lon = b.west + (b.east - b.west) * i / (n - 1);
            const double lat = b.south + (b.north - b.south) * j / (n - 1);
            points[i][j] = GeoFrame::ecefFromGeodetic(lon, lat);
            sum += points[i][j];
        }
    TileHull hull;
    hull.center = sum / double(n * n);
    double cellDiagonal = 0.0;
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) {
            hull.radius = std::max(hull.radius, (points[i][j] - hull.center).length());
            if (i + 1 < n && j + 1 < n)
                cellDiagonal =
                    std::max(cellDiagonal, (points[i + 1][j + 1] - points[i][j]).length());
        }
    // Every point of a cell lies within half its diagonal of a corner, plus the surface's bulge
    // over that span.
    const double sagitta = cellDiagonal * cellDiagonal / (8.0 * GeoFrame::kSemiMinor);
    hull.radius += 0.5 * cellDiagonal + sagitta;
    hull.edge = std::max({(points[n - 1][0] - points[0][0]).length(),
                          (points[n - 1][n - 1] - points[0][n - 1]).length(),
                          (points[0][n - 1] - points[0][0]).length()});
    return hull;
}

/*!
 * \brief True when no part of the tile can be seen over the horizon from an eye above \p sub.
 * \param sub            Unit direction of the eye's sub-point.
 * \param subLon,subLat  The sub-point, degrees.
 * \param horizonAngle   Angle from the sub-point to the horizon, radians, already conservative.
 */
bool beyondHorizon(const TileBounds &b, const Vec3d &sub, double subLon, double subLat,
                   double horizonAngle)
{
    if (subLat >= b.south && subLat <= b.north && subLon >= b.west && subLon <= b.east)
        return false;
    // The tile's nearest point lies on its edge: sample each edge, and allow half a sample step.
    constexpr int m = 9;
    double nearest = kPi;
    double step = 0.0;
    auto visit = [&](double lon0, double lat0, double lon1, double lat1) {
        Vec3d previous;
        for (int k = 0; k < m; ++k) {
            const double t = double(k) / (m - 1);
            const Vec3d u = unitAt(lon0 + (lon1 - lon0) * t, lat0 + (lat1 - lat0) * t);
            nearest = std::min(nearest, angleBetween(sub, u));
            if (k > 0)
                step = std::max(step, angleBetween(previous, u));
            previous = u;
        }
    };
    visit(b.west, b.south, b.east, b.south);
    visit(b.west, b.north, b.east, b.north);
    visit(b.west, b.south, b.west, b.north);
    visit(b.east, b.south, b.east, b.north);
    // Geodetic and geocentric latitudes differ by up to 0.19 degrees.
    constexpr double latitudeMargin = 0.25 * kDegree;
    return nearest - 0.5 * step - latitudeMargin > horizonAngle;
}

/*! \brief True when the sphere lies wholly outside the view. */
bool outsideFrustum(const CameraView &view, const Vec3d &center, double radius)
{
    const Vec3d d = center - view.eye;
    const double depth = d.dot(view.forward);
    if (depth < -radius)
        return true;
    const Vec3d right = view.right();
    if (view.orthographic) {
        const double halfH = view.halfHeight;
        const double halfW = halfH * view.aspect();
        const double x = d.dot(right);
        const double y = d.dot(view.up);
        return std::abs(x) > halfW + radius || std::abs(y) > halfH + radius;
    }
    const double tanY = std::tan(0.5 * view.fieldOfView * kDegree);
    const double tanX = tanY * view.aspect();
    // Inward normals of the four side planes, all through the eye.
    const Vec3d planes[4] = {
        (right + view.forward * tanX).normalized(), (view.forward * tanX - right).normalized(),
        (view.up + view.forward * tanY).normalized(), (view.forward * tanY - view.up).normalized()};
    for (const Vec3d &n : planes)
        if (d.dot(n) < -radius)
            return true;
    return false;
}

} // namespace

TileId TilePyramid::tileAt(double lon, double lat, int z)
{
    const int n = tilesAcross(z);
    const double l = wrapLongitude(lon);
    const double phi = std::clamp(lat, -kMaxLatitude, kMaxLatitude) * kDegree;
    TileId t;
    t.z = z;
    t.x = std::clamp(int(std::floor((l + 180.0) / 360.0 * n)), 0, n - 1);
    const double my = (1.0 - std::asinh(std::tan(phi)) / kPi) * 0.5;
    t.y = std::clamp(int(std::floor(my * n)), 0, n - 1);
    return t;
}

double TilePyramid::longitudeOf(int x, int z)
{
    return double(x) / tilesAcross(z) * 360.0 - 180.0;
}

double TilePyramid::latitudeOf(int y, int z)
{
    const double my = kPi * (1.0 - 2.0 * double(y) / tilesAcross(z));
    return std::atan(std::sinh(my)) / kDegree;
}

TileBounds TilePyramid::bounds(const TileId &tile)
{
    return {longitudeOf(tile.x, tile.z), latitudeOf(tile.y + 1, tile.z),
            longitudeOf(tile.x + 1, tile.z), latitudeOf(tile.y, tile.z)};
}

TileId TilePyramid::parent(const TileId &tile)
{
    if (tile.z == 0)
        return tile;
    return {tile.z - 1, tile.x / 2, tile.y / 2};
}

std::array<TileId, 4> TilePyramid::children(const TileId &tile)
{
    const int z = tile.z + 1;
    const int x = tile.x * 2;
    const int y = tile.y * 2;
    return {TileId{z, x, y}, TileId{z, x + 1, y}, TileId{z, x, y + 1}, TileId{z, x + 1, y + 1}};
}

TilePyramid::Selection TilePyramid::select(const CameraView &view, double maxEdgePixels,
                                           int maxZoom, int maxTiles, double maxHeight)
{
    Selection out;
    double subLon = 0.0;
    double subLat = 0.0;
    double horizonAngle = 0.0;
    if (view.orthographic) {
        // Parallel rays see the hemisphere that faces them, centered where the surface faces the
        // view straight on.
        const Vec3d d = (-view.forward).normalized();
        subLon = std::atan2(d.y, d.x) / kDegree;
        subLat = std::asin(std::clamp(d.z, -1.0, 1.0)) / kDegree;
        horizonAngle = 0.5 * kPi;
    } else {
        // The horizon seen from the eye's height, widened by taking the minor axis over the major one.
        const GeoPoint sub = GeoFrame::geodeticFromEcef(view.eye);
        subLon = wrapLongitude(sub.lon);
        subLat = sub.lat;
        const double height = std::max(0.0, sub.height);
        horizonAngle = std::acos(GeoFrame::kSemiMinor / (GeoFrame::kSemiMajor + height));
    }
    // P4.1: a terrain raised up to maxHeight shows over the ellipsoid's horizon by the horizon
    // angle of that height, and stands into the view above the footprint the hulls are made of.
    const double raise = std::max(0.0, maxHeight);
    horizonAngle += std::acos(GeoFrame::kSemiMajor / (GeoFrame::kSemiMajor + raise));
    const Vec3d subUnit = unitAt(subLon, subLat);

    // Refinement is most magnified first: a max-heap on the screen edge over maxEdgePixels. When
    // the budget binds, the tiles left coarse are the least magnified ones, toward the horizon,
    // and the near field keeps its levels (2026-12-07, the owner's blurry tilted views: level by
    // level, the budget had left tiles near the eye thousands of times magnified).
    struct Candidate {
        TileId tile;
        double magnification = 0.0;
        bool operator<(const Candidate &o) const
        {
            if (magnification != o.magnification)
                return magnification < o.magnification;
            // Ties break on the id, so every standard library pops the same tile.
            return std::tie(o.tile.z, o.tile.x, o.tile.y) < std::tie(tile.z, tile.x, tile.y);
        }
    };
    std::priority_queue<Candidate> queue;
    // Culls a tile (counted) or queues it with its magnification.
    const auto consider = [&](const TileId &tile) {
        ++out.visited;
        const TileBounds b = bounds(tile);
        if (beyondHorizon(b, subUnit, subLon, subLat, horizonAngle)) {
            ++out.culledHorizon;
            return;
        }
        const TileHull hull = hullOf(b);
        if (outsideFrustum(view, hull.center, hull.radius + raise)) {
            ++out.culledFrustum;
            return;
        }
        const Vec3d toTile = hull.center - view.eye;
        const double reach = toTile.length();
        const double distance = std::max(view.nearPlane, reach - hull.radius);
        // A tile seen at an angle is foreshortened across the view: count the geometric mean of
        // its two screen extents, floored at 1/2 so the magnification along the unforeshortened
        // extent stays within sqrt(2) (2026-12-07; the sampler has no anisotropy). Horizon tiles
        // are far, so the distance keeps them coarse.
        const Vec3d normal = GeoFrame::normalAt(0.5 * (b.west + b.east), 0.5 * (b.south + b.north));
        const double facing = view.orthographic
                                  ? std::abs(view.forward.dot(normal))
                                  : (reach > 0.0 ? std::abs(toTile.dot(normal)) / reach : 1.0);
        const double edgePixels =
            hull.edge * view.pixelsPerUnitAt(distance) * std::sqrt(std::max(facing, kFacingFloor));
        queue.push({tile, edgePixels / maxEdgePixels});
    };
    for (const TileId &root : children(TileId{}))
        consider(root);
    const int deepest = std::clamp(maxZoom, 1, kMaxZoom);
    while (!queue.empty()) {
        const Candidate c = queue.top();
        queue.pop();
        if (c.tile.z >= deepest || c.magnification <= 1.0) {
            out.tiles.push_back(c.tile);
            continue;
        }
        const int pending = int(out.tiles.size() + queue.size()) + 1;
        if (pending + 3 > maxTiles) {
            // Every split left would trip the budget too: the rest is drawn as it is.
            out.budgetReached = true;
            out.worstLeft = std::max(out.worstLeft, c.magnification);
            out.tiles.push_back(c.tile);
            continue;
        }
        out.bestSplit =
            out.bestSplit > 0.0 ? std::min(out.bestSplit, c.magnification) : c.magnification;
        for (const TileId &child : children(c.tile))
            consider(child);
    }
    // Coarse to fine: the renderer asks for and uploads images in this order.
    std::stable_sort(out.tiles.begin(), out.tiles.end(),
                     [](const TileId &a, const TileId &b) { return a.z < b.z; });
    return out;
}

} // namespace openswmmvis::scene
