/**
 * @file      heightfield.cpp
 * @brief     3D globe viewer P3: the displayed terrain surface, read on the GUI thread.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/heightfield.h"

#include "scene/globerenderer.h"
#include "scene/tilepyramid.h"

#include <algorithm>
#include <cmath>

namespace openswmmvis::scene
{

namespace
{

/*! \brief Mercator y of a latitude in degrees. */
double mercatorY(double latDeg)
{
    return std::asinh(std::tan(latDeg * kDegree));
}

} // namespace

void HeightField::setRelief(double exaggeration, double baseHeight)
{
    m_exaggeration = exaggeration;
    m_baseHeight = baseHeight;
}

HeightField HeightField::forWorker() const
{
    HeightField copy;
    copy.m_exaggeration = m_exaggeration;
    copy.m_baseHeight = m_baseHeight;
    copy.m_meshPlacement = m_meshPlacement;
    if (meshOnGround() && hasTerrain())
        copy.m_provider = m_provider;
    return copy;
}

bool HeightField::hasTerrain() const
{
    return m_provider && m_provider->maxDataZoom() >= 0;
}

HeightField::SurfaceKind HeightField::kind() const
{
    if (hasTerrain())
        return SurfaceKind::Terrain;
    if (m_meshBed && m_meshBed->minBed() <= m_meshBed->maxBed())
        return SurfaceKind::Mesh;
    return SurfaceKind::Reference;
}

double HeightField::heightAt(double lonDeg, double latDeg) const
{
    return groundAt(lonDeg, latDeg).value_or(m_baseHeight);
}

std::optional<double> HeightField::groundAt(double lonDeg, double latDeg) const
{
    switch (kind()) {
    case SurfaceKind::Reference:
        return std::nullopt;
    case SurfaceKind::Mesh: {
        const std::optional<double> bed = m_meshBed->bedAt(lonDeg, latDeg);
        return bed ? std::optional<double>(relief(*bed)) : std::nullopt;
    }
    case SurfaceKind::Terrain:
        break;
    }
    const double y = mercatorY(std::clamp(latDeg, -89.9, 89.9));
    for (int z = std::min(m_provider->maxDataZoom(), TilePyramid::kMaxZoom); z >= 0; --z) {
        const TileId id = TilePyramid::tileAt(lonDeg, latDeg, z);
        const std::shared_ptr<const HeightTile> tile = m_provider->heightTile(id, false);
        if (!tile)
            continue;
        if (!tile->anyValid)
            return std::nullopt;
        // Bilinear between the texels, u east and v south as the vertex shader places them.
        const TileBounds b = TilePyramid::bounds(id);
        const double yNorth = mercatorY(b.north);
        const double ySouth = mercatorY(b.south);
        constexpr double n = HeightTile::kSize - 1;
        const double u = std::clamp((lonDeg - b.west) / (b.east - b.west) * n, 0.0, n);
        const double v = std::clamp((yNorth - y) / (yNorth - ySouth) * n, 0.0, n);
        const int i0 = std::min(int(std::floor(u)), HeightTile::kSize - 2);
        const int j0 = std::min(int(std::floor(v)), HeightTile::kSize - 2);
        const double fu = u - i0;
        const double fv = v - j0;
        auto lerp = [&](auto value) {
            const double top = value(i0, j0) * (1.0 - fu) + value(i0 + 1, j0) * fu;
            const double bottom = value(i0, j0 + 1) * (1.0 - fu) + value(i0 + 1, j0 + 1) * fu;
            return top * (1.0 - fv) + bottom * fv;
        };
        const double h = lerp([&](int i, int j) { return double(tile->height(i, j)); });
        const double w = lerp([&](int i, int j) { return double(tile->weight(i, j)); });
        // Feathered to the base, as globe_tile.vert places the tiles.
        return m_baseHeight + w * (h - m_baseHeight) * m_exaggeration;
    }
    return std::nullopt;
}

double HeightField::maxHeight() const
{
    switch (kind()) {
    case SurfaceKind::Reference:
        return m_baseHeight;
    case SurfaceKind::Mesh:
        return std::max(m_baseHeight, relief(m_meshBed->maxBed()));
    case SurfaceKind::Terrain:
        break;
    }
    return std::max(m_baseHeight, relief(m_provider->maxCachedHeight()));
}

double HeightField::cellMeters(double latDeg) const
{
    if (kind() == SurfaceKind::Mesh)
        return std::max(m_meshBed->cellMeters(), 0.5);
    const int z = hasTerrain() ? std::min(m_provider->maxDataZoom(), TilePyramid::kMaxZoom) : 0;
    return 2.0 * kPi * GeoFrame::kSemiMajor * std::cos(std::clamp(latDeg, -89.9, 89.9) * kDegree) /
           double(TilePyramid::tilesAcross(z)) / double(HeightTile::kSize - 1);
}

std::optional<Vec3d> HeightField::hit(const GeoFrame &frame, const Vec3d &origin,
                                      const Vec3d &direction, double above) const
{
    if (!frame.isGlobe())
        return frame.intersectSurface(origin, direction, above);
    if (kind() == SurfaceKind::Reference)
        return frame.intersectSurface(origin, direction, m_baseHeight + above);
    const double top = maxHeight() + above;
    // Start where the ray enters the shell under the highest point, or at the eye inside it.
    Vec3d p;
    if (GeoFrame::geodeticFromEcef(origin).height < top) {
        p = origin;
    } else if (const std::optional<Vec3d> entry = frame.intersectSurface(origin, direction, top)) {
        p = *entry;
    } else {
        return std::nullopt;
    }
    struct Sample {
        double height = 0.0; ///< Over the ellipsoid.
        double gap = 0.0;    ///< Over the surface; <= 0 on or under it.
        double lat = 0.0;
    };
    auto sample = [&](const Vec3d &q) {
        const GeoPoint g = GeoFrame::geodeticFromEcef(q);
        return Sample{g.height, g.height - (heightAt(g.lon, g.lat) + above), g.lat};
    };
    Sample s = sample(p);
    if (s.gap <= 0.0)
        return p; // The shell's top is the surface here.
    const double step = std::max(cellMeters(s.lat), 0.5);
    Vec3d previous = p;
    double previousHeight = s.height;
    for (int n = 0; n < kMaxSteps; ++n) {
        p = previous + direction * step;
        s = sample(p);
        if (s.gap <= 0.0) {
            // Crossed between previous (above) and p (on or under): bisect.
            Vec3d lo = previous;
            Vec3d hi = p;
            for (int k = 0; k < 64 && (hi - lo).length() > kBisectMeters; ++k) {
                const Vec3d mid = (lo + hi) * 0.5;
                if (sample(mid).gap > 0.0)
                    lo = mid;
                else
                    hi = mid;
            }
            return hi;
        }
        if (s.height > top && s.height > previousHeight)
            return std::nullopt; // Out of the shell past the limb.
        previous = p;
        previousHeight = s.height;
    }
    return std::nullopt;
}

} // namespace openswmmvis::scene
