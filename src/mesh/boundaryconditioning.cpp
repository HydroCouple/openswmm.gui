/**
 * @file      boundaryconditioning.cpp
 * @brief     Condition a meshing region (domain minus building holes) to the minimum cell size
 *            before it reaches the triangulation, so footprint detail that adds no shape cannot
 *            force tiny cells (MESH_REGIONAL_TRIQUAD_PLAN D-R3).
 * @license   GPL-3.0-or-later
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "mesh/boundaryconditioning.h"

#include <QElapsedTimer>
#include <QVector>
#include <QtConcurrent/QtConcurrentMap>
#include <ogr_geometry.h>

#include <cmath>
#include <algorithm>
#include <limits>
#include <memory>
#include <numeric>
#include <tuple>
#include <vector>

namespace mesh
{

namespace
{

using GeomPtr = std::unique_ptr<OGRGeometry, void (*)(OGRGeometry *)>;
/**
 * @brief Wrap a transferred OGR geometry pointer in factory-deleting unique ownership.
 * @param[in] g Optional geometry pointer whose ownership transfers to the returned guard; caller
 * must not separately destroy it unless released from the guard.
 * @return Owning unique_ptr with OGRGeometryFactory::destroyGeometry deleter, empty for null. No
 * clone, geometry validation/mutation, file IO or shared ownership; deterministic scoped
 * cleanup.
 */
GeomPtr own(OGRGeometry *g)
{
    return GeomPtr(g, [](OGRGeometry *p) { OGRGeometryFactory::destroyGeometry(p); });
}

/**
 * @brief Compute a planar GEOS buffer using fixed mitred-join parameters.
 * @param[in] g Required borrowed valid geometry, unchanged; finite representable planar
 * coordinates expected.
 * @param[in] distance Finite signed offset in coordinate units, positive expands/negative
 * erodes.
 * @return New caller-owned OGR geometry or null on GEOS failure; empty/nonpolygonal results are
 * possible and caller validates them. Destroy via factory. Uses mitre limit 2, quadrant segments
 * 2, no SRS/unit conversion, input retention or file/engine update.
 */
OGRGeometry *mitredBuffer(const OGRGeometry *g, double distance)
{
    // A mitre limit of 2 keeps 90-degree corners square (ratio sqrt(2)) and
    // bevels only acute spikes.
    const char *const options[] = {"JOIN_STYLE=MITRE", "MITRE_LIMIT=2", "QUADRANT_SEGMENTS=2",
                                   nullptr};
    return g->BufferEx(distance, const_cast<char **>(options));
}

/**
 * @brief Check only whether an OGR geometry's flattened type is polygon or multipolygon.
 * @param[in] g Required nonnull borrowed geometry, unchanged.
 * @return True for those types, false otherwise. Does not inspect emptiness, coordinate
 * dimensions, validity or finite values; constant read-only query, no allocation or ownership
 * transfer.
 */
bool polygonal(const OGRGeometry *g)
{
    const auto t = wkbFlatten(g->getGeometryType());
    return t == wkbPolygon || t == wkbMultiPolygon;
}

// Drop ring vertices closer than minEdge to the previous kept vertex (the
// short bevel and junction segments buffering leaves behind). A ring left
// with fewer than three distinct points is reported as collapsed.
/**
 * @brief Greedily remove short xy ring segments while retaining a closed three-corner minimum.
 * @param[in,out] ring Required borrowed mutable closed ring. Input with <4 stored points
 * refuses; otherwise writes replacement xy points only after >=3 kept corners remain. Checked
 * false leaves original.
 * @param[in] minEdge Finite positive target minimum edge length in coordinate units, unchecked.
 * @return True after writing closed kept sequence, false for collapsed/insufficient ring.
 * Consecutive points below threshold are dropped; seam removes trailing corners only while >3
 * remain, so a final three-corner ring can retain a short edge. Does not preserve/validate z
 * semantics, topology or all-edge minimum, allocates kept points, no external ownership
 * retention or engine/file changes.
 */
bool collapseShortEdges(OGRLinearRing *ring, double minEdge)
{
    const int n = ring->getNumPoints();
    if (n < 4)
        return false;
    std::vector<OGRRawPoint> kept;
    kept.reserve(n);
    kept.push_back({ring->getX(0), ring->getY(0)});
    for (int i = 1; i < n - 1; ++i) {
        const OGRRawPoint q{ring->getX(i), ring->getY(i)};
        if (std::hypot(q.x - kept.back().x, q.y - kept.back().y) >= minEdge)
            kept.push_back(q);
    }
    // The closing edge back to the first vertex obeys the same rule.
    while (kept.size() > 3 &&
           std::hypot(kept.back().x - kept.front().x, kept.back().y - kept.front().y) < minEdge)
        kept.pop_back();
    if (kept.size() < 3)
        return false;
    kept.push_back(kept.front());
    ring->setPoints(int(kept.size()), kept.data());
    return true;
}

