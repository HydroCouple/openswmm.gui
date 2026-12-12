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
    double minHeight = 0.0; ///< Relative to midHeight, the slab margin in.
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
    quint32 firstTriangle = 0;         ///< Its first entry in order.
    quint32 triangleCount = 0;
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
    static constexpr quint32 kMaxCells = 0xffffffu; ///< The cell's 24 bits in a triangle word.
    static constexpr int kTexelsPerLeaf = 16;       ///< RGBA32F texels per leaf on the GPU.
    static constexpr int kWordsPerTriangle = 8;     ///< Two RGBA32UI texels per triangle.

    quint64 revision = 0;
    quint64 geomRevision = 0;
    int cellCount = 0;
    std::size_t triangles = 0; ///< The topology's display triangles (the tables' index).
    double originX = 0.0;      ///< Scene coordinates minus this are the tables' x.
    double originY = 0.0;
    Vec3d anchor; ///< World the leaves' anchors are given from on the GPU.
    std::vector<float>
        vertexXY; ///< Two per vertex, scene minus the origin; padded to an even count.
    /// kWordsPerTriangle per triangle: v0, v1, v2, cell | mask << 26; then the edges opposite
    /// each corner in the topology's wireframe order (MeshColorsSnapshot::edgeColors' index;
    /// kNoMeshEdge for none, a quad's diagonal), 0.
    std::vector<quint32> triangleWords;
    std::vector<MeshLocatorLeaf> leaves;
    std::vector<quint32> order;      ///< The triangles in leaf order (CPU; the GPU reads bins).
    std::vector<quint32> bins;       ///< Two per bin: offset into candidates, count.
    std::vector<quint32> candidates; ///< Triangle indices.
    /// CPU: a grid over the mesh's box naming the leaves whose boxes touch each cell, for
    /// locateMeshCell(); leafGridBins are (offset, count) into leafGridLeaves.
    int leafGridSize = 0;
    double leafGridMinX = 0.0;
    double leafGridMinY = 0.0;
    double leafGridStepX = 1.0;
    double leafGridStepY = 1.0;
    std::vector<quint32> leafGridBins;
    std::vector<quint32> leafGridLeaves;

    /*! \brief The bytes the GPU tables take (the textures' texels, unpadded). */
    [[nodiscard]] std::size_t gpuBytes() const;
};

/*!
 * \brief Builds the locator of \p topology in \p frame; \p relief gives the exaggeration and
 *        base the bed is displayed with, null for the bed as is. The terrain is never read.
 *        Null when the topology has no triangles.
 */
[[nodiscard]] std::shared_ptr<const MeshLocatorSnapshot>
buildMeshLocator(const MeshTopology &topology, const GeoFrame &frame, const HeightField *relief);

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
