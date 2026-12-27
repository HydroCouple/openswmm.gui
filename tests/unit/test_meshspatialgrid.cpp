/**
 * @file      test_meshspatialgrid.cpp
 * @brief     Unit tests for the CSR-backed MeshSpatialGrid spatial index.
 *
 * MeshSpatialGrid is the hot-path index that the QSG renderer (Pass 1 /
 * Pass 2) and the QPainter fallback both use to cull mesh triangles and
 * edges to the visible map extent. Its public contract:
 *
 *   - rebuild(bboxes) accepts a parallel-indexed vector of axis-aligned
 *     rects. Invalid rects keep their slot in the index space but are
 *     not inserted into any cell.
 *
 *   - query(rect) returns a CONSERVATIVE superset of the bbox indices
 *     whose bbox truly intersects \p rect. "Conservative" because two
 *     bboxes can share a grid cell without overlapping each other —
 *     the grid only rejects pairs whose bboxes share no cell at all.
 *     Indices are deduplicated and contain no invalid bboxes.
 *
 *   - Empty grid / empty query / outside-extent query all yield an
 *     empty vector.
 *
 * What we are NOT testing here:
 *
 *   - The exact cell-size heuristic (median * 16). That's an internal
 *     tuning choice, not part of the public contract — testing it would
 *     ossify the implementation.
 *
 *   - The avgPerCell reserve estimate. Same reason: it's a perf hint,
 *     not a correctness invariant. We do check that query() doesn't crash
 *     when the estimate is zero (empty / single-cell cases).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <gtest/gtest.h>

#include "layers/meshspatialgrid.h"

#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>

namespace
{

// Build N x N small boxes on a unit pitch. Box size is much smaller than
// the pitch, so the cell-size heuristic (median diagonal × 16) lands well
// below the extent — guaranteeing a multi-cell grid that exercises the
// CSR sweep / dedup path rather than degenerating to a 1×1 grid.
/**
 *
 * @brief Build row-major separated rectangles for CSR-grid completeness tests.
 * @param n Nonnegative boxes per axis with n*n representable in int/container sizes.
 * @param pitch Intended positive spacing in common fixture coordinate units, default 1.
 * @param boxSize Positive side length in those units, default .05; small relative to
 * pitch in the multi-cell cases.
 * @return Owned n*n rectangles anchored at (column*pitch,row*pitch), no validation
 * or production spatial-index mutation.
 *
 */
QVector<QRectF> makeGridOfSmallBoxes(int n, double pitch = 1.0, double boxSize = 0.05)
{
    QVector<QRectF> out;
    out.reserve(n * n);
    for (int r = 0; r < n; ++r)
        for (int c = 0; c < n; ++c)
            out.append(QRectF(QPointF(c * pitch, r * pitch), QSizeF(boxSize, boxSize)));
    return out;
}

// Brute-force "true intersection" set — the floor that query() must meet.
/**
 *
 * @brief Compute the exact Qt rectangle-intersection reference by linear scan.
 * @param bboxes Borrowed input rectangles in source index order.
 * @param q Borrowed query rectangle in matching coordinate units/frame.
 * @return Owned ascending indices whose rectangles are valid and intersects(q).
 * Ignores invalid entries; does not apply grid broadphase or modify inputs.
 *
 */
QVector<int> trueIntersections(const QVector<QRectF> &bboxes, const QRectF &q)
{
    QVector<int> out;
    for (int i = 0; i < bboxes.size(); ++i)
        if (bboxes[i].isValid() && bboxes[i].intersects(q))
            out.append(i);
    return out;
}

} // namespace

// ---------------------------------------------------------------------------
// 1. Empty-grid behavior — rebuild() on no bboxes leaves an empty grid;
//    query() returns an empty vector and does not crash.
// ---------------------------------------------------------------------------
TEST(MeshSpatialGrid, EmptyRebuildLeavesGridEmpty)
{
    MeshSpatialGrid g;
    g.rebuild({});
    EXPECT_TRUE(g.isEmpty());
    EXPECT_TRUE(g.query(QRectF(0, 0, 10, 10)).isEmpty());
}

