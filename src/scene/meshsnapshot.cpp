/**
 * @file      meshsnapshot.cpp
 * @brief     Builds the 3D mesh pass's snapshot from SWMM2DResultsLayer's display fan.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/meshsnapshot.h"

#include "io/mesh2dscalarframe.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "mesh/meshcellgeom.h"
#include "render/attributesource.h"
#include "render/classificationcolorsampler.h"
#include "render/classificationscheme.h"
#include "render/colorramp.h"
#include "render/flowparticleribbons.h"
#include "render/flowparticles.h"
#include "render/markershape.h"
#include "render/qsg2dlodpolicy.h"
#include "render/qsgpremultiply.h"
#include "render/resultscalargeometry.h"
#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/coupledcellsublayer.h"
#include "render/sublayers/couplednodesublayer.h"
#include "render/sublayers/flowstreaksublayer.h"
#include "render/sublayers/groundwatermarkersublayer.h"
#include "render/sublayers/isolinesublayer.h"
#include "render/sublayers/meshbcsublayer.h"
#include "render/sublayers/meshedgesublayer.h"
#include "render/sublayers/meshfillsublayer.h"
#include "render/sublayers/meshnodesublayer.h"
#include "render/sublayers/resultscalarsublayer.h"
#include "render/sublayers/resultvectorsublayer.h"
#include "render/sublayers/scalarfillsublayer.h"
#include "render/sublayers/velocityvectorsublayer.h"
#include "render/sublayers/watersurfacesublayer.h"
#include "render/sublayers/groundwatertablesublayer.h"
#include "scene/geoframe.h"
#include "scene/heightfield.h"

#include <QColor>
#include <QSemaphore>
#include <QThreadPool>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <unordered_map>
#include <utility>

namespace openswmmvis::scene
{

namespace
{

std::atomic<quint64> g_revision{0};

/*! \brief An undirected edge as one sortable key: the lesser vertex in the high word. */
quint64 edgeKey(int a, int b)
{
    if (a > b)
        std::swap(a, b);
    return (quint64(quint32(a)) << 32) | quint64(quint32(b));
}

/*!
 * \struct BoundaryLoop
 * \brief A run of boundary edges: vertices[i] to vertices[i + 1] (the last to the first when the
 *        run closed) is an edge of triangles[i].
 */
struct BoundaryLoop {
    std::vector<int> vertices;
    std::vector<int> triangles;
};

/*!
 * \brief The loops of edges that belong to one triangle only, as vertex indices, the last joined
 *        to the first. A vertex on more than two boundary edges is passed through along whichever
 *        unused edge comes first; a run that does not return to its start is kept as it stands.
 */
std::vector<BoundaryLoop> boundaryLoopsOf(const std::vector<std::array<int, 3>> &fan,
                                          const std::vector<char> &triangleOk)
{
    struct Edge {
        quint64 key;
        int triangle;
        bool operator<(const Edge &o) const { return key < o.key; }
    };
    std::vector<Edge> edges;
    edges.reserve(fan.size() * 3);
    for (std::size_t t = 0; t < fan.size(); ++t) {
        if (!triangleOk[t])
            continue;
        const auto &tri = fan[t];
        for (int k = 0; k < 3; ++k)
            edges.push_back({edgeKey(tri[std::size_t(k)], tri[std::size_t((k + 1) % 3)]), int(t)});
    }
    std::sort(edges.begin(), edges.end());
    // Directed copies of every boundary edge (count one), sorted by their first vertex.
    struct Directed {
        int from;
        int to;
        std::size_t edge;
    };
    std::vector<Directed> directed;
    std::vector<int> edgeTriangle; ///< The one triangle of each boundary edge.
    for (std::size_t i = 0; i < edges.size();) {
        std::size_t j = i + 1;
        while (j < edges.size() && edges[j].key == edges[i].key)
            ++j;
        if (j - i == 1) {
            const int a = int(edges[i].key >> 32);
            const int b = int(edges[i].key & 0xffffffffu);
            directed.push_back({a, b, edgeTriangle.size()});
            directed.push_back({b, a, edgeTriangle.size()});
            edgeTriangle.push_back(edges[i].triangle);
        }
        i = j;
    }
    const std::size_t boundaryCount = edgeTriangle.size();
    std::sort(directed.begin(), directed.end(),
              [](const Directed &p, const Directed &q) { return p.from < q.from; });
    const auto edgesFrom = [&](int vertex) {
        return std::equal_range(
            directed.begin(), directed.end(), Directed{vertex, 0, 0},
            [](const Directed &p, const Directed &q) { return p.from < q.from; });
    };
    std::vector<char> used(boundaryCount, 0);
    std::vector<BoundaryLoop> loops;
    for (const Directed &start : directed) {
        if (used[start.edge])
            continue;
        BoundaryLoop loop;
        int current = start.from;
        while (true) {
            loop.vertices.push_back(current);
            const auto [first, last] = edgesFrom(current);
            auto next = std::find_if(first, last, [&](const Directed &d) { return !used[d.edge]; });
            if (next == last)
                break;
            used[next->edge] = 1;
            loop.triangles.push_back(edgeTriangle[next->edge]);
            current = next->to;
            if (current == start.from)
                break;
        }
        if (loop.vertices.size() >= 2)
            loops.push_back(std::move(loop));
    }
    return loops;
}

/*!
 * \brief The chunk a triangle whose first vertex is \p p goes in: the open chunk of its anchor
 *        cell, or a new one when there is none or it is full. MeshChunk or WaterChunk (P5.7).
 */
template <typename Chunk>
Chunk &chunkFor(std::vector<Chunk> &chunks,
                std::map<std::array<long long, 3>, std::size_t> &openChunk, const Vec3d &p,
                double span)
{
    const std::array<long long, 3> key = {(long long)std::floor(p.x / span),
                                          (long long)std::floor(p.y / span),
                                          (long long)std::floor(p.z / span)};
    auto found = openChunk.find(key);
    if (found == openChunk.end() ||
        chunks[found->second].vertices.size() + 3 > kMaxMeshChunkVertices) {
        Chunk chunk;
        chunk.anchor = Vec3d((double(key[0]) + 0.5) * span, (double(key[1]) + 0.5) * span,
                             (double(key[2]) + 0.5) * span);
        chunks.push_back(std::move(chunk));
        found = openChunk.insert_or_assign(key, chunks.size() - 1).first;
    }
    return chunks[found->second];
}

/*! \brief The side of an anchor cell in world units: kAnchorSpan meters. */
double anchorSpan(const GeoFrame &frame)
{
    return frame.isGlobe() ? GeoFrame::kAnchorSpan
                           : GeoFrame::kAnchorSpan / std::max(frame.metersPerUnit(), 1e-12);
}

/*! \brief Places a scene point at a displayed \p height; false when it cannot be placed. */
bool placeAt(const QPointF &scene, double height, const GeoFrame &frame, Vec3d &world)
{
    return std::isfinite(height) && frame.canvasToWorld(scene.x(), -scene.y(), height, world) &&
           std::isfinite(world.x) && std::isfinite(world.y) && std::isfinite(world.z);
}

/*! \brief The mesh lies on the ground: HeightField::meshOnGround, in the globe frame. */
bool meshOnGround(const GeoFrame &frame, const HeightField *relief)
{
    return relief && relief->meshOnGround() && frame.isGlobe();
}

/*!
 * \brief Mesh drape (owner 2026-12-09): the ground's height under \p scene
 *        (HeightField::heightAt: the displayed terrain, or the plane without one) while the mesh
 *        lies on the ground (HeightField::meshOnGround) in the globe frame; false otherwise, and
 *        \p height is left as it was.
 */
bool groundUnder(const QPointF &scene, const GeoFrame &frame, const HeightField *relief,
                 double &height)
{
    double lon = 0.0;
    double lat = 0.0;
    if (!meshOnGround(frame, relief) || !frame.canvasToGeodetic(scene.x(), -scene.y(), lon, lat))
        return false;
    height = relief->heightAt(lon, lat);
    return true;
}

/*!
 * \brief Places a vertex of bed \p z where meshDisplayedHeight() puts it: on the ground while
 *        the mesh lies on it; false when it cannot be placed or its bed is not finite.
 */
bool placeAtBed(const QPointF &scene, double z, const GeoFrame &frame, const HeightField *relief,
                Vec3d &world)
{
    return std::isfinite(z) &&
           placeAt(scene, meshDisplayedHeight(scene, z, frame, relief), frame, world);
}

/*!
 * \brief Owner 2026-12-09 ("3d water surface must be at correct elevations"): bed \p z where the
 *        water stands on it, through \p relief whatever the mesh's placement.
 */
double bedHeight(double z, const HeightField *relief)
{
    return relief ? relief->relief(z) : z;
}

/*! \brief C6b: a triangle without edges in the table: a skirt wall. */
constexpr std::array<quint32, 3> kNoEdges{kNoMeshEdge, kNoMeshEdge, kNoMeshEdge};

/*!
 * \class EdgeWalk
 * \brief Scalability S5a (2026-12-12): files a walk's edges once each, at the index the caller
 *        gives the first writer (2D's wireframe order: SWMM2DMeshLayer's and
 *        SWMM2DResultsLayer's m_sceneEdges, every cell's polygon edges in cell order, the first
 *        writer keeping a shared edge), and indexes them by their lesser vertex
 *        (MeshEdgeIndex). Two passes over the same walk: count() every side, then add() every
 *        side in the same order. Replaces a hash of the edges (a heap node per edge: about 1 s at
 *        10M cells, built four times per first display).
 */
class EdgeWalk
{
public:
    /*! \brief A walk over vertices 0 to \p vertexCount - 1. */
    explicit EdgeWalk(int vertexCount) : m_fill(std::size_t(std::max(vertexCount, 0)) + 1, 0) {}

    /*! \brief First pass: a side from \p a to \p b (both in range); none from a vertex to itself. */
    void count(int a, int b)
    {
        if (a != b)
            ++m_fill[std::size_t(std::min(a, b))];
    }
    /*!
     * \brief Second pass, in the first's order: files the side's edge at \p id when it is new
     *        (true); false for an edge filed before or a vertex to itself (2D's pushEdge).
     */
    bool add(int a, int b, quint32 id)
    {
        if (a == b)
            return false;
        if (a > b)
            std::swap(a, b);
        if (!m_open)
            open();
        quint32 &end = m_fill[std::size_t(a)];
        for (quint32 i = m_row[std::size_t(a)]; i < end; ++i)
            if (m_ends[i] == b)
                return false;
        m_ends[end] = b;
        m_ids[end] = id;
        ++end;
        return true;
    }
    /*! \brief The index of the edges filed, its rows packed. */
    MeshEdgeIndex finish()
    {
        if (!m_open)
            open();
        MeshEdgeIndex index;
        const std::size_t vertices = m_row.size() - 1;
        index.start.resize(vertices + 1);
        for (std::size_t v = 0; v < vertices; ++v) {
            index.start[v] = quint32(index.ends.size());
            index.ends.insert(index.ends.end(), m_ends.begin() + m_row[v],
                              m_ends.begin() + m_fill[v]);
            index.ids.insert(index.ids.end(), m_ids.begin() + m_row[v], m_ids.begin() + m_fill[v]);
        }
        index.start[vertices] = quint32(index.ends.size());
        return index;
    }

private:
    /*! \brief Rows sized by the first pass's counts, each empty. */
    void open()
    {
        m_row.resize(m_fill.size());
        quint32 sum = 0;
        for (std::size_t v = 0; v < m_fill.size(); ++v) {
            m_row[v] = sum;
            sum += m_fill[v];
            m_fill[v] = m_row[v];
        }
        m_ends.resize(sum);
        m_ids.resize(sum);
        m_open = true;
    }

    std::vector<quint32> m_fill; ///< Per lesser vertex its sides (first pass), then its row's end.
    std::vector<quint32> m_row;  ///< Per vertex, its row's first slot.
    std::vector<int> m_ends;     ///< Per slot, the edge's greater vertex.
    std::vector<quint32> m_ids;  ///< Per slot, the edge's index.
    bool m_open = false;
};

/*!
 * \brief Appends one triangle of \p cell to \p chunk, its corners \p a, \p b, \p c.
 * \param edges The triangle's edges in the edge table, edges[k] opposite corner k (C6b).
 * \param triangle Phase D: the display triangle's index (kNoMeshTriangle: a skirt wall).
 */
void appendTriangle(MeshChunk &chunk, const Vec3d &a, const Vec3d &b, const Vec3d &c, quint32 cell,
                    quint32 diagonalMask, const std::array<quint32, 3> &edges,
                    quint32 triangle = kNoMeshTriangle)
{
    quint32 k = 0;
    for (const Vec3d *p : {&a, &b, &c}) {
        const Vec3d offset = *p - chunk.anchor;
        MeshVertex vertex;
        vertex.position[0] = float(offset.x);
        vertex.position[1] = float(offset.y);
        vertex.position[2] = float(offset.z);
        vertex.packed = packMeshVertex(cell, k++, diagonalMask);
        std::copy(edges.begin(), edges.end(), vertex.edges);
        vertex.triangle = triangle;
        chunk.vertices.push_back(vertex);
    }
}

/*!
 * \brief The snapshot of a 2D mesh given as its topology (P5.5: shared by the results layer and
 *        the mesh layer). The vertices carry their triangle's edges' indices in the topology's
 *        wireframe order (C6b), the snapshot each edge's relative slope.
 */
std::shared_ptr<const MeshSnapshot> buildFromFan(const MeshTopology &topology,
                                                 const GeoFrame &frame, const HeightField *relief,
                                                 MeshGroundGeometry geometry)
{
    const QVector<QPointF> &scene = topology.scene;
    const std::vector<double> &bed = topology.bed;
    const std::vector<std::array<int, 3>> &fan = topology.triangles;
    const std::vector<int> &triCell = topology.triangleCell;
    const std::vector<int> &cellTri0 = topology.cellTriangle0;
    const int cellCount = topology.cellCount;
    // S5a: the edges' indices from the topology's one index (built with its edges).
    const MeshEdgeIndex &edges = topology.edgeIndex;
    const int vertexCount = scene.size();
    if (vertexCount == 0 || fan.empty() || bed.size() != std::size_t(vertexCount) ||
        triCell.size() != fan.size() || cellTri0.size() != std::size_t(cellCount) + 1 ||
        edges.size() != topology.edges.size())
        return nullptr;

    // Scalability S2: a Locator geometry on the ground carries no placement and no triangles
    // (the locator finds the cells per pixel), so a terrain tile under the mesh rebuilds nothing
    // here; its mean height (the pick's reference) is sampled.
    const bool bare = meshBuiltWithoutTriangles(frame, relief, geometry);
    // Every vertex placed once, at its bed (exaggerated as the terrain is).
    std::vector<Vec3d> world(bare ? 0 : static_cast<std::size_t>(vertexCount));
    std::vector<char> vertexOk(std::size_t(vertexCount), 0);
    double heightSum = 0.0;
    int placed = 0;
    if (bare) {
        constexpr int kHeightSamples = 4096;
        const int stride = std::max(1, vertexCount / kHeightSamples);
        for (int v = 0; v < vertexCount; ++v) {
            const double z = bed[std::size_t(v)];
            if (!std::isfinite(z))
                continue;
            vertexOk[std::size_t(v)] = 1;
            if (v % stride == 0) {
                heightSum += meshDisplayedHeight(scene[v], z, frame, relief);
                ++placed;
            }
        }
    }
    for (int v = 0; !bare && v < vertexCount; ++v) {
        const double z = bed[std::size_t(v)];
        Vec3d w;
        if (placeAtBed(scene[v], z, frame, relief, w)) {
            world[std::size_t(v)] = w;
            vertexOk[std::size_t(v)] = 1;
            heightSum += meshDisplayedHeight(scene[v], z, frame, relief);
            ++placed;
        }
    }
    std::vector<char> triangleOk(fan.size(), 0);
    for (std::size_t t = 0; t < fan.size(); ++t) {
        const auto &tri = fan[t];
        const int cell = triCell[t];
        triangleOk[t] = cell >= 0 && quint32(cell) <= kMaxMeshCells &&
                        std::all_of(tri.begin(), tri.end(), [&](int v) {
                            return v >= 0 && v < vertexCount && vertexOk[std::size_t(v)];
                        });
    }

    // A quad's two triangles share its diagonal: bit k flags the edge opposite corner k.
    std::vector<quint8> diagonalMask(fan.size(), 0);
    for (int c = 0; c < cellCount; ++c) {
        const int first = cellTri0[std::size_t(c)];
        if (cellTri0[std::size_t(c) + 1] - first != 2)
            continue;
        const std::size_t t0 = std::size_t(first);
        const std::size_t t1 = t0 + 1;
        if (!triangleOk[t0] || !triangleOk[t1])
            continue;
        std::array<int, 2> shared{-1, -1};
        int found = 0;
        for (int v : fan[t1])
            if (std::find(fan[t0].begin(), fan[t0].end(), v) != fan[t0].end() && found < 2)
                shared[std::size_t(found++)] = v;
        if (found != 2)
            continue;
        const quint64 diagonal = edgeKey(shared[0], shared[1]);
        for (std::size_t t : {t0, t1})
            for (int k = 0; k < 3; ++k)
                if (edgeKey(fan[t][std::size_t((k + 1) % 3)], fan[t][std::size_t((k + 2) % 3)]) ==
                    diagonal)
                    diagonalMask[t] |= quint8(1u << k);
    }

    auto out = std::make_shared<MeshSnapshot>();
    out->cellCount = cellCount;
    out->triangles = fan.size();
    out->revision = ++g_revision;
    out->geomRevision = topology.geomRevision;
    out->meanHeight = placed > 0 ? heightSum / placed : 0.0;
    out->onGround = meshOnGround(frame, relief);
    // S4: built bare at its bed (under any Ground, the mesh-bed Ground's default placement
    // included) the pass draws the bed's depth from the locator's tables; on the ground the
    // tiles draw the depth under the cells.
    out->ownDepth = bare && !out->onGround;

    // C6b: each edge's slope (its bed difference over its length in the canvas CRS, as 2D's
    // wireframe takes it) as a share of the steepest edge's; 0 everywhere on a level mesh.
    out->edgeSlopes.assign(topology.edges.size(), 0.0f);
    float steepest = 0.0f;
    for (std::size_t id = 0; id < topology.edges.size(); ++id) {
        const int a = topology.edges[id][0];
        const int b = topology.edges[id][1];
        if (a < 0 || a >= vertexCount || b < 0 || b >= vertexCount)
            continue;
        const double dx = scene[a].x() - scene[b].x();
        const double dy = scene[a].y() - scene[b].y();
        const double length = std::sqrt(dx * dx + dy * dy);
        const double dz = std::abs(bed[std::size_t(a)] - bed[std::size_t(b)]);
        const float slope = length > 1e-9 && std::isfinite(dz) ? float(dz / length) : 0.0f;
        out->edgeSlopes[id] = slope;
        steepest = std::max(steepest, slope);
    }
    if (steepest > 0.0f)
        for (float &slope : out->edgeSlopes)
            slope /= steepest;

    // Triangles filed by the anchor cell of their first vertex; a full chunk is followed by
    // another with the same anchor. Each carries its edges' indices, none for a diagonal.
    const double span = anchorSpan(frame);
    std::map<std::array<long long, 3>, std::size_t> openChunk;
    for (std::size_t t = 0; !bare && t < fan.size(); ++t) {
        if (!triangleOk[t])
            continue;
        const auto &tri = fan[t];
        std::array<quint32, 3> edgeIds = kNoEdges;
        for (int k = 0; k < 3; ++k)
            if ((diagonalMask[t] & (1u << k)) == 0)
                edgeIds[std::size_t(k)] =
                    edges.find(tri[std::size_t((k + 1) % 3)], tri[std::size_t((k + 2) % 3)]);
        MeshChunk &chunk = chunkFor(out->chunks, openChunk, world[std::size_t(tri[0])], span);
        appendTriangle(chunk, world[std::size_t(tri[0])], world[std::size_t(tri[1])],
                       world[std::size_t(tri[2])], quint32(triCell[t]), diagonalMask[t], edgeIds,
                       quint32(t));
    }

    // P5.3 (R1): the boundary, and the skirt from it to the base height. A skirt wall carries the
    // cell its edge belongs to and masks every edge, so it shows the cell's color without lines.
    // On the ground (owner 2026-12-10) the vertices stand on the terrain: no gap, no skirt.
    const double base = relief ? relief->baseHeight() : 0.0;
    std::map<std::array<long long, 3>, std::size_t> openSkirtChunk;
    for (const BoundaryLoop &loop : boundaryLoopsOf(fan, triangleOk)) {
        std::vector<Vec3d> points;
        std::vector<QPointF> canvas;
        points.reserve(loop.vertices.size());
        canvas.reserve(loop.vertices.size());
        for (int v : loop.vertices) {
            if (!bare)
                points.push_back(world[std::size_t(v)]);
            canvas.emplace_back(scene[v].x(), -scene[v].y());
        }
        for (std::size_t i = 0; !out->onGround && i < loop.triangles.size(); ++i) {
            const int a = loop.vertices[i];
            const int b = loop.vertices[(i + 1) % loop.vertices.size()];
            Vec3d baseA;
            Vec3d baseB;
            if (!frame.canvasToWorld(scene[a].x(), -scene[a].y(), base, baseA) ||
                !frame.canvasToWorld(scene[b].x(), -scene[b].y(), base, baseB))
                continue;
            // S4: a bare geometry at the bed places its boundary vertices here alone.
            Vec3d topA;
            Vec3d topB;
            if (bare) {
                if (!placeAtBed(scene[a], bed[std::size_t(a)], frame, relief, topA) ||
                    !placeAtBed(scene[b], bed[std::size_t(b)], frame, relief, topB))
                    continue;
            } else {
                topA = world[std::size_t(a)];
                topB = world[std::size_t(b)];
            }
            const auto cell = quint32(triCell[std::size_t(loop.triangles[i])]);
            MeshChunk &chunk = chunkFor(out->skirt, openSkirtChunk, topA, span);
            appendTriangle(chunk, topA, topB, baseB, cell, 7u, kNoEdges);
            appendTriangle(chunk, topA, baseB, baseA, cell, 7u, kNoEdges);
        }
        if (!bare)
            out->boundaryLoops.push_back(std::move(points));
        out->boundaryLoopsCanvas.push_back(std::move(canvas));
    }
    // Owner 2026-12-10: where every vertex stands and each cell's edges by the mesh layer's edge
    // slots (mesh::edgeEndpoints: slot e is (v[e + 1], v[e + 2])), so a highlighted vertex or edge
    // is found in the geometry (buildMeshSelection).
    out->cellEdges.assign(std::size_t(cellCount),
                          {kNoMeshEdge, kNoMeshEdge, kNoMeshEdge, kNoMeshEdge});
    for (std::size_t c = 0; c < topology.cells.size() && c < std::size_t(cellCount); ++c) {
        const std::array<int, 4> &cell = topology.cells[c];
        const int nv = cell[3] >= 0 ? 4 : 3;
        for (int e = 0; e < nv; ++e)
            out->cellEdges[c][std::size_t(e)] =
                edges.find(cell[std::size_t((e + 1) % nv)], cell[std::size_t((e + 2) % nv)]);
    }
    out->vertexWorld = std::move(world);
    out->vertexPlaced = std::move(vertexOk);
    return out;
}

} // namespace

