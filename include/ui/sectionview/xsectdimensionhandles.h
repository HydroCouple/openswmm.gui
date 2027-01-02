/**
 * @file      xsectdimensionhandles.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — the dimension handles of a parametric cross-section: where each of its
 *            geometry values can be grabbed on the drawing, and the value a drag gives.
 *
 * One handle per geometry value that is a length or a slope on the drawing: the depth at the
 * crown, a width at the side, a TRAPEZOIDAL section's bottom width and side slopes, a filled pipe's
 * fill, a RECT_TRIANGULAR section's triangle, the bottom or top radius of RECT_ROUND and
 * MOD_BASKETHANDLE, and a POWER section's exponent. A handle sits on the engine's outline for the
 * values, and a drag moves it with the pointer along its axis: the value at a point inverts the
 * engine's own geometry for the shape. A standard-size ellipse or arch (a size code) and values
 * that are not lengths (a force main's roughness) have no handle.
 *
 * Positions are in the section drawing's coordinates: x across the centerline, y up from the
 * invert, in the geometry values' units. A FILLED_CIRCULAR pipe is measured from its own invert,
 * below the fill, so the pipe stays put while its fill is dragged.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONVIEW_XSECTDIMENSIONHANDLES_H
#define OPENSWMMVIS_SECTIONVIEW_XSECTDIMENSIONHANDLES_H

#include <QPointF>
#include <QVector>
#include <Qt>

#include <array>

namespace openswmmvis::sectionview
{

/*! \brief One dimension handle of a parametric section. */
struct XsectDimensionHandle {
    int slot = 0;                        ///< The geometry value it sets, 1 to 4.
    QPointF anchor;                      ///< Where it sits on the drawing.
    Qt::Orientation axis = Qt::Vertical; ///< The direction it is dragged in.
};

/*! \brief The dimension handles of \p shape (a SWMM_XSECT_* code) at \p geom, for values the
 *  engine takes.
 * @return The handles, by slot; none for a shape without dimension handles. */
QVector<XsectDimensionHandle> xsectDimensionHandles(int shape, const std::array<double, 4> &geom);

/*! \brief The value of geometry value \p slot when its handle is dragged to \p point, from \p geom
 *  at the start of the drag: the value whose handle is at \p point along the handle's axis, or,
 *  past the shape's limits, the nearest value the engine takes (found with the engine's own
 *  section, in meters when \p si, feet otherwise).
 * @return The new value; \p geom's value when \p slot has no handle. */
double xsectDimensionValue(int shape, int slot, const std::array<double, 4> &geom,
                           const QPointF &point, bool si);

/*! \brief \p value (from xsectDimensionValue) rounded to \p decimals places, for a box that
 *  holds that many: where the rounding takes it past a limit the engine refuses, it steps back
 *  toward \p geom's value one place at a time, and a length above 0 does not round to 0.
 * @return The rounded value; \p geom's value when no rounded value near \p value is taken. */
double xsectDimensionRounded(int shape, int slot, const std::array<double, 4> &geom, double value,
                             int decimals, bool si);

} // namespace openswmmvis::sectionview

#endif // OPENSWMMVIS_SECTIONVIEW_XSECTDIMENSIONHANDLES_H
