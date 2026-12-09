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
#include "render/qsg2dlodpolicy.h"
#include "render/qsgpremultiply.h"
#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/flowstreaksublayer.h"
#include "render/sublayers/meshedgesublayer.h"
#include "render/sublayers/meshfillsublayer.h"
#include "render/sublayers/meshnodesublayer.h"
#include "render/sublayers/resultscalarsublayer.h"
#include "render/sublayers/resultvectorsublayer.h"
#include "render/sublayers/scalarfillsublayer.h"
#include "render/sublayers/watersurfacesublayer.h"
#include "scene/geoframe.h"
#include "scene/heightfield.h"

#include <QColor>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <unordered_map>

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

/*!
 * \brief Places a vertex of bed \p z where meshDisplayedHeight() puts it: on the terrain when
 *        there is one; false when it cannot be placed or its bed is not finite.
 */
bool placeAtBed(const QPointF &scene, double z, const GeoFrame &frame, const HeightField *relief,
                Vec3d &world)
{
    return std::isfinite(z) &&
           placeAt(scene, meshDisplayedHeight(scene, z, frame, relief), frame, world);
}

/*! \brief Appends one triangle of \p cell to \p chunk, its corners \p a, \p b, \p c. */
void appendTriangle(MeshChunk &chunk, const Vec3d &a, const Vec3d &b, const Vec3d &c, quint32 cell,
                    quint32 diagonalMask)
{
    quint32 k = 0;
    for (const Vec3d *p : {&a, &b, &c}) {
        const Vec3d offset = *p - chunk.anchor;
        MeshVertex vertex;
        vertex.position[0] = float(offset.x);
        vertex.position[1] = float(offset.y);
        vertex.position[2] = float(offset.z);
        vertex.packed = packMeshVertex(cell, k++, diagonalMask);
        chunk.vertices.push_back(vertex);
    }
}

/*!
 * \brief The snapshot of a 2D mesh given as its display fan (P5.5: shared by the results layer
 *        and the mesh layer).
 * \param scene The vertices in the canvas CRS, y down.
 * \param bed Each vertex's bed, meters.
 * \param fan The display triangles, three vertex indices each.
 * \param triCell Each display triangle's cell.
 * \param cellTri0 Each cell's first display triangle, cellCount + 1 offsets.
 */
std::shared_ptr<const MeshSnapshot>
buildFromFan(const QVector<QPointF> &scene, const std::vector<double> &bed,
             const std::vector<std::array<int, 3>> &fan, const std::vector<int> &triCell,
             const std::vector<int> &cellTri0, int cellCount, quint64 geomRevision,
             const GeoFrame &frame, const HeightField *relief)
{
    const int vertexCount = scene.size();
    if (vertexCount == 0 || fan.empty() || bed.size() != std::size_t(vertexCount) ||
        triCell.size() != fan.size() || cellTri0.size() != std::size_t(cellCount) + 1)
        return nullptr;

    // Every vertex placed once, at its bed (exaggerated as the terrain is).
    std::vector<Vec3d> world(static_cast<std::size_t>(vertexCount));
    std::vector<char> vertexOk(std::size_t(vertexCount), 0);
    double heightSum = 0.0;
    int placed = 0;
    for (int v = 0; v < vertexCount; ++v) {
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
    out->revision = ++g_revision;
    out->geomRevision = geomRevision;
    out->meanHeight = placed > 0 ? heightSum / placed : 0.0;

    // Triangles filed by the anchor cell of their first vertex; a full chunk is followed by
    // another with the same anchor.
    const double span = anchorSpan(frame);
    std::map<std::array<long long, 3>, std::size_t> openChunk;
    for (std::size_t t = 0; t < fan.size(); ++t) {
        if (!triangleOk[t])
            continue;
        const auto &tri = fan[t];
        MeshChunk &chunk = chunkFor(out->chunks, openChunk, world[std::size_t(tri[0])], span);
        appendTriangle(chunk, world[std::size_t(tri[0])], world[std::size_t(tri[1])],
                       world[std::size_t(tri[2])], quint32(triCell[t]), diagonalMask[t]);
    }

    // P5.3 (R1): the boundary, and the skirt from it to the base height. A skirt wall carries the
    // cell its edge belongs to and masks every edge, so it shows the cell's color without lines.
    const double base = relief ? relief->baseHeight() : 0.0;
    std::map<std::array<long long, 3>, std::size_t> openSkirtChunk;
    for (const BoundaryLoop &loop : boundaryLoopsOf(fan, triangleOk)) {
        std::vector<Vec3d> points;
        std::vector<QPointF> canvas;
        points.reserve(loop.vertices.size());
        canvas.reserve(loop.vertices.size());
        for (int v : loop.vertices) {
            points.push_back(world[std::size_t(v)]);
            canvas.emplace_back(scene[v].x(), -scene[v].y());
        }
        for (std::size_t i = 0; i < loop.triangles.size(); ++i) {
            const int a = loop.vertices[i];
            const int b = loop.vertices[(i + 1) % loop.vertices.size()];
            Vec3d baseA;
            Vec3d baseB;
            if (!frame.canvasToWorld(scene[a].x(), -scene[a].y(), base, baseA) ||
                !frame.canvasToWorld(scene[b].x(), -scene[b].y(), base, baseB))
                continue;
            const Vec3d &topA = world[std::size_t(a)];
            const Vec3d &topB = world[std::size_t(b)];
            const auto cell = quint32(triCell[std::size_t(loop.triangles[i])]);
            MeshChunk &chunk = chunkFor(out->skirt, openSkirtChunk, topA, span);
            appendTriangle(chunk, topA, topB, baseB, cell, 7u);
            appendTriangle(chunk, topA, baseB, baseA, cell, 7u);
        }
        out->boundaryLoops.push_back(std::move(points));
        out->boundaryLoopsCanvas.push_back(std::move(canvas));
    }
    return out;
}

} // namespace