bool meshBuiltWithoutTriangles(const GeoFrame &frame, const HeightField *relief,
                               MeshGroundGeometry geometry)
{
    // S4: at the bed as well (the bed's depth is drawn from the locator's tables,
    // MeshSnapshot::ownDepth); on the mesh-bed Ground the cells on it are the ground's depth
    // (kept, as before); the flat frame keeps the triangles.
    return geometry == MeshGroundGeometry::Locator && frame.isGlobe() &&
           (!meshOnGround(frame, relief) || relief->kind() != HeightField::SurfaceKind::Mesh);
}

double meshDisplayedHeight(const QPointF &scene, double bed, const GeoFrame &frame,
                           const HeightField *relief)
{
    double ground = 0.0;
    if (groundUnder(scene, frame, relief, ground))
        return ground;
    return relief ? relief->relief(bed) : bed;
}

std::size_t MeshSnapshot::vertexCount() const
{
    std::size_t n = 0;
    for (const MeshChunk &chunk : chunks)
        n += chunk.vertices.size();
    return n;
}

MeshTopology meshTopology(const SWMM2DResultsLayer &layer)
{
    MeshTopology topology;
    topology.scene = layer.m_sceneVerts;
    topology.bed = layer.vertexBedElevations();
    topology.triangles = layer.triVertexIndices();
    topology.triangleCell = layer.triCellMap();
    topology.cellTriangle0 = layer.cellTriRange();
    topology.cellCount = layer.cellCount();
    topology.cells = layer.cellVertexIndices();
    topology.geomRevision = layer.geomRevision();
    // C6b: the edges as the layer's wireframe files them (its m_sceneEdges walk): each cell's
    // polygon edges in cell order, the first writer keeping a shared edge. S5a: indexed as filed.
    const int vertexCount = layer.m_sceneVerts.size();
    const auto walk = [&](const auto &side) {
        for (const std::array<int, 4> &cell : layer.cellVertexIndices()) {
            const int nv = cell[3] >= 0 ? 4 : 3;
            for (int k = 0; k < nv; ++k) {
                const int a = cell[std::size_t(k)];
                const int b = cell[std::size_t((k + 1) % nv)];
                if (a >= 0 && b >= 0 && a < vertexCount && b < vertexCount)
                    side(a, b);
            }
        }
    };
    EdgeWalk edges(vertexCount);
    walk([&](int a, int b) { edges.count(a, b); });
    walk([&](int a, int b) {
        if (edges.add(a, b, quint32(topology.edges.size())))
            topology.edges.push_back({a, b});
    });
    topology.edgeIndex = edges.finish();
    return topology;
}

MeshTopology meshTopology(const SWMM2DMeshLayer &layer, double metersPerUnit)
{
    MeshTopology topology;
    const mesh::MeshResult &mesh = layer.mesh();
    const int vertexCount = int(mesh.vertices.size());
    const int cellCount = int(mesh.triangles.size());
    const QVector<qint32> &start = layer.m_cellSceneStart;
    if (vertexCount == 0 || layer.m_sceneNodes.size() != vertexCount ||
        start.size() != cellCount + 1)
        return topology;
    topology.scene.resize(vertexCount);
    topology.bed.resize(static_cast<std::size_t>(vertexCount));
    for (int v = 0; v < vertexCount; ++v) {
        topology.scene[v] = layer.m_sceneNodes[v].pt;
        topology.bed[std::size_t(v)] = mesh.vertices[v].z * metersPerUnit;
    }
    // The cells the layer draws (a non-empty fan range), split as its own fan is.
    std::vector<std::array<int, 3>> &fan = topology.triangles;
    std::vector<int> &triCell = topology.triangleCell;
    std::vector<int> &cellTri0 = topology.cellTriangle0;
    cellTri0.assign(std::size_t(cellCount) + 1, 0);
    fan.reserve(std::size_t(layer.m_sceneTris.size()));
    triCell.reserve(std::size_t(layer.m_sceneTris.size()));
    for (int c = 0; c < cellCount; ++c) {
        cellTri0[std::size_t(c)] = int(fan.size());
        if (start[c + 1] <= start[c])
            continue;
        const mesh::CellGeom geom = mesh::cellGeom(mesh.vertices, mesh.triangles[c]);
        for (int s = 0; s < geom.nSub; ++s) {
            fan.push_back(geom.sub[std::size_t(s)]);
            triCell.push_back(c);
        }
    }
    cellTri0[std::size_t(cellCount)] = int(fan.size());
    topology.cellCount = cellCount;
    topology.cells.assign(std::size_t(cellCount), {-1, -1, -1, -1});
    for (int c = 0; c < cellCount; ++c) {
        const mesh::MeshTriangle &t = mesh.triangles[c];
        for (int k = 0; k < t.vertexCount(); ++k)
            topology.cells[std::size_t(c)][std::size_t(k)] = t.vertex(k);
    }
    topology.geomRevision = layer.geomRevision();
    // C6b: the edges as the layer's wireframe files them (buildMeshHeavyGeom's walk over every
    // cell with its vertices in range): the cell's polygon edges in order, the first writer
    // keeping a shared edge, so an edge's index reads its attribute values. S5a: indexed as
    // filed.
    const auto walk = [&](const auto &side) {
        for (int c = 0; c < cellCount; ++c) {
            const mesh::MeshTriangle &t = mesh.triangles[c];
            const int nv = t.vertexCount();
            bool valid = true;
            for (int k = 0; k < nv && valid; ++k)
                valid = t.vertex(k) >= 0 && t.vertex(k) < vertexCount;
            if (!valid)
                continue;
            for (int j = 0; j < nv; ++j) {
                int a = -1;
                int b = -1;
                mesh::edgeEndpoints(t, (j + nv - 1) % nv, a, b);
                if (a >= 0 && b >= 0 && a < vertexCount && b < vertexCount)
                    side(a, b);
            }
        }
    };
    EdgeWalk edges(vertexCount);
    walk([&](int a, int b) { edges.count(a, b); });
    walk([&](int a, int b) {
        if (edges.add(a, b, quint32(topology.edges.size())))
            topology.edges.push_back({a, b});
    });
    topology.edgeIndex = edges.finish();
    return topology;
}

quint32 MeshEdgeIndex::find(int a, int b) const
{
    if (a > b)
        std::swap(a, b);
    if (a < 0 || std::size_t(a) + 1 >= start.size())
        return kNoMeshEdge;
    for (quint32 i = start[std::size_t(a)]; i < start[std::size_t(a) + 1]; ++i)
        if (ends[i] == b)
            return ids[i];
    return kNoMeshEdge;
}

MeshEdgeIndex meshEdgeIndex(const std::vector<std::array<int, 2>> &edges, int vertexCount)
{
    EdgeWalk walk(vertexCount);
    const auto inRange = [&](const std::array<int, 2> &edge) {
        return edge[0] >= 0 && edge[1] >= 0 && edge[0] < vertexCount && edge[1] < vertexCount;
    };
    for (const std::array<int, 2> &edge : edges)
        if (inRange(edge))
            walk.count(edge[0], edge[1]);
    for (std::size_t e = 0; e < edges.size(); ++e)
        if (inRange(edges[e]))
            walk.add(edges[e][0], edges[e][1], quint32(e));
    return walk.finish();
}

std::shared_ptr<const MeshSnapshot> buildMeshSnapshot(const MeshTopology &topology,
                                                      const GeoFrame &frame,
                                                      const HeightField *relief,
                                                      MeshGroundGeometry geometry)
{
    return buildFromFan(topology, frame, relief, geometry);
}

std::shared_ptr<const MeshSnapshot> buildMeshSnapshot(const SWMM2DResultsLayer &layer,
                                                      const GeoFrame &frame,
                                                      const HeightField *relief,
                                                      MeshGroundGeometry geometry)
{
    return buildFromFan(meshTopology(layer), frame, relief, geometry);
}

std::shared_ptr<const MeshSnapshot>
buildMeshSnapshot(const SWMM2DMeshLayer &layer, const GeoFrame &frame, const HeightField *relief,
                  double metersPerUnit, MeshGroundGeometry geometry)
{
    return buildFromFan(meshTopology(layer, metersPerUnit), frame, relief, geometry);
}

