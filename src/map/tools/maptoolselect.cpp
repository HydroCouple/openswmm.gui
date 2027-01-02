#include "core/swmmunits.h"
#include "ui/dialogs/traceanalysisdialog.h"
#include <QInputDialog>
/**
 * @file      maptoolselect.cpp
 * @brief     Tool that selects features in vector and SWMM model layers.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/tools/maptoolselect.h"
#include "map/tools/maptooladdtext.h"
#include "layers/annotationlayer.h"
#include "core/preferencesmanager.h"
#include "map/imapsurface.h"
#include "map/mapsurfacenotifier.h"
#include "map/networkplotpick.h"
#include "swmmvisprojectwindow.h"
#include "map/mapextent.h"
#include "map/mapundostack.h"
#include "layers/featurelayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/timeserieslayer.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "layers/vjsourcesummary.h"
#include "layers/gwsourcesummary.h"

#include "core/editgeometry.h"
#include "core/unitsystem.h"
#include "plot/swmmoutrunlayer.h"
#include "ui/widgets/attributepickermenu.h"
#include "ui/dialogs/typeconversionflow.h"
#include "ui/theme/iconfactory.h"

#include <openswmm/engine/openswmm_subcatchments.h>
#include <openswmm/engine/openswmm_infrastructure.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_gages.h>

#include <QAction>
#include <QDebug>
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QIcon>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QVariantMap>
#include <QWidget>

#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_edit.h> // SWMM_ImpactReport — cascade lookup
#include <openswmm/engine/openswmm_engine.h>

#include <algorithm>

namespace swmmunits = openswmmvis::core::units;

// Bulk-delete timings (BULK_DELETE_AND_WINDOWS_OPEN_PERF_PLAN Phase 0) —
// per-file definition of the shared "openswmm.bulkdelete" category (the
// lcTsLoad* idiom; swmmmodellayer.cpp times the endBulkEdit close under the
// same name). Enable with QT_LOGGING_RULES="openswmm.bulkdelete=true".
Q_LOGGING_CATEGORY(lcBulkDelTool, "openswmm.bulkdelete")

namespace
{
// identifyAt "elementType" string → SWMMModelLayer kind bit. SWMM names
// are per-type namespaces, so selection carries the kind of the object
// that was actually hit. Unknown strings fall back to all kinds (legacy
// name-wide behavior) rather than silently selecting nothing.
/**
 * @param[in] t Exact identify elementType string; Node/Link/Subcatchment/RainGage recognized.
 * @return Corresponding typed selection bit, kKindAll unknown/empty for legacy name-wide behavior.
 *   No mutation or type validation against engine.
 */
quint8 kindBitForElementType(const QString &t)
{
    if (t == QLatin1String("Node"))
        return SWMMModelLayer::kKindNode;
    if (t == QLatin1String("Link"))
        return SWMMModelLayer::kKindLink;
    if (t == QLatin1String("Subcatchment"))
        return SWMMModelLayer::kKindCatch;
    if (t == QLatin1String("RainGage"))
        return SWMMModelLayer::kKindGage;
    return SWMMModelLayer::kKindAll;
}

// SWMMObjectRef::ObjectType → kind bit (context-menu paths hold typed refs).
/**
 * @param[in] objectType SWMMObjectRef enum value supplied as int.
 * @return Node/Link/Subcatchment/RainGage kind bit, kKindAll otherwise. No engine query or
 *   mutation.
 */
quint8 kindBitForObjectType(int objectType)
{
    switch (objectType) {
    case SWMMObjectRef::Node:
        return SWMMModelLayer::kKindNode;
    case SWMMObjectRef::Link:
        return SWMMModelLayer::kKindLink;
    case SWMMObjectRef::Subcatchment:
        return SWMMModelLayer::kKindCatch;
    case SWMMObjectRef::RainGage:
        return SWMMModelLayer::kKindGage;
    default:
        return SWMMModelLayer::kKindAll;
    }
}

// G5 — delete-prompt sentence for nodes that receive groundwater from
// subcatchments ([GROUNDWATER] Node). Empty when none of `nodeIdxs` does.
/**
 * @param[in] eng Borrowed current engine handle passed to groundwater source query.
 * @param[in] nodeIdxs Current node indices; duplicates not removed.
 * @return Empty when summed source count0, otherwise translated singular/plural deletion note
 *   chosen by requested node-list size. Count sums every node query, so duplicate indices can
 *   double-count. No engine mutation; callers append to confirmation prompts.
 */
QString groundwaterSourcesNote(SWMM_Engine eng, const QList<int> &nodeIdxs)
{
    int n = 0;
    for (int ni : nodeIdxs)
        n += OpenSWMMVis::Groundwater::groundwaterSourceSubcatchments(eng, ni).size();
    if (n == 0)
        return {};
    return (nodeIdxs.size() == 1)
               ? QObject::tr("%n subcatchment(s) discharge groundwater to this node "
                             "and will lose their receiving node.",
                             nullptr, n)
               : QObject::tr("%n subcatchment(s) discharge groundwater to the selected "
                             "nodes and will lose their receiving node.",
                             nullptr, n);
}

/*!
 * \brief Owner 2026-12-10 (R1): the topmost visible results layer of \p model on \p canvas, the
 *        one that draws its network while the model layer is hidden; null when none is shown.
 */
SWMMResultsLayer *topmostVisibleResultsLayer(const IMapSurface *canvas, const SWMMModelLayer *model)
{
    const auto layers = canvas->layers();
    for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
        auto *output = qobject_cast<SWMMResultsLayer *>(*it);
        if (output && output->isVisible() && output->modelLayer() == model)
            return output;
    }
    return nullptr;
}

/*!
 * \brief Sets \p sl's selection from a rubber band's typed hits: Control removes the hit kinds from
 *        the selection (entries emptied of every kind drop out), Shift adds them to it, otherwise
 *        they replace it. SWMM names are per-type namespaces, so the kinds stay typed: a rect over a
 *        subcatchment must not also select its same-named gage unless the gage point itself is
 *        inside the rect.
 */
void applyRectHits(SWMMModelLayer *sl, const QStringList &nh, const QStringList &gh,
                   const QStringList &lh, const QStringList &sh, Qt::KeyboardModifiers mods)
{
    QVector<SWMMModelLayer::SelectedElement> sel;
    if (mods & Qt::ControlModifier) {
        // Ctrl-rubber-band removes hit kinds from the existing
        // selection (entries emptied of every kind drop out).
        QHash<QString, quint8> hitBits;
        const auto collect = [&hitBits](const QStringList &names, quint8 kind) {
            for (const QString &n : names)
                hitBits[n] |= kind;
        };
        collect(nh, SWMMModelLayer::kKindNode);
        collect(gh, SWMMModelLayer::kKindGage);
        collect(lh, SWMMModelLayer::kKindLink);
        collect(sh, SWMMModelLayer::kKindCatch);
        for (const auto &e : sl->selectedElements()) {
            const quint8 kinds = e.kinds & ~hitBits.value(e.name, 0);
            if (kinds)
                sel.append({e.name, kinds});
        }
    } else {
        if (mods & Qt::ShiftModifier)
            sel = sl->selectedElements();
        QHash<QString, int> at; // name → index in sel
        at.reserve(sel.size());
        for (int i = 0; i < sel.size(); ++i)
            at.insert(sel[i].name, i);
        const auto merge = [&sel, &at](const QStringList &names, quint8 kind) {
            for (const QString &n : names) {
                const auto it = at.constFind(n);
                if (it != at.constEnd()) {
                    sel[it.value()].kinds |= kind;
                    continue;
                }
                at.insert(n, sel.size());
                sel.append({n, kind});
            }
        };
        merge(nh, SWMMModelLayer::kKindNode);
        merge(gh, SWMMModelLayer::kKindGage);
        merge(lh, SWMMModelLayer::kKindLink);
        merge(sh, SWMMModelLayer::kKindCatch);
    }
    sl->setSelectedElements(sel);
}
} // namespace

OpenSWMMVisMapToolSelect::OpenSWMMVisMapToolSelect(IMapSurface *canvas, QObject *parent)
    : OpenSWMMVisMapTool(QStringLiteral("Select"), canvas, parent)
{
    m_textEditor = new OpenSWMMVisMapToolAddText(canvas, nullptr, this);
    if (auto *project =
            canvas ? qobject_cast<SWMMVisProjectWindow *>(canvas->surfaceWidget()->parent())
                   : nullptr) {
        connect(project, &SWMMVisProjectWindow::editSessionChanged, this, [this](bool active) {
            if (!active && m_textGesture)
                m_textEditor->deactivate();
        });
    }
    // Slice V wiring — the hard-coded `m_pixelTol` / `m_dragThreshPx`
    // stay as fall-backs, but live usage prefers the PreferencesManager
    // value so Tools → Preferences takes effect without a restart.
    auto *prefs = PreferencesManager::instance();
    m_pixelTol = prefs->clickTolerancePx();
    m_dragThreshPx = prefs->dragThresholdPx();
    connect(prefs, &PreferencesManager::preferenceChanged, this,
            [this, prefs](const QString &grp, const QString &key) {
                if (grp != QStringLiteral("Selection"))
                    return;
                if (key == QStringLiteral("ClickTolerancePx"))
                    m_pixelTol = prefs->clickTolerancePx();
                else if (key == QStringLiteral("DragThresholdPx"))
                    m_dragThreshPx = prefs->dragThresholdPx();
            });
}

QCursor OpenSWMMVisMapToolSelect::cursor() const
{
    return Qt::ArrowCursor;
}

int OpenSWMMVisMapToolSelect::pixelTolerance() const
{
    return m_pixelTol;
}

void OpenSWMMVisMapToolSelect::setPixelTolerance(int pixels)
{
    if (m_pixelTol != pixels) {
        m_pixelTol = pixels;
        emit pixelToleranceChanged(pixels);
    }
}

QColor OpenSWMMVisMapToolSelect::rubberBandColor() const
{
    return m_rubberColor;
}

void OpenSWMMVisMapToolSelect::setRubberBandColor(const QColor &color)
{
    if (m_rubberColor != color) {
        m_rubberColor = color;
        emit rubberBandColorChanged(color);
    }
}

void OpenSWMMVisMapToolSelect::activate()
{
    m_dragging = false;
    OpenSWMMVisMapTool::activate();
}

void OpenSWMMVisMapToolSelect::deactivate()
{
    m_textEditor->deactivate();
    m_textGesture = false;
    m_dragging = false;
    clearEditMode();
    OpenSWMMVisMapTool::deactivate();
}

OpenSWMMVisAnnotationLayer *
OpenSWMMVisMapToolSelect::editableTextLayerAt(const QPointF &pixel) const
{
    if (!m_canvas)
        return nullptr;
    const auto *project = qobject_cast<SWMMVisProjectWindow *>(m_canvas->surfaceWidget()->parent());
    if (!project || !project->isEditSessionActive())
        return nullptr;
    // Match painting order: text in the highest visible layer gets the click.
    const auto layers = m_canvas->layers();
    for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
        auto *text = qobject_cast<OpenSWMMVisAnnotationLayer *>(*it);
        if (text && text->annotationAtPixel(pixel))
            return text;
    }
    return nullptr;
}

