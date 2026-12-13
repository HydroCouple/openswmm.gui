// GPL-3.0-or-later

/**
 * @file      particletracesolver.cpp
 * @brief     Headless particle tracking on saved 2D results: mesh, hydraulic
 *            field, cell walk, advection and random-walk dispersion.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "output/particletracesolver.h"
#include <QRectF>
#include <algorithm>
#include <cmath>

namespace openswmmvis::particles
{
namespace
{
constexpr double kGravity = 9.80665;
constexpr double kStillSpeed = 1e-6; ///< below this the tensor is isotropic

double cross(QPointF a, QPointF b)
{
    return a.x() * b.y() - a.y() * b.x();
}
double norm(QPointF a)
{
    return std::hypot(a.x(), a.y());
}
quint64 mix(quint64 z)
{
    z += 0x9e3779b97f4a7c15ULL;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}
} // namespace

double TracerTensor::largestEigenvalue() const
{
    const double mean = (xx + yy) * .5, half = (xx - yy) * .5;
    return mean + std::sqrt(half * half + xy * xy);
}

bool TracerMesh::build(const std::vector<double> &vx, const std::vector<double> &vy,
                       const std::vector<std::array<int, 4>> &cells,
                       const std::vector<std::array<int, 3>> &triangles,
                       const std::vector<int> &faceMap, TracerMesh &out, QString *error)
{
    const auto fail = [&](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    if (vx.size() != vy.size())
        return fail(QStringLiteral("vertex coordinate arrays differ in length"));
    if (triangles.size() != faceMap.size())
        return fail(QStringLiteral("display triangle count differs from its cell map"));
    const int nv = int(vx.size()), nc = int(cells.size()), nt = int(triangles.size());
    out = TracerMesh{};
    out.cellCount = nc;
    out.display = std::make_shared<OpenSWMM::Render::FlowParticleMesh>();
    auto &display = *out.display;
    display.vertices.reserve(nv);
    for (int v = 0; v < nv; ++v)
        display.vertices.append({vx[size_t(v)], vy[size_t(v)]});
    display.triangles = triangles;
    out.triangleCell = faceMap;
    out.edgeSlot.assign(size_t(nt), {-1, -1, -1});
    out.triangleArea.resize(size_t(nt));
    out.minAltitude.resize(size_t(nt));
    out.cellArea.assign(size_t(nc), 0);
    std::vector<int> incidence(size_t(nv), 0);
    QVector<QRectF> boxes;
    boxes.reserve(nt);
    for (int t = 0; t < nt; ++t) {
        const auto &tri = triangles[size_t(t)];
        for (int k : tri)
            if (k < 0 || k >= nv)
                return fail(QStringLiteral("display triangle %1 names vertex %2").arg(t).arg(k));
        const QPointF a = display.vertices[tri[0]], b = display.vertices[tri[1]],
                      c = display.vertices[tri[2]];
        const double area2 = cross(b - a, c - a);
        if (!std::isfinite(area2) || std::abs(area2) < 1e-20)
            return fail(QStringLiteral("display triangle %1 is degenerate").arg(t));
        // Edge e is opposite corner e. Keep the file's corner order; a negative
        // area only flips the sign of the barycentric determinant, which the
        // weights() division already handles.
        out.triangleArea[size_t(t)] = std::abs(area2) * .5;
        const double longest = std::max({norm(b - a), norm(c - b), norm(a - c)});
        out.minAltitude[size_t(t)] = std::abs(area2) / longest;
        const int cell = faceMap[size_t(t)];
        if (cell < 0 || cell >= nc)
            return fail(QStringLiteral("display triangle %1 maps to cell %2").arg(t).arg(cell));
        out.cellArea[size_t(cell)] += out.triangleArea[size_t(t)];
        const auto &native = cells[size_t(cell)];
        const int count = native[3] < 0 ? 3 : 4;
        for (int e = 0; e < 3; ++e) {
            const int p = tri[(e + 1) % 3], q = tri[(e + 2) % 3];
            for (int k = 0; k < count; ++k) {
                const int x = native[(k + 1) % count], y = native[(k + 2) % count];
                if ((x == p && y == q) || (x == q && y == p))
                    out.edgeSlot[size_t(t)][size_t(e)] = cell * kEdgeStride + k;
            }
            if (out.edgeSlot[size_t(t)][size_t(e)] < 0 && count == 3)
                return fail(QStringLiteral("display triangle %1 edge %2 is not an edge of cell %3")
                                .arg(t)
                                .arg(e)
                                .arg(cell));
        }
        for (int k : tri)
            ++incidence[size_t(k)];
        const double left = std::min({a.x(), b.x(), c.x()}),
                     right = std::max({a.x(), b.x(), c.x()});
        const double top = std::min({a.y(), b.y(), c.y()}),
                     bottom = std::max({a.y(), b.y(), c.y()});
        boxes.append(QRectF(QPointF(left, top), QPointF(right, bottom)));
    }
    out.vertexTriangleOffset.assign(size_t(nv) + 1, 0);
    for (int v = 0; v < nv; ++v)
        out.vertexTriangleOffset[size_t(v) + 1] =
            out.vertexTriangleOffset[size_t(v)] + incidence[size_t(v)];
    out.vertexTriangleIndex.resize(size_t(out.vertexTriangleOffset.back()));
    std::fill(incidence.begin(), incidence.end(), 0);
    for (int t = 0; t < nt; ++t)
        for (int k : triangles[size_t(t)])
            out.vertexTriangleIndex[size_t(out.vertexTriangleOffset[size_t(k)] +
                                           incidence[size_t(k)]++)] = t;
    display.grid.rebuild(boxes);
    const std::atomic_bool never{false};
    display.prepare(never);
    return true;
}

std::array<double, 3> TracerMesh::weights(int tri, QPointF p) const
{
    const auto &ids = display->triangles[size_t(tri)];
    const QPointF a = display->vertices[ids[0]];
    const QPointF ab = display->vertices[ids[1]] - a, ac = display->vertices[ids[2]] - a;
    const double det = cross(ab, ac);
    const double v = cross(p - a, ac) / det, w = cross(ab, p - a) / det;
    return {1 - v - w, v, w};
}

std::array<QPointF, 3> TracerMesh::weightGradients(int tri) const
{
    const auto &ids = display->triangles[size_t(tri)];
    const QPointF a = display->vertices[ids[0]];
    const QPointF ab = display->vertices[ids[1]] - a, ac = display->vertices[ids[2]] - a;
    const double det = cross(ab, ac);
    const QPointF g1(ac.y() / det, -ac.x() / det), g2(-ab.y() / det, ab.x() / det);
    return {-g1 - g2, g1, g2};
}

int TracerMesh::locate(QPointF p) const
{
    const int *begin = nullptr, *end = nullptr;
    display->grid.candidatesAtPoint(p.x(), p.y(), begin, end);
    for (; begin != end; ++begin) {
        const auto w = weights(*begin, p);
        if (*std::min_element(w.begin(), w.end()) >= -1e-12)
            return *begin;
    }
    return -1;
}

void TracerField::set(const TracerMesh &mesh, const TracerFrame &a, const TracerFrame &b, double t,
                      double dryDepth, const DispersionModel &dispersion)
{
    mesh_ = &mesh;
    dryDepth_ = dryDepth;
    const int nt = mesh.triangleCount(), nc = mesh.cellCount;
    const double span = b.time - a.time;
    const double theta = span > 0 ? std::clamp((t - a.time) / span, 0., 1.) : 0.;
    const bool haveB = b.depth.size() == a.depth.size() && b.edgeFlux.size() == a.edgeFlux.size();
    const auto blend = [&](const std::vector<float> &x, const std::vector<float> &y, size_t i) {
        if (i >= x.size()) // optional dataset absent from the file
            return 0.;
        const double u = double(x[i]);
        if (!haveB || y.size() != x.size())
            return std::isfinite(u) ? u : 0.;
        const double v = u + theta * (double(y[i]) - u);
        return std::isfinite(v) ? v : 0.;
    };
    flux_.resize(size_t(nt));
    cellDepth_.resize(size_t(nt));
    coupling_.resize(size_t(nt));
    wet_.resize(size_t(nt));
    // Cell-mean discharge for the tensor's flow direction: area-weighted RT0
    // centroid discharge of the cell's display triangles.
    std::vector<QPointF> cellDischarge(static_cast<size_t>(nc));
    const auto &verts = mesh.display->vertices;
    for (int tri = 0; tri < nt; ++tri) {
        const int cell = mesh.triangleCell[size_t(tri)];
        const double h = blend(a.depth, b.depth, size_t(cell));
        cellDepth_[size_t(tri)] = h;
        wet_[size_t(tri)] = h > dryDepth;
        coupling_[size_t(tri)] = blend(a.couplingFlux, b.couplingFlux, size_t(cell));
        double external = 0, total = 0;
        int diagonal = -1;
        for (int k = 0; k < TracerMesh::kEdgeStride; ++k)
            total += blend(a.edgeFlux, b.edgeFlux, size_t(cell * TracerMesh::kEdgeStride + k));
        for (int e = 0; e < 3; ++e) {
            const int slot = mesh.edgeSlot[size_t(tri)][size_t(e)];
            if (slot < 0) {
                diagonal = e;
                continue;
            }
            flux_[size_t(tri)][size_t(e)] = blend(a.edgeFlux, b.edgeFlux, size_t(slot));
            external += flux_[size_t(tri)][size_t(e)];
        }
        if (diagonal >= 0) {
            // The diagonal closes this sub-triangle: it carries the cell's net
            // outflow in proportion to area, less what leaves through the
            // sub-triangle's own external edges. The twin gets the negative.
            const double fraction = mesh.triangleArea[size_t(tri)] / mesh.cellArea[size_t(cell)];
            flux_[size_t(tri)][size_t(diagonal)] = total * fraction - external;
        }
        if (!wet_[size_t(tri)]) {
            flux_[size_t(tri)] = {0, 0, 0};
            continue;
        }
        const auto &ids = mesh.display->triangles[size_t(tri)];
        const QPointF centroid = (verts[ids[0]] + verts[ids[1]] + verts[ids[2]]) / 3.;
        QPointF q;
        for (int e = 0; e < 3; ++e)
            q += (centroid - verts[ids[e]]) *
                 (flux_[size_t(tri)][size_t(e)] / (2 * mesh.triangleArea[size_t(tri)]));
        cellDischarge[size_t(cell)] += q * mesh.triangleArea[size_t(tri)];
    }
    // Per-cell dispersion tensor, then G = h D per triangle.
    std::vector<TracerTensor> triangleG(static_cast<size_t>(nt));
    std::vector<double> triangleMaxD(size_t(nt), 0.);
    for (int tri = 0; tri < nt; ++tri) {
        if (!wet_[size_t(tri)])
            continue;
        const int cell = mesh.triangleCell[size_t(tri)];
        const double h = cellDepth_[size_t(tri)];
        const QPointF u = cellDischarge[size_t(cell)] / (mesh.cellArea[size_t(cell)] * h);
        const double speed = norm(u);
        double longitudinal = 0, transverse = 0;
        switch (dispersion.source) {
        case DispersionSource::Constant:
            longitudinal = dispersion.longitudinal;
            transverse = dispersion.transverse;
            break;
        case DispersionSource::Elder: {
            const double n =
                mesh.manningN.size() == size_t(nc) ? double(mesh.manningN[size_t(cell)]) : 0.;
            const double shear = std::sqrt(kGravity) * n * speed / std::pow(h, 1. / 6.);
            longitudinal = dispersion.elderLongitudinal * shear * h;
            transverse = dispersion.elderTransverse * shear * h;
            break;
        }
        case DispersionSource::EddyViscosity: {
            const double nu = blend(a.eddyViscosity, b.eddyViscosity, size_t(cell));
            longitudinal = transverse = dispersion.schmidt > 0 ? nu / dispersion.schmidt : 0.;
            break;
        }
        case DispersionSource::Fischer: {
            // Fischer et al. (1979): the longitudinal coefficient of a channel of width W from its
            // transverse shear, D_L = 0.011 U^2 W^2 / (h u*), with u* from Manning's n as for
            // Elder (so D_L goes to 0 with U); transverse a_T u* h, a_T = 0.6 for natural streams.
            const double n =
                mesh.manningN.size() == size_t(nc) ? double(mesh.manningN[size_t(cell)]) : 0.;
            const double shear = std::sqrt(kGravity) * n * speed / std::pow(h, 1. / 6.);
            const double width = dispersion.fischerWidth;
            longitudinal = shear > 0 ? .011 * speed * speed * width * width / (h * shear) : 0.;
            transverse = dispersion.fischerTransverse * shear * h;
            break;
        }
        }
        longitudinal = std::max(0., std::isfinite(longitudinal) ? longitudinal : 0.);
        transverse = std::max(0., std::isfinite(transverse) ? transverse : 0.);
        TracerTensor d{transverse, 0, transverse};
        if (speed >= kStillSpeed) {
            const double ux = u.x() / speed, uy = u.y() / speed, delta = longitudinal - transverse;
            d.xx += delta * ux * ux;
            d.xy += delta * ux * uy;
            d.yy += delta * uy * uy;
        }
        triangleG[size_t(tri)] = {d.xx * h, d.xy * h, d.yy * h};
        triangleMaxD[size_t(tri)] = std::max(longitudinal, transverse);
    }
    vertexDepth_.assign(size_t(verts.size()), 0.);
    vertexG_.assign(size_t(verts.size()), {});
    for (size_t v = 0; v < vertexDepth_.size(); ++v) {
        double sum = 0, weight = 0;
        TracerTensor g;
        for (int i = mesh.vertexTriangleOffset[v]; i < mesh.vertexTriangleOffset[v + 1]; ++i) {
            const int tri = mesh.vertexTriangleIndex[size_t(i)];
            if (!wet_[size_t(tri)])
                continue;
            const double area = mesh.triangleArea[size_t(tri)];
            sum += area * cellDepth_[size_t(tri)];
            g.xx += area * triangleG[size_t(tri)].xx;
            g.xy += area * triangleG[size_t(tri)].xy;
            g.yy += area * triangleG[size_t(tri)].yy;
            weight += area;
        }
        if (weight > 0) {
            vertexDepth_[v] = sum / weight;
            vertexG_[v] = {g.xx / weight, g.xy / weight, g.yy / weight};
        }
    }
    maxDispersion_.assign(size_t(nt), 0.);
    const double floor = dryDepth > 0 ? dryDepth : 1e-6;
    for (int tri = 0; tri < nt; ++tri) {
        if (!wet_[size_t(tri)])
            continue;
        double bound = triangleMaxD[size_t(tri)];
        for (int k : mesh.display->triangles[size_t(tri)])
            bound = std::max(bound, vertexG_[size_t(k)].largestEigenvalue() /
                                        std::max(vertexDepth_[size_t(k)], floor));
        maxDispersion_[size_t(tri)] = bound;
    }
}

QPointF TracerField::discharge(int tri, const std::array<double, 3> &w) const
{
    if (!wet_[size_t(tri)])
        return {};
    const auto &ids = mesh_->display->triangles[size_t(tri)];
    const auto &v = mesh_->display->vertices;
    const QPointF p = v[ids[0]] * w[0] + v[ids[1]] * w[1] + v[ids[2]] * w[2];
    // RT0: q(x) = sum_e F_e (x - x_e) / (2A), x_e the corner opposite edge e.
    QPointF q;
    const double area2 = 2 * mesh_->triangleArea[size_t(tri)];
    for (int e = 0; e < 3; ++e)
        q += (p - v[ids[e]]) * (flux_[size_t(tri)][size_t(e)] / area2);
    return q;
}

double TracerField::depth(int tri, const std::array<double, 3> &w) const
{
    const auto &ids = mesh_->display->triangles[size_t(tri)];
    const double h = vertexDepth_[size_t(ids[0])] * w[0] + vertexDepth_[size_t(ids[1])] * w[1] +
                     vertexDepth_[size_t(ids[2])] * w[2];
    return std::max(h, dryDepth_ > 0 ? dryDepth_ : 1e-6);
}

QPointF TracerField::velocity(int tri, const std::array<double, 3> &w) const
{
    if (!wet_[size_t(tri)])
        return {};
    return discharge(tri, w) / depth(tri, w);
}

TracerTensor TracerField::dispersion(int tri, const std::array<double, 3> &w) const
{
    if (!wet_[size_t(tri)])
        return {};
    const auto &ids = mesh_->display->triangles[size_t(tri)];
    TracerTensor g;
    for (int k = 0; k < 3; ++k) {
        const auto &gv = vertexG_[size_t(ids[k])];
        g.xx += gv.xx * w[k];
        g.xy += gv.xy * w[k];
        g.yy += gv.yy * w[k];
    }
    const double h = depth(tri, w);
    return {std::max(0., g.xx / h), g.xy / h, std::max(0., g.yy / h)};
}

QPointF TracerField::drift(int tri, const std::array<double, 3> &w) const
{
    if (!wet_[size_t(tri)])
        return {};
    const auto &ids = mesh_->display->triangles[size_t(tri)];
    const auto grad = mesh_->weightGradients(tri);
    // div G = (d/dx Gxx + d/dy Gxy, d/dx Gxy + d/dy Gyy), G linear in the triangle.
    QPointF div;
    for (int k = 0; k < 3; ++k) {
        const auto &g = vertexG_[size_t(ids[k])];
        div += QPointF(g.xx * grad[k].x() + g.xy * grad[k].y(),
                       g.xy * grad[k].x() + g.yy * grad[k].y());
    }
    return div / depth(tri, w);
}

double TracerRng::uniform()
{
    quint64 k = mix(seed ^ mix(particle));
    k = mix(k ^ mix(counter++));
    return (double(k >> 11) + .5) * (1. / 9007199254740992.);
}

double TracerRng::normal()
{
    const double u1 = uniform(), u2 = uniform();
    return std::sqrt(-2. * std::log(u1)) * std::cos(6.283185307179586 * u2);
}

TracerWalk walkDisplacement(const TracerMesh &mesh, const TracerField &field, int tri, QPointF x,
                            QPointF d, std::vector<int> *visited)
{
    TracerWalk out;
    out.triangle = tri;
    out.position = x;
    constexpr int kMaxReflections = 8, kMaxCrossings = 100000;
    int fromEdge = -1;
    while (norm(d) > 0) {
        if (out.crossings + out.reflections >= kMaxCrossings) {
            out.fate = TracerFate::Held;
            return out;
        }
        const auto w0 = mesh.weights(out.triangle, out.position);
        const auto w1 = mesh.weights(out.triangle, out.position + d);
        double s = 1;
        int edge = -1;
        for (int e = 0; e < 3; ++e) {
            if (e == fromEdge)
                continue;
            const double dw = w1[size_t(e)] - w0[size_t(e)];
            if (dw >= 0 || w1[size_t(e)] >= 0)
                continue;
            const double se = std::clamp(w0[size_t(e)] / -dw, 0., 1.);
            if (se < s) {
                s = se;
                edge = e;
            }
        }
        if (edge < 0) {
            out.position += d;
            return out;
        }
        const QPointF hit = out.position + d * s;
        QPointF rest = d * (1 - s);
        const int neighbor = mesh.display->neighbors[size_t(out.triangle)][size_t(edge)];
        const bool open = neighbor >= 0 && field.wet(neighbor);
        if (open) {
            int entry = -1;
            for (int k = 0; k < 3; ++k)
                if (mesh.display->neighbors[size_t(neighbor)][size_t(k)] == out.triangle)
                    entry = k;
            out.position = hit;
            out.triangle = neighbor;
            fromEdge = entry;
            d = rest;
            ++out.crossings;
            if (visited)
                visited->push_back(neighbor);
            continue;
        }
        if (neighbor < 0 && field.edgeFlux(out.triangle, edge) > 0) {
            out.fate = TracerFate::ExitedBoundary;
            out.exitTriangle = out.triangle;
            out.exitEdge = edge;
            out.position = hit;
            return out;
        }
        if (++out.reflections > kMaxReflections) {
            out.fate = TracerFate::Held;
            out.position = hit;
            return out;
        }
        const auto &ids = mesh.display->triangles[size_t(out.triangle)];
        const QPointF a = mesh.display->vertices[ids[(edge + 1) % 3]],
                      b = mesh.display->vertices[ids[(edge + 2) % 3]];
        const QPointF t = (b - a) / norm(b - a);
        const QPointF n(-t.y(), t.x());
        rest -= n * (2 * QPointF::dotProduct(rest, n));
        out.position = hit;
        fromEdge = edge;
        d = rest;
    }
    return out;
}

TracerWalk transport(const TracerMesh &mesh, const TracerField &field, int tri, QPointF x,
                     double dt, TracerRng &rng, const TracerStepLimits &limits,
                     std::vector<int> *visited)
{
    TracerWalk state;
    state.triangle = tri;
    state.position = x;
    double remaining = dt;
    for (int step = 0; remaining > 0; ++step) {
        if (step >= limits.maxSubsteps) {
            state.fate = TracerFate::Held;
            return state;
        }
        const auto w = mesh.weights(state.triangle, state.position);
        QPointF u = field.velocity(state.triangle, w);
        const QPointF a = field.drift(state.triangle, w);
        const double speed = norm(u + a), maxD = field.maxDispersion(state.triangle);
        if (speed <= 0 && maxD <= 0)
            return state;
        const double altitude = mesh.minAltitude[size_t(state.triangle)];
        double sub = remaining;
        if (speed > 0)
            sub = std::min(sub, limits.courant * altitude / speed);
        if (maxD > 0)
            sub = std::min(sub, limits.diffusionNumber * altitude * altitude / (2 * maxD));
        const auto wm = mesh.weights(state.triangle, state.position + (u + a) * (sub * .5));
        if (*std::min_element(wm.begin(), wm.end()) >= 0)
            u = field.velocity(state.triangle, wm);
        QPointF d = (u + a) * sub;
        if (maxD > 0) {
            // Ito: the tensor at the start point. B is the Cholesky factor of 2 D dt.
            const auto D = field.dispersion(state.triangle, w);
            const double b11 = std::sqrt(2 * D.xx * sub);
            const double b21 = b11 > 0 ? 2 * D.xy * sub / b11 : 0.;
            const double b22 = std::sqrt(std::max(0., 2 * D.yy * sub - b21 * b21));
            const double xi1 = rng.normal(), xi2 = rng.normal();
            d += QPointF(b11 * xi1, b21 * xi1 + b22 * xi2);
        }
        const auto walk = walkDisplacement(mesh, field, state.triangle, state.position, d, visited);
        state.triangle = walk.triangle;
        state.position = walk.position;
        state.crossings += walk.crossings;
        state.reflections += walk.reflections;
        if (walk.fate != TracerFate::Moving) {
            state.fate = walk.fate;
            state.exitTriangle = walk.exitTriangle;
            state.exitEdge = walk.exitEdge;
            return state;
        }
        remaining -= sub;
    }
    return state;
}

TracerWalk advect(const TracerMesh &mesh, const TracerField &field, int tri, QPointF x, double dt,
                  double courant, int maxSubsteps)
{
    TracerRng rng;
    TracerStepLimits limits;
    limits.courant = courant;
    limits.maxSubsteps = maxSubsteps;
    return transport(mesh, field, tri, x, dt, rng, limits);
}

} // namespace openswmmvis::particles