TEST(MeshSpatialGrid, BoundedQueryReportsTruncationAndRecovers)
{
    MeshSpatialGrid grid;
    grid.rebuild(makeGridOfSmallBoxes(100));
    bool complete = true;
    const auto truncated = grid.query({0, 0, 100, 100}, 37, &complete);
    EXPECT_FALSE(complete);
    EXPECT_EQ(truncated.size(), 37);
    EXPECT_LE(truncated.capacity(), 37);
    const auto all = grid.query({0, 0, 100, 100}, 10000, &complete);
    EXPECT_TRUE(complete);
    EXPECT_EQ(all.size(), 10000);
    EXPECT_EQ(grid.query({0, 0, 100, 100}), all);
    EXPECT_TRUE(grid.query({0, 0, 100, 100}, 0, &complete).isEmpty());
    EXPECT_FALSE(complete);
    EXPECT_TRUE(grid.query({200, 200, 1, 1}, 0, &complete).isEmpty());
    EXPECT_TRUE(complete);
}

// ---------------------------------------------------------------------------
// 2. Single-bbox grid — the bbox should be returned by queries that overlap
//    it, and not by queries that don't.
// ---------------------------------------------------------------------------
TEST(MeshSpatialGrid, SingleBboxRoundTrip)
{
    MeshSpatialGrid g;
    g.rebuild({QRectF(QPointF(5, 5), QSizeF(2.0, 2.0))});

    EXPECT_FALSE(g.isEmpty());
    EXPECT_EQ(g.query(QRectF(0, 0, 10, 10)), (QVector<int>{0}));
    EXPECT_EQ(g.query(QRectF(5.5, 5.5, 0.1, 0.1)), (QVector<int>{0}));

    // A query rect outside the grid extent must not return anything.
    EXPECT_TRUE(g.query(QRectF(100, 100, 1, 1)).isEmpty());
}

// ---------------------------------------------------------------------------
// 3. Completeness — every bbox that truly intersects the query must be in
//    the result (the result may contain false positives from cell-sharing,
//    which is fine — the grid is a conservative filter).
//    Also asserts: no duplicates, no invalid-bbox indices.
// ---------------------------------------------------------------------------
TEST(MeshSpatialGrid, ResultIsCompleteSupersetWithoutDuplicates)
{
    const QVector<QRectF> bboxes = makeGridOfSmallBoxes(20); // 400 boxes
    MeshSpatialGrid g;
    g.rebuild(bboxes);

    const QVector<QRectF> queries = {
        QRectF(0.0, 0.0, 0.1, 0.1),   // tiny — picks up bbox 0 only
        QRectF(4.5, 4.5, 1.0, 1.0),   // straddles a 2x2 chunk
        QRectF(0.0, 0.0, 20.0, 20.0), // entire extent
        QRectF(2.5, 7.0, 3.0, 1.0),   // wide horizontal stripe
        QRectF(-5.0, -5.0, 4.0, 4.0), // entirely outside the extent
        QRectF(19.9, 19.9, 0.2, 0.2), // last-cell corner
    };

    for (const QRectF &q : queries) {
        const QVector<int> hits = g.query(q);
        const QVector<int> mustContain = trueIntersections(bboxes, q);

        // a) Every truly-intersecting bbox is present.
        for (int idx : mustContain) {
            EXPECT_NE(std::find(hits.begin(), hits.end(), idx), hits.end())
                << "Missing intersecting bbox " << idx << " for query (" << q.x() << ", " << q.y()
                << ", " << q.width() << " x " << q.height() << ")";
        }

        // b) No duplicates — dedup is part of the contract.
        QSet<int> uniqueHits;
        for (int idx : hits) {
            EXPECT_FALSE(uniqueHits.contains(idx)) << "Duplicate index " << idx;
            uniqueHits.insert(idx);
            // c) Indices are always valid bbox positions.
            ASSERT_GE(idx, 0);
            ASSERT_LT(idx, bboxes.size());
        }
    }
}

