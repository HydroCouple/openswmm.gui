/**
 * @file      axisnumberformat.cpp
 * @brief     Applies a NumberFormat to a QValueAxis, keeping General axes in step with their ticks.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "plot/axisnumberformat.h"

#include <QCategoryAxis>
#include <QValueAxis>

#include <cmath>

namespace openswmmvis::plot
{

namespace
{
/// objectName of the child that carries a General axis's follow-up connections.
constexpr auto kFollowerName = "openswmmvisAxisNumberFormat";
/// objectName of the child that carries followRoundTicks()'s connection.
constexpr auto kRoundTicksName = "openswmmvisAxisRoundTicks";
} // namespace

QList<double> axisTickValues(const QValueAxis *axis)
{
    QList<double> ticks;
    if (!axis || !(axis->max() > axis->min()))
        return ticks;
    const double min = axis->min();
    const double max = axis->max();
    if (axis->tickType() == QValueAxis::TicksDynamic) {
        const double interval = axis->tickInterval();
        if (!(interval > 0.0) || !std::isfinite(interval))
            return ticks;
        const double anchor = axis->tickAnchor();
        const double first = anchor + std::ceil((min - anchor) / interval) * interval;
        for (int k = 0; k < 1000; ++k) {
            const double t = first + k * interval;
            if (t > max + 1e-9 * interval)
                break;
            ticks.append(t);
        }
        return ticks;
    }
    const int count = axis->tickCount();
    for (int i = 0; i < count; ++i)
        ticks.append(min + i * (max - min) / (count - 1));
    return ticks;
}

void applyAxisNumberFormat(QValueAxis *axis, const NumberFormat &format)
{
    if (!axis)
        return;
    delete axis->findChild<QObject *>(QLatin1String(kFollowerName), Qt::FindDirectChildrenOnly);
    // A category axis labels its categories, not evenly spaced ticks.
    if (format.mode != NumberFormatMode::General || qobject_cast<QCategoryAxis *>(axis)) {
        axis->setLabelFormat(format.printfSpec());
        return;
    }
    auto *follower = new QObject(axis);
    follower->setObjectName(QLatin1String(kFollowerName));
    const auto update = [axis, format] {
        axis->setLabelFormat(axisLabelSpec(format, axisTickValues(axis)));
    };
    QObject::connect(axis, &QValueAxis::rangeChanged, follower, update);
    QObject::connect(axis, &QValueAxis::tickCountChanged, follower, update);
    QObject::connect(axis, &QValueAxis::tickIntervalChanged, follower, update);
    QObject::connect(axis, &QValueAxis::tickAnchorChanged, follower, update);
    QObject::connect(axis, &QValueAxis::tickTypeChanged, follower, update);
    update();
}

void followRoundTicks(QValueAxis *axis, TickSteps steps)
{
    if (!axis || qobject_cast<QCategoryAxis *>(axis))
        return;
    delete axis->findChild<QObject *>(QLatin1String(kRoundTicksName), Qt::FindDirectChildrenOnly);
    auto *follower = new QObject(axis);
    follower->setObjectName(QLatin1String(kRoundTicksName));
    const auto update = [axis, steps] {
        const double span = axis->max() - axis->min();
        const double step = steps == TickSteps::Hours ? roundHourStep(span) : roundTickStep(span);
        if (!(step > 0.0))
            return;
        axis->setTickAnchor(0.0);
        axis->setTickInterval(step);
        axis->setTickType(QValueAxis::TicksDynamic);
    };
    // Qt Charts lays the axis out on a private range signal, emitted after minChanged/maxChanged
    // but before the public rangeChanged: a step still sized for the old range there makes one
    // label per step (millions when one sample grows to two).
    QObject::connect(axis, &QValueAxis::minChanged, follower, update);
    QObject::connect(axis, &QValueAxis::maxChanged, follower, update);
    update();
}

} // namespace openswmmvis::plot
