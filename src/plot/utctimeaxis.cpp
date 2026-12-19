/**
 * @file      utctimeaxis.cpp
 * @brief     Implementation of UtcTimeAxis — see the header for why this exists.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "plot/utctimeaxis.h"

#include <QFontMetricsF>
#include <QHash>
#include <QTimeZone>

#include <algorithm>
#include <cmath>

namespace openswmmvis::plot
{

UtcTimeAxis::UtcTimeAxis(QObject *parent) : QCategoryAxis(parent)
{
    // Labels sit ON their tick value rather than centered in the band between
    // two categories, which is what makes a category axis read as a time axis.
    // Matches the existing use in patterneditordialog.cpp.
    setLabelsPosition(QCategoryAxis::AxisLabelsPositionOnValue);
    // The category "start" is the left edge of the range; without it the first
    // label is placed relative to 0 (1970) and every tick lands off-screen.
    setStartValue(0.0);
    // QChart::zoomIn / scroll / zoomReset and the qreal setRange overloads
    // move the numeric range without touching m_minMs/m_maxMs: follow them.
    connect(this, &QValueAxis::rangeChanged, this, &UtcTimeAxis::onValueRangeChanged);
}

UtcTimeAxis::~UtcTimeAxis() = default;

void UtcTimeAxis::setFormat(const QString &format)
{
    if (m_format == format)
        return;
    m_format = format;
    rebuildLabels();
}

void UtcTimeAxis::followPlotWidth(QChart *chart)
{
    if (!chart || m_chart == chart)
        return;
    m_chart = chart;
    // followedTicks() keeps whole labels apart; Qt's equal share would cut them.
    setTruncateLabels(false);
    connect(chart, &QChart::plotAreaChanged, this, &UtcTimeAxis::rebuildLabels);
    connect(this, &QAbstractAxis::labelsFontChanged, this, &UtcTimeAxis::rebuildLabels);
    rebuildLabels();
}

QList<std::pair<qint64, QString>> UtcTimeAxis::followedLabels() const
{
    const QRectF plot = m_chart->plotArea();
    const double span = double(m_maxMs - m_minMs);
    if (!(plot.width() > 0.0) || !(span > 0.0))
        return {};
    const double pxPerMs = plot.width() / span;
    const QFontMetricsF metrics(labelsFont());
    // A label's box is its widest line plus 0.5 px of document margin each side (Qt Charts).
    const auto widthOf = [&metrics](const QString &html) {
        double widest = 0.0;
        for (const QString &line : html.split(QStringLiteral("<br>")))
            widest = std::max(widest, metrics.horizontalAdvance(line));
        return widest + 1.0;
    };

    // Context: the format's date and time parts (split at its first space). Within a day the
    // ticks read the time, and the first one and each one on a new date add the date below
    // it; steps of a day or more read the date. A format with no space is used whole.
    const int split = int(m_format.indexOf(QLatin1Char(' ')));
    const QString datePart = split > 0 ? m_format.left(split) : QString();
    const QString timePart = split > 0 ? m_format.mid(split + 1).trimmed() : QString();
    const auto label = [&](qint64 ms, bool subDay, bool withDate) {
        const QDateTime t = QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC);
        if (datePart.isEmpty() || timePart.isEmpty())
            return t.toString(m_format);
        if (!subDay)
            return t.toString(datePart);
        return withDate ? t.toString(timePart) + QStringLiteral("<br>") + t.toString(datePart)
                        : t.toString(timePart);
    };

    // The finest step the format can show: no step finer than its smallest field.
    constexpr qint64 kSecond = 1000, kMinute = 60 * kSecond, kHour = 60 * kMinute,
                     kDay = 24 * kHour;
    const QString f = m_format;
    const qint64 finest = f.contains(QLatin1Char('s'))                                   ? kSecond
                          : f.contains(QLatin1Char('m'))                                 ? kMinute
                          : f.contains(QLatin1Char('H')) || f.contains(QLatin1Char('h')) ? kHour
                          : f.contains(QLatin1Char('d'))                                 ? kDay
                                                         : 0; // months and years
    struct Step {
        qint64 ms;  ///< Fixed step, or 0 for a calendar step...
        int months; ///< ...of this many months.
    };
    QList<Step> steps;
    for (qint64 ms : {kSecond,      2 * kSecond,  5 * kSecond, 10 * kSecond, 15 * kSecond,
                      30 * kSecond, kMinute,      2 * kMinute, 5 * kMinute,  10 * kMinute,
                      15 * kMinute, 30 * kMinute, kHour,       2 * kHour,    3 * kHour,
                      6 * kHour,    12 * kHour,   kDay,        2 * kDay,     7 * kDay})
        steps.append({ms, 0});
    for (int months : {1, 2, 3, 6, 12, 24, 60, 120, 240, 600, 1200})
        steps.append({0, months});
    // Labels stay inside the chart: Qt hides one that starts left of the axis (the chart's
    // margin), and the view clips one past its right side.
    const double leftRoom = plot.left() - m_chart->margins().left();
    const double rightRoom = m_chart->size().width() - plot.right() - 1.0;
    for (const Step &step : std::as_const(steps)) {
        if (step.ms && step.ms < finest)
            continue;
        const bool subDay = step.ms && step.ms < kDay;
        const qint64 minStepMs = step.ms ? step.ms : step.months * 28 * kDay;
        // Cheap check before listing the ticks: the narrowest label must fit one step.
        if (minStepMs * pxPerMs < widthOf(label(m_minMs, subDay, false)) + 8.0)
            continue;
        QList<qint64> ticks;
        if (step.ms) {
            // Epoch-aligned: hour multiples of a day fall on UTC midnight.
            for (double t = std::ceil(double(m_minMs) / step.ms) * step.ms; t <= m_maxMs;
                 t += step.ms)
                ticks.append(qint64(t));
        } else {
            const QDate first = QDateTime::fromMSecsSinceEpoch(m_minMs, QTimeZone::UTC).date();
            int index = first.year() * 12 + first.month() - 1;
            index -= index % step.months;
            for (;; index += step.months) {
                const qint64 t =
                    QDateTime(QDate(index / 12, index % 12 + 1, 1), QTime(0, 0), QTimeZone::UTC)
                        .toMSecsSinceEpoch();
                if (t > m_maxMs)
                    break;
                if (t >= m_minMs)
                    ticks.append(t);
            }
        }
        // Label, then drop ticks whose label would leave the chart; dropping the first one moves
        // the date to the next, so label again until nothing more drops.
        QList<std::pair<qint64, QString>> labels;
        for (bool dropped = true; dropped;) {
            dropped = false;
            labels.clear();
            QDate previous;
            for (qint64 t : std::as_const(ticks)) {
                const QDate date = QDateTime::fromMSecsSinceEpoch(t, QTimeZone::UTC).date();
                labels.append({t, label(t, subDay, date != previous)});
                previous = date;
            }
            for (qsizetype i = 0; i < labels.size(); ++i) {
                const double x = (labels[i].first - m_minMs) * pxPerMs;
                const double half = widthOf(labels[i].second) / 2.0;
                if (x - half < -leftRoom || x + half > plot.width() + rightRoom) {
                    ticks.removeAt(i);
                    dropped = true;
                    break;
                }
            }
        }
        bool apart = true;
        for (qsizetype i = 1; i < labels.size() && apart; ++i)
            apart = (labels[i].first - labels[i - 1].first) * pxPerMs >=
                    (widthOf(labels[i].second) + widthOf(labels[i - 1].second)) / 2.0 + 8.0;
        if (!apart)
            continue;
        // QCategoryAxis keys categories by text, so a time read on two dates needs another key:
        // an HTML comment, which Qt Charts does not draw (labels are rich text).
        QHash<QString, int> seen;
        for (auto &entry : labels)
            if (const int n = seen[entry.second]++; n > 0)
                entry.second += QStringLiteral("<!--%1-->").arg(n);
        return labels;
    }
    return {};
}

void UtcTimeAxis::setTickCount(int count)
{
    const int n = std::max(2, count);
    if (m_tickCount == n)
        return;
    m_tickCount = n;
    rebuildLabels();
}

void UtcTimeAxis::setRange(const QDateTime &min, const QDateTime &max)
{
    if (!min.isValid() || !max.isValid())
        return;
    setRangeMs(min.toMSecsSinceEpoch(), max.toMSecsSinceEpoch());
}

void UtcTimeAxis::setMin(const QDateTime &min)
{
    if (!min.isValid())
        return;
    setRangeMs(min.toMSecsSinceEpoch(), m_maxMs);
}

void UtcTimeAxis::setMax(const QDateTime &max)
{
    if (!max.isValid())
        return;
    setRangeMs(m_minMs, max.toMSecsSinceEpoch());
}

void UtcTimeAxis::setRangeMs(qint64 minMs, qint64 maxMs)
{
    if (maxMs < minMs)
        std::swap(minMs, maxMs);
    if (m_minMs == minMs && m_maxMs == maxMs)
        return; // no-op guard: panel sync connects both ways
    m_minMs = minMs;
    m_maxMs = maxMs;
    rebuildLabels();
    emit rangeChangedUtc(min(), max());
}

void UtcTimeAxis::onValueRangeChanged(qreal min, qreal max)
{
    if (m_rebuilding)
        return; // our own QValueAxis::setRange in rebuildLabels()
    setRangeMs(qRound64(min), qRound64(max));
}

QDateTime UtcTimeAxis::min() const
{
    return QDateTime::fromMSecsSinceEpoch(m_minMs, Qt::UTC);
}

QDateTime UtcTimeAxis::max() const
{
    return QDateTime::fromMSecsSinceEpoch(m_maxMs, Qt::UTC);
}

void UtcTimeAxis::rebuildLabels()
{
    // QCategoryAxis has no clear(); remove by name, as patterneditordialog does.
    const QStringList existing = categoriesLabels();
    for (const QString &label : existing)
        remove(label);

    m_rebuilding = true;
    if (m_maxMs <= m_minMs) {
        // Degenerate range (a single point, or nothing plotted yet). Leave the
        // axis label-less rather than emitting one tick at an arbitrary value.
        QValueAxis::setRange(static_cast<qreal>(m_minMs), static_cast<qreal>(m_minMs + 1));
        setStartValue(static_cast<qreal>(m_minMs));
        m_rebuilding = false;
        return;
    }

    // A category is the interval (previous end, end] and is labeled at its
    // end, so the range minimum can only carry a label if a category ENDS
    // there: start the first category 1 ms before the range (off-screen).
    setStartValue(static_cast<qreal>(m_minMs - 1));
    QValueAxis::setRange(static_cast<qreal>(m_minMs), static_cast<qreal>(m_maxMs));
    m_rebuilding = false;

    QList<std::pair<qint64, QString>> labels;
    if (m_chart) {
        labels = followedLabels();
    } else {
        // Tick i sits at min + i/(n-1) of the span: both edges labeled, as
        // QDateTimeAxis does.
        const qint64 span = m_maxMs - m_minMs;
        const int n = m_tickCount;
        for (int i = 0; i <= n - 1; ++i) {
            const qint64 ms = m_minMs + (span * i) / (n - 1);
            // Qt::UTC is the entire point of this class.
            labels.append({ms, QDateTime::fromMSecsSinceEpoch(ms, Qt::UTC).toString(m_format)});
        }
    }
    for (const auto &[ms, label] : std::as_const(labels)) {
        // Duplicate labels would collide in QCategoryAxis' name-keyed map — a
        // short format over a short span can round two ticks to the same text.
        if (categoriesLabels().contains(label))
            continue;
        append(label, static_cast<qreal>(ms));
    }
}

} // namespace openswmmvis::plot