// ---------------------------------------------------------------------------
// 4. Multi-cell bbox — a single bbox that's large enough to span many cells
//    must still be reported exactly once. This exercises the epoch-stamped
//    dedup in query() (a CSR cell sweep visits the huge bbox in each cell
//    it occupies, and dedup must collapse those visits to one entry).
// ---------------------------------------------------------------------------
TEST(MeshSpatialGrid, BboxSpanningManyCellsDedupedToOnce)
{
    // Many tiny bboxes pin the cell-size heuristic to a small value, then
    // one giant bbox lands in every cell.
    QVector<QRectF> bboxes;
    for (int i = 0; i < 50; ++i)
        bboxes.append(QRectF(QPointF(i * 1.0, 0.0), QSizeF(0.05, 0.05)));
    const int hugeIdx = bboxes.size();
    bboxes.append(QRectF(QPointF(0.0, -10.0), QSizeF(60.0, 30.0)));

    MeshSpatialGrid g;
    g.rebuild(bboxes);

    const QVector<int> hits = g.query(QRectF(20.0, -5.0, 5.0, 10.0));
    int hugeCount = 0;
    for (int idx : hits)
        if (idx == hugeIdx)
            ++hugeCount;
    EXPECT_EQ(hugeCount, 1) << "Multi-cell bbox must be deduped to one entry";

    // The huge bbox truly intersects the query, so it must be present.
    EXPECT_NE(std::find(hits.begin(), hits.end(), hugeIdx), hits.end());
}

// ---------------------------------------------------------------------------
// 5. Invalid bboxes — null / negative-size rects keep their index slot
//    (so callers can still address tris[i] in parallel arrays) but are
//    never inserted into any cell and never appear in any query result.
// ---------------------------------------------------------------------------
TEST(MeshSpatialGrid, InvalidBboxesAreIgnoredButPreserveIndexing)
{
    QVector<QRectF> bboxes;
    bboxes.append(QRectF(QPointF(0, 0), QSizeF(1, 1)));   // 0 — valid
    bboxes.append(QRectF(QPointF(1, 0), QSizeF(-1, -1))); // 1 — negative size
    bboxes.append(QRectF(QPointF(2, 0),                   // 2 — non-finite
                         QSizeF(std::nan(""), 1)));
    bboxes.append(QRectF(QPointF(3, 0), QSizeF(1, 1))); // 3 — valid

    MeshSpatialGrid g;
    g.rebuild(bboxes);

    QVector<int> hits = g.query(QRectF(-1, -1, 6, 4));
    std::sort(hits.begin(), hits.end());
    EXPECT_EQ(hits, (QVector<int>{0, 3}));
}

// ---------------------------------------------------------------------------
// 5b. Degenerate (zero-area) bboxes are legitimate members: an axis-aligned
//     mesh edge — the common case along the outer boundary of a generated
//     rectangular mesh — has a zero-width or zero-height bbox. Dropping
//     them made the outermost boundary edges unrenderable and unpickable.
// ---------------------------------------------------------------------------
TEST(MeshSpatialGrid, DegenerateAxisAlignedBboxesAreIndexed)
{
    QVector<QRectF> bboxes;
    bboxes.append(QRectF(QPointF(0, 0), QPointF(4, 0))); // 0 — horizontal edge
    bboxes.append(QRectF(QPointF(0, 0), QPointF(0, 4))); // 1 — vertical edge
    bboxes.append(QRectF(QPointF(1, 1), QSizeF(1, 1)));  // 2 — interior box

    MeshSpatialGrid g;
    g.rebuild(bboxes);

    QVector<int> all = g.query(QRectF(-1, -1, 6, 6));
    std::sort(all.begin(), all.end());
    EXPECT_EQ(all, (QVector<int>{0, 1, 2}));

    // A query hugging just the horizontal boundary edge still finds it
    // (the result is a cell-level candidate superset, so other members
    // sharing the cell may legitimately appear too).
    QVector<int> h = g.query(QRectF(2.0, -0.1, 1.0, 0.2));
    EXPECT_TRUE(h.contains(0));

    // A degenerate (zero-area) QUERY along the vertical edge finds it too —
    // point/segment picks must not be discarded by QRectF::isEmpty().
    QVector<int> v = g.query(QRectF(QPointF(0, 1), QPointF(0, 2)));
    EXPECT_TRUE(v.contains(1));
}

