/**
 * @file      sectiongeometrysnap.cpp
 * @brief     Where a dragged boundary vertex snaps to (issue #15).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/sectiongeometrysnap.h"

#include <cmath>

namespace openswmmvis::sectionview
{

SectionSnapResult snapVertexPosition(const QPointF &raw, int moving,
                                     const QVector<sectiongeometry::SectionVertex> &vertices,
                                     const SectionSnapOptions &options)
{
    SectionSnapResult r;
    r.point = raw;
    const int n = int(vertices.size());
    const double tol = options.tolerance;
    const double tolY = options.toleranceY > 0.0 ? options.toleranceY : tol;

    // 1. Another vertex's X or Y, the nearest on each axis.
    if (options.vertices && tol > 0.0) {
        double bestX = tol, bestY = tolY;
        for (int i = 0; i < n; ++i) {
            if (i == moving)
                continue;
            const double dx = std::abs(raw.x() - vertices[i].x);
            const double dy = std::abs(raw.y() - vertices[i].y);
            if (dx < bestX) {
                bestX = dx;
                r.point.setX(vertices[i].x);
                r.alignedXWith = i;
            }
            if (dy < bestY) {
                bestY = dy;
                r.point.setY(vertices[i].y);
                r.alignedYWith = i;
            }
        }
    }

    // 2. A 45-degree diagonal from a neighbor, when no axis aligned.
    if (options.angles && tol > 0.0 && r.alignedXWith < 0 && r.alignedYWith < 0 && moving >= 0 &&
        moving < n && n > 1) {
        // Measured square to the line as drawn: V times taller, the 1:1 line is V times steeper.
        const double v = tol / tolY;
        const double drawn = std::sqrt(1.0 + 1.0 / (v * v)); // sqrt(2) when true to scale
        double best = tol;
        for (int from : {(moving + n - 1) % n, (moving + 1) % n}) {
            const QPointF o(vertices[from].x, vertices[from].y);
            const QPointF d = raw - o;
            for (double s : {1.0, -1.0}) { // y - oy = s (x - ox)
                const double off = (d.y() - s * d.x()) / drawn;
                if (std::abs(off) < best) {
                    best = std::abs(off);
                    const double t = 0.5 * (d.x() + s * d.y()); // foot of the perpendicular
                    r.point = o + QPointF(t, s * t);
                    r.angleFrom = from;
                }
            }
        }
    }

    // 3. The grid, for each axis still free.
    if (options.grid && options.gridStep > 0.0 && r.angleFrom < 0) {
        const double g = options.gridStep;
        const double gy = options.gridStepY > 0.0 ? options.gridStepY : g;
        if (r.alignedXWith < 0) {
            r.point.setX(std::round(raw.x() / g) * g);
            r.gridX = true;
        }
        if (r.alignedYWith < 0) {
            r.point.setY(std::round(raw.y() / gy) * gy);
            r.gridY = true;
        }
    }
    return r;
}

} // namespace openswmmvis::sectionview
