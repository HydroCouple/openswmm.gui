/**
 * @file      sectionconversion.cpp
 * @brief     Another section's shape as an XPOLYGON boundary the engine compiles (issue #15).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "sectiongeometry/sectionconversion.h"

#include <openswmm/engine/openswmm_xsect.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace openswmmvis::sectiongeometry
{

namespace
{
constexpr int kMinVertices = 3;     // a boundary encloses area with three vertices at least
constexpr int kPiecesExhausted = 5; // swmm_xsect_validate_boundary's PIECES_EXHAUSTED

/*! Vertices in the order removal smallest triangle first takes them out. */
struct Ranking {
    QVector<int> order; ///< Removed vertices, first removed first; the rest are never removed.
    int free = 0;       ///< The first `free` removals were repeated points or points on a line.
};

/*! Twice the area of the triangle \p a, \p b, \p c. */
double doubleArea(const SectionVertex &a, const SectionVertex &b, const SectionVertex &c)
{
    return std::abs((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y));
}

/*! Visvalingam-Whyatt on the closed boundary \p v, down to kMinVertices. A vertex whose triangle
 *  has no area costs nothing; the lowest and highest points are otherwise never removed. */
Ranking rank(const QVector<SectionVertex> &v)
{
    Ranking r;
    const int n = int(v.size());
    if (n <= kMinVertices)
        return r;
    double xMin = v[0].x, xMax = v[0].x, yMin = v[0].y, yMax = v[0].y;
    for (const SectionVertex &p : v) {
        xMin = std::min(xMin, p.x);
        xMax = std::max(xMax, p.x);
        yMin = std::min(yMin, p.y);
        yMax = std::max(yMax, p.y);
    }
    // Rounding, relative to the boundary's size, separates "on a line" from "a slight bend".
    const double flat = 1e-12 * ((xMax - xMin) * (xMax - xMin) + (yMax - yMin) * (yMax - yMin));
    QVector<int> prev(n), next(n);
    for (int i = 0; i < n; ++i) {
        prev[i] = (i + n - 1) % n;
        next[i] = (i + 1) % n;
    }
    const auto cost = [&](int i) {
        const double a = doubleArea(v[prev[i]], v[i], v[next[i]]);
        if (a <= flat)
            return 0.0;
        return v[i].y == yMin || v[i].y == yMax ? std::numeric_limits<double>::infinity() : a;
    };
    QVector<double> c(n);
    QVector<bool> gone(n, false);
    for (int i = 0; i < n; ++i)
        c[i] = cost(i);
    bool free = true;
    for (int left = n; left > kMinVertices; --left) {
        int best = -1;
        for (int i = 0; i < n; ++i)
            if (!gone[i] && (best < 0 || c[i] < c[best]))
                best = i;
        if (std::isinf(c[best]))
            break; // only the lowest and highest points are left
        free = free && c[best] == 0.0;
        r.free += free ? 1 : 0;
        gone[best] = true;
        r.order.push_back(best);
        next[prev[best]] = next[best];
        prev[next[best]] = prev[best];
        c[prev[best]] = cost(prev[best]);
        c[next[best]] = cost(next[best]);
    }
    return r;
}

/*! \p v without the first \p removed vertices of \p r, in their original order. */
QVector<SectionVertex> without(const QVector<SectionVertex> &v, const Ranking &r, int removed)
{
    QVector<bool> gone(v.size(), false);
    for (int k = 0; k < std::min(removed, int(r.order.size())); ++k)
        gone[r.order[k]] = true;
    QVector<SectionVertex> out;
    out.reserve(v.size() - removed);
    for (int i = 0; i < v.size(); ++i)
        if (!gone[i])
            out.push_back(v[i]);
    return out;
}

/*! The engine's verdict on the straight-segment boundary \p v (0 when it compiles). */
int verdict(const QVector<SectionVertex> &v, bool open)
{
    QVector<double> x, y;
    x.reserve(v.size());
    y.reserve(v.size());
    for (const SectionVertex &p : v) {
        x.push_back(p.x);
        y.push_back(p.y);
    }
    int code = -1;
    if (swmm_xsect_validate_boundary(x.constData(), y.constData(), nullptr, int(v.size()),
                                     open ? 1 : 0, &code, nullptr, nullptr, nullptr,
                                     nullptr) != SWMM_OK)
        return -1;
    return code;
}

} // namespace

QVector<SectionVertex> transectBoundary(const QVector<QPair<double, double>> &points,
                                        double stationMultiplier)
{
    if (points.size() < 2)
        return {};
    const double m = stationMultiplier == 0.0 ? 1.0 : stationMultiplier;
    double lo = points[0].second, hi = lo;
    for (const auto &p : points) {
        lo = std::min(lo, p.second);
        hi = std::max(hi, p.second);
    }
    if (!(hi > lo))
        return {};
    QVector<SectionVertex> v;
    v.reserve(points.size() + 2);
    if (points.first().second < hi)
        v.push_back({points.first().first * m, hi - lo, 0.0});
    for (const auto &p : points)
        v.push_back({p.first * m, p.second - lo, 0.0});
    if (points.last().second < hi)
        v.push_back({points.last().first * m, hi - lo, 0.0});
    return v;
}

QVector<SectionVertex> simplifiedBoundary(const QVector<SectionVertex> &boundary, int count)
{
    count = std::max(count, kMinVertices);
    if (boundary.size() <= count)
        return boundary;
    return without(boundary, rank(boundary), int(boundary.size()) - count);
}

FittedBoundary fitBoundaryToEngine(const QVector<SectionVertex> &boundary, bool open)
{
    FittedBoundary fit;
    const int n = int(boundary.size());
    const Ranking r = rank(boundary);
    fit.sourceCount = n - r.free;
    if (fit.sourceCount < kMinVertices)
        return fit;
    const auto keep = [&](int count) { return without(boundary, r, n - count); };

    fit.code = verdict(keep(fit.sourceCount), open);
    if (fit.code == 0) {
        fit.vertices = keep(fit.sourceCount);
        return fit;
    }
    if (fit.code != kPiecesExhausted)
        return fit; // removing vertices would change what was drawn, not fit it
    // The most vertices that compile: fewer vertices, fewer depths, fewer pieces.
    int lo = kMinVertices, hi = fit.sourceCount - 1;
    if (verdict(keep(lo), open) != 0)
        return fit;
    while (lo < hi) {
        const int mid = (lo + hi + 1) / 2;
        if (verdict(keep(mid), open) == 0)
            lo = mid;
        else
            hi = mid - 1;
    }
    fit.vertices = keep(lo);
    return fit;
}

} // namespace openswmmvis::sectiongeometry