void OpenSWMMVisMapToolSelect::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_textEditor->deactivate();
        m_textGesture = false;
        if (auto *text = editableTextLayerAt(event->position())) {
            clearEditMode();
            m_dragging = false;
            m_textGesture = true;
            m_textEditor->setLayer(text);
            m_textEditor->mousePressEvent(event);
            event->accept();
            return;
        }
    }
    // ── Edit sub-mode intercept ───────────────────────────────────────────
    if (m_editKind != EditKind::None) {
        if (event->button() == Qt::LeftButton) {
            const int h = hitTestEditHandle(event->pos());
            if (h >= 0) {
                // Starting a group drag when multiple handles are selected
                // and this handle is one of them; otherwise select just this
                // one and do a single-handle drag.
                const bool groupDrag = m_editSelectedHandles.size() > 1 &&
                                       m_editSelectedHandles.contains(h) &&
                                       m_editKind != EditKind::Node && m_editKind != EditKind::Gage;
                if (!groupDrag) {
                    m_editSelectedHandles.clear();
                    m_editSelectedHandles.insert(h);
                }

                m_editDragging = true;
                m_editDragHandle = h;

                // Record the pre-drag position so snap can exclude this exact
                // vertex while still snapping to every other vertex on the same
                // (or any other) object.
                m_editDragOrigPt = m_editHandles[h];

                // Snapshot for delta tracking (group drag) and undo (node).
                double mgx = 0.0, mgy = 0.0;
                toMapCoords(event->pos().x(), event->pos().y(), mgx, mgy);
                m_editGroupDragPrev = QPointF(mgx, mgy);

                if (m_editKind == EditKind::Node || m_editKind == EditKind::Gage) {
                    m_editNodeOrigX = m_editHandles[h].x();
                    m_editNodeOrigY = m_editHandles[h].y();
                } else if (m_editKind == EditKind::Subcatch) {
                    m_editCentroidPrev = m_editHandles[0];
                }
                event->accept();
                return;
            }
            // No handle hit: begin potential rubber-band vertex selection.
            m_editPressedEmpty = true;
            m_editRubberbanding = false;
            m_editRubberStart = event->pos();
            m_editRubberCurrent = event->pos();
            m_editSelectedHandles.clear();
            event->accept();
            return;
        } else if (event->button() == Qt::RightButton && m_editLayer && m_editSoaIdx >= 0 &&
                   (m_editKind == EditKind::Link || m_editKind == EditKind::Subcatch)) {
            const int h = hitTestEditHandle(event->pos());

            if (m_editKind == EditKind::Link) {
                // Link: right-click handle → delete vertex/vertices.
                //       right-click segment → insert vertex.
                QMenu menu;
                if (h >= 0) {
                    // Multi-selection: offer batch delete when this handle is selected.
                    const bool multiSel =
                        m_editSelectedHandles.size() > 1 && m_editSelectedHandles.contains(h);
                    if (multiSel) {
                        QAction *delSel = menu.addAction(
                            tr("Delete %1 selected vertices").arg(m_editSelectedHandles.size()));
                        menu.addSeparator();
                        QAction *delOne = menu.addAction(tr("Delete this vertex"));
                        const auto chosen = menu.exec(event->globalPosition().toPoint());
                        if (chosen == delSel)
                            deleteSelectedEditHandles();
                        else if (chosen == delOne)
                            commitLinkDrag(EditGeometry::removedAt(m_editHandles, h));
                    } else {
                        QAction *del = menu.addAction(tr("Delete vertex"));
                        if (menu.exec(event->globalPosition().toPoint()) == del)
                            commitLinkDrag(EditGeometry::removedAt(m_editHandles, h));
                    }
                } else {
                    double mx = 0.0, my = 0.0;
                    toMapCoords(event->pos().x(), event->pos().y(), mx, my);
                    const QVector<QPointF> full = m_editLayer->cachedLinkPolyline(m_editSoaIdx);
                    int seg = -1;
                    QPointF proj;
                    const double d = EditGeometry::distanceToPolyline(full, {mx, my}, &seg, &proj);
                    const double px2m =
                        m_canvas && m_canvas->surfaceWidget()->width() > 0
                            ? m_canvas->extent().width() / m_canvas->surfaceWidget()->width()
                            : 1.0;
                    if (d <= 10.0 * px2m && seg >= 0) {
                        QAction *ins = menu.addAction(tr("Insert vertex here"));
                        if (menu.exec(event->globalPosition().toPoint()) == ins) {
                            const int idx = std::clamp(seg, 0, (int)m_editHandles.size());
                            commitLinkDrag(EditGeometry::insertedAt(m_editHandles, idx, proj));
                        }
                    }
                }
            } else // EditKind::Subcatch
            {
                // Subcatch: right-click a vertex handle → delete (min 3 vertices).
                //           right-click a polygon edge   → insert vertex.
                // Handle 0 is the centroid (not a polygon vertex) — skip it.
                QMenu menu;
                if (h > 0) {
                    const bool multiSel =
                        m_editSelectedHandles.size() > 1 && m_editSelectedHandles.contains(h);
                    if (multiSel) {
                        // Count how many polygon vertices will actually be removed
                        // (ignore centroid handle 0 if somehow selected).
                        int numVerts = 0;
                        for (int s : std::as_const(m_editSelectedHandles))
                            if (s > 0)
                                ++numVerts;
                        QAction *delSel =
                            menu.addAction(tr("Delete %1 selected vertices").arg(numVerts));
                        menu.addSeparator();
                        const bool canDeleteOne = m_editSubcatchVerts.size() > 3;
                        QAction *delOne = menu.addAction(tr("Delete this vertex"));
                        delOne->setEnabled(canDeleteOne);
                        if (!canDeleteOne)
                            delOne->setToolTip(tr("A subcatchment must have at least 3 vertices"));
                        const auto chosen = menu.exec(event->globalPosition().toPoint());
                        if (chosen == delSel)
                            deleteSelectedEditHandles();
                        else if (chosen == delOne && canDeleteOne) {
                            const int vi = h - 1;
                            QVector<QPointF> newVerts =
                                EditGeometry::removedAt(m_editSubcatchVerts, vi);
                            commitSubcatchDrag(newVerts);
                            m_editSubcatchVerts = newVerts;
                            double cx = 0.0, cy = 0.0;
                            for (const QPointF &p : newVerts) {
                                cx += p.x();
                                cy += p.y();
                            }
                            cx /= newVerts.size();
                            cy /= newVerts.size();
                            m_editHandles.clear();
                            m_editHandles.reserve(1 + newVerts.size());
                            m_editHandles.append(QPointF(cx, cy));
                            m_editHandles.append(newVerts);
                        }
                    } else {
                        const bool canDelete = m_editSubcatchVerts.size() > 3;
                        QAction *del = menu.addAction(tr("Delete vertex"));
                        del->setEnabled(canDelete);
                        if (!canDelete)
                            del->setToolTip(tr("A subcatchment must have at least 3 vertices"));
                        if (menu.exec(event->globalPosition().toPoint()) == del && canDelete) {
                            // h is 1-based (handle 0 = centroid), vi is 0-based vertex index
                            const int vi = h - 1;
                            QVector<QPointF> newVerts =
                                EditGeometry::removedAt(m_editSubcatchVerts, vi);
                            commitSubcatchDrag(newVerts);
                            // Recompute handles from the committed vertices
                            m_editSubcatchVerts = newVerts;
                            double cx = 0.0, cy = 0.0;
                            for (const QPointF &p : newVerts) {
                                cx += p.x();
                                cy += p.y();
                            }
                            cx /= newVerts.size();
                            cy /= newVerts.size();
                            m_editHandles.clear();
                            m_editHandles.reserve(1 + newVerts.size());
                            m_editHandles.append(QPointF(cx, cy));
                            m_editHandles.append(newVerts);
                        }
                    } // closes else (non-multiSel single delete)
                } // closes if (h > 0)
                else {
                    // Right-click on the polygon body/edge — insert a vertex on the
                    // nearest polygon edge.  Close the polygon by appending the first
                    // vertex so distanceToPolyline tests the closing edge too.
                    if (m_editSubcatchVerts.size() >= 2) {
                        double mx = 0.0, my = 0.0;
                        toMapCoords(event->pos().x(), event->pos().y(), mx, my);

                        QVector<QPointF> closed = m_editSubcatchVerts;
                        closed.append(m_editSubcatchVerts.first()); // close the loop

                        int seg = -1;
                        QPointF proj;
                        const double d =
                            EditGeometry::distanceToPolyline(closed, {mx, my}, &seg, &proj);

                        const double px2m =
                            m_canvas && m_canvas->surfaceWidget()->width() > 0
                                ? m_canvas->extent().width() / m_canvas->surfaceWidget()->width()
                                : 1.0;
                        if (d <= 10.0 * px2m && seg >= 0) {
                            QAction *ins = menu.addAction(tr("Insert vertex here"));
                            if (menu.exec(event->globalPosition().toPoint()) == ins) {
                                // seg is an index into `closed`; since closed has one
                                // extra point at the end, a hit on the closing edge
                                // (seg == verts.size()-1) means we insert AFTER the last
                                // vertex, which wraps to the front — correct for a
                                // polygon.  clamp to [0, verts.size()].
                                const int insertIdx = std::clamp(
                                    seg + 1, 0, static_cast<int>(m_editSubcatchVerts.size()));
                                QVector<QPointF> newVerts =
                                    EditGeometry::insertedAt(m_editSubcatchVerts, insertIdx, proj);
                                commitSubcatchDrag(newVerts);
                                // Rebuild handles
                                m_editSubcatchVerts = newVerts;
                                double cx = 0.0, cy = 0.0;
                                for (const QPointF &p : newVerts) {
                                    cx += p.x();
                                    cy += p.y();
                                }
                                cx /= newVerts.size();
                                cy /= newVerts.size();
                                m_editHandles.clear();
                                m_editHandles.reserve(1 + newVerts.size());
                                m_editHandles.append(QPointF(cx, cy));
                                m_editHandles.append(newVerts);
                            }
                        }
                    }
                }
            }
            event->accept();
            return;
        }
    }

    // ── Normal select-tool behavior ─────────────────────────────────────
    if (event->button() == Qt::LeftButton) {
        m_dragging = false;
        m_startPixel = event->pos();
        m_currentPixel = event->pos();
    } else if (event->button() == Qt::RightButton) {
        showContextMenu(event->pos());
        event->accept();
    }
}

void OpenSWMMVisMapToolSelect::mouseMoveEvent(QMouseEvent *event)
{
    if (m_textGesture) {
        m_textEditor->mouseMoveEvent(event);
        event->accept();
        return;
    }
    // ── Edit sub-mode drag ────────────────────────────────────────────────
    if (m_editDragging && m_editDragHandle >= 0 && m_editDragHandle < m_editHandles.size()) {
        double mx = 0.0, my = 0.0;
        toMapCoords(event->pos().x(), event->pos().y(), mx, my);

        const bool groupDrag = m_editSelectedHandles.size() > 1 &&
                               m_editSelectedHandles.contains(m_editDragHandle) &&
                               m_editKind != EditKind::Node && m_editKind != EditKind::Gage;
        const bool centroidTranslate = m_editKind == EditKind::Subcatch && m_editDragHandle == 0;

        // Snap single-handle drags to the nearest node or link interior vertex.
        // Group drags and centroid-translate are excluded because their delta
        // is relative; snapping one absolute position would skew the whole group.
        double sx = mx, sy = my;
        m_snapping = false;
        if (!groupDrag && !centroidTranslate && m_editLayer) {
            // Convert kSnapRadiusPx pixels into map units at the current zoom.
            double sx1, sy1, sx2, sy2;
            toMapCoords(0, 0, sx1, sy1);
            toMapCoords(kSnapRadiusPx, 0, sx2, sy2);
            const double mapRadius = std::abs(sx2 - sx1);
            QPointF snapPt;
            if (m_editLayer->snapNearestPoint(mx, my, mapRadius, snapPt, m_editDragOrigPt)) {
                sx = snapPt.x();
                sy = snapPt.y();
                m_snapPt = snapPt;
                m_snapping = true;
            }
        }

        if (groupDrag) {
            const double dx = mx - m_editGroupDragPrev.x();
            const double dy = my - m_editGroupDragPrev.y();
            m_editGroupDragPrev = QPointF(mx, my);
            applyGroupDragDelta(dx, dy);
        } else if (centroidTranslate) {
            // Centroid handle → translate entire polygon.
            const double dx = mx - m_editCentroidPrev.x();
            const double dy = my - m_editCentroidPrev.y();
            m_editCentroidPrev = QPointF(mx, my);
            for (QPointF &v : m_editSubcatchVerts)
                v += QPointF(dx, dy);
            m_editHandles[0] = QPointF(mx, my);
            for (int i = 0; i < m_editSubcatchVerts.size(); ++i)
                m_editHandles[i + 1] = m_editSubcatchVerts[i];
        } else if (m_editKind == EditKind::Subcatch && m_editDragHandle > 0) {
            const int vi = m_editDragHandle - 1;
            m_editSubcatchVerts[vi] = QPointF(sx, sy);
            m_editHandles[m_editDragHandle] = QPointF(sx, sy);
            double cx = 0.0, cy = 0.0;
            for (const QPointF &p : m_editSubcatchVerts) {
                cx += p.x();
                cy += p.y();
            }
            cx /= m_editSubcatchVerts.size();
            cy /= m_editSubcatchVerts.size();
            m_editHandles[0] = QPointF(cx, cy);
        } else {
            m_editHandles[m_editDragHandle] = QPointF(sx, sy);
        }

        if (m_editKind == EditKind::Node && m_editLayer && m_editSoaIdx >= 0)
            m_editLayer->previewNodeMove(m_editSoaIdx, sx, sy);
        else if (m_editKind == EditKind::Gage && m_editLayer && m_editSoaIdx >= 0)
            m_editLayer->previewGageMove(m_editSoaIdx, sx, sy);

        if (m_canvas)
            m_canvas->invalidate(IMapSurface::Overlay | IMapSurface::Scene,
                                 QStringLiteral("select-edit-drag"));
        return;
    }

    // ── Edit rubber-band build ────────────────────────────────────────────
    if (m_editPressedEmpty && (event->buttons() & Qt::LeftButton)) {
        const QPoint delta = event->pos() - m_editRubberStart;
        if (!m_editRubberbanding &&
            (std::abs(delta.x()) > m_dragThreshPx || std::abs(delta.y()) > m_dragThreshPx))
            m_editRubberbanding = true;

        if (m_editRubberbanding) {
            m_editRubberCurrent = event->pos();
            if (m_canvas)
                m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("edit-rubberband"));
        }
        return;
    }

    // ── Rubber-band drag ──────────────────────────────────────────────────
    if (event->buttons() & Qt::LeftButton) {
        m_currentPixel = event->pos();
        QPoint delta = m_currentPixel - m_startPixel;

        if (!m_dragging &&
            (std::abs(delta.x()) > m_dragThreshPx || std::abs(delta.y()) > m_dragThreshPx))
            m_dragging = true;

        if (m_dragging && m_canvas)
            m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("select-tool-rubberband"));
        return;
    }

    // ── Hover cursor feedback ─────────────────────────────────────────────
    if (!m_canvas)
        return;

    // Show a size-all cursor when hovering over an edit handle.
    if (editableTextLayerAt(event->position())) {
        m_canvas->surfaceWidget()->setCursor(Qt::PointingHandCursor);
        return;
    }
    if (m_editKind != EditKind::None) {
        if (hitTestEditHandle(event->pos()) >= 0) {
            m_canvas->surfaceWidget()->setCursor(Qt::SizeAllCursor);
            return;
        }
        m_canvas->surfaceWidget()->setCursor(cursor());
        return;
    }

    double mx = 0.0, my = 0.0;
    toMapCoords(event->pos().x(), event->pos().y(), mx, my);
    double mx2 = 0.0, my2 = 0.0;
    toMapCoords(event->pos().x() + 12, event->pos().y() + 12, mx2, my2);
    const double tol = std::max(std::abs(mx2 - mx), std::abs(my2 - my));

    bool hovering = false;
    for (OpenSWMMVisLayer *l : m_canvas->layers()) {
        if (!l->isVisible())
            continue;
        auto *sl = qobject_cast<SWMMModelLayer *>(l);
        if (!sl)
            continue;
        if (sl->pickAt(mx, my, tol).valid) {
            hovering = true;
            break;
        }
    }
    m_canvas->surfaceWidget()->setCursor(hovering ? Qt::PointingHandCursor : cursor());
}