// A ring is simple when the polygon it alone bounds is valid.
/**
 * @brief Ask OGR/GEOS whether a temporary polygon consisting only of one ring is valid.
 * @param[in] ring Required borrowed closed ring, unchanged and cloned by addRing().
 * @return OGR IsValid result. This checks the isolated ring, not relationships to other polygon
 * holes/ exteriors, and can emit GDAL diagnostics. Owns temporary geometry storage, retains no
 * input pointer.
 */
bool simpleRing(const OGRLinearRing *ring)
{
    OGRPolygon alone;
    alone.addRing(ring);
    return alone.IsValid();
}

// Collapse each ring on its own, keeping the original ring wherever the
// collapsed one is not simple. After opening, rings are at least a gap
// apart, so a ring that stays simple cannot reach its neighbors.
/**
 * @brief Return a polygon copy with per-ring short-edge collapse and isolated-ring validity
 * guards.
 * @param[in] poly Required borrowed nonempty valid polygon with an exterior ring, unchanged.
 * @param[in] minEdge Finite positive collapse target in planar units, unchecked.
 * @return Caller-owned new polygon, null when exterior collapses below three kept corners.
 * Non-simple collapsed rings revert to original clones; collapsed interior rings are omitted.
 * Individual validity does not certify whole polygon/hole relationships and no final MakeValid
 * is run. xy geometry/attributes beyond explicitly copied rings are not guaranteed preserved.
 * Allocates clones/output, destroys temporary rings through scoped ownership, retains no source
 * pointer; caller factory-destroys returned geometry.
 */
OGRPolygon *collapsePolygon(const OGRPolygon *poly, double minEdge)
{
    auto out = std::make_unique<OGRPolygon>();
    auto ext = std::unique_ptr<OGRLinearRing>(poly->getExteriorRing()->clone());
    if (!collapseShortEdges(ext.get(), minEdge))
        return nullptr;
    if (!simpleRing(ext.get()))
        ext.reset(poly->getExteriorRing()->clone());
    out->addRingDirectly(ext.release());
    for (int i = 0; i < poly->getNumInteriorRings(); ++i) {
        auto hole = std::unique_ptr<OGRLinearRing>(poly->getInteriorRing(i)->clone());
        if (!collapseShortEdges(hole.get(), minEdge))
            continue; // collapsed to nothing: dropped
        if (!simpleRing(hole.get()))
            hole.reset(poly->getInteriorRing(i)->clone());
        out->addRingDirectly(hole.release());
    }
    return out.release();
}

/**
 * @brief Collapse short edges in one polygon or every member of a multipolygon.
 * @param[in] g Required borrowed valid nonempty polygon/multipolygon, unchanged; other types
 * unsupported.
 * @param[in] minEdge Finite positive planar-unit threshold, forwarded unchanged.
 * @return New factory-destroyable caller-owned geometry or null if single exterior/all members
 * collapse. Multipolygon members whose collapse fails are dropped, whereas caller finish() may
 * retain the whole prior geometry when returned null. No final whole-geometry validity
 * certification, source mutation, file IO or borrowed-pointer retention; allocates independent
 * polygon/ring storage.
 */
OGRGeometry *collapseAll(const OGRGeometry *g, double minEdge)
{
    if (wkbFlatten(g->getGeometryType()) == wkbPolygon)
        return collapsePolygon(g->toPolygon(), minEdge);
    auto out = std::make_unique<OGRMultiPolygon>();
    for (const OGRPolygon *poly : *g->toMultiPolygon())
        if (OGRPolygon *c = collapsePolygon(poly, minEdge))
            out->addGeometryDirectly(c);
    return out->IsEmpty() ? nullptr : out.release();
}

} // namespace

