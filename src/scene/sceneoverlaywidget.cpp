/**
 * @file      sceneoverlaywidget.cpp
 * @brief     The 3D Scene's paint layer over the globe: the active tool, the model marker and the
 *            profiles' paths and markers.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/sceneoverlaywidget.h"

#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapoverlay.h"
#include "map/meshprofileoverlay.h"
#include "map/profilepathoverlay.h"
#include "map/tools/maptool.h"
#include "scene/globeview.h"
#include "scene/meshlabels.h"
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
    // What is painted at scene points moves with the camera: the labels, the profiles' paths and
    // markers, the panels' overlays and the tool in hand.
    const MapCanvas *canvas = m_view->canvas();
    if (OpenSWMMVisMapTool *tool = m_view->activeTool();
        m_labelsOn || canvas->meshProfileOverlay() || canvas->profilePathOverlay() ||
        !canvas->overlays().empty() ||
        (tool && tool->canvas() == static_cast<IMapSurface *>(m_view)))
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

    // P4.3: the model's labels as the 2D map paints them; the scene cache stores y flipped. C5:
    // with the shown results rows' labels (they paint with the model hidden, as in 2D).
    m_labelsOn = false;
    if (auto *model = qobject_cast<SWMMModelLayer *>(m_view->modelLayer())) {
        p.save();
        p.setOpacity(model->opacity());
        m_labelsOn = SWMMLayerItem::paintLabels(
            p, *model, m_labelCache, m_view->pixelsPerCanvasUnit(), m_view->scaleDenominator(),
            [this](const QPointF &scene) { return m_view->visiblePixel(scene.x(), -scene.y()); },
            m_view->resultsLayer());
        p.restore();
    }
    // D4: the 2D results' value labels as 2D draws them, on the mesh as drawn.
    if (m_view->meshLabels()) {
        paintMeshLabels(p, m_view->placedMeshLabels());
        m_labelsOn = true;
    }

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

    // R35: the 1D profile tool's end-node halos and paths, as the 2D map paints them (on the
    // terrain, as the tools paint).
    if (const ProfilePathOverlay *profile = m_view->canvas()->profilePathOverlay()) {
        profile->paintOverlay(p, [this](const QPointF &scene) {
            int px = 0;
            int py = 0;
            m_view->toPixelCoords(scene.x(), -scene.y(), px, py);
            return QPointF(px, py);
        });
    }
    // The profiles' paths and markers: on the ground as drawn, the marker a pin standing on it with
    // a drop line to the water table (the 2D profile's line, the 1D profile's marker).
    const auto ground = [this](const QPointF &scene) {
        const std::optional<QPointF> pixel = m_view->groundPixel(scene);
        return pixel ? *pixel : QPointF(qQNaN(), qQNaN());
    };
    const auto atElevation = [this](const QPointF &scene, double meters) {
        const std::optional<QPointF> pixel = m_view->elevationPixel(scene, meters);
        return pixel ? *pixel : QPointF(qQNaN(), qQNaN());
    };
    if (const MeshProfileOverlay *section = m_view->canvas()->meshProfileOverlay())
        section->paint3D(p, ground, atElevation);
    // The panels' overlays (the Particle Tracking release geometry), as the 2D map paints them.
    for (const MapOverlay *overlay : m_view->canvas()->overlays()) {
        if (const auto *marker = dynamic_cast<const MeshProfileOverlay *>(overlay)) {
            marker->paint3D(p, ground, atElevation);
            continue;
        }
        overlay->paintOverlay(p, [this](const QPointF &scene) {
            int px = 0;
            int py = 0;
            m_view->toPixelCoords(scene.x(), -scene.y(), px, py);
            return QPointF(px, py);
        });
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
