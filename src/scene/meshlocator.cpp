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
#include <cstring>
#include <functional>
#include <limits>
#include <numeric>
#include <unordered_map>

#include <QtConcurrent/QtConcurrentMap>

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

/*!
 * \brief G-D2 (2026-12-16): the area of triangle \p a, \p b, \p c inside the rectangle
 *        [\p x0, \p x1] x [\p y0, \p y1]: the triangle clipped by each side in turn. Step A
 *        (2026-12-21): a side every point is inside of is skipped (its pass would keep the
 *        polygon as it is), and the polygon goes back and forth between two buffers; the points
 *        and the area come from the same expressions as before, so the areas are the same to the
 *        bit. Adds to \p sides the sides it clips.
 */
double areaInRect(const float *a, const float *b, const float *c, double x0, double y0, double x1,
                  double y1, quint64 &sides)
{
    // Each side adds a corner at most: seven after the four.
    std::array<std::array<double, 2>, 8> one{{{a[0], a[1]}, {b[0], b[1]}, {c[0], c[1]}}};
    std::array<std::array<double, 2>, 8> two;
    std::array<double, 2> *poly = one.data();
    std::array<double, 2> *next = two.data();
    int n = 3;
    const int axes[4] = {0, 0, 1, 1};
    const double bounds[4] = {x0, x1, y0, y1};
    const double inward[4] = {1.0, -1.0, 1.0, -1.0};
    double d[8]; // each point's distance inside the side
    for (int side = 0; side < 4; ++side) {
        const std::size_t axis = std::size_t(axes[side]);
        bool inside = true;
        for (int i = 0; i < n; ++i) {
            d[i] = inward[side] * (poly[i][axis] - bounds[side]);
            inside = inside && d[i] >= 0.0;
        }
        if (inside)
            continue;
        ++sides;
        int m = 0;
        for (int i = 0; i < n; ++i) {
            const int j = i + 1 == n ? 0 : i + 1;
            const std::array<double, 2> &p = poly[i];
            const std::array<double, 2> &q = poly[j];
            const double dp = d[i];
            const double dq = d[j];
            if (dp >= 0.0)
                next[m++] = p;
            if ((dp >= 0.0) != (dq >= 0.0)) {
                const double t = dp / (dp - dq);
                next[m++] = {p[0] + t * (q[0] - p[0]), p[1] + t * (q[1] - p[1])};
            }
        }
        std::swap(poly, next);
        n = m;
        if (n < 3)
            return 0.0;
    }
    double twice = 0.0;
    for (int i = 0; i < n; ++i) {
        const std::array<double, 2> &p = poly[i];
        const std::array<double, 2> &q = poly[i + 1 == n ? 0 : i + 1];
        twice += p[0] * q[1] - q[0] * p[1];
    }
    return 0.5 * std::abs(twice);
}

/*!
 * \brief S5c (2026-12-12): \p work(first, last) over the leaves in ranges of 16 across the global
 *        pool. The calling thread only waits (Qt 6.9.3: the map is queued, never the future's
 *        runnable), so a pool held elsewhere delays it until a thread frees (2026-12-20).
 */
template <typename Work> void forEachLeafRange(std::size_t leaves, const Work &work)
{
    constexpr std::size_t kLeavesPerTask = 16;
    std::vector<std::pair<std::size_t, std::size_t>> ranges;
    for (std::size_t first = 0; first < leaves; first += kLeavesPerTask)
        ranges.emplace_back(first, std::min(first + kLeavesPerTask, leaves));
    QtConcurrent::blockingMap(ranges, [&](const std::pair<std::size_t, std::size_t> &range) {
        work(range.first, range.second);
    });
}

/*!
 * \brief S5 (2026-12-13): a leaf's ids local to it by their global ids (its vertices or its
 *        edges, at most three per triangle): open addressing, emptied by the slots it filled,
 *        so one serves a task's leaves one after another.
 */
class LocalIds
{
public:
    static constexpr quint32 kNone = 0xffffffffu;
    /// The local id of \p key, or kNone.
    [[nodiscard]] quint32 find(quint32 key) const
    {
        for (quint32 s = slot(key);; s = (s + 1) & kMask) {
            if (m_keys[s] == key)
                return m_values[s];
            if (m_keys[s] == kNone)
                return kNone;
        }
    }
    /// Gives \p key, not yet here, the local id \p value.
    void insert(quint32 key, quint32 value)
    {
        quint32 s = slot(key);
        while (m_keys[s] != kNone)
            s = (s + 1) & kMask;
        m_keys[s] = key;
        m_values[s] = value;
        m_used.push_back(s);
    }
    void clear()
    {
        for (quint32 s : m_used)
            m_keys[s] = kNone;
        m_used.clear();
    }

private:
    static constexpr int kBits = 13;
    static constexpr quint32 kSlots = 1u << kBits;
    static constexpr quint32 kMask = kSlots - 1;
    static_assert(kSlots >= 2 * 3 * quint32(MeshLocatorSnapshot::kLeafTriangles));
    static quint32 slot(quint32 key) { return (key * 2654435761u) >> (32 - kBits); }
    std::vector<quint32> m_keys = std::vector<quint32>(kSlots, kNone);
    std::vector<quint32> m_values = std::vector<quint32>(kSlots, 0u);
    std::vector<quint32> m_used;
};

/*!
 * \brief Step B (2026-12-20): a far grid's edges, each once a leaf, by their vertex pair: open
 *        addressing, emptied by the slots it filled, so one serves a task's leaves one after
 *        another.
 */
class LeafEdges
{
public:
    /// True when edge (\p a, \p b), \p a < \p b, was not here (now it is).
    bool insert(int a, int b)
    {
        const quint64 key = (quint64(quint32(a)) << 32) | quint64(quint32(b));
        quint32 s = slot(key);
        for (; m_keys[s] != kNone; s = (s + 1) & kMask)
            if (m_keys[s] == key)
                return false;
        m_keys[s] = key;
        m_used.push_back(s);
        return true;
    }
    /// Half the slots filled: no more are recorded, so a search stays short.
    [[nodiscard]] bool full() const { return m_used.size() >= kSlots / 2; }
    void clear()
    {
        for (quint32 s : m_used)
            m_keys[s] = kNone;
        m_used.clear();
    }

private:
    static constexpr quint64 kNone = ~quint64(0);
    static constexpr int kBits = 14;
    static constexpr quint32 kSlots = 1u << kBits;
    static constexpr quint32 kMask = kSlots - 1;
    static quint32 slot(quint64 key)
    {
        return quint32((key * 0x9E3779B97F4A7C15ull) >> (64 - kBits));
    }
    std::vector<quint64> m_keys = std::vector<quint64>(kSlots, kNone);
    std::vector<quint32> m_used;
};