void OpenSWMMVisMapToolSelect::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;

    if (m_textGesture) {
        m_textGesture = false;
        m_textEditor->mouseReleaseEvent(event);
        event->accept();
        return;
    }

    // ── Complete edit rubber-band selection ───────────────────────────────
    if (m_editRubberbanding) {
        m_editRubberbanding = false;
        m_editPressedEmpty = false;
        selectHandlesInRect(QRect(m_editRubberStart, event->pos()).normalized());
        if (m_canvas)
            m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("edit-rubberband-commit"));
        return;
    }

    // ── Click on empty space → exit edit mode ─────────────────────────────
    if (m_editPressedEmpty) {
        m_editPressedEmpty = false;
        clearEditMode();
        return;
    }

    // ── Commit edit handle drag ───────────────────────────────────────────
    if (m_editDragging) {
        m_editDragging = false;
        const int h = m_editDragHandle;
        m_editDragHandle = -1;

        if (h >= 0 && m_editLayer && m_editSoaIdx >= 0) {
            if (m_editKind == EditKind::Node)
                commitNodeDrag(m_editHandles[0].x(), m_editHandles[0].y());
            else if (m_editKind == EditKind::Gage)
                commitGageDrag(m_editHandles[0].x(), m_editHandles[0].y());
            else if (m_editKind == EditKind::Link)
                commitLinkDrag(m_editHandles);
            else if (m_editKind == EditKind::Subcatch)
                commitSubcatchDrag(m_editSubcatchVerts);
        }
        return;
    }

    // ── Normal rubber-band / click-select ─────────────────────────────────
    if (m_dragging) {
        QRect rect = QRect(m_startPixel, event->pos()).normalized();
        selectInRect(rect, event->modifiers());
    } else {
        selectAtPoint(event->pos(), event->modifiers());
    }

    m_dragging = false;

    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                             QStringLiteral("select-tool-commit"));
}

void OpenSWMMVisMapToolSelect::keyPressEvent(QKeyEvent *event)
{
    if (m_textGesture) {
        if (event->key() == Qt::Key_Escape)
            m_textEditor->deactivate();
        // Consume the remaining gesture after cancellation, including release.
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape && m_editKind != EditKind::None) {
        // Cancel any in-flight drag, then exit edit mode.
        if (m_editDragging && m_editLayer && m_editSoaIdx >= 0) {
            if (m_editKind == EditKind::Node)
                m_editLayer->previewNodeMove(m_editSoaIdx, m_editNodeOrigX, m_editNodeOrigY);
            else if (m_editKind == EditKind::Gage)
                m_editLayer->previewGageMove(m_editSoaIdx, m_editNodeOrigX, m_editNodeOrigY);
        }
        m_editDragging = false;
        m_editDragHandle = -1;
        clearEditMode();
        event->accept();
        return;
    }

    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        // In edit mode with vertex handles selected → delete those vertices.
        if (m_editKind != EditKind::None && !m_editSelectedHandles.isEmpty()) {
            deleteSelectedEditHandles();
            event->accept();
            return;
        }
        deleteSelectedObjects();
        return;
    }

    if (event->key() == Qt::Key_Escape && m_canvas) {
        for (OpenSWMMVisLayer *l : m_canvas->layers()) {
            if (auto *vl = qobject_cast<GISVectorLayer *>(l)) {
                QSet<long long> empty;
                vl->setSelectedFeatureIds(empty);
                emit selectionChanged(vl);
            }
        }
        m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                             QStringLiteral("select-tool-clear"));
    }
}