namespace
{

/*! \brief Straight RGBA8, red in the lowest byte. */
quint32 packColor(const QColor &color)
{
    const QColor rgb = color.toRgb();
    return quint32(rgb.red()) | (quint32(rgb.green()) << 8) | (quint32(rgb.blue()) << 16) |
           (quint32(rgb.alpha()) << 24);
}

/*! \brief \p top over \p under, straight RGBA8. */
quint32 overColor(quint32 top, quint32 under)
{
    const double at = double(top >> 24) / 255.0;
    const double au = double(under >> 24) / 255.0;
    const double a = at + au * (1.0 - at);
    if (a <= 0.0)
        return 0;
    quint32 out = quint32(std::lround(a * 255.0)) << 24;
    for (int shift : {0, 8, 16}) {
        const double t = double((top >> shift) & 0xff);
        const double u = double((under >> shift) & 0xff);
        out |= quint32(std::clamp(std::lround((t * at + u * au * (1.0 - at)) / a), 0L, 255L))
               << shift;
    }
    return out;
}

/*! \brief The displayed depth of cell \p c (its first display triangle's), NaN without one. */
float cellDepth(const SWMM2DResultsLayer &layer, int c)
{
    const std::vector<int> &range = layer.cellTriRange();
    if (std::size_t(c) + 1 >= range.size() || range[std::size_t(c) + 1] <= range[std::size_t(c)])
        return std::numeric_limits<float>::quiet_NaN();
    return layer.sceneTriangleDepth(range[std::size_t(c)]);
}

/*!
 * \brief The displayed water level of results cell \p c (P5.8b): its corners' mean bed through
 *        \p relief whatever the mesh's placement (owner 2026-12-09: the water at its level),
 *        plus its depth, exaggerated as the water is. False when the cell has no corner with a
 *        bed.
 */
bool cellWaterLevel(const SWMM2DResultsLayer &results, int c, const HeightField *relief,
                    double &level)
{
    const std::vector<std::array<int, 4>> &cells = results.cellVertexIndices();
    if (c < 0 || std::size_t(c) >= cells.size())
        return false;
    const std::vector<double> &bed = results.vertexBedElevations();
    double sum = 0.0;
    int corners = 0;
    for (int v : cells[std::size_t(c)])
        if (v >= 0 && std::size_t(v) < bed.size() && std::isfinite(bed[std::size_t(v)])) {
            sum += bedHeight(bed[std::size_t(v)], relief);
            ++corners;
        }
    if (corners == 0)
        return false;
    const float depth = cellDepth(results, c);
    const double heightScale = relief ? relief->exaggeration() : 1.0;
    level =
        sum / corners + (std::isfinite(depth) && depth > 0.0f ? double(depth) * heightScale : 0.0);
    return true;
}

/*!
 * \brief The flat cell depth fill (SWMM2DResultsQSGRenderer's buildFillPass with perVertex off):
 *        each wet cell's depth through the row's scheme over depthFillRange; dry cells and cells
 *        below the range without a below color draw nothing.
 */
void depthFillColors(const SWMM2DResultsLayer &layer,
                     const OpenSWMM::Render::ScalarFillStyle &style, double opacity,
                     std::vector<quint32> &out)
{
    const double dryDepth = layer.dryDepth();
    const auto [vMin, vMax] = layer.depthFillRange(&style, dryDepth);
    const bool classified = style.classified();
    QVector<double> edges;
    int bandCount = 1;
    if (classified) {
        const QVector<double> samples =
            style.scheme().rangeMode() == OpenSWMM::Render::RangeMode::PerFrameAutoStretch
                ? layer.currentDepthSamples(true)
                : layer.depthClassificationSamples(style.scheme());
        edges = style.scheme().levelEdges(vMin, vMax, samples);
        bandCount = std::max(1, int(edges.size()) - 1);
    }
    const OpenSWMM::Render::ClassificationColorSampler colors(style.scheme(), vMin, vMax,
                                                              classified ? bandCount : 0);
    for (int c = 0; c < layer.cellCount(); ++c) {
        const float depth = cellDepth(layer, c);
        if (!std::isfinite(depth) || depth <= dryDepth)
            continue;
        QColor color = classified && edges.size() >= 2 ? colors.classifiedColor(depth, edges)
                                                       : colors.valueColor(depth);
        if (!color.isValid() || color.alpha() == 0)
            continue;
        color.setAlphaF(float(color.alphaF() * opacity));
        out[std::size_t(c)] = overColor(packColor(color), out[std::size_t(c)]);
    }
}

/*!
 * \brief The contour band row's classes as 2D's band pass makes them: the band scheme's levels
 *        from 0 to the run's maximum depth, the scheme's below and above colors as outer bands,
 *        each band's color at the row's opacity (straight RGBA8). False without the row's style
 *        or two levels.
 */
bool depthBandClasses(const SWMM2DResultsLayer &layer,
                      const OpenSWMM::Render::ContourBandSublayer &sub, std::vector<double> &levels,
                      std::vector<quint32> &colors)
{
    const OpenSWMM::Render::ContourBandStyle *bs = sub.bandStyle();
    if (!bs)
        return false;
    constexpr double kBandFloor = 0.0; // The 2D band block's dry depth: the frame drops dry cells.
    const double maxDepth = std::max(layer.maxDepth(), kBandFloor + 1e-9);
    const QVector<double> edges = bs->scheme().levelEdges(
        kBandFloor, maxDepth, layer.depthClassificationSamples(bs->scheme()));
    levels.assign(edges.cbegin(), edges.cend());
    if (levels.size() < 2)
        return false;
    bool outerBelow = false;
    bool outerAbove = false;
    if (bs->scheme().belowColor().isValid() && kBandFloor < levels.front()) {
        levels.insert(levels.begin(), kBandFloor);
        outerBelow = true;
    }
    if (bs->scheme().aboveColor().isValid() && maxDepth > levels.back()) {
        levels.push_back(maxDepth);
        outerAbove = true;
    }
    const int bandCount = int(levels.size()) - 1;
    outerBelow = outerBelow && bandCount >= 2;
    outerAbove = outerAbove && bandCount >= 2;
    const int schemeBands = std::max(1, bandCount - (outerBelow ? 1 : 0) - (outerAbove ? 1 : 0));
    const double opacity = std::clamp<double>(sub.opacity(), 0.0, 1.0);
    colors.assign(static_cast<std::size_t>(bandCount), 0u);
    for (int i = 0; i < bandCount; ++i) {
        QColor color;
        if (outerBelow && i == 0)
            color = bs->scheme().belowColor();
        else if (outerAbove && i == bandCount - 1)
            color = bs->scheme().aboveColor();
        else
            color = bs->colorForBand(std::clamp(i - (outerBelow ? 1 : 0), 0, schemeBands - 1),
                                     schemeBands);
        color.setAlphaF(float(color.alphaF() * opacity));
        colors[std::size_t(i)] = packColor(color);
    }
    return true;
}

/*!
 * \brief The contour band row as its flat per-cell classification (the 2D renderer's
 *        emitFlatCells): each wet cell in the band of its depth among depthBandClasses(). Its
 *        smooth bands are drawn per pixel where the view draws the fields (buildMeshFields).
 */
void bandColors(const SWMM2DResultsLayer &layer, const OpenSWMM::Render::ContourBandSublayer &sub,
                std::vector<quint32> &out)
{
    std::vector<double> levels;
    std::vector<quint32> colors;
    if (!depthBandClasses(layer, sub, levels, colors))
        return;
    const int bandCount = int(colors.size());
    const double dryDepth = layer.dryDepth();
    for (int c = 0; c < layer.cellCount(); ++c) {
        const float depth = cellDepth(layer, c);
        if (!std::isfinite(depth) || depth <= dryDepth || depth < levels.front())
            continue;
        int index = int(std::upper_bound(levels.begin() + 1, levels.end() - 1, double(depth)) -
                        (levels.begin() + 1));
        index = std::clamp(index, 0, bandCount - 1);
        if ((colors[std::size_t(index)] >> 24) == 0)
            continue;
        out[std::size_t(c)] = overColor(colors[std::size_t(index)], out[std::size_t(c)]);
    }
}

// ---- P5.5 (R2): the terrain fill and the edges, as SWMM2DMeshQSGRenderer draws them ---------

/*!
 * \struct CellValues
 * \brief What a cell row colors by: one value per cell (NaN where unset), the classification range
 *        and, for data-driven class edges, the samples.
 */
struct CellValues {
    std::vector<double> values;
    double min = 0.0;
    double max = 0.0;
    bool hasData = false;
    std::function<QVector<double>()> samples;
};

/*! \brief SWMM2DMeshQSGRenderer's: class edges that depend on the data need samples. */
bool schemeNeedsSamples(const OpenSWMM::Render::ClassificationScheme &scheme)
{
    const auto method = scheme.method();
    return method == OpenSWMM::Render::BinMethod::Quantile ||
           method == OpenSWMM::Render::BinMethod::NaturalBreaks ||
           method == OpenSWMM::Render::BinMethod::StdDev;
}

/*! \brief \p rgb at alpha \p alpha, straight RGBA8. */
quint32 packRgb(const QColor &rgb, quint8 alpha)
{
    const QColor c = rgb.toRgb();
    return quint32(c.red()) | (quint32(c.green()) << 8) | (quint32(c.blue()) << 16) |
           (quint32(alpha) << 24);
}

/*!
 * \brief Paints a cell row over \p out by SWMM2DMeshQSGRenderer's fill pass (Pass 1): flat when
 *        the ramp gate is off (or the bed is flat in the elevation mode), else the row's value
 *        through its scheme (the historic Terrain ramp when the scheme is the default), one
 *        palette color per category, the no-data color for an unset attribute, cells below the
 *        ramp without a below color and hidden categories left out, class, below and above alphas
 *        scaling the fill's. Deviations (sub-plan P5.5): one color per cell; alpha 255 times the
 *        row's opacity, as nothing is under the footprint in 3D; no 2D hillshade.
 * \param elevation The cells' beds in the layer's units, and the bed's range.
 * \param attribute The values of a cell attribute key.
 * \param imageryOnTheBed Owner 2026-12-11 (I3): the ground decal paints imagery on the bed; the
 *        flat fill is left to it (the ramp and category colors are the row's own display).
 */
void paintCellRow(const OpenSWMM::Render::MeshFillSublayer &row, const CellValues &elevation,
                  const std::function<CellValues(const QByteArray &)> &attribute,
                  std::vector<quint32> &out, bool imageryOnTheBed)
{
    using OpenSWMM::Render::ClassificationScheme;
    const OpenSWMM::Render::MeshFillStyle *style = row.fillStyle();
    if (!style || !style->fill() || !row.isVisible() || row.opacity() <= 0.0)
        return;
    const auto alpha = quint8(std::lround(255.0 * std::clamp<double>(row.opacity(), 0.0, 1.0)));
    const bool useRamp = style->useElevationRamp();
    const bool attrMode = useRamp && !style->colorsByElevation();
    const bool catMode = attrMode && style->colorsByCategory();
    const bool hasElevation = elevation.hasData && elevation.max > elevation.min;
    if (!(hasElevation || attrMode) || !useRamp) {
        if (imageryOnTheBed) // I3: the imagery is the bed's flat fill
            return;
        const quint32 flat = packRgb(style->fillColor(), alpha);
        for (quint32 &cell : out)
            cell = overColor(flat, cell);
        return;
    }

    const CellValues attributeValues =
        attrMode ? attribute(style->colorByAttributeKey()) : CellValues{};
    const CellValues &source = attrMode ? attributeValues : elevation;
    double cMin = elevation.min;
    double cMax = elevation.max;
    if (attrMode) {
        cMin = source.hasData ? source.min : 0.0;
        cMax = source.hasData ? source.max : 1.0;
        if (!(cMax > cMin))
            cMax = cMin + 1.0;
    }
    const double invRange = cMax > cMin ? 1.0 / (cMax - cMin) : 0.0;
    const ClassificationScheme scheme = style->scheme();
    const bool classified = scheme.mode() == ClassificationScheme::ClassMode::Classified;
    const QString rampName = scheme.rampName();
    const bool terrainRamp =
        rampName.isEmpty() || rampName.compare(QLatin1String("terrain"), Qt::CaseInsensitive) == 0;
    const QColor below = scheme.belowColor();
    const QColor above = scheme.aboveColor();
    const bool schemeDrivesColor = attrMode || classified || scheme.useCustomRange() ||
                                   scheme.invertRamp() || !terrainRamp || scheme.logScale() ||
                                   below.isValid() || above.isValid();
    const auto colorRange = scheme.effectiveRange(cMin, cMax);
    double rampStart = colorRange.first;
    if (scheme.logScale()) {
        const double floor = ClassificationScheme::logFloor(colorRange.first, colorRange.second);
        if (std::isfinite(floor) && colorRange.second > floor)
            rampStart = std::max(rampStart, floor);
    }
    const QVector<double> classEdges =
        classified
            ? scheme.levelEdges(cMin, cMax,
                                schemeNeedsSamples(scheme) && source.samples ? source.samples()
                                                                             : QVector<double>{})
            : QVector<double>{};
    std::vector<quint8> classAlphas;
    bool anyClassAlpha = false;
    if (classified && !catMode) {
        const int classes = std::max(1, int(classEdges.size()) - 1);
        classAlphas.resize(std::size_t(classes), 255);
        for (int i = 0; i < classes; ++i) {
            classAlphas[std::size_t(i)] = quint8(scheme.colorForClass(i, classes).alpha());
            anyClassAlpha = anyClassAlpha || classAlphas[std::size_t(i)] != 255;
        }
    }
    const RasterColorRamp terrain = RasterColorRamp::terrain();
    const QColor noData = style->noDataColor();
    const std::size_t n = std::min(out.size(), source.values.size());
    for (std::size_t c = 0; c < n; ++c) {
        const double value = source.values[c];
        const bool ok = !attrMode || std::isfinite(value);
        if (!catMode && ok && (!std::isfinite(value) || (value < rampStart && !below.isValid())))
            continue;
        if (catMode && ok && !style->categoryVisible(int(std::lround(value))))
            continue;
        QColor rgb;
        if (attrMode && !ok)
            rgb = noData;
        else if (catMode)
            rgb = style->categoryColorForValue(int(std::lround(value)));
        else if (schemeDrivesColor)
            rgb = classified ? scheme.colorForClassified(value, classEdges)
                             : scheme.colorForValue(value, cMin, cMax);
        else
            rgb = terrain.colorAt(std::clamp((value - cMin) * invRange, 0.0, 1.0));
        quint8 a = alpha;
        if (anyClassAlpha && ok) {
            const int index = ClassificationScheme::classIndexFor(value, classEdges);
            if (index >= 0 && std::size_t(index) < classAlphas.size())
                a = OpenSWMM::Render::premul(classAlphas[std::size_t(index)], alpha);
        }
        if (!catMode && ok && schemeDrivesColor) {
            if (value < rampStart && below.isValid())
                a = OpenSWMM::Render::premul(quint8(below.alpha()), alpha);
            else if (value > colorRange.second && above.isValid())
                a = OpenSWMM::Render::premul(quint8(above.alpha()), alpha);
        }
        if (a > 0)
            out[c] = overColor(packRgb(rgb, a), out[c]);
    }
}

/*!
 * \brief Owner 2026-12-12: a layer's own opacity (the layer tree's column) over what its rows
 *        painted, as 2D's layer item scales its rows' pixels (3D read only whether it was zero).
 */
double layerFactor(const OpenSWMMVisLayer &layer)
{
    return std::clamp<double>(layer.opacity(), 0.0, 1.0);
}

/*! \brief Each straight RGBA8 color's alpha times \p factor (1 leaves them). */
void fadeColors(std::vector<quint32> &colors, double factor)
{
    if (factor >= 1.0)
        return;
    for (quint32 &color : colors)
        if (color >> 24)
            color = (color & 0x00ffffffu) |
                    (quint32(std::lround(double(color >> 24) * factor)) << 24);
}

/*! \brief A premultiplied pixel's four channels times \p factor. */
QRgb fadePremultiplied(QRgb color, double factor)
{
    return qRgba(int(std::lround(qRed(color) * factor)), int(std::lround(qGreen(color) * factor)),
                 int(std::lround(qBlue(color) * factor)), int(std::lround(qAlpha(color) * factor)));
}

/*! \brief The layer's opacity over the edges a snapshot carries: the color and the strokes. */
void fadeEdges(MeshColorsSnapshot &out, double factor)
{
    if (factor >= 1.0)
        return;
    if (out.edgeColor.isValid())
        out.edgeColor.setAlphaF(float(out.edgeColor.alphaF() * factor));
    fadeColors(out.edgeColors, factor);
}

/*!
 * \brief The edges a row draws over the cells (the 2D wireframe's base stroke): its width (at
 *        least 0.1 px) and its color at the row's opacity; false when it draws none (hidden,
 *        transparent or no pen).
 */
bool edgeStyleOf(const OpenSWMM::Render::MeshEdgeSublayer *row, double &width, QColor &color)
{
    if (!row || !row->isVisible() || row->opacity() <= 0.0)
        return false;
    const OpenSWMM::Render::MeshEdgeStyle *style = row->edgeStyle();
    if (!style || style->dashPattern() == Qt::NoPen)
        return false;
    QColor c = style->color();
    c.setAlpha(
        int(std::clamp(c.alpha() * std::clamp<double>(row->opacity(), 0.0, 1.0), 0.0, 255.0)));
    if (c.alpha() <= 0)
        return false;
    width = std::max(0.1, style->lineWidthPx());
    color = c;
    return true;
}

/*! \brief The topmost edge row of \p layer that draws edges, into \p out; null for none. */
const OpenSWMM::Render::MeshEdgeSublayer *meshLayerEdges(const SWMM2DMeshLayer &layer,
                                                         MeshColorsSnapshot &out)
{
    const QList<OpenSWMM::Render::MeshEdgeSublayer *> rows = layer.edgeRows();
    for (auto it = rows.crbegin(); it != rows.crend(); ++it)
        if (edgeStyleOf(*it, out.edgeWidth, out.edgeColor))
            return *it;
    return nullptr;
}

/*!
 * \brief C6b: the per-edge strokes of \p row over \p geometry's edges, as 2D draws the row
 *        (SWMM2DResultsQSGRenderer's wireframe, SWMM2DMeshQSGRenderer's edge rows). A row
 *        colored or sized by an edge attribute (\p mesh given: the layer whose values the keys
 *        read, parallel to the geometry's edges) takes the scheme's or the palette's color and
 *        the width from widthMinPx to widthMaxPx along the key's range, the no-data color and
 *        the base width without a value, nothing (alpha 0) for a hidden category. Otherwise,
 *        with the slope emphasis on and a sloping mesh, the edges over the slope break (a
 *        share of the steepest edge) take the wide width and color; the mesh layer's row
 *        takes its customized scheme's break and end colors. S5e E3'(b): that rule goes in
 *        \p out's slopeStrokes (the shader applies it to the geometry's edge slopes), so
 *        \p out's arrays stay empty but for a keyed row.
 * \param mesh The mesh layer the row's attribute keys read, or null (the results layer's
 *        row has none; 2D draws it by slope alone).
 */
void edgeStrokesOf(const OpenSWMM::Render::MeshEdgeSublayer &row, const MeshSnapshot &geometry,
                   const SWMM2DMeshLayer *mesh, MeshColorsSnapshot &out)
{
    using OpenSWMM::Render::ClassificationScheme;
    const OpenSWMM::Render::MeshEdgeStyle *style = row.edgeStyle();
    const std::size_t count = geometry.edgeSlopes.size();
    if (!style || count == 0)
        return;
    const double opacity = std::clamp<double>(row.opacity(), 0.0, 1.0);
    const auto packAt = [&](const QColor &color) { // straight RGBA8 at the row's opacity
        QColor rgb = color.toRgb();
        rgb.setAlpha(int(std::lround(rgb.alpha() * opacity)));
        return packColor(rgb);
    };
    const ClassificationScheme &scheme = style->scheme();
    const QByteArray colorKey = mesh ? style->colorByAttributeKey() : QByteArray();
    const QByteArray widthKey = mesh ? style->widthByAttributeKey() : QByteArray();
    if (!colorKey.isEmpty() || !widthKey.isEmpty()) {
        // The keyed row (AttributeColorer and AttributeScaler): a key whose values are not the
        // geometry's edges (another mesh) reads as no values, the base color and width.
        const auto valuesOf = [&](const QByteArray &key) -> const QVector<float> * {
            if (key.isEmpty())
                return nullptr;
            const QVector<float> &values = mesh->edgeAttributeValues(key);
            return values.size() == int(count) ? &values : nullptr;
        };
        const QVector<float> *colorValues = valuesOf(colorKey);
        const bool category = colorValues && style->colorsByCategory();
        double lo = 0.0;
        double hi = 1.0;
        bool classified = false;
        QVector<double> classEdges;
        if (colorValues) {
            if (!mesh->edgeAttributeRange(colorKey, &lo, &hi)) {
                lo = 0.0;
                hi = 1.0;
            }
            if (!(hi > lo))
                hi = lo + 1.0;
            classified = !category && scheme.mode() == ClassificationScheme::ClassMode::Classified;
            if (classified)
                classEdges = scheme.levelEdges(lo, hi,
                                               schemeNeedsSamples(scheme)
                                                   ? mesh->edgeAttributeSamples(colorKey)
                                                   : QVector<double>{});
        }
        const QVector<float> *widthValues = valuesOf(widthKey);
        double widthLo = 0.0;
        double widthHi = 1.0;
        const bool sized = widthValues && mesh->edgeAttributeRange(widthKey, &widthLo, &widthHi);
        out.edgeColors.assign(count, 0u);
        out.edgeWidths.assign(count, float(style->lineWidthPx()));
        for (std::size_t e = 0; e < count; ++e) {
            QColor color = style->color();
            if (colorValues) {
                const float value = (*colorValues)[int(e)];
                if (!std::isfinite(value)) {
                    color = style->noDataColor();
                } else if (category) {
                    const int c = int(std::lround(value));
                    if (!style->categoryVisible(c))
                        continue; // alpha 0: not drawn
                    color = style->categoryColorForValue(c);
                } else {
                    color = classified ? scheme.colorForClassified(double(value), classEdges)
                                       : scheme.colorForValue(double(value), lo, hi);
                }
            }
            out.edgeColors[e] = packAt(color);
            if (sized && std::isfinite((*widthValues)[int(e)])) {
                const double t = widthHi > widthLo
                                     ? std::clamp((double((*widthValues)[int(e)]) - widthLo) /
                                                      (widthHi - widthLo),
                                                  0.0, 1.0)
                                     : 0.0;
                out.edgeWidths[e] =
                    float(style->widthMinPx() + (style->widthMaxPx() - style->widthMinPx()) * t);
            }
        }
        return;
    }
    // The slope emphasis: over a share of the steepest edge; a level mesh (no edge slopes) has
    // none, and the mesh layer's row needs its relief (hasElev) as its 2D renderer does.
    if (!style->useSlopeDrivenWidth() ||
        std::none_of(geometry.edgeSlopes.cbegin(), geometry.edgeSlopes.cend(),
                     [](float s) { return s > 0.0f; }) ||
        (mesh && !(mesh->zMax() > mesh->zMin())))
        return;
    double split = style->slopeBreak();
    QColor thin = style->color();
    QColor wide = style->wideColor();
    if (mesh) {
        // slopeLookOf: a customized scheme (not the seeded two manual classes) gives the break
        // (its first interior level over 0 to 1) and its first and last class colors.
        const bool customized =
            scheme.mode() == ClassificationScheme::ClassMode::Classified &&
            (scheme.classCount() != 2 || scheme.method() != OpenSWMM::Render::BinMethod::Manual);
        if (customized && scheme.classCount() >= 2) {
            const QVector<double> levels = scheme.levelEdges(0.0, 1.0, {});
            if (levels.size() >= 3)
                split = levels[1];
            thin = scheme.colorForClass(0, scheme.classCount());
            wide = scheme.colorForClass(scheme.classCount() - 1, scheme.classCount());
        }
    }
    out.slopeStrokes.on = true;
    out.slopeStrokes.split = float(split);
    out.slopeStrokes.thinColor = packAt(thin);
    out.slopeStrokes.wideColor = packAt(wide);
    out.slopeStrokes.thinWidth = float(std::max(0.1, style->lineWidthPx()));
    out.slopeStrokes.wideWidth = float(std::max(0.1, style->wideWidthPx()));
}

/*! \brief The mesh layer's cells' corner-mean beds, in its units, and its bed range. */
CellValues meshLayerBeds(const SWMM2DMeshLayer &layer)
{
    const mesh::MeshResult &mesh = layer.mesh();
    CellValues out;
    out.values.assign(std::size_t(mesh.triangles.size()), std::numeric_limits<double>::quiet_NaN());
    const int vertexCount = int(mesh.vertices.size());
    for (int c = 0; c < int(mesh.triangles.size()); ++c) {
        const mesh::MeshTriangle &t = mesh.triangles[c];
        double sum = 0.0;
        int corners = 0;
        bool valid = true;
        for (int v : {t.v0, t.v1, t.v2, t.v3}) {
            if (v < 0 && corners == 3)
                break; // a triangle
            if (v < 0 || v >= vertexCount) {
                valid = false;
                break;
            }
            sum += mesh.vertices[v].z;
            ++corners;
        }
        if (valid && corners >= 3)
            out.values[std::size_t(c)] = sum / corners;
    }
    out.min = layer.zMin();
    out.max = layer.zMax();
    out.hasData = !mesh.vertices.isEmpty();
    out.samples = [&layer] { return layer.elevationSamples(); };
    return out;
}

/*! \brief A mesh layer's cell attribute per cell (its first display triangle's value). */
CellValues meshLayerAttribute(const SWMM2DMeshLayer &layer, const QByteArray &key)
{
    const QVector<float> &perTriangle = layer.cellAttributeValues(key);
    const QVector<qint32> &start = layer.m_cellSceneStart;
    const int cellCount = int(layer.mesh().triangles.size());
    CellValues out;
    out.values.assign(std::size_t(cellCount), std::numeric_limits<double>::quiet_NaN());
    for (int c = 0; c + 1 < start.size() && c < cellCount; ++c)
        if (start[c + 1] > start[c] && start[c] < perTriangle.size())
            out.values[std::size_t(c)] = double(perTriangle[start[c]]);
    out.hasData = layer.cellAttributeRange(key, &out.min, &out.max);
    out.samples = [&layer, key] { return layer.cellAttributeSamples(key); };
    return out;
}

/*! \brief Paints every cell row of a mesh layer over \p out, in paint order. */
void paintMeshLayerRows(const SWMM2DMeshLayer &layer, std::vector<quint32> &out,
                        bool imageryOnTheBed)
{
    const QList<OpenSWMM::Render::MeshFillSublayer *> rows = layer.cellRows();
    if (rows.isEmpty())
        return;
    const CellValues beds = meshLayerBeds(layer);
    const auto attribute = [&layer](const QByteArray &key) {
        return meshLayerAttribute(layer, key);
    };
    for (const OpenSWMM::Render::MeshFillSublayer *row : rows)
        if (row)
            paintCellRow(*row, beds, attribute, out, imageryOnTheBed);
}

/*!
 * \brief A scalar row's flat cell fill over \p out (2D's flat cell fill): each cell's
 *        cellColors() at the layer's current time.
 */
void paintRowCells(const SWMM2DResultsLayer &layer,
                   const OpenSWMM::Render::ResultScalarSublayer &row, std::vector<quint32> &out)
{
    const auto frame = layer.resultFrame(row.variableKey(), layer.currentTimeIndex(),
                                         row.fillStyle()->fillNeedsWholeRunRange());
    if (!frame || !frame->error.isEmpty())
        return;
    const QVector<QColor> colors = row.cellColors(*frame);
    const int n = std::min(int(out.size()), int(colors.size()));
    for (int c = 0; c < n; ++c)
        if (colors[c].alpha() > 0)
            out[std::size_t(c)] = overColor(packColor(colors[c]), out[std::size_t(c)]);
}

// ---- Phase D: a results layer's cell displays in 2D's paint order ---------------------------

/*!
 * \struct CellPass
 * \brief Phase D: one display of a results layer's cells.
 */
struct CellPass {
    enum class Kind {
        DepthCells,    ///< The cell depth fill row (flat).
        DepthSmooth,   ///< The smooth depth fill row.
        DepthBands,    ///< The contour band row: per pixel with smooth bands, else flat.
        DepthIsolines, ///< The isoline row.
        RowCells,      ///< A scalar row's flat cell fill.
        RowSmooth,     ///< A scalar row's smooth fill.
        RowBands,      ///< A scalar row's filled contours.
        RowIsolines    ///< A scalar row's contour lines.
    };
    Kind kind = Kind::DepthCells;
    OpenSWMM::Render::ISublayer *row = nullptr; ///< The depth pass's row, or the scalar row.
    bool field = false; ///< Drawn per pixel (buildMeshFields), else one color per cell.
};

/*! \brief S3: a depth pass (the four displays of the depth row): with the values on the GPU, a
 *         layer the GPU shades from them, flat or not. */
bool depthPass(CellPass::Kind kind)
{
    return kind == CellPass::Kind::DepthCells || kind == CellPass::Kind::DepthSmooth ||
           kind == CellPass::Kind::DepthBands || kind == CellPass::Kind::DepthIsolines;
}

/*!
 * \brief \p layer's shown cell displays bottom-up, as SWMM2DResultsQSGRenderer orders its
 *        nodes: the four depth passes at the depth row (without one, each at its own row; any
 *        absent from the rows after them), each other scalar row's cell fill, filled contours
 *        and contour lines at the row.
 */
std::vector<CellPass> cellPassesOf(const SWMM2DResultsLayer &layer)
{
    using namespace OpenSWMM::Render;
    using Kind = CellPass::Kind;
    std::vector<CellPass> passes;
    const auto shown = [](const ISublayer *row) {
        return row && row->isVisible() && row->opacity() > 0.0;
    };
    bool cells = false;
    bool smooth = false;
    bool bands = false;
    bool lines = false;
    const auto addCells = [&] {
        CellDepthFillSublayer *row = layer.cellDepthFillSublayer();
        if (!std::exchange(cells, true) && shown(row) && row->fillStyle())
            passes.push_back({Kind::DepthCells, row, false});
    };
    const auto addSmooth = [&] {
        SmoothDepthFillSublayer *row = layer.smoothDepthFillSublayer();
        if (!std::exchange(smooth, true) && shown(row) && row->fillStyle())
            passes.push_back({Kind::DepthSmooth, row, true});
    };
    const auto addBands = [&] {
        ContourBandSublayer *row = layer.contourBandSublayer();
        if (!std::exchange(bands, true) && shown(row) && row->bandStyle())
            passes.push_back({Kind::DepthBands, row, row->bandStyle()->smoothBands()});
    };
    const auto addLines = [&] {
        IsolineSublayer *row = layer.isolineSublayer();
        if (!std::exchange(lines, true) && shown(row) && row->isolineStyle())
            passes.push_back({Kind::DepthIsolines, row, true});
    };
    const ResultScalarSublayer *depthRow = layer.depthResultSublayer();
    for (ISublayer *base : layer.sublayers()) {
        if (auto *row = qobject_cast<ResultScalarSublayer *>(base)) {
            if (row == depthRow) {
                addCells();
                addSmooth();
                addBands();
                addLines();
                continue;
            }
            const ResultScalarStyle *style = row->fillStyle();
            if (!shown(row) || !style)
                continue;
            if (style->cellFill())
                passes.push_back({style->smoothFill() ? Kind::RowSmooth : Kind::RowCells, row,
                                  style->smoothFill()});
            if (style->filledContours())
                passes.push_back({Kind::RowBands, row, true});
            if (style->isolines())
                passes.push_back({Kind::RowIsolines, row, true});
        } else if (depthRow || !base) {
            continue; // the depth passes sit at the depth row
        } else if (base == layer.cellDepthFillSublayer()) {
            addCells();
        } else if (base == layer.smoothDepthFillSublayer()) {
            addSmooth();
        } else if (base == layer.contourBandSublayer()) {
            addBands();
        } else if (base == layer.isolineSublayer()) {
            addLines();
        }
    }
    addCells();
    addSmooth();
    addBands();
    addLines();
    return passes;
}

/*! \brief Phase D: flat pass \p pass over the cells' colors \p out (straight RGBA8). */
void paintFlatPass(const SWMM2DResultsLayer &layer, const CellPass &pass, std::vector<quint32> &out)
{
    using namespace OpenSWMM::Render;
    switch (pass.kind) {
    case CellPass::Kind::DepthCells: {
        const auto *row = static_cast<const CellDepthFillSublayer *>(pass.row);
        depthFillColors(layer, *row->fillStyle(), std::clamp<double>(row->opacity(), 0, 1), out);
        break;
    }
    case CellPass::Kind::DepthBands:
        bandColors(layer, *static_cast<const ContourBandSublayer *>(pass.row), out);
        break;
    case CellPass::Kind::RowCells:
        paintRowCells(layer, *static_cast<const ResultScalarSublayer *>(pass.row), out);
        break;
    default:
        break;
    }
}

} // namespace

std::shared_ptr<const MeshColorsSnapshot>
buildMeshColors(const SWMM2DMeshLayer &layer, const MeshSnapshot *geometry, bool imageryOnTheBed)
{
    const int cellCount = int(layer.mesh().triangles.size());
    if (cellCount <= 0)
        return nullptr;
    auto out = std::make_shared<MeshColorsSnapshot>();
    out->colors.assign(std::size_t(cellCount), 0u);
    out->cellCount = cellCount;
    out->revision = ++g_revision;
    paintMeshLayerRows(layer, out->colors, imageryOnTheBed);
    if (const auto *row = meshLayerEdges(layer, *out); row && geometry)
        edgeStrokesOf(*row, *geometry, &layer, *out);
    // Owner 2026-12-12: the layer's own opacity over its rows, as in 2D.
    const double factor = layerFactor(layer);
    fadeColors(out->colors, factor);
    fadeEdges(*out, factor);
    return out;
}

