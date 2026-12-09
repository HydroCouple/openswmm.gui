/**
 * @file      extrusionsnapshot.cpp
 * @brief     The subcatchments' prisms for the 3D view: geometry, lifts and colors, picking.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/extrusionsnapshot.h"

#include "core/preferencesmanager.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "render/sizechannel.h"
#include "render/subcatchmentgeometry.h"
#include "render/sublayers/feature/featuresublayer.h"
#include "scene/geoframe.h"
#include "scene/heightfield.h"
#include "scene/scenecameramodel.h"

#include <openswmm/engine/openswmm_output.h>
#include <openswmm/engine/openswmm_subcatchments.h>

#include <QBrush>
#include <QDebug>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>

namespace openswmmvis::scene
{

namespace
{

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

std::atomic<quint64> g_revision{0};

quint64 nextRevision()
{
    return ++g_revision;
}

/*! \brief Straight RGBA8, red in the lowest byte, with the alpha scaled by \p alphaScale. */
quint32 packColor(const QColor &color, double alphaScale)
{
    if (!color.isValid())
        return 0;
    const QColor rgb = color.toRgb();
    const int alpha = std::clamp(int(std::lround(rgb.alpha() * alphaScale)), 0, 255);
    return quint32(rgb.red()) | (quint32(rgb.green()) << 8) | (quint32(rgb.blue()) << 16) |
           (quint32(alpha) << 24);
}

/*! \brief The engine getter of an attribute key; an unknown key reads the area. */
using Getter = int (*)(SWMM_Engine, int, double *);
Getter getterOf(const QString &key)
{
    static const std::pair<const char *, Getter> kGetters[] = {
        {"area", swmm_subcatch_get_area},          {"width", swmm_subcatch_get_width},
        {"slope", swmm_subcatch_get_slope},        {"impervPct", swmm_subcatch_get_imperv_pct},
        {"nImperv", swmm_subcatch_get_n_imperv},   {"nPerv", swmm_subcatch_get_n_perv},
        {"dsImperv", swmm_subcatch_get_ds_imperv}, {"dsPerv", swmm_subcatch_get_ds_perv},
    };
    for (const auto &[name, getter] : kGetters)
        if (key == QLatin1String(name))
            return getter;
    return swmm_subcatch_get_area;
}

/*! \brief The canvas position of a scene-cache point (the cache stores y flipped). */
QPointF canvasOf(const QPointF &scene)
{
    return {scene.x(), -scene.y()};
}

void put(float (&dst)[3], const Vec3d &v)
{
    dst[0] = float(v.x);
    dst[1] = float(v.y);
    dst[2] = float(v.z);
}

/*! \brief Moller-Trumbore: the ray's distance to triangle (a, b, c), or NaN. */
double rayTriangle(const Vec3d &origin, const Vec3d &dir, const Vec3d &a, const Vec3d &b,
                   const Vec3d &c)
{
    const Vec3d ab = b - a;
    const Vec3d ac = c - a;
    const Vec3d p = dir.cross(ac);
    const double det = ab.dot(p);
    if (std::abs(det) < 1e-18)
        return kNaN;
    const double inv = 1.0 / det;
    const Vec3d s = origin - a;
    const double u = s.dot(p) * inv;
    if (u < 0.0 || u > 1.0)
        return kNaN;
    const Vec3d q = s.cross(ab);
    const double v = dir.dot(q) * inv;
    if (v < 0.0 || u + v > 1.0)
        return kNaN;
    return ac.dot(q) * inv;
}

} // namespace

/*!
 * \struct ExtrusionLayerAccess
 * \brief The builders' reads of SWMMModelLayer's private scene cache.
 */
struct ExtrusionLayerAccess {
    static std::shared_ptr<const ExtrusionSnapshot>
    build(const SWMMModelLayer &layer, const GeoFrame &frame, const HeightField *heights);
    static std::shared_ptr<const ExtrusionValuesSnapshot>
    values(const SWMMModelLayer &layer, SWMMResultsLayer *results,
           const ExtrusionSnapshot &geometry, const GeoFrame &frame, const HeightField *heights);
};

