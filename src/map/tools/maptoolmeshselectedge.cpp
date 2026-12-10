/**
 * @file      maptoolmeshselectedge.cpp
 * @brief     Slice §V.VB — map tool that picks 2D mesh edges by single click or box rubber-band.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "map/tools/maptoolmeshselectedge.h"

#include "core/preferencesmanager.h"
#include "layers/openswmmvislayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "map/imapsurface.h"
#include "mesh/meshboundarygraph.h"
#include "mesh/meshcellgeom.h"
#include "mesh/meshobjectref.h"
#include "mesh/meshresult.h"
#include "selection/selectionmanager.h"
#include "ui/widgets/attributepickermenu.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QRectF>
#include <QSet>
#include <QVector>

#include <algorithm>
#include <cmath>

MapToolMeshSelectEdge::MapToolMeshSelectEdge(IMapSurface *canvas, SelectionManager *selection,
                                             QObject *parent)
    : OpenSWMMVisMapTool(QStringLiteral("mesh-select-edge"), canvas, parent), m_selection(selection)
{
}

void MapToolMeshSelectEdge::setBoundaryOnly(bool on)
{
    m_boundaryOnly = on;
}

void MapToolMeshSelectEdge::activate()
{
    OpenSWMMVisMapTool::activate();
    retargetMeshLayer_();
    m_dragging = false;
}

void MapToolMeshSelectEdge::deactivate()
{
    m_dragging = false;
    m_pathAnchorSlot = -1;
    m_pathClickHandled = false;
    m_lastEdgeSlot = -1;
    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("mesh-edge-tool-deactivate"));
    OpenSWMMVisMapTool::deactivate();
}

void MapToolMeshSelectEdge::retargetMeshLayer_()
{
    SWMM2DMeshLayer *found = findActiveMeshLayer_();
    if (found != m_target) {
        // Edge slots index the previous mesh — never carry an anchor or a
        // path start across a layer swap.
        clearPathAnchor_();
        m_lastEdgeSlot = -1;
        m_target = found;
    }
    // Nor across a rebuild of the layer's own geometry (UniqueConnection
    // makes this idempotent, so it is safe to call on every retarget).
    if (m_target) {
        connect(m_target, &SWMM2DMeshLayer::sceneGeometryReady, this,
                &MapToolMeshSelectEdge::onMeshGeometryReady_, Qt::UniqueConnection);
    }
}

void MapToolMeshSelectEdge::clearPathAnchor_()
{
    if (m_pathAnchorSlot < 0)
        return;
    m_pathAnchorSlot = -1;
    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("mesh-edge-anchor-clear"));
}

void MapToolMeshSelectEdge::onMeshGeometryReady_()
{
    // Slot numbering no longer means the same edge after a rebuild.
    clearPathAnchor_();
    m_lastEdgeSlot = -1;
}

bool MapToolMeshSelectEdge::boundaryFlagsReady_() const
{
    return m_target && m_target->sceneGeometryComplete();
}

bool MapToolMeshSelectEdge::waitForBoundaryFlags_()
{
    if (boundaryFlagsReady_())
        return false;
    emit statusMessageChanged(tr("Boundary edges can be picked once the mesh finishes loading."));
    return true;
}

SWMM2DMeshLayer *MapToolMeshSelectEdge::findActiveMeshLayer_() const
{
    if (!m_canvas)
        return nullptr;
    for (OpenSWMMVisLayer *l : m_canvas->layers()) {
        auto *mesh = qobject_cast<SWMM2DMeshLayer *>(l);
        if (mesh && mesh->isActiveMesh())
            return mesh;
    }
    for (OpenSWMMVisLayer *l : m_canvas->layers()) {
        if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(l))
            return mesh;
    }
    return nullptr;
}

QPointF MapToolMeshSelectEdge::pixelToScene_(int px, int py) const
{
    double mx = 0.0, my = 0.0;
    toMapCoords(px, py, mx, my);
    return QPointF(mx, -my);
}

double MapToolMeshSelectEdge::pickTolerancePx_() const
{
    return std::max(double(PreferencesManager::instance()->clickTolerancePx()), kPickTolPx);
}

double MapToolMeshSelectEdge::pixelsPerSceneUnitAt_(const QPoint &pixel) const
{
    // The larger footprint of one pixel along x and along y (OpenSWMMVisMapToolSelect::selectAtPoint
    // measures its tolerance the same way): the tolerance is in pixels on the screen.
    const QPointF sp = pixelToScene_(pixel.x(), pixel.y());
    const QPointF diagonal = pixelToScene_(pixel.x() + 1, pixel.y() + 1);
    const double footprint =
        std::max(std::abs(diagonal.x() - sp.x()), std::abs(diagonal.y() - sp.y()));
    return footprint > 0.0 ? 1.0 / footprint : 1.0;
}

int MapToolMeshSelectEdge::pickEdgeAtPixel_(const QPoint &pos, bool boundaryOnly) const
{
    if (!m_target)
        return -1;
    const QPointF sp = pixelToScene_(pos.x(), pos.y());
    return m_target->pickEdgeAt(sp.x(), sp.y(), pickTolerancePx_(), pixelsPerSceneUnitAt_(pos),
                                boundaryOnly);
}

int MapToolMeshSelectEdge::pathStartFromSelection_() const
{
    if (!m_target || !m_selection)
        return -1;

    auto usableBoundarySlot = [this](int slot) {
        if (slot < 0)
            return false;
        if (!m_target->isBoundaryEdge(mesh::slotCell(slot), mesh::slotLocal(slot)))
            return false;
        return m_selection->contains(mesh::MeshObjectRef::edge(
            m_target->sourcePath(), mesh::slotCell(slot), mesh::slotLocal(slot)));
    };

    // The edge this tool last selected on its own wins. That is what makes
    // runs chain: a committed path leaves its far end as the start of the
    // next one even though the selection now holds the whole run.
    if (usableBoundarySlot(m_lastEdgeSlot))
        return m_lastEdgeSlot;

    // Otherwise only an unambiguous selection can seed the path — one edge
    // on this mesh, wherever it was picked from.
    const QString wantKey = mesh::MeshObjectRef::layerKey(m_target->sourcePath());
    int only = -1;
    for (const SWMMObjectRef &ref : m_selection->selection()) {
        if (ref.objectType != SWMMObjectRef::MeshEdge)
            continue;
        QString lk;
        int tri = -1, eLocal = -1;
        if (!mesh::MeshObjectRef::parseEdge(ref, &lk, &tri, &eLocal))
            continue;
        if (lk != wantKey)
            continue;
        if (only >= 0)
            return -1; // more than one — ambiguous
        only = mesh::edgeSlot(tri, eLocal);
    }
    return usableBoundarySlot(only) ? only : -1;
}

void MapToolMeshSelectEdge::handlePathClick_(const QPoint &pos)
{
    if (!m_target)
        retargetMeshLayer_();
    if (!m_target || !m_selection)
        return;
    if (waitForBoundaryFlags_())
        return;

    // Path picking is boundary-only regardless of the A/B interior toggle:
    // the graph has no interior arcs to route along.
    const int flat = pickEdgeAtPixel_(pos, /*boundaryOnly=*/true);
    if (flat < 0) {
        emit statusMessageChanged(tr("Path selection requires boundary edges."));
        return;
    }

    const int start = (m_pathAnchorSlot >= 0) ? m_pathAnchorSlot : pathStartFromSelection_();
    if (start < 0) {
        // Nothing to start from — place an explicit anchor instead.
        m_pathAnchorSlot = flat;
        emit statusMessageChanged(
            tr("Path anchor set — Ctrl-click another boundary edge to add the "
               "chain between them."));
        if (m_canvas)
            m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("mesh-edge-anchor-set"));
        return;
    }

    const QVector<int> path = m_target->boundaryGraph().shortestPath(start, flat);
    if (path.isEmpty()) {
        // Disconnected boundary loops (or geometry not ready yet) — keep the
        // anchor so the user can try another target.
        emit statusMessageChanged(tr("No boundary path between those edges."));
        return;
    }

    const QString sourcePath = m_target->sourcePath();
    QSet<SWMMObjectRef> refs;
    refs.reserve(path.size());
    for (int slot : path)
        refs.insert(
            mesh::MeshObjectRef::edge(sourcePath, mesh::slotCell(slot), mesh::slotLocal(slot)));
    m_selection->select(refs, SelectionManager::Add);

    m_pathAnchorSlot = -1;
    // The far end starts the next run, so Ctrl-clicking along the boundary
    // keeps extending it.
    m_lastEdgeSlot = flat;
    emit statusMessageChanged(
        tr("Added %n boundary edge(s) along the path.", nullptr, int(path.size())));
    // Scene, not Overlay alone — the highlight is layer content behind the
    // cached QSG framebuffer (see mouseReleaseEvent).
    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                             QStringLiteral("mesh-edge-path-select"));
}