void OpenSWMMVisMapToolSelect::deleteSelectedObjects()
{
    if (!m_canvas)
        return;

    SWMMModelLayer *sl = nullptr;
    for (OpenSWMMVisLayer *l : m_canvas->layers()) {
        if ((sl = qobject_cast<SWMMModelLayer *>(l)))
            break;
    }
    if (!sl)
        return;

    const QVector<SWMMModelLayer::SelectedElement> selected = sl->selectedElements();
    if (selected.isEmpty())
        return;

    // Perf-plan Phase 0: split the delete pipeline — cascade/classify
    // (impact analysis per node), then command build + execution (the
    // undo-stack push runs every engine delete synchronously).
    QElapsedTimer deleteTimer;
    deleteTimer.start();

    // Classify each selected object from its TYPED kind bits — SWMM names
    // are per-type namespaces, so classifying by name (findObjectLocation,
    // a single-keyed hash) could delete a same-named object of the wrong
    // kind. Each kind bit is validated against the engine/SoA so stale or
    // legacy all-kind entries never enqueue phantom deletes.
    struct ObjInfo {
        QString name;
        DeleteObjectCommand::TargetKind kind;
    };
    QList<ObjInfo> toDelete;
    QSet<QString> nodeNames; // names of selected (existing) nodes
    QSet<QString> skipLinks; // link names that will cascade-delete

    SWMM_Engine eng = sl->engine();

    // First pass: identify nodes and their cascade links.
    for (const auto &e : selected) {
        if (!(e.kinds & SWMMModelLayer::kKindNode))
            continue;
        const int ni = sl->nodeIndex(e.name);
        if (ni < 0)
            continue;
        nodeNames.insert(e.name);
        // Find cascade links. This loop is nested inside the per-node loop,
        // so the old full scan was O(K*L) with two engine getters per link:
        // deleting 1000 selected nodes from an all-pipes model meant ~562
        // MILLION engine calls before a single object was removed. The
        // engine already knows the answer — ask it once per node.
        // Nothing is deleted yet, so every reported index is still live.
        SWMM_ImpactReport report{};
        if (swmm_node_analyze_impact(eng, ni, &report) == 0) {
            for (int i = 0; i < report.n_entries; ++i) {
                const SWMM_ImpactEntry &en = report.entries[i];
                if (en.obj_type != SWMM_REF_LINK || !en.cascaded)
                    continue;
                if (const char *lid = swmm_link_id(eng, en.obj_idx))
                    skipLinks.insert(QString::fromUtf8(lid));
            }
        }
        swmm_impact_report_free(&report);
    }

    // Second pass: build the delete list, excluding cascade-handled links.
    for (const auto &e : selected) {
        const QByteArray id = e.name.toUtf8();
        if ((e.kinds & SWMMModelLayer::kKindNode) && nodeNames.contains(e.name))
            toDelete.append({e.name, DeleteObjectCommand::DeleteNode});
        if ((e.kinds & SWMMModelLayer::kKindLink) && !skipLinks.contains(e.name) &&
            sl->linkIndex(e.name) >= 0)
            toDelete.append({e.name, DeleteObjectCommand::DeleteLink});
        if ((e.kinds & SWMMModelLayer::kKindGage) && eng &&
            swmm_gage_index(eng, id.constData()) >= 0)
            toDelete.append({e.name, DeleteObjectCommand::DeleteGage});
        if ((e.kinds & SWMMModelLayer::kKindCatch) && eng &&
            swmm_subcatch_index(eng, id.constData()) >= 0)
            toDelete.append({e.name, DeleteObjectCommand::DeleteSubcatch});
    }

    if (toDelete.isEmpty())
        return;

    // Virtual junction: the default delete RE-FUSES the two conduits back
    // into one (the node only exists as a split); cascade delete of node +
    // both conduits remains available as the explicit alternative.
    if (toDelete.size() == 1 && toDelete.first().kind == DeleteObjectCommand::DeleteNode) {
        const int ni = sl->nodeIndex(toDelete.first().name);
        if (ni >= 0 && sl->nodeIsVirtual(ni)) {
            // An inlet junction is also virtual; it gets the same three
            // buttons, a matching title, and one extra sentence naming the
            // inlet that goes away with it.
            const bool isInlet = sl->nodeIsInlet(ni);
            auto *widget = m_canvas ? m_canvas->surfaceWidget() : nullptr;
            QMessageBox box(widget);
            box.setWindowTitle(isInlet ? QObject::tr("Delete Inlet Junction")
                                       : QObject::tr("Delete Virtual Junction"));
            box.setText(
                isInlet ? QObject::tr("\"%1\" is an inlet junction.").arg(toDelete.first().name)
                        : QObject::tr("\"%1\" is a virtual junction.").arg(toDelete.first().name));
            QString info =
                QObject::tr("Re-fuse merges its two conduits back into one (the upstream "
                            "conduit's name survives). Delete removes the node and both "
                            "conduits.");
            if (isInlet) {
                // Both choices drop the usage row, so name what is lost.
                SWMM_InletUsage u{};
                if (sl->inletUsageFor(SWMM_INLET_HOST_NODE, ni, &u)) {
                    QString design, capture;
                    if (const char *d = swmm_inlet_id(eng, u.design_idx))
                        design = QString::fromUtf8(d);
                    if (const char *c = swmm_node_id(eng, u.capture_node_idx))
                        capture = QString::fromUtf8(c);
                    info += QLatin1Char(' ') +
                            QObject::tr("Inlet %1 → %2 will be removed.").arg(design, capture);
                }
            }
            // A fed virtual junction loses its sources either way (engine
            // node-delete cascade) — say so before the choice is made.
            const QString sources = OpenSWMMVis::VirtualJunction::lateralSourceSummary(eng, ni);
            if (!sources.isEmpty())
                info += QLatin1Char(' ') + sources;
            const QString gw = groundwaterSourcesNote(eng, {ni});
            if (!gw.isEmpty())
                info += QLatin1Char(' ') + gw;
            box.setInformativeText(info);
            auto *fuseBtn = box.addButton(QObject::tr("Re-fuse Conduits"), QMessageBox::AcceptRole);
            auto *delBtn =
                box.addButton(QObject::tr("Delete Node && Conduits"), QMessageBox::DestructiveRole);
            box.addButton(QMessageBox::Cancel);
            box.setDefaultButton(fuseBtn);
            box.exec();

            if (box.clickedButton() == fuseBtn) {
                sl->setSelectedElementNames({});
                emit selectionChanged(sl);
                // The inlet variant snapshots the usage row too, so undo
                // brings the inlet back with the node.
                QUndoCommand *cmd = nullptr;
                if (isInlet) {
                    auto *ic = new FuseInletJunctionCommand(sl, toDelete.first().name, m_canvas);
                    if (!ic->valid()) {
                        delete ic;
                        return;
                    }
                    cmd = ic;
                } else {
                    auto *vc = new FuseVirtualJunctionCommand(sl, toDelete.first().name, m_canvas);
                    if (!vc->valid()) {
                        delete vc;
                        return;
                    }
                    cmd = vc;
                }
                if (m_canvas->undoStack())
                    m_canvas->undoStack()->push(cmd);
                else
                    delete cmd;
                return;
            }
            if (box.clickedButton() != delBtn)
                return; // canceled
            // Explicit cascade delete chosen — skip the generic confirm.
            sl->setSelectedElementNames({});
            emit selectionChanged(sl);
            auto *macro = new BulkEditCommand(sl, QObject::tr("Delete Objects"));
            new DeleteObjectCommand(sl, toDelete.first().name, DeleteObjectCommand::DeleteNode,
                                    m_canvas, macro);
            if (m_canvas->undoStack())
                m_canvas->undoStack()->push(macro);
            else
                delete macro;
            return;
        }
    }

    // Deleting one conduit of a virtual-junction pair breaks the pair rule.
    // Offer re-fusing instead, or demote the node to a regular junction and
    // proceed with the deletion.
    if (toDelete.size() == 1 && toDelete.first().kind == DeleteObjectCommand::DeleteLink && eng) {
        const int li = sl->linkIndex(toDelete.first().name);
        int vjNode = -1;
        if (li >= 0) {
            int n1 = -1, n2 = -1;
            swmm_link_get_from_node(eng, li, &n1);
            swmm_link_get_to_node(eng, li, &n2);
            if (n1 >= 0 && sl->nodeIsVirtual(n1))
                vjNode = n1;
            if (n2 >= 0 && sl->nodeIsVirtual(n2))
                vjNode = n2;
        }
        if (vjNode >= 0) {
            const bool vjIsInlet = sl->nodeIsInlet(vjNode);
            const QString vjName = QString::fromUtf8(swmm_node_id(eng, vjNode));
            auto *widget = m_canvas ? m_canvas->surfaceWidget() : nullptr;
            QMessageBox box(widget);
            box.setWindowTitle(vjIsInlet ? QObject::tr("Conduit Belongs to an Inlet Junction")
                                         : QObject::tr("Conduit Belongs to a Virtual Junction"));
            box.setText(vjIsInlet ? QObject::tr("\"%1\" is one of the two conduits of "
                                                "inlet junction \"%2\".")
                                        .arg(toDelete.first().name, vjName)
                                  : QObject::tr("\"%1\" is one of the two conduits of "
                                                "virtual junction \"%2\".")
                                        .arg(toDelete.first().name, vjName));
            QString info =
                QObject::tr("Re-fuse merges the pair back into one conduit. Delete removes "
                            "this conduit and demotes \"%1\" to a regular junction.")
                    .arg(vjName);
            if (vjIsInlet) {
                SWMM_InletUsage u{};
                if (sl->inletUsageFor(SWMM_INLET_HOST_NODE, vjNode, &u)) {
                    QString design, capture;
                    if (const char *d = swmm_inlet_id(eng, u.design_idx))
                        design = QString::fromUtf8(d);
                    if (const char *c = swmm_node_id(eng, u.capture_node_idx))
                        capture = QString::fromUtf8(c);
                    info += QLatin1Char(' ') +
                            QObject::tr("Inlet %1 → %2 will be removed.").arg(design, capture);
                }
            }
            // Re-fusing drops the node's sources (engine node-delete
            // cascade); demoting keeps them on the regular junction.
            const QString sources = OpenSWMMVis::VirtualJunction::lateralSourceSummary(eng, vjNode);
            if (!sources.isEmpty())
                info += QLatin1Char(' ') + sources;
            const QString gw = groundwaterSourcesNote(eng, {vjNode});
            if (!gw.isEmpty())
                info += QLatin1Char(' ') + gw;
            box.setInformativeText(info);
            auto *fuseBtn = box.addButton(QObject::tr("Re-fuse Conduits"), QMessageBox::AcceptRole);
            auto *delBtn =
                box.addButton(QObject::tr("Delete Conduit"), QMessageBox::DestructiveRole);
            box.addButton(QMessageBox::Cancel);
            box.setDefaultButton(fuseBtn);
            box.exec();

            if (box.clickedButton() == fuseBtn) {
                sl->setSelectedElementNames({});
                emit selectionChanged(sl);
                QUndoCommand *cmd = nullptr;
                if (vjIsInlet) {
                    auto *ic = new FuseInletJunctionCommand(sl, vjName, m_canvas);
                    if (!ic->valid()) {
                        delete ic;
                        return;
                    }
                    cmd = ic;
                } else {
                    auto *vc = new FuseVirtualJunctionCommand(sl, vjName, m_canvas);
                    if (!vc->valid()) {
                        delete vc;
                        return;
                    }
                    cmd = vc;
                }
                if (m_canvas->undoStack())
                    m_canvas->undoStack()->push(cmd);
                else
                    delete cmd;
                return;
            }
            if (box.clickedButton() != delBtn)
                return; // canceled
            // Demote the node so the model stays valid, then fall through to
            // the standard confirm + delete path. The inlet role has to go
            // first: swmm_node_set_virtual(0) on an inlet junction would
            // leave a usage row pointing at a plain junction.
            if (vjIsInlet)
                sl->applySetInlet(vjName, false);
            sl->applySetVirtual(vjName, false);
        }
    }

    // Confirm.
    const qint64 classifyMs = deleteTimer.elapsed();

    const int n = toDelete.size();
    QString msg = (n == 1) ? QObject::tr("Delete \"%1\"? This cannot be undone by simple Ctrl+Z "
                                         "if other edits follow.")
                                 .arg(toDelete.first().name)
                           : QObject::tr("Delete %1 selected objects?").arg(n);
    // G5 — a node that receives groundwater: the engine nulls the
    // subcatchments' gw_node on delete, so say so up front.
    {
        QList<int> nodeIdxs;
        for (const ObjInfo &obj : toDelete)
            if (obj.kind == DeleteObjectCommand::DeleteNode)
                nodeIdxs.append(sl->nodeIndex(obj.name));
        const QString gw = groundwaterSourcesNote(eng, nodeIdxs);
        if (!gw.isEmpty())
            msg += QLatin1Char(' ') + gw;
    }

    auto *widget = m_canvas ? m_canvas->surfaceWidget() : nullptr;
    const auto btn = QMessageBox::question(widget, QObject::tr("Confirm Delete"), msg,
                                           QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (btn != QMessageBox::Yes)
        return;

    // Clear selection before deletion so stale names don't linger.
    sl->setSelectedElementNames({});
    emit selectionChanged(sl);

    // Group all deletes under one parent so Ctrl+Z undoes them together, and
    // so the whole batch shares a single cache rebuild in both directions.
    // BatchDeleteCommand (perf-plan Phase A2) snapshots every target first,
    // then deletes through ONE swmm_*_delete_many engine call per kind.
    // (The confirm dialog above sat between the two timing sections, so the
    // user's think time never pollutes the numbers.)
    QElapsedTimer execTimer;
    execTimer.start();
    QList<BatchDeleteCommand::Target> targets;
    targets.reserve(toDelete.size());
    for (const ObjInfo &obj : toDelete)
        targets.append({obj.name, obj.kind});
    auto *macro = new BatchDeleteCommand(sl, targets, m_canvas, QObject::tr("Delete Objects"));
    const qint64 snapshotMs = execTimer.elapsed();

    if (m_canvas->undoStack())
        m_canvas->undoStack()->push(macro);
    else
        delete macro;
    qCInfo(lcBulkDelTool) << "deleteSelectedObjects:" << n << "object(s) —"
                          << "classify" << classifyMs << "ms, snapshots" << snapshotMs
                          << "ms, execute+close" << (execTimer.elapsed() - snapshotMs) << "ms";
}

void OpenSWMMVisMapToolSelect::paint(QPainter *painter, const MapExtent &,
                                     const SpatialReferenceSystem *)
{
    // ── Rubber-band ───────────────────────────────────────────────────────
    if (m_dragging) {
        QRect rect = QRect(m_startPixel, m_currentPixel).normalized();
        painter->save();
        painter->setPen(QPen(m_rubberColor.darker(130), 1));
        painter->setBrush(m_rubberColor);
        painter->drawRect(rect);
        painter->restore();
    }

    // ── Edit rubber-band (vertex selection) ───────────────────────────────
    if (m_editRubberbanding) {
        QRect rect = QRect(m_editRubberStart, m_editRubberCurrent).normalized();
        painter->save();
        painter->setPen(QPen(QColor(255, 140, 0, 200), 1, Qt::DashLine));
        painter->setBrush(QColor(255, 140, 0, 35));
        painter->drawRect(rect);
        painter->restore();
    }

    // ── Edit mode handles ─────────────────────────────────────────────────
    if (m_editKind == EditKind::None || !m_editLayer || m_editSoaIdx < 0)
        return;

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);

    if (m_editKind == EditKind::Link) {
        // Highlight the full link polyline.
        const QVector<QPointF> full = m_editLayer->cachedLinkPolyline(m_editSoaIdx);
        if (full.size() >= 2) {
            QPainterPath path;
            int px = 0, py = 0;
            toPixelCoords(full[0].x(), full[0].y(), px, py);
            path.moveTo(px, py);
            for (int i = 1; i < full.size(); ++i) {
                toPixelCoords(full[i].x(), full[i].y(), px, py);
                path.lineTo(px, py);
            }
            QPen hi(QColor(0, 120, 255, 200), 2.5);
            hi.setCosmetic(true);
            painter->setPen(hi);
            painter->setBrush(Qt::NoBrush);
            painter->drawPath(path);
        }

        // Interior vertex handles — squares; filled blue when selected.
        for (int i = 0; i < m_editHandles.size(); ++i) {
            const bool sel = m_editSelectedHandles.contains(i);
            painter->setBrush(sel ? QColor(0, 80, 200) : QColor(Qt::white));
            painter->setPen(QPen(QColor(0, 80, 200), 1.5));
            int px = 0, py = 0;
            toPixelCoords(m_editHandles[i].x(), m_editHandles[i].y(), px, py);
            painter->drawRect(px - kEditHandlePx, py - kEditHandlePx, kEditHandlePx * 2,
                              kEditHandlePx * 2);
        }
    } else if ((m_editKind == EditKind::Node || m_editKind == EditKind::Gage) &&
               !m_editHandles.isEmpty()) {
        // Node / rain-gage handle — circle with crosshair.
        int px = 0, py = 0;
        toPixelCoords(m_editHandles[0].x(), m_editHandles[0].y(), px, py);

        const int r = kEditHandlePx + 3;
        painter->setBrush(QColor(255, 255, 255, 220));
        painter->setPen(QPen(QColor(0, 80, 200), 2.0));
        painter->drawEllipse(px - r, py - r, r * 2, r * 2);

        painter->setPen(QPen(QColor(0, 80, 200), 1.5));
        painter->drawLine(px - r + 3, py, px + r - 3, py);
        painter->drawLine(px, py - r + 3, px, py + r - 3);
    } else if (m_editKind == EditKind::Subcatch && m_editHandles.size() >= 1) {
        // Draw polygon outline.
        if (m_editSubcatchVerts.size() >= 2) {
            QPainterPath poly;
            int px = 0, py = 0;
            toPixelCoords(m_editSubcatchVerts[0].x(), m_editSubcatchVerts[0].y(), px, py);
            poly.moveTo(px, py);
            for (int i = 1; i < m_editSubcatchVerts.size(); ++i) {
                toPixelCoords(m_editSubcatchVerts[i].x(), m_editSubcatchVerts[i].y(), px, py);
                poly.lineTo(px, py);
            }
            poly.closeSubpath();
            QPen hi(QColor(0, 120, 255, 200), 2.0);
            hi.setCosmetic(true);
            painter->setPen(hi);
            painter->setBrush(QColor(0, 120, 255, 25));
            painter->drawPath(poly);
        }

        // Vertex handles — circles (indices 1..N); filled blue when selected.
        for (int i = 1; i < m_editHandles.size(); ++i) {
            const bool sel = m_editSelectedHandles.contains(i);
            painter->setBrush(sel ? QColor(0, 80, 200) : QColor(Qt::white));
            painter->setPen(QPen(QColor(0, 80, 200), 1.5));
            int px = 0, py = 0;
            toPixelCoords(m_editHandles[i].x(), m_editHandles[i].y(), px, py);
            painter->drawEllipse(px - kEditHandlePx, py - kEditHandlePx, kEditHandlePx * 2,
                                 kEditHandlePx * 2);
        }

        // Centroid handle — filled square (index 0, move-all).
        {
            int px = 0, py = 0;
            toPixelCoords(m_editHandles[0].x(), m_editHandles[0].y(), px, py);
            const int hs = kEditHandlePx + 2;
            painter->setBrush(QColor(0, 80, 200, 200));
            painter->setPen(QPen(Qt::white, 1.5));
            painter->drawRect(px - hs, py - hs, hs * 2, hs * 2);
        }
    }

    // ── Snap indicator ────────────────────────────────────────────────────
    // Drawn on top of all handles so it's always visible. A green ring +
    // crosshair at the active snap candidate signals to the user that the
    // handle will lock to this point on release.
    if (m_snapping && m_editDragging) {
        int px = 0, py = 0;
        toPixelCoords(m_snapPt.x(), m_snapPt.y(), px, py);
        constexpr int sr = 10; // snap ring radius (px)
        painter->setPen(QPen(QColor(0, 210, 60), 2.0));
        painter->setBrush(QColor(0, 210, 60, 50));
        painter->drawEllipse(px - sr, py - sr, sr * 2, sr * 2);
        painter->setPen(QPen(QColor(0, 210, 60), 1.5));
        painter->drawLine(px - sr + 3, py, px + sr - 3, py);
        painter->drawLine(px, py - sr + 3, px, py + sr - 3);
    }

    painter->restore();
}

