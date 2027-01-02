/**
 * @file      meshsnapshot.h
 * @brief     What the 3D mesh pass draws of a 2D mesh: its display triangles as immutable vertex
 *            arrays standing on the bed, and the mesh's boundary.
 * @details   3D globe viewer P5 sub-plan, P5.1 (model side). The renderer never reads a live
 *            layer; it receives shared_ptr<const ...> snapshots built from SWMM2DResultsLayer's
 *            scene cache, the same display fan the 2D renderer paints (one triangle per triangle
 *            cell, two per quad on the engine's diagonal). Vertices are non-indexed (plan P0.4: 16
 *            bytes each, three per triangle) as float offsets from a per-chunk anchor (plan
 *            section 4.6): a chunk lies in one cell of GeoFrame::kAnchorSpan and holds at most
 *            kMaxMeshChunkVertices vertices. The cell's values and colors travel separately
 *            (P5.2), so a time step changes no geometry.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_MESHSNAPSHOT_H
#define OPENSWMMVIS_SCENE_MESHSNAPSHOT_H

#include "layers/fastsurfacevalues.h" // S3: the values on the GPU
#include "scene/edgewalk.h"           // EdgeWalk, MeshEdgeIndex, kNoMeshEdge
#include "scene/networksnapshot.h"    // NetworkMarker
#include "scene/scenemath.h"

#include <QColor>
#include <QPointF>
#include <QRectF>
#include <QRgb>
#include <QString>
#include <QVector>
#include <QtGlobal>

#include <array>
#include <limits>
#include <memory>
#include <vector>

class SWMM2DMeshLayer;
class SWMM2DResultsLayer;
class SpatialReferenceSystem;

namespace OpenSWMM::Render
{
class ClassificationColorSampler;
}

namespace OpenSWMM::Render
{
struct FlowParticleFrame;
class FlowStreakStyle;
} // namespace OpenSWMM::Render

namespace openswmmvis::scene
{

class GeoFrame;
class HeightField;
struct MeshTopology;

/*! \brief Most vertices in one chunk: one upload and one draw each. */
inline constexpr std::size_t kMaxMeshChunkVertices = 65536;
/*! \brief Bits of MeshVertex::packed that hold the cell index. */
inline constexpr quint32 kMeshCellBits = 24;
/*! \brief Largest cell index a vertex can name: 16,777,215. Cells past it are not drawn. */
inline constexpr quint32 kMaxMeshCells = (1u << kMeshCellBits) - 1u;
/*! \brief Shift of the triangle corner (0, 1, 2) in MeshVertex::packed. */
inline constexpr quint32 kMeshCornerShift = 24;
/*! \brief Shift of the diagonal mask in MeshVertex::packed. */
inline constexpr quint32 kMeshDiagonalShift = 26;
/*! \brief Phase D: MeshVertex::triangle's value on a skirt wall (no display triangle). */
inline constexpr quint32 kNoMeshTriangle = 0xffffffffu;

/*!
 * \brief Packs a vertex's cell, its corner in its triangle and the triangle's diagonal mask.
 * \param diagonalMask Bit k set: the edge opposite corner k is a quad's diagonal, not a mesh edge.
 */
[[nodiscard]] constexpr quint32 packMeshVertex(quint32 cell, quint32 corner, quint32 diagonalMask)
{
    return (cell & kMaxMeshCells) | ((corner & 3u) << kMeshCornerShift) |
           ((diagonalMask & 7u) << kMeshDiagonalShift);
}
/*! \brief The cell index of a packed vertex. */
[[nodiscard]] constexpr quint32 meshCellOf(quint32 packed)
{
    return packed & kMaxMeshCells;
}
/*! \brief The corner (0, 1, 2) of a packed vertex in its triangle. */
[[nodiscard]] constexpr quint32 meshCornerOf(quint32 packed)
{
    return (packed >> kMeshCornerShift) & 3u;
}
/*! \brief The diagonal mask of a packed vertex's triangle. */
[[nodiscard]] constexpr quint32 meshDiagonalMaskOf(quint32 packed)
{
    return (packed >> kMeshDiagonalShift) & 7u;
}

/*!
 * \struct MeshVertex
 * \brief One corner of one display triangle: the vertex layout of mesh_cells.vert.
 * \details The position is the bed (exaggerated as the terrain is) relative to the chunk anchor.
 *          The packed word names the cell, the corner (so the shader can build barycentric
 *          coordinates for the edges) and which edges of the triangle are a quad's diagonal; the
 *          three vertices of a triangle carry the same mask. C6b: the triangle's three edges in
 *          MeshSnapshot::edgeSlopes' order (the layer's wireframe order), edges[k] opposite
 *          corner k (the edge the k-th barycentric coordinate is 0 on), kNoMeshEdge for a
 *          diagonal or a skirt wall; the same three on a triangle's vertices. Phase D: the
 *          display triangle (MeshTopology's index, MeshFieldsSnapshot's) whose corner it is, so
 *          the fields' corner values are fetched for it; kNoMeshTriangle on a skirt wall.
 */
struct MeshVertex {
    float position[3] = {0.0f, 0.0f, 0.0f}; ///< Relative to the chunk anchor.
    quint32 packed = 0;                     ///< packMeshVertex(cell, corner, diagonalMask).
    quint32 edges[3] = {kNoMeshEdge, kNoMeshEdge, kNoMeshEdge}; ///< Per corner, opposite.
    quint32 triangle = kNoMeshTriangle;                         ///< Phase D: its triangle.
};
static_assert(sizeof(MeshVertex) == 32, "mesh_cells.vert reads 32-byte vertices");

/*!
 * \struct MeshChunk
 * \brief The triangles that share one anchor: whole triangles, three vertices each, at most
 *        kMaxMeshChunkVertices.
 */
struct MeshChunk {
    Vec3d anchor;                     ///< World position the offsets are relative to.
    std::vector<MeshVertex> vertices; ///< Three per triangle, corners 0, 1, 2 in order.
};

/*!
 * \struct MeshSnapshot
 * \brief A 2D mesh, ready to upload; one revision per build.
 */
struct MeshSnapshot {
    std::vector<MeshChunk> chunks;
    /*!
     * \brief P5.3 (R1): the skirt, chunked like the cells: a wall from every boundary edge down
     *        (or up) to the base height, two triangles each, in the adjacent cell's index with
     *        every edge masked, so it takes that cell's color and draws no edge lines. It closes
     *        the gap between the mesh standing at its bed and the ground around the footprint.
     */
    std::vector<MeshChunk> skirt;
    int cellCount = 0; ///< The layer's cells; MeshVertex::packed indexes them.
    /// Phase D: the display triangles (MeshTopology's); MeshVertex::triangle indexes them.
    std::size_t triangles = 0;
    /*!
     * \brief C6b: the mesh's edges in the layer's wireframe order (the mesh layer's
     *        m_sceneEdges, the results layer's m_sceneEdges: each cell's polygon edges in cell
     *        order, the first writer keeping a shared edge), each one's slope, bed difference
     *        over length, as a share of the steepest edge's (0 to 1; all 0 on a level mesh).
     *        MeshVertex::edges index it; the edge textures take one texel per entry.
     */
    std::vector<float> edgeSlopes;
    /*!
     * \brief The mesh's boundary: each loop the world positions (at the bed) of the vertices
     *        along a closed run of edges that belong to one triangle only, the last joined to the
     *        first. For the skirt and the terrain mask (P5.3).
     */
    std::vector<std::vector<Vec3d>> boundaryLoops;
    /*! \brief The same loops in the canvas CRS (y up), for the terrain mask (P5.3). */
    std::vector<std::vector<QPointF>> boundaryLoopsCanvas;
    quint64 revision = 0;     ///< New for every build.
    quint64 geomRevision = 0; ///< SWMM2DResultsLayer::geomRevision the geometry came from.
    /*! \brief The mean of the placed vertices' heights as shown (exaggerated): the first guess of
     *         a pick's bed height where no terrain is under the pixel (P5.4, R8). */
    double meanHeight = 0.0;
    /*! \brief Owner 2026-12-10: the mesh lies on the ground (HeightField::meshOnGround in the
     *         globe frame): its vertices stand on the displayed terrain, and it has no skirt. */
    bool onGround = false;
    /*! \brief S4 (2026-12-12): built without triangles (meshBuiltWithoutTriangles) at its bed
     *         under any Ground (the mesh-bed Ground's default placement included): the pass draws
     *         the bed's depth from the locator's tables (mesh_bed.vert) and the locator paints the
     *         cells on it. False on the ground, whose depth the tiles draw. */
    bool ownDepth = false;
    /*!
     * \brief Owner 2026-12-10 (selected vertices and edges in 3D): every vertex of the topology
     *        where the cells stand (vertexPlaced: it could be placed; an unplaced one keeps
     *        zeros), where the mesh layer's highlighted vertices are marked.
     */
    std::vector<Vec3d> vertexWorld;
    std::vector<char> vertexPlaced;
    /*!
     * \brief Owner 2026-12-10: per cell, its polygon edges' indices in the wireframe order
     *        (edgeSlopes', MeshSelectionSnapshot::edgeFlags'), slot e the edge
     *        mesh::edgeEndpoints names (the mesh layer's highlightedEdges slots: mesh::slotCell,
     *        mesh::slotLocal); kNoMeshEdge for a triangle's fourth slot and an edge not filed.
     */
    std::vector<std::array<quint32, 4>> cellEdges;