/*!
 * \brief S4c (2026-12-12, the far level of detail at the bed): each leaf's far grid, the tables'
 *        fifth section (MeshLocatorLeaf::firstGrid, gridTolerance): kFarGrid x kFarGrid nodes over
 *        its box, each the displayed bed under it (the locator's own search) about the leaf's
 *        midHeight, all lowered by the most the grid would stand over the bed anywhere in the box
 *        (a neighbor's cells there too) and 2 mm more; the tolerance is how far under the bed the
 *        lowered grid may lie anywhere in the box (a ray slipping under a neighbor's edge meets
 *        it there). A node off the mesh: no grid (-1). Then each leaf's meeting leaves, its depth
 *        tolerance (their largest grid tolerance) and its band reaching that far under its bed.
 * \details The gap bed - grid is linear on each piece of the overlay of the mesh's triangles and
 *          the grid's (each grid quad split from its low corner to its high one, as
 *          mesh_bed_far.vert draws it), so its extremes lie at the overlay's vertices: the nodes
 *          (no gap: the grid samples the bed there), the mesh's vertices, and where mesh edges
 *          cross the grid's lines (x, y and x - y integral in grid units) and the box's sides.
 *          Every edge of every triangle that meets the box is clipped to it and the gap taken at
 *          its ends and at each crossing: the bound is exact, not sampled. Step B (2026-12-20):
 *          each edge once a leaf, from its lower vertex id (either triangle's turn gives the
 *          same samples), and a neighbor's triangles from its bins over the box; \p binOrigin
 *          is each leaf's bins' low corner (its run's box's, as the bins were filled).
 */