// ---------------------------------------------------------------------------
// Private helpers
// ---------------------------------------------------------------------------

void OpenSWMMVisMapToolSelect::selectAtPoint(const QPoint &pixel, Qt::KeyboardModifiers mods)
{
    if (!m_canvas)
        return;

    double mapX, mapY;
    toMapCoords(pixel.x(), pixel.y(), mapX, mapY);

    // Shift adds, Control subtracts, otherwise the click replaces the selection.
    const auto apply = [&](SWMMModelLayer *sl, const QString &name, quint8 kind) {
        QVector<SWMMModelLayer::SelectedElement> sel = sl->selectedElements();
        if (mods & Qt::ShiftModifier) {
            bool merged = false;
            for (auto &e : sel)
                if (e.name == name) {
                    e.kinds |= kind;
                    merged = true;
                    break;
                }
            if (!merged)
                sel.append({name, kind});
        } else if (mods & Qt::ControlModifier) {
            for (int i = sel.size() - 1; i >= 0; --i) {
                if (sel[i].name != name)
                    continue;
                sel[i].kinds &= ~kind;
                if (sel[i].kinds == 0)
                    sel.remove(i);
            }
        } else {
            sel = {{name, kind}};
        }
        sl->setSelectedElements(sel);
        emit selectionChanged(sl);
    };

    // 3D globe viewer P4.8 (R29): a surface that knows what it drew under the pixel names the
    // object. The map-distance search below lets a node within the tolerance take a click on the
    // pipe beside it, which is right for the 2D map's flat glyphs and wrong for a buried pipe.
    if (const std::optional<MapSurfacePick> picked = m_canvas->pickFeatureAt(pixel)) {
        auto *sl = qobject_cast<SWMMModelLayer *>(picked->layer);
        // The results layer that colors the network (the topmost visible one of the model), as a
        // results-layer hit reports it below. Owner 2026-12-10 (R2): it selects for the hidden
        // model too, as the map search below does for the results alone.
        SWMMResultsLayer *output = sl ? topmostVisibleResultsLayer(m_canvas, sl) : nullptr;
        if (sl && (sl->isVisible() || output) && !picked->name.isEmpty()) {
            if (output)
                emit resultsLayerPicked(output);
            apply(sl, picked->name, kindBitForElementType(picked->elementType));
            return;
        }
        // Owner 2026-12-08: a mesh cell is not this tool's (the mesh has its own selection
        // tools); the search below decides, as on the 2D map.
    }

    // Effective pixel tolerance = user preference floored at the
    // largest rendered marker's half-bound, plus a small 4 px halo.
    // This guarantees any click inside a visible glyph picks the
    // object regardless of the pixelTol setting — matching the user's
    // expectation "tolerance at least the size of the render bounds".
    // The floor is recomputed per invocation because symbology can
    // change at runtime (Preferences / Properties dialog).
    double markerFloorPx = 0.0;
    for (OpenSWMMVisLayer *l : m_canvas->layers()) {
        if (auto *sl = qobject_cast<SWMMModelLayer *>(l)) {
            if (l->isVisible())
                markerFloorPx = std::max(markerFloorPx, sl->maxMarkerHalfBoundPx());
        }
    }
    const double effectivePx = std::max(double(m_pixelTol), markerFloorPx + 4.0);

    double mapX2, mapY2;
    toMapCoords(pixel.x() + effectivePx, pixel.y() + effectivePx, mapX2, mapY2);
    const double tolX = std::abs(mapX2 - mapX);
    const double tolY = std::abs(mapY2 - mapY);
    const double tol = std::max(tolX, tolY);

    const auto outputHit = openswmmvis::pickNetworkForPlot(m_canvas, mapX, mapY, tol);
    auto layers = m_canvas->layers();
    // Canvas order is bottom-to-top. Click the visible topmost layer first,
    // so a containing boundary beneath a point cannot steal the point pick.
    std::reverse(layers.begin(), layers.end());
    if (outputHit.results)
        layers.prepend(outputHit.results);
    for (OpenSWMMVisLayer *l : layers) {
        if (!l->isVisible())
            continue;

        auto *output = qobject_cast<SWMMResultsLayer *>(l);
        auto *sl = output ? output->modelLayer() : qobject_cast<SWMMModelLayer *>(l);
        if (sl) {
            if (output && output != outputHit.results)
                continue;
            // SWMM network click-pick. identifyAt returns the nearest
            // node / link / subcatchment / gage within the tolerance.
            // Note the lower-case keys "elementName" / "elementType"
            // — identifyByName uses capitalized "Name" / "Type"; the
            // two methods are historically inconsistent, and selection
            // has to key on the layer's SoA name exactly.
            const QVariantMap hit =
                output ? QVariantMap{} : sl->identifyAt(mapX, mapY, nullptr, tol);
            const QString name = output ? outputHit.object.name
                                        : hit.value(QStringLiteral("elementName")).toString();
            if (name.isEmpty())
                continue;
            // Typed pick: the hit knows WHICH kind was clicked, and SWMM
            // names are per-type namespaces (a gage and a subcatchment may
            // share a name) — carrying the kind keeps a subcatchment click
            // from also selecting its same-named gage.
            const quint8 kind =
                output ? kindBitForObjectType(outputHit.ref().objectType)
                       : kindBitForElementType(hit.value(QStringLiteral("elementType")).toString());
            if (output)
                emit resultsLayerPicked(output);

            apply(sl, name, kind);
            return; // one click selects one object across all layers
        }

        if (auto *vl = qobject_cast<GISVectorLayer *>(l)) {
            // Identify nearest feature
            QList<QVariantMap> features = vl->identifyAt(mapX, mapY, m_canvas->canvasSRS(), tol);
            if (features.isEmpty())
                continue;

            long long fid = features.first().value(QStringLiteral("fid"), -1LL).toLongLong();
            QSet<long long> ids = vl->selectedFeatureIds();

            if (mods & Qt::ShiftModifier)
                ids.insert(fid);
            else if (mods & Qt::ControlModifier)
                ids.remove(fid);
            else {
                ids.clear();
                ids.insert(fid);
            }

            vl->setSelectedFeatureIds(ids);
            emit selectionChanged(vl);
            return; // one click selects one object across all layers
        }
    }

    // Clicked on empty space with no modifier → clear selections across
    // all SWMM and GIS layers so the Attribute Panel / Table empty out.
    // Ignore when Shift/Ctrl is held so partial selections don't vanish
    // on a miss.
    if (!(mods & (Qt::ShiftModifier | Qt::ControlModifier))) {
        for (OpenSWMMVisLayer *l : m_canvas->layers()) {
            if (auto *sl = qobject_cast<SWMMModelLayer *>(l)) {
                if (!sl->selectedElementNames().isEmpty()) {
                    sl->clearSelection();
                    emit selectionChanged(sl);
                }
            } else if (auto *vl = qobject_cast<GISVectorLayer *>(l)) {
                if (!vl->selectedFeatureIds().isEmpty()) {
                    vl->clearSelection();
                    emit selectionChanged(vl);
                }
            }
        }
    }
}

void OpenSWMMVisMapToolSelect::selectInRect(const QRect &pixelRect, Qt::KeyboardModifiers mods)
{
    if (!m_canvas)
        return;

    // Small-rubber-band → treat as a point click at the rect center.
    // Without this, a tiny drag (jitter that crossed the threshold
    // but stayed < ~2× threshold) would hand the selection off to
    // the rect-select path, which selects EVERY feature in the rect
    // — nodes + their incident links together. Users expect
    // small-drag-near-a-node to behave like a click on the node.
    const int smallRectLimit = 2 * m_dragThreshPx;
    if (pixelRect.width() <= smallRectLimit && pixelRect.height() <= smallRectLimit) {
        selectAtPoint(pixelRect.center(), mods);
        return;
    }

    double x1, y1, x2, y2;
    toMapCoords(pixelRect.left(), pixelRect.top(), x1, y1);
    toMapCoords(pixelRect.right(), pixelRect.bottom(), x2, y2);

    const double minX = std::min(x1, x2), maxX = std::max(x1, x2);
    const double minY = std::min(y1, y2), maxY = std::max(y1, y2);
    MapExtent selection(minX, minY, maxX, maxY);

    for (OpenSWMMVisLayer *l : m_canvas->layers()) {
        if (!l->isVisible())
            continue;

        if (auto *sl = qobject_cast<SWMMModelLayer *>(l)) {
            // SWMM rubber-band select. All four kinds use accelerated
            // layer-side rect queries so a big-model rubber-band stays
            // interactive:
            //   - Nodes / Gages: nanoflann KD-tree → O(log N + k).
            //   - Links / Subcatchments: cached per-feature bboxes →
            //     O(N) with constant work per item.
            //   The layer methods also apply the inverse CRS transform
            //   internally so canvas-CRS click coords match against
            //   layer-CRS feature positions correctly.
            // The queries are per-kind, and the selection stays typed —
            // SWMM names are per-type namespaces, so a rect over a
            // subcatchment must not also select its same-named gage
            // unless the gage point itself is inside the rect.
            QElapsedTimer t;
            t.start();
            const auto nh = sl->nodesInRect(minX, minY, maxX, maxY);
            const qint64 t_n = t.elapsed();
            const auto gh = sl->gagesInRect(minX, minY, maxX, maxY);
            const qint64 t_g = t.elapsed() - t_n;
            const auto lh = sl->linksInRect(minX, minY, maxX, maxY);
            const qint64 t_l = t.elapsed() - t_n - t_g;
            const auto sh = sl->subcatchmentsInRect(minX, minY, maxX, maxY);
            const qint64 t_s = t.elapsed() - t_n - t_g - t_l;
            qDebug().noquote() << "[selectInRect] nodes=" << nh.size() << "(" << t_n << "ms)"
                               << " gages=" << gh.size() << "(" << t_g << "ms)"
                               << " links=" << lh.size() << "(" << t_l << "ms)"
                               << " subc=" << sh.size() << "(" << t_s << "ms)";
            applyRectHits(sl, nh, gh, lh, sh, mods);
            emit selectionChanged(sl);
            continue;
        }

        if (auto *output = qobject_cast<SWMMResultsLayer *>(l)) {
            // Owner 2026-12-10 (R1): with its model layer hidden, the results layer that draws
            // the network selects for it, the objects its shown rows draw (the selection stays
            // the model's, as a click's does); the model's topmost shown results layer answers
            // for the model, once.
            SWMMModelLayer *sl = output->modelLayer();
            if (!sl || sl->isVisible() || topmostVisibleResultsLayer(m_canvas, sl) != output)
                continue;
            const SWMMResultsLayer::RectHits hits = output->elementsInRect(minX, minY, maxX, maxY);
            applyRectHits(sl, hits.nodes, {}, hits.links, hits.subcatchments, mods);
            emit selectionChanged(sl);
            if (!hits.nodes.isEmpty() || !hits.links.isEmpty() || !hits.subcatchments.isEmpty())
                emit resultsLayerPicked(output);
            continue;
        }

        if (auto *vl = qobject_cast<GISVectorLayer *>(l)) {
            // Precise geometry hit-test in the layer (bbox prefilter via
            // OGR spatial filter, then OGRGeometry::Intersects), with the
            // SWMM modifier semantics: Shift = union, Ctrl = subtract,
            // plain = replace.
            const QSet<long long> hit = vl->featureIdsInRect(selection);
            QSet<long long> ids;
            if (mods & Qt::ControlModifier)
                ids = vl->selectedFeatureIds() - hit;
            else if (mods & Qt::ShiftModifier)
                ids = vl->selectedFeatureIds() + hit;
            else
                ids = hit;
            if (ids != vl->selectedFeatureIds()) {
                vl->setSelectedFeatureIds(ids);
                emit selectionChanged(vl);
            }
        }
    }
}