    /*! \brief Number of cell vertices over every chunk (three per triangle); not the skirt's. */
    [[nodiscard]] std::size_t vertexCount() const;
};

/*!
 * \struct MeshColorsSnapshot
 * \brief What the cells show this step (P5.2, R2, R3): one straight RGBA8 per cell, red in the
 *        lowest byte, alpha 0 where nothing is drawn (dry, below the range without a below color,
 *        or no visible fill row). Resolved on the GUI thread by the 2D renderer's rules for every
 *        visible fill row in paint order, so a step changes this snapshot only, never the geometry.
 *        Owner 2026-12-12: a layer's own opacity (the layer tree's column) scales what its rows
 *        painted, as 2D's layer item does; the results layer's rows over the mesh layer's.
 */
struct MeshColorsSnapshot {
    std::vector<quint32> colors; ///< One per cell of the MeshSnapshot with the same cellCount.
    int cellCount = 0;           ///< The cells the colors were built for.
    int time = -1;               ///< The results' current time index when built; -1 for a mesh.
    quint64 frameRevision = 0;   ///< SWMM2DResultsLayer::frameRevision when built.
    quint64 revision = 0;        ///< New for every build.
    /// S3 (2026-12-12): a flat pass of the results (the cell depth fill, the flat contour bands,
    /// a scalar row's cells) was painted in: the colors change with the step. False when every
    /// per-step display is drawn from the values on the GPU (buildMeshColors's valuesOnGpu), so
    /// a step leaves them as they are.
    bool stepsWithTime = false;
    /*!
     * \brief P5.5: the mesh edges over the cells, from the topmost visible edge row (the
     *        results layer's, else the mesh layer's): its line width in logical pixels, 0 when
     *        no row draws edges.
     */
    double edgeWidth = 0.0;
    QColor edgeColor; ///< The row's straight color with its opacity applied; invalid for none.
    /*!
     * \brief C6b: each edge's own stroke where the row's edges differ along the mesh, as 2D
     *        draws them: the mesh layer's edges colored by an attribute (the scheme, the
     *        palette, the no-data color) or sized by one (widthMinPx to widthMaxPx along the
     *        key's range). One straight RGBA8 at the row's opacity and one width in logical
     *        pixels per edge of the MeshSnapshot the colors were built with (buildMeshColors's
     *        geometry), alpha 0 for an edge not drawn (a hidden category). Empty when every
     *        edge draws edgeWidth in edgeColor, or slopeStrokes says how each draws.
     */
    std::vector<quint32> edgeColors;
    std::vector<float> edgeWidths;
    /*!
     * \brief S5e E3'(b) (2026-12-14): 2D's slope emphasis, drawn by the shader from the
     *        geometry's edge slopes (MeshSnapshot::edgeSlopes, uploaded with it) instead of
     *        edgeColors and edgeWidths: an edge steeper than split (edgeSlopes[e] > split) takes
     *        wideColor and wideWidth, every other edge thinColor and thinWidth (straight RGBA8
     *        at the row's opacity; logical pixels). Off where no slope emphasis draws.
     */
    struct SlopeStrokes {
        bool on = false;
        float split = 0.0f;
        quint32 thinColor = 0;
        quint32 wideColor = 0;
        float thinWidth = 0.0f;
        float wideWidth = 0.0f;
    } slopeStrokes;
};

/*!
 * \struct MeshMarkerChunk
 * \brief Vertex markers that share one anchor (P5.8a); NetworkMarker's layout and conventions.
 */
struct MeshMarkerChunk {
    Vec3d anchor;                       ///< World position the offsets are relative to.
    std::vector<NetworkMarker> markers; ///< Only fill, outline, size, outlineWidth, shape read.
};

/*!
 * \struct MeshSelectionSnapshot
 * \brief Which cells are highlighted (P5.2, R8): the layer's highlightedCells as one flag per cell.
 *        Owner 2026-12-10: and a 2D mesh layer's highlighted edges and vertices (the edge, vertex
 *        and boundary condition tools' picks), as 2D highlights them.
 */
struct MeshSelectionSnapshot {
    std::vector<quint8> flags; ///< One per cell; bit 0: selected.
    int cellCount = 0;
    int selectedCount = 0;
    /// One per edge of the MeshSnapshot the selection was built with (its cellEdges); bit 0:
    /// selected. Empty when built without the geometry.
    std::vector<quint8> edgeFlags;
    int selectedEdges = 0;
    /// The highlighted vertices as markers at the geometry's vertex positions, in 2D's highlight
    /// look (a cyan diamond); drawn with the vertex rows' (mergeMeshVertices).
    std::vector<MeshMarkerChunk> vertexMarkers;
    int selectedVertices = 0;
    /*!
     * \brief Owner 2026-12-12 (the boundary conditions and coupled cells in 3D, as 2D's pass 2b
     *        and its coupled cells draw them): a shown 2D mesh layer's coupled cells in flags
     *        (bit 1) and its ring in edgeFlags (bits 1-3, the code): 1-6 a boundary condition
     *        type, drawn in its color and width at every zoom, wireframe or not; 7 a boundary
     *        Wall edge, drawn in the Wall color where the wireframe draws (its width). The
     *        palette by code (0 unused): straight RGBA8 at the BC row's opacity and the layer's
     *        (alpha 0: not drawn), widths in logical pixels (the Wall's 0: the wireframe's).
     */
    std::array<quint32, 8> ringColors{};
    std::array<float, 8> ringWidths{};
    int ringEdges = 0;                  ///< Edges with a ring code.
    quint32 coupledFill = 0;            ///< The coupled cells' fill, as ringColors.
    quint32 coupledOutline = 0;         ///< Their outline (the cell's polygon), as ringColors.
    float coupledOutlineWidthPx = 0.0f; ///< Logical pixels.
    int coupledCells = 0;               ///< Cells with bit 1.
    quint64 revision = 0;               ///< New for every build.
};

/*!
 * \struct WaterVertex
 * \brief P5.7: one corner of one display triangle of the water surface: mesh_water.vert's layout.
 * \details The position is the bed as the cells stand (exaggerated as the terrain is) relative to
 *          the chunk anchor; the shader raises it by the vertex's depth from the levels.
 */
