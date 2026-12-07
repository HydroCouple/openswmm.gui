/**
 * @file      axisnumberformat.h
 * @brief     Applies a NumberFormat to a QValueAxis, keeping General axes in step with their ticks,
 *            and keeps a value axis's ticks on round values.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_PLOT_AXISNUMBERFORMAT_H
#define OPENSWMMVIS_PLOT_AXISNUMBERFORMAT_H

#include "plot/numberformat.h"

#include <QList>

class QValueAxis;

namespace openswmmvis::plot
{

/*! \brief The tick values \a axis draws.
 * @param[in] axis Borrowed axis; null gives an empty list.
 * @return tickCount() values evenly spaced from min() to max(), or for dynamic ticks
 *         tickAnchor() + k * tickInterval() inside the range (at most 1000); empty when the
 *         range or interval is empty.
 */
[[nodiscard]] QList<double> axisTickValues(const QValueAxis *axis);

/*! \brief Set \a axis's label format from \a format.
 *
 *  General follows the axis: its spec is recomputed with axisLabelSpec() whenever the range or
 *  ticks change. Any other mode, and every QCategoryAxis, gets `format.printfSpec()` once. A
 *  later call replaces the follow-up an earlier one installed.
 * @param[in,out] axis Borrowed axis; null is ignored.
 * @param[in] format Axis number format.
 */
void applyAxisNumberFormat(QValueAxis *axis, const NumberFormat &format);

/// The steps followRoundTicks() puts an axis's ticks on.
enum class TickSteps {
    Decimal, ///< 1, 2, 2.5 or 5 x 10^n (roundTickStep()).
    Hours, ///< 1, 2, 3, 6, 12 or 24 h; decimal below an hour, whole days beyond (roundHourStep()).
};

/*! \brief Put \a axis's ticks on round values from now on.
 *
 *  An even split of a padded or zoomed range puts ticks on values such as -2284, 10278, 22839;
 *  this keeps the range and draws ticks at multiples of roundTickStep() of it from 0
 *  (QValueAxis::TicksDynamic), refit as the minimum or maximum changes, before Qt Charts lays the
 *  axis out for the new range. A General format follows the new ticks. A QCategoryAxis (and so a
 *  UtcTimeAxis) keeps its own ticks.
 * @param[in,out] axis Borrowed axis; null is ignored. A later call replaces the earlier one.
 * @param[in] steps Decimal steps, or clock hours for an axis in hours (tidal curve, unit
 *            hydrograph).
 */
void followRoundTicks(QValueAxis *axis, TickSteps steps = TickSteps::Decimal);

} // namespace openswmmvis::plot

#endif // OPENSWMMVIS_PLOT_AXISNUMBERFORMAT_H