void OpenSWMMVisMapToolSelect::showContextMenu(const QPoint &pixel)
{
    if (!m_canvas)
        return;

    double mapX, mapY;
    toMapCoords(pixel.x(), pixel.y(), mapX, mapY);
    double mapX2, mapY2;
    toMapCoords(pixel.x() + m_pixelTol, pixel.y() + m_pixelTol, mapX2, mapY2);
    const double tol = std::max(std::abs(mapX2 - mapX), std::abs(mapY2 - mapY));

    auto plotHit = openswmmvis::pickNetworkForPlot(m_canvas, mapX, mapY, tol);
    // 3D globe viewer (owner 2026-12-09), as selectAtPoint's R29: a surface that knows what it
    // drew under the pixel names the object (the map search beside a buried pipe names the node
    // within the tolerance), with the results layer that colors its model.
    if (const std::optional<MapSurfacePick> picked = m_canvas->pickFeatureAt(pixel)) {
        auto *drawnModel = qobject_cast<SWMMModelLayer *>(picked->layer);
        if (drawnModel && !picked->name.isEmpty()) {
            openswmmvis::NetworkPlotPick drawn;
            drawn.object.valid = true;
            drawn.object.name = picked->name;
            drawn.object.cat =
                picked->elementType == QLatin1String("Link") ? SWMMModelLayer::CatConduits
                : picked->elementType == QLatin1String("Subcatchment")
                    ? SWMMModelLayer::CatSubcatchments
                : picked->elementType == QLatin1String("RainGage") ? SWMMModelLayer::CatRainGages
                                                                   : SWMMModelLayer::CatJunctions;
            drawn.model = drawnModel;
            const auto layers = m_canvas->layers();
            for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
                auto *output = qobject_cast<SWMMResultsLayer *>(*it);
                if (output && output->isVisible() && output->modelLayer() == drawnModel) {
                    drawn.results = output;
                    break;
                }
            }
            plotHit = drawn;
        }
    }
    const SWMMObjectRef ref = plotHit.ref();
    SWMMModelLayer *hitLayer = plotHit.model;
    auto *widget = m_canvas ? m_canvas->surfaceWidget() : nullptr;
    const QPoint globalPt = widget ? widget->mapToGlobal(pixel) : pixel;

    const auto observations = timeSeriesHitsAt(m_canvas, mapX, mapY, tol);
    if (!observations.isEmpty()) {
        const QPointer<OpenSWMMVisMapToolSelect> owner(this);
        const MapSurfacePointer canvasGuard(m_canvas);
        const QPointer<SWMMModelLayer> modelGuard(plotHit.model);
        const QPointer<SWMMResultsLayer> resultsGuard(plotHit.results);
        QMenu chooser;
        connect(this, &QObject::destroyed, &chooser, &QWidget::close);
        connect(m_canvas->surfaceWidget(), &QObject::destroyed, &chooser, &QWidget::close);
        connect(m_canvas->notifier(), &MapSurfaceNotifier::layerRemoved, &chooser, &QWidget::close);
        QHash<QAction *, QPair<QPointer<TimeSeriesLayer>, QString>> targets;
        for (const auto &candidate : observations) {
            if (!candidate.layer) continue;
            auto *group = chooser.addMenu(QObject::tr("Plot time series — %1").arg(candidate.layer->name()));
            for (const auto &id : candidate.seriesIds) {
                auto *action = group->addAction(candidate.layer->seriesCaption(id));
                targets.insert(action, {candidate.layer, id});
            }
        }
        QAction *modelActions = ref.isValid() ? chooser.addAction(QObject::tr("Model / result actions…")) : nullptr;
        auto *chosen = chooser.exec(globalPt);
        if (!owner || !canvasGuard)
            return;
        if (targets.contains(chosen)) {
            const auto target = targets.value(chosen);
            if (target.first) emit target.first->plotRequested({target.second});
            return;
        }
        if (!modelActions || chosen != modelActions || !modelGuard ||
            (plotHit.results && !resultsGuard)) return;
    }

    if (ref.objectType == SWMMObjectRef::Unknown || ref.name.isEmpty()) {
        QMenu bgMenu(widget);

        // A feature layer in an edit session offers Delete on its current
        // selection — the same action as the Del key and the Features grid,
        // so the three routes cannot drift apart. Only inside a session, and
        // only with something selected, so an ordinary right-click on empty
        // map is unchanged.
        FeatureLayer *editing = nullptr;
        for (OpenSWMMVisLayer *l : m_canvas->layers()) {
            auto *fl = qobject_cast<FeatureLayer *>(l);
            if (fl && fl->isEditing() && !fl->selectedFeatureIds().isEmpty()) {
                editing = fl;
                break;
            }
        }
        QAction *actDeleteFeat = nullptr;
        if (editing) {
            const int n = editing->selectedFeatureIds().size();
            actDeleteFeat =
                bgMenu.addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Delete")),
                                 QObject::tr("Delete %n selected feature(s)", nullptr, n));
            bgMenu.addSeparator();
        }

        // Labels follow the active run's flow units, or the project's units.
        const auto *bgWindow =
            qobject_cast<SWMMVisProjectWindow *>(m_canvas->surfaceWidget()->parent());
        const SWMMResultsLayer *bgRun = bgWindow ? bgWindow->activeResultsLayer() : nullptr;
        QMenu *sysMenu = openswmmvis::ui::AttributePickerMenu::createForSystem(
            openswmmvis::plot::unitSystemFromFlowUnits(
                bgWindow && bgWindow->unitSystem() ? int(bgWindow->unitSystem()->flowUnits()) : 0),
            &bgMenu, bgRun ? bgRun->flowUnits() : -1);
        if (sysMenu) {
            sysMenu->setTitle(QObject::tr("Plot System Variable…"));
            sysMenu->setIcon(openswmmvis::ui::IconFactory::icon(QStringLiteral("Chart")));
            bgMenu.addMenu(sysMenu);
        }
        if (!sysMenu && !actDeleteFeat)
            return; // nothing to show

        QAction *picked = bgMenu.exec(globalPt);
        if (actDeleteFeat && picked == actDeleteFeat) {
            emit deleteFeaturesRequested(editing);
            return;
        }
        const auto attr = openswmmvis::ui::AttributePickerMenu::attributeFrom(picked);
        if (attr != openswmmvis::plot::PlotAttribute::Unknown)
            emit plotSystemRequested(attr);
        return;
    }

    // Right-click does NOT mutate the selection — users want it to act
    // on whatever's under the cursor without disturbing what's already
    // highlighted. Zoom-to-Object / Plot Time Series take the hit
    // ref directly without going through `setSelectedElementNames`.

    QMenu menu(widget);
    QAction *actZoom = menu.addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Extent")),
                                      QObject::tr("Zoom to Object"));

    // Rain gage — its "plot" is the shared Rainfall Visualization dialog,
    // opened focused on this gage (same funnel as the Object Browser's
    // context menu and the property editor's Plot Rainfall button).
    QAction *actRainViz = nullptr;
    if (ref.objectType == SWMMObjectRef::RainGage) {
        actRainViz = menu.addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Chart")),
                                    QObject::tr("Rainfall Visualization…"));
    }

    // Slice AT.2 — submenu of attributes valid for this object kind
    // (Node/Link/Subcatchment).
    //
    // Results-first selection: when more than one SWMM Output (.out)
    // layer is loaded, the entry becomes a two-level submenu
    // "Plot Time Series ▸ <layer> ▸ <variable>" so the user can pick
    // which results to plot against before picking the variable. With
    // 0/1 layers we keep the original flat submenu so single-output
    // workflows aren't slowed down by an extra hop.
    using PlotKind = openswmmvis::plot::ObjectRef::Kind;
    PlotKind plotKind = PlotKind::Unknown;
    switch (ref.objectType) {
    case SWMMObjectRef::Node:
        plotKind = PlotKind::Node;
        break;
    case SWMMObjectRef::Link:
        plotKind = PlotKind::Link;
        break;
    case SWMMObjectRef::Subcatchment:
        plotKind = PlotKind::Subcatch;
        break;
    default:
        break;
    }

    QList<SWMMResultsLayer *> resultsLayers;
    if (m_canvas) {
        for (OpenSWMMVisLayer *l : m_canvas->layers()) {
            if (auto *r = qobject_cast<SWMMResultsLayer *>(l))
                resultsLayers.push_back(r);
        }
    }

    if (plotHit.results)
        resultsLayers = {plotHit.results};

    QMenu *plotSubmenu = nullptr;                      // flat case
    QList<QMenu *> perLayerSubmenus;                   // 2+ case
    QHash<QMenu *, SWMMResultsLayer *> submenuToLayer; // 2+ case
    QMenu *groundwaterMenu = nullptr; // 2+ case: V3 entries on the top menu
    // V3: a node's aquifer exchange comes from the active 2D results' file.
    const auto *projectWindow =
        qobject_cast<SWMMVisProjectWindow *>(m_canvas->surfaceWidget()->parent());
    const SWMM2DResultsLayer *active2D =
        projectWindow && plotKind == PlotKind::Node ? projectWindow->active2DResultsLayer()
                                                    : nullptr;
    // V0: species come from each run's catalog (kind badge, units, 2D-only
    // species marked); R4: node/link loads follow each pollutant.
    const SWMM2DResultsLayer *catalog2D =
        projectWindow ? projectWindow->active2DResultsLayer() : nullptr;
    // Labels follow each run's flow units, or the project's units without one.
    const auto projectUnits = openswmmvis::plot::unitSystemFromFlowUnits(
        projectWindow && projectWindow->unitSystem() ? int(projectWindow->unitSystem()->flowUnits())
                                                     : 0);
    if (plotKind != PlotKind::Unknown) {
        if (resultsLayers.size() <= 1) {
            SWMMResultsLayer *only = resultsLayers.isEmpty() ? nullptr : resultsLayers.first();
            plotSubmenu = openswmmvis::ui::AttributePickerMenu::createForObjectKind(
                plotKind, projectUnits, &menu,
                openswmmvis::ui::AttributePickerMenu::runCatalog(only, only ? catalog2D : nullptr),
                only ? only->flowUnits() : -1);
            openswmmvis::ui::AttributePickerMenu::appendGroundwaterExchange(plotSubmenu, active2D,
                                                                            ref.name);
            if (only)
                openswmmvis::ui::AttributePickerMenu::appendReportSeries(
                    plotSubmenu, openswmmvis::plot::SwmmOutRunLayer(only),
                    openswmmvis::plot::ObjectRef(plotKind, ref.name));
            if (plotSubmenu) {
                plotSubmenu->setTitle(QObject::tr("Plot Time Series…"));
                plotSubmenu->setIcon(openswmmvis::ui::IconFactory::icon(QStringLiteral("Chart")));
                menu.addMenu(plotSubmenu);
            }
        } else {
            QMenu *topPlot =
                menu.addMenu(openswmmvis::ui::IconFactory::icon(QStringLiteral("Chart")),
                             QObject::tr("Plot Time Series"));
            for (SWMMResultsLayer *r : resultsLayers) {
                QMenu *attrMenu = openswmmvis::ui::AttributePickerMenu::createForObjectKind(
                    plotKind, projectUnits, topPlot,
                    openswmmvis::ui::AttributePickerMenu::runCatalog(r, catalog2D), r->flowUnits());
                if (!attrMenu)
                    continue;
                openswmmvis::ui::AttributePickerMenu::appendReportSeries(
                    attrMenu, openswmmvis::plot::SwmmOutRunLayer(r),
                    openswmmvis::plot::ObjectRef(plotKind, ref.name));
                attrMenu->setTitle(r->name());
                topPlot->addMenu(attrMenu);
                perLayerSubmenus.push_back(attrMenu);
                submenuToLayer.insert(attrMenu, r);
            }
            if (active2D) {
                openswmmvis::ui::AttributePickerMenu::appendGroundwaterExchange(topPlot, active2D,
                                                                                ref.name);
                groundwaterMenu = topPlot;
            }
        }
    }

    menu.addSeparator();

    if (hitLayer && hitLayer->engine() &&
        (ref.objectType == SWMMObjectRef::Node || ref.objectType == SWMMObjectRef::Link)) {
        TypeConversionRequest request;
        request.family = ref.objectType;
        request.objects = {ref};
        if (projectWindow && projectWindow->modelLayer() == hitLayer) {
            const auto *selection = projectWindow->selectionManager();
            if (selection && selection->contains(ref))
                request.objects = selection->selection().values();
        }
        auto *convert =
            menu.addMenu(request.objects.size() == 1
                             ? tr("Convert To")
                             : tr("Convert %1 Selected Objects To").arg(request.objects.size()));
        openswmmvis::ui::TypeConversionFlow::addActions(convert, hitLayer, request);
    }

    // Flip Direction — links only. Swaps the upstream and downstream nodes
    // without moving the link; see SWMMModelLayer::applyLinkFlip.
    QAction *actFlip = nullptr;
    if (hitLayer && hitLayer->engine() && ref.objectType == SWMMObjectRef::Link)
        actFlip = menu.addAction(QObject::tr("Flip Direction"));

    if (ref.objectType == SWMMObjectRef::Node || ref.objectType == SWMMObjectRef::Link) {
        auto *traceMenu = menu.addMenu(tr("Flow Balance and Travel Time"));
        for (bool upstream : {false, true})
            for (bool travel : {false, true}) {
                const QString title = travel ? (upstream ? tr("Travel Time Upstream…")
                                                         : tr("Travel Time Downstream…"))
                                             : (upstream ? tr("Flow Balance Upstream…")
                                                         : tr("Flow Balance Downstream…"));
                connect(traceMenu->addAction(title), &QAction::triggered, this,
                        [this, ref, hitLayer, upstream, travel] {
                            auto *pw = qobject_cast<SWMMVisProjectWindow *>(
                                m_canvas->surfaceWidget()->parent());
                            if (!pw)
                                return;
                            QString seed = ref.name;
                            if (ref.objectType == SWMMObjectRef::Link) {
                                // Endpoint IDs straight from the engine; a whole-model
                                // snapshot is not needed to offer two node names.
                                const int link = hitLayer->linkIndex(ref.name);
                                const char *from =
                                    link >= 0 ? swmm_node_id(hitLayer->engine(),
                                                             hitLayer->linkFromNodeIdx(link))
                                              : nullptr;
                                const char *to = link >= 0
                                                     ? swmm_node_id(hitLayer->engine(),
                                                                    hitLayer->linkToNodeIdx(link))
                                                     : nullptr;
                                if (from && to) {
                                    bool ok = false;
                                    seed = QInputDialog::getItem(
                                        m_canvas ? m_canvas->surfaceWidget() : nullptr,
                                        tr("Choose seed endpoint"), ref.name,
                                        {QString::fromUtf8(from), QString::fromUtf8(to)}, 0, false,
                                        &ok);
                                    if (!ok)
                                        return;
                                }
                            }
                            openswmmvis::trace::TraceAnalysisDialog::showFor(pw, upstream, travel,
                                                                             seed);
                        });
            }
    }
    QAction *actDelete = menu.addAction(QObject::tr("Delete…"));

    QAction *picked = menu.exec(globalPt);
    if (!picked)
        return;

    if (actRainViz && picked == actRainViz) {
        emit rainfallVisualizationRequested(ref);
        return;
    }

    // Flip Direction dispatch — undoable (the flip is self-inverse), so no
    // confirmation prompt. Any inline vertex-edit session on this link is
    // dropped because the interior vertices just reversed, which invalidates
    // the handle indices the session holds.
    if (actFlip && picked == actFlip && hitLayer && m_canvas) {
        const int linkIdx = hitLayer->linkIndex(ref.name);
        if (linkIdx >= 0) {
            m_canvas->undoStack()->push(new FlipLinkCommand(hitLayer, linkIdx, m_canvas));
            if (m_editKind != EditKind::None && m_editName == ref.name)
                clearEditMode();
        }
        return;
    }

    // Slice AT.2 — submenu actions: dispatch to plotAttributeRequested.
    // attributeFrom() returns Unknown for the "All attributes" sentinel;
    // we forward that verbatim so swmmvis.cpp can fan out the series.
    if (plotSubmenu && picked->parent() == plotSubmenu) {
        // Y2b-2: descriptorFrom tells fixed / species / sentinel apart —
        // attributeFrom would read a species action as the sentinel.
        const auto descriptor = openswmmvis::ui::AttributePickerMenu::descriptorFrom(picked);
        if (!resultsLayers.isEmpty())
            emit plotAttributeForLayerRequested(ref, descriptor, resultsLayers.first());
        else
            emit plotAttributeRequested(ref, descriptor);
        return;
    }
    // V3 entries on the two-level top menu: their (2D) run is implied.
    if (groundwaterMenu && picked->parent() == groundwaterMenu) {
        emit plotAttributeRequested(ref,
                                    openswmmvis::ui::AttributePickerMenu::descriptorFrom(picked));
        return;
    }
    // Two-level layout: the picked QAction's parent is the per-layer
    // attribute submenu; we look that up to recover which results layer
    // the user chose.
    if (!perLayerSubmenus.isEmpty()) {
        auto *parentMenu = qobject_cast<QMenu *>(picked->parent());
        if (parentMenu && submenuToLayer.contains(parentMenu)) {
            emit plotAttributeForLayerRequested(
                ref, openswmmvis::ui::AttributePickerMenu::descriptorFrom(picked),
                submenuToLayer.value(parentMenu));
            return;
        }
    }

    if (picked == actZoom && hitLayer) {
        // If the right-clicked object is part of the current selection,
        // zoom to the combined canvas-CRS extent of all selected objects;
        // otherwise zoom to just the object under the cursor.
        const QStringList sel = hitLayer->selectedElementNames();
        const QStringList targets =
            (sel.size() > 1 && sel.contains(ref.name)) ? sel : QStringList{ref.name};

        // Owner 2026-12-09: a node's extent is a point and a link along an axis a line; neither
        // is a valid (two-dimensional) extent, yet each is zoomed to (the point buffer below,
        // the canvas's margin for a line).
        MapExtent combined;
        bool any = false;
        for (const QString &name : targets) {
            const MapExtent obj =
                m_canvas->extentInCanvasCRS(hitLayer, hitLayer->objectExtent(name));
            if (!std::isfinite(obj.xMin()) || !std::isfinite(obj.yMin()) ||
                !std::isfinite(obj.xMax()) || !std::isfinite(obj.yMax()))
                continue;
            combined = any ? combined.united(obj) : obj;
            any = true;
        }
        if (!any)
            return;

        double x0 = combined.xMin(), y0 = combined.yMin();
        double x1 = combined.xMax(), y1 = combined.yMax();
        const bool isPoint = (combined.width() == 0.0 && combined.height() == 0.0);
        if (isPoint) {
            double buffer = 100.0;
            if (const MapExtent le = m_canvas->layerExtentInCanvasCRS(hitLayer); le.isValid()) {
                const double dx = le.xMax() - le.xMin();
                const double dy = le.yMax() - le.yMin();
                buffer = std::max(25.0, 0.005 * std::max(dx, dy));
            }
            x0 -= buffer;
            y0 -= buffer;
            x1 += buffer;
            y1 += buffer;
        } else {
            const double padX = std::max(1e-6, combined.width() * 0.25);
            const double padY = std::max(1e-6, combined.height() * 0.25);
            x0 -= padX;
            y0 -= padY;
            x1 += padX;
            y1 += padY;
        }
        MapExtent zoom(x0, y0, x1, y1);
        if (zoom.isValid())
            m_canvas->zoomToObject(combined, zoom);
    } else if (picked == actDelete && hitLayer) {
        // Select only the right-clicked object then delegate to the
        // shared delete handler (which confirms and builds the command).
        hitLayer->setSelectedElements({{ref.name, kindBitForObjectType(ref.objectType)}});
        emit selectionChanged(hitLayer);
        deleteSelectedObjects();
    }
}