std::shared_ptr<const ExtrusionSnapshot> ExtrusionLayerAccess::build(const SWMMModelLayer &layer,
                                                                     const GeoFrame &frame,
                                                                     const HeightField *heights)
{
    const SWMMElementSymbol symbol = layer.subcatchmentSymbol();
    if (!layer.isVisible() || !layer.showSubcatchments() || !symbol.extrusionEnabled ||
        !layer.engine())
        return nullptr;
    auto out = std::make_shared<ExtrusionSnapshot>();
    out->revision = nextRevision();
    const double opacity =
        std::clamp(layer.categoryOpacity(SWMMModelLayer::CatSubcatchments), 0.0, 1.0) *
        std::clamp(layer.opacity(), 0.0, 1.0);
    out->outlineWidth = std::max(0.0, symbol.outlineWidth);
    out->outlineColor = symbol.outlineColor;
    if (out->outlineColor.isValid())
        out->outlineColor.setAlphaF(out->outlineColor.alphaF() * opacity);

    // The ground under a canvas point, displayed meters: the terrain, the mesh bed or the datum
    // plane (0 without a height field, or flat).
    const bool terrain = heights && frame.isGlobe();
    const auto groundAt = [&](const QPointF &canvas) {
        double lon = 0.0;
        double lat = 0.0;
        if (terrain && frame.canvasToGeodetic(canvas.x(), canvas.y(), lon, lat))
            return heights->heightAt(lon, lat);
        return 0.0;
    };
    // Anchors as the network's: cells of GeoFrame::kAnchorSpan.
    const double span = frame.isGlobe()
                            ? GeoFrame::kAnchorSpan
                            : GeoFrame::kAnchorSpan / std::max(frame.metersPerUnit(), 1e-12);
    std::map<std::array<long long, 3>, std::size_t> chunkOf;
    const auto chunkFor = [&](const Vec3d &p) -> ExtrusionChunk & {
        const std::array<long long, 3> cell = {(long long)std::floor(p.x / span),
                                               (long long)std::floor(p.y / span),
                                               (long long)std::floor(p.z / span)};
        const auto found = chunkOf.find(cell);
        if (found != chunkOf.end())
            return out->chunks[found->second];
        ExtrusionChunk chunk;
        chunk.anchor = Vec3d((double(cell[0]) + 0.5) * span, (double(cell[1]) + 0.5) * span,
                             (double(cell[2]) + 0.5) * span);
        out->chunks.push_back(std::move(chunk));
        chunkOf.emplace(cell, out->chunks.size() - 1);
        return out->chunks.back();
    };

    namespace Geometry = OpenSWMM::Render::SubcatchmentGeometry;
    const auto &hidden = layer.m_catchHiddenFlag;
    const auto &polygons = layer.m_catchScenePts;
    std::size_t vertexCount = 0;
    for (int i = 0; i < polygons.size(); ++i) {
        if (size_t(i) < hidden.size() && hidden[size_t(i)])
            continue;
        if (out->features.size() > kMaxExtrusionFeatures)
            break;
        QVector<QPointF> polygon;
        polygon.reserve(polygons[i].size());
        for (const QPointF &p : polygons[i])
            polygon.append(canvasOf(p));
        const QVector<Geometry::RingRange> rings = Geometry::rings(polygon);
        QVector<unsigned char> rims;
        const QVector<QPointF> triangles = Geometry::triangulate(polygon, &rims);
        if (rings.isEmpty() || triangles.isEmpty())
            continue;
        int ringVertices = 0;
        for (const auto &ring : rings)
            ringVertices += ring.count;
        const std::size_t vertices = std::size_t(triangles.size()) + 6u * std::size_t(ringVertices);
        if (vertexCount + vertices > kMaxExtrusionVertices) {
            qWarning("3D extrusion: more than %zu vertices; the remaining subcatchments are not "
                     "drawn",
                     kMaxExtrusionVertices);
            break;
        }

        // The cap stands at the mean ground under it, the walls reach below the lowest.
        double sum = 0.0;
        double lowest = std::numeric_limits<double>::infinity();
        double highest = -std::numeric_limits<double>::infinity();
        int samples = 0;
        const auto sample = [&](const QPointF &p) {
            const double h = groundAt(p);
            sum += h;
            lowest = std::min(lowest, h);
            highest = std::max(highest, h);
            ++samples;
        };
        QPointF centroid;
        for (const auto &ring : rings)
            for (int j = 0; j < ring.count; ++j) {
                sample(polygon[ring.first + j]);
                centroid += polygon[ring.first + j];
            }
        for (const QPointF &p : triangles)
            sample(p);
        centroid /= double(ringVertices);
        ExtrusionFeature feature;
        feature.index = i;
        if (terrain) {
            feature.base = sum / samples;
            feature.floor = lowest - (1.0 + 0.1 * (highest - lowest));
        }
        Vec3d center;
        if (!frame.canvasToWorld(centroid.x(), centroid.y(), feature.base, center))
            continue;
        feature.up = frame.upAt(center);
        ExtrusionChunk &chunk = chunkFor(center);
        const quint32 id = quint32(out->features.size());
        bool placed = true;
        const auto vertex = [&](const QPointF &p, double height, bool lift, bool wall,
                                quint32 corner, quint32 edges) {
            Vec3d world;
            if (!frame.canvasToWorld(p.x(), p.y(), height, world) || !std::isfinite(world.x) ||
                !std::isfinite(world.y) || !std::isfinite(world.z)) {
                placed = false;
                world = center;
            }
            ExtrusionVertex v;
            put(v.position, world - chunk.anchor);
            v.packed = packExtrusionVertex(id, lift, wall, corner, edges);
            chunk.vertices.push_back(v);
        };
        const std::size_t first = chunk.vertices.size();
        // The cap: the 2D fill's triangles; a slab's sides are the rim.
        for (int t = 0; t + 2 < triangles.size(); t += 3) {
            const quint32 rim = t / 3 < rims.size() ? rims[t / 3] : 0u;
            for (int k = 0; k < 3; ++k)
                vertex(triangles[t + k], feature.base, true, false, quint32(k), rim);
        }
        // The walls: per ring edge, the top edge is the rim.
        for (const auto &ring : rings)
            for (int j = 0; j < ring.count; ++j) {
                const QPointF &a = polygon[ring.first + j];
                const QPointF &b = polygon[ring.first + (j + 1) % ring.count];
                vertex(a, feature.base, true, true, 0, 4u); // edge opposite corner 2: a-b
                vertex(b, feature.base, true, true, 1, 4u);
                vertex(b, feature.floor, false, true, 2, 4u);
                vertex(a, feature.base, true, true, 0, 0u);
                vertex(b, feature.floor, false, true, 1, 0u);
                vertex(a, feature.floor, false, true, 2, 0u);
            }
        if (!placed) {
            chunk.vertices.resize(first);
            continue;
        }
        vertexCount += chunk.vertices.size() - first;
        out->features.push_back(feature);
    }
    // A chunk whose only feature failed is empty: drop it.
    out->chunks.erase(std::remove_if(out->chunks.begin(), out->chunks.end(),
                                     [](const ExtrusionChunk &c) { return c.vertices.empty(); }),
                      out->chunks.end());
    return out;
}

