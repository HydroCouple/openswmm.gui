/**
 * @file      meshpick.cpp
 * @brief     The 2D mesh cell drawn under a pixel of the 3D view (P5 sub-plan R8).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/meshpick.h"

#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "scene/geoframe.h"
#include "scene/heightfield.h"
#include "scene/meshsnapshot.h"
#include "scene/scenecameramodel.h"

#include <array>
#include <cmath>
#include <vector>

namespace openswmmvis::scene
{

namespace
{

/*!
 * \brief A cell's corner mean of the heights its corners are drawn at (meshDisplayedHeight(): on
 *        the terrain when there is one, else the bed through \p heights), meters; nothing for a
 *        cell without a finite corner.
 */
std::optional<double> cellHeight(const SWMM2DResultsLayer &layer, int cell, const GeoFrame &frame,
                                 const HeightField *heights)
{
    const std::vector<std::array<int, 4>> &cells = layer.cellVertexIndices();
    const std::vector<double> &bed = layer.vertexBedElevations();
    const QVector<QPointF> &scene = layer.m_sceneVerts;
    if (cell < 0 || std::size_t(cell) >= cells.size())
        return std::nullopt;
    double sum = 0.0;
    int corners = 0;
    for (int v : cells[std::size_t(cell)]) {
        if (v < 0 || std::size_t(v) >= bed.size() || v >= scene.size() ||
            !std::isfinite(bed[std::size_t(v)]))
            continue;
        sum += meshDisplayedHeight(scene[v], bed[std::size_t(v)], frame, heights);
        ++corners;
    }
    if (corners == 0)
        return std::nullopt;
    return sum / corners;
}

/*!
 * \brief Owner 2026-12-10 (P6): the same for a 2D mesh layer: its scene nodes and its vertices'
 *        z (mesh length units, \p metersPerUnit to meters).
 */
std::optional<double> cellHeight(const SWMM2DMeshLayer &layer, int cell, const GeoFrame &frame,
                                 const HeightField *heights, double metersPerUnit)
{
    const mesh::MeshResult &mesh = layer.mesh();
    if (cell < 0 || cell >= mesh.triangles.size() ||
        layer.m_sceneNodes.size() != mesh.vertices.size())
        return std::nullopt;
    const mesh::MeshTriangle &triangle = mesh.triangles[cell];
    double sum = 0.0;
    int corners = 0;
    for (int v : {triangle.v0, triangle.v1, triangle.v2, triangle.v3}) {
        if (v < 0 || v >= mesh.vertices.size())
            continue;
        const double bed = mesh.vertices[v].z * metersPerUnit;
        if (!std::isfinite(bed))
            continue;
        sum += meshDisplayedHeight(layer.m_sceneNodes[v].pt, bed, frame, heights);
        ++corners;
    }
    if (corners == 0)
        return std::nullopt;
    return sum / corners;
}

/*!
 * \brief The ray's walk, shared by both layers: \p cellAtScene names the cell under a scene point
 *        (the canvas CRS with y down, as the layers file it), \p heightOf a cell's drawn height.
 */
template <typename CellAtScene, typename HeightOf>
std::optional<MeshPick> pickMeshCellBy(const CameraView &view, const QPointF &pixel,
                                       const GeoFrame &frame, const HeightField *heights,
                                       double startHeight, const CellAtScene &cellAtScene,
                                       const HeightOf &heightOf)
{
    Vec3d origin;
    Vec3d direction;
    view.rayAt(pixel, origin, direction);
    // The cell under a world point: the layer's scene is the canvas CRS with y down.
    const auto cellAt = [&](const Vec3d &world) {
        double x = 0.0;
        double y = 0.0;
        double height = 0.0;
        if (!frame.worldToCanvas(world, x, y, height))
            return -1;
        return cellAtScene(QPointF(x, -y));
    };

    // The first guess: the ground under the pixel (the mesh is cut into the terrain and stands
    // near it, or is the ground itself), else the surface at the mesh's mean height.
    std::optional<Vec3d> point;
    int cell = -1;
    if (heights && heights->hasSurface()) {
        point = heights->hit(frame, origin, direction);
        if (point)
            cell = cellAt(*point);
    }
    if (cell < 0) {
        point = frame.intersectSurface(origin, direction, startHeight);
        if (!point)
            return std::nullopt;
        cell = cellAt(*point);
    }
    if (cell < 0)
        return std::nullopt;

    // Then the cell's own height as it is drawn, until the cell repeats.
    for (int step = 0; step < kMaxMeshPickSteps; ++step) {
        const std::optional<double> height = heightOf(cell);
        if (!height)
            return std::nullopt;
        const std::optional<Vec3d> next = frame.intersectSurface(origin, direction, *height);
        if (!next)
            break;
        const int under = cellAt(*next);
        if (under < 0)
            break; // Off the mesh at this cell's bed: the edge cell keeps the pick.
        point = next;
        if (under == cell)
            break;
        cell = under;
    }
    return MeshPick{cell, *point};
}

} // namespace

std::optional<MeshPick> pickMeshCell(const SWMM2DResultsLayer &layer, const CameraView &view,
                                     const QPointF &pixel, const GeoFrame &frame,
                                     const HeightField *heights, double startHeight)
{
    if (layer.cellCount() <= 0)
        return std::nullopt;
    return pickMeshCellBy(
        view, pixel, frame, heights, startHeight,
        [&layer](const QPointF &scene) { return layer.pickCellAt(scene); },
        [&](int cell) { return cellHeight(layer, cell, frame, heights); });
}

std::optional<MeshPick> pickMeshCell(const SWMM2DMeshLayer &layer, const CameraView &view,
                                     const QPointF &pixel, const GeoFrame &frame,
                                     const HeightField *heights, double startHeight,
                                     double metersPerUnit)
{
    if (layer.triangleCount() <= 0)
        return std::nullopt;
    return pickMeshCellBy(
        view, pixel, frame, heights, startHeight,
        [&layer](const QPointF &scene) { return layer.pickCellAt(scene); },
        [&](int cell) { return cellHeight(layer, cell, frame, heights, metersPerUnit); });
}

} // namespace openswmmvis::scene
