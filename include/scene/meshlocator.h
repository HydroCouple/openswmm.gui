/**
 * @file      meshlocator.h
 * @brief     Scalability S2: a 2D mesh's per-pixel cell locator, the static structure a
 *            fragment uses to find the display triangle under a ground point by its XY alone.
 * @details   Built once per geometry from the MeshTopology (plan: on a worker). The triangles are
 *            sorted along a Morton curve of their centroids and cut into leaves of at most
 *            kLeafTriangles that span at most kLeafExtent scene units, so a leaf's frame (an
 *            affine map between world positions near the leaf and scene x, y, displayed height,
 *            fitted at its center and the middle of its bed's heights) holds to millimeters on
 *            the globe. The tables depend on the geometry and the relief (exaggeration, base),
 *            never on the terrain: the displayed ground's height band under each leaf, which
 *            the box must span, comes apart from the terrain tiles cached when it is asked for
 *            (buildMeshLocatorBands), so a tile landing rewrites bands, not tables. Each leaf
 *            carries a
 *            kGrid x kGrid grid over its box, every bin naming the triangles whose boxes touch
 *            it (candidates). The renderer (MeshPass::setLocator) draws one box per leaf
 *            (mesh_locate.vert) and each fragment reads the ground under its pixel, takes it into
 *            the leaf's frame, walks its bin and keeps the first triangle that contains the point,
 *            then shades the cell as the prism decal did (mesh_locate.frag): the cost follows the
 *            pixels, not the mesh, and the cell is the true one at every zoom. locateMeshCell()
 *            is the same search on the CPU, for the tests.
 *            Slice D (owner 2026-12-12, table locality): everything a pixel reads while it
 *            searches is its leaf's own and contiguous: the records lie in leaf order, one texel
 *            each, naming their vertices and edges by 16-bit leaf-local ids into the leaf's own
 *            vertex entries (leafVertexXY) and edge table (leafTables); the candidates are
 *            leaf-local record indices. A far view's pixels then read a few kilobytes per leaf,
 *            not 32 bytes scattered over the whole mesh per candidate, and the tables take about
 *            a quarter less memory.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_MESHLOCATOR_H
#define OPENSWMMVIS_SCENE_MESHLOCATOR_H

#include "scene/scenemath.h"

#include <QtGlobal>

#include <array>
#include <cstddef>
#include <memory>
#include <vector>

namespace openswmmvis::scene
{

class GeoFrame;
class HeightField;
struct MeshTopology;

/*!
 * \struct MeshLocatorLeaf
 * \brief One leaf: its box in scene coordinates (relative to the snapshot's origin), its height
 *        band, and its frame: world = anchor + toWorld * (x - centerX, y - centerY, h - midHeight)
 *        with fromWorld its inverse. Heights are displayed heights (the bed exaggerated about
 *        the base), meters: midHeight the middle of the leaf's bed heights, the band the bed's
 *        with the slab margin (the ground's band comes with MeshLocatorBands).
 */