void measurePolygonal(const OGRGeometry *g, int *polygons, int *holes, qint64 *vertices,
                      double *area, double shortEdge, qint64 *shortEdges)
{
    int p = 0, h = 0;
    qint64 v = 0, s = 0;
    double a = 0.0;
    auto ring = [&](const OGRLinearRing *r) {
        if (!r)
            return;
        v += r->getNumPoints();
        for (int i = 1; i < r->getNumPoints(); ++i)
            if (std::hypot(r->getX(i) - r->getX(i - 1), r->getY(i) - r->getY(i - 1)) < shortEdge)
                ++s;
    };
    auto onePolygon = [&](const OGRPolygon *poly) {
        if (!poly || poly->IsEmpty())
            return;
        ++p;
        a += poly->get_Area();
        ring(poly->getExteriorRing());
        for (int i = 0; i < poly->getNumInteriorRings(); ++i) {
            ++h;
            ring(poly->getInteriorRing(i));
        }
    };
    if (g) {
        const auto t = wkbFlatten(g->getGeometryType());
        if (t == wkbPolygon)
            onePolygon(g->toPolygon());
        else if (t == wkbMultiPolygon)
            for (const OGRPolygon *poly : *g->toMultiPolygon())
                onePolygon(poly);
    }
    if (polygons)
        *polygons = p;
    if (holes)
        *holes = h;
    if (vertices)
        *vertices = v;
    if (area)
        *area = a;
    if (shortEdges)
        *shortEdges = s;
}