void buildFarGrids(MeshLocatorSnapshot &out, const std::vector<std::array<int, 3>> &fan,
                   const std::vector<float> &xy, const std::vector<double> &height,
                   const std::vector<char> &rim,
                   const std::vector<std::array<double, 2>> &binOrigin)
{
    constexpr int N = MeshLocatorSnapshot::kFarGrid;
    constexpr int Q = N - 1; // grid quads along an edge
    // The grid lies this much further under the bed than it must: the depth's last bits (the
    // locator's bed test keeps a millimeter).
    constexpr double kUnder = 0.002;
    const std::size_t base = out.leafTables.size();
    out.leafTables.resize(base + std::size_t(N) * N * out.leaves.size(), 0u);
    // The leaves whose boxes meet each leaf's, itself included (the leaf grid names them),
    // increasing: a grid's bound takes their triangles in its box, a leaf's depth tolerance
    // their grids', and the pass's backstops their far ones.
    out.meetingLeaves.clear();
    std::vector<quint32> meeting;
    const auto cell = [&](double v, double min, double step) {
        return std::clamp(int((v - min) / step), 0, out.leafGridSize - 1);
    };
    for (std::size_t l = 0; l < out.leaves.size(); ++l) {
        MeshLocatorLeaf &leaf = out.leaves[l];
        meeting.clear();
        const int gx0 = cell(leaf.centerX - leaf.halfX, out.leafGridMinX, out.leafGridStepX);
        const int gx1 = cell(leaf.centerX + leaf.halfX, out.leafGridMinX, out.leafGridStepX);
        const int gy0 = cell(leaf.centerY - leaf.halfY, out.leafGridMinY, out.leafGridStepY);
        const int gy1 = cell(leaf.centerY + leaf.halfY, out.leafGridMinY, out.leafGridStepY);
        for (int gy = gy0; gy <= gy1; ++gy)
            for (int gx = gx0; gx <= gx1; ++gx) {
                const std::size_t c =
                    std::size_t(gy) * std::size_t(out.leafGridSize) + std::size_t(gx);
                for (quint32 k = 0; k < out.leafGridBins[2 * c + 1]; ++k) {
                    const quint32 m = out.leafGridLeaves[out.leafGridBins[2 * c] + k];
                    const MeshLocatorLeaf &other = out.leaves[m];
                    if (std::abs(other.centerX - leaf.centerX) <= other.halfX + leaf.halfX &&
                        std::abs(other.centerY - leaf.centerY) <= other.halfY + leaf.halfY)
                        meeting.push_back(m);
                }
            }
        std::sort(meeting.begin(), meeting.end());
        meeting.erase(std::unique(meeting.begin(), meeting.end()), meeting.end());
        leaf.firstMeeting = quint32(out.meetingLeaves.size());
        leaf.meetingCount = quint32(meeting.size());
        out.meetingLeaves.insert(out.meetingLeaves.end(), meeting.cbegin(), meeting.cend());
    }
    std::atomic<quint64> tested{0};
    std::atomic<quint64> clips{0};
    // S5c (2026-12-12): a leaf's grid is its own (its nodes, its bound, its slot in the tables);
    // it reads the others' records and boxes only, which no grid changes. The leaves are built
    // across the pool, each exactly as alone: the tables are the serial build's, byte for byte.
    const auto farGrid = [&](std::size_t l) {
        MeshLocatorLeaf &leaf = out.leaves[l];
        leaf.firstGrid = quint32(base + std::size_t(N) * N * l);
        leaf.gridTolerance = -1.0;
        // On the mesh's rim the true skirt stands: no grid's wall or depth tolerance takes its
        // place there (nor, by the pass's rule, a far neighbor's).
        if (rim[l])
            return;
        // The nodes: the bed under each by the locator's own search.
        std::array<double, std::size_t(N) * N> node{};
        bool onMesh = true;
        for (int j = 0; j < N && onMesh; ++j)
            for (int i = 0; i < N && onMesh; ++i) {
                const double x = leaf.centerX - leaf.halfX + 2.0 * leaf.halfX * i / (N - 1);
                const double y = leaf.centerY - leaf.halfY + 2.0 * leaf.halfY * j / (N - 1);
                quint32 t = MeshLocatorSnapshot::kNoTriangle;
                double l0 = 0.0, l1 = 0.0, l2 = 0.0;
                onMesh = locateMeshCell(out, out.originX + x, out.originY + y, &t) >= 0;
                if (!onMesh)
                    break;
                const std::array<int, 3> &tri = fan[t];
                onMesh =
                    barycentric(x, y, &xy[2 * std::size_t(tri[0])], &xy[2 * std::size_t(tri[1])],
                                &xy[2 * std::size_t(tri[2])], l0, l1, l2);
                node[std::size_t(j * N + i)] = l0 * height[std::size_t(tri[0])] +
                                               l1 * height[std::size_t(tri[1])] +
                                               l2 * height[std::size_t(tri[2])] - leaf.midHeight;
            }
        if (!onMesh)
            return;
        const double x0 = leaf.centerX - leaf.halfX;
        const double y0 = leaf.centerY - leaf.halfY;
        const double sx = 2.0 * leaf.halfX / Q;
        const double sy = 2.0 * leaf.halfY / Q;
        // The grid's height at grid coordinates (gx, gy), each in [0, Q].
        const auto gridAt = [&](double gx, double gy) {
            gx = std::clamp(gx, 0.0, double(Q));
            gy = std::clamp(gy, 0.0, double(Q));
            const int i = std::min(int(gx), Q - 1);
            const int j = std::min(int(gy), Q - 1);
            const double fx = gx - i;
            const double fy = gy - j;
            const double h00 = node[std::size_t(j * N + i)];
            const double h10 = node[std::size_t(j * N + i + 1)];
            const double h01 = node[std::size_t((j + 1) * N + i)];
            const double h11 = node[std::size_t((j + 1) * N + i + 1)];
            return fx >= fy ? h00 + fx * (h10 - h00) + fy * (h11 - h10)
                            : h00 + fy * (h01 - h00) + fx * (h11 - h01);
        };
        double over = 0.0;  // the most the grid stands over the bed in the box
        double under = 0.0; // the most it lies under the bed in the box
        const auto edge = [&](int a, int b) {
            if (a > b) // Step B: either triangle's turn, the same samples
                std::swap(a, b);
            const double ax = (double(xy[2 * std::size_t(a)]) - x0) / sx;
            const double ay = (double(xy[2 * std::size_t(a) + 1]) - y0) / sy;
            const double dx = (double(xy[2 * std::size_t(b)]) - x0) / sx - ax;
            const double dy = (double(xy[2 * std::size_t(b) + 1]) - y0) / sy - ay;
            // Clipped to the box: p t <= q for each side.
            double t0 = 0.0;
            double t1 = 1.0;
            const auto clip = [&](double p, double q) {
                if (p == 0.0)
                    return q >= 0.0;
                const double r = q / p;
                if (p < 0.0)
                    t0 = std::max(t0, r);
                else
                    t1 = std::min(t1, r);
                return t0 <= t1;
            };
            if (!clip(-dx, ax) || !clip(dx, Q - ax) || !clip(-dy, ay) || !clip(dy, Q - ay))
                return;
            const double ha = height[std::size_t(a)] - leaf.midHeight;
            const double hb = height[std::size_t(b)] - leaf.midHeight;
            const auto at = [&](double t) {
                const double gap = ha + t * (hb - ha) - gridAt(ax + t * dx, ay + t * dy);
                over = std::max(over, -gap);
                under = std::max(under, gap);
            };
            at(t0);
            at(t1);
            // Where u + t du is integral between the clipped ends: a grid line crossed.
            const auto crossings = [&](double u, double du) {
                if (du == 0.0)
                    return;
                const double ua = u + t0 * du;
                const double ub = u + t1 * du;
                for (double k = std::floor(std::min(ua, ub)) + 1.0; k < std::max(ua, ub); k += 1.0)
                    at((k - u) / du);
            };
            crossings(ax, dx);
            crossings(ay, dy);
            crossings(ay - ax, dy - dx);
        };
        // The meeting leaves' triangles' edges, each once (Step B, 2026-12-20): the leaf's own
        // triangles all; a neighbor's from its bins over the box, by the formula that filled
        // them (a triangle meeting the box lies in one of them), each box-tested: a neighbor's
        // triangle away from the box adds nothing. A triangle in several of the bins is tested
        // once a bin; the edge set keeps its edges to one clip.
        thread_local LeafEdges edges;
        edges.clear();
        quint64 leafTested = 0;
        quint64 leafClips = 0;
        const auto take = [&](const std::array<int, 3> &t) {
            for (int k = 0; k < 3; ++k) {
                const int a = t[std::size_t(k)];
                const int b = t[std::size_t((k + 1) % 3)];
                // A full set records no more: clipping an edge again only repeats its samples.
                if (!edges.full() && !edges.insert(std::min(a, b), std::max(a, b)))
                    continue;
                ++leafClips;
                edge(a, b);
            }
        };
        constexpr int B = MeshLocatorSnapshot::kGrid;
        for (quint32 k = 0; k < leaf.meetingCount; ++k) {
            const quint32 m = out.meetingLeaves[leaf.firstMeeting + k];
            const MeshLocatorLeaf &other = out.leaves[m];
            if (m == quint32(l)) {
                for (quint32 r = other.firstTriangle; r < other.firstTriangle + other.triangleCount;
                     ++r)
                    take(fan[out.leafTables[r]]);
                continue;
            }
            const double stepX = 2.0 * other.halfX / B;
            const double stepY = 2.0 * other.halfY / B;
            const int bx0 = std::clamp(int((x0 - binOrigin[m][0]) / stepX), 0, B - 1);
            const int bx1 =
                std::clamp(int((x0 + 2.0 * leaf.halfX - binOrigin[m][0]) / stepX), 0, B - 1);
            const int by0 = std::clamp(int((y0 - binOrigin[m][1]) / stepY), 0, B - 1);
            const int by1 =
                std::clamp(int((y0 + 2.0 * leaf.halfY - binOrigin[m][1]) / stepY), 0, B - 1);
            for (int by = by0; by <= by1; ++by)
                for (int bx = bx0; bx <= bx1; ++bx) {
                    const std::size_t bin =
                        (std::size_t(other.firstBin) + std::size_t(by * B + bx)) * 2;
                    for (quint32 c = 0; c < out.bins[bin + 1]; ++c) {
                        const std::array<int, 3> &t =
                            fan[out.leafTables[other.firstTriangle +
                                               out.candidates[out.bins[bin] + c]]];
                        ++leafTested;
                        double minX = std::numeric_limits<double>::infinity();
                        double minY = minX;
                        double maxX = -minX;
                        double maxY = -minX;
                        for (int v : t) {
                            minX = std::min(minX, double(xy[2 * std::size_t(v)]));
                            maxX = std::max(maxX, double(xy[2 * std::size_t(v)]));
                            minY = std::min(minY, double(xy[2 * std::size_t(v) + 1]));
                            maxY = std::max(maxY, double(xy[2 * std::size_t(v) + 1]));
                        }
                        if (maxX < x0 || minX > x0 + 2.0 * leaf.halfX || maxY < y0 ||
                            minY > y0 + 2.0 * leaf.halfY)
                            continue;
                        take(t);
                    }
                }
        }
        tested += leafTested;
        clips += leafClips;
        // Lowered under the bed everywhere in the box; the box's band reaches down to it.
        const double down = over + kUnder;
        leaf.gridTolerance = under + down;
        double lowest = std::numeric_limits<double>::infinity();
        for (std::size_t k = 0; k < node.size(); ++k) {
            const float value = float(node[k] - down);
            lowest = std::min(lowest, double(value));
            std::memcpy(&out.leafTables[leaf.firstGrid + k], &value, sizeof value);
        }
        leaf.minHeight = std::min(leaf.minHeight, lowest);
    };
    forEachLeafRange(out.leaves.size(), [&](std::size_t first, std::size_t last) {
        for (std::size_t l = first; l < last; ++l)
            farGrid(l);
    });
    // A leaf's depth tolerance: the largest grid tolerance among its meeting leaves; the box the
    // locator draws reaches that far under its lowest bed (slab - maxHeight, about midHeight),
    // so a depth on a neighbor's grid or wall over its cells lies in it.
    for (MeshLocatorLeaf &leaf : out.leaves) {
        double tolerance = 0.0;
        for (quint32 k = 0; k < leaf.meetingCount; ++k)
            tolerance = std::max(
                tolerance, out.leaves[out.meetingLeaves[leaf.firstMeeting + k]].gridTolerance);
        leaf.depthTolerance = tolerance;
        leaf.minHeight = std::min(leaf.minHeight, leaf.slab - leaf.maxHeight - tolerance);
    }
    out.farGridTested = tested;
    out.farGridClips = clips;
}

} // namespace