struct MeshLocatorLeaf {
    double centerX = 0.0;
    double centerY = 0.0;
    double halfX = 0.0;
    double halfY = 0.0;
    double midHeight = 0.0;
    double minHeight = 0.0; ///< Relative to midHeight, the slab margin in (S4c: and the far grid).
    double maxHeight = 0.0; ///< Relative to midHeight, the slab margin in.
    double slab = 0.0;      ///< The margin the band reaches past the ground, meters.
    double lonMin = 0.0;    ///< The box's geographic bounds, degrees (the bands).
    double lonMax = 0.0;
    double latMin = 0.0;
    double latMax = 0.0;
    Vec3d anchor;                      ///< World at (centerX, centerY, midHeight).
    std::array<double, 9> toWorld{};   ///< Column-major: columns are world per x, y, h.
    std::array<double, 9> fromWorld{}; ///< Row-major rows of the inverse.
    quint32 firstBin = 0;              ///< Its first (offset, count) bin in bins.
    quint32 firstTriangle = 0;         ///< Its first record (triangleWords, leafTables).
    quint32 triangleCount = 0;
    quint32 firstVertex = 0; ///< Slice D: its first vertex entry in leafVertexXY.
    quint32 vertexCount = 0;
    quint32 firstEdge = 0; ///< Slice D: its edge table's first entry in leafTables.
    quint32 edgeCount = 0;
    /// S3 (2026-12-12): where its vertex entries' topology vertex ids start in leafTables (one
    /// per entry, from its firstVertex): the vertex depths' index on the GPU.
    quint32 firstVertexId = 0;
    /// S4 (2026-12-12, the mesh at its bed): where its vertex entries' displayed bed heights
    /// about midHeight start in leafTables (one float's bits per entry, from its firstVertex):
    /// the bed's own depth is drawn from the tables (mesh_bed.vert), nothing per triangle.
    quint32 firstHeight = 0;
    /// S4c (2026-12-12, the far level of detail at the bed): its own triangles' longest edge (a
    /// quad's diagonal included), scene units.
    double longestEdge = 0.0;
    /// S4c: how far under the true bed its far grid's surface may lie anywhere in its box,
    /// displayed meters (the grid lies under the bed everywhere in its box, so it never hides a
    /// neighbor's true triangles); -1 when the leaf has no far grid (a node off the mesh, or a
    /// cell on the mesh's rim, where the true skirt stands). A leaf draws far only if every leaf
    /// meeting its box has a grid (MeshPass).
    double gridTolerance = -1.0;
    /// S4c: where its far grid's kFarGrid x kFarGrid displayed heights about midHeight (float
    /// bits, row by row from the box's low corner) start in leafTables.
    quint32 firstGrid = 0;
    /// S4c: how far under the true bed the depth over its cells may lie where far grids draw
    /// (each with walls along its box, so a ray inside a box with a grid stays over that grid):
    /// the largest gridTolerance of the leaves whose boxes meet this one's, its own included; 0
    /// when none has a far grid. The far rule and the locator's bed test take it.
    double depthTolerance = 0.0;
    /// S4c: its meetingLeaves: the leaves whose boxes meet its own (itself included), increasing.
    quint32 firstMeeting = 0;
    quint32 meetingCount = 0;
    /// Seams (owner 2026-12-12): its first seamCount vertex entries are the vertices another
    /// leaf uses too, each with its one place in seamPoints (from its firstSeam).
    quint32 firstSeam = 0;
    quint32 seamCount = 0;
    /// Seams: the farthest its frame (as the GPU takes it) puts a seam point from its own
    /// entry's x or y, scene units: its box and its bins take that much more.
    double seamSlack = 0.0;
    /// Rim walls (G-D2b R, 2026-12-16): its walls, one per mesh edge on the rim (one valid
    /// triangle in the whole mesh has it; a quad's diagonal is none) of its triangles, two words
    /// each in leafTables from firstWall: the edge's two leaf-local entries (a | b << 16, both
    /// seam entries: a rim vertex has its one place) and the triangle's cell. The near leaves at
    /// their bed draw them from those places down to their feet (mesh_bed.vert), so the bed's
    /// edge and its skirt share their corners to the bit.
    quint32 firstWall = 0;
    quint32 wallCount = 0;
    /// Rim walls: its first wall's index among all leaves' walls; wall j's two feet are wallFeet
    /// entries 2 (firstWallIndex + j) and the next.
    quint32 firstWallIndex = 0;
};

/*!
 * \struct MeshLocatorSnapshot
 * \brief The locator's tables, ready to upload; one revision per build.
 */
struct MeshLocatorSnapshot {
    static constexpr int kGrid = 16;             ///< Bins along a leaf's edge.
    static constexpr int kLeafTriangles = 1024;  ///< Most triangles in a leaf.
    static constexpr double kLeafExtent = 300.0; ///< Widest leaf box, scene units.
    static constexpr quint32 kNoTriangle = 0xffffffffu;
    static constexpr quint32 kMaxCells = 0xffffffu;  ///< The cell's 24 bits in a triangle word.
    static constexpr int kTexelsPerLeaf = 16;        ///< RGBA32F texels per leaf on the GPU.
    static constexpr int kWordsPerTriangle = 4;      ///< One RGBA32UI texel per record (Slice D).
    static constexpr quint32 kNoLocalEdge = 0xffffu; ///< A record's edge slot with no edge.
    static constexpr quint32 kMaxLeafEntries = 0xffffu; ///< Leaf-local ids are 16 bits.
    static constexpr int kFarGrid = 9;                  ///< S4c: nodes along a far grid's edge.
    /// S4c: a far grid's triangles: its quads' and its box walls' (two per edge segment).
    static constexpr int kFarGridTriangles =
        2 * (kFarGrid - 1) * (kFarGrid - 1) + 8 * (kFarGrid - 1);

