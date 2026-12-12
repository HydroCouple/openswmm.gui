/**
 * @file      meshlocator.cpp
 * @brief     Scalability S2: builds the per-pixel cell locator's tables.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/meshlocator.h"

#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/heightfield.h"
#include "scene/meshsnapshot.h"
#include "scene/scenemath.h"
#include "scene/tilepyramid.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <unordered_map>

namespace openswmmvis::scene
{

namespace
{

std::atomic<quint64> g_revision{0};

/// The slab the leaf's box reaches above and below its vertices (MeshPass::kDecalMarginMeters
/// and half the longest edge, as the M5 prism), meters before the exaggeration.
constexpr double kSlabMeters = 5.0;
/// The barycentric tolerance a point may lie outside a triangle by and still be its (shared
/// edges: the first triangle keeps the point).
constexpr double kInsideEps = 1.0e-5;

/*! \brief Mercator y of a latitude in degrees (the height tiles' rows). */
double mercatorY(double latDeg)
{
    return std::asinh(std::tan(latDeg * kDegree));
}

/*! \brief Interleaves the low 16 bits of \p x and \p y: the Morton key. */
quint32 mortonKey(quint32 x, quint32 y)
{
    const auto spread = [](quint32 v) {
        v &= 0xffffu;
        v = (v | (v << 8)) & 0x00ff00ffu;
        v = (v | (v << 4)) & 0x0f0f0f0fu;
        v = (v | (v << 2)) & 0x33333333u;
        v = (v | (v << 1)) & 0x55555555u;
        return v;
    };
    return spread(x) | (spread(y) << 1);
}

/*! \brief The inverse of a column-major 3 x 3 matrix, row-major; false when singular. */
bool invert3(const std::array<double, 9> &m, std::array<double, 9> &inverse)
{
    // m(r, c) = m[c * 3 + r].
    const double a = m[0], d = m[1], g = m[2];
    const double b = m[3], e = m[4], h = m[5];
    const double c = m[6], f = m[7], i = m[8];
    const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (!std::isfinite(det) || std::abs(det) < 1e-300)
        return false;
    const double s = 1.0 / det;
    inverse = {(e * i - f * h) * s, (c * h - b * i) * s, (b * f - c * e) * s,
               (f * g - d * i) * s, (a * i - c * g) * s, (c * d - a * f) * s,
               (d * h - e * g) * s, (b * g - a * h) * s, (a * e - b * d) * s};
    return true;
}

struct Box {
    double minX = std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    double maxY = -std::numeric_limits<double>::infinity();
    void add(double x, double y)
    {
        minX = std::min(minX, x);
        minY = std::min(minY, y);
        maxX = std::max(maxX, x);
        maxY = std::max(maxY, y);
    }
    void add(const Box &o)
    {
        add(o.minX, o.minY);
        add(o.maxX, o.maxY);
    }
    [[nodiscard]] double width() const { return maxX - minX; }
    [[nodiscard]] double height() const { return maxY - minY; }
};

/*! \brief Barycentric coordinates of (x, y) in triangle a, b, c; false when degenerate. */
bool barycentric(double x, double y, const float *a, const float *b, const float *c, double &l0,
                 double &l1, double &l2)
{
    const double e1x = double(b[0]) - a[0], e1y = double(b[1]) - a[1];
    const double e2x = double(c[0]) - a[0], e2y = double(c[1]) - a[1];
    const double qx = x - a[0], qy = y - a[1];
    const double det = e1x * e2y - e1y * e2x;
    if (std::abs(det) < 1e-300)
        return false;
    l1 = (qx * e2y - qy * e2x) / det;
    l2 = (e1x * qy - e1y * qx) / det;
    l0 = 1.0 - l1 - l2;
    return true;
}

} // namespace