std::size_t MeshLocatorSnapshot::gpuBytes() const
{
    return leafVertexXY.size() * sizeof(float) + triangleWords.size() * sizeof(quint32) +
           leafTables.size() * sizeof(quint32) + bins.size() * sizeof(quint32) +
           candidates.size() * sizeof(quint16) + leaves.size() * std::size_t(kTexelsPerLeaf) * 16 +
           seamPoints.size() * sizeof(float) + wallFeet.size() * sizeof(float);
}

std::shared_ptr<const MeshLocatorSnapshot> slimMeshLocator(const MeshLocatorSnapshot &locator)
{
    // Field by field: a copy of the whole would first take the tables' memory again.
    auto slim = std::make_shared<MeshLocatorSnapshot>();
    slim->revision = locator.revision;
    slim->geomRevision = locator.geomRevision;
    slim->cellCount = locator.cellCount;
    slim->triangles = locator.triangles;
    slim->originX = locator.originX;
    slim->originY = locator.originY;
    slim->anchor = locator.anchor;
    slim->leaves = locator.leaves;
    slim->leafGridSize = locator.leafGridSize;
    slim->leafGridMinX = locator.leafGridMinX;
    slim->leafGridMinY = locator.leafGridMinY;
    slim->leafGridStepX = locator.leafGridStepX;
    slim->leafGridStepY = locator.leafGridStepY;
    slim->meetingLeaves = locator.meetingLeaves;
    slim->farGridTested = locator.farGridTested;
    slim->farGridClips = locator.farGridClips;
    slim->orderAreas = locator.orderAreas;
    slim->orderClipSides = locator.orderClipSides;
    slim->slim = true;
    slim->slimWalls = locator.hasWalls();
    return slim;
}

