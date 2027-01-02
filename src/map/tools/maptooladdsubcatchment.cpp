/**
 * @file      maptooladdsubcatchment.cpp
 * @brief     Click-to-place polygon vertices; double-click to close and commit.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/tools/maptooladdsubcatchment.h"
#include "map/imapsurface.h"
#include "map/mapundostack.h"
#include "map/snapengine.h"
#include "layers/openswmmvislayer.h"
#include "layers/swmmmodellayer.h"
#include "core/preferencesmanager.h"

#include <openswmm/engine/openswmm_subcatchments.h>

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>

#include <cstdlib>

OpenSWMMVisMapToolAddSubcatchment::OpenSWMMVisMapToolAddSubcatchment(IMapSurface *canvas,
                                                                     QObject *parent)
    : OpenSWMMVisMapTool(QStringLiteral("Add Subcatchment"), canvas, parent)
{
}

QCursor OpenSWMMVisMapToolAddSubcatchment::cursor() const
{
    return Qt::CrossCursor;
}

void OpenSWMMVisMapToolAddSubcatchment::activate()
{
    cancel();
    OpenSWMMVisMapTool::activate();
}

void OpenSWMMVisMapToolAddSubcatchment::deactivate()
{
    cancel();
    OpenSWMMVisMapTool::deactivate();
}

SWMMModelLayer *OpenSWMMVisMapToolAddSubcatchment::activeModelLayer() const
{
    if (!m_canvas)
        return nullptr;
    for (OpenSWMMVisLayer *l : m_canvas->layers())
        if (auto *ml = qobject_cast<SWMMModelLayer *>(l))
            return ml;
    return nullptr;
}

QString OpenSWMMVisMapToolAddSubcatchment::nextAvailableName(SWMMModelLayer *layer) const
{
    // Feedback C12 — honor Preferences → Naming like the node/link tools
    // do (this used to hard-code "Sub").
    const QString prefix =
        PreferencesManager::instance()->elementNamePrefix(QStringLiteral("subcatchment"));
    for (int n = 1; n < 100000; ++n) {
        const QString candidate = prefix + QString::number(n);
        const QByteArray utf8 = candidate.toUtf8();
        if (swmm_subcatch_index(layer->engine(), utf8.constData()) < 0)
            return candidate;
    }
    return prefix + QStringLiteral("_X");
}

void OpenSWMMVisMapToolAddSubcatchment::mousePressEvent(QMouseEvent *event)
{
    if (!m_canvas)
        return;

    double mx = 0, my = 0;
    toMapCoords(event->pos().x(), event->pos().y(), mx, my);

    if (event->button() == Qt::RightButton) {
        if (m_vertices.size() > 1)
            m_vertices.removeLast();
        else
            cancel();
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("addsubcatch-rubber"));
        return;
    }

    if (event->button() != Qt::LeftButton)
        return;

    // Use the pre-computed snap result from the last mouse-move (or snap now
    // if this is the very first click before any move event has fired).
    SWMMModelLayer *layer = activeModelLayer();
    if (!m_drawing)
        m_snap = SnapEngine::snap(this, layer, mx, my);

    // m_vertices is kept in CANVAS CRS so the rubber-band paint (which
    // calls toPixelCoords on each entry) is correct; commit() converts
    // the full polygon to layer CRS before pushing to the engine. Snap
    // results come back in layer CRS (from cachedNodeCoord et al.),
    // so we round-trip them through transformLayerToCanvas to stay
    // canvas-space here.
    double px = mx, py = my;
    if (m_snap.snapped && layer)
        layer->transformLayerToCanvas(m_snap.x, m_snap.y, px, py);

    m_vertices << QPointF(px, py);
    m_cursor = QPointF(px, py);
    m_drawing = true;
    m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("addsubcatch-rubber"));
}

void OpenSWMMVisMapToolAddSubcatchment::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_canvas)
        return;
    double mx = 0, my = 0;
    toMapCoords(event->pos().x(), event->pos().y(), mx, my);
    SWMMModelLayer *layer = activeModelLayer();
    m_snap = SnapEngine::snap(this, layer, mx, my);
    // Keep m_cursor in canvas CRS so the rubber-band paint, which uses
    // toPixelCoords (canvas→pixel), stays aligned with the mouse.
    if (m_snap.snapped && layer) {
        double cx = mx, cy = my;
        layer->transformLayerToCanvas(m_snap.x, m_snap.y, cx, cy);
        m_cursor = QPointF(cx, cy);
    } else {
        m_cursor = QPointF(mx, my);
    }
    m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("addsubcatch-rubber"));
}

void OpenSWMMVisMapToolAddSubcatchment::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !m_canvas)
        return;

    // Qt's delivery for the second click of a pair is platform-dependent: some
    // platforms send MouseButtonPress before MouseButtonDblClick, others send
    // DblClick alone (what this canvas widget does — verified by
    // tests/gui/test_drawtool_doubleclick.cpp). So neither "the press already
    // added it" nor "the press never ran" holds universally.
    //
    // Normalize instead: put the double-clicked point in exactly ONCE, on
    // either path. The tool used to strip the last vertex on the assumption
    // that a press had duplicated it — which deleted the user's closing point
    // whenever only DblClick fired, and for a three-gesture triangle dropped
    // it below commit()'s 3-vertex floor, silently creating nothing.
    //
    // The point is snapped exactly as mousePressEvent() snaps it, so a
    // double-click closes on the same target a click would have.
    double mx = 0.0, my = 0.0;
    toMapCoords(event->pos().x(), event->pos().y(), mx, my);
    SWMMModelLayer *layer = activeModelLayer();
    m_snap = SnapEngine::snap(this, layer, mx, my);
    double px = mx, py = my;
    if (m_snap.snapped && layer)
        layer->transformLayerToCanvas(m_snap.x, m_snap.y, px, py);

    // Drop a trailing vertex that sits under the cursor already — the press
    // leg of the double-click on platforms that send one, or a deliberate
    // click immediately before the double-click. Compared in pixels because
    // the two can differ in the last bits after the snap round-trip.
    if (!m_vertices.isEmpty()) {
        int lx = 0, ly = 0;
        toPixelCoords(m_vertices.last().x(), m_vertices.last().y(), lx, ly);
        if (std::abs(lx - event->pos().x()) <= 2 && std::abs(ly - event->pos().y()) <= 2)
            m_vertices.removeLast();
    }
    m_vertices << QPointF(px, py);
    commit();
}

void OpenSWMMVisMapToolAddSubcatchment::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        cancel();
    } else if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        commit();
    }
}

void OpenSWMMVisMapToolAddSubcatchment::paint(QPainter *painter, const MapExtent &,
                                              const SpatialReferenceSystem *)
{
    if (!m_drawing || m_vertices.isEmpty())
        return;

    painter->save();

    auto toPixel = [&](QPointF pt) -> QPoint {
        int px = 0, py = 0;
        toPixelCoords(pt.x(), pt.y(), px, py);
        return QPoint(px, py);
    };

    // Build closed polygon preview (vertices + cursor).
    QVector<QPoint> pts;
    for (const QPointF &v : m_vertices)
        pts << toPixel(v);
    pts << toPixel(m_cursor);

    // Fill.
    QPolygon poly(pts);
    painter->setBrush(QColor(100, 200, 100, 60));
    painter->setPen(QPen(QColor(0, 140, 0), 2, Qt::DashLine));
    painter->drawPolygon(poly);

    // Vertex dots.
    painter->setBrush(QColor(0, 140, 0));
    painter->setPen(Qt::NoPen);
    for (const QPoint &p : pts)
        painter->drawEllipse(p, 4, 4);

    // Closing line back to first vertex (if ≥ 2 vertices placed).
    if (pts.size() >= 2) {
        painter->setPen(QPen(QColor(0, 140, 0), 1, Qt::DotLine));
        painter->drawLine(pts.last(), pts.first());
    }

    painter->restore();

    SnapEngine::paintSnapRing(painter, this, m_snap);
}

void OpenSWMMVisMapToolAddSubcatchment::cancel()
{
    m_vertices.clear();
    m_drawing = false;
    m_snap = {};
    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("addsubcatch-cancel"));
}

void OpenSWMMVisMapToolAddSubcatchment::commit()
{
    if (m_vertices.size() < 3) {
        cancel();
        return;
    }
    SWMMModelLayer *layer = activeModelLayer();
    if (!layer) {
        cancel();
        return;
    }

    // Vertices were accumulated in canvas CRS for rubber-band paint;
    // the engine + cached SoA expect layer CRS. Convert once here.
    QVector<QPointF> layerVerts;
    layerVerts.reserve(m_vertices.size());
    for (const QPointF &v : m_vertices) {
        double lx = v.x(), ly = v.y();
        layer->transformCanvasToLayer(v.x(), v.y(), lx, ly);
        layerVerts.append(QPointF(lx, ly));
    }

    const QString name = nextAvailableName(layer);
    auto *cmd = new AddSubcatchmentCommand(layer, name, layerVerts, m_canvas);
    if (m_canvas->undoStack())
        m_canvas->undoStack()->push(cmd);
    else
        delete cmd;

    layer->setSelectedElements({{name, SWMMModelLayer::kKindCatch}});
    emit subcatchmentAdded(name);
    cancel();
    // cancel() only clears the rubber band, so it asks for Overlay. A commit
    // also changed layer content and needs the Scene channel — without it the
    // new polygon stayed invisible until a zoom changed the extent and forced
    // the cached scene/QSG buffers to miss. Matches
    // OpenSWMMVisMapToolAddNode's channel choice.
    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                             QStringLiteral("addsubcatch-commit"));
}
