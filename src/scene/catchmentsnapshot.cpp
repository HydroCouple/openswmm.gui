/**
 * @file      catchmentsnapshot.cpp
 * @brief     3D globe viewer (owner 2026-12-10, stream W): the subcatchments' ground decal.
 * @details   See catchmentsnapshot.h.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/catchmentsnapshot.h"

#include "core/preferencesmanager.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "render/subcatchmentgeometry.h"
#include "scene/geoframe.h"
#include "scene/heightfield.h"

#include <QColor>
#include <QPointF>
#include <QVector>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>

namespace openswmmvis::scene
{

namespace
{

std::atomic<quint64> g_revision{0};

/*! \brief A selected subcatchment's ring, logical px (2D's selEdgeHW 1.5 on each side). */
constexpr double kSelectedOutlineWidth = 3.0;

/*! \brief Straight RGBA8, red in the lowest byte, the alpha scaled; 0 for an invalid color. */
quint32 packColor(const QColor &color, double alphaScale)
{
    if (!color.isValid())
        return 0;
    const QColor rgb = color.toRgb();
    const int alpha = std::clamp(int(std::lround(rgb.alpha() * alphaScale)), 0, 255);
    return quint32(rgb.red()) | (quint32(rgb.green()) << 8) | (quint32(rgb.blue()) << 16) |
           (quint32(alpha) << 24);
}

/*! \brief The layer's scene points (y down) in the canvas CRS (y up). */
QPointF canvasOf(const QPointF &scene)
{
    return {scene.x(), -scene.y()};
}

} // namespace

/*!
 * \struct CatchmentLayerAccess
 * \brief Reads SWMMModelLayer's subcatchment scene cache (a friend, as the extrusion's reader).
 */
struct CatchmentLayerAccess {
    static std::shared_ptr<const CatchmentDecal>
    build(const SWMMModelLayer &layer, const GeoFrame &frame, const HeightField *heights);
    static std::shared_ptr<const MeshColorsSnapshot>
    colors(const SWMMModelLayer &layer, SWMMResultsLayer *results, const CatchmentDecal &decal);
};