// ---------------------------------------------------------------------------
// 6. Rebuild idempotency — a second rebuild() with a new bbox set must
//    fully replace the previous state, with no leftover cell contents.
// ---------------------------------------------------------------------------
TEST(MeshSpatialGrid, SecondRebuildReplacesFirstBuild)
{
    MeshSpatialGrid g;
    g.rebuild({QRectF(0, 0, 1, 1), QRectF(2, 2, 1, 1)});
    EXPECT_EQ(g.query(QRectF(-1, -1, 5, 5)).size(), 2);

    g.rebuild({QRectF(100, 100, 1, 1)});
    EXPECT_EQ(g.query(QRectF(99, 99, 3, 3)), (QVector<int>{0}));
    EXPECT_TRUE(g.query(QRectF(-1, -1, 5, 5)).isEmpty());
}

// ---------------------------------------------------------------------------
// 7. Repeated queries on the same grid — the epoch counter must advance
//    correctly across many calls. Two distinct queries alternating must
//    keep producing the same answer; this catches "seen" state from one
//    query leaking into the next.
// ---------------------------------------------------------------------------
TEST(MeshSpatialGrid, RepeatedQueriesDoNotLeakSeenState)
{
    const QVector<QRectF> bboxes = makeGridOfSmallBoxes(20);
    MeshSpatialGrid g;
    g.rebuild(bboxes);

    // Two queries that hit very different parts of the grid.
    const QRectF qA(0.0, 0.0, 1.0, 1.0);
    const QRectF qB(18.0, 18.0, 1.0, 1.0);

    QVector<int> baseA = g.query(qA);
    QVector<int> baseB = g.query(qB);
    std::sort(baseA.begin(), baseA.end());
    std::sort(baseB.begin(), baseB.end());

    // baseA and baseB must not be identical — that would mean the index
    // returns the same set everywhere, which would defeat the test.
    ASSERT_NE(baseA, baseB) << "Test fixture is degenerate (single-cell grid?) — A and B "
                               "produced the same result";

    for (int iter = 0; iter < 200; ++iter) {
        QVector<int> a = g.query(qA), b = g.query(qB);
        std::sort(a.begin(), a.end());
        std::sort(b.begin(), b.end());
        EXPECT_EQ(a, baseA) << "Result for qA drifted at iter=" << iter;
        EXPECT_EQ(b, baseB) << "Result for qB drifted at iter=" << iter;
    }
}

// ---------------------------------------------------------------------------
// 8. Invalid query rect — query() must return an empty vector for
//    negative-size and non-finite rects. Zero-size (point) queries are
//    legitimate picks and DO hit — see DegenerateAxisAlignedBboxesAreIndexed.
// ---------------------------------------------------------------------------
TEST(MeshSpatialGrid, InvalidQueryReturnsEmpty)
{
    MeshSpatialGrid g;
    g.rebuild(makeGridOfSmallBoxes(4));

    EXPECT_TRUE(g.query(QRectF(0, 0, -1, -1)).isEmpty()); // negative-size
    EXPECT_TRUE(g.query(QRectF(QPointF(0, 0), QSizeF(std::nan(""), 1))).isEmpty());
    // A point query inside an indexed box hits it.
    EXPECT_FALSE(g.query(QRectF(0.5, 0.5, 0, 0)).isEmpty());
}

// ---------------------------------------------------------------------------
// 9. clear() resets — after clear(), the grid behaves as if freshly built
//    from an empty set; a subsequent rebuild() must work normally.
// ---------------------------------------------------------------------------
TEST(MeshSpatialGrid, ClearResetsGrid)
{
    MeshSpatialGrid g;
    g.rebuild(makeGridOfSmallBoxes(5));
    EXPECT_FALSE(g.isEmpty());

    g.clear();
    EXPECT_TRUE(g.isEmpty());
    EXPECT_TRUE(g.query(QRectF(0, 0, 10, 10)).isEmpty());

    g.rebuild({QRectF(0, 0, 1, 1)});
    EXPECT_EQ(g.query(QRectF(-1, -1, 3, 3)), (QVector<int>{0}));
}

