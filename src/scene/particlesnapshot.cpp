/**
 * @file      particlesnapshot.cpp
 * @brief     Particle Tracer (3D): the trace layers' particles as markers placed for the view.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/particlesnapshot.h"

#include "layers/particletracelayer.h"
#include "layers/swmm2dresultslayer.h"
#include "render/markershape.h"
#include "render/sublayers/watersurfacesublayer.h"
#include "scene/geoframe.h"
#include "scene/heightfield.h"
#include "scene/meshsnapshot.h"

#include <QColor>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <unordered_map>

namespace openswmmvis::scene
{

namespace
{

std::atomic<quint64> g_revision{0};

/*! \brief Straight RGBA8, the color's alpha scaled by \p opacity. */
quint32 packWithOpacity(const QColor &color, double opacity)
{
    const QColor rgb = color.toRgb();
    const int alpha = int(std::lround(rgb.alpha() * std::clamp(opacity, 0.0, 1.0)));
    return quint32(rgb.red()) | (quint32(rgb.green()) << 8) | (quint32(rgb.blue()) << 16) |
           (quint32(alpha) << 24);
}

/*! \brief The side of an anchor cell in world units: GeoFrame::kAnchorSpan meters. */
double anchorSpan(const GeoFrame &frame)
{
    return frame.isGlobe() ? GeoFrame::kAnchorSpan
                           : GeoFrame::kAnchorSpan / std::max(frame.metersPerUnit(), 1e-12);
}

/*!
 * \brief The display triangle of \p results' cell \p c the point is in (the nearest when it
 *        lies just outside, as a particle on a cell edge may), with the point's barycentric
 *        weights; false without one.
 */
bool triangleOf(const SWMM2DResultsLayer &results, int c, const QPointF &p, int &best,
                std::array<double, 3> &weights)
{
    const std::vector<std::array<int, 3>> &triangles = results.triVertexIndices();
    const std::vector<int> &cellTris = results.cellTriRange();
    const QVector<QPointF> &vertices = results.m_sceneVerts;
    const int vertexCount =
        std::min(int(results.vertexBedElevations().size()), int(vertices.size()));
    best = -1;
    double inside = -std::numeric_limits<double>::infinity();
    if (c < 0 || std::size_t(c) + 1 >= cellTris.size())
        return false;
    for (int t = cellTris[std::size_t(c)]; t < cellTris[std::size_t(c) + 1]; ++t) {
        if (t < 0 || std::size_t(t) >= triangles.size())
            continue;
        const std::array<int, 3> &tri = triangles[std::size_t(t)];
        if (std::min({tri[0], tri[1], tri[2]}) < 0 ||
            std::max({tri[0], tri[1], tri[2]}) >= vertexCount)
            continue;
        const QPointF a = vertices[tri[0]];
        const QPointF b = vertices[tri[1]];
        const QPointF d = vertices[tri[2]];
        const double area = (b.x() - a.x()) * (d.y() - a.y()) - (d.x() - a.x()) * (b.y() - a.y());
        if (std::abs(area) < 1e-12)
            continue;
        const double l1 =
            ((p.x() - a.x()) * (d.y() - a.y()) - (d.x() - a.x()) * (p.y() - a.y())) / area;
        const double l2 =
            ((b.x() - a.x()) * (p.y() - a.y()) - (p.x() - a.x()) * (b.y() - a.y())) / area;
        const std::array<double, 3> l = {1.0 - l1 - l2, l1, l2};
        const double least = std::min({l[0], l[1], l[2]});
        if (least > inside) {
            inside = least;
            best = t;
            weights = l;
        }
    }
    return best >= 0 && inside > -1e-6;
}

} // namespace

