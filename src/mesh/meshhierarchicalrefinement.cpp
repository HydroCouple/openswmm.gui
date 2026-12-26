/**
 * @file      meshhierarchicalrefinement.cpp
 * @brief     Hierarchical (refinable) mesher mode: drive the engine's refinement forest over an
 *            all-triangle base mesh and replace the mesh by the closure, tree rows included.
 */
#include "mesh/meshhierarchicalrefinement.h"

#include "mesh/meshresult.h"

#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_engine.h>

#include <QHash>
#include <QPair>
#include <QSet>
#include <QVector>
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace mesh
{
namespace
{
struct ForestCloser {
    void operator()(void *f) const noexcept { swmm_2d_forest_destroy(f); }
};
using ForestHandle = std::unique_ptr<void, ForestCloser>;

/*! Uniform grid over the base triangles: which base triangle a point lies in. Children of a
 *  base triangle lie inside it, so a closure cell's centroid names its base triangle. */
class BaseLocator
{
public:
    BaseLocator(const QVector<MeshVertex> &v, const QVector<MeshTriangle> &t) : m_v(v), m_t(t)
    {
        if (t.isEmpty())
            return;
        double x0 = v[t[0].v0].xy.x(), x1 = x0, y0 = v[t[0].v0].xy.y(), y1 = y0;
        for (const MeshTriangle &c : t)
            for (int k = 0; k < 3; ++k) {
                const QPointF &p = v[c.vertex(k)].xy;
                x0 = std::min(x0, p.x());
                x1 = std::max(x1, p.x());
                y0 = std::min(y0, p.y());
                y1 = std::max(y1, p.y());
            }
        m_x0 = x0;
        m_y0 = y0;
        const int n = std::max(1, int(std::sqrt(double(t.size()))));
        m_nx = m_ny = n;
        m_dx = std::max((x1 - x0) / n, 1e-12);
        m_dy = std::max((y1 - y0) / n, 1e-12);
        m_cells.resize(std::size_t(m_nx) * m_ny);
        for (int i = 0; i < t.size(); ++i) {
            const MeshTriangle &c = t[i];
            double bx0 = v[c.v0].xy.x(), bx1 = bx0, by0 = v[c.v0].xy.y(), by1 = by0;
            for (int k = 1; k < 3; ++k) {
                const QPointF &p = v[c.vertex(k)].xy;
                bx0 = std::min(bx0, p.x());
                bx1 = std::max(bx1, p.x());
                by0 = std::min(by0, p.y());
                by1 = std::max(by1, p.y());
            }
            for (int gy = clampY(by0); gy <= clampY(by1); ++gy)
                for (int gx = clampX(bx0); gx <= clampX(bx1); ++gx)
                    m_cells[std::size_t(gy) * m_nx + gx].push_back(i);
        }
    }

    /*! Base triangle containing (x, y); the nearest by centroid when rounding leaves none. */
    int find(double x, double y) const
    {
        if (m_t.isEmpty())
            return -1;
        const auto &bucket = m_cells[std::size_t(clampY(y)) * m_nx + clampX(x)];
        int best = -1;
        double bestDistance = std::numeric_limits<double>::infinity();
        for (int i : bucket) {
            const MeshTriangle &c = m_t[i];
            const QPointF a = m_v[c.v0].xy, b = m_v[c.v1].xy, d = m_v[c.v2].xy;
            const double area2 =
                (b.x() - a.x()) * (d.y() - a.y()) - (d.x() - a.x()) * (b.y() - a.y());
            const double eps = 1e-9 * std::fabs(area2);
            const double s0 = (b.x() - x) * (d.y() - y) - (d.x() - x) * (b.y() - y);
            const double s1 = (d.x() - x) * (a.y() - y) - (a.x() - x) * (d.y() - y);
            const double s2 = (a.x() - x) * (b.y() - y) - (b.x() - x) * (a.y() - y);
            const bool inside = area2 > 0 ? (s0 >= -eps && s1 >= -eps && s2 >= -eps)
                                          : (s0 <= eps && s1 <= eps && s2 <= eps);
            if (inside)
                return i;
            const double cx = (a.x() + b.x() + d.x()) / 3, cy = (a.y() + b.y() + d.y()) / 3;
            const double dist = (cx - x) * (cx - x) + (cy - y) * (cy - y);
            if (dist < bestDistance) {
                bestDistance = dist;
                best = i;
            }
        }
        return best;
    }

private:
    int clampX(double x) const { return std::clamp(int((x - m_x0) / m_dx), 0, m_nx - 1); }
    int clampY(double y) const { return std::clamp(int((y - m_y0) / m_dy), 0, m_ny - 1); }
    const QVector<MeshVertex> &m_v;
    const QVector<MeshTriangle> &m_t;
    double m_x0 = 0, m_y0 = 0, m_dx = 1, m_dy = 1;
    int m_nx = 1, m_ny = 1;
    std::vector<std::vector<int>> m_cells;
};

bool onSegment(const QPointF &p, const QPointF &a, const QPointF &b)
{
    const double len2 = (b.x() - a.x()) * (b.x() - a.x()) + (b.y() - a.y()) * (b.y() - a.y());
    const double cross = (b.x() - a.x()) * (p.y() - a.y()) - (b.y() - a.y()) * (p.x() - a.x());
    if (cross * cross > 1e-18 * len2 * len2)
        return false;
    const double dot = (p.x() - a.x()) * (b.x() - a.x()) + (p.y() - a.y()) * (b.y() - a.y());
    return dot >= -1e-9 * len2 && dot <= len2 * (1 + 1e-9);
}
} // namespace

HierarchicalRefinementReport refineHierarchically(MeshResult &mesh,
                                                  const HierarchicalRefinementInputs &in)
{
    HierarchicalRefinementReport report;
    auto refuse = [&](const QString &why) {
        report.ok = false;
        report.error = why;
        return report;
    };
    if (in.levels < 1 || in.levels > 4)
        return refuse(QStringLiteral("Hierarchical refinement needs a largest level between 1 "
                                     "and 4 (got %1).")
                          .arg(in.levels));
    if (!in.residualOf || !in.elevationAt)
        return refuse(QStringLiteral("Hierarchical refinement needs the terrain callbacks."));
    if (mesh.vertices.isEmpty() || mesh.triangles.isEmpty())
        return refuse(QStringLiteral("Hierarchical refinement needs a base mesh."));
    if (mesh.hasQuads())
        return refuse(QStringLiteral("Hierarchical refinement needs an all-triangle base mesh; "
                                     "this one has %1 quads.")
                          .arg(mesh.quadCount()));
    if (!mesh.cellCouplings.isEmpty() || !mesh.infilOverrides.isEmpty())
        return refuse(QStringLiteral("Hierarchical refinement must run before cell-indexed rows "
                                     "(node couplings, infiltration overrides) are authored."));
    const int nBaseVertices = mesh.vertices.size();
    const int nBaseCells = mesh.triangles.size();
    report.baseVertices = nBaseVertices;
    report.baseCells = nBaseCells;

    std::vector<double> x(nBaseVertices), y(nBaseVertices), z(nBaseVertices);
    for (int i = 0; i < nBaseVertices; ++i) {
        x[i] = mesh.vertices[i].xy.x();
        y[i] = mesh.vertices[i].xy.y();
        z[i] = mesh.vertices[i].z;
    }
    std::vector<int> tri(std::size_t(nBaseCells) * 3);
    for (int i = 0; i < nBaseCells; ++i) {
        tri[std::size_t(i) * 3] = mesh.triangles[i].v0;
        tri[std::size_t(i) * 3 + 1] = mesh.triangles[i].v1;
        tri[std::size_t(i) * 3 + 2] = mesh.triangles[i].v2;
    }
    ForestHandle forest(
        swmm_2d_forest_create(nBaseVertices, x.data(), y.data(), z.data(), nBaseCells, tri.data()));
    if (!forest)
        return refuse(QStringLiteral("The engine refused the base mesh as a refinement forest: %1")
                          .arg(QString::fromUtf8(swmm_2d_forest_last_error())));

    // Residuals are measured once per node: a leaf below the tolerance stays below it, and
    // the engine keeps node ids stable across splits.
    QHash<int, double> residual;
    auto residualOfNode = [&](int node) {
        auto it = residual.constFind(node);
        if (it != residual.constEnd())
            return *it;
        int v[3], level = 0, leaf = 0;
        swmm_2d_forest_node(forest.get(), node, &v[0], &v[1], &v[2], &level, &leaf);
        QPointF xy[3];
        double zz[3];
        for (int k = 0; k < 3; ++k) {
            double vx = 0, vy = 0, vz = 0;
            swmm_2d_forest_vertex_get_xyz(forest.get(), v[k], &vx, &vy, &vz);
            xy[k] = QPointF(vx, vy);
            zz[k] = vz;
        }
        const double r = in.residualOf(xy, zz);
        residual.insert(node, r);
        return r;
    };
    auto leavesOf = [&]() {
        int nv = 0, nn = 0, nl = 0;
        swmm_2d_forest_counts(forest.get(), &nv, &nn, &nl);
        std::vector<int> leaves(std::size_t(std::max(nl, 0)));
        if (nl > 0)
            swmm_2d_forest_leaves(forest.get(), leaves.data(), nl);
        return leaves;
    };

    // Passes continue until no leaf below the level cap is above the tolerance: a pass
    // usually deepens the tree by one level, but the engine's balance splits can leave
    // new leaves below the cap that a later pass must judge too. Every pass splits at
    // least one leaf and no node splits twice, so the loop ends.
    int vertexCount = nBaseVertices;
    for (;;) {
        if (in.cancelled && in.cancelled())
            return refuse(QStringLiteral("Canceled."));
        const std::vector<int> leaves = leavesOf();
        std::vector<int> marked;
        for (int node : leaves) {
            int level = 0;
            swmm_2d_forest_node(forest.get(), node, nullptr, nullptr, nullptr, &level, nullptr);
            if (level >= in.levels)
                continue;
            const double r = residualOfNode(node);
            if (std::isfinite(r) && r > in.tolerance)
                marked.push_back(node);
        }
        report.markedPerPass.append(int(marked.size()));
        if (marked.empty())
            break;
        int splits = 0;
        if (swmm_2d_forest_refine(forest.get(), marked.data(), int(marked.size()), &splits) !=
            SWMM_OK)
            return refuse(
                QStringLiteral("The engine refused to refine %1 marked cells.").arg(marked.size()));
        if (splits <= 0 || leavesOf().size() <= leaves.size())
            return refuse(
                QStringLiteral("The engine split none of %1 marked cells.").arg(marked.size()));
        report.redSplits += splits;
        ++report.levelsRun;

        // New midpoints: the engine gave each the mean of its edge's ends; the terrain decides.
        int nv = 0;
        swmm_2d_forest_counts(forest.get(), &nv, nullptr, nullptr);
        if (nv > vertexCount) {
            std::vector<double> vx(nv), vy(nv), vz(nv);
            swmm_2d_forest_vertices(forest.get(), vx.data(), vy.data(), vz.data(), nv);
            std::vector<int> ids;
            std::vector<double> zs;
            ids.reserve(nv - vertexCount);
            zs.reserve(nv - vertexCount);
            for (int i = vertexCount; i < nv; ++i) {
                const double tz = in.elevationAt(vx[i], vy[i]);
                if (std::isfinite(tz)) {
                    ids.push_back(i);
                    zs.push_back(tz);
                }
            }
            if (!ids.empty() &&
                swmm_2d_forest_set_vertex_z_bulk(forest.get(), ids.data(), zs.data(),
                                                 int(ids.size())) != SWMM_OK)
                return refuse(QStringLiteral("The engine refused the midpoint elevations."));
            report.midpointsFromTerrain += int(ids.size());
            vertexCount = nv;
        }
        if (in.diagnostic)
            in.diagnostic(QStringLiteral("[Mesh][hierarchy] pass %1: %2 cells above %3, %4 red "
                                         "splits, %5 vertices")
                              .arg(report.levelsRun)
                              .arg(marked.size())
                              .arg(in.tolerance)
                              .arg(splits)
                              .arg(nv));
    }

    // What the cap left: the final leaves still above the tolerance, and the unmeasurable ones.
    for (int node : leavesOf()) {
        const double r = residualOfNode(node);
        if (!std::isfinite(r)) {
            ++report.unknownCoverage;
            continue;
        }
        report.maxResidual = std::max(report.maxResidual, r);
        if (r > in.tolerance)
            ++report.aboveTolerance;
    }

    // The closure: the mesh to write.
    int nv = 0, nc = 0;
    swmm_2d_forest_closure_counts(forest.get(), &nv, &nc);
    std::vector<double> cx(nv), cy(nv), cz(nv);
    std::vector<int> ctri(std::size_t(nc) * 3), cnode(nc), clevel(nc), cgreen(nc);
    if (swmm_2d_forest_closure_vertices(forest.get(), cx.data(), cy.data(), cz.data(), nv) !=
            SWMM_OK ||
        swmm_2d_forest_closure_cells(forest.get(), ctri.data(), cnode.data(), clevel.data(),
                                     cgreen.data(), nc) != SWMM_OK)
        return refuse(QStringLiteral("The engine did not return the refined mesh."));
    int nBaseRows = 0, nSplitRows = 0;
    swmm_2d_forest_rows_counts(forest.get(), &nBaseRows, &nSplitRows);
    std::vector<int> baseRows(std::size_t(nBaseRows) * 3), splitRows(std::size_t(nSplitRows) * 4);
    if (swmm_2d_forest_rows(forest.get(), baseRows.data(), int(baseRows.size()),
                            splitRows.empty() ? nullptr : splitRows.data(),
                            int(splitRows.size())) != SWMM_OK)
        return refuse(QStringLiteral("The engine did not return the refinement rows."));

    MeshResult out = mesh;
    out.vertices.resize(nv);
    for (int i = 0; i < nv; ++i) {
        MeshVertex &v = out.vertices[i];
        if (i >= nBaseVertices)
            v = MeshVertex{};
        v.xy = QPointF(cx[i], cy[i]);
        v.z = cz[i];
    }
    report.verticesAdded = nv - nBaseVertices;

    const BaseLocator locator(mesh.vertices, mesh.triangles);
    out.triangles.clear();
    out.triangles.reserve(nc);
    std::vector<int> baseOf(nc, -1);
    for (int i = 0; i < nc; ++i) {
        const int a = ctri[std::size_t(i) * 3], b = ctri[std::size_t(i) * 3 + 1],
                  c = ctri[std::size_t(i) * 3 + 2];
        const double gx = (cx[a] + cx[b] + cx[c]) / 3, gy = (cy[a] + cy[b] + cy[c]) / 3;
        const int base =
            clevel[i] == 0 && !cgreen[i] && cnode[i] < nBaseCells ? cnode[i] : locator.find(gx, gy);
        baseOf[i] = base;
        MeshTriangle t = base >= 0 ? mesh.triangles[base] : MeshTriangle{};
        t.v0 = a;
        t.v1 = b;
        t.v2 = c;
        t.v3 = -1;
        out.triangles.append(t);
        report.finestLevel = std::max(report.finestLevel, clevel[i]);
        for (int k = 0; k < 3; ++k) {
            const int p = ctri[std::size_t(i) * 3 + k], q = ctri[std::size_t(i) * 3 + (k + 1) % 3];
            report.finestEdge =
                std::min(report.finestEdge, std::hypot(cx[p] - cx[q], cy[p] - cy[q]));
        }
    }

    // Boundary edges of the closure, each inheriting the base boundary edge it lies on.
    QHash<QPair<int, int>, int> edgeUse;
    QHash<QPair<int, int>, int> edgeCell;
    for (int i = 0; i < nc; ++i)
        for (int k = 0; k < 3; ++k) {
            const int p = ctri[std::size_t(i) * 3 + k], q = ctri[std::size_t(i) * 3 + (k + 1) % 3];
            const QPair<int, int> key(std::min(p, q), std::max(p, q));
            ++edgeUse[key];
            edgeCell.insert(key, i);
        }
    QHash<QPair<int, int>, const MeshEdge *> baseBoundary;
    for (const MeshEdge &e : mesh.boundaryEdges)
        baseBoundary.insert(qMakePair(std::min(e.v0, e.v1), std::max(e.v0, e.v1)), &e);
    out.boundaryEdges.clear();
    for (auto it = edgeUse.constBegin(); it != edgeUse.constEnd(); ++it) {
        if (*it != 1)
            continue;
        MeshEdge e;
        e.v0 = it.key().first;
        e.v1 = it.key().second;
        const int base = baseOf[edgeCell.value(it.key())];
        if (base >= 0) {
            const MeshTriangle &bt = mesh.triangles[base];
            for (int k = 0; k < 3; ++k) {
                const int p = bt.vertex(k), q = bt.vertex((k + 1) % 3);
                const auto bb = baseBoundary.constFind(qMakePair(std::min(p, q), std::max(p, q)));
                if (bb == baseBoundary.constEnd())
                    continue;
                if (onSegment(out.vertices[e.v0].xy, mesh.vertices[p].xy, mesh.vertices[q].xy) &&
                    onSegment(out.vertices[e.v1].xy, mesh.vertices[p].xy, mesh.vertices[q].xy)) {
                    e.marker = (*bb)->marker;
                    e.tag = (*bb)->tag;
                    break;
                }
            }
        }
        out.boundaryEdges.append(e);
    }
    std::sort(out.boundaryEdges.begin(), out.boundaryEdges.end(),
              [](const MeshEdge &a, const MeshEdge &b) {
                  return a.v0 != b.v0 ? a.v0 < b.v0 : a.v1 < b.v1;
              });

    out.refineBase.resize(nBaseRows);
    for (int i = 0; i < nBaseRows; ++i)
        out.refineBase[i] = {baseRows[std::size_t(i) * 3], baseRows[std::size_t(i) * 3 + 1],
                             baseRows[std::size_t(i) * 3 + 2]};
    out.refineSplit.resize(nSplitRows);
    for (int i = 0; i < nSplitRows; ++i)
        out.refineSplit[i] = {splitRows[std::size_t(i) * 4], splitRows[std::size_t(i) * 4 + 1],
                              splitRows[std::size_t(i) * 4 + 2], splitRows[std::size_t(i) * 4 + 3]};

    report.cells = nc;
    report.ok = true;
    mesh = std::move(out);
    return report;
}

} // namespace mesh
