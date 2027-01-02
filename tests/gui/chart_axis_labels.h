/**
 * @file      chart_axis_labels.h
 * @brief     Test helper: the tick labels Qt Charts drew on one side of a chart.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 *
 * Qt Charts gives each horizontal tick label the axis width divided by the tick count, minus 8 px,
 * cuts a wider label to "..." and hides a label that runs past the axis (Qt 6.9 horizontalaxis.cpp).
 * These helpers read what was drawn, so a test can require every label whole and shown.
 */

#ifndef SWMMVIS_TESTS_GUI_CHART_AXIS_LABELS_H
#define SWMMVIS_TESTS_GUI_CHART_AXIS_LABELS_H

#include <QChart>
#include <QDir>
#include <QGraphicsItemGroup>
#include <QGraphicsTextItem>
#include <QList>
#include <QRectF>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <algorithm>

namespace chartaxislabels
{

/// One tick label as drawn.
struct Label {
    QString text; ///< Plain text Qt Charts set, "..." included when it cut the label.
    QRectF box;   ///< Bounding box in chart coordinates.
    bool shown;   ///< False when Qt Charts hid the label.
};

/**
 * @brief Tick labels on one side of the plot area, left to right or bottom to top.
 * @param chart Laid-out chart (shown, events processed).
 * @param side Qt::AlignBottom, Qt::AlignTop, Qt::AlignLeft or Qt::AlignRight.
 * @return The labels of every axis label group whose labels lie, on average, beyond that edge of
 *         the plot area (left/right tested first, so a y axis's bottom label is not an x label);
 *         axis titles and legend text are not in a label group, so they are not returned.
 */
inline QList<Label> tickLabels(QChart *chart, Qt::Alignment side)
{
    QList<Label> out;
    const QRectF plot = chart->plotArea();
    QList<QGraphicsItem *> stack = chart->childItems();
    while (!stack.isEmpty()) {
        QGraphicsItem *item = stack.takeLast();
        stack += item->childItems();
        if (!dynamic_cast<QGraphicsItemGroup *>(item))
            continue;
        QList<Label> group;
        QPointF mean;
        for (QGraphicsItem *child : item->childItems()) {
            auto *text = dynamic_cast<QGraphicsTextItem *>(child);
            if (!text || text->toPlainText().isEmpty())
                continue;
            const QRectF box = child->mapRectToItem(chart, child->boundingRect());
            group.append({text->toPlainText(), box, child->isVisibleTo(chart)});
            mean += box.center();
        }
        if (group.isEmpty())
            continue;
        mean /= group.size();
        Qt::Alignment groupSide = {};
        if (mean.x() < plot.left())
            groupSide = Qt::AlignLeft;
        else if (mean.x() > plot.right())
            groupSide = Qt::AlignRight;
        else if (mean.y() > plot.bottom())
            groupSide = Qt::AlignBottom;
        else if (mean.y() < plot.top())
            groupSide = Qt::AlignTop;
        if (groupSide == side)
            out += group;
    }
    const bool horizontal = side == Qt::AlignBottom || side == Qt::AlignTop;
    std::sort(out.begin(), out.end(), [horizontal](const Label &a, const Label &b) {
        return horizontal ? a.box.center().x() < b.box.center().x()
                          : a.box.center().y() > b.box.center().y();
    });
    return out;
}

/// The shown labels' text, in order.
inline QStringList shownTexts(const QList<Label> &labels)
{
    QStringList out;
    for (const Label &l : labels)
        if (l.shown)
            out << l.text;
    return out;
}

/**
 * @brief What is wrong with a side's labels, empty when every label is whole, shown and apart.
 * @param labels tickLabels() of one side.
 * @return One line per cut label ("..."), hidden label and overlapping pair of shown labels.
 */
inline QStringList faults(const QList<Label> &labels)
{
    QStringList out;
    const Label *previous = nullptr;
    for (const Label &l : labels) {
        if (l.text.contains(QLatin1String("...")))
            out << QStringLiteral("cut: \"%1\"").arg(l.text);
        if (!l.shown) {
            out << QStringLiteral("hidden: \"%1\"").arg(l.text);
            continue;
        }
        // Text items carry a few px of document margin; overlap means the glyph boxes meet.
        if (previous &&
            previous->box.adjusted(4, 4, -4, -4).intersects(l.box.adjusted(4, 4, -4, -4)))
            out << QStringLiteral("overlap: \"%1\" / \"%2\"").arg(previous->text, l.text);
        previous = &l;
    }
    return out;
}

/// One line describing a side's labels, for the evidence log.
inline QString describe(const QList<Label> &labels)
{
    QStringList parts;
    for (const Label &l : labels)
        parts << (l.shown ? l.text : QStringLiteral("(hidden %1)").arg(l.text));
    return parts.join(QStringLiteral(" | "));
}

/// Evidence folder for the axis format checks (AXIS_FORMATS_TEST_OUTPUT, in the source tree).
inline QString evidenceDir()
{
    const QString dir = QStringLiteral(AXIS_FORMATS_TEST_OUTPUT);
    QDir().mkpath(dir);
    return dir;
}

/**
 * @brief Fresh dialog layouts for the checks: QSettings goes to an empty INI folder in the
 *        evidence folder, so splitters saved by earlier runs cannot squeeze a chart.
 *        The default format is restored on destruction; the path stays (QSettings has no getter).
 */
class FreshSettings
{
public:
    FreshSettings() : m_format(QSettings::defaultFormat())
    {
        const QString dir = evidenceDir() + QStringLiteral("/settings");
        QDir(dir).removeRecursively();
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir);
    }
    ~FreshSettings() { QSettings::setDefaultFormat(m_format); }
    FreshSettings(const FreshSettings &) = delete;
    FreshSettings &operator=(const FreshSettings &) = delete;

private:
    QSettings::Format m_format;
};

} // namespace chartaxislabels

#endif // SWMMVIS_TESTS_GUI_CHART_AXIS_LABELS_H