std::size_t MeshLocatorSnapshot::gpuBytes() const
{
    return leafVertexXY.size() * sizeof(float) + triangleWords.size() * sizeof(quint32) +
           leafTables.size() * sizeof(quint32) + bins.size() * sizeof(quint32) +
           candidates.size() * sizeof(quint16) + leaves.size() * std::size_t(kTexelsPerLeaf) * 16;
}

std::shared_ptr<const MeshLocatorSnapshot>
buildMeshLocator(const MeshTopology &topology, const GeoFrame &frame, const HeightField *relief)
{
    const QVector<QPointF> &scene = topology.scene;
    const std::vector<std::array<int, 3>> &fan = topology.triangles;
    const std::vector<int> &triCell = topology.triangleCell;
    const std::vector<int> &cellTri0 = topology.cellTriangle0;
    const std::vector<double> &bed = topology.bed;
    const int vertexCount = scene.size();
    if (vertexCount == 0 || fan.empty() || bed.size() != std::size_t(vertexCount) ||
        triCell.size() != fan.size() || cellTri0.size() != std::size_t(topology.cellCount) + 1)
        return nullptr;

    auto out = std::make_shared<MeshLocatorSnapshot>();
    out->revision = ++g_revision;
    out->geomRevision = topology.geomRevision;
    out->cellCount = topology.cellCount;
    out->triangles = fan.size();

    // The vertices about the mesh's center, their bed heights as the relief displays them
    // (never the terrain's: a tile landing must leave the tables alone; buildMeshLocatorBands
    // brings the ground's heights to the leaves).
    Box all;
    for (const QPointF &p : scene)
        if (std::isfinite(p.x()) && std::isfinite(p.y()))
            all.add(p.x(), p.y());
    if (!(all.width() >= 0.0))
        return nullptr;
    out->originX = 0.5 * (all.minX + all.maxX);
    out->originY = 0.5 * (all.minY + all.maxY);
    // The vertices about the origin, as the leaves' entries carry them (Slice D: the GPU reads
    // each leaf's own copies, leafVertexXY, never this table).
    std::vector<float> xy(std::size_t(vertexCount) * 2, 0.0f);
    std::vector<double> height(std::size_t(vertexCount), std::numeric_limits<double>::quiet_NaN());
    for (int v = 0; v < vertexCount; ++v) {
        xy[std::size_t(v) * 2] = float(scene[v].x() - out->originX);
        xy[std::size_t(v) * 2 + 1] = float(scene[v].y() - out->originY);
        if (std::isfinite(bed[std::size_t(v)]))
            height[std::size_t(v)] =
                relief ? relief->relief(bed[std::size_t(v)]) : bed[std::size_t(v)];
    }

    // The triangles' words: vertices, cell and the quad diagonal's mask (buildMeshSnapshot's).
    std::vector<char> ok(fan.size(), 0);
    for (std::size_t t = 0; t < fan.size(); ++t) {
        const int cell = triCell[t];
        ok[t] = cell >= 0 && quint32(cell) <= MeshLocatorSnapshot::kMaxCells &&
                std::all_of(fan[t].begin(), fan[t].end(), [&](int v) {
                    return v >= 0 && v < vertexCount && std::isfinite(height[std::size_t(v)]);
                });
    }
    const auto edgeKey = [](int a, int b) {
        return (quint64(quint32(std::min(a, b))) << 32) | quint32(std::max(a, b));
    };
    std::vector<quint8> diagonalMask(fan.size(), 0);
    for (int c = 0; c < topology.cellCount; ++c) {
        const int first = cellTri0[std::size_t(c)];
        if (cellTri0[std::size_t(c) + 1] - first != 2)
            continue;
        const std::size_t t0 = std::size_t(first);
        const std::size_t t1 = t0 + 1;
        if (!ok[t0] || !ok[t1])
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
    // The edges by their vertex pair, at the wireframe's index (meshsnapshot.cpp's EdgeTable: the
    // per-edge strokes and the selected edges read by it).
    std::unordered_map<quint64, quint32> edgeIndex;
    edgeIndex.reserve(topology.edges.size());
    for (const std::array<int, 2> &edge : topology.edges)
        if (edge[0] != edge[1])
            edgeIndex.try_emplace(edgeKey(edge[0], edge[1]), quint32(edgeIndex.size()));
    const auto edgeAt = [&](int a, int b) {
        const auto it = edgeIndex.find(edgeKey(a, b));
        return it == edgeIndex.end() ? kNoMeshEdge : it->second;
    };
    // Slice D: the records are written leaf by leaf below, in leaf order, by leaf-local ids.

    // The valid triangles along the Morton curve of their centroids.
    std::vector<quint32> order;
    order.reserve(fan.size());
    for (std::size_t t = 0; t < fan.size(); ++t)
        if (ok[t])
            order.push_back(quint32(t));
    if (order.empty())
        return nullptr;
    const auto centroid = [&](quint32 t, double &x, double &y) {
        x = y = 0.0;
        for (int v : fan[t]) {
            x += xy[std::size_t(v) * 2];
            y += xy[std::size_t(v) * 2 + 1];
        }
        x /= 3.0;
        y /= 3.0;
    };
    const double spanX = std::max(all.width(), 1e-9);
    const double spanY = std::max(all.height(), 1e-9);
    std::vector<quint32> keys(fan.size(), 0);
    for (quint32 t : order) {
        double x = 0.0;
        double y = 0.0;
        centroid(t, x, y);
        const double u = std::clamp((x + 0.5 * spanX) / spanX, 0.0, 1.0);
        const double v = std::clamp((y + 0.5 * spanY) / spanY, 0.0, 1.0);
        keys[t] = mortonKey(quint32(u * 65535.0), quint32(v * 65535.0));
    }
    std::stable_sort(order.begin(), order.end(),
                     [&](quint32 a, quint32 b) { return keys[a] < keys[b]; });

    // Leaves: runs of the order, at most kLeafTriangles, their boxes at most kLeafExtent wide.
    const auto triangleBox = [&](quint32 t) {
        Box box;
        for (int v : fan[t])
            box.add(xy[std::size_t(v) * 2], xy[std::size_t(v) * 2 + 1]);
        return box;
    };
    struct LeafRun {
        quint32 first = 0;
        quint32 count = 0;
        Box box;
    };
    std::vector<LeafRun> runs;
    {
        LeafRun run;
        for (std::size_t i = 0; i < order.size(); ++i) {
            const Box box = triangleBox(order[i]);
            Box grown = run.box;
            grown.add(box);
            const bool fits = run.count > 0 &&
                              run.count < quint32(MeshLocatorSnapshot::kLeafTriangles) &&
                              grown.width() <= MeshLocatorSnapshot::kLeafExtent &&
                              grown.height() <= MeshLocatorSnapshot::kLeafExtent;
            if (run.count == 0) {
                run.first = quint32(i);
                run.count = 1;
                run.box = box;
            } else if (fits) {
                ++run.count;
                run.box = grown;
            } else {
                runs.push_back(run);
                run.first = quint32(i);
                run.count = 1;
                run.box = box;
            }
        }
        if (run.count > 0)
            runs.push_back(run);
    }

    // The leaves' frames, bins and candidates.
    const double exaggeration = relief ? std::max(relief->exaggeration(), 1.0) : 1.0;
    const int G = MeshLocatorSnapshot::kGrid;
    out->leaves.reserve(runs.size());
    out->bins.reserve(runs.size() * std::size_t(G * G) * 2);
    out->candidates.reserve(order.size() * 2);
    std::vector<std::vector<quint16>> binLists(std::size_t(G * G));
    // Slice D: each leaf's own vertex entries and edge table, by 16-bit local ids (a leaf of
    // kLeafTriangles triangles has at most three times as many of either).
    static_assert(3 * MeshLocatorSnapshot::kLeafTriangles <=
                  int(MeshLocatorSnapshot::kMaxLeafEntries));
    constexpr quint32 kUnmapped = MeshLocatorSnapshot::kNoTriangle;
    std::vector<quint32> localVertex(std::size_t(vertexCount), kUnmapped);
    std::vector<quint32> localEdge(edgeIndex.size(), kUnmapped);
    std::vector<int> touchedVertices;
    std::vector<quint32> touchedEdges;
    std::vector<quint32> recordTopology; // the topology's triangle of each record
    std::vector<quint32> leafEdges;      // the leaves' edge tables, one after another
    std::vector<quint32> vertexIds;      // S3: the leaves' vertex entries' topology vertex ids
    recordTopology.reserve(order.size());
    out->triangleWords.reserve(order.size() * std::size_t(MeshLocatorSnapshot::kWordsPerTriangle));
    Vec3d anchorSum;
    for (const LeafRun &run : runs) {
        MeshLocatorLeaf leaf;
        leaf.triangleCount = run.count;
        leaf.centerX = 0.5 * (run.box.minX + run.box.maxX);
        leaf.centerY = 0.5 * (run.box.minY + run.box.maxY);
        leaf.halfX = std::max(0.5 * run.box.width(), 1e-3);
        leaf.halfY = std::max(0.5 * run.box.height(), 1e-3);
        double minH = std::numeric_limits<double>::infinity();
        double maxH = -std::numeric_limits<double>::infinity();
        double longest = 0.0;
        for (quint32 i = run.first; i < run.first + run.count; ++i) {
            const quint32 t = order[i];
            for (int k = 0; k < 3; ++k) {
                const int a = fan[t][std::size_t(k)];
                const int b = fan[t][std::size_t((k + 1) % 3)];
                minH = std::min(minH, height[std::size_t(a)]);
                maxH = std::max(maxH, height[std::size_t(a)]);
                longest = std::max(
                    longest,
                    std::hypot(double(xy[std::size_t(b) * 2]) - xy[std::size_t(a) * 2],
                               double(xy[std::size_t(b) * 2 + 1]) - xy[std::size_t(a) * 2 + 1]));
            }
        }
        const double slab = std::max(kSlabMeters, 0.5 * longest) * exaggeration;
        leaf.slab = slab;
        leaf.midHeight = 0.5 * (minH + maxH);
        leaf.minHeight = minH - slab - leaf.midHeight;
        leaf.maxHeight = maxH + slab - leaf.midHeight;
        // The frame: world at the center, its change per scene x, per scene y and per meter of
        // height (central differences of half a unit).
        const double cx = leaf.centerX + out->originX;
        const double cy = leaf.centerY + out->originY;
        Vec3d xPlus, xMinus, yPlus, yMinus, hPlus, hMinus;
        if (!frame.canvasToWorld(cx, -cy, leaf.midHeight, leaf.anchor) ||
            !frame.canvasToWorld(cx + 0.5, -cy, leaf.midHeight, xPlus) ||
            !frame.canvasToWorld(cx - 0.5, -cy, leaf.midHeight, xMinus) ||
            !frame.canvasToWorld(cx, -(cy + 0.5), leaf.midHeight, yPlus) ||
            !frame.canvasToWorld(cx, -(cy - 0.5), leaf.midHeight, yMinus) ||
            !frame.canvasToWorld(cx, -cy, leaf.midHeight + 0.5, hPlus) ||
            !frame.canvasToWorld(cx, -cy, leaf.midHeight - 0.5, hMinus))
            continue;
        const Vec3d dx = xPlus - xMinus;
        const Vec3d dy = yPlus - yMinus;
        const Vec3d dh = hPlus - hMinus;
        leaf.toWorld = {dx.x, dx.y, dx.z, dy.x, dy.y, dy.z, dh.x, dh.y, dh.z};
        if (!invert3(leaf.toWorld, leaf.fromWorld))
            continue;
        anchorSum = anchorSum + leaf.anchor;
        // The box's geographic bounds, for the bands: its corners (a box this small bows by
        // far less than a tile's texel between them).
        if (frame.isGlobe()) {
            leaf.lonMin = leaf.latMin = std::numeric_limits<double>::infinity();
            leaf.lonMax = leaf.latMax = -std::numeric_limits<double>::infinity();
            for (int c = 0; c < 4; ++c) {
                double lon = 0.0;
                double lat = 0.0;
                if (!frame.canvasToGeodetic(cx + ((c & 1) ? leaf.halfX : -leaf.halfX),
                                            -(cy + ((c & 2) ? leaf.halfY : -leaf.halfY)), lon, lat))
                    continue;
                leaf.lonMin = std::min(leaf.lonMin, lon);
                leaf.lonMax = std::max(leaf.lonMax, lon);
                leaf.latMin = std::min(leaf.latMin, lat);
                leaf.latMax = std::max(leaf.latMax, lat);
            }
        }
        // The bins: each triangle in every bin its box touches.
        for (auto &list : binLists)
            list.clear();
        const double stepX = 2.0 * leaf.halfX / G;
        const double stepY = 2.0 * leaf.halfY / G;
        for (quint32 i = run.first; i < run.first + run.count; ++i) {
            const quint32 t = order[i];
            const Box box = triangleBox(t);
            const int x0 = std::clamp(int((box.minX - run.box.minX) / stepX), 0, G - 1);
            const int x1 = std::clamp(int((box.maxX - run.box.minX) / stepX), 0, G - 1);
            const int y0 = std::clamp(int((box.minY - run.box.minY) / stepY), 0, G - 1);
            const int y1 = std::clamp(int((box.maxY - run.box.minY) / stepY), 0, G - 1);
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    binLists[std::size_t(y * G + x)].push_back(quint16(i - run.first));
        }
        leaf.firstBin = quint32(out->bins.size() / 2);
        for (const auto &list : binLists) {
            out->bins.push_back(quint32(out->candidates.size()));
            out->bins.push_back(quint32(list.size()));
            out->candidates.insert(out->candidates.end(), list.cbegin(), list.cend());
        }
        // Slice D: the leaf's records in the run's order (a candidate is its index in the run),
        // its vertex entries and its edge table, the ids local to the leaf.
        leaf.firstTriangle = quint32(recordTopology.size());
        leaf.firstVertex = quint32(out->leafVertexXY.size() / 2);
        leaf.firstEdge = quint32(leafEdges.size());     // made absolute once the records are known
        leaf.firstVertexId = quint32(vertexIds.size()); // S3: likewise, after the edge tables
        for (quint32 i = run.first; i < run.first + run.count; ++i) {
            const quint32 t = order[i];
            std::array<quint32, 3> lv{};
            std::array<quint32, 3> le{};
            for (std::size_t k = 0; k < 3; ++k) {
                const int v = fan[t][k];
                if (localVertex[std::size_t(v)] == kUnmapped) {
                    localVertex[std::size_t(v)] = leaf.vertexCount++;
                    touchedVertices.push_back(v);
                    out->leafVertexXY.push_back(xy[std::size_t(v) * 2]);
                    out->leafVertexXY.push_back(xy[std::size_t(v) * 2 + 1]);
                    vertexIds.push_back(quint32(v));
                }
                lv[k] = localVertex[std::size_t(v)];
                const quint32 e = edgeAt(fan[t][(k + 1) % 3], fan[t][(k + 2) % 3]);
                if (e == kNoMeshEdge) {
                    le[k] = MeshLocatorSnapshot::kNoLocalEdge;
                    continue;
                }
                if (localEdge[e] == kUnmapped) {
                    localEdge[e] = leaf.edgeCount++;
                    touchedEdges.push_back(e);
                    leafEdges.push_back(e);
                }
                le[k] = localEdge[e];
            }
            out->triangleWords.push_back(lv[0] | (lv[1] << 16));
            out->triangleWords.push_back(lv[2] | (le[0] << 16));
            out->triangleWords.push_back(le[1] | (le[2] << 16));
            out->triangleWords.push_back(quint32(triCell[t]) | (quint32(diagonalMask[t]) << 24));
            recordTopology.push_back(t);
        }
        for (int v : touchedVertices)
            localVertex[std::size_t(v)] = kUnmapped;
        for (quint32 e : touchedEdges)
            localEdge[e] = kUnmapped;
        touchedVertices.clear();
        touchedEdges.clear();
        out->leaves.push_back(leaf);
    }
    if (out->leaves.empty())
        return nullptr;
    // Slice D: the tables' tail: the records' topology triangles, then the edge tables (the
    // leaves' firstEdge made absolute); the pair textures' padding.
    const std::size_t records = recordTopology.size();
    out->leafTables = std::move(recordTopology);
    out->leafTables.insert(out->leafTables.end(), leafEdges.cbegin(), leafEdges.cend());
    out->leafTables.insert(out->leafTables.end(), vertexIds.cbegin(), vertexIds.cend()); // S3
    for (MeshLocatorLeaf &leaf : out->leaves) {
        leaf.firstEdge += quint32(records);
        leaf.firstVertexId += quint32(records + leafEdges.size());
    }
    if ((out->leafVertexXY.size() / 2) % 2 == 1) {
        out->leafVertexXY.push_back(0.0f);
        out->leafVertexXY.push_back(0.0f);
    }
    if (out->candidates.size() % 2 == 1)
        out->candidates.push_back(0);
    out->anchor = anchorSum * (1.0 / double(out->leaves.size()));

    // CPU: the leaf grid over the mesh's box (about one leaf per cell).
    const int gridSize = std::clamp(int(std::sqrt(double(out->leaves.size()))) + 1, 1, 4096);
    out->leafGridSize = gridSize;
    out->leafGridMinX = all.minX - out->originX;
    out->leafGridMinY = all.minY - out->originY;
    out->leafGridStepX = std::max(spanX / gridSize, 1e-9);
    out->leafGridStepY = std::max(spanY / gridSize, 1e-9);
    std::vector<std::vector<quint32>> cells(std::size_t(gridSize) * std::size_t(gridSize));
    for (std::size_t l = 0; l < out->leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = out->leaves[l];
        const int x0 =
            std::clamp(int((leaf.centerX - leaf.halfX - out->leafGridMinX) / out->leafGridStepX), 0,
                       gridSize - 1);
        const int x1 =
            std::clamp(int((leaf.centerX + leaf.halfX - out->leafGridMinX) / out->leafGridStepX), 0,
                       gridSize - 1);
        const int y0 =
            std::clamp(int((leaf.centerY - leaf.halfY - out->leafGridMinY) / out->leafGridStepY), 0,
                       gridSize - 1);
        const int y1 =
            std::clamp(int((leaf.centerY + leaf.halfY - out->leafGridMinY) / out->leafGridStepY), 0,
                       gridSize - 1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                cells[std::size_t(y) * std::size_t(gridSize) + std::size_t(x)].push_back(
                    quint32(l));
    }
    out->leafGridBins.reserve(cells.size() * 2);
    for (const auto &list : cells) {
        out->leafGridBins.push_back(quint32(out->leafGridLeaves.size()));
        out->leafGridBins.push_back(quint32(list.size()));
        out->leafGridLeaves.insert(out->leafGridLeaves.end(), list.cbegin(), list.cend());
    }
    return out;
}

std::shared_ptr<const MeshLocatorBands> buildMeshLocatorBands(const MeshLocatorSnapshot &locator,
                                                              const HeightField &relief)
{
    auto out = std::make_shared<MeshLocatorBands>();
    out->revision = ++g_revision;
    out->locatorRevision = locator.revision;
    out->minMax.resize(locator.leaves.size() * 2);
    // The ground under a mesh on it: the terrain, its own bed, or the plane at the base.
    const HeightField::SurfaceKind kind =
        relief.meshOnGround() ? relief.kind() : HeightField::SurfaceKind::Mesh;
    const double base = relief.baseHeight();
    const double exaggeration = relief.exaggeration();
    HeightTileProvider *provider =
        kind == HeightField::SurfaceKind::Terrain ? relief.provider() : nullptr;
    out->terrainRevision = provider ? provider->revision() : 0;
    const int zoom = provider ? std::min(provider->maxDataZoom(), TilePyramid::kMaxZoom) : 0;
    // The deepest cached tile over a tile's area, as HeightField::groundAt walks up to it;
    // remembered across the leaves (their walks share the parents).
    struct Found {
        std::shared_ptr<const HeightTile> tile;
        TileId id;
    };
    std::unordered_map<quint64, Found> found;
    const auto key = [](const TileId &id) {
        return (quint64(quint32(id.z)) << 58) | (quint64(quint32(id.x)) << 29) |
               quint64(quint32(id.y));
    };
    const std::function<Found(const TileId &)> resolve = [&](const TileId &id) -> Found {
        const auto it = found.find(key(id));
        if (it != found.end())
            return it->second;
        Found f{provider->heightTile(id, false), id};
        if (!f.tile && id.z > 0)
            f = resolve(TilePyramid::parent(id));
        found.emplace(key(id), f);
        return f;
    };
    // A texel as the tile is displayed: feathered to the base, exaggerated about it; one
    // without data (height and weight 0) lies at the base, as heightAt reads it.
    const auto displayed = [&](const HeightTile &tile, int i, int j) {
        return base + double(tile.weight(i, j)) * (double(tile.height(i, j)) - base) * exaggeration;
    };
    std::vector<quint64> read;
    for (std::size_t l = 0; l < locator.leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = locator.leaves[l];
        double lo = leaf.midHeight + leaf.minHeight + leaf.slab; // the bed's range
        double hi = leaf.midHeight + leaf.maxHeight - leaf.slab;
        if (kind == HeightField::SurfaceKind::Reference) {
            lo = hi = base;
        } else if (provider) {
            lo = std::numeric_limits<double>::infinity();
            hi = -std::numeric_limits<double>::infinity();
            bool anyBase = !(leaf.lonMin <= leaf.lonMax && leaf.latMin <= leaf.latMax);
            read.clear();
            if (!anyBase) {
                const TileId first = TilePyramid::tileAt(leaf.lonMin, leaf.latMax, zoom);
                const TileId last = TilePyramid::tileAt(leaf.lonMax, leaf.latMin, zoom);
                for (int y = first.y; y <= last.y; ++y)
                    for (int x = first.x; x <= last.x; ++x) {
                        const Found f = resolve(TileId{zoom, x, y});
                        if (!f.tile || !f.tile->anyValid) {
                            anyBase = true; // heightAt gives the base there
                            continue;
                        }
                        if (std::find(read.begin(), read.end(), key(f.id)) != read.end())
                            continue; // an ancestor already read for this leaf
                        read.push_back(key(f.id));
                        // The texels over the leaf's box, one more each way: the displayed
                        // ground between texels never leaves their heights.
                        const HeightTile &tile = *f.tile;
                        const TileBounds b = TilePyramid::bounds(f.id);
                        const double yNorth = mercatorY(b.north);
                        const double ySouth = mercatorY(b.south);
                        constexpr int n = HeightTile::kSize - 1;
                        const auto column = [&](double lon) {
                            return (lon - b.west) / (b.east - b.west) * n;
                        };
                        const auto row = [&](double lat) {
                            return (yNorth - mercatorY(lat)) / (yNorth - ySouth) * n;
                        };
                        const int i0 = std::clamp(int(std::floor(column(leaf.lonMin))) - 1, 0, n);
                        const int i1 = std::clamp(int(std::ceil(column(leaf.lonMax))) + 1, 0, n);
                        const int j0 = std::clamp(int(std::floor(row(leaf.latMax))) - 1, 0, n);
                        const int j1 = std::clamp(int(std::ceil(row(leaf.latMin))) + 1, 0, n);
                        for (int j = j0; j <= j1; ++j)
                            for (int i = i0; i <= i1; ++i) {
                                const double h = displayed(tile, i, j);
                                lo = std::min(lo, h);
                                hi = std::max(hi, h);
                            }
                    }
            }
            if (anyBase || !(lo <= hi)) {
                lo = std::min(lo, base);
                hi = std::max(hi, base);
            }
        }
        out->minMax[2 * l] = float(lo - leaf.slab - leaf.midHeight);
        out->minMax[2 * l + 1] = float(hi + leaf.slab - leaf.midHeight);
    }
    return out;
}

int locateMeshCell(const MeshLocatorSnapshot &locator, double sceneX, double sceneY,
                   quint32 *triangle)
{
    if (triangle)
        *triangle = MeshLocatorSnapshot::kNoTriangle;
    if (locator.leafGridSize <= 0)
        return -1;
    const double x = sceneX - locator.originX;
    const double y = sceneY - locator.originY;
    const int gx = int(std::floor((x - locator.leafGridMinX) / locator.leafGridStepX));
    const int gy = int(std::floor((y - locator.leafGridMinY) / locator.leafGridStepY));
    if (gx < 0 || gy < 0 || gx >= locator.leafGridSize || gy >= locator.leafGridSize)
        return -1;
    const std::size_t cell = std::size_t(gy) * std::size_t(locator.leafGridSize) + std::size_t(gx);
    const quint32 leafOffset = locator.leafGridBins[cell * 2];
    const quint32 leafCount = locator.leafGridBins[cell * 2 + 1];
    const int G = MeshLocatorSnapshot::kGrid;
    for (quint32 i = 0; i < leafCount; ++i) {
        const MeshLocatorLeaf &leaf = locator.leaves[locator.leafGridLeaves[leafOffset + i]];
        const double lx = x - leaf.centerX;
        const double ly = y - leaf.centerY;
        if (std::abs(lx) > leaf.halfX || std::abs(ly) > leaf.halfY)
            continue;
        // The shader's bin from the leaf's box, then its candidates in order.
        const int bx = std::clamp(int((lx + leaf.halfX) / (2.0 * leaf.halfX) * G), 0, G - 1);
        const int by = std::clamp(int((ly + leaf.halfY) / (2.0 * leaf.halfY) * G), 0, G - 1);
        const std::size_t bin = std::size_t(leaf.firstBin) + std::size_t(by * G + bx);
        const quint32 offset = locator.bins[bin * 2];
        const quint32 count = locator.bins[bin * 2 + 1];
        // Slice D: the record is the leaf's, its vertices the leaf's own entries.
        const float *entries = locator.leafVertexXY.data() + 2 * std::size_t(leaf.firstVertex);
        for (quint32 c = 0; c < count; ++c) {
            const std::size_t record =
                std::size_t(leaf.firstTriangle) + locator.candidates[offset + c];
            const quint32 *w = locator.triangleWords.data() +
                               std::size_t(MeshLocatorSnapshot::kWordsPerTriangle) * record;
            double l0 = 0.0, l1 = 0.0, l2 = 0.0;
            if (!barycentric(x, y, entries + 2 * std::size_t(w[0] & 0xffffu),
                             entries + 2 * std::size_t(w[0] >> 16),
                             entries + 2 * std::size_t(w[1] & 0xffffu), l0, l1, l2))
                continue;
            if (l0 >= -kInsideEps && l1 >= -kInsideEps && l2 >= -kInsideEps) {
                if (triangle)
                    *triangle = locator.leafTables[record];
                return int(w[3] & MeshLocatorSnapshot::kMaxCells);
            }
        }
    }
    return -1;
}

} // namespace openswmmvis::scene
