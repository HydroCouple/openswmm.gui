/**
 * @file      profilestationcursor.h
 * @brief     The station cursor both profiles draw: an orange line across the plot, a handle on
 *            the ground (where the marker stands in the views) and a dark one-line readout.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_PLOT_PROFILESTATIONCURSOR_H
#define OPENSWMMVIS_PLOT_PROFILESTATIONCURSOR_H

#include <QBrush>
#include <QColor>
#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <QRectF>
#include <QString>

#include <algorithm>
#include <cmath>

namespace ProfileStationCursor
{

/*! \brief The cursor's color, also the marker's on the map and in 3D. */
inline QColor color()
{
    return QColor(0xD9, 0x58, 0x0D);
}

/*! \brief How the cursor looks; the defaults are the mock's. */
struct Style {
    QPen line{color(), 2.0};
    QColor handle = color();
    QBrush readoutFill{QColor(0x1F, 0x23, 0x28, 240)};
    QColor readoutText{Qt::white};
    QFont readoutFont; ///< 11 px of the painter's font when it has no size of its own
    bool readoutFontSet = false;
};

/*!
 * \brief Draw the cursor at pixel column \p x of \p plot.
 * @param[in] handleY The handle's pixel row (the ground there); NaN puts it mid-plot.
 * @param[in] text The readout; empty draws none.
 * @param[in] readoutTop The readout's offset below the plot's top.
 * @param[in] style The line, the handle and the readout's look.
 * @param[in] avoid A box the readout keeps clear of (the legend): it drops below it.
 */
inline void paint(QPainter &p, const QRectF &plot, double x, double handleY, const QString &text,
                  double readoutTop, const Style &style = {}, const QRectF &avoid = {})
{
    if (x < plot.left() - 0.5 || x > plot.right() + 0.5)
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    if (style.line.style() != Qt::NoPen) {
        p.setPen(style.line);
        p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
    }
    const double hy = std::isfinite(handleY) ? std::clamp(handleY, plot.top(), plot.bottom())
                                             : plot.center().y();
    p.setPen(QPen(Qt::white, 2.5));
    p.setBrush(style.handle);
    p.drawEllipse(QPointF(x, hy), 6.75, 6.75);
    if (!text.isEmpty()) {
        QFont font = p.font();
        if (style.readoutFontSet)
            font = style.readoutFont;
        else
            font.setPixelSize(11);
        p.setFont(font);
        const QFontMetricsF fm(font);
        const double w = fm.horizontalAdvance(text) + 16.0;
        const double h = fm.height() + 6.0;
        double left = x + 10.0;
        if (left + w > plot.right() - 2.0)
            left = x - 10.0 - w; // flipped left near the right edge
        QRectF box(std::max(left, plot.left() + 2.0), plot.top() + readoutTop, w, h);
        if (!avoid.isNull() && avoid.intersects(box))
            box.moveTop(avoid.bottom() + 4.0);
        p.setPen(Qt::NoPen);
        p.setBrush(style.readoutFill);
        p.drawRoundedRect(box, 4.0, 4.0);
        p.setPen(style.readoutText);
        p.drawText(box, Qt::AlignCenter, text);
    }
    p.restore();
}

/*! \brief The style held by \p options (either profile's options; null gives the defaults). */
template <typename Options> Style styleOf(const Options *options)
{
    Style s;
    if (!options)
        return s;
    s.line = options->cursorLinePen();
    s.handle = options->cursorHandleColor();
    s.readoutFill = options->readoutFillBrush();
    s.readoutText = options->readoutTextColor();
    s.readoutFont = options->readoutFont();
    s.readoutFontSet = true;
    return s;
}

/*! \brief The unit inside an axis label's parentheses ("Elevation (m)" -> "m"), else empty. */
inline QString unitOf(const QString &label)
{
    const int open = label.lastIndexOf(QLatin1Char('('));
    const int close = label.lastIndexOf(QLatin1Char(')'));
    return open >= 0 && close > open ? label.mid(open + 1, close - open - 1).trimmed() : QString();
}

} // namespace ProfileStationCursor

#endif // OPENSWMMVIS_PLOT_PROFILESTATIONCURSOR_H