std::shared_ptr<const ParticlesSnapshot>
buildParticlesSnapshot(const std::vector<const particles::ParticleTraceLayer *> &layers,
                       const GeoFrame &frame, const HeightField *relief,
                       const SWMM2DResultsLayer *waterOf, const WaterLevelsSnapshot *water)
{
    using particles::ParticleState;
    using particles::ParticleStyle;
    using particles::ParticleTraceLayer;
    auto out = std::make_shared<ParticlesSnapshot>();
    out->revision = ++g_revision;
    const double span = anchorSpan(frame);
    const double heightScale = relief ? relief->exaggeration() : 1.0;
    std::map<std::array<long long, 3>, std::size_t> chunkOf;
    for (const ParticleTraceLayer *layer : layers) {
        if (!layer || !layer->isVisible() || layer->opacity() <= 0.0)
            continue;
        const particles::ParticleSublayer *row = layer->particleSublayer();
        const ParticleStyle *style = layer->particleStyle();
        if (!row || !style || !row->isVisible() || row->opacity() <= 0.0)
            continue;
        const QVector<QPointF> &points = layer->scenePoints();
        const particles::ParticleFrameData &data = layer->frame();
        const SWMM2DResultsLayer *results = layer->followedResults();
        // On the water as it is drawn: the levels given are the followed results' own.
        const bool onWater = style->surface3D() == ParticleStyle::Surface3D::WaterSurface &&
                             water && results && results == waterOf;
        const OpenSWMM::Render::WaterSurfaceSublayer *waterRow =
            results ? results->waterSurfaceSublayer() : nullptr;
        const double minimumDepth =
            waterRow && waterRow->waterStyle() ? waterRow->waterStyle()->minimumDepth() : 0.0;
        const quint32 fill = packWithOpacity(style->color(), layer->opacity() * row->opacity());
        const float size = float(style->sizePx());
        const double lift = style->heightOffset3D() * heightScale;
        std::unordered_map<int, double> bases; // each vertex's displayed height, as needed
        const auto baseOf = [&](int v) {
            auto [found, fresh] = bases.try_emplace(v, std::numeric_limits<double>::quiet_NaN());
            if (fresh) {
                const double bed = results->vertexBedElevations()[std::size_t(v)];
                if (std::isfinite(bed))
                    found->second =
                        meshDisplayedHeight(results->m_sceneVerts[v], bed, frame, relief);
            }
            return found->second;
        };
        const auto heightAt = [&](int cell, const QPointF &p, double &height) {
            int t = -1;
            std::array<double, 3> l{};
            if (!results || (!triangleOf(*results, cell, p, t, l) &&
                             !triangleOf(*results, results->pickCellAt(p), p, t, l))) {
                // No bed under it: the terrain where there is one, else the datum.
                height = meshDisplayedHeight(p, 0.0, frame, relief);
                return std::isfinite(height);
            }
            const std::array<int, 3> &tri = results->triVertexIndices()[std::size_t(t)];
            double base = 0.0;
            double depth = 0.0;
            bool wet = onWater;
            for (int k = 0; k < 3; ++k) {
                const int v = tri[std::size_t(k)];
                base += l[std::size_t(k)] * baseOf(v);
                if (wet) {
                    const std::size_t texel = 4 * std::size_t(v);
                    wet = texel + 3 < water->texels.size() && water->texels[texel + 3] > 0.5f;
                    if (wet)
                        depth += l[std::size_t(k)] * double(water->texels[texel]);
                }
            }
            height = base + (wet && depth >= minimumDepth ? depth * heightScale : 0.0);
            // Never under the terrain: the draped mesh is the terrain at its vertices only.
            double lon = 0.0;
            double lat = 0.0;
            if (relief && relief->hasTerrain() && frame.isGlobe() &&
                frame.canvasToGeodetic(p.x(), -p.y(), lon, lat))
                height = std::max(height, relief->heightAt(lon, lat));
            return std::isfinite(height);
        };
        for (int i = 0; i < points.size(); ++i) {
            if (!style->showStranded() && i < int(data.state.size()) &&
                data.state[std::size_t(i)] != quint8(ParticleState::Active))
                continue;
            const QPointF &p = points[i];
            const int cell = i < int(data.cell.size()) ? data.cell[std::size_t(i)] : -1;
            double height = 0.0;
            Vec3d world;
            if (!heightAt(cell, p, height) || !std::isfinite(height + lift) ||
                !frame.canvasToWorld(p.x(), -p.y(), height + lift, world) ||
                !std::isfinite(world.x) || !std::isfinite(world.y) || !std::isfinite(world.z)) {
                ++out->unplaced;
                continue;
            }
            const std::array<long long, 3> key = {(long long)std::floor(world.x / span),
                                                  (long long)std::floor(world.y / span),
                                                  (long long)std::floor(world.z / span)};
            auto found = chunkOf.find(key);
            if (found == chunkOf.end()) {
                ParticleChunk chunk;
                chunk.anchor = Vec3d((double(key[0]) + 0.5) * span, (double(key[1]) + 0.5) * span,
                                     (double(key[2]) + 0.5) * span);
                out->chunks.push_back(std::move(chunk));
                found = chunkOf.emplace(key, out->chunks.size() - 1).first;
            }
            ParticleChunk &chunk = out->chunks[found->second];
            NetworkMarker marker;
            marker.position[0] = float(world.x - chunk.anchor.x);
            marker.position[1] = float(world.y - chunk.anchor.y);
            marker.position[2] = float(world.z - chunk.anchor.z);
            marker.fill = fill;
            marker.outline = 0;
            marker.size = size;
            marker.outlineWidth = 0.0f;
            marker.shape = float(int(OpenSWMM::Render::MarkerShape::Circle));
            chunk.markers.push_back(marker);
            ++out->count;
        }
    }
    return out;
}

} // namespace openswmmvis::scene