struct WaterVertex {
    float position[3] = {0.0f, 0.0f, 0.0f}; ///< Relative to the chunk anchor.
    quint32 vertex = 0;                     ///< The mesh vertex: its texel in the levels.
};
static_assert(sizeof(WaterVertex) == 16, "mesh_water.vert reads 16-byte vertices");

/*!
 * \struct WaterChunk
 * \brief The water triangles that share one anchor (as MeshChunk), with what the shader needs to
 *        raise them and to place the ripples.
 */
struct WaterChunk {
    Vec3d anchor;   ///< World position the offsets are relative to.
    Vec3d up;       ///< The frame's up at the anchor: the surface rises along it.
    QPointF planar; ///< The anchor in the snapshot's planar frame: meters east and north.
    std::vector<WaterVertex> vertices; ///< Three per triangle.
};

/*!
 * \struct WaterSnapshot
 * \brief P5.7 (static, per geometry revision): the display triangles the water surface may cover,
 *        every one, ready to upload. Whether a triangle draws, and how high, is the levels'.
 * \details The planar frame is the local east and north at the first chunk's anchor, so a corner's
 *          planar position, chunk.planar + (offset . east, offset . north) x metersPerUnit, is the
 *          same from every chunk that holds its vertex and the ripples run on across chunks.
 */
struct WaterSnapshot {
    std::vector<WaterChunk> chunks;
    Vec3d east;                 ///< The planar frame's east axis, a world unit vector.
    Vec3d north;                ///< Its north axis.
    double metersPerUnit = 1.0; ///< Meters per world unit along the plane: 1 on the globe.
    double heightScale = 1.0;   ///< World height per meter of depth: the relief's exaggeration.
    int vertexCount = 0;        ///< The mesh's vertices: the texels the levels hold.
    quint64 revision = 0;       ///< New for every build.
    quint64 geomRevision = 0;   ///< SWMM2DResultsLayer::geomRevision the geometry came from.
    /// C-6 M2 (2026-12-25): a copy without the chunks' vertices (slimWaterSnapshot), kept once
    /// the GPU holds them; never uploaded.
    bool slim = false;
};

/*! \brief Texels per row of the water levels texture (RGBA32F). */
inline constexpr int kWaterLevelsWidth = 2048;

/*!
 * \struct WaterLevelsSnapshot
 * \brief P5.7 (per step): each mesh vertex's water as four floats, in whole rows of
 *        kWaterLevelsWidth texels: the depth (its level less its bed, meters, negative where the
 *        bed stands above the water beside it; NaN: no water), the flow velocity east and north
 *        (m/s), and 1 where the vertex has water, else 0 (the shader reads this flag, never the
 *        NaN: Metal's fast math may fold isnan away).
 */
struct WaterLevelsSnapshot {
    std::vector<float> texels;
    int vertexCount = 0;       ///< The mesh vertices the texels begin with; the rest are padding.
    int wetCells = 0;          ///< Cells deeper than the layer's dry depth.
    int time = -1;             ///< The results' current time index when built.
    quint64 frameRevision = 0; ///< SWMM2DResultsLayer::frameRevision when built.
    quint64 revision = 0;      ///< New for every build.
    quint64 geomRevision = 0;  ///< S5e: SWMM2DResultsLayer::geomRevision when built.
    double dryDepth = 0.0;     ///< S5e: the layer's dry depth it was built with.
};

/*!
 * \struct WaterStep
 * \brief Scalability S5e (2026-12-13): what the water's levels read of a step, taken on the GUI
 *        thread (captureWaterStep), so a worker builds the levels while the next step comes: each
 *        cell's depth and velocity as its first display triangle carries them, the surface the
 *        layer displays, and the step's keys. Shared read-only; with a fast surface the depths
 *        and the surface are the surface's own (no copy).
 */
struct WaterStep {
    std::shared_ptr<const std::vector<float>> depth; ///< Per cell; null without cells.
    /// The displayed surface (2026-12-27), one of the two: a fast surface's values, or each
    /// display triangle's corner depths (signed; NaN where the layer draws none).
    std::shared_ptr<const FastSurfaceValues> fast;
    std::shared_ptr<const std::vector<std::array<float, 3>>> corners;
    /// Per cell, x and y (scene frame: y down); null where the triangles carry none (all zero).
    std::shared_ptr<const std::array<std::vector<float>, 2>> velocity;
    int time = -1;             ///< The layer's current time index.
    quint64 frameRevision = 0; ///< SWMM2DResultsLayer::frameRevision.
    quint64 geomRevision = 0;  ///< SWMM2DResultsLayer::geomRevision.
    double dryDepth = 0.0;     ///< The layer's dry depth.
};

/*!
 * \struct WaterLook
 * \brief P5.7: how the water pass draws the water: the row's style and opacity as plain values
 *        (the render thread never reads the row). The defaults are the River preset.
 */
struct WaterLook {
    QColor shallow{115, 158, 140}; ///< In-scatter over shallow water.
    QColor deep{13, 51, 64};       ///< In-scatter the water tends to with depth.
    double clarity = 1.0;          ///< Meters through which the bed fades to 1/e.
    double waves = 1.0;            ///< Ripple strength; 0 is a mirror.
    double glint = 1.0;            ///< The sun's highlight.
    bool shoreline = false;        ///< Foam within shorelineWidth over minimumDepth.
    double shorelineWidth = 0.05;  ///< Meters of depth.
    double minimumDepth = 0.05;    ///< R37: the water draws where it is deeper, meters.
    double edgeWidth = 0.0;        ///< R37: the boundary line, logical pixels; 0 (default) none.
    QColor edgeColor{14, 56, 140}; ///< R37: the boundary line's color.
    double minimumOpacity = 0.55;  ///< R37: the least share of what is under it the water hides.
    double opacity = 1.0;          ///< The row's opacity; 0 draws nothing.
    bool operator==(const WaterLook &) const = default;
};

/*!
 * \brief P5.7: the water surface's triangles: \p layer's display fan at its beds through
 *        \p relief whatever the mesh's placement (owner 2026-12-09: the water stands at its
 *        level; mesh_water.vert raises it by the depth, exaggerated alike). The frame's thread
 *        (GUI). Null without geometry.
 */
[[nodiscard]] std::shared_ptr<const WaterSnapshot>
buildWaterSnapshot(const SWMM2DResultsLayer &layer, const GeoFrame &frame,
                   const HeightField *relief = nullptr);

/*!
 * \brief Scalability S5e (2026-12-13): the same water from \p topology (the layer's scene, beds
 *        and display triangles, read once by the geometry's job) and \p geomRevision, for a
 *        worker. With \p srs, the vertices are placed across the global thread pool, \p range at
 *        a time, each range on a frame of its own made from \p srs (a frame's PROJ objects are per
 *        thread); \p frame places the rest (the chunks' anchors and the planar frame).
 */
[[nodiscard]] std::shared_ptr<const WaterSnapshot>
buildWaterSnapshot(const MeshTopology &topology, quint64 geomRevision, const GeoFrame &frame,
                   const HeightField *relief = nullptr, const SpatialReferenceSystem *srs = nullptr,
                   int range = 1 << 18);

/*!
 * \brief C-6 M2 (2026-12-25): \p water without its vertices, of the same revision: the header
 *        and each chunk's anchor, up and planar offset, all the frames read once the vertices are
 *        on the GPU (0.93 GB at 10M quads, held twice otherwise).
 */
[[nodiscard]] std::shared_ptr<const WaterSnapshot> slimWaterSnapshot(const WaterSnapshot &water);

