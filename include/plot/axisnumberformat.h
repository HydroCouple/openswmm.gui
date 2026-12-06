/**
 * @file      axisnumberformat.h
 * @brief     Applies a NumberFormat to a QValueAxis, keeping General axes in step with their ticks.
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

} // namespace openswmmvis::plot

#endif // OPENSWMMVIS_PLOT_AXISNUMBERFORMAT_H