void MapToolMeshSelectEdge::mousePressEvent(QMouseEvent *event)
{
    if (!m_canvas || !m_selection)
        return;

    if (event->button() == Qt::RightButton) {
        // Right-click an edge → context menu to plot its flow + flux time series.
        if (!m_target)
            retargetMeshLayer_();
        if (!m_target)
            return;
        if (m_boundaryOnly && waitForBoundaryFlags_())
            return;
        const QPointF sp = pixelToScene_(event->pos().x(), event->pos().y());
        const int flat = m_target->pickEdgeAt(sp.x(), sp.y(), pickTolerancePx_(),
                                              pixelsPerSceneUnitAt_(event->pos()), m_boundaryOnly);
        if (flat < 0)
            return;
        const int tri = mesh::slotCell(flat);
        const int eLocal = mesh::slotLocal(flat);
        // Highlight the right-clicked edge so the menu target is obvious.
        m_selection->select(mesh::MeshObjectRef::edge(m_target->sourcePath(), tri, eLocal),
                            SelectionManager::Replace);
        m_lastEdgeSlot = flat;
        if (m_canvas)
            m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                                 QStringLiteral("mesh-edge-rclick"));

        // Same attribute picker as the 1D select tool. No availability
        // gating here (the tool only knows the mesh layer); the host checks
        // hasEdgeFluxData() on the active results layer.
        const auto attrs = openswmmvis::ui::AttributePickerMenu::execForMeshKind(
            openswmmvis::plot::ObjectRef::Kind::Mesh2DEdge, event->globalPosition().toPoint(),
            nullptr);
        for (const auto &d : attrs)
            emit plotEdgeFluxRequested(m_target, tri, eLocal, d.attr);
        return;
    }

    if (event->button() != Qt::LeftButton)
        return;

    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        // Ctrl/⌘ is path picking in this tool (it is NOT Toggle). Handled on
        // press; the flag makes the matching release a no-op so it doesn't
        // also run a plain single-click select.
        handlePathClick_(event->pos());
        m_pathClickHandled = true;
        m_dragging = false;
        return;
    }

    m_startPixel = event->pos();
    m_currentPixel = event->pos();
    m_dragging = false;
}