std::shared_ptr<const CatchmentDecal> CatchmentLayerAccess::build(const SWMMModelLayer &layer,
                                                                  const GeoFrame &frame,
                                                                  const HeightField *heights)
{
    const SWMMElementSymbol symbol = layer.subcatchmentSymbol();
    if (!layer.isVisible() || !layer.showSubcatchments() || symbol.extrusionEnabled)
        return nullptr;
    auto out = std::make_shared<CatchmentDecal>();
    auto mesh = std::make_shared<MeshSnapshot>();
    mesh->revision = ++g_revision;
    mesh->onGround = true;

    // The ground under a canvas point, displayed meters: the terrain, the mesh bed or the datum
    // plane (0 without a height field, or in a flat frame), as the extrusion's caps take it.
    const bool terrain = heights && frame.isGlobe();
    const auto groundAt = [&](const QPointF &canvas) {
        double lon = 0.0;
        double lat = 0.0;
        if (terrain && frame.canvasToGeodetic(canvas.x(), canvas.y(), lon, lat))
            return heights->heightAt(lon, lat);
        return 0.0;
    };
    // Anchors as the network's: cells of GeoFrame::kAnchorSpan; a chunk holds whole triangles,
    // at most kMaxMeshChunkVertices vertices.
    const double span = frame.isGlobe()
                            ? GeoFrame::kAnchorSpan
                            : GeoFrame::kAnchorSpan / std::max(frame.metersPerUnit(), 1e-12);
    std::map<std::array<long long, 3>, std::size_t> chunkOf;
    const auto chunkFor = [&](const Vec3d &p) -> MeshChunk & {
        const std::array<long long, 3> cell = {(long long)std::floor(p.x / span),
                                               (long long)std::floor(p.y / span),
                                               (long long)std::floor(p.z / span)};
        const auto found = chunkOf.find(cell);
        if (found != chunkOf.end() &&
            mesh->chunks[found->second].vertices.size() + 3 <= kMaxMeshChunkVertices)
            return mesh->chunks[found->second];
        MeshChunk chunk;
        chunk.anchor = Vec3d((double(cell[0]) + 0.5) * span, (double(cell[1]) + 0.5) * span,
                             (double(cell[2]) + 0.5) * span);
        mesh->chunks.push_back(std::move(chunk));
        chunkOf[cell] = mesh->chunks.size() - 1;
        return mesh->chunks.back();
    };

    namespace Geometry = OpenSWMM::Render::SubcatchmentGeometry;
    const auto &hidden = layer.m_catchHiddenFlag;
    const auto &polygons = layer.m_catchScenePts;
    quint32 cell = 0;
    for (int i = 0; i < polygons.size(); ++i) {
        if (size_t(i) < hidden.size() && hidden[size_t(i)])
            continue;
        if (cell > kMaxMeshCells)
            break;
        QVector<QPointF> polygon;
        polygon.reserve(polygons[i].size());
        for (const QPointF &p : polygons[i])
            polygon.append(canvasOf(p));
        QVector<unsigned char> rims;
        const QVector<QPointF> triangles = Geometry::triangulate(polygon, &rims);
        if (triangles.size() < 3)
            continue;
        // Every corner on the ground; a polygon that does not place is left out whole.
        std::vector<Vec3d> world(std::size_t(triangles.size()));
        bool placed = true;
        for (int k = 0; k < triangles.size() && placed; ++k)
            placed = frame.canvasToWorld(triangles[k].x(), triangles[k].y(), groundAt(triangles[k]),
                                         world[std::size_t(k)]);
        if (!placed)
            continue;
        for (int t = 0; t + 2 < triangles.size(); t += 3) {
            // The edges on a ring are the subcatchment's edges; the tessellation's own are
            // masked as a quad's diagonal is (bit k: the edge opposite corner k).
            const quint32 mask = quint32(~rims.value(t / 3) & 7u);
            const std::size_t first = std::size_t(t);
            const Vec3d center = (world[first] + world[first + 1] + world[first + 2]) / 3.0;
            MeshChunk &chunk = chunkFor(center);
            for (std::size_t k = 0; k < 3; ++k) {
                MeshVertex vertex;
                const Vec3d rel = world[first + k] - chunk.anchor;
                vertex.position[0] = float(rel.x);
                vertex.position[1] = float(rel.y);
                vertex.position[2] = float(rel.z);
                vertex.packed = packMeshVertex(cell, quint32(k), mask);
                for (std::size_t e = 0; e < 3; ++e)
                    vertex.edges[e] = (mask & (1u << e)) != 0u ? kNoMeshEdge : cell;
                vertex.triangle = quint32(mesh->triangles);
                chunk.vertices.push_back(vertex);
            }
            ++mesh->triangles;
        }
        out->rows.push_back(i);
        ++cell;
    }
    if (mesh->triangles == 0)
        return nullptr;
    mesh->cellCount = int(cell);
    mesh->edgeSlopes.assign(std::size_t(cell), 0.0f); // one stroke per subcatchment's ring
    out->mesh = std::move(mesh);
    return out;
}