/*!
 * \brief P5.7: the water at the layer's current time. GUI thread. Null without cells.
 * \details 2026-12-27: the water is the surface the layer displays (the one its depth fills and
 *          contours draw), so both end on the same line. A vertex takes the mean of the corner
 *          depths the shown cells give it (they agree but where the layer split a crest) and of
 *          those cells' velocities (north up); the depth is negative where the bed stands above
 *          the water, so the shore falls inside the cell. A vertex of no shown cell has no water:
 *          a dry cell never gets a surface. wetCells counts the cells deeper than dryDepth().
 */
[[nodiscard]] std::shared_ptr<const WaterLevelsSnapshot>
buildWaterLevels(const SWMM2DResultsLayer &layer);

/*! \brief S5e: the step \p layer shows, for buildWaterLevels on a worker. GUI thread. */
[[nodiscard]] WaterStep captureWaterStep(const SWMM2DResultsLayer &layer);

/*!
 * \brief S5e: buildWaterLevels from \p step, captured of \p layer; reads only the layer's
 *        geometry (its cells, beds and display triangles), so a worker may run it while the
 *        layer's geometry is held (SWMM2DResultsLayer::holdGeometryFor).
 */
[[nodiscard]] std::shared_ptr<const WaterLevelsSnapshot>
buildWaterLevels(const SWMM2DResultsLayer &layer, const WaterStep &step);

/*!
 * \brief P5.7d: the look of \p layer's water surface row for the water pass: its style and its
 *        opacity, the row's times the layer's (owner 2026-12-12, as every row). The GUI thread.
 */
[[nodiscard]] WaterLook buildWaterLook(const SWMM2DResultsLayer &layer);

/*!
 * \struct GroundwaterTableLook
 * \brief How the water pass draws the aquifer's water table: the "Groundwater table (3D)" row's
 *        style and opacity as plain values (the render thread never reads the row).
 */
struct GroundwaterTableLook {
    QColor color{0x0E, 0x7C, 0x66};
    bool shaded = true;   ///< The sun lights it, else flat.
    double opacity = 0.0; ///< The row's times the layer's; 0 draws nothing.
    bool operator==(const GroundwaterTableLook &) const = default;
};

/*! \brief The "Groundwater table (3D)" row's look; opacity 0 when it is hidden. GUI thread. */
[[nodiscard]] GroundwaterTableLook buildGroundwaterTableLook(const SWMM2DResultsLayer &layer);

/*! \brief Whether \p layer's results carry a water table (Mesh2_face_gw_table_elev). */
[[nodiscard]] bool resultsHaveGroundwaterTable(const SWMM2DResultsLayer &layer);

/*!
 * \brief The water table at the step \p layer shows, in the water's texel layout: each mesh
 *        vertex's table less its bed (meters) from the mean of its cells' tables, 1 where it has
 *        one; no velocity. Null without a table. The GUI thread (reads the cached frame).
 *        2026-12-27: never above the ground. A cell's table lies under the cell's ground, but
 *        the cells' mean can stand over a vertex lower than they are; there it is kept a
 *        centimeter under the bed.
 */
[[nodiscard]] std::shared_ptr<const WaterLevelsSnapshot>
buildGroundwaterTableLevels(const SWMM2DResultsLayer &layer);

/*!
 * \brief The colors \p layer's visible fill rows give the cells at the layer's current time, in
 *        the rows' paint order (SWMM2DResultsLayer::sublayers), each row over the ones under it.
 *        GUI thread.
 * \details As SWMM2DResultsQSGRenderer paints flat cells: the cell depth fill row through
 *          depthFillRange and the row's scheme (dry and below-range cells transparent unless the
 *          scheme has a below color); the contour band row as its flat per-cell classification
 *          against the band levels (the band row's smooth bands are P5.6); every other
 *          ResultScalarSublayer with the cell fill on through its cellColors. The depth row's own
 *          fills are those passes, as in 2D. Under them (P5.5, R2) the terrain as 2D draws it:
 *          \p terrain's visible cell rows when it is shown and has the layer's cell count; else
 *          nothing (owner 2026-12-08: the results
 *          layer's own mesh row is in no tree and 2D never draws it). The edges are the layer's
 *          edge row, else \p terrain's; with \p geometry, the row's per-edge strokes (C6b):
 *          \p terrain's attribute values are read by \p geometry's edge order, the same when
 *          its cells are the layer's. Null when the layer has no cells or no source. Owner
 *          2026-12-12: each layer's own opacity scales what its rows painted, the results'
 *          rows then over \p terrain's, as 2D composites the two layer items.
 * \param terrain The topmost 2D mesh layer, or null.
 * \param geometry The layer's mesh snapshot, for the per-edge strokes; null for none.
 * \param fieldsApart Phase D: the rows in 2D's paint order (the depth passes at the depth row)
 *        up to the first display buildMeshFields() draws per pixel, which draws the rest; a
 *        view that draws the fields passes true.
 * \param imageryOnTheBed Owner 2026-12-11 (I3): the Ground is the mesh bed and the view paints
 *        imagery on it; the mesh layer's flat fill (a row whose color no scheme drives) is left
 *        to the imagery, its ramp and category colors kept.
 * \param valuesOnGpu S3 (2026-12-12): the view draws the depth passes from the values on the GPU
 *        (buildMeshFields(layer, true), the fast surface's FastSurfaceValues): the flat depth
 *        passes are left out of the colors too, which then step with nothing (stepsWithTime);
 *        taken only while the layer's frame is a fast surface (fastSurfaceValues()).
 */
[[nodiscard]] std::shared_ptr<const MeshColorsSnapshot>
buildMeshColors(const SWMM2DResultsLayer &layer, const SWMM2DMeshLayer *terrain = nullptr,
                const MeshSnapshot *geometry = nullptr, bool fieldsApart = false,
                bool imageryOnTheBed = false, bool valuesOnGpu = false);

/*!
 * \brief P5.5 (R2): the colors of a 2D mesh layer drawn without results: its visible cell rows in
 *        paint order, each over the ones under it, by SWMM2DMeshQSGRenderer's fill rules (flat,
 *        or the row's attribute through its scheme or categories), one color per cell at the
 *        row's opacity, the layer's own opacity over all of it (owner 2026-12-12, as 2D's layer
 *        item); its topmost visible edge row's edges, with \p geometry (the layer's
 *        snapshot) that row's per-edge strokes (C6b). GUI thread. Null without cells.
 * \param imageryOnTheBed Owner 2026-12-11 (I3): as above, the flat fill left to the imagery.
 */
[[nodiscard]] std::shared_ptr<const MeshColorsSnapshot>
buildMeshColors(const SWMM2DMeshLayer &layer, const MeshSnapshot *geometry = nullptr,
                bool imageryOnTheBed = false);

/*!
 * \brief Owner 2026-12-10 (selection lag): whether two colors snapshots color the mesh alike
 *        (every field but revision; null equals null only), so a rebuild that changes nothing (a
 *        highlight change asks for a repaint too) keeps the current one and its buffers.
 */
[[nodiscard]] bool sameMeshColors(const MeshColorsSnapshot *a, const MeshColorsSnapshot *b);

/*!
 * \brief The layer's highlighted cells as flags. GUI thread. Null when the layer has no cells.
 *        Owner 2026-12-10: with \p meshRows (the shown 2D mesh layer the results are drawn over,
 *        its cells and vertices numbered as the results' are) and \p geometry (the layer's
 *        snapshot), its highlighted edges and vertices too, as the mesh layer's overload maps them.
 */
[[nodiscard]] std::shared_ptr<const MeshSelectionSnapshot>
buildMeshSelection(const SWMM2DResultsLayer &layer, const SWMM2DMeshLayer *meshRows = nullptr,
                   const MeshSnapshot *geometry = nullptr, const GeoFrame *frame = nullptr,
                   const HeightField *relief = nullptr);