// ---------------------------------------------------------------------------
// Edit sub-mode — private helpers
// ---------------------------------------------------------------------------

void OpenSWMMVisMapToolSelect::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !m_canvas)
        return;
    if (editableTextLayerAt(event->position())) {
        event->accept();
        return;
    }

    // Vertex editing requires an active edit session — without it, a
    // double-click is treated as a plain select with no edit side-effect.
    if (auto *pw = qobject_cast<SWMMVisProjectWindow *>(m_canvas->surfaceWidget()->parent()))
        if (!pw->isEditSessionActive())
            return;

    double mapX = 0.0, mapY = 0.0;
    toMapCoords(event->pos().x(), event->pos().y(), mapX, mapY);
    double mapX2 = 0.0, mapY2 = 0.0;
    toMapCoords(event->pos().x() + m_pixelTol, event->pos().y() + m_pixelTol, mapX2, mapY2);
    const double tol = std::max(std::abs(mapX2 - mapX), std::abs(mapY2 - mapY));

    for (OpenSWMMVisLayer *l : m_canvas->layers()) {
        if (!l->isVisible())
            continue;
        auto *sl = qobject_cast<SWMMModelLayer *>(l);
        if (!sl)
            continue;

        const auto r = sl->pickAt(mapX, mapY, tol);
        if (!r.valid)
            continue;

        // Double-clicking the already-active feature exits edit mode (toggle).
        if (m_editLayer == sl && m_editName == r.name) {
            clearEditMode();
            return;
        }

        if (r.cat == SWMMModelLayer::CatJunctions || r.cat == SWMMModelLayer::CatOutfalls ||
            r.cat == SWMMModelLayer::CatStorage || r.cat == SWMMModelLayer::CatDividers) {
            enterEditMode(sl, r.name, EditKind::Node, r.soaIndex);
            return;
        }

        if (r.cat == SWMMModelLayer::CatRainGages) {
            enterEditMode(sl, r.name, EditKind::Gage, r.soaIndex);
            return;
        }

        if (r.cat == SWMMModelLayer::CatConduits || r.cat == SWMMModelLayer::CatPumps ||
            r.cat == SWMMModelLayer::CatOrifices || r.cat == SWMMModelLayer::CatWeirs ||
            r.cat == SWMMModelLayer::CatOutlets) {
            enterEditMode(sl, r.name, EditKind::Link, r.soaIndex);
            return;
        }

        if (r.cat == SWMMModelLayer::CatSubcatchments) {
            enterEditMode(sl, r.name, EditKind::Subcatch, r.soaIndex);
            return;
        }
    }

    // Double-clicked empty space → exit edit mode.
    clearEditMode();
}

void OpenSWMMVisMapToolSelect::enterEditMode(SWMMModelLayer *layer, const QString &name,
                                             EditKind kind, int soaIndex)
{
    clearEditMode();

    m_typeChangeConnection = connect(
        layer, &SWMMModelLayer::typesChanged, this, [this](const QSet<SWMMObjectRef> &changed) {
            if ((m_editKind == EditKind::Link &&
                 changed.contains({SWMMObjectRef::Link, m_editName})) ||
                (m_editKind == EditKind::Node &&
                 changed.contains({SWMMObjectRef::Node, m_editName})))
                clearEditMode();
        });
    m_editLayer = layer;
    m_editName = name;
    m_editKind = kind;
    m_editSoaIdx = soaIndex;

    if (kind == EditKind::Node) {
        double x = 0.0, y = 0.0;
        layer->cachedNodeCoord(soaIndex, &x, &y);
        m_editHandles = {QPointF(x, y)};
        m_editNodeOrigX = x;
        m_editNodeOrigY = y;
    } else if (kind == EditKind::Gage) {
        double x = 0.0, y = 0.0;
        layer->cachedGageCoord(soaIndex, &x, &y);
        m_editHandles = {QPointF(x, y)};
        m_editNodeOrigX = x;
        m_editNodeOrigY = y;
    } else if (kind == EditKind::Link) {
        m_editHandles = layer->cachedLinkInteriorVertices(soaIndex);
    } else if (kind == EditKind::Subcatch) {
        m_editSubcatchVerts = layer->cachedSubcatchVertices(soaIndex);
        // Handle 0 = centroid (square), handles 1..N = polygon vertices (circles)
        double cx = 0.0, cy = 0.0;
        for (const QPointF &p : m_editSubcatchVerts) {
            cx += p.x();
            cy += p.y();
        }
        if (!m_editSubcatchVerts.isEmpty()) {
            cx /= m_editSubcatchVerts.size();
            cy /= m_editSubcatchVerts.size();
        }
        m_editHandles.clear();
        m_editHandles.reserve(1 + m_editSubcatchVerts.size());
        m_editHandles.append(QPointF(cx, cy));
        m_editHandles.append(m_editSubcatchVerts);
    }

    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("select-edit-enter"));
}

