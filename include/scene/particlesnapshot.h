/**
 * @file      particlesnapshot.h
 * @brief     Particle Tracer (PARTICLE_TRACER_PLAN_2026-12-09.md, 3D): a trace layer's particles
 *            of its current frame as markers in the 3D scene.
 * @details   Built on the GUI thread from ParticleTraceLayer's scene points and frame, placed as
 *            the layer's 3D style asks: on the water at its true level (the followed 2D results'
 *            water levels: the bed plus the depth, as displayed), else on the mesh as it is drawn
 *            (the ground under a draped mesh, else the bed), lifted by the style's height offset. Drawn by ParticlePass as NetworkMarker
 *            instances (mesh_vertex.vert and network_marker.frag), one chunk per anchor cell as
 *            the mesh overlays are. Several trace layers' particles share one snapshot. A
 *            trace's release geometry (its "Release geometry" row) is placed the same way: its
 *            points as rings, its lines and outlines as pieces on the surface (mesh_streak.vert's
 *            instances, a light casing under each dark line), split at about a cell's side so
 *            they follow it. With its "Concentration" row shown, the cells holding mass fill
 *            their display triangles in their class colors, the corners placed by the same rule
 *            (particle_cells.vert), under the release geometry and the particles.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_PARTICLESNAPSHOT_H
#define OPENSWMMVIS_SCENE_PARTICLESNAPSHOT_H

#include "scene/meshsnapshot.h" // MeshStreakPiece
#include "scene/networksnapshot.h"
#include "scene/scenemath.h"

#include <QtGlobal>

#include <memory>
#include <vector>

class SWMM2DResultsLayer;

namespace openswmmvis::particles
{
class ParticleTraceLayer;
}

namespace openswmmvis::scene
{

class GeoFrame;
class HeightField;
struct WaterLevelsSnapshot;

/*!
 * \struct ParticleCellVertex
 * \brief A corner of a concentration cell's display triangle: particle_cells.vert's vertex.
 */
struct ParticleCellVertex {
    float position[3]; ///< Relative to the chunk anchor.
    quint32 color;     ///< Straight RGBA8, red in the low byte.
};

/*!
 * \struct ParticleChunk
 * \brief Particle markers that share one anchor; NetworkMarker's layout and conventions.
 */
struct ParticleChunk {
    Vec3d anchor;                       ///< World position the offsets are relative to.
    std::vector<NetworkMarker> markers; ///< Only fill, outline, size, outlineWidth, shape read.
    std::vector<MeshStreakPiece> releaseCasing; ///< Under releaseLines, piece for piece.
    std::vector<MeshStreakPiece> releaseLines;  ///< Release lines and outlines.
    std::vector<NetworkMarker> releasePoints;   ///< Release points as rings, under the particles.
    std::vector<ParticleCellVertex> cells;      ///< Concentration triangles, three corners each.
};

/*!
 * \struct ParticlesSnapshot
 * \brief The particles the shown trace layers draw at their current frames.
 */
struct ParticlesSnapshot {
    std::vector<ParticleChunk> chunks;
    int count = 0;         ///< Particle markers in all chunks.
    int releasePieces = 0; ///< Release line pieces in all chunks (each with its casing).
    int releasePoints = 0; ///< Release point rings in all chunks.
    int cellTriangles = 0; ///< Concentration triangles in all chunks.
    int unplaced = 0;      ///< Particles with no finite place in the frame (left out).
    quint64 revision = 0;  ///< New for every build.
};

/*!
 * \brief The particles of \p layers (each shown, its row shown), placed for the view: on the
 *        display triangle of the particle's cell in its followed 2D results (the nearest when it
 *        lies just outside). With the layer's surface on the water, where \p water (the levels
 *        the water pass draws of \p waterOf, given while its row shows) has the corners wet and
 *        the depth reaches the water row's minimum, at the water's true level: the bed plus the
 *        depth, as displayed (\p relief's exaggeration), whatever the mesh placement (owner
 *        2026-12-09, as the water, its arrows and its streaks). Otherwise on the mesh as drawn
 *        (meshDisplayedHeight at the interpolated bed: the ground under the particle while the
 *        mesh lies on it, else the bed). Then lifted by the style's height offset (display
 *        meters). A particle with no bed
 *        under it stands on the terrain, or on the datum. Stranded particles are left out when
 *        the style hides them. With the trace's release row shown, its release geometry, placed
 *        by the same rule and lifted by the same offset; with its concentration row shown, the
 *        display triangles of the cells it colors, their corners placed so too.
 * \param relief The view's height field: the terrain and the display's exaggeration.
 */
[[nodiscard]] std::shared_ptr<const ParticlesSnapshot> buildParticlesSnapshot(
    const std::vector<const openswmmvis::particles::ParticleTraceLayer *> &layers,
    const GeoFrame &frame, const HeightField *relief, const SWMM2DResultsLayer *waterOf = nullptr,
    const WaterLevelsSnapshot *water = nullptr);

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_PARTICLESNAPSHOT_H