namespace
{

// Closing then opening at gap/2: exact and local (reach about 2 gaps), so
// it can run on tiles with a margin and agree across their seams.
/**
 * @brief Apply mitred dilation/erosion closing then erosion/dilation opening at half-gap radius.
 * @param[in] region Required borrowed valid polygonal planar geometry, unchanged.
 * @param[in] gap Finite strictly positive feature scale in coordinate units, unchecked
 * internally.
 * @return Caller-owned nonempty polygon/multipolygon after four buffers, null on a checked
 * failed buffer, final empty result or final nonpolygonal type. Intermediate geometries are
 * scoped/destroyed; no final simplification, short-edge collapse, topology-proof, unit
 * conversion or source mutation.
 */
OGRGeometry *morphology(const OGRGeometry *region, double gap)
{
    const double r = 0.5 * gap;
    // Closing: thin holes and building protrusions disappear.
    GeomPtr grown = own(mitredBuffer(region, r));
    if (!grown)
        return nullptr;
    GeomPtr closed = own(mitredBuffer(grown.get(), -r));
    grown.reset();
    if (!closed)
        return nullptr;
    // Opening: narrow passages between obstacles close up.
    GeomPtr shrunk = own(mitredBuffer(closed.get(), -r));
    closed.reset();
    if (!shrunk)
        return nullptr;
    GeomPtr opened = own(mitredBuffer(shrunk.get(), r));
    shrunk.reset();
    if (!opened || opened->IsEmpty() || !polygonal(opened.get()))
        return nullptr;
    return opened.release();
}

// Simplify and collapse short edges: ring-wide, so run once on the whole
// region (tiles would disagree at their seams). Takes ownership of result.
/**
 * @brief Consume an owned conditioned region and optionally replace it with simplified/collapsed
 * geometry.
 * @param[in] result Required nonnull caller-owned polygon/multipolygon; ownership transfers to
 * this call and remains transferred even when replacements occur. Never separately destroy the
 * old pointer afterward.
 * @param[in] gap Finite positive short-edge collapse threshold in planar units.
 * @param[in] simplifyTolerance Finite positive simplification tolerance, nonpositive skips
 * simplification.
 * @return Caller-owned retained/replacement geometry, factory-destroyable. Accepts nonempty
 * polygonal SimplifyPreserveTopology output, otherwise destroys rejected output and keeps prior
 * region. Then uses collapseAll output when nonnull; no whole-polygon validity
 * recheck/MakeValid, report, cancellation or exception rollback. Replaced input is destroyed, no
 * source/project/file state retained.
 */
OGRGeometry *finish(OGRGeometry *result, double gap, double simplifyTolerance)
{
    if (simplifyTolerance > 0.0) {
        if (OGRGeometry *simple = result->SimplifyPreserveTopology(simplifyTolerance);
            simple && !simple->IsEmpty() && polygonal(simple)) {
            OGRGeometryFactory::destroyGeometry(result);
            result = simple;
        } else if (simple) {
            OGRGeometryFactory::destroyGeometry(simple);
        }
    }
    // Buffering leaves short bevel and junction segments; drop them so the
    // conditioned outline does not force the small cells it set out to remove.
    if (OGRGeometry *collapsed = collapseAll(result, gap)) {
        OGRGeometryFactory::destroyGeometry(result);
        result = collapsed;
    }
    return result;
}

/**
 * @brief Construct a closed axis-aligned planar OGR polygon value.
 * @param[in] x0 Finite first/lower x coordinate in common planar units.
 * @param[in] y0 Finite first/lower y coordinate.
 * @param[in] x1 Finite opposite/upper x coordinate, normally greater than x0.
 * @param[in] y1 Finite opposite/upper y coordinate, normally greater than y0.
 * @return Owning polygon value with five stored points including closure; no normalization, SRS
 * tagging, finite/degeneracy validation or external ownership retention. Internal ring storage
 * can allocate.
 */
OGRPolygon rectangle(double x0, double y0, double x1, double y1)
{
    OGRLinearRing ring;
    ring.addPoint(x0, y0);
    ring.addPoint(x1, y0);
    ring.addPoint(x1, y1);
    ring.addPoint(x0, y1);
    ring.addPoint(x0, y0);
    OGRPolygon poly;
    poly.addRing(&ring);
    return poly;
}

/**
 * @brief Clone polygonal components recursively into a borrowed multipolygon accumulator.
 * @param[in] g Optional borrowed geometry, unchanged; null/nonpolygonal noncollection types are
 * ignored.
 * @param[in,out] out Required nonnull mutable multipolygon. Polygon components are cloned by
 * addGeometry(), including nested collections/multipolygons; caller owns existing/new member
 * storage.
 * @note Does not transfer input ownership, union/validate components, copy nonpolygonal features
 * or check addGeometry return codes. Can allocate/recurse, no file/engine changes or
 * input-pointer retention.
 */
void appendPolygons(const OGRGeometry *g, OGRMultiPolygon *out)
{
    if (!g)
        return;
    const auto t = wkbFlatten(g->getGeometryType());
    if (t == wkbPolygon)
        out->addGeometry(g);
    else if (t == wkbMultiPolygon || t == wkbGeometryCollection)
        for (const OGRGeometry *part : *g->toGeometryCollection())
            appendPolygons(part, out);
}

/**
 * @brief Find pinches, places where an outline comes back close to itself.
 * @param[in] g Required borrowed polygon or multipolygon, unchanged.
 * @param[in] limit Finite positive distance below which a ring vertex and a segment that does not
 * touch it pinch.
 * @param[in] minArc A segment on the vertex's own ring counts only when it lies more than this far
 * along the ring, so the edges around a corner never do.
 * @return One point per pinch, midway between the vertex and the nearest point of the segment,
 * narrowest first; a pinch closer than \p limit to one already kept is dropped.
 */
std::vector<OGRRawPoint> findPinches(const OGRGeometry *g, double limit, double minArc)
{
    struct Ring {
        std::vector<OGRRawPoint> p;
        std::vector<double> s; // arc length at each vertex; s.back() is the perimeter
    };
    std::vector<Ring> rings;
    const auto addRing = [&](const OGRLinearRing *ring) {
        const int n = ring->getNumPoints() - 1; // closed: the last point repeats the first
        if (n < 3)
            return;
        Ring r;
        for (int i = 0; i < n; ++i)
            r.p.emplace_back(ring->getX(i), ring->getY(i));
        r.s.push_back(0.0);
        for (int i = 0; i < n; ++i) {
            const OGRRawPoint &a = r.p[i], &b = r.p[(i + 1) % n];
            r.s.push_back(r.s.back() + std::hypot(b.x - a.x, b.y - a.y));
        }
        rings.push_back(std::move(r));
    };
    const auto addPolygon = [&](const OGRPolygon *poly) {
        addRing(poly->getExteriorRing());
        for (int i = 0; i < poly->getNumInteriorRings(); ++i)
            addRing(poly->getInteriorRing(i));
    };
    if (wkbFlatten(g->getGeometryType()) == wkbPolygon)
        addPolygon(g->toPolygon());
    else
        for (const OGRPolygon *poly : *g->toMultiPolygon())
            addPolygon(poly);

    // Each segment is sampled at steps of at most `limit` into a grid of `limit` cells, so a
    // vertex within `limit` of a segment finds it in the 5 x 5 cells around its own.
    struct Entry {
        qint64 ix, iy;
        int ring, seg;
    };
    const auto index = [limit](double v) { return qint64(std::floor(v / limit)); };
    const auto before = [](const Entry &a, const Entry &b) {
        return std::tie(a.ix, a.iy) < std::tie(b.ix, b.iy);
    };
    std::vector<Entry> entries;
    for (int r = 0; r < int(rings.size()); ++r) {
        const std::vector<OGRRawPoint> &p = rings[r].p;
        const int n = int(p.size());
        for (int j = 0; j < n; ++j) {
            const OGRRawPoint &a = p[j], &b = p[(j + 1) % n];
            const int steps = int(std::ceil(std::hypot(b.x - a.x, b.y - a.y) / limit));
            qint64 lastX = std::numeric_limits<qint64>::min(), lastY = lastX;
            for (int k = 0; k <= steps; ++k) {
                const double t = steps > 0 ? double(k) / steps : 0.0;
                const qint64 ix = index(a.x + t * (b.x - a.x)), iy = index(a.y + t * (b.y - a.y));
                if (ix != lastX || iy != lastY)
                    entries.push_back({ix, iy, r, j});
                lastX = ix;
                lastY = iy;
            }
        }
    }
    std::sort(entries.begin(), entries.end(), before);

    struct Pinch {
        double x, y, d;
    };
    std::vector<Pinch> found;
    for (int r = 0; r < int(rings.size()); ++r) {
        const Ring &ring = rings[r];
        const int n = int(ring.p.size());
        const double perimeter = ring.s.back();
        // Distance from vertex i to vertex e along the ring, the shorter way round.
        const auto along = [&](int i, int e) {
            const double d = std::abs(ring.s[i] - ring.s[e]);
            return std::min(d, perimeter - d);
        };
        for (int i = 0; i < n; ++i) {
            const OGRRawPoint &v = ring.p[i];
            const qint64 vx = index(v.x), vy = index(v.y);
            for (qint64 ix = vx - 2; ix <= vx + 2; ++ix)
                for (qint64 iy = vy - 2; iy <= vy + 2; ++iy) {
                    const auto [first, last] = std::equal_range(entries.begin(), entries.end(),
                                                                Entry{ix, iy, 0, 0}, before);
                    for (auto e = first; e != last; ++e) {
                        const Ring &other = rings[e->ring];
                        const int m = int(other.p.size());
                        const int j = e->seg, j1 = (j + 1) % m;
                        if (e->ring == r &&
                            (j == i || j1 == i || std::min(along(i, j), along(i, j1)) <= minArc))
                            continue;
                        const OGRRawPoint &a = other.p[j], &b = other.p[j1];
                        const double dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
                        const double t =
                            len2 > 0.0
                                ? std::clamp(((v.x - a.x) * dx + (v.y - a.y) * dy) / len2, 0.0, 1.0)
                                : 0.0;
                        const double qx = a.x + t * dx, qy = a.y + t * dy;
                        const double d = std::hypot(v.x - qx, v.y - qy);
                        if (d < limit)
                            found.push_back({0.5 * (v.x + qx), 0.5 * (v.y + qy), d});
                    }
                }
        }
    }
    std::sort(found.begin(), found.end(), [](const Pinch &a, const Pinch &b) { return a.d < b.d; });
    std::vector<OGRRawPoint> kept;
    for (const Pinch &p : found)
        if (std::none_of(kept.begin(), kept.end(), [&](const OGRRawPoint &k) {
                return std::hypot(p.x - k.x, p.y - k.y) < limit;
            }))
            kept.emplace_back(p.x, p.y);
    return kept;
}

} // namespace