double meshDisplayedHeight(const QPointF &scene, double bed, const GeoFrame &frame,
                           const HeightField *relief)
{
    double lon = 0.0;
    double lat = 0.0;
    if (relief && relief->hasTerrain() && frame.isGlobe() &&
        frame.canvasToGeodetic(scene.x(), -scene.y(), lon, lat))
        return relief->heightAt(lon, lat);
    return relief ? relief->relief(bed) : bed;
}

std::size_t MeshSnapshot::vertexCount() const
{
    std::size_t n = 0;
    for (const MeshChunk &chunk : chunks)
        n += chunk.vertices.size();
    return n;
}

std::shared_ptr<const MeshSnapshot>
buildMeshSnapshot(const SWMM2DResultsLayer &layer, const GeoFrame &frame, const HeightField *relief)
{
    return buildFromFan(layer.m_sceneVerts, layer.vertexBedElevations(), layer.triVertexIndices(),
                        layer.triCellMap(), layer.cellTriRange(), layer.cellCount(),
                        layer.geomRevision(), frame, relief);
}

std::shared_ptr<const MeshSnapshot> buildMeshSnapshot(const SWMM2DMeshLayer &layer,
                                                      const GeoFrame &frame,
                                                      const HeightField *relief,
                                                      double metersPerUnit)
{
    const mesh::MeshResult &mesh = layer.mesh();
    const int vertexCount = int(mesh.vertices.size());
    const int cellCount = int(mesh.triangles.size());
    const QVector<qint32> &start = layer.m_cellSceneStart;
    if (vertexCount == 0 || layer.m_sceneNodes.size() != vertexCount ||
        start.size() != cellCount + 1)
        return nullptr;
    QVector<QPointF> scene(vertexCount);
    std::vector<double> bed(static_cast<std::size_t>(vertexCount));
    for (int v = 0; v < vertexCount; ++v) {
        scene[v] = layer.m_sceneNodes[v].pt;
        bed[std::size_t(v)] = mesh.vertices[v].z * metersPerUnit;
    }
    // The cells the layer draws (a non-empty fan range), split as its own fan is.
    std::vector<std::array<int, 3>> fan;
    std::vector<int> triCell;
    std::vector<int> cellTri0(std::size_t(cellCount) + 1, 0);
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
    return buildFromFan(scene, bed, fan, triCell, cellTri0, cellCount, layer.geomRevision(), frame,
                        relief);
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
 * \brief The displayed water level of results cell \p c (P5.8b): its corners' mean
 *        displayed height (on the terrain when there is one) plus its depth, exaggerated as the
 *        water is. False when the cell has no corner with a bed.
 */
bool cellWaterLevel(const SWMM2DResultsLayer &results, int c, const GeoFrame &frame,
                    const HeightField *relief, double &level)
{
    const std::vector<std::array<int, 4>> &cells = results.cellVertexIndices();
    if (c < 0 || std::size_t(c) >= cells.size())
        return false;
    const std::vector<double> &bed = results.vertexBedElevations();
    const QVector<QPointF> &vertices = results.m_sceneVerts;
    double sum = 0.0;
    int corners = 0;
    for (int v : cells[std::size_t(c)])
        if (v >= 0 && std::size_t(v) < bed.size() && v < vertices.size() &&
            std::isfinite(bed[std::size_t(v)])) {
            sum += meshDisplayedHeight(vertices[v], bed[std::size_t(v)], frame, relief);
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
 * \brief The contour band row as its flat per-cell classification (the 2D renderer's
 *        emitFlatCells): the band scheme's levels from 0 to the run's maximum depth, the scheme's
 *        below and above colors as outer bands, each wet cell in the band of its depth. P5.6
 *        replaces this with the interpolated bands.
 */
void bandColors(const SWMM2DResultsLayer &layer, const OpenSWMM::Render::ContourBandSublayer &sub,
                std::vector<quint32> &out)
{
    const OpenSWMM::Render::ContourBandStyle *bs = sub.bandStyle();
    if (!bs)
        return;
    constexpr double kBandFloor = 0.0; // The 2D band block's dry depth: the frame drops dry cells.
    const double maxDepth = std::max(layer.maxDepth(), kBandFloor + 1e-9);
    const QVector<double> edges = bs->scheme().levelEdges(
        kBandFloor, maxDepth, layer.depthClassificationSamples(bs->scheme()));
    std::vector<double> levels(edges.cbegin(), edges.cend());
    if (levels.size() < 2)
        return;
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
    std::vector<quint32> colors(static_cast<std::size_t>(bandCount));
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
 */
void paintCellRow(const OpenSWMM::Render::MeshFillSublayer &row, const CellValues &elevation,
                  const std::function<CellValues(const QByteArray &)> &attribute,
                  std::vector<quint32> &out)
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

/*! \brief The topmost edge row of \p layer that draws edges into \p out; false for none. */
bool meshLayerEdges(const SWMM2DMeshLayer &layer, MeshColorsSnapshot &out)
{
    const QList<OpenSWMM::Render::MeshEdgeSublayer *> rows = layer.edgeRows();
    for (auto it = rows.crbegin(); it != rows.crend(); ++it)
        if (edgeStyleOf(*it, out.edgeWidth, out.edgeColor))
            return true;
    return false;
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

/*!
 * \brief Paints every cell row of a mesh layer over \p out, in paint order.
 * \return Whether the rows colored every cell (owner 2026-12-08: the terrain may be cut out).
 */
bool paintMeshLayerRows(const SWMM2DMeshLayer &layer, std::vector<quint32> &out)
{
    const QList<OpenSWMM::Render::MeshFillSublayer *> rows = layer.cellRows();
    if (rows.isEmpty())
        return false;
    const CellValues beds = meshLayerBeds(layer);
    const auto attribute = [&layer](const QByteArray &key) {
        return meshLayerAttribute(layer, key);
    };
    for (const OpenSWMM::Render::MeshFillSublayer *row : rows)
        if (row)
            paintCellRow(*row, beds, attribute, out);
    return !out.empty() &&
           std::all_of(out.cbegin(), out.cend(), [](quint32 c) { return (c >> 24) != 0u; });
}

} // namespace

std::shared_ptr<const MeshColorsSnapshot> buildMeshColors(const SWMM2DMeshLayer &layer)
{
    const int cellCount = int(layer.mesh().triangles.size());
    if (cellCount <= 0)
        return nullptr;
    auto out = std::make_shared<MeshColorsSnapshot>();
    out->colors.assign(std::size_t(cellCount), 0u);
    out->cellCount = cellCount;
    out->revision = ++g_revision;
    out->coversTerrain = paintMeshLayerRows(layer, out->colors);
    meshLayerEdges(layer, *out);
    return out;
}

std::shared_ptr<const MeshSelectionSnapshot> buildMeshSelection(const SWMM2DMeshLayer &layer)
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
    return out;
}

std::shared_ptr<const MeshColorsSnapshot> buildMeshColors(const SWMM2DResultsLayer &layer,
                                                          const SWMM2DMeshLayer *terrain)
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
    if (terrainShown)
        out->coversTerrain = paintMeshLayerRows(*terrain, out->colors);
    if (!edgeStyleOf(layer.meshEdgeSublayer(), out->edgeWidth, out->edgeColor) && terrainShown)
        meshLayerEdges(*terrain, *out);
    const OpenSWMM::Render::ResultScalarSublayer *depthRow = layer.depthResultSublayer();
    for (OpenSWMM::Render::ISublayer *base : layer.sublayers()) {
        if (!base || !base->isVisible() || base->opacity() <= 0.0)
            continue;
        if (qobject_cast<OpenSWMM::Render::MeshFillSublayer *>(base)) {
            continue; // the terrain, painted first
        } else if (auto *fill = qobject_cast<OpenSWMM::Render::CellDepthFillSublayer *>(base)) {
            if (fill->fillStyle())
                depthFillColors(layer, *fill->fillStyle(),
                                std::clamp<double>(fill->opacity(), 0, 1), out->colors);
        } else if (auto *bands = qobject_cast<OpenSWMM::Render::ContourBandSublayer *>(base)) {
            bandColors(layer, *bands, out->colors);
        } else if (auto *row = qobject_cast<OpenSWMM::Render::ResultScalarSublayer *>(base)) {
            // The depth row's fills are the depth passes above, as in 2D; smooth fills are P5.6.
            const OpenSWMM::Render::ResultScalarStyle *style = row->fillStyle();
            if (row == depthRow || !style || !style->cellFill() || style->smoothFill())
                continue;
            const auto frame = layer.resultFrame(row->variableKey(), layer.currentTimeIndex(),
                                                 style->fillNeedsWholeRunRange());
            if (!frame || !frame->error.isEmpty())
                continue;
            const QVector<QColor> colors = row->cellColors(*frame);
            const int n = std::min(cellCount, int(colors.size()));
            for (int c = 0; c < n; ++c)
                if (colors[c].alpha() > 0)
                    out->colors[std::size_t(c)] =
                        overColor(packColor(colors[c]), out->colors[std::size_t(c)]);
        }
    }
    return out;
}

std::shared_ptr<const MeshSelectionSnapshot> buildMeshSelection(const SWMM2DResultsLayer &layer)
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
    return out;
}

std::shared_ptr<const WaterSnapshot> buildWaterSnapshot(const SWMM2DResultsLayer &layer,
                                                        const GeoFrame &frame,
                                                        const HeightField *relief)
{
    const QVector<QPointF> &scene = layer.m_sceneVerts;
    const std::vector<double> &bed = layer.vertexBedElevations();
    const std::vector<std::array<int, 3>> &fan = layer.triVertexIndices();
    const int vertexCount = scene.size();
    if (vertexCount == 0 || fan.empty() || bed.size() != std::size_t(vertexCount))
        return nullptr;

    std::vector<Vec3d> world(static_cast<std::size_t>(vertexCount));
    std::vector<char> vertexOk(std::size_t(vertexCount), 0);
    for (int v = 0; v < vertexCount; ++v)
        vertexOk[std::size_t(v)] =
            placeAtBed(scene[v], bed[std::size_t(v)], frame, relief, world[std::size_t(v)]) ? 1 : 0;

    auto out = std::make_shared<WaterSnapshot>();
    out->vertexCount = vertexCount;
    out->revision = ++g_revision;
    out->geomRevision = layer.geomRevision();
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

std::shared_ptr<const WaterLevelsSnapshot> buildWaterLevels(const SWMM2DResultsLayer &layer)
{
    const std::vector<std::array<int, 4>> &cells = layer.cellVertexIndices();
    const std::vector<double> &bed = layer.vertexBedElevations();
    const std::vector<int> &range = layer.cellTriRange();
    const int vertexCount = int(bed.size());
    const int cellCount = layer.cellCount();
    if (cellCount <= 0 || vertexCount == 0 || cells.size() != std::size_t(cellCount))
        return nullptr;
    const auto corner = [&](int v) {
        return v >= 0 && v < vertexCount && std::isfinite(bed[std::size_t(v)]);
    };

    // The wet cells' levels and velocities, summed at their corners.
    auto out = std::make_shared<WaterLevelsSnapshot>();
    std::vector<double> levelSum(std::size_t(vertexCount), 0.0);
    std::vector<double> eastSum(std::size_t(vertexCount), 0.0);
    std::vector<double> northSum(std::size_t(vertexCount), 0.0);
    std::vector<int> wetAround(std::size_t(vertexCount), 0);
    const double dryDepth = layer.dryDepth();
    for (int c = 0; c < cellCount; ++c) {
        const float depth = cellDepth(layer, c);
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
        const int t = range[std::size_t(c)];
        double east = 0.0;
        double north = 0.0;
        if (t >= 0 && t < layer.m_sceneTris.size()) {
            const auto &tri = layer.m_sceneTris[t];
            if (std::isfinite(tri.vx) && std::isfinite(tri.vy)) {
                east = tri.vx;
                north = -tri.vy;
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
    out->time = layer.currentTimeIndex();
    out->frameRevision = layer.frameRevision();
    out->revision = ++g_revision;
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
    look.opacity = std::clamp<double>(row->opacity(), 0.0, 1.0);
    return look;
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
bool markersPass(const QRectF &box, std::size_t triangles, double pixelsPerUnit,
                 double minCellAreaPx)
{
    if (triangles == 0 || !(pixelsPerUnit > 0.0))
        return false;
    const double cellArea = box.width() * box.height() / double(triangles);
    return cellArea * pixelsPerUnit * pixelsPerUnit >= minCellAreaPx;
}

} // namespace

std::shared_ptr<const MeshVerticesSnapshot>
buildMeshVertices(const SWMM2DResultsLayer *results, const SWMM2DMeshLayer *mesh,
                  double meshMetersPerUnit, const MeshViewSampling &view, const GeoFrame &frame,
                  const HeightField *relief)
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
    if (mesh && mesh->isVisible() && mesh->opacity() > 0.0)
        for (const MeshNodeSublayer *row : mesh->vertexRows())
            if (shown(row))
                meshRows.append(row);
    if (resultRows.isEmpty() && meshRows.isEmpty())
        return nullptr;

    auto out = std::make_shared<MeshVerticesSnapshot>();
    out->revision = ++g_revision;
    const double span = anchorSpan(frame);
    std::map<std::array<long long, 3>, std::size_t> chunkOf;
    const auto add = [&](const QPointF &scene, double z, const MeshNodeSublayer &row) {
        if (!view.footprint.contains(scene))
            return;
        Vec3d world;
        if (!placeAtBed(scene, z, frame, relief, world))
            return;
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
        const OpenSWMM::Render::MeshNodeStyle &style = *row.nodeStyle();
        NetworkMarker marker;
        marker.position[0] = float(world.x - chunk.anchor.x);
        marker.position[1] = float(world.y - chunk.anchor.y);
        marker.position[2] = float(world.z - chunk.anchor.z);
        marker.fill = packWithOpacity(style.color(), row.opacity());
        marker.outline = packWithOpacity(style.outlineColor(), row.opacity());
        marker.size = float(style.markerSizePx());
        marker.outlineWidth = float(style.outlineWidthPx());
        marker.shape = float(int(style.shape()));
        chunk.markers.push_back(marker);
        ++out->count;
    };

    if (!resultRows.isEmpty()) {
        if (!markersPass(results->m_sceneBBox, results->triVertexIndices().size(),
                         view.pixelsPerUnit,
                         OpenSWMM::Render::Qsg2DLodPolicy::kMarkerMinCellAreaPx)) {
            out->gated = true;
        } else {
            const QVector<QPointF> &scene = results->m_sceneVerts;
            const std::vector<double> &bed = results->vertexBedElevations();
            const int n = std::min(int(scene.size()), int(bed.size()));
            for (const MeshNodeSublayer *row : resultRows)
                for (int v = 0; v < n; ++v)
                    add(scene[v], bed[std::size_t(v)], *row);
        }
    }
    if (!meshRows.isEmpty()) {
        if (!markersPass(mesh->m_sceneBBox, std::size_t(mesh->m_sceneTris.size()),
                         view.pixelsPerUnit, mesh->vertexMinCellAreaPx())) {
            out->gated = true;
        } else {
            const auto &vertices = mesh->mesh().vertices;
            const int n = std::min(int(vertices.size()), int(mesh->m_sceneNodes.size()));
            for (const MeshNodeSublayer *row : meshRows)
                for (int v = 0; v < n; ++v)
                    add(mesh->m_sceneNodes[v].pt, vertices[v].z * meshMetersPerUnit, *row);
        }
    }
    if (out->count > kMaxMeshMarkers) {
        out->chunks.clear();
        out->count = 0;
        out->capped = true;
    }
    return out;
}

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
    if (rows.isEmpty())
        return nullptr;

    // The displayed water level of the cell under a scene point.
    const auto levelAt = [&](const QPointF &scene, double &level) {
        return cellWaterLevel(results, results.pickCellAt(scene), frame, relief, level);
    };

    auto out = std::make_shared<MeshArrowsSnapshot>();
    out->revision = ++g_revision;
    const double span = anchorSpan(frame);
    std::map<std::array<long long, 3>, std::size_t> chunkOf;
    // The corners of an arrow, as 2D's (swmm2dresultsqsgrenderer.cpp) draws it: the shaft's
    // two triangles, then the head, its tip first.
    constexpr std::array<int, kMeshArrowCorners> kCorner = {0, 1, 2, 0, 2, 3, 4, 5, 6};
    for (const ResultVectorSublayer *row : rows) {
        const OpenSWMM::Render::ResultVectorStyle *style = row->vectorStyle();
        const double shaftHalf = 0.5 * style->shaftWidthPx() / view.pixelsPerUnit;
        const double headScene = style->headSizePx() / view.pixelsPerUnit;
        const OpenSWMM::Render::ResultVectorGeometry geometry =
            results.resultVectorGeometry(row, view.footprint, view.pixelsPerUnit);
        for (const OpenSWMM::Render::ResultVectorArrow &arrow : geometry.arrows) {
            const QPointF axis = arrow.tip - arrow.tail;
            const double length = std::hypot(axis.x(), axis.y());
            double level = 0.0;
            if (!(length > 0.0) || !levelAt((arrow.tail + arrow.tip) / 2.0, level))
                continue;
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
            for (std::size_t i = 0; i < scene.size() && placed; ++i)
                placed = placeAt(scene[i], level, frame, world[i]);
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
    // wet and their depth at the point at least the water row's minimum: mesh_water.vert raises
    // each corner of the draped mesh by its depth, scaled as the relief scales heights), else the
    // draped mesh itself (the terrain, or the bed without one).
    const std::vector<std::array<int, 3>> &triangles = results.triVertexIndices();
    const std::vector<int> &cellTris = results.cellTriRange();
    const std::vector<double> &bed = results.vertexBedElevations();
    const QVector<QPointF> &vertices = results.m_sceneVerts;
    const int vertexCount = std::min(int(bed.size()), int(vertices.size()));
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
    // The display triangle of cell c the point is in (the nearest when it lies just outside, as
    // a point between two samples may); false without one.
    const auto triangleOf = [&](int c, const QPointF &p, int &best,
                                std::array<double, 3> &weights) {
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
            const double area =
                (b.x() - a.x()) * (d.y() - a.y()) - (d.x() - a.x()) * (b.y() - a.y());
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
    };
    const auto heightAt = [&](int cell, const QPointF &p, double &height) {
        int t = -1;
        std::array<double, 3> l{};
        if (!triangleOf(cell, p, t, l) && !triangleOf(results.pickCellAt(p), p, t, l))
            return false;
        const std::array<int, 3> &tri = triangles[std::size_t(t)];
        double base = 0.0;
        double depth = 0.0;
        bool wet = water != nullptr;
        for (int k = 0; k < 3; ++k) {
            const int v = tri[std::size_t(k)];
            base += l[std::size_t(k)] * baseOf(v);
            if (wet) {
                const std::size_t texel = 4 * std::size_t(v);
                wet = texel + 3 < water->texels.size() && water->texels[texel + 3] > 0.5f;
                if (wet)
                    depth += l[std::size_t(k)] * double(water->texels[texel]);
            }
        }
        height = base + (wet && depth >= minimumDepth ? depth * heightScale : 0.0);
        // Never under the terrain: the draped mesh is the terrain at its vertices only.
        double lon = 0.0;
        double lat = 0.0;
        if (relief && relief->hasTerrain() && frame.isGlobe() &&
            frame.canvasToGeodetic(p.x(), -p.y(), lon, lat))
            height = std::max(height, relief->heightAt(lon, lat));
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
