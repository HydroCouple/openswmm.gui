/**
 * @file      maptoolprofilemarker.cpp
 * @brief     the traced path.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "map/tools/maptoolprofilemarker.h"

#include "map/imapsurface.h"
#include "map/mapextent.h"
#include "map/meshprofileoverlay.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPolygon>

#include <algorithm>
#include <cmath>

namespace
{
constexpr int kGrabTolPx = 14;
}

MapToolProfileMarker::MapToolProfileMarker(IMapSurface *canvas, QObject *parent)
    : OpenSWMMVisMapTool(QStringLiteral("profile-marker"), canvas, parent)
{
}

void MapToolProfileMarker::setOverlay(MeshProfileOverlay *overlay)
{
    if (m_overlay == overlay)
        return;
    if (m_dragging)
        endDrag_();
    m_overlay = overlay;
}

QCursor MapToolProfileMarker::cursor() const
{
    return QCursor(Qt::PointingHandCursor);
}

void MapToolProfileMarker::deactivate()
{
    if (m_dragging)
        endDrag_();
    OpenSWMMVisMapTool::deactivate();
}

QPointF MapToolProfileMarker::pixelToScene_(int px, int py) const
{
    double mx = 0.0, my = 0.0;
    toMapCoords(px, py, mx, my);
    return QPointF(mx, -my); // layer Y-flip (see MapToolMeshProfile)
}

double MapToolProfileMarker::grabTolerance_(const QPoint &pixel) const
{
    // The scene distance the grab radius spans at the click: the 3D view's scale changes across
    // the screen, so it is measured there, through the surface's own pixel-to-map mapping.
    const QPointF at = pixelToScene_(pixel.x(), pixel.y());
    const QPointF right = pixelToScene_(pixel.x() + kGrabTolPx, pixel.y());
    const QPointF down = pixelToScene_(pixel.x(), pixel.y() + kGrabTolPx);
    return std::max(std::hypot(right.x() - at.x(), right.y() - at.y()),
                    std::hypot(down.x() - at.x(), down.y() - at.y()));
}

void MapToolProfileMarker::mousePressEvent(QMouseEvent *event)
{
    if (!m_canvas || !m_overlay || event->button() != Qt::LeftButton)
        return;
    if (m_overlay->polyline().size() < 2)
        return;

    // Grab only when the click lands within a few pixels of the line. The distance is taken in
    // the scene at the point under the click, so it holds in the 3D view as on the map.
    const QPointF scenePt = pixelToScene_(event->pos().x(), event->pos().y());
    const double chain = m_overlay->nearestChainage(scenePt);
    const QPointF proj = m_overlay->chainageToScene(chain);
    if (std::hypot(proj.x() - scenePt.x(), proj.y() - scenePt.y()) > grabTolerance_(event->pos()))
        return;

    m_dragging = true;
    moveTo_(chain);
    event->accept();
}

void MapToolProfileMarker::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_dragging || !m_canvas || !m_overlay)
        return;
    const QPointF scenePt = pixelToScene_(event->pos().x(), event->pos().y());
    moveTo_(m_overlay->nearestChainage(scenePt));
    event->accept();
}

void MapToolProfileMarker::mouseReleaseEvent(QMouseEvent *event)
{
    if (!m_dragging || event->button() != Qt::LeftButton)
        return;
    endDrag_();
    event->accept();
}

void MapToolProfileMarker::moveTo_(double chainage)
{
    m_chainage = chainage;
    // The overlay draws the marker in both views; the profile updates its label from the signal.
    m_overlay->setArrowChainage(m_chainage);
    emit markerChainageChanged(m_chainage);
    m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("profile-marker-drag"));
}

void MapToolProfileMarker::endDrag_()
{
    m_dragging = false;
    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("profile-marker-drop"));
}

void MapToolProfileMarker::paint(QPainter * /*painter*/, const MapExtent & /*canvasExtent*/,
                                 const SpatialReferenceSystem * /*canvasSRS*/)
{
    // The overlay draws the marker, on the map and in the 3D view alike.
}