void OpenSWMMVisMapToolSelect::clearEditMode()
{
    disconnect(m_typeChangeConnection);
    // Roll back any live node/gage-drag preview.
    if (m_editDragging && m_editLayer && m_editSoaIdx >= 0) {
        if (m_editKind == EditKind::Node)
            m_editLayer->previewNodeMove(m_editSoaIdx, m_editNodeOrigX, m_editNodeOrigY);
        else if (m_editKind == EditKind::Gage)
            m_editLayer->previewGageMove(m_editSoaIdx, m_editNodeOrigX, m_editNodeOrigY);
    }

    m_editKind = EditKind::None;
    m_editLayer = nullptr;
    m_editName.clear();
    m_editSoaIdx = -1;
    m_editHandles.clear();
    m_editSubcatchVerts.clear();
    m_editSelectedHandles.clear();
    m_editDragging = false;
    m_editDragHandle = -1;
    m_editRubberbanding = false;
    m_editPressedEmpty = false;
    m_snapping = false;

    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Overlay | IMapSurface::Scene,
                             QStringLiteral("select-edit-clear"));
}

int OpenSWMMVisMapToolSelect::hitTestEditHandle(const QPoint &pixel) const
{
    for (int i = 0; i < m_editHandles.size(); ++i) {
        int hx = 0, hy = 0;
        toPixelCoords(m_editHandles[i].x(), m_editHandles[i].y(), hx, hy);
        const int dx = pixel.x() - hx;
        const int dy = pixel.y() - hy;
        if (dx * dx + dy * dy <= (kEditHandlePx + 3) * (kEditHandlePx + 3))
            return i;
    }
    return -1;
}

void OpenSWMMVisMapToolSelect::commitNodeDrag(double newX, double newY)
{
    if (!m_editLayer || m_editSoaIdx < 0 || !m_canvas)
        return;

    // Collect attached conduits and compute new lengths only when the
    // status-bar "Auto Length" toggle is on.
    const bool autoLength = m_canvas && m_canvas->surfaceWidget()->property("autoLength").toBool();

    QVector<MoveNodeCommand::LengthRec> recs;
    if (autoLength) {
        const QVector<int> attached = m_editLayer->linksAttachedToNode(m_editSoaIdx);
        for (int linkIdx : attached) {
            if (!m_editLayer->isConduit(linkIdx))
                continue;
            const double oldLen = m_editLayer->engineLinkLength(linkIdx);
            QVector<QPointF> poly = m_editLayer->cachedLinkPolyline(linkIdx);
            const int end = m_editLayer->linkEndForNode(linkIdx, m_editSoaIdx);
            if (end < 0 || poly.isEmpty())
                continue;
            const int slot = (end == 0) ? 0 : (poly.size() - 1);
            poly = EditGeometry::replacedAt(poly, slot, QPointF(newX, newY));
            recs.append({linkIdx, oldLen, m_editLayer->polylineLengthInModelUnits(poly)});
        }
    }

    // Restore cached state before pushing so MoveNodeCommand::undo has
    // the correct original coord to revert to.
    m_editLayer->previewNodeMove(m_editSoaIdx, m_editNodeOrigX, m_editNodeOrigY);

    auto *cmd = new MoveNodeCommand(m_editLayer, m_editSoaIdx, m_editNodeOrigX, m_editNodeOrigY,
                                    newX, newY, recs, m_canvas);
    if (m_canvas->undoStack())
        m_canvas->undoStack()->push(cmd);
    else
        delete cmd;

    // Update handle and snapshot so subsequent drags in the same session work.
    m_editHandles[0] = QPointF(newX, newY);
    m_editNodeOrigX = newX;
    m_editNodeOrigY = newY;

    m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                         QStringLiteral("select-edit-node-commit"));
}

void OpenSWMMVisMapToolSelect::commitGageDrag(double newX, double newY)
{
    if (!m_editLayer || m_editSoaIdx < 0 || !m_canvas)
        return;

    // Restore cached state before pushing so MoveGageCommand::undo has
    // the correct original coord to revert to. No auto-length leg —
    // gages have no attached links.
    m_editLayer->previewGageMove(m_editSoaIdx, m_editNodeOrigX, m_editNodeOrigY);

    auto *cmd = new MoveGageCommand(m_editLayer, m_editSoaIdx, m_editNodeOrigX, m_editNodeOrigY,
                                    newX, newY, m_canvas);
    if (m_canvas->undoStack())
        m_canvas->undoStack()->push(cmd);
    else
        delete cmd;

    // Update handle and snapshot so subsequent drags in the same session work.
    m_editHandles[0] = QPointF(newX, newY);
    m_editNodeOrigX = newX;
    m_editNodeOrigY = newY;

    m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                         QStringLiteral("select-edit-gage-commit"));
}

void OpenSWMMVisMapToolSelect::commitLinkDrag(QVector<QPointF> newInterior)
{
    if (!m_editLayer || m_editSoaIdx < 0 || !m_canvas)
        return;

    const QVector<QPointF> oldInterior = m_editLayer->cachedLinkInteriorVertices(m_editSoaIdx);

    // Recompute conduit length only when the status-bar "Auto Length" toggle is on.
    const bool autoLength = m_canvas && m_canvas->surfaceWidget()->property("autoLength").toBool();

    bool applyLength = false;
    double oldLen = 0.0, newLen = 0.0;
    if (autoLength && m_editLayer->isConduit(m_editSoaIdx)) {
        oldLen = m_editLayer->engineLinkLength(m_editSoaIdx);
        const QVector<QPointF> cached = m_editLayer->cachedLinkPolyline(m_editSoaIdx);
        QVector<QPointF> full;
        full.reserve(newInterior.size() + 2);
        if (!cached.isEmpty())
            full.append(cached.first());
        full.append(newInterior);
        if (cached.size() >= 2)
            full.append(cached.last());
        newLen = m_editLayer->polylineLengthInModelUnits(full);
        applyLength = true;
    }

    auto *cmd = new EditVertexCommand(m_editLayer, m_editSoaIdx, oldInterior, newInterior, oldLen,
                                      newLen, applyLength, m_canvas);
    if (m_canvas->undoStack())
        m_canvas->undoStack()->push(cmd);
    else
        delete cmd;

    // Refresh tool-local copy so subsequent drags start from committed state.
    m_editHandles = newInterior;

    m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                         QStringLiteral("select-edit-link-commit"));
}

void OpenSWMMVisMapToolSelect::selectHandlesInRect(const QRect &pixelRect)
{
    m_editSelectedHandles.clear();
    // For subcatch, start at 1 (skip centroid handle at 0).
    const int first = (m_editKind == EditKind::Subcatch) ? 1 : 0;
    for (int i = first; i < m_editHandles.size(); ++i) {
        int hx = 0, hy = 0;
        toPixelCoords(m_editHandles[i].x(), m_editHandles[i].y(), hx, hy);
        if (pixelRect.contains(QPoint(hx, hy)))
            m_editSelectedHandles.insert(i);
    }
    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("edit-select-handles"));
}

void OpenSWMMVisMapToolSelect::applyGroupDragDelta(double dx, double dy)
{
    if (m_editKind == EditKind::Link) {
        for (int i : std::as_const(m_editSelectedHandles)) {
            if (i < 0 || i >= m_editHandles.size())
                continue;
            m_editHandles[i] += QPointF(dx, dy);
        }
    } else if (m_editKind == EditKind::Subcatch) {
        for (int i : std::as_const(m_editSelectedHandles)) {
            if (i <= 0 || i >= m_editHandles.size())
                continue; // skip centroid
            m_editHandles[i] += QPointF(dx, dy);
            m_editSubcatchVerts[i - 1] += QPointF(dx, dy);
        }
        // Recompute centroid handle from the updated polygon.
        double cx = 0.0, cy = 0.0;
        for (const QPointF &p : m_editSubcatchVerts) {
            cx += p.x();
            cy += p.y();
        }
        cx /= m_editSubcatchVerts.size();
        cy /= m_editSubcatchVerts.size();
        m_editHandles[0] = QPointF(cx, cy);
    }
}

void OpenSWMMVisMapToolSelect::commitSubcatchDrag(QVector<QPointF> newVertices)
{
    if (!m_editLayer || m_editSoaIdx < 0 || !m_canvas || newVertices.isEmpty())
        return;

    const QVector<QPointF> oldVertices = m_editLayer->cachedSubcatchVertices(m_editSoaIdx);

    // Compute old and new area when the status-bar auto-length toggle is on.
    const bool autoLength = m_canvas->surfaceWidget()->property("autoLength").toBool();
    double oldArea = 0.0, newArea = 0.0;
    if (autoLength) {
        const bool isSI = UnitSystem::instance()->isSI();
        const double conv = isSI ? swmmunits::kM2PerHectare : swmmunits::kFt2PerAcre; // m²→ha or ft²→ac
        // Old area from engine
        SWMM_Engine eng = m_editLayer->engine();
        if (eng)
            swmm_subcatch_get_area(eng, m_editSoaIdx, &oldArea);
        // New area from updated polygon geometry
        newArea = EditGeometry::polygonArea(newVertices) / conv;
    }

    auto *cmd = new EditSubcatchCommand(m_editLayer, m_editSoaIdx, oldVertices, newVertices,
                                        oldArea, newArea, autoLength, m_canvas);
    if (m_canvas->undoStack())
        m_canvas->undoStack()->push(cmd);
    else
        delete cmd;

    m_editSubcatchVerts = newVertices;

    m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                         QStringLiteral("select-edit-subcatch-commit"));
}

void OpenSWMMVisMapToolSelect::deleteSelectedEditHandles()
{
    if (m_editSelectedHandles.isEmpty() || !m_editLayer || !m_canvas)
        return;

    if (m_editKind == EditKind::Link) {
        // Build new interior list by skipping every selected index.
        QVector<QPointF> newInterior;
        newInterior.reserve(m_editHandles.size());
        for (int i = 0; i < m_editHandles.size(); ++i) {
            if (!m_editSelectedHandles.contains(i))
                newInterior.append(m_editHandles[i]);
        }
        m_editSelectedHandles.clear();
        commitLinkDrag(newInterior);
    } else if (m_editKind == EditKind::Subcatch) {
        // Handle indices are 1-based (0 = centroid).  Collect 0-based vertex indices.
        QSet<int> vertexIndices;
        for (int h : std::as_const(m_editSelectedHandles))
            if (h > 0)
                vertexIndices.insert(h - 1);

        if (vertexIndices.isEmpty())
            return;

        QVector<QPointF> newVerts;
        newVerts.reserve(m_editSubcatchVerts.size());
        for (int vi = 0; vi < m_editSubcatchVerts.size(); ++vi) {
            if (!vertexIndices.contains(vi))
                newVerts.append(m_editSubcatchVerts[vi]);
        }

        if (newVerts.size() >= 3) {
            m_editSelectedHandles.clear();
            commitSubcatchDrag(newVerts);
            // Rebuild handles from the new vertex list.
            double cx = 0.0, cy = 0.0;
            for (const QPointF &p : newVerts) {
                cx += p.x();
                cy += p.y();
            }
            cx /= newVerts.size();
            cy /= newVerts.size();
            m_editHandles.clear();
            m_editHandles.reserve(1 + newVerts.size());
            m_editHandles.append(QPointF(cx, cy));
            m_editHandles.append(newVerts);
        } else {
            // Deletion would leave too few vertices — ask whether to delete the object.
            const int remaining = newVerts.size();
            const QString msg = tr("Removing the %1 selected %2 would leave only %3 %4 — "
                                   "a subcatchment polygon requires at least 3.\n\n"
                                   "Delete the entire subcatchment \"%5\" instead?")
                                    .arg(vertexIndices.size())
                                    .arg(vertexIndices.size() == 1 ? tr("vertex") : tr("vertices"))
                                    .arg(remaining)
                                    .arg(remaining == 1 ? tr("vertex") : tr("vertices"))
                                    .arg(m_editName);

            const auto btn = QMessageBox::warning(
                m_canvas ? m_canvas->surfaceWidget() : nullptr, tr("Cannot delete vertices"), msg,
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);

            if (btn != QMessageBox::Yes)
                return;

            // Delete the whole subcatchment.  Wrapped in a BulkEditCommand
            // (the previously unguarded delete site — perf-plan Phase A2):
            // the macro is what keeps a later Ctrl+Z from replaying the
            // restore storm unguarded.
            auto *macro = new BulkEditCommand(m_editLayer, QObject::tr("Delete Subcatchment"));
            new DeleteObjectCommand(m_editLayer, m_editName, DeleteObjectCommand::DeleteSubcatch,
                                    m_canvas, macro);
            clearEditMode(); // exit edit mode before the object disappears
            if (m_canvas->undoStack())
                m_canvas->undoStack()->push(macro);
            else
                delete macro;
        }
    }
}