    quint64 revision = 0;
    quint64 geomRevision = 0;
    int cellCount = 0;
    std::size_t triangles = 0; ///< The topology's display triangles (MeshPass::locatorFitsMesh).
    double originX = 0.0;      ///< Scene coordinates minus this are the tables' x.
    double originY = 0.0;
    Vec3d anchor; ///< World the leaves' anchors are given from on the GPU.
    /// Slice D: the leaves' own vertex entries, two floats each (scene minus the origin), each
    /// leaf's from its firstVertex; padded to an even count (two entries per RGBA32F texel).
    std::vector<float> leafVertexXY;
    /// Slice D: one record per located triangle, in leaf order (records()), kWordsPerTriangle
    /// words: v0 | v1 << 16, v2 | e0 << 16, e1 | e2 << 16, cell | diagonal mask << 24. v is a
    /// leaf-local vertex entry, e a leaf-local edge (kNoLocalEdge for none: a quad's diagonal)
    /// opposite the corner, resolved to the topology's wireframe edge index
    /// (MeshColorsSnapshot::edgeColors') through the leaf's edge table in leafTables.
    std::vector<quint32> triangleWords;
    std::vector<MeshLocatorLeaf> leaves;
    /// Slice D: [0, records()) the topology's triangle index of each record (the fields'
    /// textures keep the topology's order); then each leaf's edge table from its firstEdge;
    /// S3: then each leaf's vertex entries' topology vertex ids from its firstVertexId; S4: then
    /// each leaf's vertex entries' displayed heights about its midHeight (float bits) from its
    /// firstHeight; S4c: then each leaf's far grid (kFarGrid x kFarGrid float bits) from its
    /// firstGrid.
    std::vector<quint32> leafTables;
    std::vector<quint32> bins; ///< Two per bin: offset into candidates, count.
    /// Leaf-local record indices (the record is the leaf's firstTriangle plus it); padded to
    /// an even count (two per R32UI texel).
    std::vector<quint16> candidates;
    /// CPU: a grid over the mesh's box naming the leaves whose boxes touch each cell, for
    /// locateMeshCell(); leafGridBins are (offset, count) into leafGridLeaves.
    int leafGridSize = 0;
    double leafGridMinX = 0.0;
    double leafGridMinY = 0.0;
    double leafGridStepX = 1.0;
    double leafGridStepY = 1.0;
    std::vector<quint32> leafGridBins;
    std::vector<quint32> leafGridLeaves;
    std::vector<quint32> meetingLeaves; ///< S4c: each leaf's meeting leaves, from its firstMeeting.
    quint64 farGridTested = 0;          ///< Step B: neighbors' triangles the far grids box-tested.
    quint64 farGridClips = 0;           ///< Step B: edges the far grids clipped, each once a leaf.
    quint64 orderAreas = 0;             ///< Step A: areas the bins' order took.
    quint64 orderClipSides = 0;         ///< Step A: sides those areas clipped.
    /// Seams (owner 2026-12-12): each leaf's seam entries' places, four floats each (world about
    /// the anchor, then 0), from its firstSeam. A leaf's frame, a linearization about its
    /// center, puts its copy of a seam vertex up to millimeters from its neighbor's, and the bed
    /// cracked along the seam; the first leaf using the vertex places it, cast to float once, so
    /// every leaf draws it at the same bits and their triangles meet.
    std::vector<float> seamPoints;
    /// Rim walls (G-D2b R): each wall's two feet (its edge's first entry, then its second), four
    /// floats each (world about the anchor, then the wall's bed side): the rim vertex at the base
    /// height, the old skirt's foot, placed once per vertex, so walls meeting at a corner share
    /// their foot. The side: +1 where the bed (the triangle's third vertex) lies along
    /// cross(top b - top a, feet - tops), -1 opposite (mesh_locate.frag's forward paint leaves a
    /// wall's inner face to the bed that hides it).
    std::vector<float> wallFeet;
    /// C-6 M2 (2026-12-25): a slim copy (slimMeshLocator): the leaves and counts the frames read,
    /// no tables. It stands for the whole locator of its revision once the GPU holds its tables,
    /// and is never uploaded.
    bool slim = false;
    bool slimWalls = false; ///< C-6 M2: a slim copy's whole locator had rim walls (hasWalls()).