void sortByMortonKey(std::vector<quint32> &order, const std::vector<quint32> &keys)
{
    // Each triangle's key and id in one word, in the order's ascending ids; four stable passes
    // on the key's bytes, low to high, leave them by key and, among equal keys, by id.
    std::vector<quint64> values(order.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        values[i] = (quint64(keys[order[i]]) << 32) | order[i];
    std::vector<quint64> other(values.size());
    for (int shift = 32; shift < 64; shift += 8) {
        std::array<std::size_t, 257> count{};
        for (const quint64 v : values)
            ++count[std::size_t((v >> shift) & 0xffu) + 1];
        for (std::size_t b = 1; b < count.size(); ++b)
            count[b] += count[b - 1];
        for (const quint64 v : values)
            other[count[std::size_t((v >> shift) & 0xffu)]++] = v;
        values.swap(other);
    }
    for (std::size_t i = 0; i < values.size(); ++i)
        order[i] = quint32(values[i]);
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
        triCell.size() != fan.size() || cellTri0.size() != std::size_t(topology.cellCount) + 1 ||
        topology.edgeIndex.size() != topology.edges.size()) // S5a: indexed with its edges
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
    // The edges by their vertex pair, at the wireframe's index (S5a: the topology's one index;
    // the per-edge strokes and the selected edges read by it).
    const MeshEdgeIndex &edgeIndex = topology.edgeIndex;
    const auto edgeAt = [&](int a, int b) { return edgeIndex.find(a, b); };
    // Slice D: the records are written leaf by leaf below, in leaf order, by leaf-local ids.
    // S4c: how many located triangles have each edge (two at most): one alone, the mesh's rim.
    // Rim walls (G-D2b R, 2026-12-16): counted before the walks, across the pool (zeroed by the
    // vector's value-initialization).
    std::vector<std::atomic<quint8>> edgeUses(edgeIndex.size());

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
    // Morton sort (2026-12-19): the keys across the global pool (the calling thread waits),
    // a range of the order at a time; each writes only its own triangles' keys.
    constexpr std::size_t kKeysPerTask = 65536;
    std::vector<std::pair<std::size_t, std::size_t>> keyRanges;
    for (std::size_t first = 0; first < order.size(); first += kKeysPerTask)
        keyRanges.emplace_back(first, std::min(first + kKeysPerTask, order.size()));
    QtConcurrent::blockingMap(keyRanges, [&](const std::pair<std::size_t, std::size_t> &range) {
        for (std::size_t i = range.first; i < range.second; ++i) {
            const quint32 t = order[i];
            double x = 0.0;
            double y = 0.0;
            centroid(t, x, y);
            const double u = std::clamp((x + 0.5 * spanX) / spanX, 0.0, 1.0);
            const double v = std::clamp((y + 0.5 * spanY) / spanY, 0.0, 1.0);
            keys[t] = mortonKey(quint32(u * 65535.0), quint32(v * 65535.0));
        }
    });
    sortByMortonKey(order, keys);

    // Leaves (G-D2, 2026-12-16): compact parts of the order, at most kLeafTriangles, their boxes
    // at most kLeafExtent wide. A part over either splits across the longer side of its
    // centroids' bounds, its first share a whole number of full leaves (about half; half when
    // the part is only too wide), by the centroids' order along that side (ties by the Morton
    // order: a strict order, so the parts never depend on the sort's implementation); one
    // triangle is a leaf whatever its size.
    // Each leaf keeps the Morton order inside, and the order is rewritten leaf by leaf, so a
    // leaf is still a run of it. Runs of the Morton curve itself jumped across the mesh: their
    // boxes overlapped (a ground point lay in about 2.7 of them, each searching there) and were
    // mostly empty, so their bins were coarse.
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
        struct Item {
            float x = 0.0f; // the centroid
            float y = 0.0f;
            quint32 rank = 0; // the place in the Morton order
        };
        std::vector<Item> items(order.size());
        for (std::size_t i = 0; i < order.size(); ++i) {
            double x = 0.0;
            double y = 0.0;
            centroid(order[i], x, y);
            items[i] = {float(x), float(y), quint32(i)};
        }
        // Across threads (2026-12-18): the parts level by level, each level's across the global
        // pool (the calling thread waits). A part changes only its own items, which only its
        // ancestors changed before it, so the leaves are those of a serial split.
        struct Part {
            std::size_t first = 0;
            std::size_t count = 0;
            std::size_t share = 0; // its first child's count; 0 for a leaf
            Box box;               // a leaf's box
        };
        std::vector<Part> level{{0, order.size()}};
        while (!level.empty()) {
            QtConcurrent::blockingMap(level, [&](Part &part) {
                const auto begin = items.begin() + std::ptrdiff_t(part.first);
                const auto end = begin + std::ptrdiff_t(part.count);
                const bool small = part.count <= std::size_t(MeshLocatorSnapshot::kLeafTriangles);
                if (small)
                    for (auto it = begin; it != end; ++it)
                        part.box.add(triangleBox(order[it->rank]));
                if (part.count == 1 ||
                    (small && part.box.width() <= MeshLocatorSnapshot::kLeafExtent &&
                     part.box.height() <= MeshLocatorSnapshot::kLeafExtent)) {
                    std::sort(begin, end,
                              [](const Item &a, const Item &b) { return a.rank < b.rank; });
                    return;
                }
                Box bounds;
                for (auto it = begin; it != end; ++it)
                    bounds.add(it->x, it->y);
                const bool alongX = bounds.width() >= bounds.height();
                // Full leaves: a large part's first share is a whole number of leaves, about half.
                const std::size_t cap = std::size_t(MeshLocatorSnapshot::kLeafTriangles);
                const std::size_t count = part.count;
                part.share = small ? count / 2 : cap * (((count + cap - 1) / cap) / 2);
                const auto mid = begin + std::ptrdiff_t(part.share);
                std::nth_element(begin, mid, end, [alongX](const Item &a, const Item &b) {
                    const float u = alongX ? a.x : a.y;
                    const float v = alongX ? b.x : b.y;
                    return u < v || (u == v && a.rank < b.rank);
                });
            });
            std::vector<Part> next;
            for (const Part &part : level) {
                if (part.share == 0) {
                    runs.push_back({quint32(part.first), quint32(part.count), part.box});
                    continue;
                }
                next.push_back({part.first, part.share});
                next.push_back({part.first + part.share, part.count - part.share});
            }
            level.swap(next);
        }
        // In a serial split's order: depth first, the first share first.
        std::sort(runs.begin(), runs.end(),
                  [](const LeafRun &a, const LeafRun &b) { return a.first < b.first; });
        std::vector<quint32> byLeaf(order.size());
        for (std::size_t i = 0; i < items.size(); ++i)
            byLeaf[i] = order[items[i].rank];
        order.swap(byLeaf);
    }

    // The leaves' frames, bins and candidates.
    const double exaggeration = relief ? std::max(relief->exaggeration(), 1.0) : 1.0;
    const int G = MeshLocatorSnapshot::kGrid;
    out->leaves.reserve(runs.size());
    // Slice D: each leaf's own vertex entries and edge table, by 16-bit local ids (a leaf of
    // kLeafTriangles triangles has at most three times as many of either).
    static_assert(3 * MeshLocatorSnapshot::kLeafTriangles <=
                  int(MeshLocatorSnapshot::kMaxLeafEntries));
    constexpr quint32 kUnmapped = MeshLocatorSnapshot::kNoTriangle;
    std::vector<quint32> recordTopology; // the topology's triangle of each record
    std::vector<quint32> leafEdges;      // the leaves' edge tables, one after another
    std::vector<quint32> vertexIds;      // S3: the leaves' vertex entries' topology vertex ids
    std::vector<quint32> heightWords;    // S4: the entries' displayed heights about the leaf's mid
    Vec3d anchorSum;
    std::vector<quint32> leafRun; // seams: each leaf's run
    for (std::size_t r = 0; r < runs.size(); ++r) {
        const LeafRun &run = runs[r];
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
        leaf.longestEdge = longest; // S4c: the far switch's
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
        out->leaves.push_back(leaf);
        leafRun.push_back(quint32(r));
    }
    if (out->leaves.empty())
        return nullptr;
    out->anchor = anchorSum * (1.0 / double(out->leaves.size()));
    // Rim walls (G-D2b R, 2026-12-16): the bed's rim corners came from each leaf's flat frame,
    // millimeters off the exact rim where the old skirt's top stood, and up close the background
    // showed through the slit. The rim's vertices now have their one place (a seam point), and
    // the bed program draws the walls from those places, so a wall's top is the bed's corner.
    // The edges' counts first (a third triangle on an edge counts as two: only one matters).
    forEachLeafRange(out->leaves.size(), [&](std::size_t first, std::size_t last) {
        for (std::size_t l = first; l < last; ++l) {
            const LeafRun &run = runs[leafRun[l]];
            for (quint32 i = run.first; i < run.first + run.count; ++i) {
                const std::array<int, 3> &t = fan[order[i]];
                for (int k = 0; k < 3; ++k) {
                    const quint32 e =
                        edgeAt(t[std::size_t((k + 1) % 3)], t[std::size_t((k + 2) % 3)]);
                    if (e != kNoMeshEdge && edgeUses[e].load(std::memory_order_relaxed) < 2)
                        edgeUses[e].fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
    });
    // The rim's vertices, increasing, and each one's foot: where the old skirt's wall met the
    // base height (the relief's, or 0), about the anchor, one place for every leaf's walls (NaN
    // where it cannot be placed: no wall there, as the old skirt had none).
    std::vector<int> rimVertices;
    for (int a = 0; a < vertexCount; ++a)
        for (quint32 k = edgeIndex.start[std::size_t(a)]; k < edgeIndex.start[std::size_t(a) + 1];
             ++k)
            if (edgeUses[edgeIndex.ids[k]].load(std::memory_order_relaxed) == 1) {
                rimVertices.push_back(a);
                rimVertices.push_back(edgeIndex.ends[k]);
            }
    std::sort(rimVertices.begin(), rimVertices.end());
    rimVertices.erase(std::unique(rimVertices.begin(), rimVertices.end()), rimVertices.end());
    const double base = relief ? relief->baseHeight() : 0.0;
    std::vector<std::array<float, 3>> rimFoot(rimVertices.size());
    for (std::size_t r = 0; r < rimVertices.size(); ++r) {
        const QPointF &p = scene[rimVertices[r]];
        Vec3d foot;
        if (frame.canvasToWorld(p.x(), -p.y(), base, foot)) {
            const Vec3d rel = foot - out->anchor;
            rimFoot[r] = {float(rel.x), float(rel.y), float(rel.z)};
        } else {
            rimFoot[r].fill(std::numeric_limits<float>::quiet_NaN());
        }
    }
    const auto rimAt = [&](int v) {
        return std::size_t(std::lower_bound(rimVertices.cbegin(), rimVertices.cend(), v) -
                           rimVertices.cbegin());
    };
    // Seams (owner 2026-12-12): the vertices two leaves or more use. A leaf's frame, a
    // linearization about its center, puts its copy of such a vertex up to millimeters from its
    // neighbor's, and the bed cracked along their seam; each now has one place (seamPoints).
    std::vector<quint32> sharedIndex(std::size_t(vertexCount), kUnmapped);
    std::vector<quint32> firstLeaf(std::size_t(vertexCount), kUnmapped); // S5: its owner
    quint32 sharedCount = 0;
    for (std::size_t l = 0; l < leafRun.size(); ++l) {
        const LeafRun &run = runs[leafRun[l]];
        for (quint32 i = run.first; i < run.first + run.count; ++i)
            for (int v : fan[order[i]]) {
                quint32 &first = firstLeaf[std::size_t(v)];
                if (first == kUnmapped)
                    first = quint32(l);
                else if (first != quint32(l) && sharedIndex[std::size_t(v)] == kUnmapped)
                    sharedIndex[std::size_t(v)] = sharedCount++;
            }
    }
    // Rim walls: a rim vertex has its one place too, the bed's corner there and its walls' tops.
    for (const int v : rimVertices)
        if (sharedIndex[std::size_t(v)] == kUnmapped)
            sharedIndex[std::size_t(v)] = sharedCount++;
    // S5 (2026-12-13): the leaves' entries, bins and records are built across the pool below,
    // each leaf alone. A seam's one place is its first leaf's (the first using the vertex), by
    // that leaf's frame about the anchor, cast to float once: placed here first, so each leaf
    // reads its seams' places in any order.
    std::vector<std::array<float, 3>> sharedPoint(sharedCount);
    forEachLeafRange(out->leaves.size(), [&](std::size_t firstOfRange, std::size_t last) {
        for (std::size_t l = firstOfRange; l < last; ++l) {
            const MeshLocatorLeaf &leaf = out->leaves[l];
            const LeafRun &run = runs[leafRun[l]];
            const Vec3d rel = leaf.anchor - out->anchor;
            const std::array<double, 9> &m = leaf.toWorld;
            for (quint32 i = run.first; i < run.first + run.count; ++i)
                for (int v : fan[order[i]]) {
                    const quint32 shared = sharedIndex[std::size_t(v)];
                    if (shared == kUnmapped || firstLeaf[std::size_t(v)] != quint32(l))
                        continue;
                    const double lx = double(xy[std::size_t(v) * 2]) - leaf.centerX;
                    const double ly = double(xy[std::size_t(v) * 2 + 1]) - leaf.centerY;
                    const double lh = height[std::size_t(v)] - leaf.midHeight;
                    const Vec3d place = rel + Vec3d{m[0] * lx + m[3] * ly + m[6] * lh,
                                                    m[1] * lx + m[4] * ly + m[7] * lh,
                                                    m[2] * lx + m[5] * ly + m[8] * lh};
                    sharedPoint[shared] = {float(place.x), float(place.y), float(place.z)};
                }
        }
    });
    std::vector<quint32>().swap(firstLeaf);
    // S5: a leaf's walk, twice: first counting (its entries, seams with their slack, edges and
    // candidates), then, each leaf's place in the tables known (the counts before it), writing
    // there. The walk is the same both times, so are the local ids.
    std::vector<quint32> leafCandidates(out->leaves.size(), 0); // the first walk's
    std::vector<quint32> firstCandidate(out->leaves.size(), 0);
    std::vector<quint32> wallWords; // rim walls: the leaves' walls, two words each
    std::atomic<quint64> orderAreas{0};     // Step A: the bins' order's areas
    std::atomic<quint64> orderClipSides{0}; // and the sides they clipped
    const auto walkLeaf = [&](std::size_t l, LocalIds &localVertex, LocalIds &localEdge,
                              std::vector<std::vector<quint16>> &binLists, bool write) {
        MeshLocatorLeaf &leaf = out->leaves[l];
        const LeafRun &run = runs[leafRun[l]];
        // Slice D: a vertex's entry in the leaf (its next local id); S3 its topology id; S4 its
        // displayed height about the leaf's mid height, from which the bed's own depth draw
        // (mesh_bed.vert) places the entry.
        quint32 entries = 0;
        const auto addEntry = [&](int v) {
            const quint32 local = entries++;
            localVertex.insert(quint32(v), local);
            if (!write)
                return local;
            const std::size_t at = std::size_t(leaf.firstVertex) + local;
            out->leafVertexXY[at * 2] = xy[std::size_t(v) * 2];
            out->leafVertexXY[at * 2 + 1] = xy[std::size_t(v) * 2 + 1];
            vertexIds[at] = quint32(v);
            const float about = float(height[std::size_t(v)] - leaf.midHeight);
            std::memcpy(&heightWords[at], &about, sizeof(float));
            return local;
        };
        // Slice D: the leaf's records in the run's order (a candidate is its index in the run),
        // its vertex entries and its edge table, the ids local to the leaf. Seams: its shared
        // vertices' entries first, each with its one place. The slack: the farthest this leaf's
        // frame, its anchor a float about the locator's as the GPU has it (MeshPass), puts one
        // from the entry's own x or y.
        const Vec3d rel = leaf.anchor - out->anchor;
        const Vec3d anchorF{double(float(rel.x)), double(float(rel.y)), double(float(rel.z))};
        const std::array<double, 9> &back = leaf.fromWorld;
        double slack = 0.0;
        for (quint32 i = run.first; i < run.first + run.count; ++i)
            for (int v : fan[order[i]]) {
                const quint32 shared = sharedIndex[std::size_t(v)];
                if (shared == kUnmapped || localVertex.find(quint32(v)) != LocalIds::kNone)
                    continue;
                const quint32 seam = addEntry(v);
                const std::array<float, 3> &point = sharedPoint[shared];
                if (write) {
                    float *to = &out->seamPoints[(std::size_t(leaf.firstSeam) + seam) * 4];
                    to[0] = point[0];
                    to[1] = point[1];
                    to[2] = point[2];
                    to[3] = 0.0f;
                    continue;
                }
                const double lx = double(xy[std::size_t(v) * 2]) - leaf.centerX;
                const double ly = double(xy[std::size_t(v) * 2 + 1]) - leaf.centerY;
                const Vec3d d = Vec3d{point[0], point[1], point[2]} - anchorF;
                slack =
                    std::max({slack, std::abs(back[0] * d.x + back[1] * d.y + back[2] * d.z - lx),
                              std::abs(back[3] * d.x + back[4] * d.y + back[5] * d.z - ly)});
            }
        if (!write) {
            leaf.seamCount = entries;
            leaf.seamSlack = slack;
        }
        // The bins: each triangle in every bin its box, grown by the slack, touches.
        for (auto &list : binLists)
            list.clear();
        const double stepX = 2.0 * leaf.halfX / G;
        const double stepY = 2.0 * leaf.halfY / G;
        for (quint32 i = run.first; i < run.first + run.count; ++i) {
            const Box box = triangleBox(order[i]);
            const double grow = leaf.seamSlack;
            const int x0 = std::clamp(int((box.minX - grow - run.box.minX) / stepX), 0, G - 1);
            const int x1 = std::clamp(int((box.maxX + grow - run.box.minX) / stepX), 0, G - 1);
            const int y0 = std::clamp(int((box.minY - grow - run.box.minY) / stepY), 0, G - 1);
            const int y1 = std::clamp(int((box.maxY + grow - run.box.minY) / stepY), 0, G - 1);
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    binLists[std::size_t(y * G + x)].push_back(quint16(i - run.first));
        }
        // G-D2 (2026-12-16): each bin's candidates by the area of their triangle inside the
        // bin, the most first (ties in the leaf's order), so a pixel's search meets its
        // triangle soonest; the set is the same.
        if (write) {
            std::vector<std::pair<double, quint16>> byArea;
            quint64 areas = 0;
            quint64 sides = 0;
            for (std::size_t b = 0; b < binLists.size(); ++b) {
                std::vector<quint16> &list = binLists[b];
                if (list.size() < 2)
                    continue;
                const double x0 = run.box.minX + double(b % std::size_t(G)) * stepX;
                const double y0 = run.box.minY + double(b / std::size_t(G)) * stepY;
                byArea.clear();
                for (const quint16 local : list) {
                    const std::array<int, 3> &t = fan[order[run.first + local]];
                    byArea.emplace_back(-areaInRect(&xy[std::size_t(t[0]) * 2],
                                                    &xy[std::size_t(t[1]) * 2],
                                                    &xy[std::size_t(t[2]) * 2], x0, y0, x0 + stepX,
                                                    y0 + stepY, sides),
                                        local);
                }
                areas += list.size();
                std::sort(byArea.begin(), byArea.end());
                for (std::size_t k = 0; k < list.size(); ++k)
                    list[k] = byArea[k].second;
            }
            orderAreas += areas;
            orderClipSides += sides;
        }
        quint32 candidate = firstCandidate[l];
        for (std::size_t b = 0; b < binLists.size(); ++b) {
            const auto &list = binLists[b];
            if (write) {
                const std::size_t at = (std::size_t(leaf.firstBin) + b) * 2;
                out->bins[at] = candidate;
                out->bins[at + 1] = quint32(list.size());
                std::copy(list.cbegin(), list.cend(), out->candidates.begin() + candidate);
            }
            candidate += quint32(list.size());
        }
        if (!write)
            leafCandidates[l] = candidate;
        quint32 edges = 0;
        quint32 walls = 0;
        for (quint32 i = run.first; i < run.first + run.count; ++i) {
            const quint32 t = order[i];
            std::array<quint32, 3> lv{};
            std::array<quint32, 3> le{};
            std::array<quint32, 3> ge{}; // rim walls: each corner's opposite mesh edge
            for (std::size_t k = 0; k < 3; ++k) {
                const int v = fan[t][k];
                lv[k] = localVertex.find(quint32(v));
                if (lv[k] == LocalIds::kNone)
                    lv[k] = addEntry(v);
                const quint32 e = edgeAt(fan[t][(k + 1) % 3], fan[t][(k + 2) % 3]);
                ge[k] = e;
                if (e == kNoMeshEdge) {
                    le[k] = MeshLocatorSnapshot::kNoLocalEdge;
                    continue;
                }
                le[k] = localEdge.find(e);
                if (le[k] == LocalIds::kNone) {
                    le[k] = edges++;
                    localEdge.insert(e, le[k]);
                    if (write)
                        leafEdges[std::size_t(leaf.firstEdge) + le[k]] = e;
                }
            }
            // Rim walls: a wall for each rim edge, its ends in the triangle's order (the wall
            // faces out), both seam entries, and the cell; its feet, its ends' (both placed).
            for (std::size_t k = 0; k < 3; ++k) {
                if (ge[k] == kNoMeshEdge || edgeUses[ge[k]].load(std::memory_order_relaxed) != 1)
                    continue;
                const std::array<float, 3> &footA = rimFoot[rimAt(fan[t][(k + 1) % 3])];
                const std::array<float, 3> &footB = rimFoot[rimAt(fan[t][(k + 2) % 3])];
                if (!std::isfinite(footA[0]) || !std::isfinite(footB[0]))
                    continue;
                if (write) {
                    const std::size_t at = std::size_t(leaf.firstWallIndex) + walls;
                    wallWords[at * 2] = lv[(k + 1) % 3] | (lv[(k + 2) % 3] << 16);
                    wallWords[at * 2 + 1] = quint32(triCell[t]);
                    // Its bed side: the triangle's third vertex along cross(b - a, feet - tops),
                    // the corners by this leaf's frame (a whole cell from the wall: its
                    // millimeters do not turn the sign).
                    const auto placed = [&](int v) {
                        const std::array<double, 9> &m = leaf.toWorld;
                        const double lx = double(xy[std::size_t(v) * 2]) - leaf.centerX;
                        const double ly = double(xy[std::size_t(v) * 2 + 1]) - leaf.centerY;
                        const double lh = height[std::size_t(v)] - leaf.midHeight;
                        return rel + Vec3d{m[0] * lx + m[3] * ly + m[6] * lh,
                                           m[1] * lx + m[4] * ly + m[7] * lh,
                                           m[2] * lx + m[5] * ly + m[8] * lh};
                    };
                    const Vec3d a = placed(fan[t][(k + 1) % 3]);
                    const Vec3d b = placed(fan[t][(k + 2) % 3]);
                    const Vec3d feetSum{double(footA[0]) + double(footB[0]),
                                        double(footA[1]) + double(footB[1]),
                                        double(footA[2]) + double(footB[2])};
                    const Vec3d across = (b - a).cross(feetSum - (a + b));
                    const float side = across.dot(placed(fan[t][k]) - a) >= 0.0 ? 1.0f : -1.0f;
                    float *feet = &out->wallFeet[at * 8];
                    std::copy(footA.cbegin(), footA.cend(), feet);
                    feet[3] = side;
                    std::copy(footB.cbegin(), footB.cend(), feet + 4);
                    feet[7] = side;
                }
                ++walls;
            }
            if (write) {
                const std::size_t at = std::size_t(leaf.firstTriangle) + (i - run.first);
                quint32 *words = &out->triangleWords[at * MeshLocatorSnapshot::kWordsPerTriangle];
                words[0] = lv[0] | (lv[1] << 16);
                words[1] = lv[2] | (le[0] << 16);
                words[2] = le[1] | (le[2] << 16);
                words[3] = quint32(triCell[t]) | (quint32(diagonalMask[t]) << 24);
                recordTopology[at] = t;
            }
        }
        if (!write) {
            leaf.vertexCount = entries;
            leaf.edgeCount = edges;
            leaf.wallCount = walls;
        }
        localVertex.clear();
        localEdge.clear();
    };
    const auto walkLeaves = [&](bool write) {
        forEachLeafRange(out->leaves.size(), [&](std::size_t first, std::size_t last) {
            LocalIds localVertex;
            LocalIds localEdge;
            std::vector<std::vector<quint16>> binLists(std::size_t(G * G));
            for (std::size_t l = first; l < last; ++l)
                walkLeaf(l, localVertex, localEdge, binLists, write);
        });
    };
    walkLeaves(false);
    {
        // Each leaf's place in the tables: the counts of the leaves before it.
        quint32 records = 0;
        quint32 entries = 0;
        quint32 edges = 0;
        quint32 seams = 0;
        quint32 candidates = 0;
        quint32 walls = 0;
        for (std::size_t l = 0; l < out->leaves.size(); ++l) {
            MeshLocatorLeaf &leaf = out->leaves[l];
            leaf.firstTriangle = records;
            leaf.firstVertex = entries;
            leaf.firstEdge = edges;       // made absolute once the records are known
            leaf.firstVertexId = entries; // S3: likewise, after the edge tables
            leaf.firstHeight = entries;   // S4: likewise, after the vertex ids
            leaf.firstSeam = seams;
            leaf.firstWallIndex = walls; // rim walls
            leaf.firstWall = 2 * walls;  // likewise, after the heights
            leaf.firstBin = quint32(l * std::size_t(G * G));
            firstCandidate[l] = candidates;
            records += leaf.triangleCount;
            entries += leaf.vertexCount;
            edges += leaf.edgeCount;
            seams += leaf.seamCount;
            candidates += leafCandidates[l];
            walls += leaf.wallCount;
        }
        out->leafVertexXY.resize(std::size_t(entries) * 2);
        vertexIds.resize(entries);
        heightWords.resize(entries);
        out->seamPoints.resize(std::size_t(seams) * 4);
        out->bins.resize(out->leaves.size() * std::size_t(G * G) * 2);
        out->candidates.resize(candidates);
        out->triangleWords.resize(std::size_t(records) *
                                  std::size_t(MeshLocatorSnapshot::kWordsPerTriangle));
        recordTopology.resize(records);
        leafEdges.resize(edges);
        wallWords.resize(std::size_t(walls) * 2);
        out->wallFeet.resize(std::size_t(walls) * 8);
    }
    walkLeaves(true);
    out->orderAreas = orderAreas;
    out->orderClipSides = orderClipSides;
    // S4c: the leaves with a cell on the mesh's rim (an edge of theirs no other located triangle
    // has; a quad's diagonal is no mesh edge).
    std::vector<char> rim(out->leaves.size(), 0);
    for (std::size_t l = 0; l < out->leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = out->leaves[l];
        for (quint32 k = 0; k < leaf.edgeCount && !rim[l]; ++k)
            rim[l] = edgeUses[leafEdges[leaf.firstEdge + k]].load(std::memory_order_relaxed) == 1;
    }
    // Slice D: the tables' tail: the records' topology triangles, then the edge tables (the
    // leaves' firstEdge made absolute), S3 the vertex ids, S4 the displayed heights, the rim
    // walls; the pair textures' padding.
    const std::size_t records = recordTopology.size();
    out->leafTables = std::move(recordTopology);
    out->leafTables.insert(out->leafTables.end(), leafEdges.cbegin(), leafEdges.cend());
    out->leafTables.insert(out->leafTables.end(), vertexIds.cbegin(), vertexIds.cend()); // S3
    out->leafTables.insert(out->leafTables.end(), heightWords.cbegin(), heightWords.cend());
    out->leafTables.insert(out->leafTables.end(), wallWords.cbegin(), wallWords.cend());
    for (MeshLocatorLeaf &leaf : out->leaves) {
        leaf.firstEdge += quint32(records);
        leaf.firstVertexId += quint32(records + leafEdges.size());
        leaf.firstHeight += quint32(records + leafEdges.size() + vertexIds.size()); // S4
        leaf.firstWall +=
            quint32(records + leafEdges.size() + vertexIds.size() + heightWords.size());
    }
    if ((out->leafVertexXY.size() / 2) % 2 == 1) {
        out->leafVertexXY.push_back(0.0f);
        out->leafVertexXY.push_back(0.0f);
    }
    if (out->candidates.size() % 2 == 1)
        out->candidates.push_back(0);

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
    // S4c: the far grids, by the leaf grid's search, the tables' fifth section.
    std::vector<std::array<double, 2>> binOrigin(out->leaves.size());
    for (std::size_t l = 0; l < out->leaves.size(); ++l)
        binOrigin[l] = {runs[leafRun[l]].box.minX, runs[leafRun[l]].box.minY};
    buildFarGrids(*out, fan, xy, height, rim, binOrigin);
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
