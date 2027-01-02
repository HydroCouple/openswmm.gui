#ifndef TOOLTIPFORMATTER_H
#define TOOLTIPFORMATTER_H

/**
 * @file      tooltipformatter.h
 * @brief     One layout for every tooltip: a readable width, a bold title, paragraphs and lists.
 *
 * Qt shows a plain-text tooltip on one line, however long it is. The filter here lays out each
 * tooltip as Qt shows it, whatever set it (a widget, an action, an item view, a form file, an
 * extension or a direct QToolTip::showText call). The tooltip properties themselves keep their
 * plain text, so they are written and tested as plain sentences:
 *  - do not break lines by hand to fit a width; a line break starts a new paragraph;
 *  - "Name\nWhat it does." shows the name as a bold title;
 *  - a blank line separates groups; a line that starts with "• " is a list item.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QFont>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QString>

#include <optional>

class QWidget;

namespace openswmmvis::ui
{

/**
 * @brief Lay out a tooltip in the standard form.
 * @param[in] text Plain or rich tooltip text.
 * @param[in] font Font the tooltip is drawn with; the width limit follows its metrics.
 * @return \a text itself when it is plain and fits on one line, else rich text no wider than the
 *   limit. Plain text is escaped. A result passed in again comes back unchanged.
 */
QString standardToolTip(const QString &text, const QFont &font);

/** @brief Application event filter that shows every tooltip through standardToolTip(). */
class ToolTipFormatter : public QObject
{
    Q_OBJECT

public:
    /** @param[in] parent Optional owner. The caller installs the filter on the application. */
    explicit ToolTipFormatter(QObject *parent = nullptr);

    /** @return Always false: no event is consumed. */
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QPointer<QWidget> mTip;      ///< Qt's tooltip label, while one is shown.
    QString mSource;             ///< Text the shown tooltip was laid out from.
    QPointer<QWidget> mOwner;    ///< Widget the shown tooltip belongs to.
    std::optional<QPoint> mHold; ///< Where a repeated tooltip must stay.
};

} // namespace openswmmvis::ui

#endif // TOOLTIPFORMATTER_H