std::shared_ptr<const MeshColorsSnapshot> CatchmentLayerAccess::colors(const SWMMModelLayer &layer,
                                                                       SWMMResultsLayer *results,
                                                                       const CatchmentDecal &decal)
{
    const std::size_t n = decal.rows.size();
    auto out = std::make_shared<MeshColorsSnapshot>();
    out->cellCount = int(n);
    out->revision = ++g_revision;
    const double layerOpacity = std::clamp(layer.opacity(), 0.0, 1.0);
    const double modelOpacity =
        std::clamp(layer.categoryOpacity(SWMMModelLayer::CatSubcatchments), 0.0, 1.0) *
        layerOpacity;
    const SWMMElementSymbol symbol = layer.subcatchmentSymbol();

    // C4: the shown Subcatchments results row colors the polygons as 2D paints them.
    QVector<QColor> shown;
    std::vector<int> rowOf;
    if (results && results->modelLayer() == &layer) {
        // displayedColors answers nothing while the layer or its row is hidden or transparent.
        shown = results->displayedColors(SWMMModelLayer::CatSubcatchments);
        rowOf.assign(std::size_t(layer.m_catchScenePts.size()), -1);
        for (int r = 0; r < shown.size(); ++r) {
            const int index = layer.soaIndexAt(SWMMModelLayer::CatSubcatchments, r);
            if (index >= 0 && std::size_t(index) < rowOf.size())
                rowOf[std::size_t(index)] = r;
        }
    }
    const bool overrides = layer.kindUsesOverrides(SWMMModelLayer::CatSubcatchments);
    const auto *prefs = PreferencesManager::instance();
    const QColor selectedFill =
        prefs ? prefs->selectionBrush(QStringLiteral("subcatchment")).color() : QColor(255, 255, 0);
    const QColor selectedPen =
        prefs ? prefs->selectionPen(QStringLiteral("subcatchment")).color() : QColor(255, 255, 0);
    const auto &selection = layer.m_catchSelectedFlag;

    out->colors.assign(n, 0u);
    out->edgeWidth = std::max(0.0, symbol.outlineWidth);
    out->edgeColor = symbol.outlineColor;
    if (out->edgeColor.isValid())
        out->edgeColor.setAlphaF(out->edgeColor.alphaF() * modelOpacity);
    bool anySelected = false;
    for (std::size_t f = 0; f < n; ++f) {
        const int index = decal.rows[f];
        if (index >= 0 && std::size_t(index) < selection.size() && selection[std::size_t(index)]) {
            out->colors[f] = packColor(selectedFill, layerOpacity);
            anySelected = true;
            continue;
        }
        const int row =
            index >= 0 && std::size_t(index) < rowOf.size() ? rowOf[std::size_t(index)] : -1;
        if (row >= 0 && shown.value(row).isValid()) {
            out->colors[f] = packColor(shown[row], std::clamp(results->opacity(), 0.0, 1.0));
            continue;
        }
        QColor color =
            overrides ? layer.featureColor(SWMMModelLayer::CatSubcatchments, index) : QColor();
        if (!color.isValid())
            color = symbol.fillColor;
        out->colors[f] = packColor(color, modelOpacity);
    }
    if (anySelected) {
        // Per-edge strokes: a selected ring in 2D's selection pen, the others in the symbol's
        // outline (alpha 0 when it draws none).
        out->edgeColors.assign(n, packColor(out->edgeColor, 1.0));
        out->edgeWidths.assign(n, float(out->edgeWidth));
        for (std::size_t f = 0; f < n; ++f) {
            const int index = decal.rows[f];
            if (index >= 0 && std::size_t(index) < selection.size() &&
                selection[std::size_t(index)]) {
                out->edgeColors[f] = packColor(selectedPen, layerOpacity);
                out->edgeWidths[f] = float(kSelectedOutlineWidth);
            }
        }
        // The pass draws edges only with a stroke set; the per-edge strokes then decide.
        if (!(out->edgeWidth > 0.0) || !out->edgeColor.isValid() || out->edgeColor.alpha() == 0) {
            out->edgeWidth = kSelectedOutlineWidth;
            out->edgeColor = selectedPen;
        }
    }
    return out;
}

std::shared_ptr<const CatchmentDecal>
buildCatchmentDecal(const SWMMModelLayer &layer, const GeoFrame &frame, const HeightField *heights)
{
    return CatchmentLayerAccess::build(layer, frame, heights);
}

std::shared_ptr<const MeshColorsSnapshot> buildCatchmentColors(const SWMMModelLayer &layer,
                                                               SWMMResultsLayer *results,
                                                               const CatchmentDecal &decal)
{
    return CatchmentLayerAccess::colors(layer, results, decal);
}

} // namespace openswmmvis::scene
