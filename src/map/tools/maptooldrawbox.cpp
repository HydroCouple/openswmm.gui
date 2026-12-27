/**
 * @file      maptooldrawbox.cpp
 * @brief     Borrows the map from a dialog for one box, as Save Online Terrain as Raster does.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/tools/maptooldrawbox.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygon>

#include <algorithm>

OpenSWMMVisMapToolDrawBox::OpenSWMMVisMapToolDrawBox(IMapSurface *canvas, QObject *parent)
    : OpenSWMMVisMapTool(QStringLiteral("Draw Box"), canvas, parent), m_map(canvas)
{
}

OpenSWMMVisMapToolDrawBox::~OpenSWMMVisMapToolDrawBox()
{
    const bool borrowed = m_running && m_map && m_map->activeTool() == this;
    m_running = false;
    if (borrowed)
        m_map->setActiveTool(m_previous);
}

void OpenSWMMVisMapToolDrawBox::start()
{
    if (m_running || !m_map)
        return;
    m_running = true;
    m_dragging = false;
    m_previous = m_map->activeTool();
    m_map->setActiveTool(this);
    m_map->surfaceWidget()->setFocus(); // For Escape.
}

QCursor OpenSWMMVisMapToolDrawBox::cursor() const
{
    return Qt::CrossCursor;
}

void OpenSWMMVisMapToolDrawBox::finish(const MapExtent &box)
{
    if (!m_running)
        return;
    m_running = false;
    if (m_map && m_map->activeTool() == this)
        m_map->setActiveTool(m_previous);
    QMetaObject::invokeMethod(this, [this, box] { emit finished(box); }, Qt::QueuedConnection);
}

void OpenSWMMVisMapToolDrawBox::deactivate()
{
    m_dragging = false;
    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("draw-box"));
    OpenSWMMVisMapTool::deactivate();
    if (m_running) { // Another tool was chosen: it stays.
        m_previous.clear();
        m_running = false;
        QMetaObject::invokeMethod(this, [this] { emit finished({}); }, Qt::QueuedConnection);
    }
}

MapExtent OpenSWMMVisMapToolDrawBox::box() const
{
    return MapExtent(std::min(m_fromX, m_toX), std::min(m_fromY, m_toY), std::max(m_fromX, m_toX),
                     std::max(m_fromY, m_toY));
}

void OpenSWMMVisMapToolDrawBox::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    m_dragging = true;
    m_pressed = event->pos();
    toMapCoords(m_pressed.x(), m_pressed.y(), m_fromX, m_fromY);
    m_toX = m_fromX;
    m_toY = m_fromY;
}

void OpenSWMMVisMapToolDrawBox::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_dragging || !m_canvas)
        return;
    toMapCoords(event->pos().x(), event->pos().y(), m_toX, m_toY);
    m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("draw-box"));
}

void OpenSWMMVisMapToolDrawBox::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !m_dragging)
        return;
    m_dragging = false;
    if ((event->pos() - m_pressed).manhattanLength() < QApplication::startDragDistance())
        return; // A click: still waiting for a box.
    toMapCoords(event->pos().x(), event->pos().y(), m_toX, m_toY);
    finish(box());
}

void OpenSWMMVisMapToolDrawBox::keyPressEvent(QKeyEvent *event)
{
    if (event->key() != Qt::Key_Escape)
        return OpenSWMMVisMapTool::keyPressEvent(event);
    event->accept();
    cancel();
}

void OpenSWMMVisMapToolDrawBox::paint(QPainter *painter, const MapExtent &,
                                      const SpatialReferenceSystem *)
{
    if (!m_dragging)
        return;
    const MapExtent b = box();
    QPolygon outline;
    for (const auto &[x, y] : {std::pair{b.xMin(), b.yMin()}, std::pair{b.xMax(), b.yMin()},
                               std::pair{b.xMax(), b.yMax()}, std::pair{b.xMin(), b.yMax()}}) {
        int px = 0;
        int py = 0;
        toPixelCoords(x, y, px, py);
        outline.append(QPoint(px, py));
    }
    painter->save();
    painter->setPen(QPen(Qt::white, 3)); // Seen on dark imagery.
    painter->setBrush(QColor(0, 0, 255, 40));
    painter->drawPolygon(outline);
    painter->setPen(QPen(Qt::blue, 1, Qt::DashLine)); // As the zoom tool's.
    painter->setBrush(Qt::NoBrush);
    painter->drawPolygon(outline);
    painter->restore();
}
