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
#include <QLineF>
#include <QPolygonF>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>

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
    // The chunk of the anchor cell \p world lies in; valid until the next call.
    const auto chunkAt = [&](const Vec3d &world) -> ParticleChunk & {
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
        return out->chunks[found->second];
    };
    for (const ParticleTraceLayer *layer : layers) {
        if (!layer || !layer->isVisible() || layer->opacity() <= 0.0)
            continue;
        const particles::ParticleSublayer *row = layer->particleSublayer();
        const particles::ReleaseSublayer *releaseRow = layer->releaseSublayer();
        const ParticleStyle *style = layer->particleStyle();
        const bool showParticles = row && style && row->isVisible() && row->opacity() > 0.0;
        const bool showRelease =
            releaseRow && style && releaseRow->isVisible() && releaseRow->opacity() > 0.0;
        if (!showParticles && !showRelease)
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
            double bed = 0.0;
            double depth = 0.0;
            bool wet = onWater;
            for (int k = 0; k < 3; ++k) {
                const int v = tri[std::size_t(k)];
                bed += l[std::size_t(k)] * results->vertexBedElevations()[std::size_t(v)];
                if (wet) {
                    const std::size_t texel = 4 * std::size_t(v);
                    wet = texel + 3 < water->texels.size() && water->texels[texel + 3] > 0.5f;
                    if (wet)
                        depth += l[std::size_t(k)] * double(water->texels[texel]);
                }
            }
            // Owner 2026-12-09: the water stands at its true level, the bed plus the depth as
            // displayed, whatever the mesh placement; the particles on it too. Off the water, on
            // the mesh as drawn: the ground under the particle while the mesh lies on it, else
            // the bed. The water's streaks follow the same rule.
            height = wet && depth >= minimumDepth
                         ? (relief ? relief->relief(bed + depth) : bed + depth)
                         : meshDisplayedHeight(p, bed, frame, relief);
            return std::isfinite(height);
        };
        for (int i = 0; showParticles && i < points.size(); ++i) {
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
            ParticleChunk &chunk = chunkAt(world);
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
        if (!showRelease)
            continue;

        // The release geometry, as the map draws it (ParticleTraceLayer::paintRelease): dark
        // lines over a light casing, the points as rings; placed as the particles are.
        const double alpha = layer->opacity() * releaseRow->opacity();
        const quint32 ink = packWithOpacity(QColor(0x1b, 0x1f, 0x2a), 0.9 * alpha);
        const quint32 casing = packWithOpacity(QColor(Qt::white), 0.75 * alpha);
        const auto place = [&](const QPointF &p, Vec3d &world) {
            double height = 0.0;
            return heightAt(-1, p, height) && std::isfinite(height + lift) &&
                   frame.canvasToWorld(p.x(), -p.y(), height + lift, world) &&
                   std::isfinite(world.x) && std::isfinite(world.y) && std::isfinite(world.z);
        };
        for (const QPointF &p : layer->releasePoints()) {
            Vec3d world;
            if (!place(p, world))
                continue;
            ParticleChunk &chunk = chunkAt(world);
            NetworkMarker ring;
            ring.position[0] = float(world.x - chunk.anchor.x);
            ring.position[1] = float(world.y - chunk.anchor.y);
            ring.position[2] = float(world.z - chunk.anchor.z);
            ring.fill = casing;
            ring.outline = ink;
            ring.size = 11.0f;
            ring.outlineWidth = 2.5f;
            ring.shape = float(int(OpenSWMM::Render::MarkerShape::Circle));
            chunk.releasePoints.push_back(ring);
            ++out->releasePoints;
        }
        // Pieces about a cell's side long, so a line follows the water or the mesh under it.
        double step = 0.0;
        if (results && results->cellCount() > 0) {
            const QRectF box = results->m_sceneBBox;
            step = std::sqrt(std::abs(box.width() * box.height()) / results->cellCount());
        }
        const auto addPolyline = [&](const QPolygonF &line) {
            for (int k = 0; k + 1 < line.size(); ++k) {
                const QPointF a = line[k];
                const QPointF b = line[k + 1];
                const double length = QLineF(a, b).length();
                const int pieces =
                    step > 0.0 ? std::clamp(int(std::ceil(length / step)), 1, 256) : 1;
                Vec3d from;
                bool hasFrom = place(a, from);
                for (int j = 1; j <= pieces; ++j) {
                    Vec3d to;
                    const bool hasTo = place(a + (b - a) * (double(j) / pieces), to);
                    if (hasFrom && hasTo) {
                        ParticleChunk &chunk = chunkAt(from);
                        MeshStreakPiece piece;
                        piece.a[0] = float(from.x - chunk.anchor.x);
                        piece.a[1] = float(from.y - chunk.anchor.y);
                        piece.a[2] = float(from.z - chunk.anchor.z);
                        piece.b[0] = float(to.x - chunk.anchor.x);
                        piece.b[1] = float(to.y - chunk.anchor.y);
                        piece.b[2] = float(to.z - chunk.anchor.z);
                        piece.colorA = piece.colorB = casing;
                        piece.widthA = piece.widthB = 4.5f;
                        chunk.releaseCasing.push_back(piece);
                        piece.colorA = piece.colorB = ink;
                        piece.widthA = piece.widthB = 2.0f;
                        chunk.releaseLines.push_back(piece);
                        ++out->releasePieces;
                    }
                    from = to;
                    hasFrom = hasTo;
                }
            }
        };
        for (const QPolygonF &line : layer->releaseLines().toSubpathPolygons())
            addPolyline(line);
        for (QPolygonF ring : layer->releaseAreas().toSubpathPolygons()) {
            if (!ring.isEmpty() && ring.first() != ring.last())
                ring.append(ring.first());
            addPolyline(ring);
        }
    }
    return out;
}

} // namespace openswmmvis::scene