/*!
 * \brief P5.5: a 2D mesh layer's highlighted triangles (cells) as flags. Null without cells.
 *        Owner 2026-12-10: with \p geometry (the layer's snapshot), its highlighted edges as flags
 *        on the geometry's edges (cellEdges, by the slot's cell and local edge) and its
 *        highlighted vertices as markers at the geometry's vertex positions, in 2D's highlight
 *        look (SWMM2DMeshQSGRenderer's cyan diamond, 10 px). S2: a Locator geometry on the
 *        ground carries no positions; with \p frame (and \p relief) the highlighted vertices
 *        are placed here, on the ground.
 */
[[nodiscard]] std::shared_ptr<const MeshSelectionSnapshot>
buildMeshSelection(const SWMM2DMeshLayer &layer, const MeshSnapshot *geometry = nullptr,
                   const GeoFrame *frame = nullptr, const HeightField *relief = nullptr);

/*!
 * \brief Owner 2026-12-08 (the mesh on the terrain, option 1) and 2026-12-09 (the mesh drape):
 *        the height a mesh vertex is drawn at, meters over the ellipsoid. In the globe frame
 *        while the mesh lies on the ground (HeightField::meshOnGround: Draped), the ground under
 *        it (HeightField::heightAt: the displayed terrain, or the
 *        plane without one), whatever its bed; otherwise its bed, exaggerated about the base
 *        height when \p relief is given (as the terrain and the network are drawn).
 * \param scene The vertex in the canvas CRS, y down.
 * \param bed Its bed, meters.
 */
[[nodiscard]] double meshDisplayedHeight(const QPointF &scene, double bed, const GeoFrame &frame,
                                         const HeightField *relief);

/*!
 * \brief Builds the mesh snapshot of \p layer in \p frame's world. The frame's thread (GUI).
 * \details The layer's scene vertices (canvas CRS, y down) are un-flipped and placed through the
 *          frame at meshDisplayedHeight(): on the ground while the mesh lies on it, else at
 *          their bed elevation, exaggerated about the base height when \p relief is given.
 *          Triangles with a vertex the frame cannot place, and cells past kMaxMeshCells, are
 *          left out. The skirt runs from the boundary
 *          to \p relief's base height (0, the ellipsoid, without one). Null when the layer has no
 *          geometry.
 * \param layer The results layer; its scene cache must be current (the 2D renderer reads the same).
 * \param frame The scene's frame for the canvas CRS.
 * \param relief The displayed terrain's exaggeration and base height; null for the bed as it is.
 */
/*!
 * \enum MeshGroundGeometry
 * \brief Scalability S2 (2026-12-11): what a mesh on the ground carries. Prism: every vertex
 *        placed on the ground and the prism triangles (M5's decal; the fallback). Locator: no
 *        placement and no triangles (chunks, vertexWorld empty), the cells drawn per pixel by the
 *        locator (meshlocator.h), so a terrain tile under the mesh never rebuilds it. S4
 *        (2026-12-12): at the bed too (MeshSnapshot::ownDepth: the bed's depth comes from the
 *        locator's tables; the skirt alone is built, from the boundary); Prism builds the
 *        triangles there as before.
 */
enum class MeshGroundGeometry : int { Prism = 0, Locator = 1 };

/*!
 * \brief S2: whether buildMeshSnapshot with \p geometry builds the cells without triangles: a
 *        Locator geometry in the globe frame, on the ground of a terrain or of the plane, or at
 *        its bed (S4, under any Ground). Draped on the mesh-bed Ground the cells are the ground
 *        itself, so they are built whole there. GlobeView keys the placement on the same rule.
 */
[[nodiscard]] bool meshBuiltWithoutTriangles(const GeoFrame &frame, const HeightField *relief,
                                             MeshGroundGeometry geometry);

[[nodiscard]] std::shared_ptr<const MeshSnapshot>
buildMeshSnapshot(const SWMM2DResultsLayer &layer, const GeoFrame &frame,
                  const HeightField *relief = nullptr,
                  MeshGroundGeometry geometry = MeshGroundGeometry::Prism);

/*!
 * \brief S5a: the index of \p edges (unique, none from a vertex to itself, every vertex under
 *        \p vertexCount), each at its position in the list.
 */
[[nodiscard]] MeshEdgeIndex meshEdgeIndex(const std::vector<std::array<int, 2>> &edges,
                                          int vertexCount);

/*!
 * \struct MeshTopology
 * \brief A 2D mesh as the 3D view draws it (owner 2026-12-09), the one source of the cells'
 *        snapshot (buildMeshSnapshot): its edges in the order MeshColorsSnapshot's edge colors
 *        index.
 */
struct MeshTopology {
    QVector<QPointF> scene;  ///< Per vertex, scene coordinates (canvas CRS, y down).
    std::vector<double> bed; ///< Per vertex, meters (NaN: none).
    /// The display triangles (a quad's two, as the layer splits it).
    std::vector<std::array<int, 3>> triangles;
    std::vector<int> triangleCell;  ///< Per triangle, its cell.
    std::vector<int> cellTriangle0; ///< Per cell, its first triangle; cellCount + 1 entries.
    /// The unique edges in the wireframe's order (C6b): MeshSnapshot::edgeSlopes' and
    /// MeshColorsSnapshot::edgeColors' and edgeWidths' index; each cell's polygon edges in cell
    /// order, the first writer keeping a shared edge.
    std::vector<std::array<int, 2>> edges;
    /// S5a: `edges` by their vertices, built with them (meshEdgeIndex for a list made by hand).
    MeshEdgeIndex edgeIndex;
    /// Owner 2026-12-10: per cell, its polygon's vertices in order (-1 pads a triangle): the
    /// endpoints of the mesh layer's edge slots (mesh::edgeEndpoints: slot e is (v[e+1], v[e+2])).
    std::vector<std::array<int, 4>> cells;
    int cellCount = 0;
    quint64 geomRevision = 0;
};

/*! \brief The topology of results layer \p layer (its scene cache must be current). */
[[nodiscard]] MeshTopology meshTopology(const SWMM2DResultsLayer &layer);

/*!
 * \brief The topology of mesh layer \p layer: its scene vertices, their elevation times
 *        \p metersPerUnit, each cell's display fan as mesh::cellGeom splits it. Empty (no
 *        vertices) when the layer has no geometry.
 */
[[nodiscard]] MeshTopology meshTopology(const SWMM2DMeshLayer &layer, double metersPerUnit);

/*!
 * \brief S5a: the cells' snapshot of \p topology (the layers' overloads build theirs first), so
 *        one topology serves the snapshot and the locator (buildMeshLocator).
 */
[[nodiscard]] std::shared_ptr<const MeshSnapshot>
buildMeshSnapshot(const MeshTopology &topology, const GeoFrame &frame,
                  const HeightField *relief = nullptr,
                  MeshGroundGeometry geometry = MeshGroundGeometry::Prism);

/*!
 * \struct MeshFieldRamp
 * \brief S3 (2026-12-12): a continuous ramp as a table the GPU shades a VertexDepth or CellDepth
 *        Colors layer with (mesh_locate.frag's Field block): kTexels premultiplied colors (the
 *        row's opacity and the scheme's inversion in) at positions 0..1 of the sampler's range,
 *        read with linear filtering between neighbors (buildFieldRamp, fieldRampColor); the range,
 *        so a value's position is ClassificationColorSampler::position()'s (linear over [low,
 *        high], or logarithmic from logFloor when it is positive; a position under 0 reads the
 *        first color, the sampler's at its lowerBound(), under which the layer draws its below
 *        color); above (0: none) over high. Empty for a Corners layer.
 */
