/**
 * @file      meshpick.h
 * @brief     The 2D mesh cell drawn under a pixel of the 3D view (P5 sub-plan R8).
 * @details   The ray through the pixel meets the mesh's bed by iteration: a first guess (the terrain
 *            under the pixel, which the mesh is cut into, or the surface at the mesh's mean height),
 *            the cell under it from the layer's spatial grid (SWMM2DResultsLayer::pickCellAt), that
 *            cell's bed height, re-intersect, until the cell repeats. Three steps are typical. On
 *            the GUI thread, against the live layer: the snapshot holds no bed by cell. Owner
 *            2026-12-10 (P6): the same for a 2D mesh layer alone, and GlobeView::toMapCoords
 *            hands the mesh tools the surface point found this way.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_MESHPICK_H
#define OPENSWMMVIS_SCENE_MESHPICK_H

#include "scene/scenemath.h"

#include <QPointF>

#include <optional>

class SWMM2DMeshLayer;
class SWMM2DResultsLayer;

namespace openswmmvis::scene
{

class GeoFrame;
class HeightField;
struct CameraView;

/*! \brief Most re-intersections at a cell's bed in one pick. */
inline constexpr int kMaxMeshPickSteps = 5;

/*!
 * \struct MeshPick
 * \brief What pickMeshCell() found under a pixel.
 */
struct MeshPick {
    int cell = -1; ///< The layer's cell index.
    Vec3d world;   ///< Where the ray meets that cell's bed.
};

/*!
 * \brief The cell of \p layer whose bed the ray through \p pixel meets. GUI thread.
 * \param heights     The display's relief (exaggeration) and terrain; null for neither.
 * \param startHeight The surface height of the first guess without a terrain under the pixel: the
 *                    mesh snapshot's meanHeight.
 * \return Nothing where the ray misses the mesh.
 */
[[nodiscard]] std::optional<MeshPick> pickMeshCell(const SWMM2DResultsLayer &layer,
                                                   const CameraView &view, const QPointF &pixel,
                                                   const GeoFrame &frame,
                                                   const HeightField *heights, double startHeight);

/*!
 * \brief Owner 2026-12-10 (P6): the cell of the 2D mesh layer \p layer (drawn alone, without
 *        results) whose bed the ray through \p pixel meets. GUI thread.
 * \param metersPerUnit Meters per mesh length unit (GlobeView::meshMetersPerUnit), the bed's.
 */
[[nodiscard]] std::optional<MeshPick> pickMeshCell(const SWMM2DMeshLayer &layer,
                                                   const CameraView &view, const QPointF &pixel,
                                                   const GeoFrame &frame,
                                                   const HeightField *heights, double startHeight,
                                                   double metersPerUnit);

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_MESHPICK_H
