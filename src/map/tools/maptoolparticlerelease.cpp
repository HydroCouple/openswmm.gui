// SPDX-License-Identifier: GPL-3.0-or-later
#include "map/tools/maptoolparticlerelease.h"
#include "map/imapsurface.h"
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygon>

MapToolParticleRelease::MapToolParticleRelease(IMapSurface *canvas, QObject *parent)
    : OpenSWMMVisMapTool(QStringLiteral("particle-release"), canvas, parent)
{
}

void MapToolParticleRelease::setShape(Shape shape)
{
    if (m_shape == shape)
        return;
    cancel_();
    m_shape = shape;
}

int MapToolParticleRelease::minimumVertices() const
{
    switch (m_shape) {
    case Shape::Points:
        return 1;
    case Shape::Line:
        return 2;
    case Shape::Polygon:
        return 3;
    }
    return 1;
}

void MapToolParticleRelease::activate()
{
    OpenSWMMVisMapTool::activate();
    m_drawing = false;
    m_scenePts.clear();
    if (m_shape == Shape::Points) {
        emit statusMessageChanged(tr("Click the map to add release points; press Enter or Esc, or "
                                     "click Add points again, when done."));
        return;
    }
    emit statusMessageChanged(
        tr("Click to add %1; double-click or Enter to finish, right-click "
           "to undo, Esc to cancel.")
            .arg(m_shape == Shape::Line ? tr("a release line") : tr("a release polygon")));
}

void MapToolParticleRelease::deactivate()
{
    cancel_();
    OpenSWMMVisMapTool::deactivate();
}

QPointF MapToolParticleRelease::pixelToScene_(int px, int py) const
{
    double mx = 0, my = 0;
    toMapCoords(px, py, mx, my);
    return QPointF(mx, -my); // the layers' scene convention: y flipped
}

void MapToolParticleRelease::mousePressEvent(QMouseEvent *event)
{
    if (!m_canvas)
        return;
    if (event->button() == Qt::RightButton) {
        if (m_shape == Shape::Points)
            return; // the points are listed already; the panel removes them
        if (m_drawing && !m_scenePts.isEmpty()) {
            m_scenePts.removeLast();
            if (m_scenePts.isEmpty())
                m_drawing = false;
            m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("particle-release-undo"));
        }
        return;
    }
    if (event->button() != Qt::LeftButton)
        return;
    const QPointF scenePt = pixelToScene_(event->pos().x(), event->pos().y());
    m_scenePts.push_back(scenePt);
    m_drawing = true;
    m_cursorPixel = event->pos();
    m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("particle-release-vertex"));
    if (m_shape == Shape::Points)
        emit shapeDrawn(m_shape, {scenePt}); // each point lands as it is clicked
}

void MapToolParticleRelease::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_canvas || !m_drawing)
        return;
    m_cursorPixel = event->pos();
    m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("particle-release-preview"));
}

void MapToolParticleRelease::mouseDoubleClickEvent(QMouseEvent *event)
{
    // The first click of a double click added a point already; a run of points ends by key.
    if (!m_canvas || event->button() != Qt::LeftButton || m_shape == Shape::Points)
        return;
    // Same normalization as MapToolMeshProfile: the platform may or may not deliver the press
    // of the second click, so drop duplicates of the end point and add it once.
    const QPointF scenePt = pixelToScene_(event->pos().x(), event->pos().y());
    while (!m_scenePts.isEmpty() && m_scenePts.back() == scenePt)
        m_scenePts.removeLast();
    m_scenePts.push_back(scenePt);
    m_drawing = true;
    finish_();
}

void MapToolParticleRelease::keyPressEvent(QKeyEvent *event)
{
    switch (event->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        finish_();
        break;
    case Qt::Key_Escape:
        cancel_();
        emit drawingEnded();
        break;
    default:
        OpenSWMMVisMapTool::keyPressEvent(event);
        break;
    }
}

void MapToolParticleRelease::finish_()
{
    if (m_shape == Shape::Points) { // every point landed as it was clicked
        cancel_();
        emit drawingEnded();
        return;
    }
    if (m_scenePts.size() < minimumVertices()) {
        emit statusMessageChanged(
            tr("Add at least %n vertices before finishing.", nullptr, minimumVertices()));
        return;
    }
    const QVector<QPointF> pts = m_scenePts;
    m_drawing = false;
    m_scenePts.clear();
    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("particle-release-finish"));
    emit shapeDrawn(m_shape, pts);
}

void MapToolParticleRelease::cancel_()
{
    const bool had = m_drawing || !m_scenePts.isEmpty();
    m_drawing = false;
    m_scenePts.clear();
    if (had && m_canvas)
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("particle-release-cancel"));
}

void MapToolParticleRelease::paint(QPainter *painter, const MapExtent & /*canvasExtent*/,
                                   const SpatialReferenceSystem * /*canvasSRS*/)
{
    if (!painter || !m_canvas || !m_drawing || m_scenePts.isEmpty())
        return;
    painter->save();
    QPolygon view;
    view.reserve(m_scenePts.size() + 1);
    for (const QPointF &sp : m_scenePts) {
        int px = 0, py = 0;
        toPixelCoords(sp.x(), -sp.y(), px, py);
        view << QPoint(px, py);
    }
    const QColor accent(0xd6, 0x3a, 0x1f, 230); // the particle layer's default marker color
    QPen pen(accent);
    pen.setStyle(Qt::DashLine);
    pen.setWidth(2);
    painter->setPen(pen);
    painter->setBrush(Qt::NoBrush);
    if (m_shape == Shape::Line) {
        painter->drawPolyline(view << m_cursorPixel);
    } else if (m_shape == Shape::Polygon) {
        painter->setBrush(QColor(accent.red(), accent.green(), accent.blue(), 40));
        painter->drawPolygon(view << m_cursorPixel);
    }
    painter->setPen(Qt::NoPen);
    painter->setBrush(accent);
    for (int i = 0; i < m_scenePts.size(); ++i)
        painter->drawEllipse(view[i], 4, 4);
    painter->restore();
}