namespace
{

/*! \brief Owner 2026-12-10: 2D's vertex highlight (SWMM2DMeshQSGRenderer's kSelVertColor and
 *         kSelVertHR): a cyan diamond 5 px about the vertex. */
const QColor kSelectedVertexFill(0, 255, 255, 245);
constexpr float kSelectedVertexSizePx = 10.0f;
/*! \brief The highlighted vertices' markers share an anchor per this many meters. */
constexpr double kSelectedVertexSpan = 1000.0;

/*!
 * \brief Owner 2026-12-10: \p mesh's highlighted edges and vertices into \p out over
 *        \p geometry, the snapshot of the cells \p out flags (null, or another cell count's:
 *        none): an edge slot (mesh::edgeSlot) names its cell's edge in cellEdges, a vertex its
 *        position in vertexWorld, marked as 2D highlights it.
 */
void selectMeshEdgesAndVertices(const SWMM2DMeshLayer &mesh, const MeshSnapshot *geometry,
                                MeshSelectionSnapshot &out, const GeoFrame *frame,
                                const HeightField *relief)
{
    if (!geometry || geometry->cellCount != out.cellCount)
        return;
    out.edgeFlags.assign(geometry->edgeSlopes.size(), 0u);
    for (int slot : mesh.highlightedEdges()) {
        const int cell = mesh::slotCell(slot);
        const int local = mesh::slotLocal(slot);
        if (slot < 0 || std::size_t(cell) >= geometry->cellEdges.size() || local < 0 || local >= 4)
            continue;
        const quint32 edge = geometry->cellEdges[std::size_t(cell)][std::size_t(local)];
        if (edge == kNoMeshEdge || edge >= out.edgeFlags.size() || out.edgeFlags[edge] != 0u)
            continue;
        out.edgeFlags[edge] = 1u;
        ++out.selectedEdges;
    }
    std::map<std::array<long long, 3>, std::size_t> chunkOf;
    // S2: a Locator geometry on the ground holds no positions: the few highlighted vertices are
    // placed here, on the ground under them.
    const bool placed = !geometry->vertexWorld.empty();
    for (int v : mesh.highlightedVertices()) {
        if (v < 0 || std::size_t(v) >= geometry->vertexPlaced.size() ||
            !geometry->vertexPlaced[std::size_t(v)])
            continue;
        Vec3d world;
        if (placed) {
            if (std::size_t(v) >= geometry->vertexWorld.size())
                continue;
            world = geometry->vertexWorld[std::size_t(v)];
        } else {
            if (!frame || v >= mesh.m_sceneNodes.size() ||
                std::size_t(v) >= mesh.mesh().vertices.size())
                continue;
            const QPointF &scene = mesh.m_sceneNodes[v].pt;
            if (!placeAt(scene,
                         meshDisplayedHeight(scene, mesh.mesh().vertices[v].z, *frame, relief),
                         *frame, world))
                continue;
        }
        const std::array<long long, 3> key = {(long long)std::floor(world.x / kSelectedVertexSpan),
                                              (long long)std::floor(world.y / kSelectedVertexSpan),
                                              (long long)std::floor(world.z / kSelectedVertexSpan)};
        auto found = chunkOf.find(key);
        if (found == chunkOf.end()) {
            MeshMarkerChunk chunk;
            chunk.anchor = Vec3d((double(key[0]) + 0.5) * kSelectedVertexSpan,
                                 (double(key[1]) + 0.5) * kSelectedVertexSpan,
                                 (double(key[2]) + 0.5) * kSelectedVertexSpan);
            out.vertexMarkers.push_back(std::move(chunk));
            found = chunkOf.emplace(key, out.vertexMarkers.size() - 1).first;
        }
        MeshMarkerChunk &chunk = out.vertexMarkers[found->second];
        NetworkMarker marker;
        marker.position[0] = float(world.x - chunk.anchor.x);
        marker.position[1] = float(world.y - chunk.anchor.y);
        marker.position[2] = float(world.z - chunk.anchor.z);
        marker.fill = packColor(kSelectedVertexFill);
        marker.outline = 0u;
        marker.size = kSelectedVertexSizePx;
        marker.outlineWidth = 0.0f;
        marker.shape = float(OpenSWMM::Render::MarkerShape::Diamond);
        chunk.markers.push_back(marker);
        ++out.selectedVertices;
    }
}

quint32 packWithOpacity(const QColor &color, double opacity);

/*!
 * \brief The edge slots of \p mesh on its boundary (one cell's), cached per \p geometry build:
 *        finding them reads every cell's edges, the ring's Wall codes then only these.
 */
const std::vector<int> &boundarySlots(const SWMM2DMeshLayer &mesh, const MeshSnapshot &geometry)
{
    struct Cache {
        const SWMM2DMeshLayer *mesh = nullptr;
        quint64 geometry = 0;   // MeshSnapshot::revision, new for every build of any layer
        std::vector<int> edges; // their slots
    };
    static Cache cache; // GUI thread
    if (cache.mesh != &mesh || cache.geometry != geometry.revision) {
        cache.mesh = &mesh;
        cache.geometry = geometry.revision;
        cache.edges.clear();
        const auto &cells = mesh.mesh().triangles;
        for (int c = 0; c < int(cells.size()); ++c)
            for (int k = 0; k < cells[c].vertexCount(); ++k)
                if (mesh.isBoundaryEdge(c, k))
                    cache.edges.push_back(mesh::edgeSlot(c, k));
    }
    return cache.edges;
}

/*!
 * \brief Owner 2026-12-12: \p mesh's coupled cells (flags bit 1) and its ring (edgeFlags bits
 *        1-3 over \p geometry's edges, MeshSelectionSnapshot's codes) into \p out with their
 *        palette, as 2D draws them; none while the layer or the row is hidden; a hidden type
 *        marks nothing (2D's wireframe draws the edge). After the selection's own edge flags.
 */
void markRingAndCouplings(const SWMM2DMeshLayer &mesh, const MeshSnapshot *geometry,
                          MeshSelectionSnapshot &out)
{
    if (!mesh.isVisible() || mesh.opacity() <= 0.0)
        return;
    const double layerOpacity = layerFactor(mesh);
    if (const auto *row = mesh.coupledCellSublayer();
        row && row->isVisible() && row->coupledStyle()) {
        const OpenSWMM::Render::CoupledCellStyle &style = *row->coupledStyle();
        const double opacity = row->opacity() * layerOpacity;
        out.coupledFill = packWithOpacity(style.fillColor(), opacity);
        out.coupledOutline = packWithOpacity(style.outlineColor(), opacity);
        out.coupledOutlineWidthPx = float(style.outlineWidthPx());
        for (const auto &coupling : mesh.cellCouplings()) {
            if (coupling.nodeId.isEmpty() || coupling.tri < 0 || coupling.tri >= out.cellCount)
                continue;
            quint8 &flag = out.flags[std::size_t(coupling.tri)];
            if ((flag & 2u) == 0u) {
                flag |= 2u;
                ++out.coupledCells;
            }
        }
    }
    const auto *row = mesh.meshBcSublayer();
    if (!row || !row->isVisible() || !row->bcStyle() || !geometry ||
        geometry->cellCount != out.cellCount)
        return;
    const OpenSWMM::Render::MeshBcStyle &style = *row->bcStyle();
    const double opacity = row->opacity() * layerOpacity;
    constexpr int kWall = 7;
    for (int t = 1; t < OpenSWMM::Render::MeshBcStyle::kBcTypeCount; ++t) {
        out.ringColors[std::size_t(t)] = packWithOpacity(style.bcColorForType(t), opacity);
        out.ringWidths[std::size_t(t)] = float(style.bcWidthForType(t));
    }
    out.ringColors[kWall] = packWithOpacity(style.wallColor(), opacity);
    if (out.edgeFlags.size() != geometry->edgeSlopes.size())
        out.edgeFlags.assign(geometry->edgeSlopes.size(), 0u);
    const auto mark = [&](int slot, int code) {
        const int cell = mesh::slotCell(slot);
        const int local = mesh::slotLocal(slot);
        if (slot < 0 || std::size_t(cell) >= geometry->cellEdges.size() || local < 0 || local >= 4)
            return;
        const quint32 edge = geometry->cellEdges[std::size_t(cell)][std::size_t(local)];
        if (edge == kNoMeshEdge || edge >= out.edgeFlags.size() || (out.edgeFlags[edge] >> 1) != 0u)
            return;
        out.edgeFlags[edge] = quint8(out.edgeFlags[edge] | (code << 1));
        ++out.ringEdges;
    };
    const auto &edgeSlots = mesh.m_sceneEdgeSlot;
    const auto &bcs = mesh.edgeBCs();
    for (const qint32 e : mesh.bcSceneEdges()) {
        const qint32 slot = e >= 0 && e < edgeSlots.size() ? edgeSlots[e] : -1;
        const int type = slot >= 0 && slot < bcs.size() ? int(bcs[slot].type) : 0;
        if (type > 0 && type < kWall && style.bcTypeVisible(type))
            mark(slot, type);
    }
    if (style.wallVisible())
        for (const int slot : boundarySlots(mesh, *geometry))
            if (slot < bcs.size() && int(bcs[slot].type) == 0)
                mark(slot, kWall);
}

} // namespace

std::shared_ptr<const MeshSelectionSnapshot> buildMeshSelection(const SWMM2DMeshLayer &layer,
                                                                const MeshSnapshot *geometry,
                                                                const GeoFrame *frame,
                                                                const HeightField *relief)
{
    const int cellCount = int(layer.mesh().triangles.size());
    if (cellCount <= 0)
        return nullptr;
    auto out = std::make_shared<MeshSelectionSnapshot>();
    out->flags.assign(std::size_t(cellCount), 0u);
    out->cellCount = cellCount;
    out->revision = ++g_revision;
    for (int cell : layer.highlightedTriangles()) {
        if (cell < 0 || cell >= cellCount)
            continue;
        out->flags[std::size_t(cell)] = 1u;
        ++out->selectedCount;
    }
    selectMeshEdgesAndVertices(layer, geometry, *out, frame, relief);
    markRingAndCouplings(layer, geometry, *out);
    return out;
}

std::shared_ptr<const MeshColorsSnapshot> buildMeshColors(const SWMM2DResultsLayer &layer,
                                                          const SWMM2DMeshLayer *terrain,
                                                          const MeshSnapshot *geometry,
                                                          bool fieldsApart, bool imageryOnTheBed,
                                                          bool valuesOnGpu)
{
    const int cellCount = layer.cellCount();
    if (cellCount <= 0 || !layer.source())
        return nullptr;
    auto out = std::make_shared<MeshColorsSnapshot>();
    out->colors.assign(std::size_t(cellCount), 0u);
    out->cellCount = cellCount;
    out->time = layer.currentTimeIndex();
    out->frameRevision = layer.frameRevision();
    out->revision = ++g_revision;
    // P5.5 (R2): the terrain under the results is the mesh layer's, as 2D draws it. Owner
    // 2026-12-08: the mesh layer's alone, never the results layer's own mesh row (in no tree), so
    // the mesh representation turns off with the mesh layer's rows.
    const bool terrainShown = terrain && terrain->isVisible() && terrain->opacity() > 0.0 &&
                              int(terrain->mesh().triangles.size()) == cellCount;
    if (terrainShown) {
        paintMeshLayerRows(*terrain, out->colors, imageryOnTheBed);
        fadeColors(out->colors, layerFactor(*terrain)); // owner 2026-12-12: the mesh layer's own
    }
    // C6b: the drawing row's per-edge strokes over the layer's geometry; the terrain's row
    // reads its attribute values by that geometry's edge order (its cells are the layer's).
    if (edgeStyleOf(layer.meshEdgeSublayer(), out->edgeWidth, out->edgeColor)) {
        if (geometry)
            edgeStrokesOf(*layer.meshEdgeSublayer(), *geometry, nullptr, *out);
        fadeEdges(*out, layerFactor(layer));
    } else if (terrainShown) {
        if (const auto *row = meshLayerEdges(*terrain, *out); row && geometry)
            edgeStrokesOf(*row, *geometry, terrain, *out);
        fadeEdges(*out, layerFactor(*terrain));
    }
    // Owner 2026-12-12: the results layer's own opacity over its own rows alone, those then over
    // the mesh layer's (2D composites the two layer items); at 1 the rows paint into place.
    const double factor = layerFactor(layer);
    std::vector<quint32> own;
    if (factor < 1.0)
        own.assign(std::size_t(cellCount), 0u);
    std::vector<quint32> &paint = factor < 1.0 ? own : out->colors;
    const auto finish = [&] {
        if (factor < 1.0) {
            fadeColors(own, factor);
            for (std::size_t c = 0; c < own.size(); ++c)
                if (own[c] >> 24)
                    out->colors[c] = overColor(own[c], out->colors[c]);
        }
        return out;
    };
    // S3: with the values on the GPU (the fast surface drawn by the locator) every depth pass is
    // drawn from them, the flat ones too (buildMeshFields): the cells carry nothing of the step.
    const bool onGpu = valuesOnGpu && layer.fastSurfaceValues() != nullptr;
    if (fieldsApart) {
        // Phase D: 2D's order up to the first display drawn per pixel; buildMeshFields the rest.
        for (const CellPass &pass : cellPassesOf(layer)) {
            if (pass.field || (onGpu && depthPass(pass.kind)))
                break;
            paintFlatPass(layer, pass, paint);
            out->stepsWithTime = true;
        }
        return finish();
    }
    const OpenSWMM::Render::ResultScalarSublayer *depthRow = layer.depthResultSublayer();
    for (OpenSWMM::Render::ISublayer *base : layer.sublayers()) {
        if (!base || !base->isVisible() || base->opacity() <= 0.0)
            continue;
        if (qobject_cast<OpenSWMM::Render::MeshFillSublayer *>(base)) {
            continue; // the terrain, painted first
        } else if (auto *fill = qobject_cast<OpenSWMM::Render::CellDepthFillSublayer *>(base)) {
            if (fill->fillStyle()) {
                depthFillColors(layer, *fill->fillStyle(),
                                std::clamp<double>(fill->opacity(), 0, 1), paint);
                out->stepsWithTime = true;
            }
        } else if (auto *bands = qobject_cast<OpenSWMM::Render::ContourBandSublayer *>(base)) {
            bandColors(layer, *bands, paint);
            out->stepsWithTime = true;
        } else if (auto *row = qobject_cast<OpenSWMM::Render::ResultScalarSublayer *>(base)) {
            // The depth row's fills are the depth passes above, as in 2D; smooth fills are P5.6.
            const OpenSWMM::Render::ResultScalarStyle *style = row->fillStyle();
            if (row == depthRow || !style || !style->cellFill() || style->smoothFill())
                continue;
            paintRowCells(layer, *row, paint);
            out->stepsWithTime = true;
        }
    }
    return finish();
}

std::shared_ptr<const MeshSelectionSnapshot>
buildMeshSelection(const SWMM2DResultsLayer &layer, const SWMM2DMeshLayer *meshRows,
                   const MeshSnapshot *geometry, const GeoFrame *frame, const HeightField *relief)
{
    const int cellCount = layer.cellCount();
    if (cellCount <= 0)
        return nullptr;
    auto out = std::make_shared<MeshSelectionSnapshot>();
    out->flags.assign(std::size_t(cellCount), 0u);
    out->cellCount = cellCount;
    out->revision = ++g_revision;
    for (int cell : layer.highlightedCells()) {
        if (cell < 0 || cell >= cellCount)
            continue;
        out->flags[std::size_t(cell)] = 1u;
        ++out->selectedCount;
    }
    // Owner 2026-12-10: the mesh layer's picked edges and vertices show with the results too; its
    // cells and vertices are numbered as the results' (as the cells' colors assume).
    if (meshRows && int(meshRows->mesh().triangles.size()) == cellCount) {
        selectMeshEdgesAndVertices(*meshRows, geometry, *out, frame, relief);
        markRingAndCouplings(*meshRows, geometry, *out);
    }
    return out;
}

// ---- Phase D: the displays drawn per pixel ---------------------------------------------------