OGRGeometry *conditionMeshRegion(const OGRGeometry *region, double gap, double simplifyTolerance,
                                 BoundaryConditionReport *report)
{
    if (!region || !(gap > 0.0) || !polygonal(region))
        return nullptr;
    QElapsedTimer clock;
    clock.start();
    int polygonsIn = 0, holesIn = 0;
    qint64 verticesIn = 0;
    double areaIn = 0;
    measurePolygonal(region, &polygonsIn, &holesIn, &verticesIn, &areaIn);

    // The operations reach at most about 2 gaps, so a large region is cut
    // into tiles with a 3-gap margin, conditioned in parallel, clipped back
    // to each tile's core and unioned. Tiles are gathered in order, so the
    // result does not depend on thread timing.
    const int perSide = std::clamp(int(std::ceil(std::sqrt(double(verticesIn) / 20000.0))), 1, 16);
    OGRGeometry *result = nullptr;
    if (perSide == 1) {
        result = morphology(region, gap);
    } else {
        OGREnvelope env;
        region->getEnvelope(&env);
        const double w = (env.MaxX - env.MinX) / perSide, h = (env.MaxY - env.MinY) / perSide;
        const double margin = 3.0 * gap;
        const double precision = 1e-4 * gap;
        QVector<int> tiles(perSide * perSide);
        std::iota(tiles.begin(), tiles.end(), 0);
        QVector<OGRGeometry *> parts(tiles.size(), nullptr);
        QVector<char> failed(tiles.size(), 0);
        QtConcurrent::blockingMap(tiles, [&](int i) {
            const int ix = i % perSide, iy = i / perSide;
            const double x0 = env.MinX + ix * w, y0 = env.MinY + iy * h;
            // Outer tiles extend past the envelope so nothing falls between.
            const double cx0 = ix == 0 ? x0 - margin : x0, cy0 = iy == 0 ? y0 - margin : y0;
            const double cx1 = ix == perSide - 1 ? x0 + w + margin : x0 + w;
            const double cy1 = iy == perSide - 1 ? y0 + h + margin : y0 + h;
            const OGRPolygon outer =
                rectangle(cx0 - margin, cy0 - margin, cx1 + margin, cy1 + margin);
            GeomPtr piece = own(region->Intersection(&outer));
            if (!piece || piece->IsEmpty())
                return;
            OGRMultiPolygon polys;
            appendPolygons(piece.get(), &polys);
            if (polys.IsEmpty())
                return;
            GeomPtr conditioned = own(morphology(&polys, gap));
            if (!conditioned) {
                failed[i] = 1;
                return;
            }
            const OGRPolygon core = rectangle(cx0, cy0, cx1, cy1);
            GeomPtr clipped = own(conditioned->Intersection(&core));
            // Neighboring tiles buffer different inputs, so their seam
            // vertices agree only to rounding. Snapping every piece to one
            // grid makes them coincide, so the union fuses the seam instead
            // of leaving near-duplicate rings that cross in the mesh.
            if (clipped)
                parts[i] = clipped->SetPrecision(precision, 0);
            if (clipped && !parts[i])
                failed[i] = 1;
        });
        OGRMultiPolygon all;
        bool ok = !failed.contains(1);
        for (OGRGeometry *p : std::as_const(parts)) {
            appendPolygons(p, &all);
            OGRGeometryFactory::destroyGeometry(p);
        }
        if (ok && !all.IsEmpty()) {
            OGRGeometry *joined = all.UnaryUnion();
            if (joined && polygonal(joined) && !joined->IsEmpty())
                result = joined;
            else if (joined)
                OGRGeometryFactory::destroyGeometry(joined);
        }
    }
    if (!result)
        return nullptr;
    // Opening keeps two parts that meet at a corner, so the outline can come back to within
    // millimeters of itself (two subcatchments meeting 3 cm out of line); the mesh would need an
    // edge that short there, with a sliver cell on each side. Fill a disk of radius gap/2 at each
    // pinch and finish again, until none is left (four rounds at most).
    GeomPtr opened = own(result);
    result = finish(opened->clone(), gap, simplifyTolerance);
    int pinchesFilled = 0;
    for (int round = 0; result && round < 4; ++round) {
        const std::vector<OGRRawPoint> pinches = findPinches(result, 0.5 * gap, 2.0 * gap);
        if (pinches.empty())
            break;
        OGRMultiPolygon parts;
        appendPolygons(opened.get(), &parts);
        for (const OGRRawPoint &p : pinches) {
            const OGRPoint centre(p.x, p.y);
            GeomPtr disk = own(centre.Buffer(0.5 * gap, 2));
            appendPolygons(disk.get(), &parts);
        }
        GeomPtr filled = own(parts.UnaryUnion());
        if (!filled || filled->IsEmpty() || !polygonal(filled.get()))
            break;
        opened = std::move(filled);
        OGRGeometryFactory::destroyGeometry(result);
        result = finish(opened->clone(), gap, simplifyTolerance);
        pinchesFilled += int(pinches.size());
    }
    if (!result)
        return nullptr;
    if (report) {
        report->polygonsIn = polygonsIn;
        report->holesIn = holesIn;
        report->verticesIn = verticesIn;
        report->areaIn = areaIn;
        measurePolygonal(region, nullptr, nullptr, nullptr, nullptr, gap, &report->shortEdgesIn);
        measurePolygonal(result, &report->polygonsOut, &report->holesOut, &report->verticesOut,
                         &report->areaOut, gap, &report->shortEdgesOut);
        report->tiles = perSide * perSide;
        report->pinchesFilled = pinchesFilled;
        report->milliseconds = clock.elapsed();
    }
    return result;
}

} // namespace mesh
