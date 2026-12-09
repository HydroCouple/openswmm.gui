/**
 * @file      meshdrape.h
 * @brief     Mesh drape (owner 2026-12-09): a 2D mesh and its results painted onto the globe's
 *            imagery, so the ground's bumps never cut them.
 * @details   With the View tab's Mesh placement Draped (or Automatic over a terrain) the 3D view
 *            draws no 3D cells: the cells' colors, the edges and the selection become one drawn
 *            imagery layer (BasemapTileSource::Layer::render), painted per tile on
 *            a worker as drapelayers.h paints the subcatchment fills. The geometry is converted
 *            once per mesh geometry on the GUI thread to the drape plane (longitude, and Mercator y
 *            in degrees, so the plane is isotropic) and filed in a grid; a step, a style or a
 *            selection builds a new drape over the same geometry. A tile paints what 2D and the
 *            3D cell pass draw: the cells aliased (no seams between triangles); Phase D (owner
 *            2026-12-09, "Paint into drape"), the displays 2D draws per pixel (smooth fills,
 *            filled contours, contour lines), each pixel shaded by shadeMeshField() at its center
 *            in its triangle, bottom display first; the selection fill, the edges antialiased at
 *            their width in tile pixels (a tile pixel counts as a screen pixel, for the edges and
 *            the contour lines alike) and faded as they shrink under
 *            MeshPass::kEdgeFadePixels, then the selected cells' outline. The vertex markers are
 *            not painted (owner 2026-12-09: painted, they came out as specks, stretched on slopes
 *            and shrunk with distance): they stay 3D markers standing on the ground.
 * @author    Caleb Buahin
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_MESHDRAPE_H
#define OPENSWMMVIS_SCENE_MESHDRAPE_H

#include "scene/basemaptilesource.h"

#include <QPointF>
#include <QRectF>

#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace openswmmvis::scene
{

class GeoFrame;
struct MeshColorsSnapshot;
struct MeshFieldsSnapshot;
struct MeshSelectionSnapshot;
struct MeshTopology;

/*!
 * \struct MeshDrapeGeometry
 * \brief A mesh's topology in the drape plane, filed in a grid; immutable once built.
 */
struct MeshDrapeGeometry {
    std::vector<QPointF> plane;                ///< Per vertex; NaN where the frame cannot place it.
    std::vector<std::array<int, 3>> triangles; ///< MeshTopology's display triangles.
    std::vector<int> triangleCell;             ///< Per triangle, its cell.
    std::vector<std::array<int, 2>> edges;     ///< MeshTopology's order: edgeColors index it.
    int cellCount = 0;
    quint64 geomRevision = 0;
    QRectF bounds; ///< The placed vertices' box in the plane.
    int columns = 0;
    int rows = 0;
    /// Each placed triangle and edge, filed in the grid cell of its box's center; a query widens
    /// the box it asks for by the largest half box (the reach), so nothing is filed twice.
    std::vector<std::vector<int>> triangleBins;
    std::vector<std::vector<int>> edgeBins;
    QPointF triangleReach;
    QPointF edgeReach;
};

/*!
 * \brief The plane geometry of \p topology (scene points, y down) through \p frame; null when no
 *        triangle can be placed.
 */
[[nodiscard]] std::shared_ptr<const MeshDrapeGeometry>
buildMeshDrapeGeometry(const MeshTopology &topology, const GeoFrame &frame);

/*!
 * \brief The drawn imagery layer of one state of the mesh: \p colors (one per cell, the edges),
 *        \p selection and \p fields (Phase D; either may be null) over \p geometry. Nothing when
 *        \p geometry is null or \p colors was built for other cells; fields built for other
 *        triangles are not drawn. The caller sets renderRevision.
 */
[[nodiscard]] std::optional<BasemapTileSource::Layer>
drapeMesh(std::shared_ptr<const MeshDrapeGeometry> geometry,
          std::shared_ptr<const MeshColorsSnapshot> colors,
          std::shared_ptr<const MeshSelectionSnapshot> selection,
          std::shared_ptr<const MeshFieldsSnapshot> fields = nullptr);

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_MESHDRAPE_H