namespace
{

/// 2D's dry depth for the depth passes: the displayed frame drops the dry cells.
constexpr double kDryCutoff = 0.0;

using ScalarFramePtr = std::shared_ptr<const openswmmvis::io::Mesh2DScalarFrame>;

/*! \brief \p color premultiplied as 2D premultiplies it, a Format_ARGB32_Premultiplied pixel. */
QRgb premultipliedOf(const QColor &color)
{
    if (!color.isValid())
        return 0;
    const QColor c = color.toRgb();
    const auto a = quint8(c.alpha());
    return qRgba(OpenSWMM::Render::premul(quint8(c.red()), a),
                 OpenSWMM::Render::premul(quint8(c.green()), a),
                 OpenSWMM::Render::premul(quint8(c.blue()), a), a);
}

/*! \brief packColor()'s straight RGBA8 \p rgba premultiplied, as premultipliedOf(). */
QRgb premultipliedOfPacked(quint32 rgba)
{
    const auto a = quint8(rgba >> 24);
    return qRgba(OpenSWMM::Render::premul(quint8(rgba), a),
                 OpenSWMM::Render::premul(quint8(rgba >> 8), a),
                 OpenSWMM::Render::premul(quint8(rgba >> 16), a), a);
}

/*!
 * \brief The displayed corner depths of every display triangle (fastSceneCorners(), else the
 *        triangles' dv0..dv2); NaN where the triangle draws none: a NaN corner, or none above
 *        the dry cutoff (2D's fast surface drops those). Empty when the records do not match
 *        the triangles.
 */
std::vector<std::array<float, 3>> depthCorners(const SWMM2DResultsLayer &layer)
{
    const auto n = std::size_t(layer.m_sceneTris.size());
    if (n != layer.triVertexIndices().size())
        return {};
    const std::vector<std::array<float, 3>> *fast = layer.fastSceneCorners();
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    std::vector<std::array<float, 3>> out(n);
    for (std::size_t i = 0; i < n; ++i) {
        const auto &t = layer.m_sceneTris[qsizetype(i)];
        const std::array<float, 3> d =
            fast ? (*fast)[i] : std::array<float, 3>{t.dv0, t.dv1, t.dv2};
        const bool drawn = std::isfinite(d[0]) && std::isfinite(d[1]) && std::isfinite(d[2]) &&
                           double(std::max({d[0], d[1], d[2]})) > kDryCutoff;
        out[i] = drawn ? d : std::array<float, 3>{kNaN, kNaN, kNaN};
    }
    return out;
}

/*! \brief Whether cell \p cell's value in \p frame is Valid. */
bool validCell(const openswmmvis::io::Mesh2DScalarFrame &frame, int cell)
{
    return cell >= 0 && std::size_t(cell) < frame.status.size() &&
           frame.status[std::size_t(cell)] == openswmmvis::io::Mesh2DValueStatus::Valid;
}

/*!
 * \brief Scalar row \p row's frame at the layer's current time (its whole run's range with
 *        \p wholeRun) and its vertex values: 2D's area-weighted mean over the Valid cells at
 *        each vertex. False when either fails.
 */
bool rowFrame(const SWMM2DResultsLayer &layer, const OpenSWMM::Render::ResultScalarSublayer &row,
              bool wholeRun, ScalarFramePtr &frame, std::vector<double> &vertexValues)
{
    frame = layer.resultFrame(row.variableKey(), layer.currentTimeIndex(), wholeRun);
    if (!frame || !frame->error.isEmpty())
        return false;
    const auto geometry = layer.resultScalarGeometry(frame, {}, false, {}, true);
    if (!geometry || !geometry->error.isEmpty())
        return false;
    vertexValues = geometry->vertexValues;
    return true;
}

/*!
 * \brief \p vertexValues at the corners of every display triangle whose cell is Valid in
 *        \p frame (the triangles 2D contours); NaN elsewhere.
 */
std::vector<std::array<float, 3>> rowCorners(const SWMM2DResultsLayer &layer,
                                             const openswmmvis::io::Mesh2DScalarFrame &frame,
                                             const std::vector<double> &vertexValues)
{
    const std::vector<std::array<int, 3>> &tris = layer.triVertexIndices();
    const std::vector<int> &cellOf = layer.triCellMap();
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    std::vector<std::array<float, 3>> out(tris.size(), {kNaN, kNaN, kNaN});
    for (std::size_t t = 0; t < tris.size() && t < cellOf.size(); ++t) {
        if (!validCell(frame, cellOf[t]))
            continue;
        for (std::size_t k = 0; k < 3; ++k) {
            const int v = tris[t][k];
            if (v >= 0 && std::size_t(v) < vertexValues.size())
                out[t][k] = float(vertexValues[std::size_t(v)]);
        }
    }
    return out;
}

/*!
 * \brief The smooth depth fill \p row over the corner depths \p corners, as 2D draws it:
 *        classified, its classes per pixel with the below and above colors as outer bands (the
 *        fast surface's rule); continuous, nothing at or below the dry cutoff, the below color
 *        under where the ramp starts, the ramp at each corner (raised to its start) between (the
 *        clipped fill's rule). S3: without \p corners (null) the layer reads the vertex depths
 *        on the GPU (Source::VertexDepth): no arrays, the continuous ramp as a table.
 */
bool smoothDepthField(const SWMM2DResultsLayer &layer,
                      const OpenSWMM::Render::SmoothDepthFillSublayer &row,
                      const std::vector<std::array<float, 3>> *corners, MeshFieldLayer &field)
{
    using namespace OpenSWMM::Render;
    const ScalarFillStyle *style = row.fillStyle();
    const auto [vMin, vMax] = layer.depthFillRange(style, kDryCutoff);
    const bool classified = style->classified();
    std::vector<double> levels;
    int bandCount = 1;
    if (classified) {
        const QVector<double> samples =
            style->scheme().rangeMode() == RangeMode::PerFrameAutoStretch
                ? layer.currentDepthSamples(true)
                : layer.depthClassificationSamples(style->scheme());
        const QVector<double> edges = style->scheme().levelEdges(vMin, vMax, samples);
        levels.assign(edges.cbegin(), edges.cend());
        bandCount = std::max(1, int(levels.size()) - 1);
    }
    const double opacity = std::clamp<double>(row.opacity(), 0.0, 1.0);
    const ClassificationColorSampler colors(style->scheme(), vMin, vMax,
                                            classified ? bandCount : 0);
    const auto faded = [opacity](QColor color) {
        if (color.isValid())
            color.setAlphaF(float(color.alphaF() * opacity));
        return color;
    };
    if (corners)
        field.values = *corners;
    else
        field.source = MeshFieldLayer::Source::VertexDepth;
    if (classified && levels.size() >= 2) {
        std::vector<double> edges = levels;
        std::vector<QRgb> classColors;
        for (int i = 0; i < bandCount; ++i)
            classColors.push_back(premultipliedOf(faded(colors.classColor(i))));
        double cutoff = std::max(kDryCutoff, vMin);
        if (const QColor below = faded(colors.belowColor());
            below.isValid() && kDryCutoff < levels.front()) {
            edges.insert(edges.begin(), kDryCutoff);
            classColors.insert(classColors.begin(), premultipliedOf(below));
            cutoff = kDryCutoff;
        }
        if (const QColor above = faded(colors.aboveColor()); above.isValid()) {
            edges.push_back(levels.back() + std::max(1e-9, levels.back() - levels.front()));
            classColors.push_back(premultipliedOf(above));
        }
        field.kind = MeshFieldLayer::Kind::Bands;
        field.cutoff = cutoff;
        field.lowerLimit = std::max(edges.front(), cutoff);
        field.levels.assign(edges.begin() + 1, edges.end() - 1);
        field.levelColors = std::move(classColors);
        return true;
    }
    const double lowCut = colors.lowerBound();
    field.kind = MeshFieldLayer::Kind::Colors;
    field.cutoff = kDryCutoff;
    field.lowerLimit = lowCut;
    field.belowColor = premultipliedOf(faded(colors.belowColor()));
    if (!corners) {
        field.ramp = buildFieldRamp(colors, opacity); // S3: the GPU shades each corner from it
        return true;
    }
    field.colors.resize(corners->size());
    for (std::size_t t = 0; t < corners->size(); ++t)
        for (std::size_t k = 0; k < 3; ++k) {
            const float d = (*corners)[t][k];
            if (std::isfinite(d))
                field.colors[t][k] =
                    premultipliedOf(faded(colors.valueColor(std::max(double(d), lowCut))));
        }
    return true;
}

/*! \brief The contour band row's smooth bands over the corner depths \p corners (S3: null, the
 *         vertex depths on the GPU). */
bool depthBandsField(const SWMM2DResultsLayer &layer,
                     const OpenSWMM::Render::ContourBandSublayer &row,
                     const std::vector<std::array<float, 3>> *corners, MeshFieldLayer &field)
{
    std::vector<double> levels;
    std::vector<quint32> colors;
    if (!depthBandClasses(layer, row, levels, colors))
        return false;
    field.kind = MeshFieldLayer::Kind::Bands;
    if (corners)
        field.values = *corners;
    else
        field.source = MeshFieldLayer::Source::VertexDepth;
    field.cutoff = kDryCutoff;
    field.lowerLimit = std::max(levels.front(), kDryCutoff);
    field.levels.assign(levels.begin() + 1, levels.end() - 1);
    for (quint32 color : colors)
        field.levelColors.push_back(premultipliedOfPacked(color));
    return true;
}

/*!
 * \brief The isoline row over the corner depths \p corners: its levels from the dry cutoff to
 *        the run's maximum depth, widths at least 0.5 px, index lines by the level mode (every
 *        indexEvery-th from base in fixed intervals, every indexEvery-th line by count), the
 *        color at the row's opacity. False for NoPen or no level. S3: null \p corners, the
 *        vertex depths on the GPU.
 */
bool depthLinesField(const SWMM2DResultsLayer &layer, const OpenSWMM::Render::IsolineSublayer &row,
                     const std::vector<std::array<float, 3>> *corners, MeshFieldLayer &field)
{
    using OpenSWMM::Render::IsolineStyle;
    const IsolineStyle *style = row.isolineStyle();
    if (style->dashPattern() == Qt::NoPen)
        return false;
    const double maxDepth = std::max(layer.maxDepth(), kDryCutoff + 1e-9);
    std::vector<double> levels = style->levelsForRange(
        kDryCutoff, maxDepth, layer.depthClassificationSamples(style->scheme()));
    levels.erase(std::remove_if(levels.begin(), levels.end(),
                                [](double v) { return !std::isfinite(v) || v < kDryCutoff; }),
                 levels.end());
    if (levels.empty())
        return false;
    const int every = style->indexEvery();
    const double width = std::max(0.5, style->lineWidthPx());
    const double indexWidth = std::max(0.5, style->indexWidthPx());
    for (std::size_t i = 0; i < levels.size(); ++i) {
        bool index = false;
        if (every >= 2) {
            if (style->levelMode() == IsolineStyle::LevelMode::FixedInterval)
                index = std::lround((levels[i] - style->baseLevel()) /
                                    std::max(style->levelInterval(), 1e-12)) %
                            every ==
                        0;
            else
                index = (int(i) + 1) % every == 0;
        }
        field.halfWidths.push_back(float(0.5 * (index ? indexWidth : width)));
    }
    QColor color = style->color();
    color.setAlpha(int(qBound(0.0, color.alpha() * row.opacity(), 255.0)));
    field.kind = MeshFieldLayer::Kind::Isolines;
    if (corners)
        field.values = *corners;
    else
        field.source = MeshFieldLayer::Source::VertexDepth;
    field.levels = std::move(levels);
    field.levelColors = {premultipliedOf(color)};
    return true;
}

/*!
 * \brief Scalar row \p row's smooth fill: valueColors() of its vertex values at each corner; a
 *        triangle draws only when its cell is Valid and every corner has a color.
 */
bool rowSmoothField(const SWMM2DResultsLayer &layer,
                    const OpenSWMM::Render::ResultScalarSublayer &row, MeshFieldLayer &field)
{
    ScalarFramePtr frame;
    std::vector<double> vertexValues;
    if (!rowFrame(layer, row, row.fillStyle()->fillNeedsWholeRunRange(), frame, vertexValues))
        return false;
    const QVector<QColor> colors = row.valueColors(*frame, vertexValues);
    const std::vector<std::array<int, 3>> &tris = layer.triVertexIndices();
    const std::vector<int> &cellOf = layer.triCellMap();
    field.kind = MeshFieldLayer::Kind::Colors;
    field.colors.assign(tris.size(), {0u, 0u, 0u});
    for (std::size_t t = 0; t < tris.size() && t < cellOf.size(); ++t) {
        if (!validCell(*frame, cellOf[t]))
            continue;
        std::array<QRgb, 3> corner{};
        bool drawn = true;
        for (std::size_t k = 0; k < 3 && drawn; ++k) {
            const int v = tris[t][k];
            drawn = v >= 0 && v < colors.size() && colors[v].alpha() > 0;
            if (drawn)
                corner[k] = premultipliedOf(colors[v]);
        }
        if (drawn)
            field.colors[t] = corner;
    }
    return true;
}

/*!
 * \brief Scalar row \p row's filled contours: bandStyling()'s levels and colors over its vertex
 *        values, nothing outside the first and last level.
 */
bool rowBandsField(const SWMM2DResultsLayer &layer,
                   const OpenSWMM::Render::ResultScalarSublayer &row, MeshFieldLayer &field)
{
    ScalarFramePtr frame;
    std::vector<double> vertexValues;
    if (!rowFrame(layer, row, row.fillStyle()->fillNeedsWholeRunRange(), frame, vertexValues))
        return false;
    std::vector<double> levels;
    QVector<QColor> colors;
    if (!row.bandStyling(*frame, levels, colors) || levels.size() < 2)
        return false;
    field.kind = MeshFieldLayer::Kind::Bands;
    field.values = rowCorners(layer, *frame, vertexValues);
    field.lowerLimit = levels.front();
    field.upperLimit = levels.back();
    field.levels.assign(levels.begin() + 1, levels.end() - 1);
    for (const QColor &color : colors)
        field.levelColors.push_back(premultipliedOf(color));
    return true;
}

/*!
 * \brief Scalar row \p row's contour lines: contourLevels() over its vertex values (the lines'
 *        own frame), every indexEvery-th line indexWidthPx wide, the color at the row's
 *        opacity. False for NoPen or no level.
 */
bool rowLinesField(const SWMM2DResultsLayer &layer,
                   const OpenSWMM::Render::ResultScalarSublayer &row, MeshFieldLayer &field)
{
    const OpenSWMM::Render::ResultScalarStyle *style = row.fillStyle();
    const OpenSWMM::Render::IsolineStyle *lines = style->contourStyle();
    if (!lines || lines->dashPattern() == Qt::NoPen)
        return false;
    ScalarFramePtr frame;
    std::vector<double> vertexValues;
    if (!rowFrame(layer, row, style->isolinesNeedWholeRunRange(), frame, vertexValues))
        return false;
    std::vector<double> levels =
        style->contourLevels(frame->minimum, frame->maximum, frame->samples);
    if (levels.empty())
        return false;
    const int every = lines->indexEvery();
    for (std::size_t i = 0; i < levels.size(); ++i) {
        const bool index = every > 0 && (int(i) + 1) % every == 0;
        field.halfWidths.push_back(
            float(0.5 * (index ? lines->indexWidthPx() : lines->lineWidthPx())));
    }
    QColor color = lines->color();
    color.setAlphaF(float(color.alphaF() * row.opacity()));
    field.kind = MeshFieldLayer::Kind::Isolines;
    field.values = rowCorners(layer, *frame, vertexValues);
    field.levels = std::move(levels);
    field.levelColors = {premultipliedOf(color)};
    return true;
}

/*!
 * \brief S3: the flat cell depth fill \p row from the cell depths on the GPU
 *        (Source::CellDepth), as depthFillColors() paints it: nothing at or below the layer's
 *        dry depth; classified, each depth's class (ClassificationScheme::classIndexFor) with
 *        the below color under the first edge when the scheme has one (nothing without) and the
 *        above color over the last (else the last class); continuous, the ramp at the depth, the
 *        below color under where it starts.
 */
bool cellDepthField(const SWMM2DResultsLayer &layer,
                    const OpenSWMM::Render::CellDepthFillSublayer &row, MeshFieldLayer &field)
{
    using namespace OpenSWMM::Render;
    const ScalarFillStyle *style = row.fillStyle();
    const double dryDepth = layer.dryDepth();
    const auto [vMin, vMax] = layer.depthFillRange(style, dryDepth);
    const bool classified = style->classified();
    QVector<double> edges;
    int bandCount = 1;
    if (classified) {
        const QVector<double> samples =
            style->scheme().rangeMode() == RangeMode::PerFrameAutoStretch
                ? layer.currentDepthSamples(true)
                : layer.depthClassificationSamples(style->scheme());
        edges = style->scheme().levelEdges(vMin, vMax, samples);
        bandCount = std::max(1, int(edges.size()) - 1);
    }
    const double opacity = std::clamp<double>(row.opacity(), 0.0, 1.0);
    const ClassificationColorSampler colors(style->scheme(), vMin, vMax,
                                            classified ? bandCount : 0);
    const auto faded = [opacity](QColor color) {
        if (color.isValid())
            color.setAlphaF(float(color.alphaF() * opacity));
        return color;
    };
    field.source = MeshFieldLayer::Source::CellDepth;
    field.cutoff = dryDepth;
    if (classified && edges.size() >= 2) {
        std::vector<double> levels(edges.cbegin(), edges.cend());
        std::vector<QRgb> classColors;
        for (int i = 0; i < bandCount; ++i)
            classColors.push_back(premultipliedOf(faded(colors.classColor(i))));
        field.lowerLimit = levels.front();
        if (const QColor below = faded(colors.belowColor());
            below.isValid() && dryDepth < levels.front()) {
            levels.insert(levels.begin(), dryDepth);
            classColors.insert(classColors.begin(), premultipliedOf(below));
            field.lowerLimit = dryDepth;
        }
        if (const QColor above = faded(colors.aboveColor()); above.isValid()) {
            levels.push_back(levels.back() + std::max(1e-9, levels.back() - levels.front()));
            classColors.push_back(premultipliedOf(above));
        }
        field.kind = MeshFieldLayer::Kind::Bands;
        field.levels.assign(levels.begin() + 1, levels.end() - 1);
        field.levelColors = std::move(classColors);
        return true;
    }
    field.kind = MeshFieldLayer::Kind::Colors;
    field.lowerLimit = colors.lowerBound();
    field.belowColor = premultipliedOf(faded(colors.belowColor()));
    field.ramp = buildFieldRamp(colors, opacity);
    return true;
}

/*!
 * \brief S3: the contour band row's flat bands from the cell depths on the GPU
 *        (Source::CellDepth), as bandColors() paints them: depthBandClasses()'s bands over each
 *        cell's depth, nothing at or below the dry depth or under the first level.
 */
bool flatBandsField(const SWMM2DResultsLayer &layer,
                    const OpenSWMM::Render::ContourBandSublayer &row, MeshFieldLayer &field)
{
    std::vector<double> levels;
    std::vector<quint32> colors;
    if (!depthBandClasses(layer, row, levels, colors))
        return false;
    field.kind = MeshFieldLayer::Kind::Bands;
    field.source = MeshFieldLayer::Source::CellDepth;
    field.cutoff = layer.dryDepth();
    field.lowerLimit = levels.front();
    field.levels.assign(levels.begin() + 1, levels.end() - 1);
    for (quint32 color : colors)
        field.levelColors.push_back(premultipliedOfPacked(color));
    return true;
}

/*! \brief Flat pass \p pass as a Colors layer: each triangle its cell's color at every corner. */
bool flatField(const SWMM2DResultsLayer &layer, const CellPass &pass, MeshFieldLayer &field)
{
    std::vector<quint32> cells(std::size_t(std::max(0, layer.cellCount())), 0u);
    paintFlatPass(layer, pass, cells);
    const std::vector<int> &cellOf = layer.triCellMap();
    field.kind = MeshFieldLayer::Kind::Colors;
    field.colors.assign(layer.triVertexIndices().size(), {0u, 0u, 0u});
    for (std::size_t t = 0; t < field.colors.size() && t < cellOf.size(); ++t) {
        const int c = cellOf[t];
        if (c < 0 || std::size_t(c) >= cells.size())
            continue;
        const QRgb color = premultipliedOfPacked(cells[std::size_t(c)]);
        field.colors[t] = {color, color, color};
    }
    return true;
}

/*! \brief Bitwise equality of two sequences of plain values: a NaN equals the same NaN. */
template <typename T> bool sameBits(const std::vector<T> &a, const std::vector<T> &b)
{
    return a.size() == b.size() &&
           (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}

bool sameBits(double a, double b)
{
    return std::memcmp(&a, &b, sizeof(double)) == 0;
}

} // namespace

bool sameMeshColors(const MeshColorsSnapshot *a, const MeshColorsSnapshot *b)
{
    if (!a || !b)
        return a == b;
    return a->cellCount == b->cellCount && a->time == b->time &&
           a->frameRevision == b->frameRevision && a->edgeWidth == b->edgeWidth &&
           a->edgeColor == b->edgeColor && a->colors == b->colors &&
           a->edgeColors == b->edgeColors && sameBits(a->edgeWidths, b->edgeWidths) &&
           a->slopeStrokes.on == b->slopeStrokes.on &&
           a->slopeStrokes.split == b->slopeStrokes.split &&
           a->slopeStrokes.thinColor == b->slopeStrokes.thinColor &&
           a->slopeStrokes.wideColor == b->slopeStrokes.wideColor &&
           a->slopeStrokes.thinWidth == b->slopeStrokes.thinWidth &&
           a->slopeStrokes.wideWidth == b->slopeStrokes.wideWidth;
}

bool sameMeshFields(const MeshFieldsSnapshot *a, const MeshFieldsSnapshot *b)
{
    if (!a || !b)
        return a == b;
    if (a->triangles != b->triangles || a->time != b->time ||
        a->frameRevision != b->frameRevision || a->geomRevision != b->geomRevision ||
        a->layers.size() != b->layers.size())
        return false;
    for (std::size_t i = 0; i < a->layers.size(); ++i) {
        const MeshFieldLayer &x = a->layers[i];
        const MeshFieldLayer &y = b->layers[i];
        if (x.kind != y.kind || x.source != y.source || x.rowId != y.rowId ||
            x.belowColor != y.belowColor || !sameBits(x.cutoff, y.cutoff) ||
            !sameBits(x.lowerLimit, y.lowerLimit) || !sameBits(x.upperLimit, y.upperLimit) ||
            x.colors != y.colors || !sameBits(x.values, y.values) ||
            !sameBits(x.levels, y.levels) || x.levelColors != y.levelColors ||
            !sameBits(x.halfWidths, y.halfWidths) || x.ramp.colors != y.ramp.colors ||
            !sameBits(x.ramp.low, y.ramp.low) || !sameBits(x.ramp.high, y.ramp.high) ||
            !sameBits(x.ramp.logFloor, y.ramp.logFloor) || x.ramp.above != y.ramp.above)
            return false;
    }
    return true;
}

QRgb shadeMeshField(const MeshFieldLayer &layer, std::size_t triangle,
                    const std::array<QPointF, 3> &corners, const QPointF &at)
{
    const QPointF &p0 = corners[0];
    const QPointF &p1 = corners[1];
    const QPointF &p2 = corners[2];
    const double det =
        (p0.x() - p2.x()) * (p1.y() - p2.y()) - (p1.x() - p2.x()) * (p0.y() - p2.y());
    if (!(std::abs(det) > 0.0))
        return 0;
    // Barycentric weights, kept inside the triangle (a pixel center on its edge).
    std::array<double, 3> w{
        ((p1.y() - p2.y()) * (at.x() - p2.x()) + (p2.x() - p1.x()) * (at.y() - p2.y())) / det,
        ((p2.y() - p0.y()) * (at.x() - p2.x()) + (p0.x() - p2.x()) * (at.y() - p2.y())) / det, 0.0};
    w[2] = 1.0 - w[0] - w[1];
    double total = 0.0;
    for (double &weight : w) {
        weight = std::max(weight, 0.0);
        total += weight;
    }
    if (!(total > 0.0))
        return 0;
    for (double &weight : w)
        weight /= total;
    const std::array<float, 3> *values =
        triangle < layer.values.size() ? &layer.values[triangle] : nullptr;
    const double value = values ? w[0] * double((*values)[0]) + w[1] * double((*values)[1]) +
                                      w[2] * double((*values)[2])
                                : std::numeric_limits<double>::quiet_NaN();
    switch (layer.kind) {
    case MeshFieldLayer::Kind::Colors: {
        if (!layer.values.empty()) {
            if (!std::isfinite(value) || value <= layer.cutoff)
                return 0;
            if (value < layer.lowerLimit)
                return layer.belowColor;
        }
        if (triangle >= layer.colors.size())
            return 0;
        const std::array<QRgb, 3> &rgb = layer.colors[triangle];
        QRgb out = 0;
        for (int shift : {0, 8, 16, 24}) {
            double sum = 0.0;
            for (std::size_t k = 0; k < 3; ++k)
                sum += w[k] * double((rgb[k] >> shift) & 0xffu);
            out |= QRgb(std::clamp(std::lround(sum), 0L, 255L)) << shift;
        }
        return out;
    }
    case MeshFieldLayer::Kind::Bands: {
        if (!std::isfinite(value) || value < layer.lowerLimit || value <= layer.cutoff ||
            value > layer.upperLimit || layer.levelColors.empty())
            return 0;
        const auto band =
            std::size_t(std::upper_bound(layer.levels.begin(), layer.levels.end(), value) -
                        layer.levels.begin());
        return layer.levelColors[std::min(band, layer.levelColors.size() - 1)];
    }
    case MeshFieldLayer::Kind::Isolines: {
        if (!std::isfinite(value) || layer.levelColors.empty())
            return 0;
        // The value's change per pixel: its plane's gradient over the triangle.
        const double v0 = double((*values)[0]) - double((*values)[2]);
        const double v1 = double((*values)[1]) - double((*values)[2]);
        const double gx = (v0 * (p1.y() - p2.y()) - v1 * (p0.y() - p2.y())) / det;
        const double gy = ((p0.x() - p2.x()) * v1 - (p1.x() - p2.x()) * v0) / det;
        const double perPixel = std::max(std::hypot(gx, gy), 1e-20);
        double coverage = 0.0;
        for (std::size_t i = 0; i < layer.levels.size(); ++i) {
            const double halfWidth = i < layer.halfWidths.size() ? layer.halfWidths[i] : 0.5;
            coverage = std::max(
                coverage, std::clamp(halfWidth + 0.5 - std::abs(value - layer.levels[i]) / perPixel,
                                     0.0, 1.0));
        }
        if (coverage <= 0.0)
            return 0;
        const QRgb color = layer.levelColors.front();
        QRgb out = 0;
        for (int shift : {0, 8, 16, 24})
            out |= QRgb(std::lround(double((color >> shift) & 0xffu) * coverage)) << shift;
        return out;
    }
    }
    return 0;
}

std::shared_ptr<const MeshFieldsSnapshot> buildMeshFields(const SWMM2DResultsLayer &layer,
                                                          bool valuesOnGpu)
{
    using namespace OpenSWMM::Render;
    if (layer.cellCount() <= 0 || !layer.source())
        return nullptr;
    // S3: with the values on the GPU (the fast surface) every depth pass is drawn from them.
    const bool onGpu = valuesOnGpu && layer.fastSurfaceValues() != nullptr;
    const std::vector<CellPass> passes = cellPassesOf(layer);
    const auto first = std::find_if(passes.begin(), passes.end(), [onGpu](const CellPass &pass) {
        return pass.field || (onGpu && depthPass(pass.kind));
    });
    if (first == passes.end())
        return nullptr;
    auto out = std::make_shared<MeshFieldsSnapshot>();
    out->triangles = layer.triVertexIndices().size();
    out->time = layer.currentTimeIndex();
    out->frameRevision = layer.frameRevision();
    out->geomRevision = layer.geomRevision();
    out->revision = ++g_revision;
    std::vector<std::array<float, 3>> depths;
    bool depthsRead = false;
    // The depth passes' corners; S3: null with the values on the GPU (the layer reads them), and
    // then a pass draws without them.
    const auto cornersOf = [&]() -> const std::vector<std::array<float, 3>> * {
        if (onGpu)
            return nullptr;
        if (!std::exchange(depthsRead, true))
            depths = depthCorners(layer);
        return &depths;
    };
    const auto haveCorners = [&] { return onGpu || !cornersOf()->empty(); };
    for (auto pass = first; pass != passes.end(); ++pass) {
        MeshFieldLayer field;
        field.rowId = pass->row->id();
        bool drawn = false;
        switch (pass->kind) {
        case CellPass::Kind::DepthSmooth:
            drawn = haveCorners() &&
                    smoothDepthField(layer, *static_cast<SmoothDepthFillSublayer *>(pass->row),
                                     cornersOf(), field);
            break;
        case CellPass::Kind::DepthBands:
            drawn = pass->field
                        ? haveCorners() &&
                              depthBandsField(layer, *static_cast<ContourBandSublayer *>(pass->row),
                                              cornersOf(), field)
                    : onGpu ? flatBandsField(layer, *static_cast<ContourBandSublayer *>(pass->row),
                                             field)
                            : flatField(layer, *pass, field);
            break;
        case CellPass::Kind::DepthIsolines:
            drawn =
                haveCorners() && depthLinesField(layer, *static_cast<IsolineSublayer *>(pass->row),
                                                 cornersOf(), field);
            break;
        case CellPass::Kind::RowSmooth:
            drawn = rowSmoothField(layer, *static_cast<ResultScalarSublayer *>(pass->row), field);
            break;
        case CellPass::Kind::RowBands:
            drawn = rowBandsField(layer, *static_cast<ResultScalarSublayer *>(pass->row), field);
            break;
        case CellPass::Kind::RowIsolines:
            drawn = rowLinesField(layer, *static_cast<ResultScalarSublayer *>(pass->row), field);
            break;
        case CellPass::Kind::DepthCells:
            drawn = onGpu ? cellDepthField(layer, *static_cast<CellDepthFillSublayer *>(pass->row),
                                           field)
                          : flatField(layer, *pass, field);
            break;
        case CellPass::Kind::RowCells:
            drawn = flatField(layer, *pass, field);
            break;
        }
        if (drawn)
            out->layers.push_back(std::move(field));
    }
    if (out->layers.empty())
        return nullptr;
    // Owner 2026-12-12: the layer's own opacity over every field, as 2D's layer item.
    if (const double factor = layerFactor(layer); factor < 1.0)
        for (MeshFieldLayer &field : out->layers) {
            for (std::array<QRgb, 3> &corners : field.colors)
                for (QRgb &corner : corners)
                    corner = fadePremultiplied(corner, factor);
            for (QRgb &color : field.levelColors)
                color = fadePremultiplied(color, factor);
            field.belowColor = fadePremultiplied(field.belowColor, factor);
            for (QRgb &color : field.ramp.colors) // S3: the table the GPU shades with
                color = fadePremultiplied(color, factor);
            field.ramp.above = fadePremultiplied(field.ramp.above, factor);
        }
    return out;
}

// ---- S3 (2026-12-12): the values on the GPU --------------------------------------------------

namespace
{

/*! \brief ClassificationColorSampler::position() over \p ramp's range (mesh_locate.frag's rule). */
double rampPosition(const MeshFieldRamp &ramp, double value)
{
    if (ramp.logFloor > 0.0)
        return value > 0.0 ? std::log(value / ramp.logFloor) / std::log(ramp.high / ramp.logFloor)
                           : -1.0;
    return ramp.high > ramp.low ? (value - ramp.low) / (ramp.high - ramp.low) : 0.0;
}

} // namespace

MeshFieldRamp buildFieldRamp(const OpenSWMM::Render::ClassificationColorSampler &colors,
                             double opacity)
{
    MeshFieldRamp ramp;
    ramp.colors.resize(std::size_t(MeshFieldRamp::kTexels));
    const auto faded = [opacity](QColor color) {
        if (color.isValid())
            color.setAlphaF(float(color.alphaF() * opacity));
        return color;
    };
    for (int i = 0; i < MeshFieldRamp::kTexels; ++i)
        ramp.colors[std::size_t(i)] =
            premultipliedOf(faded(colors.rampColor(double(i) / (MeshFieldRamp::kTexels - 1))));
    ramp.low = colors.valueAt(0.0);
    ramp.high = colors.valueAt(1.0);
    ramp.logFloor = colors.logScale() ? colors.valueAt(0.0) : 0.0;
    if (const QColor above = faded(colors.aboveColor()); above.isValid())
        ramp.above = premultipliedOf(above);
    return ramp;
}

QRgb fieldRampColor(const MeshFieldRamp &ramp, double value)
{
    if (!std::isfinite(value) || ramp.colors.empty())
        return 0;
    if (value > ramp.high && qAlpha(ramp.above) > 0)
        return ramp.above;
    const double f = std::clamp(rampPosition(ramp, value), 0.0, 1.0);
    const int last = int(ramp.colors.size()) - 1;
    const double x = f * last;
    const int i0 = std::clamp(int(std::floor(x)), 0, last);
    const int i1 = std::min(i0 + 1, last);
    const double t = x - i0;
    const QRgb c0 = ramp.colors[std::size_t(i0)];
    const QRgb c1 = ramp.colors[std::size_t(i1)];
    QRgb out = 0;
    for (int shift : {0, 8, 16, 24}) {
        const double mixed =
            (1.0 - t) * double((c0 >> shift) & 0xffu) + t * double((c1 >> shift) & 0xffu);
        out |= QRgb(std::clamp(std::lround(mixed), 0L, 255L)) << shift;
    }
    return out;
}

MeshFieldLayer meshFieldAsCorners(const MeshFieldLayer &layer, const FastSurfaceValues &values,
                                  const MeshTopology &topology)
{
    MeshFieldLayer out = layer;
    if (layer.source == MeshFieldLayer::Source::Corners)
        return out;
    out.source = MeshFieldLayer::Source::Corners;
    out.ramp = MeshFieldRamp();
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    const std::size_t n = topology.triangles.size();
    out.values.assign(n, {kNaN, kNaN, kNaN});
    const bool colored = layer.kind == MeshFieldLayer::Kind::Colors;
    out.colors.assign(colored ? n : 0, {0u, 0u, 0u});
    const auto rampAt = [&](float d) {
        return fieldRampColor(layer.ramp, std::max(double(d), layer.lowerLimit));
    };
    for (std::size_t t = 0; t < n && t < topology.triangleCell.size(); ++t) {
        const int c = topology.triangleCell[t];
        if (c < 0 || std::size_t(c) >= values.cellDepth.size())
            continue;
        if (layer.source == MeshFieldLayer::Source::VertexDepth) {
            if (std::size_t(c) >= values.shown.size() || !values.shown[std::size_t(c)])
                continue;
            std::array<float, 3> d{kNaN, kNaN, kNaN};
            for (std::size_t k = 0; k < 3; ++k) {
                const int v = topology.triangles[t][k];
                if (v >= 0 && std::size_t(v) < values.vertexDepth.size())
                    d[k] = values.vertexDepth[std::size_t(v)];
            }
            if (!std::isfinite(d[0]) || !std::isfinite(d[1]) || !std::isfinite(d[2]) ||
                double(std::max({d[0], d[1], d[2]})) <= layer.cutoff)
                continue;
            out.values[t] = d;
            if (colored)
                out.colors[t] = {rampAt(d[0]), rampAt(d[1]), rampAt(d[2])};
        } else {
            const float d = values.cellDepth[std::size_t(c)];
            if (!std::isfinite(d) || double(d) <= layer.cutoff)
                continue;
            out.values[t] = {d, d, d};
            if (colored) {
                const QRgb color = rampAt(d);
                out.colors[t] = {color, color, color};
            }
        }
    }
    return out;
}

std::shared_ptr<const MeshValuesSnapshot> buildMeshValues(const SWMM2DResultsLayer &layer)
{
    const std::shared_ptr<const FastSurfaceValues> values = layer.fastSurfaceValues();
    const int cells = layer.cellCount();
    if (!values || cells <= 0 || values->cellDepth.size() != std::size_t(cells) ||
        values->shown.size() != std::size_t(cells))
        return nullptr;
    auto out = std::make_shared<MeshValuesSnapshot>();
    out->values = values;
    out->cellCount = cells;
    out->vertexCount = int(values->vertexDepth.size());
    out->time = values->frame;
    out->frameRevision = layer.frameRevision();
    out->geomRevision = layer.geomRevision();
    out->revision = ++g_revision;
    return out;
}

bool sameMeshValues(const MeshValuesSnapshot *a, const MeshValuesSnapshot *b)
{
    if (!a || !b)
        return a == b;
    return a->values == b->values && a->cellCount == b->cellCount &&
           a->vertexCount == b->vertexCount && a->geomRevision == b->geomRevision;
}

namespace
{

/*!
 * \brief P5.7: the water's triangles from a mesh's scene, beds and display fan (the layer's
 *        arrays, or the topology read from them). Scalability S5e (2026-12-13): with \p srs, the
 *        vertices are placed across the global thread pool, \p range at a time, each range on a
 *        frame of its own.
 */
std::shared_ptr<const WaterSnapshot> waterSnapshotFrom(const QVector<QPointF> &scene,
                                                       const std::vector<double> &bed,
                                                       const std::vector<std::array<int, 3>> &fan,
                                                       quint64 geomRevision, const GeoFrame &frame,
                                                       const HeightField *relief,
                                                       const SpatialReferenceSystem *srs, int range)
{
    const int vertexCount = scene.size();
    if (vertexCount == 0 || fan.empty() || bed.size() != std::size_t(vertexCount))
        return nullptr;

    std::vector<Vec3d> world(static_cast<std::size_t>(vertexCount));
    std::vector<char> vertexOk(std::size_t(vertexCount), 0);
    // Owner 2026-12-09 ("3d water surface must be at correct elevations"): the water's base is
    // its bed through the relief whatever the mesh's placement, so mesh_water.vert raises it to
    // its level (the bed plus the depth, exaggerated alike).
    const auto place = [&](const GeoFrame &on, int first, int last) {
        for (int v = first; v < last; ++v)
            vertexOk[std::size_t(v)] =
                std::isfinite(bed[std::size_t(v)]) &&
                        placeAt(scene[v], bedHeight(bed[std::size_t(v)], relief), on,
                                world[std::size_t(v)])
                    ? 1
                    : 0;
    };
    if (srs && range > 0 && vertexCount > range) {
        // The calling thread places ranges itself and lends some to pool threads free right now
        // (tryStart never queues: the locator's work, started beside, may hold the others), so a
        // busy pool costs it time, never a wait for a queued task.
        const int ranges = (vertexCount + range - 1) / range;
        std::atomic<int> next{0};
        const auto work = [&](const GeoFrame &on) {
            for (int r = next.fetch_add(1); r < ranges; r = next.fetch_add(1))
                place(on, r * range, std::min(vertexCount, (r + 1) * range));
        };
        QThreadPool *pool = QThreadPool::globalInstance();
        QSemaphore done;
        int helpers = 0;
        while (helpers < ranges - 1 && pool->tryStart([&]() {
            work(GeoFrame(srs));
            done.release();
        }))
            ++helpers;
        work(frame);
        done.acquire(helpers);
    } else {
        place(frame, 0, vertexCount);
    }

    auto out = std::make_shared<WaterSnapshot>();
    out->vertexCount = vertexCount;
    out->revision = ++g_revision;
    out->geomRevision = geomRevision;
    out->heightScale = relief ? relief->exaggeration() : 1.0;
    out->metersPerUnit = frame.isGlobe() ? 1.0 : frame.metersPerUnit();

    // Every display triangle the frame can place, filed as the cells are.
    const double span = anchorSpan(frame);
    std::map<std::array<long long, 3>, std::size_t> openChunk;
    for (const auto &tri : fan) {
        if (!std::all_of(tri.begin(), tri.end(), [&](int v) {
                return v >= 0 && v < vertexCount && vertexOk[std::size_t(v)];
            }))
            continue;
        WaterChunk &chunk = chunkFor(out->chunks, openChunk, world[std::size_t(tri[0])], span);
        for (int v : tri) {
            const Vec3d offset = world[std::size_t(v)] - chunk.anchor;
            WaterVertex vertex;
            vertex.position[0] = float(offset.x);
            vertex.position[1] = float(offset.y);
            vertex.position[2] = float(offset.z);
            vertex.vertex = quint32(v);
            chunk.vertices.push_back(vertex);
        }
    }

    // One planar frame for the whole mesh: east and north at the first anchor, in meters.
    if (!out->chunks.empty()) {
        const Vec3d origin = out->chunks.front().anchor;
        out->east = frame.eastAt(origin);
        out->north = frame.northAt(origin);
        for (WaterChunk &chunk : out->chunks) {
            chunk.up = frame.upAt(chunk.anchor);
            const Vec3d d = chunk.anchor - origin;
            chunk.planar = QPointF(d.dot(out->east) * out->metersPerUnit,
                                   d.dot(out->north) * out->metersPerUnit);
        }
    }
    return out;
}

} // namespace

std::shared_ptr<const WaterSnapshot> buildWaterSnapshot(const SWMM2DResultsLayer &layer,
                                                        const GeoFrame &frame,
                                                        const HeightField *relief)
{
    return waterSnapshotFrom(layer.m_sceneVerts, layer.vertexBedElevations(),
                             layer.triVertexIndices(), layer.geomRevision(), frame, relief, nullptr,
                             0);
}

std::shared_ptr<const WaterSnapshot>
buildWaterSnapshot(const MeshTopology &topology, quint64 geomRevision, const GeoFrame &frame,
                   const HeightField *relief, const SpatialReferenceSystem *srs, int range)
{
    return waterSnapshotFrom(topology.scene, topology.bed, topology.triangles, geomRevision, frame,
                             relief, srs, range);
}

std::shared_ptr<const WaterLevelsSnapshot> buildWaterLevels(const SWMM2DResultsLayer &layer)
{
    return buildWaterLevels(layer, captureWaterStep(layer));
}

WaterStep captureWaterStep(const SWMM2DResultsLayer &layer)
{
    WaterStep step;
    step.time = layer.currentTimeIndex();
    step.frameRevision = layer.frameRevision();
    step.geomRevision = layer.geomRevision();
    step.dryDepth = layer.dryDepth();
    step.velocity = layer.cellVelocities();
    const int cells = layer.cellCount();
    if (cells <= 0)
        return step;
    // A fast surface's cell depths are its triangles' (FastSurfaceValues): shared, not copied.
    if (const std::shared_ptr<const FastSurfaceValues> fast = layer.fastSurfaceValues();
        fast && fast->cellDepth.size() == std::size_t(cells)) {
        step.depth = std::shared_ptr<const std::vector<float>>(fast, &fast->cellDepth);
        return step;
    }
    // Else the cells' own: one contiguous copy, not a read through each cell's first triangle.
    if (const std::vector<float> &depths = layer.currentCellDepths();
        depths.size() == std::size_t(cells)) {
        step.depth = std::make_shared<const std::vector<float>>(depths);
        return step;
    }
    auto depth = std::make_shared<std::vector<float>>(std::size_t(cells));
    for (int c = 0; c < cells; ++c)
        (*depth)[std::size_t(c)] = cellDepth(layer, c);
    step.depth = std::move(depth);
    return step;
}

std::shared_ptr<const WaterLevelsSnapshot> buildWaterLevels(const SWMM2DResultsLayer &layer,
                                                            const WaterStep &step)
{
    const std::vector<std::array<int, 4>> &cells = layer.cellVertexIndices();
    const std::vector<double> &bed = layer.vertexBedElevations();
    const std::vector<int> &range = layer.cellTriRange();
    const int vertexCount = int(bed.size());
    const int cellCount = layer.cellCount();
    if (cellCount <= 0 || vertexCount == 0 || cells.size() != std::size_t(cellCount) ||
        !step.depth || step.depth->size() != std::size_t(cellCount))
        return nullptr;
    // The step's velocities, none when its triangles carry none.
    const std::array<std::vector<float>, 2> *velocity =
        step.velocity && (*step.velocity)[0].size() == std::size_t(cellCount) &&
                (*step.velocity)[1].size() == std::size_t(cellCount)
            ? step.velocity.get()
            : nullptr;
    const auto corner = [&](int v) {
        return v >= 0 && v < vertexCount && std::isfinite(bed[std::size_t(v)]);
    };

    // The wet cells' levels and velocities, summed at their corners.
    auto out = std::make_shared<WaterLevelsSnapshot>();
    std::vector<double> levelSum(std::size_t(vertexCount), 0.0);
    std::vector<double> eastSum(std::size_t(vertexCount), 0.0);
    std::vector<double> northSum(std::size_t(vertexCount), 0.0);
    std::vector<int> wetAround(std::size_t(vertexCount), 0);
    const double dryDepth = step.dryDepth;
    for (int c = 0; c < cellCount; ++c) {
        // Its first display triangle's depth (cellDepth), none without one.
        if (std::size_t(c) + 1 >= range.size() ||
            range[std::size_t(c) + 1] <= range[std::size_t(c)])
            continue;
        const float depth = (*step.depth)[std::size_t(c)];
        if (!std::isfinite(depth) || depth <= dryDepth)
            continue;
        double bedSum = 0.0;
        int corners = 0;
        for (int v : cells[std::size_t(c)])
            if (corner(v)) {
                bedSum += bed[std::size_t(v)];
                ++corners;
            }
        if (corners == 0)
            continue;
        const double level = bedSum / corners + double(depth);
        // The scene keeps y down: north is -vy.
        double east = 0.0;
        double north = 0.0;
        if (velocity) {
            const float vx = (*velocity)[0][std::size_t(c)];
            const float vy = (*velocity)[1][std::size_t(c)];
            if (std::isfinite(vx) && std::isfinite(vy)) {
                east = vx;
                north = -vy;
            }
        }
        ++out->wetCells;
        for (int v : cells[std::size_t(c)])
            if (corner(v)) {
                levelSum[std::size_t(v)] += level;
                eastSum[std::size_t(v)] += east;
                northSum[std::size_t(v)] += north;
                ++wetAround[std::size_t(v)];
            }
    }
    const double none = std::numeric_limits<double>::quiet_NaN();
    std::vector<double> level(std::size_t(vertexCount), none);
    for (std::size_t v = 0; v < level.size(); ++v)
        if (wetAround[v] > 0)
            level[v] = levelSum[v] / wetAround[v];

    // One ring out: the highest level among each cell's leveled corners, at its other corners.
    std::vector<double> ring(std::size_t(vertexCount), -std::numeric_limits<double>::infinity());
    for (const auto &cellCorners : cells) {
        double highest = -std::numeric_limits<double>::infinity();
        for (int v : cellCorners)
            if (corner(v) && std::isfinite(level[std::size_t(v)]))
                highest = std::max(highest, level[std::size_t(v)]);
        if (!std::isfinite(highest))
            continue;
        for (int v : cellCorners)
            if (corner(v) && !std::isfinite(level[std::size_t(v)]))
                ring[std::size_t(v)] = std::max(ring[std::size_t(v)], highest);
    }

    const std::size_t rows =
        (std::size_t(vertexCount) + kWaterLevelsWidth - 1) / std::size_t(kWaterLevelsWidth);
    out->texels.assign(rows * std::size_t(kWaterLevelsWidth) * 4, 0.0f);
    for (std::size_t t = 0; t < rows * std::size_t(kWaterLevelsWidth); ++t)
        out->texels[t * 4] = std::numeric_limits<float>::quiet_NaN();
    for (std::size_t v = 0; v < std::size_t(vertexCount); ++v) {
        const double at = std::isfinite(level[v])  ? level[v]
                          : std::isfinite(ring[v]) ? ring[v]
                                                   : none;
        float *texel = &out->texels[v * 4];
        texel[0] = float(at - bed[v]);
        texel[3] = std::isfinite(texel[0]) ? 1.0f : 0.0f;
        if (wetAround[v] > 0) {
            texel[1] = float(eastSum[v] / wetAround[v]);
            texel[2] = float(northSum[v] / wetAround[v]);
        }
    }
    out->vertexCount = vertexCount;
    out->time = step.time;
    out->frameRevision = step.frameRevision;
    out->revision = ++g_revision;
    out->geomRevision = step.geomRevision;
    out->dryDepth = step.dryDepth;
    return out;
}

WaterLook buildWaterLook(const SWMM2DResultsLayer &layer)
{
    WaterLook look;
    const OpenSWMM::Render::WaterSurfaceSublayer *row = layer.waterSurfaceSublayer();
    if (!row)
        return look;
    const OpenSWMM::Render::WaterSurfaceStyle *style = row->waterStyle();
    look.shallow = style->shallowColor();
    look.deep = style->deepColor();
    look.clarity = style->clarity();
    look.waves = style->waves();
    look.glint = style->glint();
    look.shoreline = style->shoreline();
    look.shorelineWidth = style->shorelineWidth();
    look.minimumDepth = style->minimumDepth();
    look.edgeWidth = style->edgeWidth();
    look.edgeColor = style->edgeColor();
    look.minimumOpacity = style->minimumOpacity();
    // Owner 2026-12-12: the row's opacity times the layer's own.
    look.opacity = std::clamp<double>(row->opacity(), 0.0, 1.0) * layerFactor(layer);
    return look;
}

GroundwaterTableLook buildGroundwaterTableLook(const SWMM2DResultsLayer &layer)
{
    GroundwaterTableLook look;
    const OpenSWMM::Render::GroundwaterTableSublayer *row = layer.groundwaterTableSublayer();
    if (!row || !row->isVisible())
        return look;
    look.color = row->tableStyle()->color();
    look.shaded = row->tableStyle()->shaded();
    look.opacity = std::clamp<double>(row->opacity(), 0.0, 1.0) * layerFactor(layer);
    return look;
}

namespace
{
const QString kGroundwaterTable = QStringLiteral("Mesh2_face_gw_table_elev");

/*! \brief The water table's descriptor key in \p layer's results; empty without one. */
QString groundwaterTableKey(const SWMM2DResultsLayer &layer)
{
    const IMesh2DSource *source = layer.source();
    if (!source)
        return {};
    for (const auto &v : source->faceVariables())
        if (v.dataset == kGroundwaterTable && v.species.isEmpty() && !v.derived)
            return v.key();
    return {};
}
} // namespace

bool resultsHaveGroundwaterTable(const SWMM2DResultsLayer &layer)
{
    return !groundwaterTableKey(layer).isEmpty();
}

std::shared_ptr<const WaterLevelsSnapshot>
buildGroundwaterTableLevels(const SWMM2DResultsLayer &layer)
{
    const QString key = groundwaterTableKey(layer);
    if (key.isEmpty())
        return nullptr;
    const std::vector<std::array<int, 4>> &cells = layer.cellVertexIndices();
    const std::vector<double> &bed = layer.vertexBedElevations();
    const int vertexCount = int(bed.size());
    const int cellCount = layer.cellCount();
    if (cellCount <= 0 || vertexCount == 0 || cells.size() != std::size_t(cellCount))
        return nullptr;
    const int time = std::max(0, layer.currentTimeIndex());
    const std::shared_ptr<const openswmmvis::io::Mesh2DScalarFrame> frame =
        layer.resultFrame(key, time);
    if (!frame || !frame->error.isEmpty() || frame->values.size() != std::size_t(cellCount) ||
        frame->status.size() != frame->values.size())
        return nullptr;

    // Each cell's table at its corners, averaged.
    std::vector<double> sum(std::size_t(vertexCount), 0.0);
    std::vector<int> around(std::size_t(vertexCount), 0);
    for (int c = 0; c < cellCount; ++c) {
        const float table = frame->values[std::size_t(c)];
        if (frame->status[std::size_t(c)] != openswmmvis::io::Mesh2DValueStatus::Valid ||
            !std::isfinite(table))
            continue;
        for (int v : cells[std::size_t(c)])
            if (v >= 0 && v < vertexCount && std::isfinite(bed[std::size_t(v)])) {
                sum[std::size_t(v)] += table;
                ++around[std::size_t(v)];
            }
    }
    auto out = std::make_shared<WaterLevelsSnapshot>();
    const std::size_t rows =
        (std::size_t(vertexCount) + kWaterLevelsWidth - 1) / std::size_t(kWaterLevelsWidth);
    out->texels.assign(rows * std::size_t(kWaterLevelsWidth) * 4, 0.0f);
    for (std::size_t v = 0; v < std::size_t(vertexCount); ++v) {
        float *texel = &out->texels[v * 4];
        if (around[v] > 0) {
            texel[0] = float(sum[v] / around[v] - bed[v]); // below the ground: negative
            texel[3] = 1.0f;
        } else {
            texel[0] = std::numeric_limits<float>::quiet_NaN();
        }
    }
    out->vertexCount = vertexCount;
    out->time = time;
    out->frameRevision = layer.frameRevision();
    out->revision = ++g_revision;
    out->geomRevision = layer.geomRevision();
    return out;
}

namespace
{

/*! \brief \p color with its alpha times \p opacity, packed (straight RGBA8). */
quint32 packWithOpacity(const QColor &color, double opacity)
{
    QColor rgb = color.toRgb();
    rgb.setAlpha(int(std::lround(rgb.alpha() * std::clamp(opacity, 0.0, 1.0))));
    return packColor(rgb);
}

/*! \brief Whether 2D's LOD gate draws a layer's markers: its box over its display triangles. */
/*!
 * \struct VertexLook
 * \brief C6a (2026-12-09): how the mesh layer's vertex row colors and sizes each marker by its
 *        attribute keys, as SWMM2DMeshQSGRenderer's AttributeColorer and AttributeScaler do: the
 *        key's values (parallel to the vertices), its observed range and, for a classified
 *        scheme, the class edges; without values the style's uniform color and size, which is
 *        what the results layer's row draws in 2D.
 */
struct VertexLook {
    const QVector<float> *colorValues = nullptr;
    bool category = false;
    bool classified = false;
    double lo = 0.0;
    double hi = 1.0;
    QVector<double> classEdges;
    const QVector<float> *sizeValues = nullptr;
    bool sized = false;
    double sizeLo = 0.0;
    double sizeHi = 1.0;
};

VertexLook vertexLookOf(const OpenSWMM::Render::MeshNodeStyle &style, const SWMM2DMeshLayer &mesh)
{
    VertexLook look;
    const QByteArray colorKey = style.colorByAttributeKey();
    if (!colorKey.isEmpty()) {
        look.colorValues = &mesh.vertexAttributeValues(colorKey);
        look.category = style.colorsByCategory();
        double lo = 0.0;
        double hi = 1.0;
        if (mesh.vertexAttributeRange(colorKey, &lo, &hi)) {
            look.lo = lo;
            look.hi = hi;
        }
        if (!(look.hi > look.lo))
            look.hi = look.lo + 1.0;
        const OpenSWMM::Render::ClassificationScheme &scheme = style.scheme();
        look.classified =
            !look.category &&
            scheme.mode() == OpenSWMM::Render::ClassificationScheme::ClassMode::Classified;
        if (look.classified)
            look.classEdges =
                scheme.levelEdges(look.lo, look.hi,
                                  schemeNeedsSamples(scheme) ? mesh.vertexAttributeSamples(colorKey)
                                                             : QVector<double>{});
    }
    const QByteArray sizeKey = style.sizeByAttributeKey();
    if (!sizeKey.isEmpty()) {
        look.sizeValues = &mesh.vertexAttributeValues(sizeKey);
        look.sized = mesh.vertexAttributeRange(sizeKey, &look.sizeLo, &look.sizeHi);
    }
    return look;
}

/*! \brief The fill of vertex \p v's marker under \p look, else the style's color; false for a
 *         hidden category (2D draws none). */
bool vertexFill(const OpenSWMM::Render::MeshNodeStyle &style, const VertexLook &look, int v,
                QColor &fill)
{
    fill = style.color();
    if (!look.colorValues)
        return true;
    const float value = v < look.colorValues->size() ? (*look.colorValues)[v]
                                                     : std::numeric_limits<float>::quiet_NaN();
    if (!std::isfinite(value)) {
        fill = style.noDataColor();
        return true;
    }
    if (look.category) {
        const int c = int(std::lround(value));
        if (!style.categoryVisible(c))
            return false;
        fill = style.categoryColorForValue(c);
        return true;
    }
    fill = look.classified ? style.scheme().colorForClassified(double(value), look.classEdges)
                           : style.scheme().colorForValue(double(value), look.lo, look.hi);
    return true;
}

/*! \brief The size in px of vertex \p v's marker under \p look: linear from sizeMinPx at the key's
 *         minimum to sizeMaxPx at its maximum; the style's size without a value. */
double vertexSizePx(const OpenSWMM::Render::MeshNodeStyle &style, const VertexLook &look, int v)
{
    if (!look.sized || !look.sizeValues || v < 0 || v >= look.sizeValues->size() ||
        !std::isfinite((*look.sizeValues)[v]))
        return style.markerSizePx();
    const double t = look.sizeHi > look.sizeLo
                         ? std::clamp((double((*look.sizeValues)[v]) - look.sizeLo) /
                                          (look.sizeHi - look.sizeLo),
                                      0.0, 1.0)
                         : 0.0;
    return style.sizeMinPx() + (style.sizeMaxPx() - style.sizeMinPx()) * t;
}

bool markersPass(const QRectF &box, std::size_t triangles, double pixelsPerUnit,
                 double minCellAreaPx)
{
    if (triangles == 0 || !(pixelsPerUnit > 0.0))
        return false;
    const double cellArea = box.width() * box.height() / double(triangles);
    return cellArea * pixelsPerUnit * pixelsPerUnit >= minCellAreaPx;
}

} // namespace

bool meshMarksPass(const MeshVertexMarkGroup &group, double pixelsPerUnit)
{
    return markersPass(group.sceneBox, group.triangles, pixelsPerUnit, group.minCellAreaPx);
}

std::vector<MeshVertexMarkGroup> meshVertexMarks(const SWMM2DResultsLayer *results,
                                                 const SWMM2DMeshLayer *mesh,
                                                 double meshMetersPerUnit, const QRectF *within,
                                                 double pixelsPerUnit)
{
    using OpenSWMM::Render::MeshNodeSublayer;
    const auto shown = [](const MeshNodeSublayer *row) {
        return row && row->isVisible() && row->opacity() > 0.0 && row->nodeStyle();
    };
    QList<const MeshNodeSublayer *> resultRows;
    if (results && results->isVisible() && results->opacity() > 0.0 &&
        shown(results->meshNodeSublayer()))
        resultRows.append(results->meshNodeSublayer());
    QList<const MeshNodeSublayer *> meshRows;
    const bool meshShown = mesh && mesh->isVisible() && mesh->opacity() > 0.0;
    if (meshShown)
        for (const MeshNodeSublayer *row : mesh->vertexRows())
            if (shown(row))
                meshRows.append(row);
    // Owner 2026-12-12: the coupled vertices, the blown-out lids and the groundwater markers, as
    // 2D's passes 5b and 5c draw them.
    const OpenSWMM::Render::CoupledNodeSublayer *coupled =
        meshShown ? mesh->coupledNodeSublayer() : nullptr;
    if (coupled && !coupled->isVisible())
        coupled = nullptr;
    const OpenSWMM::Render::GroundwaterMarkerSublayer *groundwater =
        meshShown ? mesh->groundwaterMarkerSublayer() : nullptr;
    if (groundwater && (!groundwater->isVisible() || !groundwater->markerStyle()))
        groundwater = nullptr;
    // The coupled markers take the first vertex row's shape, as in 2D; the lids another.
    const MeshNodeSublayer *firstRow = meshShown ? mesh->meshNodeSublayer() : nullptr;
    const int coupledShape =
        firstRow && firstRow->nodeStyle() ? int(firstRow->nodeStyle()->shape()) : 0;
    std::vector<MeshVertexMarkGroup> groups;
    groups.reserve(2);
    const auto mark = [&](MeshVertexMarkGroup &group, const QPointF &scene, double bed,
                          const MeshNodeSublayer &row, const VertexLook &look, int v,
                          double layerOpacity) {
        if (within && !within->contains(scene))
            return;
        const OpenSWMM::Render::MeshNodeStyle &style = *row.nodeStyle();
        QColor fill;
        if (!vertexFill(style, look, v, fill))
            return; // C6a: a hidden category is not drawn
        const double opacity = row.opacity() * layerOpacity; // owner 2026-12-12: the layer's too
        group.marks.push_back({scene, bed, packWithOpacity(fill, opacity),
                               packWithOpacity(style.outlineColor(), opacity),
                               float(vertexSizePx(style, look, v)), float(style.outlineWidthPx()),
                               int(style.shape())});
    };
    // A layer's group with its gate inputs, gated when a scale is given and 2D's gate fails.
    const auto open = [&](const QRectF &box, std::size_t triangles,
                          double minCellAreaPx) -> MeshVertexMarkGroup & {
        MeshVertexMarkGroup &group = groups.emplace_back();
        group.sceneBox = box;
        group.triangles = triangles;
        group.minCellAreaPx = minCellAreaPx;
        group.gated = pixelsPerUnit > 0.0 && !meshMarksPass(group, pixelsPerUnit);
        return group;
    };

    if (!resultRows.isEmpty()) {
        MeshVertexMarkGroup &group = open(results->m_sceneBBox, results->triVertexIndices().size(),
                                          OpenSWMM::Render::Qsg2DLodPolicy::kMarkerMinCellAreaPx);
        if (!group.gated) {
            const QVector<QPointF> &scene = results->m_sceneVerts;
            const std::vector<double> &bed = results->vertexBedElevations();
            const int n = std::min(int(scene.size()), int(bed.size()));
            // The results layer's row is uniform (2D draws it so: it has no mesh attributes).
            const double layerOpacity = layerFactor(*results);
            for (const MeshNodeSublayer *row : resultRows)
                for (int v = 0; v < n; ++v)
                    mark(group, scene[v], bed[std::size_t(v)], *row, VertexLook{}, v, layerOpacity);
        }
    }
    if (!meshRows.isEmpty() || coupled) {
        MeshVertexMarkGroup &group = open(mesh->m_sceneBBox, std::size_t(mesh->m_sceneTris.size()),
                                          mesh->vertexMinCellAreaPx());
        const auto &nodes = mesh->m_sceneNodes;
        if (meshRows.isEmpty() &&
            std::none_of(nodes.begin(), nodes.end(), [](const auto &node) { return node.tagged; }))
            groups.pop_back(); // nothing coupled, no row: no group at any zoom, as with no row
        else if (!group.gated) {
            const auto &vertices = mesh->mesh().vertices;
            const int n = std::min(int(vertices.size()), int(mesh->m_sceneNodes.size()));
            const double layerOpacity = layerFactor(*mesh);
            for (const MeshNodeSublayer *row : meshRows) {
                // C6a: colored and sized by the row's attribute keys, as 2D draws it.
                const VertexLook look = vertexLookOf(*row->nodeStyle(), *mesh);
                for (int v = 0; v < n; ++v)
                    if (!coupled || !mesh->m_sceneNodes[v].tagged) // the coupled row draws it
                        mark(group, mesh->m_sceneNodes[v].pt, vertices[v].z * meshMetersPerUnit,
                             *row, look, v, layerOpacity);
            }
            if (coupled) {
                // 2D's pass 5b: over the rows, in the coupled color at the row's opacity, its
                // size, no outline.
                const OpenSWMM::Render::CoupledNodeStyle *style = coupled->coupledStyle();
                const quint32 fill =
                    packWithOpacity(style ? style->color() : QColor(0xff, 0x8c, 0, 235),
                                    coupled->opacity() * layerOpacity);
                const float sizePx = style ? float(style->markerSizePx()) : 5.0f;
                for (int v = 0; v < n; ++v) {
                    const QPointF &scene = mesh->m_sceneNodes[v].pt;
                    if (mesh->m_sceneNodes[v].tagged && (!within || within->contains(scene)))
                        group.marks.push_back({scene, vertices[v].z * meshMetersPerUnit, fill, 0u,
                                               sizePx, 0.0f, coupledShape});
                }
            }
        }
    }
    // At every zoom, as 2D draws them (no vertex gate): the blown-out lids, then the groundwater
    // sources (squares) and node beds (diamonds), each at the bed under it (none off the mesh).
    const QVector<QPointF> lids =
        coupled && coupled->coupledStyle() ? mesh->blownOutMarkerPoints() : QVector<QPointF>();
    if (!lids.isEmpty() || (groundwater && !mesh->groundwaterSceneMarkers().isEmpty())) {
        MeshVertexMarkGroup &group = groups.emplace_back(); // never gated
        group.sceneBox = mesh->m_sceneBBox;
        group.triangles = std::size_t(mesh->m_sceneTris.size());
        const double layerOpacity = layerFactor(*mesh);
        const auto add = [&](const QPointF &scene, quint32 fill, quint32 outline, double sizePx,
                             double outlineWidthPx, int shape) {
            if (!within || within->contains(scene))
                group.marks.push_back({scene,
                                       mesh->sampleZAt(scene.x(), scene.y()) * meshMetersPerUnit,
                                       fill, outline, float(sizePx), float(outlineWidthPx), shape});
        };
        if (!lids.isEmpty()) {
            // 2D's pass 5b: in the blown-out color and size, a light ring, apart in shape.
            const OpenSWMM::Render::CoupledNodeStyle &style = *coupled->coupledStyle();
            const double opacity = coupled->opacity() * layerOpacity;
            const quint32 fill = packWithOpacity(style.blownOutColor(), opacity);
            const quint32 ring = packWithOpacity(QColor(255, 255, 255, 230), opacity);
            const int shape = OpenSWMM::Render::CoupledNodeStyle::blownOutShape(coupledShape);
            for (const QPointF &lid : lids)
                add(lid, fill, ring, style.blownOutSizePx(), 0.75, shape);
        }
        if (groundwater) {
            // 2D's pass 5c: a source a square, a bed a diamond (gray with its exchange off).
            using Kind = OpenSWMMVis::Groundwater::GroundwaterMapMarker::Kind;
            using OpenSWMM::Render::MarkerShape;
            const OpenSWMM::Render::GroundwaterMarkerStyle &style = *groundwater->markerStyle();
            const double opacity = groundwater->opacity() * layerOpacity;
            for (const auto &marker : mesh->groundwaterSceneMarkers()) {
                const QColor color = marker.kind == Kind::Source    ? style.sourceColor()
                                     : marker.kind == Kind::NodeBed ? style.bedColor()
                                                                    : style.noExchangeColor();
                const MarkerShape shape =
                    marker.kind == Kind::Source ? MarkerShape::Square : MarkerShape::Diamond;
                add(marker.pt, packWithOpacity(color, opacity), 0u, style.markerSizePx(), 0.0,
                    int(shape));
            }
        }
    }
    return groups;
}

std::shared_ptr<const MeshVerticesSnapshot>
buildMeshVertices(const SWMM2DResultsLayer *results, const SWMM2DMeshLayer *mesh,
                  double meshMetersPerUnit, const MeshViewSampling &view, const GeoFrame &frame,
                  const HeightField *relief)
{
    // 2D's LOD gate at the view's scale; a view without a scale draws no marker (markersPass).
    const bool scaled = view.pixelsPerUnit > 0.0;
    const QRectF nowhere;
    const std::vector<MeshVertexMarkGroup> groups = meshVertexMarks(
        results, mesh, meshMetersPerUnit, scaled ? &view.footprint : &nowhere, view.pixelsPerUnit);
    if (groups.empty())
        return nullptr;

    auto out = std::make_shared<MeshVerticesSnapshot>();
    out->revision = ++g_revision;
    const double span = anchorSpan(frame);
    std::map<std::array<long long, 3>, std::size_t> chunkOf;
    for (const MeshVertexMarkGroup &group : groups) {
        out->gated = out->gated || group.gated || !scaled;
        for (const MeshVertexMark &mark : group.marks) {
            Vec3d world;
            if (!placeAtBed(mark.scene, mark.bed, frame, relief, world))
                continue;
            const std::array<long long, 3> key = {(long long)std::floor(world.x / span),
                                                  (long long)std::floor(world.y / span),
                                                  (long long)std::floor(world.z / span)};
            auto found = chunkOf.find(key);
            if (found == chunkOf.end()) {
                MeshMarkerChunk chunk;
                chunk.anchor = Vec3d((double(key[0]) + 0.5) * span, (double(key[1]) + 0.5) * span,
                                     (double(key[2]) + 0.5) * span);
                out->chunks.push_back(std::move(chunk));
                found = chunkOf.emplace(key, out->chunks.size() - 1).first;
            }
            MeshMarkerChunk &chunk = out->chunks[found->second];
            NetworkMarker marker;
            marker.position[0] = float(world.x - chunk.anchor.x);
            marker.position[1] = float(world.y - chunk.anchor.y);
            marker.position[2] = float(world.z - chunk.anchor.z);
            marker.fill = mark.fill;
            marker.outline = mark.outline;
            marker.size = mark.sizePx;
            marker.outlineWidth = mark.outlineWidthPx;
            marker.shape = float(mark.shape);
            chunk.markers.push_back(marker);
            ++out->count;
        }
    }
    if (out->count > kMaxMeshMarkers) {
        out->chunks.clear();
        out->count = 0;
        out->capped = true;
    }
    return out;
}

std::shared_ptr<const MeshVerticesSnapshot>
mergeMeshVertices(std::shared_ptr<const MeshVerticesSnapshot> rows,
                  const MeshSelectionSnapshot *selection)
{
    if (!selection || selection->vertexMarkers.empty())
        return rows;
    auto out = std::make_shared<MeshVerticesSnapshot>();
    out->revision = ++g_revision;
    if (rows) {
        out->chunks = rows->chunks;
        out->count = rows->count;
        out->gated = rows->gated;
    }
    for (const MeshMarkerChunk &chunk : selection->vertexMarkers) {
        out->chunks.push_back(chunk);
        out->count += int(chunk.markers.size());
    }
    return out;
}

namespace
{

/*! \brief C6d: one row's arrows in scene coordinates, with their shaft's half-width and head's
 *         length in scene units. */
struct SceneArrows {
    std::vector<OpenSWMM::Render::ResultVectorArrow> arrows;
    double shaftHalf = 0.0;
    double headScene = 0.0;
};

/*!
 * \brief C6d: the Flow Velocity row's glyphs (2D's legacy arrows) as 2D's Pass 4
 *        (swmm2dresultsqsgrenderer.cpp) draws them: at the points of a grid at the style's
 *        spacing from the corner of the view's footprint within the mesh, the velocity
 *        interpolated there; with a 1 px spacing where 2D's level of detail allows its dense
 *        mode, each display triangle's own at its centroid, none under the style's dry-depth
 *        cutoff. The tail at the point; the length and color the style's for the speed, the color
 *        at the row's opacity. The grid coarsens to 2D's glyph cap: the footprint of a tilted 3D
 *        view can be far wider than a screen.
 */
SceneArrows flowVelocityGlyphs(const SWMM2DResultsLayer &results,
                               const OpenSWMM::Render::VelocityVectorSublayer &row,
                               const MeshViewSampling &view)
{
    const OpenSWMM::Render::VelocityVectorStyle &style = *row.vectorStyle();
    SceneArrows out;
    out.shaftHalf = 0.5 * style.shaftWidthPx() / view.pixelsPerUnit;
    out.headScene = style.headSizePx() / view.pixelsPerUnit;
    const QRectF box = results.m_sceneBBox;
    const QRectF seen = view.footprint.intersected(box);
    if (seen.isEmpty())
        return out;
    // Owner 2026-12-12: the row's opacity times the layer's own.
    const double opacity = std::clamp<double>(row.opacity(), 0.0, 1.0) * layerFactor(results);
    const double skip = std::max(std::max(results.maxVelocity(), 1e-6) * 1e-4, 1e-9);
    const auto glyph = [&](const QPointF &at, double vx, double vy, double speed) {
        const double length = style.glyphLengthPxForSpeed(speed) / view.pixelsPerUnit;
        if (!(speed > 0.0) || !(length > 0.0))
            return;
        QColor color = style.colorForSpeed(speed).toRgb();
        color.setAlpha(int(std::lround(color.alpha() * opacity)));
        out.arrows.push_back({at, at + QPointF(vx, vy) / speed * length, color});
    };
    const int triangles = int(results.m_sceneTris.size());
    OpenSWMM::Render::Qsg2DLodInputs lod;
    lod.viewportWidthPx = view.footprint.width() * view.pixelsPerUnit;
    lod.viewportHeightPx = view.footprint.height() * view.pixelsPerUnit;
    lod.extentWidth = view.footprint.width();
    lod.extentHeight = view.footprint.height();
    lod.cellCount = triangles;
    lod.meshBBoxArea = box.width() * box.height();
    lod.visibleFraction =
        lod.meshBBoxArea > 0.0 ? seen.width() * seen.height() / lod.meshBBoxArea : 1.0;
    lod.wantVelocity = true;
    const OpenSWMM::Render::Qsg2DLodDecision decision =
        OpenSWMM::Render::Qsg2DLodPolicy::decide(lod);
    if (style.glyphSpacingPx() <= 1.0 && decision.denseVelocityAllowed) {
        const double dryCut = style.dryDepthCutoff();
        for (int t = 0; t < triangles; ++t) {
            const SWMM2DResultsLayer::SceneTri &tri = results.m_sceneTris[t];
            if (seen.contains(tri.centroid) && results.sceneTriangleDepth(t) >= dryCut &&
                tri.vmag >= skip)
                glyph(tri.centroid, tri.vx, tri.vy, tri.vmag);
        }
        return out;
    }
    double step =
        (style.glyphSpacingPx() > 1.0 ? style.glyphSpacingPx() : 8.0) / view.pixelsPerUnit;
    const double points = (seen.width() / step + 1.0) * (seen.height() / step + 1.0);
    if (decision.maxVelocityGlyphs > 0 && points > double(decision.maxVelocityGlyphs))
        step *= std::sqrt(points / double(decision.maxVelocityGlyphs));
    for (double y = seen.top(); y <= seen.bottom(); y += step)
        for (double x = seen.left(); x <= seen.right(); x += step) {
            float vx = 0.0f;
            float vy = 0.0f;
            if (!results.velocityAtScene(QPointF(x, y), vx, vy))
                continue;
            const double speed = std::hypot(double(vx), double(vy));
            if (speed >= skip)
                glyph(QPointF(x, y), vx, vy, speed);
        }
    return out;
}

/*!
 * \brief The display triangle of results cell \p c that \p p is in, or the one it is nearest to
 *        being in (as a point between two samples may lie just outside), in \p best (-1 without
 *        one) with \p p's barycentric \p weights in it; false without one or when \p p lies
 *        outside it.
 */
bool triangleOf(const SWMM2DResultsLayer &results, int c, const QPointF &p, int &best,
                std::array<double, 3> &weights)
{
    const std::vector<std::array<int, 3>> &triangles = results.triVertexIndices();
    const std::vector<int> &cellTris = results.cellTriRange();
    const QVector<QPointF> &vertices = results.m_sceneVerts;
    const int vertexCount =
        std::min(int(results.vertexBedElevations().size()), int(vertices.size()));
    best = -1;
    double inside = -std::numeric_limits<double>::infinity();
    if (c < 0 || std::size_t(c) + 1 >= cellTris.size())
        return false;
    for (int t = cellTris[std::size_t(c)]; t < cellTris[std::size_t(c) + 1]; ++t) {
        if (t < 0 || std::size_t(t) >= triangles.size())
            continue;
        const std::array<int, 3> &tri = triangles[std::size_t(t)];
        if (std::min({tri[0], tri[1], tri[2]}) < 0 ||
            std::max({tri[0], tri[1], tri[2]}) >= vertexCount)
            continue;
        const QPointF a = vertices[tri[0]];
        const QPointF b = vertices[tri[1]];
        const QPointF d = vertices[tri[2]];
        const double area = (b.x() - a.x()) * (d.y() - a.y()) - (d.x() - a.x()) * (b.y() - a.y());
        if (std::abs(area) < 1e-12)
            continue;
        const double l1 =
            ((p.x() - a.x()) * (d.y() - a.y()) - (d.x() - a.x()) * (p.y() - a.y())) / area;
        const double l2 =
            ((b.x() - a.x()) * (p.y() - a.y()) - (p.x() - a.x()) * (b.y() - a.y())) / area;
        const std::array<double, 3> l = {1.0 - l1 - l2, l1, l2};
        const double least = std::min({l[0], l[1], l[2]});
        if (least > inside) {
            inside = least;
            best = t;
            weights = l;
        }
    }
    return best >= 0 && inside > -1e-6;
}

/*!
 * \brief Owner 2026-12-09 ("Ride the water"): the bed under \p p through \p relief
 *        (bedHeight), interpolated across the display triangle there: the one under \p p, else
 *        the nearest of cell \p c, extended past it. False without one or where a corner has no
 *        bed; \p height is then left as it was.
 */
bool bedUnder(const SWMM2DResultsLayer &results, int c, const QPointF &p, const HeightField *relief,
              double &height)
{
    int t = -1;
    std::array<double, 3> weights{};
    if (!triangleOf(results, results.pickCellAt(p), p, t, weights))
        triangleOf(results, c, p, t, weights);
    if (t < 0)
        return false;
    const std::array<int, 3> &tri = results.triVertexIndices()[std::size_t(t)];
    const std::vector<double> &bed = results.vertexBedElevations();
    double sum = 0.0;
    for (int k = 0; k < 3; ++k) {
        const double z = bed[std::size_t(tri[std::size_t(k)])];
        if (!std::isfinite(z))
            return false;
        sum += weights[std::size_t(k)] * bedHeight(z, relief);
    }
    height = sum;
    return true;
}

} // namespace

std::shared_ptr<const MeshArrowsSnapshot> buildMeshArrows(const SWMM2DResultsLayer &results,
                                                          const MeshViewSampling &view,
                                                          const GeoFrame &frame,
                                                          const HeightField *relief)
{
    using OpenSWMM::Render::ResultVectorSublayer;
    if (!results.isVisible() || !(results.opacity() > 0.0) || !(view.pixelsPerUnit > 0.0))
        return nullptr;
    QList<const ResultVectorSublayer *> rows;
    for (OpenSWMM::Render::ISublayer *sub : results.sublayers())
        if (const auto *row = qobject_cast<const ResultVectorSublayer *>(sub);
            row && row->isVisible() && row->opacity() > 0.0 && row->vectorStyle()->arrows())
            rows.append(row);
    // C6d: the Flow Velocity row (2D's legacy arrows), while the layer has a velocity.
    const OpenSWMM::Render::VelocityVectorSublayer *glyphRow = results.velocityVectorSublayer();
    if (glyphRow && !(glyphRow->isVisible() && glyphRow->opacity() > 0.0 &&
                      glyphRow->vectorStyle() && results.hasVelocityData()))
        glyphRow = nullptr;
    if (rows.isEmpty() && !glyphRow)
        return nullptr;

    const double heightScale = relief ? relief->exaggeration() : 1.0;

    auto out = std::make_shared<MeshArrowsSnapshot>();
    out->revision = ++g_revision;
    const double span = anchorSpan(frame);
    std::map<std::array<long long, 3>, std::size_t> chunkOf;
    // The corners of an arrow, as 2D's (swmm2dresultsqsgrenderer.cpp) draws it: the shaft's
    // two triangles, then the head, its tip first.
    constexpr std::array<int, kMeshArrowCorners> kCorner = {0, 1, 2, 0, 2, 3, 4, 5, 6};
    std::vector<SceneArrows> batches;
    for (const ResultVectorSublayer *row : rows) {
        const OpenSWMM::Render::ResultVectorStyle *style = row->vectorStyle();
        batches.push_back(
            {results.resultVectorGeometry(row, view.footprint, view.pixelsPerUnit).arrows,
             0.5 * style->shaftWidthPx() / view.pixelsPerUnit,
             style->headSizePx() / view.pixelsPerUnit});
    }
    if (glyphRow)
        batches.push_back(flowVelocityGlyphs(results, *glyphRow, view));
    for (const SceneArrows &batch : batches) {
        const double shaftHalf = batch.shaftHalf;
        const double headScene = batch.headScene;
        for (const OpenSWMM::Render::ResultVectorArrow &arrow : batch.arrows) {
            const QPointF axis = arrow.tip - arrow.tail;
            const double length = std::hypot(axis.x(), axis.y());
            // The displayed water level of the cell under the arrow's middle.
            const int cell = results.pickCellAt((arrow.tail + arrow.tip) / 2.0);
            double level = 0.0;
            if (!(length > 0.0) || !cellWaterLevel(results, cell, relief, level))
                continue;
            const float depth = cellDepth(results, cell);
            const double lift =
                std::isfinite(depth) && depth > 0.0f ? double(depth) * heightScale : 0.0;
            const QPointF unit = axis / length;
            const QPointF normal(-unit.y(), unit.x());
            const double headLength = std::min(headScene, 0.6 * length);
            const QPointF base = arrow.tip - unit * headLength;
            const std::array<QPointF, 7> scene = {arrow.tail + normal * shaftHalf,
                                                  arrow.tail - normal * shaftHalf,
                                                  base - normal * shaftHalf,
                                                  base + normal * shaftHalf,
                                                  arrow.tip,
                                                  base + normal * (0.55 * headLength),
                                                  base - normal * (0.55 * headLength)};
            std::array<Vec3d, 7> world;
            bool placed = true;
            for (std::size_t i = 0; i < scene.size() && placed; ++i) {
                // Owner 2026-12-09 ("Ride the water"): each corner on the water at its level, the
                // bed under it plus the cell's depth, exaggerated alike, whatever the mesh's
                // placement; the cell's level where no bed is under it.
                double height = level;
                if (bedUnder(results, cell, scene[i], relief, height))
                    height += lift;
                placed = placeAt(scene[i], height, frame, world[i]);
            }
            if (!placed)
                continue;
            const std::array<long long, 3> key = {(long long)std::floor(world[4].x / span),
                                                  (long long)std::floor(world[4].y / span),
                                                  (long long)std::floor(world[4].z / span)};
            auto found = chunkOf.find(key);
            if (found == chunkOf.end()) {
                MeshArrowChunk chunk;
                chunk.anchor = Vec3d((double(key[0]) + 0.5) * span, (double(key[1]) + 0.5) * span,
                                     (double(key[2]) + 0.5) * span);
                out->chunks.push_back(std::move(chunk));
                found = chunkOf.emplace(key, out->chunks.size() - 1).first;
            }
            MeshArrowChunk &chunk = out->chunks[found->second];
            const quint32 color = packColor(arrow.color);
            for (int k : kCorner) {
                const Vec3d offset = world[std::size_t(k)] - chunk.anchor;
                MeshArrowVertex vertex;
                vertex.position[0] = float(offset.x);
                vertex.position[1] = float(offset.y);
                vertex.position[2] = float(offset.z);
                vertex.color = color;
                chunk.vertices.push_back(vertex);
            }
            ++out->count;
        }
    }
    return out;
}

std::shared_ptr<const MeshStreaksSnapshot>
buildMeshStreaks(const SWMM2DResultsLayer &results, const std::vector<MeshStreakInput> &inputs,
                 const MeshViewSampling &view, const GeoFrame &frame, const HeightField *relief,
                 const WaterLevelsSnapshot *water)
{
    using OpenSWMM::Render::FlowParticle;
    using OpenSWMM::Render::FlowParticleSample;
    // Owner 2026-12-09: a point lies on what is drawn under it, interpolated across the display
    // triangle there: the water surface where the water draws it (the triangle's three corners
    // wet and their depth at the point at least the water row's minimum), at its level: the bed
    // through the relief plus the depth, exaggerated alike, whatever the mesh's placement ("Ride
    // the water", as mesh_water.vert raises the water's base); else the mesh itself: the ground
    // under the point while the mesh lies on it (mesh drape), else the bed.
    const std::vector<std::array<int, 3>> &triangles = results.triVertexIndices();
    const std::vector<double> &bed = results.vertexBedElevations();
    const QVector<QPointF> &vertices = results.m_sceneVerts;
    const double heightScale = relief ? relief->exaggeration() : 1.0;
    const OpenSWMM::Render::WaterSurfaceSublayer *waterRow = results.waterSurfaceSublayer();
    const double minimumDepth =
        waterRow && waterRow->waterStyle() ? waterRow->waterStyle()->minimumDepth() : 0.0;
    std::unordered_map<int, double> bases; // each vertex's displayed height, as it is needed
    const auto baseOf = [&](int v) {
        auto [found, fresh] = bases.try_emplace(v, std::numeric_limits<double>::quiet_NaN());
        if (fresh && std::isfinite(bed[std::size_t(v)]))
            found->second = meshDisplayedHeight(vertices[v], bed[std::size_t(v)], frame, relief);
        return found->second;
    };
    const auto heightAt = [&](int cell, const QPointF &p, double &height) {
        int t = -1;
        std::array<double, 3> l{};
        if (!triangleOf(results, cell, p, t, l) &&
            !triangleOf(results, results.pickCellAt(p), p, t, l))
            return false;
        const std::array<int, 3> &tri = triangles[std::size_t(t)];
        double base = 0.0;
        double beds = 0.0;
        double depth = 0.0;
        bool wet = water != nullptr;
        for (int k = 0; k < 3; ++k) {
            const int v = tri[std::size_t(k)];
            base += l[std::size_t(k)] * baseOf(v);
            beds += l[std::size_t(k)] * bedHeight(bed[std::size_t(v)], relief);
            if (wet) {
                const std::size_t texel = 4 * std::size_t(v);
                wet = texel + 3 < water->texels.size() && water->texels[texel + 3] > 0.5f;
                if (wet)
                    depth += l[std::size_t(k)] * double(water->texels[texel]);
            }
        }
        if (wet && depth >= minimumDepth) {
            height = beds + depth * heightScale;
        } else {
            // Mesh drape (owner 2026-12-09): on the ground, the ground under the point itself.
            groundUnder(p, frame, relief, base);
            height = base;
        }
        return std::isfinite(height);
    };
    const auto smooth = [](double x) {
        x = std::clamp(x, 0.0, 1.0);
        return x * x * (3.0 - 2.0 * x);
    };

    auto out = std::make_shared<MeshStreaksSnapshot>();
    const double span = anchorSpan(frame);
    std::map<std::array<long long, 3>, std::size_t> chunkOf;
    std::vector<FlowParticleSample> points;
    std::vector<Vec3d> world;
    std::vector<bool> placed;
    for (const MeshStreakInput &input : inputs) {
        if (!input.frame || !input.style || !(input.opacity > 0.0))
            continue;
        const OpenSWMM::Render::FlowStreakStyle &style = *input.style;
        const OpenSWMM::Render::FlowParticleFrame &particles = *input.frame;
        const double clock = particles.previousClock +
                             (particles.clock - particles.previousClock) * input.interpolation;
        const double fade = style.lifetimeFadeSeconds();
        for (const FlowParticle &particle : particles.particles) {
            const auto &history = particle.history;
            if (history.size() < 2)
                continue;
            const double age =
                particle.previousAge + (particle.age - particle.previousAge) * input.interpolation;
            const double tail =
                std::min(style.trailDurationSeconds(),
                         particle.historyLimited ? std::max(1e-6, age - history.front().age)
                                                 : style.trailDurationSeconds());
            // The trail's points from its tail to its head, cut as 2D's paintStreakFrame_ cuts
            // them: the history over the last tail seconds, from a point between two samples.
            points.clear();
            for (std::size_t i = 1; i < history.size(); ++i) {
                const FlowParticleSample &a = history[i - 1];
                const FlowParticleSample &b = history[i];
                const double begin = std::max(a.age, age - tail);
                const double end = std::min(b.age, age);
                if (end <= begin || b.age <= a.age)
                    continue;
                const auto at = [&](double t) {
                    FlowParticleSample sample;
                    sample.position =
                        a.position + (b.position - a.position) * ((t - a.age) / (b.age - a.age));
                    sample.age = t;
                    sample.cell = b.cell;
                    sample.speed = b.speed;
                    return sample;
                };
                if (points.empty())
                    points.push_back(at(begin));
                points.push_back(at(end));
            }
            if (points.size() < 2)
                continue;
            // The opacity: the row's, the trail's on the screen, its birth, death and retirement.
            QRectF bounds(points.front().position, QSizeF());
            for (const FlowParticleSample &p : points)
                bounds |= QRectF(p.position, QSizeF());
            double opacity = input.opacity *
                             OpenSWMM::Render::flowParticleTrailVisibility(
                                 std::hypot(bounds.width(), bounds.height()) * view.pixelsPerUnit);
            const double birthFade = std::min(fade, particle.lifetime * 0.2);
            if (birthFade > 0.0)
                opacity *= smooth(age / birthFade) * smooth((particle.lifetime - age) / birthFade);
            if (particle.stoppedAt >= 0.0)
                opacity *= fade > 0.0 ? 1.0 - smooth((clock - particle.stoppedAt) / fade) : 0.0;
            if (!(opacity > 0.0))
                continue;
            const QColor color = style.colorForSpeed(points.back().speed);
            // A long trail thinned to kMaxStreakPieces pieces, its ends kept.
            if (points.size() > std::size_t(kMaxStreakPieces) + 1) {
                std::vector<FlowParticleSample> kept;
                kept.reserve(std::size_t(kMaxStreakPieces) + 1);
                for (int k = 0; k <= kMaxStreakPieces; ++k)
                    kept.push_back(points[std::size_t(std::llround(
                        double(k) * double(points.size() - 1) / double(kMaxStreakPieces)))]);
                points.swap(kept);
            }
            // Each point on what is drawn under it; one off the mesh breaks the trail.
            world.assign(points.size(), Vec3d());
            placed.assign(points.size(), false);
            std::optional<std::size_t> first;
            for (std::size_t i = 0; i < points.size(); ++i) {
                double height = 0.0;
                placed[i] = heightAt(points[i].cell, points[i].position, height) &&
                            placeAt(points[i].position, height, frame, world[i]);
                if (placed[i] && !first)
                    first = i;
            }
            if (!first)
                continue;
            // One chunk per trail, the anchor cell of its first point: its pieces stay together.
            const Vec3d &key0 = world[*first];
            const std::array<long long, 3> key = {(long long)std::floor(key0.x / span),
                                                  (long long)std::floor(key0.y / span),
                                                  (long long)std::floor(key0.z / span)};
            auto found = chunkOf.find(key);
            if (found == chunkOf.end()) {
                MeshStreakChunk chunk;
                chunk.anchor = Vec3d((double(key[0]) + 0.5) * span, (double(key[1]) + 0.5) * span,
                                     (double(key[2]) + 0.5) * span);
                out->chunks.push_back(std::move(chunk));
                found = chunkOf.emplace(key, out->chunks.size() - 1).first;
            }
            MeshStreakChunk &chunk = out->chunks[found->second];
            const auto end = [&](std::size_t i, float(&position)[3], quint32 &packed,
                                 float &width) {
                const double share = std::clamp(1.0 - (age - points[i].age) / tail, 0.0, 1.0);
                QColor c = color;
                c.setAlphaF(float(std::clamp(color.alphaF() * opacity * share, 0.0, 1.0)));
                const Vec3d offset = world[i] - chunk.anchor;
                position[0] = float(offset.x);
                position[1] = float(offset.y);
                position[2] = float(offset.z);
                packed = packColor(c);
                width = float(style.widthAtFraction(share));
            };
            int pieces = 0;
            for (std::size_t i = 1; i < points.size(); ++i) {
                if (!placed[i - 1] || !placed[i])
                    continue;
                MeshStreakPiece piece;
                end(i - 1, piece.a, piece.colorA, piece.widthA);
                end(i, piece.b, piece.colorB, piece.widthB);
                chunk.pieces.push_back(piece);
                ++pieces;
            }
            out->pieces += pieces;
            out->trails += pieces > 0 ? 1 : 0;
        }
    }
    if (out->pieces == 0)
        return nullptr;
    out->revision = ++g_revision;
    return out;
}

} // namespace openswmmvis::scene