struct MeshFieldRamp {
    static constexpr int kTexels = 1024; ///< mesh_locate.frag's ramp[256] of four packed colors.
    std::vector<QRgb> colors;
    double low = 0.0;
    double high = 1.0;
    double logFloor = 0.0;
    QRgb above = 0;
};

/*!
 * \struct MeshFieldLayer
 * \brief Phase D (owner 2026-12-09, "Paint into drape"): one display of a 2D results row over
 *        the display triangles (MeshTopology's order), shaded per pixel by shadeMeshField() as
 *        2D's renderer paints it. Values and colors are per triangle corner, so a vertex shared
 *        by cells of different depths keeps each cell's own, as 2D's corner depths do.
 *        - Colors: premultiplied corner colors mixed across the triangle (Gouraud), the smooth
 *          fills; three equal corners for a flat row painted over a field row. With values, a
 *          pixel whose value is at or below cutoff draws nothing and one under lowerLimit the
 *          below color (the smooth depth fill's waterline and its below color).
 *        - Bands: the interpolated value's band (the levels at or below it), nothing at or below
 *          cutoff, under lowerLimit or over upperLimit; the top band saturates.
 *        - Isolines: the line color within each level's half width of it, measured in pixels by
 *          the value's change per pixel and anti-aliased over one.
 */
struct MeshFieldLayer {
    enum class Kind { Colors, Bands, Isolines };
    Kind kind = Kind::Colors;
    /*! \brief S3 (2026-12-12): where the layer's values come from. Corners: its per-triangle
     *  arrays (values, colors). VertexDepth / CellDepth: the results' values on the GPU
     *  (MeshValuesSnapshot, the fast surface's): the depth at the triangle's three vertices (drawn
     *  where the cell is shown and a corner is above cutoff), or the cell's depth at every corner
     *  (drawn where it is above cutoff); no arrays; a Colors layer then shades through ramp.
     *  meshFieldAsCorners() expands one to a Corners layer. */
    enum class Source { Corners, VertexDepth, CellDepth };
    Source source = Source::Corners;
    QString rowId; ///< The row's ISublayer::id.
    /// Colors: per triangle, its corners' premultiplied colors (QImage::Format_ARGB32_Premultiplied
    /// pixels); all 0 where the triangle draws nothing.
    std::vector<std::array<QRgb, 3>> colors;
    /// Per triangle, its corners' values (Bands, Isolines; Colors with a cutoff, else empty); NaN
    /// at a corner where the triangle draws nothing.
    std::vector<std::array<float, 3>> values;
    std::vector<double> levels; ///< Bands: the interior band edges, ascending; Isolines: the lines.
    /// Bands: one per band (levels.size() + 1); Isolines: the line's. Premultiplied, the row's
    /// opacity in.
    std::vector<QRgb> levelColors;
    std::vector<float> halfWidths; ///< Isolines: per level, logical pixels.
    QRgb belowColor = 0;           ///< Colors with values: under lowerLimit; 0 draws nothing.
    double cutoff = -std::numeric_limits<double>::infinity();
    double lowerLimit = -std::numeric_limits<double>::infinity();
    double upperLimit = std::numeric_limits<double>::infinity();
    MeshFieldRamp ramp; ///< S3: VertexDepth / CellDepth Colors: the ramp the GPU shades with.
};

/*!
 * \struct MeshFieldsSnapshot
 * \brief Phase D: a 2D results layer's displays from the first one drawn per pixel up, bottom to
 *        top in 2D's paint order (the flat rows over it as Colors layers); the rows under it are
 *        buildMeshColors(..., fieldsApart = true)'s cell colors.
 */
struct MeshFieldsSnapshot {
    std::vector<MeshFieldLayer> layers;
    std::size_t triangles = 0; ///< The display triangles every layer covers.
    int time = -1;             ///< The results' current time index when built.
    quint64 frameRevision = 0; ///< SWMM2DResultsLayer::frameRevision when built.
    quint64 geomRevision = 0;  ///< SWMM2DResultsLayer::geomRevision when built.
    quint64 revision = 0;      ///< New for every build.
};

/*!
 * \struct MeshValuesSnapshot
 * \brief S3 (2026-12-12): the results' values of one step for the GPU (MeshPass::setValues): the
 *        fast surface's per-cell depths and shown flags and per-vertex signed depths
 *        (FastSurfaceValues, shared with the layer, never copied). One per step; the pass uploads
 *        it in slices over frames and shows it once whole, the latest step winning.
 */
struct MeshValuesSnapshot {
    std::shared_ptr<const FastSurfaceValues> values;
    int cellCount = 0;         ///< values->cellDepth.size() (the mesh's cells).
    int vertexCount = 0;       ///< values->vertexDepth.size() (the topology's vertices).
    int time = -1;             ///< The frame the values are of.
    quint64 frameRevision = 0; ///< SWMM2DResultsLayer::frameRevision when built.
    quint64 geomRevision = 0;  ///< SWMM2DResultsLayer::geomRevision when built.
    quint64 revision = 0;      ///< New for every build.
};

/*!
 * \brief S3: \p layer's values of the displayed frame for the GPU; null unless the frame is a fast
 *        surface (fastSurfaceValues()) over the layer's cells. GUI thread.
 */
[[nodiscard]] std::shared_ptr<const MeshValuesSnapshot>
buildMeshValues(const SWMM2DResultsLayer &layer);

/*! \brief S3: whether two values snapshots hold the same values (the same FastSurfaceValues
 *         object over the same counts; null equals null only). */
[[nodiscard]] bool sameMeshValues(const MeshValuesSnapshot *a, const MeshValuesSnapshot *b);

/*!
 * \brief Phase D: the color \p layer paints at \p at in display triangle \p triangle whose
 *        corners are \p corners, all in the same pixels (Isolines measure their widths in them);
 *        premultiplied, a QImage::Format_ARGB32_Premultiplied pixel; 0 where it draws nothing.
 *        Any thread.
 */
[[nodiscard]] QRgb shadeMeshField(const MeshFieldLayer &layer, std::size_t triangle,
                                  const std::array<QPointF, 3> &corners, const QPointF &at);

/*!
 * \brief Phase D: \p layer's displays that 2D draws per pixel at the current time and every
 *        display painted over them, in 2D's paint order (the four depth passes at the depth
 *        row, each scalar row's cell fill, filled contours and contour lines), as
 *        SWMM2DResultsQSGRenderer draws them. GUI thread.
 * \details The depth passes read the displayed corner depths (fastSceneCorners(), else the
 *          display triangles' dv0..dv2); a triangle with a NaN corner or no corner above the dry
 *          cutoff (0) draws none. The smooth depth fill: classified, Bands of its classes
 *          (outer below / above bands as the fast surface draws them); continuous, Colors of
 *          its ramp at each corner (the value raised to where the ramp starts), the below color
 *          under it, nothing at or below the cutoff. The contour band row with smooth bands:
 *          Bands from the dry cutoff to the run's maximum depth with its outer bands; without,
 *          flat. Isolines: the row's levels, index lines by the level mode, widths at least
 *          0.5 px; dashed lines draw solid; none for NoPen. A scalar row (not the depth row):
 *          its smooth fill, Colors of valueColors at the corners' vertices (a triangle draws
 *          only when its cell is Valid and every corner has a color); filled contours, Bands of
 *          bandStyling over the vertex values (nothing outside the first and last level);
 *          contour lines, Isolines at contourLevels with every indexEvery-th line indexWidthPx
 *          wide. Null when no display is drawn per pixel.
 * \param valuesOnGpu S3 (2026-12-12): while the layer's frame is a fast surface
 *          (fastSurfaceValues()), every depth pass is a layer the GPU shades from the values
 *          (MeshFieldLayer::Source): the smooth fill and the isolines VertexDepth, the flat cell
 *          fill and the flat contour bands CellDepth (the first drawn per pixel then; the colors
 *          of buildMeshColors(..., valuesOnGpu) hold none of them); no per-triangle array, a
 *          continuous fill's ramp as a table. The scalar rows' displays stay Corners layers.
 */
