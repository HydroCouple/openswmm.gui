/**
 * @file      meshprofileoverlay.cpp
 * @brief     path drawn persistently on the map plus a position arrow that mirrors the profile
 *            chart's cursor (and can be dragged on the map via MapToolProfileMarker).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/meshprofileoverlay.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPolygonF>

#include <algorithm>
#include <cmath>

namespace
{
bool finite(const QPointF &p)
{
    return std::isfinite(p.x()) && std::isfinite(p.y());
}

QPen roundPen(const QColor &c, qreal w)
{
    QPen pen(c);
    pen.setWidthF(w); // pixel widths: already in device space
    pen.setJoinStyle(Qt::RoundJoin);
    pen.setCapStyle(Qt::RoundCap);
    return pen;
}

// The marker's measures (the mock: a 10 px ring, a 54 px pin with an 11 px head).
constexpr qreal kRingRadius = 10.0;
constexpr qreal kRingWidth = 2.5;
constexpr qreal kPinHeight = 54.0;
constexpr qreal kPinHeadRadius = 11.0;
constexpr int kGroundSamples = 400; // 3D: the path follows the relief between its vertices
} // namespace

void MeshProfileOverlay::setPolyline(const QVector<QPointF> &scenePolyline)
{
    m_poly = scenePolyline;

    // Cumulative chainage per vertex.
    m_chain.clear();
    m_chain.reserve(m_poly.size());
    m_total = 0.0;
    for (int i = 0; i < m_poly.size(); ++i) {
        if (i > 0)
            m_total +=
                std::hypot(m_poly[i].x() - m_poly[i - 1].x(), m_poly[i].y() - m_poly[i - 1].y());
        m_chain.push_back(m_total);
    }
}

void MeshProfileOverlay::setArrowChainage(double chainage)
{
    m_arrowChainage = (m_poly.size() < 2) ? -1.0 : chainage;
}

QPolygonF MeshProfileOverlay::pathPixels(const SceneToPixel &toPixel, int samples) const
{
    QPolygonF pix;
    if (m_poly.size() < 2)
        return pix;
    pix.reserve(m_poly.size() + std::max(samples, 0));
    int next = 1; // the next sample, in (0, samples)
    for (int i = 0; i < m_poly.size(); ++i) {
        if (i > 0 && samples > 0 && m_total > 0.0) {
            for (; next < samples; ++next) {
                const double c = m_total * next / samples;
                if (c >= m_chain[i])
                    break;
                pix << toPixel(chainageToScene(c));
            }
        }
        pix << toPixel(m_poly[i]);
    }
    return pix;
}

void MeshProfileOverlay::paintLine(QPainter &p, const QPolygonF &pixels) const
{
    // Runs of placed points; a point the callback could not place breaks the line.
    QVector<QPolygonF> runs(1);
    for (const QPointF &pt : pixels) {
        if (finite(pt))
            runs.back() << pt;
        else if (!runs.back().isEmpty())
            runs.append(QPolygonF());
    }
    p.save();
    p.setBrush(Qt::NoBrush);
    // White casing under a colored line so the path reads on any basemap.
    p.setPen(roundPen(QColor(0xFF, 0xFF, 0xFF, 230), 7.0));
    for (const QPolygonF &run : std::as_const(runs))
        if (run.size() >= 2)
            p.drawPolyline(run);
    p.setPen(roundPen(m_lineColor, 3.0));
    for (const QPolygonF &run : std::as_const(runs))
        if (run.size() >= 2)
            p.drawPolyline(run);
    p.restore();
}

void MeshProfileOverlay::paintLabel(QPainter &p, const QPointF &anchor) const
{
    if (m_markerLabel.isEmpty())
        return;
    QFont font = p.font();
    font.setPixelSize(11);
    const QFontMetricsF fm(font);
    const QRectF text(0.0, 0.0, fm.horizontalAdvance(m_markerLabel), fm.height());
    const QRectF box = text.adjusted(-7.0, -2.0, 7.0, 2.0).translated(anchor - QPointF(-7.0, 0.0));
    p.save();
    p.setFont(font);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0x1F, 0x23, 0x28, 240));
    p.drawRoundedRect(box, 4.0, 4.0);
    p.setPen(Qt::white);
    p.drawText(box, Qt::AlignCenter, m_markerLabel);
    p.restore();
}

void MeshProfileOverlay::paint(QPainter &p, const SceneToPixel &toPixel) const
{
    if (m_drawLine)
        paintLine(p, pathPixels(toPixel, 0));

    if (!m_markerVisible || m_arrowChainage < 0.0 || m_poly.size() < 2)
        return;
    const QPointF a = toPixel(chainageToScene(m_arrowChainage));
    if (!finite(a))
        return;
    // The direction of travel at the marker, from the path a little either side of it.
    const double step = std::max(m_total * 1e-3, 1e-9);
    const QPointF back = toPixel(chainageToScene(m_arrowChainage - step));
    const QPointF ahead = toPixel(chainageToScene(m_arrowChainage + step));
    double angle = 0.0;
    if (finite(back) && finite(ahead) && back != ahead)
        angle = std::atan2(ahead.y() - back.y(), ahead.x() - back.x());

    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(a);
    p.setPen(QPen(m_markerColor, kRingWidth));
    p.setBrush(Qt::white);
    p.drawEllipse(QPointF(), kRingRadius, kRingRadius);
    p.rotate(angle * 180.0 / M_PI);
    QPolygonF arrow;
    arrow << QPointF(-4.0, -5.5) << QPointF(7.0, 0.0) << QPointF(-4.0, 5.5);
    p.setPen(Qt::NoPen);
    p.setBrush(m_markerColor);
    p.drawPolygon(arrow);
    p.restore();
    paintLabel(p, a + QPointF(kRingRadius + 6.0, -kRingRadius - 18.0));
}

void MeshProfileOverlay::paint3D(QPainter &p, const SceneToPixel &toGround,
                                 const SceneElevationToPixel &toElevation) const
{
    if (m_drawLine)
        paintLine(p, pathPixels(toGround, kGroundSamples));

    if (!m_markerVisible || m_arrowChainage < 0.0 || m_poly.size() < 2)
        return;
    const QPointF scene = chainageToScene(m_arrowChainage);
    const QPointF foot = toGround(scene);
    if (!finite(foot))
        return;

    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    // The drop line to the water table, under the pin.
    if (toElevation && std::isfinite(m_markerWaterTable)) {
        const QPointF table = toElevation(scene, m_markerWaterTable);
        if (finite(table)) {
            QPen dash(m_waterTableColor, 2.0, Qt::DashLine, Qt::FlatCap);
            dash.setDashPattern({3.0, 2.0});
            p.setPen(dash);
            p.drawLine(foot, table);
            p.setPen(QPen(Qt::white, 2.0));
            p.setBrush(m_waterTableColor);
            p.drawEllipse(table, 5.0, 5.0);
        }
    }
    // The shadow, the stalk and the head.
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0x1F, 0x23, 0x28, 115));
    p.drawEllipse(foot, 6.0, 3.0);
    p.setPen(QPen(m_markerColor, 3.0, Qt::SolidLine, Qt::FlatCap));
    const QPointF head = foot - QPointF(0.0, kPinHeight + kPinHeadRadius);
    p.drawLine(foot, foot - QPointF(0.0, kPinHeight));
    p.setPen(QPen(Qt::white, 2.5));
    p.setBrush(m_markerColor);
    p.drawEllipse(head, kPinHeadRadius - 1.25, kPinHeadRadius - 1.25);
    p.restore();
    paintLabel(p, head + QPointF(kPinHeadRadius + 4.0, -9.0));
}

QPointF MeshProfileOverlay::chainageToScene(double chainage) const
{
    if (m_poly.isEmpty())
        return QPointF();
    if (m_poly.size() == 1)
        return m_poly.first();
    const double c = std::clamp(chainage, 0.0, m_total);
    for (int i = 1; i < m_poly.size(); ++i) {
        if (c > m_chain[i])
            continue;
        const double seg = m_chain[i] - m_chain[i - 1];
        const double t = (seg > 1e-12) ? (c - m_chain[i - 1]) / seg : 0.0;
        return QPointF(m_poly[i - 1].x() + (m_poly[i].x() - m_poly[i - 1].x()) * t,
                       m_poly[i - 1].y() + (m_poly[i].y() - m_poly[i - 1].y()) * t);
    }
    return m_poly.last();
}

double MeshProfileOverlay::nearestChainage(const QPointF &scenePt) const
{
    if (m_poly.size() < 2)
        return 0.0;
    double bestD2 = std::numeric_limits<double>::infinity();
    double bestChain = 0.0;
    for (int i = 1; i < m_poly.size(); ++i) {
        const QPointF a = m_poly[i - 1], b = m_poly[i];
        const double abx = b.x() - a.x(), aby = b.y() - a.y();
        const double len2 = abx * abx + aby * aby;
        double t = 0.0;
        if (len2 > 1e-12)
            t = std::clamp(((scenePt.x() - a.x()) * abx + (scenePt.y() - a.y()) * aby) / len2, 0.0,
                           1.0);
        const double projx = a.x() + abx * t, projy = a.y() + aby * t;
        const double dx = scenePt.x() - projx, dy = scenePt.y() - projy;
        const double d2 = dx * dx + dy * dy;
        if (d2 < bestD2) {
            bestD2 = d2;
            bestChain = m_chain[i - 1] + t * std::sqrt(len2);
        }
    }
    return bestChain;
}