// ---------------------------------------------------------------------------
// candidatesAtPoint() — the allocation-free single-cell lookup used for point
// location (SWMM2DMeshLayer::locateTriangleAt / SWMM2DResultsLayer::pickCellAt).
//
// The contract those callers depend on: the slice for a point's cell contains
// EVERY bbox registered in that cell, which is guaranteed to include any bbox
// that contains the point. So a barycentric/containment test over the slice
// never misses the true container.
// ---------------------------------------------------------------------------
namespace
{
// Materialize the candidate slice into a vector for easy assertions.
/**
 *
 * @brief Copy the production point-query candidate slice for assertions.
 * @param g Borrowed spatial index, whose returned slice is used synchronously.
 * @param x Query x in the index's coordinate units/frame.
 * @param y Query y in the same units/frame.
 * @return Owned candidate IDs preserving slice order, possibly empty. Candidates
 * still require exact containment tests; does not mutate/rebuild g or retain pointers.
 *
 */
QVector<int> candidatesAt(const MeshSpatialGrid &g, double x, double y)
{
    const int *b = nullptr, *e = nullptr;
    g.candidatesAtPoint(x, y, b, e);
    QVector<int> out;
    for (const int *p = b; p < e; ++p)
        out.append(*p);
    return out;
}
} // namespace

// 10. Empty / unbuilt grid yields an empty range (begin == end == nullptr),
//     so callers fall back to the linear scan.
TEST(MeshSpatialGrid, CandidatesEmptyGridYieldsEmptyRange)
{
    MeshSpatialGrid g;
    int dummy = 0;
    const int *b = &dummy, *e = &dummy;
    g.candidatesAtPoint(0.5, 0.5, b, e);
    EXPECT_EQ(b, nullptr);
    EXPECT_EQ(e, nullptr);
}

// 11. Completeness: every box's own centroid lands in a cell whose candidate
//     slice contains that box. This is the exact property point-location relies
//     on (the containing triangle is always among the candidates).
TEST(MeshSpatialGrid, CandidatesContainBoxAtItsCentroid)
{
    const auto boxes = makeGridOfSmallBoxes(6);
    MeshSpatialGrid g;
    g.rebuild(boxes);
    for (int i = 0; i < boxes.size(); ++i) {
        const QPointF c = boxes[i].center();
        const QVector<int> cand = candidatesAt(g, c.x(), c.y());
        EXPECT_TRUE(cand.contains(i))
            << "box " << i << " missing from the candidates of its own cell";
    }
}

// 12. Strong guarantee on overlapping boxes: at any sampled point, every box
//     that truly contains the point is present in the candidate slice.
TEST(MeshSpatialGrid, CandidatesSupersetOfTrueContainers)
{
    QVector<QRectF> boxes;
    for (int i = 0; i < 50; ++i)
        boxes.append(QRectF(i * 0.5, (i % 7) * 0.5, 1.3, 1.1)); // overlapping
    MeshSpatialGrid g;
    g.rebuild(boxes);

    // Deterministic, edge-avoiding sample lattice (no RNG → reproducible).
    for (double x = -0.5; x < 26.0; x += 0.37) {
        for (double y = -0.5; y < 5.0; y += 0.31) {
            const QVector<int> cand = candidatesAt(g, x, y);
            const QSet<int> candSet(cand.begin(), cand.end());
            for (int i = 0; i < boxes.size(); ++i) {
                if (boxes[i].contains(QPointF(x, y)))
                    EXPECT_TRUE(candSet.contains(i))
                        << "box " << i << " contains (" << x << "," << y
                        << ") but is absent from its cell candidates";
            }
        }
    }
}

// 13. Off-extent point clamps to a border cell and returns a valid, in-bounds
//     slice (never an out-of-range pointer) — the caller's containment test
//     then rejects every candidate, resolving to "not found".
TEST(MeshSpatialGrid, CandidatesOffExtentClampInBounds)
{
    const auto boxes = makeGridOfSmallBoxes(4);
    MeshSpatialGrid g;
    g.rebuild(boxes);

    const int *b = nullptr, *e = nullptr;
    g.candidatesAtPoint(-1000.0, -1000.0, b, e); // far outside the extent
    ASSERT_LE(b, e);
    const int *base = g.cellIndices.constData();
    EXPECT_GE(b, base);
    EXPECT_LE(e, base + g.cellIndices.size());
}

