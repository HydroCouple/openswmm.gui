/**
 * @file      sceneoverlaywidget.cpp
 * @brief     The 3D Scene's paint layer over the globe: the active tool and the model marker.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/sceneoverlaywidget.h"

#include "map/tools/maptool.h"
#include "scene/globeview.h"
#include "ui/widgets/overlaychrome.h"

#include <QPainter>
#include <QPainterPath>

namespace openswmmvis::scene
{

SceneOverlayWidget::SceneOverlayWidget(GlobeView *view) : QWidget(view), m_view(view)
{
    setObjectName(QStringLiteral("globeSceneOverlay"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::NoFocus);
}

void SceneOverlayWidget::setMarker(std::optional<QPointF> pixel)
{
    if (pixel == m_marker)
        return;
    const QRect was = markerRect(m_marker);
    m_marker = pixel;
    update(was.united(markerRect(m_marker)));
}

void SceneOverlayWidget::repaintForCamera()
{
    if (OpenSWMMVisMapTool *tool = m_view->activeTool();
        tool && tool->canvas() == static_cast<IMapSurface *>(m_view))
        update();
}

QRect SceneOverlayWidget::markerRect(const std::optional<QPointF> &pixel)
{
    if (!pixel)
        return {};
    // The ring around the dot, the leader to the right and up of it, and room for antialiasing.
    const QPointF end = leaderEnd(*pixel);
    return QRectF(QPointF(pixel->x() - kRingRadius, end.y()),
                  QPointF(end.x(), pixel->y() + kRingRadius))
        .adjusted(-2.0, -2.0, 2.0, 2.0)
        .toAlignedRect();
}

QPointF SceneOverlayWidget::leaderEnd(const QPointF &pixel)
{
    return pixel + QPointF(kLeaderStart + kLeaderRise + kLeaderRun, -(kLeaderStart + kLeaderRise));
}

void SceneOverlayWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);

    if (m_marker) {
        // Scene content, not chrome (spec section 0, C6): the same in every theme, except the flag.
        const ui::OverlayColors colors = ui::OverlayColors::current();
        const QPointF c = *m_marker;
        QColor ring = colors.flag;
        ring.setAlphaF(0.5f);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(ring, kRingWidth));
        p.drawEllipse(c, kRingRadius, kRingRadius);
        const QPointF start = c + QPointF(kLeaderStart, -kLeaderStart);
        const QPointF bend = start + QPointF(kLeaderRise, -kLeaderRise);
        QPainterPath leader(start);
        leader.lineTo(bend);
        leader.lineTo(bend + QPointF(kLeaderRun, 0.0));
        p.setPen(QPen(colors.flag, kLeaderWidth, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
        p.drawPath(leader);
        p.setPen(QPen(QColor(0x06, 0x22, 0x3a), kDotOutline));
        p.setBrush(colors.flag);
        p.drawEllipse(c, kDotRadius, kDotRadius);
    }

    // The active tool paints as on the 2D canvas; it reaches pixels through the GlobeView.
    if (OpenSWMMVisMapTool *tool = m_view->activeTool();
        tool && tool->canvas() == static_cast<IMapSurface *>(m_view)) {
        p.save();
        tool->paint(&p, m_view->extent(), m_view->canvasSRS());
        p.restore();
    }
}

} // namespace openswmmvis::scene