void MapToolMeshSelectEdge::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_canvas)
        return;
    if (event->buttons() & Qt::LeftButton) {
        m_currentPixel = event->pos();
        if (!m_dragging) {
            const int dx = std::abs(m_currentPixel.x() - m_startPixel.x());
            const int dy = std::abs(m_currentPixel.y() - m_startPixel.y());
            if (dx > kDragThreshPx || dy > kDragThreshPx)
                m_dragging = true;
        }
        if (m_dragging)
            m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("mesh-edge-rubberband"));
    }
}

void MapToolMeshSelectEdge::mouseReleaseEvent(QMouseEvent *event)
{
    if (!m_canvas || !m_selection)
        return;
    if (event->button() != Qt::LeftButton)
        return;

    if (m_pathClickHandled) {
        m_pathClickHandled = false;
        m_dragging = false;
        return;
    }

    if (!m_target)
        retargetMeshLayer_();
    if (!m_target) {
        m_dragging = false;
        return;
    }
    if (m_boundaryOnly && waitForBoundaryFlags_()) {
        // The rubber band, if any, goes; the selection stays.
        m_dragging = false;
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("mesh-edge-not-ready"));
        return;
    }

    const bool addMode = event->modifiers().testFlag(Qt::ShiftModifier);
    const SelectionManager::Mode mode = addMode ? SelectionManager::Add : SelectionManager::Replace;

    const QString sourcePath = m_target->sourcePath();

    if (m_dragging) {
        // Box select: every edge that meets the box (Owner 2026-12-10 (P4): its segment, not its
        // midpoint, so a thin box across an edge takes it).
        const QPointF a = pixelToScene_(m_startPixel.x(), m_startPixel.y());
        const QPointF b = pixelToScene_(m_currentPixel.x(), m_currentPixel.y());
        const QRectF box = QRectF(a, b).normalized();
        QSet<SWMMObjectRef> picked;
        for (int flat : m_target->pickEdgesInRect(box, m_boundaryOnly))
            picked.insert(
                mesh::MeshObjectRef::edge(sourcePath, mesh::slotCell(flat), mesh::slotLocal(flat)));
        m_selection->select(picked, mode);
        // "The selected edge" is ambiguous after a box select, so a following
        // Ctrl-click places a fresh anchor rather than guessing a start.
        m_lastEdgeSlot = -1;
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("mesh-edge-rubberband-done"));
    } else {
        // Single click: nearest edge within tolerance.
        const QPointF sp = pixelToScene_(event->pos().x(), event->pos().y());
        const int flat = m_target->pickEdgeAt(sp.x(), sp.y(), pickTolerancePx_(),
                                              pixelsPerSceneUnitAt_(event->pos()), m_boundaryOnly);
        if (flat < 0) {
            if (mode == SelectionManager::Replace)
                m_selection->clear();
            m_lastEdgeSlot = -1;
        } else {
            const int tri = mesh::slotCell(flat);
            const int eLocal = mesh::slotLocal(flat);
            m_selection->select(mesh::MeshObjectRef::edge(sourcePath, tri, eLocal), mode);
            // Seeds the next Ctrl-click's path (see pathStartFromSelection_).
            m_lastEdgeSlot = flat;
        }
    }
    m_dragging = false;
    // Scene, not Overlay alone — see MapToolMeshSelectVertex for why.
    m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                         QStringLiteral("mesh-edge-select-done"));
}