// 14. Non-finite coordinates yield an empty range (deterministic, no UB from
//     int(NaN)).
TEST(MeshSpatialGrid, CandidatesNonFinitePointYieldsEmptyRange)
{
    MeshSpatialGrid g;
    g.rebuild(makeGridOfSmallBoxes(4));

    int dummy = 0;
    const int *b = &dummy, *e = &dummy;
    g.candidatesAtPoint(std::nan(""), 0.5, b, e);
    EXPECT_EQ(b, nullptr);
    EXPECT_EQ(e, nullptr);

    b = &dummy;
    e = &dummy;
    g.candidatesAtPoint(0.5, std::numeric_limits<double>::infinity(), b, e);
    EXPECT_EQ(b, nullptr);
    EXPECT_EQ(e, nullptr);
}

// 16. Owner 2026-12-11 (the 3D view locked up zooming out over the Bellinge mesh): the mesh bed
//     under a ray is found by a point query per march step (SWMM2DResultsLayer::pickCellAt), so
//     a grid built for point queries (cells two diagonals wide) must keep a cell's candidate
//     slice to a few triangles, not the thousand the default sixteen-diagonal cell holds. A
//     250 x 250 quad mesh of 10 m cells, two triangles a quad: at most 64 candidates at any
//     point, the point's own two among them.
TEST(MeshSpatialGrid, PointQueryOverAQuadMeshVisitsFewCandidates)
{
    constexpr int kSide = 250;
    constexpr double kCell = 10.0;
    QVector<QRectF> boxes;
    boxes.reserve(2 * kSide * kSide);
    for (int j = 0; j < kSide; ++j)
        for (int i = 0; i < kSide; ++i) {
            const QRectF quad(QPointF(i * kCell, j * kCell), QSizeF(kCell, kCell));
            boxes.append(quad); // the two triangles of a quad share its bbox
            boxes.append(quad);
        }
    MeshSpatialGrid g;
    g.rebuild(boxes, 2.0);
    ASSERT_FALSE(g.isEmpty());
    int worst = 0;
    for (double x = 3.7; x < kSide * kCell; x += 97.3)
        for (double y = 5.1; y < kSide * kCell; y += 89.7) {
            const int *b = nullptr;
            const int *e = nullptr;
            g.candidatesAtPoint(x, y, b, e);
            const int quad = int(y / kCell) * kSide + int(x / kCell);
            EXPECT_NE(std::find(b, e, 2 * quad), e) << "(" << x << "," << y << ")";
            EXPECT_NE(std::find(b, e, 2 * quad + 1), e) << "(" << x << "," << y << ")";
            worst = std::max(worst, int(e - b));
        }
    EXPECT_LE(worst, 64) << "a point query scans " << worst << " candidate triangles";
}

// 17. CI 2026-12-25 (Select by Location crashed on Linux): model nodes padded by 1e-9 ask for
//     about 3e9 x 8e8 cells, more than an int holds. x86 turns that into a negative count
//     (Apple Silicon saturates), so the cap was skipped and the offsets overflowed. The second
//     case is one row of points, which the cap alone left far above 1024 x 1024 cells.
TEST(MeshSpatialGrid, TinyBboxesFarApartStayWithinTheCellCap)
{
    constexpr double e = 1e-9;
    for (const double y : {800.0, 0.0}) {
        QVector<QRectF> boxes;
        for (const QPointF &p : {QPointF(0, 0), QPointF(1000, 0), QPointF(2000, y), QPointF(3000, 0)})
            boxes.append(QRectF(p, p).adjusted(-e, -e, e, e));
        MeshSpatialGrid g;
        g.rebuild(boxes);
        ASSERT_FALSE(g.isEmpty());
        EXPECT_LE(qint64(g.cols) * g.rows, qint64(2) * 1024 * 1024);
        const QVector<int> hits = g.query(QRectF(1999.0, y - 1.0, 2.0, 2.0));
        EXPECT_TRUE(hits.contains(2)) << "y " << y;
        EXPECT_FALSE(hits.contains(0)) << "y " << y;
    }
}
