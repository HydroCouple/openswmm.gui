/**
 * @file      maptoolmeshselectvertex.cpp
 * @brief     Slice §V.VB — map tool that picks 2D mesh vertices by single click (within 12 px
 *            tolerance) or by box rubber-band.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "map/tools/maptoolmeshselectvertex.h"

#include "core/preferencesmanager.h"
#include "layers/openswmmvislayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "map/imapsurface.h"
#include "mesh/meshobjectref.h"
#include "selection/selectionmanager.h"
#include "ui/widgets/attributepickermenu.h"

#include <QAction>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QRectF>
#include <QSet>

#include <algorithm>
#include <cmath>

MapToolMeshSelectVertex::MapToolMeshSelectVertex(IMapSurface *canvas, SelectionManager *selection,
                                                 QObject *parent)
    : OpenSWMMVisMapTool(QStringLiteral("mesh-select-vertex"), canvas, parent),
      m_selection(selection)
{
}

void MapToolMeshSelectVertex::activate()
{
    OpenSWMMVisMapTool::activate();
    m_target = findActiveMeshLayer_();
    m_dragging = false;
}

void MapToolMeshSelectVertex::deactivate()
{
    m_dragging = false;
    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("mesh-vertex-tool-deactivate"));
    OpenSWMMVisMapTool::deactivate();
}

SWMM2DMeshLayer *MapToolMeshSelectVertex::findActiveMeshLayer_() const
{
    if (!m_canvas)
        return nullptr;
    for (OpenSWMMVisLayer *l : m_canvas->layers()) {
        auto *mesh = qobject_cast<SWMM2DMeshLayer *>(l);
        if (mesh && mesh->isActiveMesh())
            return mesh;
    }
    // Fallback: first mesh layer on the canvas, if any.
    for (OpenSWMMVisLayer *l : m_canvas->layers()) {
        if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(l))
            return mesh;
    }
    return nullptr;
}

QPointF MapToolMeshSelectVertex::pixelToScene_(int px, int py) const
{
    double mx = 0.0, my = 0.0;
    toMapCoords(px, py, mx, my);
    // Layer convention: scene Y is flipped relative to map Y (see
    // SWMM2DMeshLayer::rebuildSceneGeometry).
    return QPointF(mx, -my);
}

double MapToolMeshSelectVertex::pickTolerancePx_() const
{
    return std::max(double(PreferencesManager::instance()->clickTolerancePx()), kPickTolPx);
}

double MapToolMeshSelectVertex::pixelsPerSceneUnitAt_(const QPoint &pixel) const
{
    // The larger footprint of one pixel along x and along y (OpenSWMMVisMapToolSelect::selectAtPoint
    // measures its tolerance the same way): the tolerance is in pixels on the screen.
    const QPointF sp = pixelToScene_(pixel.x(), pixel.y());
    const QPointF diagonal = pixelToScene_(pixel.x() + 1, pixel.y() + 1);
    const double footprint =
        std::max(std::abs(diagonal.x() - sp.x()), std::abs(diagonal.y() - sp.y()));
    return footprint > 0.0 ? 1.0 / footprint : 1.0;
}

void MapToolMeshSelectVertex::mousePressEvent(QMouseEvent *event)
{
    if (!m_canvas || !m_selection)
        return;

    if (event->button() == Qt::RightButton) {
        if (!m_target)
            m_target = findActiveMeshLayer_();
        if (!m_target)
            return;

        // Target = the current vertex selection for this mesh; if empty, pick
        // the vertex under the cursor and select it.
        const QString wantKey = mesh::MeshObjectRef::layerKey(m_target->sourcePath());
        QVector<int> selected;
        for (const SWMMObjectRef &ref : m_selection->selection()) {
            if (ref.objectType != SWMMObjectRef::MeshVertex)
                continue;
            QString lk;
            int vi = -1;
            if (mesh::MeshObjectRef::parseVertex(ref, &lk, &vi) && lk == wantKey)
                selected.push_back(vi);
        }
        if (selected.isEmpty()) {
            const QPointF sp = pixelToScene_(event->pos().x(), event->pos().y());
            const int idx = m_target->pickVertexAt(sp.x(), sp.y(), pickTolerancePx_(),
                                                   pixelsPerSceneUnitAt_(event->pos()));
            if (idx < 0)
                return;
            m_selection->select(mesh::MeshObjectRef::vertex(m_target->sourcePath(), idx),
                                SelectionManager::Replace);
            if (m_canvas)
                m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("mesh-vertex-rclick"));
            selected.push_back(idx);
        }

        QMenu menu;
        QAction *header =
            menu.addAction(selected.size() == 1 ? tr("Vertex #%1").arg(selected.front())
                                                : tr("%1 vertices selected").arg(selected.size()));
        header->setEnabled(false);
        // Show elevation for a single vertex.
        if (selected.size() == 1) {
            const auto &nodes = m_target->m_sceneNodes;
            const int idx = selected.front();
            const double z = (idx < nodes.size()) ? static_cast<double>(nodes[idx].z) : 0.0;
            QAction *zAct = menu.addAction(tr("Elevation Z = %1").arg(z, 0, 'f', 3));
            zAct->setEnabled(false);
        }
        menu.addSeparator();
        // Same attribute picker as the 1D select tool, as a submenu under the
        // vertex header. Depth / HGL are always servable (interpolated from
        // incident cells), so no availability gating.
        using namespace openswmmvis;
        QMenu *plotMenu = ui::AttributePickerMenu::createForObjectKind(
            plot::ObjectRef::Kind::Mesh2DVertex, plot::UnitSystem::SI, nullptr);
        plotMenu->setTitle(tr("Plot Time Series…"));
        menu.addMenu(plotMenu);
        QAction *picked = menu.exec(event->globalPosition().toPoint());
        if (picked && plotMenu->actions().contains(picked)) {
            const plot::PlotAttribute a = ui::AttributePickerMenu::attributeFrom(picked);
            const QVector<plot::PlotAttribute> attrs =
                (a == plot::PlotAttribute::Unknown) // "All attributes"
                    ? plot::mesh2DVertexPlotAttributes()
                    : QVector<plot::PlotAttribute>{a};
            emit plotVertexSeriesRequested(m_target, selected, attrs);
        }
        delete plotMenu;
        return;
    }

    if (event->button() != Qt::LeftButton)
        return;
    m_startPixel = event->pos();
    m_currentPixel = event->pos();
    m_dragging = false;
}

void MapToolMeshSelectVertex::mouseMoveEvent(QMouseEvent *event)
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
            m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("mesh-vertex-rubberband"));
    }
}

void MapToolMeshSelectVertex::mouseReleaseEvent(QMouseEvent *event)
{
    if (!m_canvas || !m_selection)
        return;
    if (event->button() != Qt::LeftButton)
        return;

    if (!m_target)
        m_target = findActiveMeshLayer_();
    if (!m_target) {
        m_dragging = false;
        return;
    }

    const bool addMode = event->modifiers().testFlag(Qt::ShiftModifier);
    const bool toggleMode = event->modifiers().testFlag(Qt::ControlModifier);
    const SelectionManager::Mode mode =
        toggleMode ? SelectionManager::Toggle
                   : (addMode ? SelectionManager::Add : SelectionManager::Replace);

    const QString sourcePath = m_target->sourcePath();

    if (m_dragging) {
        // Box select: every vertex whose scene point falls inside the rect.
        const QPointF a = pixelToScene_(m_startPixel.x(), m_startPixel.y());
        const QPointF b = pixelToScene_(m_currentPixel.x(), m_currentPixel.y());
        QRectF box(a, b);
        box = box.normalized();
        QSet<SWMMObjectRef> picked;
        const auto &nodes = m_target->m_sceneNodes;
        for (int i = 0; i < nodes.size(); ++i) {
            if (box.contains(nodes[i].pt))
                picked.insert(mesh::MeshObjectRef::vertex(sourcePath, i));
        }
        m_selection->select(picked, mode);
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("mesh-vertex-rubberband-done"));
    } else {
        // Single click: nearest vertex within tolerance.
        const QPointF sp = pixelToScene_(event->pos().x(), event->pos().y());
        const int idx = m_target->pickVertexAt(sp.x(), sp.y(), pickTolerancePx_(),
                                               pixelsPerSceneUnitAt_(event->pos()));
        if (idx < 0) {
            if (mode == SelectionManager::Replace)
                m_selection->clear();
        } else {
            m_selection->select(mesh::MeshObjectRef::vertex(sourcePath, idx), mode);
        }
    }
    m_dragging = false;
    // Scene, not Overlay alone: the highlight is layer content, and the mesh
    // renders through the cached QSG framebuffer, which only the Scene channel
    // marks dirty. Overlay alone just repaints the widget from stale caches —
    // the selection then appeared only after a zoom changed the extent.
    m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                         QStringLiteral("mesh-vertex-select-done"));
}

void MapToolMeshSelectVertex::keyPressEvent(QKeyEvent *event)
{
    if (!m_selection)
        return;
    if (event->key() == Qt::Key_Escape) {
        m_selection->clear();
        m_dragging = false;
        if (m_canvas)
            m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("mesh-vertex-escape"));
    }
}

void MapToolMeshSelectVertex::paint(QPainter *painter, const MapExtent &,
                                    const SpatialReferenceSystem *)
{
    // Selected vertices are highlighted by the mesh layer's renderer (via
    // setHighlightedVertices, driven by the toolbar's onSelectionChanged);
    // the tool only draws the transient box rubber-band during a drag.
    if (!painter || !m_dragging || !m_canvas)
        return;
    const QPen pen(QColor(80, 160, 255, 220), 1.2, Qt::DashLine);
    painter->setPen(pen);
    painter->setBrush(QColor(80, 160, 255, 40));
    QRect r(m_startPixel, m_currentPixel);
    painter->drawRect(r.normalized());
}
