/**
 * @file      surfacekind.h
 * @brief     3D globe viewer: what the ground under the model is made of.
 * @details   The displayed surface (HeightField) resolves one kind from what the document has:
 *            the terrain when a DEM is active, else a 2D mesh's bed, else the reference plane at
 *            the datum (the lowest displayed elevation). The globe view publishes the resolved
 *            kind to the document's TerrainDisplayModel, which the toolbars read.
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
 *        View tab's Mesh combo).
 */
enum class MeshPlacement : int {
    Automatic = 0, ///< Draped on a terrain; at the bed without one.
    Draped = 1,    ///< Painted on the ground (the terrain, else the plane); never cut by it.
    AtBed = 2,     ///< At the mesh's bed elevations, a terrain or not.
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_SURFACEKIND_H