[[nodiscard]] std::shared_ptr<const MeshFieldsSnapshot>
buildMeshFields(const SWMM2DResultsLayer &layer, bool valuesOnGpu = false);

/*!
 * \brief Owner 2026-12-10: whether two fields snapshots draw alike (every field but revision, a
 *        NaN equal to the same NaN; null equals null only); see sameMeshColors().
 */
[[nodiscard]] bool sameMeshFields(const MeshFieldsSnapshot *a, const MeshFieldsSnapshot *b);

/*!
 * \brief S3 (2026-12-12): \p colors' continuous ramp as the table the GPU shades with: kTexels
 *        colors at positions 0..1 (rampColor, inversion in), each at \p opacity, premultiplied;
 *        the range (valueAt(0), valueAt(1)), the log floor under a log scale, where the ramp starts
 *        (lowerBound()), the above color (faded; 0 when the scheme has none). Any thread.
 */
[[nodiscard]] MeshFieldRamp
buildFieldRamp(const OpenSWMM::Render::ClassificationColorSampler &colors, double opacity);

/*!
 * \brief S3: the color \p ramp gives \p value, as mesh_locate.frag reads it: the above color over
 *        high when there is one; else the table at the value's position clamped to [0, 1],
 *        linearly filtered between its two neighbors (each channel rounded). Premultiplied; 0
 *        for a non-finite value. Within two levels of the sampler's valueColor() over its range.
 */
[[nodiscard]] QRgb fieldRampColor(const MeshFieldRamp &ramp, double value);

/*!
 * \brief S3: \p layer expanded to a Corners layer over \p topology's display triangles from
 *        \p values, as the GPU draws it (the CPU oracle; a Corners layer is returned as is):
 *        VertexDepth: the three vertex depths where the cell is shown and the highest is above
 *        cutoff (NaN corners elsewhere), a Colors layer's corner colors the ramp's at each depth
 *        raised to lowerLimit; CellDepth: the cell's depth at every corner where it is finite and
 *        above cutoff, one ramp color. The expanded layer carries no ramp. Any thread.
 */
[[nodiscard]] MeshFieldLayer meshFieldAsCorners(const MeshFieldLayer &layer,
                                                const FastSurfaceValues &values,
                                                const MeshTopology &topology);

/*!
 * \brief P5.5 (R2): the snapshot of a 2D mesh layer drawn without results: its scene vertices
 *        (the canvas CRS, y down) at their elevation times \p metersPerUnit, each cell's display
 *        fan as mesh::cellGeom splits it (the layer's own fan). As the results' overload
 *        otherwise. Null when the layer has no geometry.
 * \param metersPerUnit Meters per mesh elevation unit: 1 for a mesh declared SI or a metric
 *        project, 0.3048 otherwise (the network's rule).
 */
[[nodiscard]] std::shared_ptr<const MeshSnapshot>
buildMeshSnapshot(const SWMM2DMeshLayer &layer, const GeoFrame &frame,
                  const HeightField *relief = nullptr, double metersPerUnit = 1.0,
                  MeshGroundGeometry geometry = MeshGroundGeometry::Prism);

/*!
 * \struct MeshViewSampling
 * \brief P5.8: what the 3D view sees of the mesh, as 2D's sampling needs it: the footprint and
 *        the scale at the view's center (3D has no single scale).
 */
struct MeshViewSampling {
    QRectF footprint;           ///< Scene coordinates (the canvas CRS, y down).
    double pixelsPerUnit = 0.0; ///< Logical pixels per scene unit at the view's center.
};

/*! \brief P5.8a: markers past this many draw none (MeshVerticesSnapshot::capped). */
constexpr int kMaxMeshMarkers = 250000;

/*!
 * \struct MeshVerticesSnapshot
 * \brief P5.8a: the mesh vertices the visible vertex rows draw, as markers at the bed.
 */
struct MeshVerticesSnapshot {
    std::vector<MeshMarkerChunk> chunks;
    int count = 0;        ///< Markers in the chunks.
    bool gated = false;   ///< A shown row's markers wait for the zoom (2D's LOD gate).
    bool capped = false;  ///< Past kMaxMeshMarkers in the footprint: none drawn.
    quint64 revision = 0; ///< New for every build.
};

/*!
 * \struct MeshVertexMark
 * \brief Mesh drape (owner 2026-12-09): one vertex marker as 2D draws it, not yet placed in 3D:
 *        what buildMeshVertices raises and the drape paints.
 */
struct MeshVertexMark {
    QPointF scene;               ///< Scene coordinates (canvas CRS, y down).
    double bed = 0.0;            ///< Meters (NaN: none; buildMeshVertices then places none).
    quint32 fill = 0;            ///< Straight RGBA8 at the row's opacity (NetworkMarker's packing).
    quint32 outline = 0;         ///< Likewise.
    float sizePx = 0.0f;         ///< Logical px.
    float outlineWidthPx = 0.0f; ///< Logical px.
    int shape = 0;               ///< int(OpenSWMM::Render::MarkerShape).
};

/*!
 * \struct MeshVertexMarkGroup
 * \brief One layer's shown vertex rows, with the inputs of 2D's LOD gate (meshMarksPass); or
 *        the mesh layer's blown-out lids and groundwater markers, which 2D draws at every
 *        zoom (never gated).
 */
struct MeshVertexMarkGroup {
    /// Rows in paint order, then vertices; a hidden category gives no mark.
    std::vector<MeshVertexMark> marks;
    QRectF sceneBox;            ///< The layer's scene box,
    std::size_t triangles = 0;  ///< its display triangles,
    double minCellAreaPx = 0.0; ///< the threshold (200 px2 for the results, the mesh layer's own).
    bool gated = false; ///< Set only when a scale was given and the gate failed (then no marks).
};

/*!
 * \brief Mesh drape (owner 2026-12-09): the markers of the shown vertex rows, as
 *        buildMeshVertices draws them: \p results' group first, then \p mesh's, each only with a
 *        shown row (a hidden layer's rows are not); each marker in its row's color (the mesh
 *        layer's by its attribute keys, C6a), outline, size and shape at the row's opacity.
 *        Owner 2026-12-12, as 2D's passes 5b and 5c: \p mesh's coupled vertices after its
 *        rows, which then skip them, in the coupled row's color and size with the first
 *        row's shape (its group kept without a row while a vertex is coupled); then a group
 *        never gated of its blown-out lids and groundwater sources (squares) and node beds
 *        (diamonds), each at the mesh's bed under it (NaN off the mesh).
 * \param meshMetersPerUnit The mesh layer's meters per elevation unit (buildMeshSnapshot's).
 * \param within Keeps only the markers inside this scene box; null: all.
 * \param pixelsPerUnit Above 0, applies 2D's LOD gate at this scale (meshMarksPass).
 */
[[nodiscard]] std::vector<MeshVertexMarkGroup> meshVertexMarks(const SWMM2DResultsLayer *results,
                                                               const SWMM2DMeshLayer *mesh,
                                                               double meshMetersPerUnit,
                                                               const QRectF *within = nullptr,
                                                               double pixelsPerUnit = 0.0);

/*! \brief 2D's LOD gate (markersPass): \p group's mean cell covers its threshold at the scale. */
[[nodiscard]] bool meshMarksPass(const MeshVertexMarkGroup &group, double pixelsPerUnit);