void MapToolMeshSelectEdge::keyPressEvent(QKeyEvent *event)
{
    if (!m_selection)
        return;
    if (event->key() == Qt::Key_Escape) {
        // First Escape drops a pending path anchor; only a second one
        // clears the selection.
        if (m_pathAnchorSlot >= 0) {
            clearPathAnchor_();
            emit statusMessageChanged(tr("Path anchor cleared."));
            return;
        }
        m_selection->clear();
        m_lastEdgeSlot = -1;
        m_dragging = false;
        if (m_canvas)
            m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                                 QStringLiteral("mesh-edge-escape"));
        return;
    }
    if (event->key() == Qt::Key_A) {
        setBoundaryOnly(false);
        return;
    }
    if (event->key() == Qt::Key_B) {
        setBoundaryOnly(true);
        return;
    }
}

void MapToolMeshSelectEdge::paint(QPainter *painter, const MapExtent &,
                                  const SpatialReferenceSystem *)
{
    // Selected edges are highlighted by the mesh layer's renderer (via
    // setHighlightedEdges, driven by the toolbar's onSelectionChanged); the
    // tool draws only the transient box rubber-band during a drag and the
    // pending path anchor.
    if (!painter || !m_canvas)
        return;

    if (m_dragging) {
        const QPen pen(QColor(255, 200, 80, 220), 1.2, Qt::DashLine);
        painter->setPen(pen);
        painter->setBrush(QColor(255, 200, 80, 40));
        QRect r(m_startPixel, m_currentPixel);
        painter->drawRect(r.normalized());
    }

    if (m_pathAnchorSlot >= 0 && m_target) {
        const int tri = mesh::slotCell(m_pathAnchorSlot);
        const int eLocal = mesh::slotLocal(m_pathAnchorSlot);
        const auto &triangles = m_target->mesh().triangles;
        const auto &nodes = m_target->m_sceneNodes;
        if (tri >= 0 && tri < triangles.size() && eLocal < triangles[tri].vertexCount()) {
            const auto &t = triangles[tri];
            int v0 = -1, v1 = -1;
            mesh::edgeEndpoints(t, eLocal, v0, v1);
            if (v0 >= 0 && v0 < nodes.size() && v1 >= 0 && v1 < nodes.size()) {
                // Scene y is negated map y (see pixelToScene_).
                int ax = 0, ay = 0, bx = 0, by = 0;
                toPixelCoords(nodes[v0].pt.x(), -nodes[v0].pt.y(), ax, ay);
                toPixelCoords(nodes[v1].pt.x(), -nodes[v1].pt.y(), bx, by);
                painter->setBrush(Qt::NoBrush);
                // Magenta reads distinctly against the cyan selection
                // highlight in both the light and dark canvas themes.
                painter->setPen(QPen(QColor(255, 0, 200, 230), 4.0, Qt::SolidLine, Qt::RoundCap));
                painter->drawLine(ax, ay, bx, by);
            }
        }
    }
}
