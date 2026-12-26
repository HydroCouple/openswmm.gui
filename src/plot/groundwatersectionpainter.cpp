/**
 * @file      groundwatersectionpainter.cpp
 * @brief     Draws the groundwater under a profile (see groundwatersectionpainter.h).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "plot/groundwatersectionpainter.h"

#include "plot/groundwatersectionstyle.h"

#include <QFontMetricsF>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <cmath>
#include <limits>

namespace GroundwaterSection
{

namespace
{
using openswmmvis::results::SigmaColumn;

const QColor kInk(0x1F, 0x23, 0x28);
const QColor kFrame(0x57, 0x60, 0x6A);
const QColor kLink(0x0B, 0x5C, 0xAD);
const QColor kUnshadedSaturated(0xA9, 0xC9, 0xE6); // the saturated zone without shading

// The drawn water table: never above the ground (a ponded table is saturated to the surface).
double drawnTable(const SigmaColumn &c)
{
    return std::min(c.table, c.ground);
}

// Whether the span from station i-1 to i has groundwater on both ends.
bool spanDrawn(const QVector<Station> &s, int i)
{
    return i > 0 && !s[i].breakBefore && s[i - 1].column.hasTable() && s[i].column.hasTable();
}

double layerSaturation(const SigmaColumn &a, const SigmaColumn &b, int j)
{
    const double sa = a.saturation(j), sb = b.saturation(j);
    if (std::isfinite(sa) && std::isfinite(sb))
        return 0.5 * (sa + sb);
    return std::isfinite(sa) ? sa : sb;
}

double interpolate(const QVector<Station> &s, double chainage, bool table)
{
    constexpr double nan = SigmaColumn::nan;
    const auto value = [table](const SigmaColumn &c) {
        return table ? (c.hasTable() ? drawnTable(c) : nan) : c.ground;
    };
    for (int i = 1; i < s.size(); ++i) {
        if (chainage < s[i - 1].chainage || chainage > s[i].chainage || s[i].breakBefore)
            continue;
        const double a = value(s[i - 1].column), b = value(s[i].column);
        if (!std::isfinite(a) || !std::isfinite(b))
            return nan;
        const double span = s[i].chainage - s[i - 1].chainage;
        return span > 0.0 ? a + (b - a) * (chainage - s[i - 1].chainage) / span : a;
    }
    return nan;
}

QFont sized(const QFont &base, double px, int weight = QFont::Normal)
{
    QFont f(base);
    f.setPixelSize(int(std::lround(px)));
    f.setWeight(QFont::Weight(weight));
    return f;
}

QString label(double v)
{
    return QString::number(v, 'f', 2);
}

double lerp(double a, double b, double f)
{
    if (std::isfinite(a) && std::isfinite(b))
        return a + (b - a) * f;
    return std::isfinite(a) ? a : b;
}

// The column between two cell columns, \p f of the way from \p a to \p b; ground excluded.
SigmaColumn blend(const SigmaColumn &a, const SigmaColumn &b, double f)
{
    SigmaColumn c = a;
    c.table = lerp(a.table, b.table, f);
    c.bed = lerp(a.bed, b.bed, f);
    c.thetaS = lerp(a.thetaS, b.thetaS, f);
    c.thetaR = lerp(a.thetaR, b.thetaR, f);
    const int n = std::max(a.theta.size(), b.theta.size());
    c.theta.resize(n);
    for (int j = 0; j < n; ++j)
        c.theta[j] = lerp(j < a.theta.size() ? a.theta[j] : SigmaColumn::nan,
                          j < b.theta.size() ? b.theta[j] : SigmaColumn::nan, f);
    return c;
}

// A band quad's brush: a gradient between its ends' colors on a smooth ramp, else the
// average saturation's class color.
QBrush bandBrush(const GroundwaterSectionStyle &style, double sa, double sb, const QPointF &pa,
                 const QPointF &pb)
{
    if (!std::isfinite(sa) || !std::isfinite(sb) || style.classes() > 0 ||
        std::abs(pb.x() - pa.x()) < 1.0 || std::abs(sa - sb) < 1e-6)
        return QBrush(style.colorFor(std::isfinite(sa) && std::isfinite(sb) ? 0.5 * (sa + sb)
                                                                          : std::isfinite(sa) ? sa
                                                                                              : sb));
    QLinearGradient g(pa.x(), 0.0, pb.x(), 0.0);
    g.setColorAt(0.0, style.colorFor(sa));
    g.setColorAt(1.0, style.colorFor(sb));
    return QBrush(g);
}
} // namespace

QVector<Station> drawnStations(const QVector<Station> &stations,
                               const GroundwaterSectionStyle &style)
{
    if (style.betweenCells() == GroundwaterSectionStyle::BetweenCells::CellValues ||
        stations.size() < 2)
        return stations;
    QVector<Station> out;
    out.reserve(stations.size() * 3 / 2);
    // Contiguous stretches: stations in a row with a table, cells touching (the next cell's
    // entry at the last one's exit). A station without a cell is a cell of its own.
    const auto sameCell = [](const Station &a, const Station &b) {
        return a.cell >= 0 && a.cell == b.cell;
    };
    int i = 0;
    while (i < stations.size()) {
        if (!stations[i].column.hasTable()) {
            ++i;
            continue;
        }
        int end = i + 1;
        while (end < stations.size()) {
            const Station &prev = stations[end - 1], &s = stations[end];
            if (!s.column.hasTable())
                break;
            const bool touching =
                !s.breakBefore || sameCell(prev, s) ||
                std::abs(s.chainage - prev.chainage) <=
                    1e-9 * std::max(1.0, std::abs(s.chainage));
            if (!touching)
                break;
            ++end;
        }
        // Cell runs in [i, end): one centre each, at the middle of its stretch.
        struct Centre {
            double chainage;
            int first, last; // station indices of the run
        };
        QVector<Centre> centres;
        for (int k = i; k < end;) {
            int last = k;
            while (last + 1 < end && sameCell(stations[last + 1], stations[k]))
                ++last;
            centres.append({0.5 * (stations[k].chainage + stations[last].chainage), k, last});
            k = last + 1;
        }
        const auto columnAt = [&](double x) {
            if (x <= centres.first().chainage)
                return stations[centres.first().first].column;
            if (x >= centres.last().chainage)
                return stations[centres.last().first].column;
            int c = 1;
            while (c < centres.size() - 1 && x > centres[c].chainage)
                ++c;
            const Centre &a = centres[c - 1], &b = centres[c];
            const double span = b.chainage - a.chainage;
            return blend(stations[a.first].column, stations[b.first].column,
                         span > 0.0 ? (x - a.chainage) / span : 0.0);
        };
        bool first = true;
        double lastX = -std::numeric_limits<double>::infinity();
        const auto emit_ = [&](double x, double ground) {
            if (std::abs(x - lastX) <= 1e-9 * std::max(1.0, std::abs(x)))
                return; // a shared cell edge: one station
            Station s;
            s.chainage = x;
            s.breakBefore = first;
            s.column = columnAt(x);
            s.column.ground = ground;
            s.cell = -1;
            out.append(s);
            first = false;
            lastX = x;
        };
        for (const Centre &c : centres) {
            for (int k = c.first; k <= c.last; ++k) {
                // The centre, between the run's stations that straddle it, its ground on the
                // drawn ground line.
                if (k > c.first && stations[k - 1].chainage < c.chainage &&
                    stations[k].chainage >= c.chainage) {
                    const Station &a = stations[k - 1], &b = stations[k];
                    const double span = b.chainage - a.chainage;
                    emit_(c.chainage, lerp(a.column.ground, b.column.ground,
                                           span > 0.0 ? (c.chainage - a.chainage) / span : 0.0));
                }
                emit_(stations[k].chainage, stations[k].column.ground);
            }
        }
        i = end;
    }
    return out;
}

bool anyTable(const QVector<Station> &stations)
{
    return std::any_of(stations.cbegin(), stations.cend(),
                       [](const Station &s) { return s.column.hasTable(); });
}

double tableAt(const QVector<Station> &stations, double chainage)
{
    return interpolate(stations, chainage, true);
}

double groundAt(const QVector<Station> &stations, double chainage)
{
    return interpolate(stations, chainage, false);
}

void paintShading(QPainter &p, const QVector<Station> &stations,
                  const GroundwaterSectionStyle &style, const ToPixel &toPixel, const QRectF &plot)
{
    if (stations.size() < 2)
        return;
    p.save();
    p.setClipRect(plot);
    p.setRenderHint(QPainter::Antialiasing, false); // adjoining bands meet without seams
    p.setOpacity(p.opacity() * style.shadingOpacity());

    // Below the water table: saturated, to the aquifer base where it is known.
    const QColor saturated =
        style.shadeUnsaturated() ? style.colorFor(style.rangeMax() >= 1.0 ? 1.0 : style.rangeMax())
                                 : kUnshadedSaturated;
    const auto bottomY = [&](const Station &s) {
        const double bed = s.column.bed;
        return std::isfinite(bed) ? std::min(toPixel(s.chainage, bed).y(), plot.bottom())
                                  : plot.bottom();
    };
    p.setPen(Qt::NoPen);
    p.setBrush(saturated);
    for (int i = 1; i < stations.size(); ++i) {
        if (!spanDrawn(stations, i))
            continue;
        const Station &a = stations[i - 1], &b = stations[i];
        const QPointF ta = toPixel(a.chainage, drawnTable(a.column));
        const QPointF tb = toPixel(b.chainage, drawnTable(b.column));
        const double ya = std::max(bottomY(a), ta.y()), yb = std::max(bottomY(b), tb.y());
        p.drawPolygon(QPolygonF{ta, tb, QPointF(tb.x(), yb), QPointF(ta.x(), ya)});
    }

    // Above it: the sigma layers, each colored by its degree of saturation.
    if (style.shadeUnsaturated()) {
        for (int i = 1; i < stations.size(); ++i) {
            if (!spanDrawn(stations, i))
                continue;
            const SigmaColumn &a = stations[i - 1].column, &b = stations[i].column;
            const int layers = std::max(a.theta.size(), b.theta.size());
            if (layers <= 0)
                continue;
            const double xa = stations[i - 1].chainage, xb = stations[i].chainage;
            const double ga = a.ground, gb = b.ground;
            const double da = std::max(ga - drawnTable(a), 0.0), db = std::max(gb - drawnTable(b), 0.0);
            for (int j = 0; j < layers; ++j) {
                const double s = layerSaturation(a, b, j);
                if (!std::isfinite(s))
                    continue;
                const double ta = ga - da * j / layers, ba = ga - da * (j + 1) / layers;
                const double tb = gb - db * j / layers, bb = gb - db * (j + 1) / layers;
                const QPointF pa = toPixel(xa, ta), pb = toPixel(xb, tb);
                const QBrush brush = bandBrush(style, a.saturation(j), b.saturation(j), pa, pb);
                p.setBrush(brush);
                p.setPen(QPen(brush, 1.0)); // covers the hairline between neighbours
                p.drawPolygon(QPolygonF{pa, pb, toPixel(xb, bb), toPixel(xa, ba)});
            }
        }
    }

    // The lines between the layers, when the style asks for them.
    const QPen layerPen = style.layerLinePen();
    if (layerPen.style() != Qt::NoPen) {
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(layerPen);
        p.setBrush(Qt::NoBrush);
        for (int i = 1; i < stations.size(); ++i) {
            if (!spanDrawn(stations, i))
                continue;
            const SigmaColumn &a = stations[i - 1].column, &b = stations[i].column;
            const int layers = std::max(a.theta.size(), b.theta.size());
            const double da = std::max(a.ground - drawnTable(a), 0.0);
            const double db = std::max(b.ground - drawnTable(b), 0.0);
            for (int j = 1; j < layers; ++j)
                p.drawLine(toPixel(stations[i - 1].chainage, a.ground - da * j / layers),
                           toPixel(stations[i].chainage, b.ground - db * j / layers));
        }
    }
    p.restore();
}

QPen tablePen(const GroundwaterSectionStyle &style)
{
    const double w = style.tableWidth();
    QPen line(style.tableColor(), w, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin);
    if (style.tableDashed())
        line.setDashPattern({7.0 / w, 4.0 / w}); // 7 px on, 4 px off at any width
    return line;
}

void paintTable(QPainter &p, const QVector<Station> &stations, const GroundwaterSectionStyle &style,
                const ToPixel &toPixel, const QRectF &plot)
{
    if (!style.showTable() || stations.size() < 2)
        return;
    QPainterPath path;
    bool open = false;
    for (int i = 0; i < stations.size(); ++i) {
        const Station &s = stations[i];
        if (!s.column.hasTable() || s.breakBefore) {
            open = false;
            if (!s.column.hasTable())
                continue;
        }
        const QPointF pt = toPixel(s.chainage, drawnTable(s.column));
        if (!open)
            path.moveTo(pt);
        else
            path.lineTo(pt);
        open = true;
    }
    if (path.isEmpty())
        return;
    p.save();
    p.setClipRect(plot);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(Qt::NoBrush);
    if (style.tableEdge()) {
        p.setPen(QPen(QColor(255, 255, 255, 179), style.tableWidth() + 2.0, Qt::SolidLine,
                      Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
    }
    p.setPen(tablePen(style));
    p.drawPath(path);

    // The tag, a tenth of the way along the visible section, above the line.
    const double x0 = plot.left() + 0.1 * plot.width();
    for (const Station &s : stations) {
        if (!style.showTableTag())
            break;
        if (!s.column.hasTable())
            continue;
        const QPointF pt = toPixel(s.chainage, drawnTable(s.column));
        if (pt.x() < x0 || pt.x() > plot.right())
            continue;
        p.setFont(sized(p.font(), 10.5));
        const QString text = QStringLiteral("\u25BD ") + QObject::tr("Water table");
        const QFontMetricsF fm(p.font());
        const QRectF box(pt.x() - 6.0, pt.y() - 13.0 - (fm.height() + 2.0),
                         fm.horizontalAdvance(text) + 10.0, fm.height() + 2.0);
        if (box.top() < plot.top())
            break;
        p.setPen(QPen(style.tableColor(), 1.0));
        p.setBrush(Qt::white);
        p.drawRoundedRect(box, 4.0, 4.0);
        p.setPen(style.tableColor());
        p.drawText(box, Qt::AlignCenter, text);
        break;
    }
    p.restore();
}

QRectF paintColorBar(QPainter &p, const GroundwaterSectionStyle &style, const QRectF &plot)
{
    if (!style.showColorBar() || !style.shadeUnsaturated())
        return {};
    const QString title = QObject::tr("Degree of saturation (\u2013)");
    const double lo = style.rangeMin(), hi = style.rangeMax();
    const QGradientStops ramp = style.drawnRamp();
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const QFont base = p.font();
    const QFont titleFont = sized(base, 11, QFont::DemiBold), small = sized(base, 10.5);
    const QFontMetricsF ft(titleFont), fs(small);

    if (style.colorBarInside()) {
        const double w = 190.0, pad = 8.0;
        const double h = 5.0 + ft.height() + 4.0 + 10.0 + 2.0 + fs.height() + 5.0;
        const QRectF box(plot.left() + 10.0, plot.bottom() - 30.0 - h, w, h);
        p.setPen(QPen(QColor(0x9A, 0xA0, 0xA6), 1.0));
        p.setBrush(QColor(255, 255, 255, 242));
        p.drawRoundedRect(box, 6.0, 6.0);
        double y = box.top() + 5.0;
        p.setFont(titleFont);
        p.setPen(kInk);
        p.drawText(QRectF(box.left() + pad, y, w - 2 * pad, ft.height()), Qt::AlignLeft, title);
        y += ft.height() + 4.0;
        const QRectF bar(box.left() + pad, y, w - 2 * pad, 10.0);
        QLinearGradient g(bar.topLeft(), bar.topRight());
        g.setStops(ramp);
        p.setPen(QPen(kFrame, 1.0));
        p.setBrush(g);
        p.drawRect(bar);
        y += 12.0;
        p.setFont(small);
        p.setPen(kInk);
        const QRectF row(bar.left(), y, bar.width(), fs.height());
        p.drawText(row, Qt::AlignLeft, label(lo));
        p.drawText(row, Qt::AlignHCenter, label(0.5 * (lo + hi)));
        p.drawText(row, Qt::AlignRight, label(hi));
        p.restore();
        return box;
    }

    // Beside the plot: a 100 px column in the gutter to the right.
    const double left = plot.right() + 10.0, w = 100.0, pad = 6.0;
    const QRectF titleRect(left + pad, plot.top() + 4.0, w - 2 * pad, 2.0 * ft.height());
    p.setFont(titleFont);
    p.setPen(kInk);
    p.drawText(titleRect, Qt::AlignLeft | Qt::TextWordWrap, title);
    const QRectF used = p.boundingRect(titleRect, Qt::AlignLeft | Qt::TextWordWrap, title);
    const double barTop = used.bottom() + 5.0;
    const double barHeight = std::max(40.0, plot.height() - 64.0);
    const QRectF bar(left + pad, barTop, 16.0, barHeight);
    QLinearGradient g(bar.bottomLeft(), bar.topLeft());
    g.setStops(ramp);
    p.setPen(QPen(kFrame, 1.0));
    p.setBrush(g);
    p.drawRect(bar);
    p.setFont(small);
    p.setPen(kInk);
    const double lx = bar.right() + 6.0;
    p.drawText(QRectF(lx, bar.top() - 2.0, 60.0, fs.height()), Qt::AlignLeft | Qt::AlignTop,
               label(hi));
    p.drawText(QRectF(lx, bar.center().y() - fs.height() / 2, 60.0, fs.height()),
               Qt::AlignLeft | Qt::AlignVCenter, label(0.5 * (lo + hi)));
    p.drawText(QRectF(lx, bar.bottom() - fs.height() + 2.0, 60.0, fs.height()),
               Qt::AlignLeft | Qt::AlignBottom, label(lo));
    QFont link = small;
    link.setUnderline(true);
    p.setFont(link);
    p.setPen(kLink);
    const QRectF edit(left + pad, bar.bottom() + 4.0, w - 2 * pad, fs.height());
    p.drawText(edit, Qt::AlignLeft, QObject::tr("Edit\u2026"));
    p.restore();
    return QRectF(left, plot.top(), w, edit.bottom() - plot.top() + 4.0);
}

} // namespace GroundwaterSection