/*!
 * \brief P5.8a: the markers of the visible vertex rows: \p results' "Mesh Vertices" row and
 *        \p mesh's vertex rows (2D draws both layers'), each vertex in the footprint at its bed
 *        as the cells are placed (exaggerated about the base height with \p relief), in the row's
 *        color, outline, size and shape at the row's opacity. A row draws only while 2D's LOD
 *        gate at the view's scale passes (the mean cell, the layer's box over its display
 *        triangles, covers the marker threshold: 200 px2 for the results, the mesh layer's own).
 *        The mesh layer's rows color and size each marker by their attribute keys as 2D does
 *        (C6a); the results' row is uniform, as in 2D. Built from meshVertexMarks(). GUI thread.
 *        Null when no row is visible (a hidden layer's rows are not).
 * \param meshMetersPerUnit The mesh layer's meters per elevation unit (buildMeshSnapshot's).
 */
[[nodiscard]] std::shared_ptr<const MeshVerticesSnapshot>
buildMeshVertices(const SWMM2DResultsLayer *results, const SWMM2DMeshLayer *mesh,
                  double meshMetersPerUnit, const MeshViewSampling &view, const GeoFrame &frame,
                  const HeightField *relief = nullptr);

/*!
 * \brief Owner 2026-12-10: the vertex rows' markers \p rows (null for none) with \p selection's
 *        highlighted vertices' markers after them, as 2D draws the highlight over the rows: what
 *        the overlay pass draws. \p rows itself when the selection has none (the pass then keeps
 *        its buffer).
 */
[[nodiscard]] std::shared_ptr<const MeshVerticesSnapshot>
mergeMeshVertices(std::shared_ptr<const MeshVerticesSnapshot> rows,
                  const MeshSelectionSnapshot *selection);

/*!
 * \struct MeshArrowVertex
 * \brief P5.8b: one corner of an arrow's triangles, relative to its chunk's anchor, with the
 *        arrow's straight RGBA (packed as MeshColorsSnapshot's colors, the row's opacity in it).
 */
struct MeshArrowVertex {
    float position[3] = {0.0f, 0.0f, 0.0f};
    quint32 color = 0;
};
static_assert(sizeof(MeshArrowVertex) == 16, "mesh_arrow.vert reads 16-byte vertices");

/*! \brief P5.8b: corners of one arrow: the shaft's two triangles, then the head, its tip first. */
constexpr int kMeshArrowCorners = 9;

/*!
 * \struct MeshArrowChunk
 * \brief Arrows that share one anchor (P5.8b), kMeshArrowCorners corners each.
 */
struct MeshArrowChunk {
    Vec3d anchor; ///< World position the offsets are relative to.
    std::vector<MeshArrowVertex> vertices;
};

/*!
 * \struct MeshArrowsSnapshot
 * \brief P5.8b: the arrows of the results layer's vector rows, lying on the water.
 */
struct MeshArrowsSnapshot {
    std::vector<MeshArrowChunk> chunks;
    int count = 0;        ///< Arrows in the chunks.
    quint64 revision = 0; ///< New for every build.
};

/*!
 * \brief P5.8b: 2D's arrows of each shown vector row with its Arrows display on
 *        (SWMM2DResultsLayer::resultVectorGeometry over the view's footprint at its scale, at the
 *        current time: the row's spacing, lengths, colors and opacity), each on the water at
 *        its level whatever the mesh's placement (owner 2026-12-09, "Ride the water"): each
 *        corner at the bed under it plus its cell's depth, exaggerated about the base height with
 *        \p relief as the water is (a finer terrain over the water hides it, as it hides the
 *        water). The shaft and head as wide in meters as 2D's are
 *        in pixels at the view's scale. C6d: with them, the shown Flow Velocity row's glyphs
 *        (2D's legacy arrows, as its Pass 4 draws them) while the layer has a velocity. GUI
 *        thread. Null when no row draws arrows (the layer or the row hidden or transparent, its
 *        Arrows off, or no velocity for the Flow Velocity row).
 */
[[nodiscard]] std::shared_ptr<const MeshArrowsSnapshot>
buildMeshArrows(const SWMM2DResultsLayer &results, const MeshViewSampling &view,
                const GeoFrame &frame, const HeightField *relief = nullptr);

/*!
 * \struct MeshStreakPiece
 * \brief P5.8c: one straight piece of a flow streak lying on the water, relative to its chunk's
 *        anchor: its end toward the tail (a) and toward the head (b), each with its straight RGBA
 *        (the trail's fade and the row's opacity in the alpha) and its width in logical pixels.
 *        40 bytes, the instance layout of mesh_streak.vert.
 */
struct MeshStreakPiece {
    float a[3] = {0.0f, 0.0f, 0.0f};
    float b[3] = {0.0f, 0.0f, 0.0f};
    quint32 colorA = 0;
    quint32 colorB = 0;
    float widthA = 0.0f;
    float widthB = 0.0f;
};
static_assert(sizeof(MeshStreakPiece) == 40, "mesh_streak.vert reads 40-byte instances");

/*! \brief P5.8c: a trail's pieces at most; a longer one is thinned, its ends kept. */
constexpr int kMaxStreakPieces = 32;

/*!
 * \struct MeshStreakChunk
 * \brief Streak pieces that share one anchor (P5.8c); a trail's pieces stay in one chunk, in
 *        order from its tail.
 */
struct MeshStreakChunk {
    Vec3d anchor; ///< World position the offsets are relative to.
    std::vector<MeshStreakPiece> pieces;
};

/*!
 * \struct MeshStreaksSnapshot
 * \brief P5.8c: the flow streaks of the results layer's animated rows, lying on the water.
 */
struct MeshStreaksSnapshot {
    std::vector<MeshStreakChunk> chunks;
    int trails = 0;       ///< Trails with a piece drawn.
    int pieces = 0;       ///< Pieces in the chunks.
    quint64 revision = 0; ///< New for every build.
};

/*!
 * \struct MeshStreakInput
 * \brief P5.8c: one animated row's particles and how 2D draws them.
 */
struct MeshStreakInput {
    std::shared_ptr<const OpenSWMM::Render::FlowParticleFrame> frame;
    const OpenSWMM::Render::FlowStreakStyle *style = nullptr;
    /// SWMM2DResultsLayer::flowStreakOpacity (the row's, its reveal fade) times the layer's own
    /// opacity (owner 2026-12-12).
    double opacity = 1.0;
    double interpolation = 1.0; ///< Between the frame's two clocks (flowParticleInterpolation).
};

/*!
 * \brief P5.8c: the trails of \p inputs, as 2D's paintStreakFrame_ draws them: each
 *        particle's history over the style's trail duration (from a point between two samples),
 *        thinned to kMaxStreakPieces pieces; each point on what is drawn under it, interpolated
 *        across its display triangle (owner 2026-12-09): with \p water (the levels the water
 *        pass draws, given while the water row shows), where the triangle's corners are wet and
 *        their depth reaches the row's minimum, on the water at its level: the bed through
 *        \p relief plus the depth, exaggerated alike, whatever the mesh's placement, as
 *        mesh_water.vert raises the water ("Ride the water"); else on the mesh as drawn: the
 *        ground under the point itself while the mesh lies on the ground
 *        (HeightField::meshOnGround, mesh drape), else the bed; the alpha the style's color (or its speed palette's at the
 *        head's speed)
 *        times the input's opacity, the trail's visibility at the view's scale (none under 2 px
 *        across), its birth, death and retirement fades, and its share of the trail (0 at a
 *        full trail's tail, 1 at the head); the width the style's at that share. A point off the
 *        mesh breaks the trail. GUI thread. Null when no piece is drawn.
 */
[[nodiscard]] std::shared_ptr<const MeshStreaksSnapshot>
buildMeshStreaks(const SWMM2DResultsLayer &results, const std::vector<MeshStreakInput> &inputs,
                 const MeshViewSampling &view, const GeoFrame &frame,
                 const HeightField *relief = nullptr, const WaterLevelsSnapshot *water = nullptr);

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_MESHSNAPSHOT_H