    /*! \brief Whether there are rim walls: wallFeet holds their feet, or a slim copy's whole
     *         locator held some. */
    [[nodiscard]] bool hasWalls() const { return slim ? slimWalls : !wallFeet.empty(); }
    /*! \brief The bytes the GPU tables take (the textures' texels, unpadded). */
    [[nodiscard]] std::size_t gpuBytes() const;
    /*! \brief The records: the located triangles, in leaf order. */
    [[nodiscard]] std::size_t records() const
    {
        return triangleWords.size() / std::size_t(kWordsPerTriangle);
    }
    /*! \brief The topology's triangle index of record \p record. */
    [[nodiscard]] quint32 topologyTriangle(std::size_t record) const { return leafTables[record]; }
};

/*!
 * \brief Builds the locator of \p topology in \p frame; \p relief gives the exaggeration and
 *        base the bed is displayed with, null for the bed as is. The terrain is never read.
 *        Null when the topology has no triangles.
 */
[[nodiscard]] std::shared_ptr<const MeshLocatorSnapshot>
buildMeshLocator(const MeshTopology &topology, const GeoFrame &frame, const HeightField *relief);

/*!
 * \brief C-6 M2 (2026-12-25): a slim copy of \p locator, of the same revision: its scalars, leaves
 *        and meeting leaves, no tables (MeshLocatorSnapshot::slim).
 */
[[nodiscard]] std::shared_ptr<const MeshLocatorSnapshot>
slimMeshLocator(const MeshLocatorSnapshot &locator);

/*!
 * \brief Morton sort (2026-12-19): reorders \p order, triangle ids in ascending order, by their
 *        \p keys (keys[t] for triangle t), ties by id: the order of a stable sort by key. A
 *        radix sort on the key's bytes (the Morton phase of a 10M-cell build).
 */
void sortByMortonKey(std::vector<quint32> &order, const std::vector<quint32> &keys);

/*!
 * \struct MeshLocatorBands
 * \brief Per leaf of a locator, the band of displayed ground heights its box must span, about
 *        the leaf's midHeight: from the terrain tiles cached when built, the plane's base
 *        height, or the bed (buildMeshLocatorBands). A tile landing rebuilds the bands alone.
 */
struct MeshLocatorBands {
    quint64 revision = 0;        ///< New for every build.
    quint64 locatorRevision = 0; ///< The locator the bands belong to.
    quint64 terrainRevision = 0; ///< The provider's revision() when built (0: no terrain).
    std::vector<float> minMax;   ///< Two per leaf: min, max about the leaf's midHeight.
};

/*!
 * \brief The bands of \p locator's leaves under \p relief: with a terrain, from the deepest
 *        cached tile over each part of the leaf (its texels over the leaf's box, as the tiles
 *        are displayed: feathered to the base, exaggerated; the base where a tile is missing or
 *        has no data, as HeightField::heightAt reads them); on the plane, the base; with a mesh
 *        bed, the bed; each with the leaf's slab margin. Thread-safe with the provider
 *        (heightTile is).
 */
[[nodiscard]] std::shared_ptr<const MeshLocatorBands>
buildMeshLocatorBands(const MeshLocatorSnapshot &locator, const HeightField &relief);

/*!
 * \brief The cell under scene point (\p sceneX, \p sceneY) by the locator's own search (the
 *        leaf grid, the leaf's bins, the first containing triangle), -1 outside the mesh; with
 *        \p triangle, the display triangle found.
 */
[[nodiscard]] int locateMeshCell(const MeshLocatorSnapshot &locator, double sceneX, double sceneY,
                                 quint32 *triangle = nullptr);

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_MESHLOCATOR_H
