/**
 * @file      surfacekind.h
 * @brief     3D globe viewer: what the ground under the model is made of.
 * @details   The document chooses its Ground (TerrainDisplayModel::heightSource). The displayed
 *            surface (HeightField) reports the kind that is really there: the terrain when its
 *            tiles are set, else a 2D mesh's bed, else the flat plane at the datum (the lowest
 *            displayed elevation). The globe view publishes that kind to the document's
 *            TerrainDisplayModel.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_SURFACEKIND_H
#define OPENSWMMVIS_SCENE_SURFACEKIND_H

namespace openswmmvis::scene
{

/*! \brief What the surface under the model is made of. */
enum class SurfaceKind : int {
    Terrain = 0,  ///< The active terrain's height tiles.
    Mesh = 1,     ///< A 2D mesh's bed; the datum outside it.
    Reference = 2 ///< The reference plane at the datum: no ground.
};

/*!
 * \brief Mesh drape (owner 2026-12-09): where the 3D view puts a 2D mesh and what lies on it (the
 *        View tab's 2D mesh combo). Explicit (owner 2026-12-10): no automatic choice.
 */
enum class MeshPlacement : int {
    Draped = 0, ///< On the ground (the terrain, else the plane); never cut by it.
    AtBed = 1,  ///< At the mesh's bed elevations, a terrain or not.
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_SURFACEKIND_H