std::shared_ptr<const ExtrusionValuesSnapshot>
ExtrusionLayerAccess::values(const SWMMModelLayer &layer, SWMMResultsLayer *results,
                             const ExtrusionSnapshot &geometry, const GeoFrame &frame,
                             const HeightField *heights)
{
    const SWMMElementSymbol symbol = layer.subcatchmentSymbol();
    auto out = std::make_shared<ExtrusionValuesSnapshot>();
    out->revision = nextRevision();
    out->geometryRevision = geometry.revision;
    const std::size_t n = geometry.features.size();
    out->featureCount = int(n);
    out->values.assign(n, kNaN);
    const auto nameOf = [&](int index) {
        return index >= 0 && index < layer.m_catchments.size() ? layer.m_catchments[index].name
                                                               : QString();
    };

    // The values: an attribute from the engine, or the results' polygon row's variable at the step.
    bool fromResults = false;
    int code = -1;
    if (symbol.extrusionSource == 1) {
        const OpenSWMM::Render::FeatureSublayer *row =
            results ? results->featureSublayer(SWMMModelLayer::CatSubcatchments) : nullptr;
        const auto *style = row ? row->polygonStyle() : nullptr;
        SWMM_Output handle = results ? results->outputHandle() : nullptr;
        const int step = results ? results->currentTimeStep() : -1;
        if (handle && results->isVisible() && row && row->isVisible() && style && step >= 0 &&
            step < results->totalTimeSteps())
            code = results->subcatchOutCode(style->attribute());
        const int count = handle ? swmm_output_get_subcatch_count(handle) : 0;
        std::vector<float> buffer(std::size_t(std::max(count, 0)));
        if (code >= 0 && count > 0 &&
            swmm_output_get_subcatch_result(handle, step, code, buffer.data()) == 0) {
            fromResults = true;
            for (std::size_t f = 0; f < n; ++f) {
                const int index = results->subcatchOutputIndex(nameOf(geometry.features[f].index));
                if (index >= 0 && index < count)
                    out->values[f] = double(buffer[std::size_t(index)]);
            }
        }
    } else if (SWMM_Engine engine = layer.engine()) {
        // The SoA index is the engine's (SWMMModelLayer::soaIndexAt).
        const Getter getter = getterOf(symbol.extrusionAttribute);
        for (std::size_t f = 0; f < n; ++f) {
            double value = kNaN;
            if (getter(engine, geometry.features[f].index, &value) == 0)
                out->values[f] = value;
        }
    }

    // The range: fixed, the run's (a result, once scanned), else the values'.
    double lo = std::numeric_limits<double>::infinity();
    double hi = -std::numeric_limits<double>::infinity();
    if (symbol.extrusionFixedRange) {
        lo = symbol.extrusionRangeMin;
        hi = symbol.extrusionRangeMax;
    } else if (const auto run = fromResults ? results->subcatchRunRange(code) : std::nullopt) {
        lo = run->first;
        hi = run->second;
        out->rangeFromRun = true;
    } else {
        for (const double v : out->values)
            if (std::isfinite(v)) {
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
        if (!(lo <= hi))
            lo = hi = 0.0;
    }
    out->low = lo;
    out->high = hi;

    // The heights, meters, then the lifts in world units: exaggerated as the network's elevations
    // with a height field on the globe; canvas units on the flat frame.
    OpenSWMM::Render::SizeChannel channel;
    channel.transform = static_cast<OpenSWMM::Render::SizeChannel::Transform>(
        std::clamp(symbol.extrusionTransform, 0, 2));
    channel.zeroBased = !symbol.extrusionFixedRange; // proportional over the values' span
    const double minMeters = symbol.extrusionMinMeters;
    const double maxMeters = std::max(minMeters, symbol.extrusionMaxMeters);
    const double exaggeration = heights && frame.isGlobe() ? heights->exaggeration() : 1.0;
    const double metersPerUnit = frame.isGlobe() ? 1.0 : std::max(frame.metersPerUnit(), 1e-12);
    // An empty span (every value 0, or a fixed range of one value) stands at the minimum, not at
    // SizeChannel::position's middle.
    const bool span = channel.transformed(hi, channel.transform) >
                      channel.transformed(channel.effectiveLow(lo), channel.transform);
    out->heights.assign(n, minMeters);
    out->texels.assign(4 * n, 0.0f);
    for (std::size_t f = 0; f < n; ++f) {
        const double t = span ? channel.position(out->values[f], lo, hi) : 0.0;
        const double height = minMeters + (std::isfinite(t) ? t : 0.0) * (maxMeters - minMeters);
        out->heights[f] = height;
        const Vec3d &up = geometry.features[f].up;
        out->texels[4 * f + 0] = float(up.x);
        out->texels[4 * f + 1] = float(up.y);
        out->texels[4 * f + 2] = float(up.z);
        out->texels[4 * f + 3] = float(height * exaggeration / metersPerUnit);
    }

    // The colors: the selection's; the results' polygon row's at the step; the model's fill.
    const double modelOpacity =
        std::clamp(layer.categoryOpacity(SWMMModelLayer::CatSubcatchments), 0.0, 1.0) *
        std::clamp(layer.opacity(), 0.0, 1.0);
    QVector<QColor> shown;
    std::vector<int> rowOf;
    if (results) {
        shown = results->displayedColors(SWMMModelLayer::CatSubcatchments);
        rowOf.assign(std::size_t(layer.m_catchScenePts.size()), -1);
        for (int row = 0; row < shown.size(); ++row) {
            const int index = layer.soaIndexAt(SWMMModelLayer::CatSubcatchments, row);
            if (index >= 0 && std::size_t(index) < rowOf.size())
                rowOf[std::size_t(index)] = row;
        }
    }
    const bool overrides = layer.kindUsesOverrides(SWMMModelLayer::CatSubcatchments);
    const auto *prefs = PreferencesManager::instance();
    const QColor selected =
        prefs ? prefs->selectionBrush(QStringLiteral("subcatchment")).color() : QColor(255, 255, 0);
    const auto &selection = layer.m_catchSelectedFlag;
    out->colors.assign(n, 0u);
    for (std::size_t f = 0; f < n; ++f) {
        const int index = geometry.features[f].index;
        if (index >= 0 && std::size_t(index) < selection.size() && selection[std::size_t(index)]) {
            out->colors[f] = packColor(selected, std::clamp(layer.opacity(), 0.0, 1.0));
            continue;
        }
        const int row =
            index >= 0 && std::size_t(index) < rowOf.size() ? rowOf[std::size_t(index)] : -1;
        if (row >= 0 && shown[row].isValid()) {
            out->colors[f] = packColor(shown[row], std::clamp(results->opacity(), 0.0, 1.0));
            continue;
        }
        QColor color =
            overrides ? layer.featureColor(SWMMModelLayer::CatSubcatchments, index) : QColor();
        if (!color.isValid())
            color = symbol.fillColor;
        out->colors[f] = packColor(color, modelOpacity);
    }
    return out;
}

std::size_t ExtrusionSnapshot::vertexCount() const
{
    std::size_t n = 0;
    for (const ExtrusionChunk &chunk : chunks)
        n += chunk.vertices.size();
    return n;
}

std::shared_ptr<const ExtrusionSnapshot> buildExtrusionSnapshot(const SWMMModelLayer &layer,
                                                                const GeoFrame &frame,
                                                                const HeightField *heights)
{
    return ExtrusionLayerAccess::build(layer, frame, heights);
}

std::shared_ptr<const ExtrusionValuesSnapshot>
buildExtrusionValues(const SWMMModelLayer &layer, SWMMResultsLayer *results,
                     const ExtrusionSnapshot &geometry, const GeoFrame &frame,
                     const HeightField *heights)
{
    return ExtrusionLayerAccess::values(layer, results, geometry, frame, heights);
}

std::optional<ExtrusionPick> pickExtrusion(const ExtrusionSnapshot &geometry,
                                           const ExtrusionValuesSnapshot &values,
                                           const CameraView &view, const QPointF &pixel)
{
    if (values.geometryRevision != geometry.revision ||
        values.texels.size() < 4 * geometry.features.size())
        return std::nullopt;
    Vec3d origin;
    Vec3d dir;
    view.rayAt(pixel, origin, dir);
    double nearest = std::numeric_limits<double>::infinity();
    quint32 hit = 0;
    for (const ExtrusionChunk &chunk : geometry.chunks) {
        for (std::size_t v = 0; v + 2 < chunk.vertices.size(); v += 3) {
            Vec3d corner[3];
            quint32 feature = 0;
            for (int k = 0; k < 3; ++k) {
                const ExtrusionVertex &vertex = chunk.vertices[v + std::size_t(k)];
                feature = vertex.packed & kMaxExtrusionFeatures;
                corner[k] = chunk.anchor +
                            Vec3d(vertex.position[0], vertex.position[1], vertex.position[2]);
                if ((vertex.packed & kExtrusionLiftBit) && feature < geometry.features.size())
                    corner[k] = corner[k] + geometry.features[feature].up *
                                                double(values.texels[4 * feature + 3]);
            }
            const double t = rayTriangle(origin, dir, corner[0], corner[1], corner[2]);
            if (std::isfinite(t) && t > 0.0 && t < nearest) {
                nearest = t;
                hit = feature;
            }
        }
    }
    if (!std::isfinite(nearest) || hit >= geometry.features.size())
        return std::nullopt;
    return ExtrusionPick{geometry.features[hit].index, origin + dir * nearest};
}

} // namespace openswmmvis::scene
