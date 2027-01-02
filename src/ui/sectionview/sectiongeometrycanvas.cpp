/**
 * @file      sectiongeometrycanvas.cpp
 * @brief     The section geometry editor's canvas (issue #15).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/sectiongeometrycanvas.h"

#include "sectiongeometry/sectiongeometryprovider.h"
#include "ui/sectionview/parametricsection.h"
#include "ui/sectionview/sectiondiagram.h"
#include "ui/sectionview/sectionpoints.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <openswmm/engine/openswmm_links.h>

#include <QFontMetricsF>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QUndoStack>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <limits>

namespace openswmmvis::sectionview
{

namespace sg = sectiongeometry;

namespace
{
constexpr double kHitPx = 8.0;          ///< Pick radius; also the snap capture distance.
constexpr double kVertexHandlePx = 8.0; ///< Side of a vertex square.
constexpr double kArcHandleRadiusPx = 4.5;
constexpr double kDimensionHandlePx = 10.0; ///< Diagonal of a dimension handle's diamond.
constexpr double kVertexDotRadiusPx = 3.0;  ///< A vertex drawn read-only: a point, not a handle.
constexpr double kDragThresholdPx = 3.0; ///< Movement that turns a press into a drag.
constexpr double kFitMarginPx = 48.0;    ///< Room for the dimension lines and their text.
constexpr double kDimOffsetPx = 22.0;    ///< Dimension lines stand this far off the section.
constexpr int kSelfIntersecting = 2;     ///< swmm_xsect_validate_boundary's crossing code.
constexpr double kMinGridPx = 24.0;
constexpr double kWheelZoomStep = 1.15;
constexpr double kMinZoom = 0.05; ///< Relative to the last fit.
constexpr double kMaxZoom = 200.0;
/// Width:height a flat section is drawn at, at most: a street 100 times wider than deep is
/// drawn 25 times taller.
constexpr double kFlatDrawnAspect = 4.0;

/*! The grid spacing for lines \p minUnits apart or more: 1, 2 or 5 times a power of 10. */
double niceGridStep(double minUnits)
{
    const double decade = std::pow(10.0, std::floor(std::log10(minUnits)));
    for (double m : {1.0, 2.0, 5.0})
        if (m * decade >= minUnits * (1.0 - 1e-12))
            return m * decade;
    return 10.0 * decade;
}

QString gridLabel(double v, double step)
{
    if (std::abs(v) < 1e-9 * step)
        v = 0.0;
    return QString::number(v, 'g', 6);
}
} // namespace

QVector<sg::SectionVertex> outlineBoundary(const QPolygonF &outline)
{
    QVector<sg::SectionVertex> vs;
    const int n = int(outline.size());
    vs.reserve(n);
    for (int k = 0; k < n; ++k) {
        const QPointF &q = outline[(k + n / 2) % n];
        vs.append({q.x(), q.y(), 0.0});
    }
    return vs;
}

QVector<DiagramDim> sectionDimensions(const QVector<sg::SectionVertex> &vertices, bool open,
                                      double scale, const QString &units)
{
    QVector<DiagramDim> dims;
    const int n = int(vertices.size());
    const QRectF b = sg::boundaryBounds(vertices);
    if (n < 2)
        return dims;
    const double tol = 1e-9 * std::max(b.width(), b.height());
    const auto label = [&](double extent) {
        QString text = QString::number(extent * scale, 'g', 4);
        if (!units.isEmpty())
            text += QStringLiteral(" ") + units;
        return text;
    };
    // Model y is up, so b.top() is the lowest point and b.bottom() the highest. The offsets act
    // on screen (y down): the height runs top to bottom with the line to its left, the width and
    // bed run left to right with the line above and below.
    if (b.height() > tol) {
        DiagramDim height;
        height.from = QPointF(b.left(), b.bottom());
        height.to = QPointF(b.left(), b.top());
        height.text = label(b.height());
        height.pixelOffset = kDimOffsetPx;
        dims.append(height);
    }
    if (b.width() > tol) {
        DiagramDim width;
        width.from = QPointF(b.left(), b.bottom());
        width.to = QPointF(b.right(), b.bottom());
        width.text = label(b.width());
        width.pixelOffset = -kDimOffsetPx;
        dims.append(width);
    }
    // The bed: the longest straight horizontal element at the lowest point, when narrower than
    // the section (a rectangle's bed is its width, already given).
    double bedFrom = 0.0, bedTo = 0.0;
    const int elements = open ? n - 1 : n;
    for (int i = 0; i < elements; ++i) {
        const sg::SectionVertex &a = vertices[i];
        const sg::SectionVertex &c = vertices[(i + 1) % n];
        if (a.bulge != 0.0 || std::abs(a.y - b.top()) > tol || std::abs(c.y - b.top()) > tol)
            continue;
        if (std::abs(c.x - a.x) > bedTo - bedFrom) {
            bedFrom = std::min(a.x, c.x);
            bedTo = std::max(a.x, c.x);
        }
    }
    if (bedTo - bedFrom > tol && bedTo - bedFrom < b.width() - tol) {
        DiagramDim bed;
        bed.from = QPointF(bedFrom, b.top());
        bed.to = QPointF(bedTo, b.top());
        bed.text = label(bedTo - bedFrom);
        bed.pixelOffset = kDimOffsetPx;
        dims.append(bed);
    }
    return dims;
}

void accentSlotDimension(QVector<DiagramDim> &dims, int shape, const std::array<double, 4> &geom,
                         int slot)
{
    const QVector<XsectDimensionHandle> handles = xsectDimensionHandles(shape, geom);
    const auto handle =
        std::find_if(handles.cbegin(), handles.cend(),
                     [slot](const XsectDimensionHandle &h) { return h.slot == slot; });
    if (handle == handles.cend())
        return;
    // sectionDimensions gives the height (vertical), the width (above) and the bed (below). A
    // filled pipe's height is its flow depth, not its diameter.
    const bool height = slot == 1 && shape != SWMM_XSECT_FILLED_CIRCULAR;
    const bool across = slot == 2 && handle->axis == Qt::Horizontal;
    for (DiagramDim &d : dims) {
        const bool vertical = d.from.x() == d.to.x();
        const bool bed = !vertical && d.pixelOffset > 0.0;
        d.accent = (height && vertical) ||
                   (across && !vertical && bed == (shape == SWMM_XSECT_TRAPEZOIDAL));
    }
}

void SectionGeometryCanvas::setAccentedSlot(int slot)
{
    if (slot == m_accentSlot)
        return;
    m_accentSlot = slot;
    update();
}

void SectionGeometryCanvas::setUnitsSuffix(const QString &suffix)
{
    m_units = suffix;
    update();
}

SectionGeometryCanvas::SectionGeometryCanvas(QWidget *parent) : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAccessibleName(tr("Section geometry"));
    setAccessibleDescription(tr("Drag a square to move a vertex, drag a circle to bend a segment, "
                                "double-click a segment to add a vertex, Delete removes the "
                                "selected vertices, arrow keys move them. Drag a diamond to "
                                "change a dimension."));
}

SectionGeometryCanvas::~SectionGeometryCanvas() = default;

// ── Model binding ───────────────────────────────────────────────────────────

void SectionGeometryCanvas::setProvider(sg::SectionGeometryProvider *provider)
{
    std::unique_ptr<PolygonPoints> adapter;
    if (provider)
        adapter = std::make_unique<PolygonPoints>(provider);
    setPoints(adapter.get()); // drops the adapter of the provider shown before
    m_polygon = std::move(adapter);
    m_provider = provider;
}

void SectionGeometryCanvas::setPoints(SectionPoints *points)
{
    if (m_points)
        disconnect(m_points, nullptr, this, nullptr);
    if (m_parametric)
        disconnect(m_parametric, nullptr, this, nullptr);
    m_parametric = nullptr;
    m_points = points;
    if (!m_polygon || points != m_polygon.get()) {
        m_polygon.reset();
        m_provider = nullptr;
    }
    m_drag = Drag::None;
    m_hoverVertex = m_hoverArc = m_hoverMarker = -1;
    m_hoverDimensions.clear();
    m_lastSnap = {};
    if (m_points) {
        const auto repaint = [this] { update(); };
        connect(m_points, &SectionPoints::pointsChanged, this, repaint);
        connect(m_points, &sg::SectionSource::sectionChanged, this, repaint);
        connect(m_points, &SectionPoints::pointsRestructured, this,
                &SectionGeometryCanvas::onStructureChanged_);
    }
    setSelectedVertices({});
    zoomToExtents();
}

sg::SectionGeometryProvider *SectionGeometryCanvas::provider() const noexcept
{
    return m_provider;
}

SectionPoints *SectionGeometryCanvas::points() const noexcept
{
    return m_points;
}

void SectionGeometryCanvas::setParametricSection(ParametricSection *section)
{
    setProvider(nullptr);
    m_parametric = section;
    m_hoverSlot = 0;
    if (m_parametric)
        connect(m_parametric, &sg::SectionSource::sectionChanged, this, [this] { update(); });
    zoomToExtents();
}

ParametricSection *SectionGeometryCanvas::parametricSection() const noexcept
{
    return m_parametric;
}

void SectionGeometryCanvas::setUndoStack(QUndoStack *stack)
{
    m_undo = stack;
}

void SectionGeometryCanvas::setReadOnly(bool on)
{
    m_readOnly = on;
    if (on)
        setSelectedVertices({}); // nothing to edit
    update();
}

void SectionGeometryCanvas::setVerticalExaggeration(double ratio)
{
    m_pinnedExaggeration = ratio; // used only when above 0, so NaN and negatives clear it
    zoomToExtents();
}

void SectionGeometryCanvas::setWaterDepth(double depth)
{
    m_waterDepth = std::isfinite(depth) && depth >= 0.0 ? depth : -1.0;
    update();
}

double SectionGeometryCanvas::waterLevel() const
{
    // A parametric section's depths start at its flow invert: a filled pipe's fill.
    if (m_parametric)
        return m_parametric->validation().ok() && m_waterDepth >= 0.0
                   ? m_parametric->flowInvert() + m_waterDepth
                   : std::numeric_limits<double>::quiet_NaN();
    if (!m_points || !m_points->hasSection() || m_waterDepth < 0.0)
        return std::numeric_limits<double>::quiet_NaN();
    // The engine measures depth from the lowest point, in the scaled section.
    return sg::boundaryBounds(m_points->boundary()).top() + m_waterDepth / m_points->scale();
}

void SectionGeometryCanvas::setSelectedVertices(QVector<int> indices)
{
    if (!m_selectionModel || !m_selectionModel->model()) {
        storeSelection_(std::move(indices));
        return;
    }
    // The shared model holds the selection; its selectionChanged brings it back here.
    const QAbstractItemModel *rows = m_selectionModel->model();
    const int lastColumn = rows->columnCount() - 1;
    QItemSelection picked;
    int current = -1;
    for (int i : std::as_const(indices))
        if (i >= 0 && i < rows->rowCount() && lastColumn >= 0) {
            picked.select(rows->index(i, 0), rows->index(i, lastColumn));
            current = i;
        }
    m_selectionModel->select(picked, QItemSelectionModel::ClearAndSelect);
    if (current >= 0)
        m_selectionModel->setCurrentIndex(rows->index(current, 0), QItemSelectionModel::NoUpdate);
}

void SectionGeometryCanvas::setSelectionModel(QItemSelectionModel *selection)
{
    if (m_selectionModel)
        disconnect(m_selectionModel, nullptr, this, nullptr);
    disconnect(m_selectionReset);
    m_selectionModel = selection;
    if (!m_selectionModel)
        return;
    connect(m_selectionModel, &QItemSelectionModel::selectionChanged, this,
            &SectionGeometryCanvas::readSelectionModel_);
    // A reset empties the selection without selectionChanged.
    if (const QAbstractItemModel *rows = m_selectionModel->model())
        m_selectionReset = connect(rows, &QAbstractItemModel::modelReset, this,
                                   &SectionGeometryCanvas::readSelectionModel_);
    readSelectionModel_();
}

void SectionGeometryCanvas::readSelectionModel_()
{
    QVector<int> rows;
    if (m_selectionModel)
        for (const QModelIndex &index : m_selectionModel->selection().indexes())
            rows.append(index.row());
    storeSelection_(std::move(rows));
}

void SectionGeometryCanvas::storeSelection_(QVector<int> indices)
{
    const int n = m_points ? int(m_points->vertices().size()) : 0;
    indices.erase(
        std::remove_if(indices.begin(), indices.end(), [n](int i) { return i < 0 || i >= n; }),
        indices.end());
    std::sort(indices.begin(), indices.end());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    if (indices == m_selection)
        return;
    m_selection = std::move(indices);
    update();
    emit selectionChanged();
}

void SectionGeometryCanvas::onStructureChanged_()
{
    // Indices moved under any drag or selection: drop both.
    m_drag = Drag::None;
    m_dragMoved = false;
    m_lastSnap = {};
    m_hoverVertex = m_hoverArc = m_hoverMarker = -1;
    m_hoverDimensions.clear();
    setSelectedVertices({});
    update();
}

// ── View ────────────────────────────────────────────────────────────────────

double SectionGeometryCanvas::gridStep() const
{
    return niceGridStep(kMinGridPx / m_pixelsPerUnit);
}

double SectionGeometryCanvas::gridStepY() const
{
    return niceGridStep(kMinGridPx / (m_pixelsPerUnit * m_verticalExaggeration));
}

QPointF SectionGeometryCanvas::mapToModel(const QPointF &px) const
{
    return {m_center.x() + (px.x() - 0.5 * width()) / m_pixelsPerUnit,
            m_center.y() - (px.y() - 0.5 * height()) / (m_pixelsPerUnit * m_verticalExaggeration)};
}

QPointF SectionGeometryCanvas::mapFromModel(const QPointF &model) const
{
    return {0.5 * width() + (model.x() - m_center.x()) * m_pixelsPerUnit,
            0.5 * height() - (model.y() - m_center.y()) * m_pixelsPerUnit * m_verticalExaggeration};
}

QSize SectionGeometryCanvas::sizeHint() const
{
    return {420, 340};
}

QSize SectionGeometryCanvas::minimumSizeHint() const
{
    return {160, 120};
}

void SectionGeometryCanvas::zoomToExtents()
{
    const QRectF b =
        m_parametric
            ? m_parametric->outline().boundingRect().united(m_parametric->fill().boundingRect())
        : m_points ? sg::boundaryBounds(m_points->boundary())
                   : QRectF();
    const double availW = std::max(1.0, width() - 2.0 * kFitMarginPx);
    const double availH = std::max(1.0, height() - 2.0 * kFitMarginPx);
    // A flat section is drawn taller, by a ratio from its own proportions (never the pane's, so a
    // resize does not change it), rounded down to a conventional one, never below 1; unless the
    // host pinned a ratio.
    m_verticalExaggeration = m_pinnedExaggeration > 0.0 ? m_pinnedExaggeration
                             : b.width() > 0.0 && b.height() > 0.0
                                 ? snapExaggeration(b.width() / b.height() / kFlatDrawnAspect)
                                 : 1.0;
    double s = 100.0;
    if (b.width() > 0.0 && b.height() > 0.0)
        s = std::min(availW / b.width(), availH / (b.height() * m_verticalExaggeration));
    else if (b.width() > 0.0)
        s = availW / b.width();
    else if (b.height() > 0.0)
        s = availH / b.height();
    m_pixelsPerUnit = m_fitPixelsPerUnit = s;
    m_center = b.isNull() ? QPointF() : b.center();
    m_viewTouched = false;
    update();
}

void SectionGeometryCanvas::zoomBy_(double factor, const QPointF &anchorPx)
{
    const QPointF anchor = mapToModel(anchorPx);
    m_pixelsPerUnit = std::clamp(m_pixelsPerUnit * factor, kMinZoom * m_fitPixelsPerUnit,
                                 kMaxZoom * m_fitPixelsPerUnit);
    // Keep the model point under the cursor where it was.
    m_center = QPointF(anchor.x() - (anchorPx.x() - 0.5 * width()) / m_pixelsPerUnit,
                       anchor.y() + (anchorPx.y() - 0.5 * height()) /
                                        (m_pixelsPerUnit * m_verticalExaggeration));
    m_viewTouched = true;
    update();
}

// ── Hit testing ─────────────────────────────────────────────────────────────

int SectionGeometryCanvas::vertexAt_(const QPointF &px) const
{
    if (!m_points)
        return -1;
    const QVector<sg::SectionVertex> vs = m_points->vertices();
    int best = -1;
    double bestD = kHitPx;
    for (int i = 0; i < vs.size(); ++i) {
        const sg::SectionVertex &v = vs[i];
        const QPointF d = mapFromModel({v.x, v.y}) - px;
        const double dist = std::hypot(d.x(), d.y());
        if (dist <= bestD) {
            bestD = dist;
            best = i;
        }
    }
    return best;
}

int SectionGeometryCanvas::arcHandleAt_(const QPointF &px) const
{
    if (!m_points || !m_points->hasArcs())
        return -1;
    const QVector<sg::SectionVertex> vs = m_points->vertices();
    const int n = int(vs.size());
    int best = -1;
    double bestD = kHitPx;
    for (int i = 0; i < m_points->editableElements(); ++i) {
        const QPointF mid = sg::elementMidpoint(vs[i], vs[(i + 1) % n]);
        const QPointF d = mapFromModel(mid) - px;
        const double dist = std::hypot(d.x(), d.y());
        if (dist <= bestD) {
            bestD = dist;
            best = i;
        }
    }
    return best;
}

std::pair<int, int> SectionGeometryCanvas::markersAt_(const QPointF &px) const
{
    const QVector<SectionPoints::Marker> ms =
        m_points ? m_points->markers() : QVector<SectionPoints::Marker>{};
    int nearest = -1;
    double bestD = kHitPx;
    for (int i = 0; i < ms.size(); ++i) {
        const double dist = std::abs(mapFromModel({ms[i].x, 0.0}).x() - px.x());
        if (dist <= bestD) {
            bestD = dist;
            nearest = i;
        }
    }
    if (nearest < 0)
        return {-1, -1};
    int first = nearest, last = nearest;
    while (first > 0 && ms[first - 1].x == ms[nearest].x)
        --first;
    while (last + 1 < ms.size() && ms[last + 1].x == ms[nearest].x)
        ++last;
    return {first, last};
}

QVector<int> SectionGeometryCanvas::sourceDimensionsAt_(const QPointF &px) const
{
    const QVector<SectionPoints::Dimension> ds =
        m_points ? m_points->dimensions() : QVector<SectionPoints::Dimension>{};
    int nearest = -1;
    double bestD = kHitPx;
    for (int i = 0; i < ds.size(); ++i) {
        const QPointF d = mapFromModel(ds[i].at) - px;
        const double dist = std::hypot(d.x(), d.y());
        if (dist <= bestD) {
            bestD = dist;
            nearest = i;
        }
    }
    QVector<int> tie;
    for (int i = 0; nearest >= 0 && i < ds.size(); ++i)
        if (ds[i].at == ds[nearest].at)
            tie << i;
    return tie;
}

QVector<XsectDimensionHandle> SectionGeometryCanvas::dimensionHandles_() const
{
    if (!m_parametric || m_parametric->outline().isEmpty())
        return {};
    return xsectDimensionHandles(m_parametric->shape(), m_parametric->geometry());
}

int SectionGeometryCanvas::dimensionHandleAt_(const QVector<XsectDimensionHandle> &handles,
                                              const QPointF &px) const
{
    int best = -1;
    double bestD = kHitPx;
    for (int i = 0; i < handles.size(); ++i) {
        const QPointF d = mapFromModel(handles[i].anchor) - px;
        const double dist = std::hypot(d.x(), d.y());
        if (dist <= bestD) {
            bestD = dist;
            best = i;
        }
    }
    return best;
}

int SectionGeometryCanvas::elementAt_(const QPointF &px) const
{
    if (!m_points)
        return -1;
    const QVector<sg::SectionVertex> vs = m_points->vertices();
    const int n = int(vs.size());
    // Measured on the screen, as the element is drawn (taller when the drawing is exaggerated).
    int best = -1;
    double bestD = kHitPx;
    for (int i = 0; i < m_points->editableElements(); ++i) {
        QPolygonF drawn;
        for (const QPointF &q : sg::sampleElement(vs[i], vs[(i + 1) % n]))
            drawn << mapFromModel(q);
        drawn << mapFromModel({vs[(i + 1) % n].x, vs[(i + 1) % n].y});
        for (int k = 0; k + 1 < drawn.size(); ++k) {
            const QPointF a = drawn[k], d = drawn[k + 1] - a;
            const double len2 = QPointF::dotProduct(d, d);
            const double t =
                len2 > 0.0 ? std::clamp(QPointF::dotProduct(px - a, d) / len2, 0.0, 1.0) : 0.0;
            const QPointF off = px - (a + t * d);
            const double dist = std::hypot(off.x(), off.y());
            if (dist <= bestD) {
                bestD = dist;
                best = i;
            }
        }
    }
    return best;
}

// ── Edits ───────────────────────────────────────────────────────────────────

void SectionGeometryCanvas::apply_(QUndoCommand *command)
{
    if (m_undo) {
        m_undo->push(command);
        return;
    }
    command->redo();
    delete command;
}

void SectionGeometryCanvas::cancelDrag_()
{
    if (m_points && m_dragMoved) {
        if (m_drag == Drag::Vertex)
            m_points->setVertexLive(m_dragIndex, m_dragStart);
        else if (m_drag == Drag::Arc)
            m_points->setBulgeLive(m_dragIndex, m_dragStart.x());
        else if (m_drag == Drag::Marker)
            m_points->restoreMarker(m_dragIndex, m_dragStart.x());
        else if (m_drag == Drag::SourceDimension)
            m_points->restoreDimension(m_dragIndex, m_dragStart.x());
    }
    m_drag = Drag::None;
    m_dragMoved = false;
    m_lastSnap = {};
    update();
}

void SectionGeometryCanvas::insertOnElement_(int element, const QPointF &modelPoint)
{
    if (!m_points || element < 0)
        return;
    QUndoCommand *insert = m_points->insertCommand(element, modelPoint);
    if (!insert)
        return;
    apply_(insert);
    setSelectedVertices({element + 1});
}

void SectionGeometryCanvas::nudgeSelection_(double dx, double dy)
{
    if (!m_points || m_selection.isEmpty())
        return;
    if (QUndoCommand *nudge = m_points->nudgeCommand(m_selection, QPointF(dx, dy)))
        apply_(nudge);
}

// ── Events ──────────────────────────────────────────────────────────────────

void SectionGeometryCanvas::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (!m_viewTouched)
        zoomToExtents();
}

void SectionGeometryCanvas::mousePressEvent(QMouseEvent *event)
{
    const QPointF pos = event->position();
    m_lastMousePx = m_pressPx = pos;
    m_dragMoved = false;
    if (event->button() == Qt::MiddleButton) {
        m_drag = Drag::Pan;
        setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (m_readOnly)
        return QWidget::mousePressEvent(event);
    if (m_parametric && event->button() == Qt::LeftButton) {
        const QVector<XsectDimensionHandle> handles = dimensionHandles_();
        if (const int h = dimensionHandleAt_(handles, pos); h >= 0) {
            m_drag = Drag::Dimension;
            m_dragIndex = handles[h].slot;
            m_dragGeom = m_parametric->geometry();
            return;
        }
    }
    if (event->button() != Qt::LeftButton || !m_points)
        return QWidget::mousePressEvent(event);

    const bool toggle = event->modifiers() & Qt::ControlModifier;
    if (const int v = vertexAt_(pos); v >= 0) {
        if (toggle) {
            QVector<int> s = m_selection;
            if (s.contains(v))
                s.removeAll(v);
            else
                s.append(v);
            setSelectedVertices(s);
            return;
        }
        if (!m_selection.contains(v))
            setSelectedVertices({v});
        const sg::SectionVertex vx = m_points->vertices().at(v);
        m_drag = Drag::Vertex;
        m_dragIndex = v;
        m_dragStart = QPointF(vx.x, vx.y);
        return;
    }
    if (const int a = arcHandleAt_(pos); a >= 0) {
        m_drag = Drag::Arc;
        m_dragIndex = a;
        m_dragStart = QPointF(m_points->vertices().at(a).bulge, 0.0);
        return;
    }
    if (const QVector<int> tie = sourceDimensionsAt_(pos); !tie.isEmpty()) {
        m_drag = Drag::SourceDimension; // which one, and its value, once the drag leads somewhere
        m_dimensionTie = tie;
        m_dragIndex = -1;
        return;
    }
    if (const std::pair<int, int> tie = markersAt_(pos); tie.first >= 0) {
        m_drag = Drag::Marker; // which one, and where it began, once the drag leads somewhere
        m_markerTie = tie;
        m_dragIndex = -1;
        return;
    }
    if (!toggle)
        setSelectedVertices({});
}

void SectionGeometryCanvas::mouseMoveEvent(QMouseEvent *event)
{
    const QPointF pos = event->position();
    if (m_drag == Drag::Pan) {
        const QPointF d = pos - m_lastMousePx;
        m_center -=
            QPointF(d.x() / m_pixelsPerUnit, -d.y() / (m_pixelsPerUnit * m_verticalExaggeration));
        m_lastMousePx = pos;
        m_viewTouched = true;
        update();
        return;
    }
    m_lastMousePx = pos;
    if (m_readOnly)
        return; // no drag, and no hover feedback offering one

    if (m_drag == Drag::Dimension && m_parametric && (event->buttons() & Qt::LeftButton)) {
        if (!m_dragMoved) {
            const QPointF d = pos - m_pressPx;
            if (std::hypot(d.x(), d.y()) < kDragThresholdPx)
                return;
            m_dragMoved = true;
        }
        emit dimensionDragged(m_dragIndex,
                              xsectDimensionValue(m_parametric->shape(), m_dragIndex, m_dragGeom,
                                                  mapToModel(pos), m_parametric->si()));
        return;
    }
    if (m_parametric) {
        // Hover feedback: the handle's axis is the way it moves.
        const QVector<XsectDimensionHandle> handles = dimensionHandles_();
        const int h = dimensionHandleAt_(handles, pos);
        const int slot = h >= 0 ? handles[h].slot : 0;
        if (slot != m_hoverSlot) {
            m_hoverSlot = slot;
            setCursor(slot == 0                         ? Qt::ArrowCursor
                      : handles[h].axis == Qt::Vertical ? Qt::SizeVerCursor
                                                        : Qt::SizeHorCursor);
            update();
        }
        return;
    }

    if ((m_drag == Drag::Vertex || m_drag == Drag::Arc || m_drag == Drag::Marker ||
         m_drag == Drag::SourceDimension) &&
        m_points && (event->buttons() & Qt::LeftButton)) {
        if (!m_dragMoved) {
            const QPointF d = pos - m_pressPx;
            if (std::hypot(d.x(), d.y()) < kDragThresholdPx)
                return;
            m_dragMoved = true;
            if (m_drag == Drag::Marker) {
                // Lines that meet part the way the drag leads: to the right takes the last.
                m_dragIndex = pos.x() > m_pressPx.x() ? m_markerTie.second : m_markerTie.first;
                m_dragStart = QPointF(m_points->markers().value(m_dragIndex).value, 0.0);
            }
            if (m_drag == Drag::SourceDimension) {
                // Handles at one point part the way the drag leads: across or up and down.
                const QVector<SectionPoints::Dimension> ds = m_points->dimensions();
                const Qt::Orientation led =
                    std::abs(d.x()) > std::abs(d.y()) ? Qt::Horizontal : Qt::Vertical;
                m_dragIndex = m_dimensionTie.first();
                for (const int i : std::as_const(m_dimensionTie))
                    if (ds.value(i).axis == led) {
                        m_dragIndex = i;
                        break;
                    }
                m_dragStart = QPointF(ds.value(m_dragIndex).value, 0.0);
            }
        }
        if (m_drag == Drag::Marker) {
            m_points->setMarkerLive(m_dragIndex, mapToModel(pos).x());
            update();
            return;
        }
        if (m_drag == Drag::SourceDimension) {
            m_points->setDimensionLive(m_dragIndex, mapToModel(pos));
            update();
            return;
        }
        const QVector<sg::SectionVertex> vs = m_points->vertices();
        const int n = int(vs.size());
        if (m_drag == Drag::Arc) {
            m_points->setBulgeLive(
                m_dragIndex,
                sg::bulgeThroughPoint(vs[m_dragIndex], vs[(m_dragIndex + 1) % n], mapToModel(pos)));
            return;
        }
        const Qt::KeyboardModifiers mods = event->modifiers();
        const bool yOnly = mods & Qt::ShiftModifier;
        const bool xOnly = mods & Qt::ControlModifier;
        QPointF raw = mapToModel(pos);
        if (yOnly)
            raw.setX(m_dragStart.x());
        if (xOnly)
            raw.setY(m_dragStart.y());
        SectionSnapResult snap;
        snap.point = raw;
        if (!(mods & Qt::AltModifier)) {
            SectionSnapOptions options = m_snap;
            options.gridStep = gridStep();
            options.gridStepY = gridStepY();
            options.tolerance = kHitPx / m_pixelsPerUnit;
            options.toleranceY = kHitPx / (m_pixelsPerUnit * m_verticalExaggeration);
            options.angles = options.angles && !yOnly && !xOnly; // a diagonal moves both axes
            snap = snapVertexPosition(raw, m_dragIndex, vs, options);
            if (yOnly) {
                snap.point.setX(m_dragStart.x());
                snap.alignedXWith = -1;
                snap.gridX = false;
            }
            if (xOnly) {
                snap.point.setY(m_dragStart.y());
                snap.alignedYWith = -1;
                snap.gridY = false;
            }
        }
        m_lastSnap = snap;
        m_points->setVertexLive(m_dragIndex, snap.point);
        update();
        return;
    }

    // Hover feedback.
    const int hv = m_points ? vertexAt_(pos) : -1;
    const int ha = hv < 0 && m_points ? arcHandleAt_(pos) : -1;
    const QVector<int> hd = hv < 0 && ha < 0 ? sourceDimensionsAt_(pos) : QVector<int>{};
    const int hm = hv < 0 && ha < 0 && hd.isEmpty() ? markersAt_(pos).first : -1;
    if (hv != m_hoverVertex || ha != m_hoverArc || hm != m_hoverMarker || hd != m_hoverDimensions) {
        m_hoverVertex = hv;
        m_hoverArc = ha;
        m_hoverMarker = hm;
        m_hoverDimensions = hd;
        // A dimension handle's axis is the way it moves; handles at one point move both ways.
        const Qt::CursorShape dimension =
            hd.size() > 1 ? Qt::SizeAllCursor
            : !hd.isEmpty() && m_points->dimensions().value(hd.first()).axis == Qt::Vertical
                ? Qt::SizeVerCursor
                : Qt::SizeHorCursor;
        setCursor(hv >= 0         ? Qt::SizeAllCursor
                  : ha >= 0       ? Qt::PointingHandCursor
                  : !hd.isEmpty() ? dimension
                  : hm >= 0       ? Qt::SizeHorCursor
                                  : Qt::ArrowCursor);
        update();
    }
}

void SectionGeometryCanvas::mouseReleaseEvent(QMouseEvent *event)
{
    const Drag drag = m_drag;
    const bool moved = m_dragMoved;
    m_drag = Drag::None;
    m_dragMoved = false;
    m_lastSnap = {};
    if (drag == Drag::Pan) {
        unsetCursor();
        return;
    }
    if (drag == Drag::Dimension) {
        if (moved)
            emit dimensionDragFinished(m_dragIndex, m_dragGeom[m_dragIndex - 1]);
        update();
        return;
    }
    if (!m_points || !moved ||
        (drag != Drag::Vertex && drag != Drag::Arc && drag != Drag::Marker &&
         drag != Drag::SourceDimension)) {
        update();
        return QWidget::mouseReleaseEvent(event);
    }
    if (drag == Drag::SourceDimension) {
        const double from = m_dragStart.x();
        if (m_points->dimensions().value(m_dragIndex).value != from) {
            if (QUndoCommand *change = m_points->dimensionCommand(m_dragIndex, from))
                apply_(change);
            else
                m_points->restoreDimension(m_dragIndex, from); // refused: put it back
        }
        update();
        return;
    }
    if (drag == Drag::Marker) {
        // The source already holds the new place; the command records the move.
        const double from = m_dragStart.x();
        if (m_points->markers().value(m_dragIndex).value != from) {
            if (QUndoCommand *shift = m_points->markerCommand(m_dragIndex, from))
                apply_(shift);
            else
                m_points->restoreMarker(m_dragIndex, from); // refused: put it back
        }
        update();
        return;
    }
    const sg::SectionVertex v = m_points->vertices().at(m_dragIndex);
    if (drag == Drag::Vertex) {
        // The source already holds the new position; the command records the move.
        const QPointF to(v.x, v.y);
        if (to != m_dragStart) {
            if (QUndoCommand *move = m_points->moveCommand(m_dragIndex, m_dragStart, to))
                apply_(move);
            else
                m_points->setVertexLive(m_dragIndex, m_dragStart); // refused: put it back
        }
    } else if (v.bulge != m_dragStart.x()) {
        if (QUndoCommand *bend = m_points->bulgeCommand(m_dragIndex, m_dragStart.x(), v.bulge))
            apply_(bend);
    }
    update();
}

void SectionGeometryCanvas::mouseDoubleClickEvent(QMouseEvent *event)
{
    const QPointF pos = event->position();
    m_drag = Drag::None;
    m_dragMoved = false;
    if (event->button() == Qt::MiddleButton) {
        zoomToExtents();
        return;
    }
    if (m_readOnly || event->button() != Qt::LeftButton || !m_points)
        return QWidget::mouseDoubleClickEvent(event);
    if (vertexAt_(pos) >= 0)
        return;
    if (const int a = arcHandleAt_(pos); a >= 0) {
        if (const double bulge = m_points->vertices().at(a).bulge; bulge != 0.0) {
            if (QUndoCommand *straighten = m_points->bulgeCommand(a, bulge, 0.0))
                apply_(straighten);
            return;
        }
    }
    insertOnElement_(elementAt_(pos), mapToModel(pos));
}

void SectionGeometryCanvas::wheelEvent(QWheelEvent *event)
{
    const int steps = event->angleDelta().y();
    if (steps == 0)
        return QWidget::wheelEvent(event);
    zoomBy_(std::pow(kWheelZoomStep, steps / 120.0), event->position());
    event->accept();
}

void SectionGeometryCanvas::keyPressEvent(QKeyEvent *event)
{
    if (m_readOnly)
        return QWidget::keyPressEvent(event);
    switch (event->key()) {
    case Qt::Key_Escape:
        if (m_drag == Drag::Vertex || m_drag == Drag::Arc || m_drag == Drag::Marker ||
            m_drag == Drag::SourceDimension) {
            cancelDrag_();
            return;
        }
        if (m_drag == Drag::Dimension) {
            if (m_dragMoved)
                emit dimensionDragged(m_dragIndex, m_dragGeom[m_dragIndex - 1]);
            m_drag = Drag::None;
            m_dragMoved = false;
            update();
            return;
        }
        if (!m_selection.isEmpty()) {
            setSelectedVertices({});
            return;
        }
        break;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
        if (m_points && !m_selection.isEmpty() && m_drag == Drag::None) {
            if (QUndoCommand *remove = m_points->deleteCommand(m_selection))
                apply_(remove);
            return;
        }
        break;
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down:
        if (!m_selection.isEmpty() && m_drag == Drag::None) {
            const double s = gridStep(), sy = gridStepY();
            const int k = event->key();
            nudgeSelection_(k == Qt::Key_Left    ? -s
                            : k == Qt::Key_Right ? s
                                                 : 0.0,
                            k == Qt::Key_Down ? -sy
                            : k == Qt::Key_Up ? sy
                                              : 0.0);
            return;
        }
        break;
    default:
        break;
    }
    QWidget::keyPressEvent(event);
}

void SectionGeometryCanvas::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);
    if (m_hoverVertex >= 0 || m_hoverArc >= 0 || m_hoverMarker >= 0 || m_hoverSlot > 0 ||
        !m_hoverDimensions.isEmpty()) {
        m_hoverVertex = m_hoverArc = m_hoverMarker = -1;
        m_hoverSlot = 0;
        m_hoverDimensions.clear();
        update();
    }
}

// ── Painting ────────────────────────────────────────────────────────────────

void SectionGeometryCanvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette &pal = palette();
    p.fillRect(rect(), pal.color(QPalette::Base));

    // Grid, with labels along the bottom and left edges; up and down its own when exaggerated.
    const double step = gridStep();
    const double stepY = gridStepY();
    const QPointF lo = mapToModel(QPointF(0.0, height()));
    const QPointF hi = mapToModel(QPointF(width(), 0.0));
    QColor minor = pal.color(QPalette::Mid);
    minor.setAlphaF(0.35);
    const QColor axis = pal.color(QPalette::Mid);
    const QColor labelInk = pal.color(QPalette::PlaceholderText);
    const QFontMetricsF fm(font());
    const double stepPx = step * m_pixelsPerUnit;
    const double stepYPx = stepY * m_pixelsPerUnit * m_verticalExaggeration;
    // Label every line, or every few when the labels would touch.
    const long long labelEveryX = std::max(
        1LL, std::llround(std::ceil((fm.horizontalAdvance(gridLabel(-8.88888 * step, step)) + 8.0) /
                                    stepPx)));
    const long long labelEveryY =
        std::max(1LL, std::llround(std::ceil(1.5 * fm.height() / stepYPx)));
    for (long long k = std::llround(std::ceil(lo.x() / step)); k * step <= hi.x(); ++k) {
        const double x = mapFromModel({k * step, 0.0}).x();
        p.setPen(QPen(k == 0 ? axis : minor, 1.0));
        p.drawLine(QPointF(x, 0.0), QPointF(x, height()));
        if (k % labelEveryX == 0) {
            p.setPen(labelInk);
            p.drawText(QPointF(x + 2.0, height() - 4.0), gridLabel(k * step, step));
        }
    }
    for (long long k = std::llround(std::ceil(lo.y() / stepY)); k * stepY <= hi.y(); ++k) {
        const double y = mapFromModel({0.0, k * stepY}).y();
        p.setPen(QPen(k == 0 ? axis : minor, 1.0));
        p.drawLine(QPointF(0.0, y), QPointF(width(), y));
        if (k % labelEveryY == 0) {
            p.setPen(labelInk);
            p.drawText(QPointF(4.0, y - 3.0), gridLabel(k * stepY, stepY));
        }
    }
    // A drawing taller than true says so, as the Section View does.
    if (m_verticalExaggeration > 1.0) {
        const QString note =
            tr("vertical exaggeration V:H %1:1").arg(m_verticalExaggeration, 0, 'g', 3);
        const double w = fm.horizontalAdvance(note);
        const QRectF box(width() - w - 10.0, 4.0, w + 6.0, fm.height() + 2.0);
        QColor back = pal.color(QPalette::Base);
        back.setAlphaF(0.85);
        p.fillRect(box, back);
        p.setPen(labelInk);
        p.drawText(box, Qt::AlignCenter, note);
    }

    if (m_parametric) {
        paintParametric_(p);
        if (hasFocus()) {
            p.setPen(QPen(pal.color(QPalette::Highlight), 1.0));
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5));
        }
        return;
    }

    const QVector<sg::SectionVertex> vs =
        m_points ? m_points->vertices() : QVector<sg::SectionVertex>{};
    const QVector<sg::SectionVertex> bs =
        m_points ? m_points->boundary() : QVector<sg::SectionVertex>{};
    const int n = int(vs.size());
    const int nb = int(bs.size());
    if (nb == 0) {
        p.setPen(pal.color(QPalette::PlaceholderText));
        p.drawText(rect(), Qt::AlignCenter, tr("No vertices"));
        return;
    }

    // Boundary path in pixels.
    QPainterPath outline;
    QVector<QPolygonF> elements(nb);
    for (int i = 0; i < nb; ++i) {
        const sg::SectionVertex &a = bs[i];
        const sg::SectionVertex &b = bs[(i + 1) % nb];
        QPolygonF &poly = elements[i];
        for (const QPointF &q : sg::sampleElement(a, b))
            poly << mapFromModel(q);
        poly << mapFromModel({b.x, b.y});
        if (i == 0)
            outline.moveTo(poly.first());
        for (int k = 1; k < poly.size(); ++k)
            outline.lineTo(poly[k]);
    }
    outline.closeSubpath();

    if (nb >= 3) {
        p.fillPath(outline, diagramFillColor(DiagramRole::Conduit, pal));
        paintWater_(p, outline);
    }

    // Markers (a transect's banks): dashed upright lines, named along the top; the first half of
    // them to the left of their lines, the rest to the right, so a pair that meets stays legible.
    const QVector<SectionPoints::Marker> ms = m_points->markers();
    const bool markerDragged = m_drag == Drag::Marker && m_dragMoved;
    for (int i = 0; i < ms.size(); ++i) {
        const double x = mapFromModel({ms[i].x, 0.0}).x();
        const bool hot = (markerDragged && i == m_dragIndex) ||
                         (!markerDragged && m_hoverMarker >= 0 && m_hoverMarker < ms.size() &&
                          ms[i].x == ms[m_hoverMarker].x);
        p.setPen(QPen(hot ? pal.color(QPalette::Highlight)
                          : diagramStrokeColor(DiagramRole::Accent, pal),
                      hot ? 2.0 : 1.2, Qt::DashLine));
        p.drawLine(QPointF(x, 0.0), QPointF(x, height()));
        const double w = fm.horizontalAdvance(ms[i].label);
        const double at = i < ms.size() / 2 ? x - 4.0 - w : x + 4.0;
        p.setPen(hot ? pal.color(QPalette::WindowText) : labelInk);
        p.drawText(
            QPointF(std::clamp(at, 2.0, std::max(2.0, width() - w - 2.0)), fm.ascent() + 4.0),
            ms[i].label);
    }

    // Boundary stroke; an open section's closing element is its free top, drawn dashed. A
    // boundary the engine refuses is drawn in the error color: the two crossing segments when it
    // names them, the whole outline otherwise.
    const bool open = m_points->isOpen();
    const sg::SectionValidation &verdict = m_points->validation();
    const bool crossing = verdict.code == kSelfIntersecting && verdict.element >= 0;
    const bool allBad = !verdict.ok() && !crossing;
    QPen wall(diagramStrokeColor(DiagramRole::Conduit, pal), 1.6);
    wall.setJoinStyle(Qt::RoundJoin);
    QPen bad(ui::ThemeManager::instance()->colors().error, 2.4);
    bad.setJoinStyle(Qt::RoundJoin);
    bad.setCapStyle(Qt::RoundCap);
    p.setBrush(Qt::NoBrush);
    for (int i = 0; i < nb; ++i) {
        const bool flagged = allBad || (crossing && (i == verdict.element || i == verdict.partner));
        if (open && i == nb - 1) {
            QPen top(flagged ? bad.color() : pal.color(QPalette::Mid), 1.0, Qt::DashLine);
            p.setPen(top);
        } else {
            p.setPen(flagged ? bad : wall);
        }
        p.drawPolyline(elements[i]);
    }

    // Dimension lines, as the Section View draws them.
    {
        const QFontMetricsF dimMetrics(font());
        p.setFont(font());
        for (const DiagramDim &d : sectionDimensions(bs, open, m_points->scale(), m_units))
            paintDiagramDimension(p, mapFromModel(d.from), mapFromModel(d.to), d.text,
                                  d.pixelOffset, d.accent, pal, dimMetrics);
    }

    // Snap guides while a vertex is dragged.
    if (m_drag == Drag::Vertex && m_dragMoved) {
        QPen guide(pal.color(QPalette::Highlight), 1.0, Qt::DashLine);
        p.setPen(guide);
        const QPointF at = mapFromModel(m_lastSnap.point);
        if (m_lastSnap.alignedXWith >= 0) {
            const sg::SectionVertex &o = vs[m_lastSnap.alignedXWith];
            p.drawLine(at, mapFromModel({o.x, o.y}));
        }
        if (m_lastSnap.alignedYWith >= 0) {
            const sg::SectionVertex &o = vs[m_lastSnap.alignedYWith];
            p.drawLine(at, mapFromModel({o.x, o.y}));
        }
        if (m_lastSnap.angleFrom >= 0) {
            const sg::SectionVertex &o = vs[m_lastSnap.angleFrom];
            p.drawLine(at, mapFromModel({o.x, o.y}));
        }
    }

    // Arc handles, then vertex handles on top.
    const QColor handleFill = pal.color(QPalette::Base);
    const QColor highlight = pal.color(QPalette::Highlight);
    for (int i = 0; !m_readOnly && m_points->hasArcs() && i < m_points->editableElements(); ++i) {
        const QPointF c = mapFromModel(sg::elementMidpoint(vs[i], vs[(i + 1) % n]));
        const bool hot = i == m_hoverArc || (m_drag == Drag::Arc && i == m_dragIndex);
        p.setPen(QPen(diagramStrokeColor(DiagramRole::Accent, pal), 1.2));
        p.setBrush(hot ? highlight : handleFill);
        p.drawEllipse(c, kArcHandleRadiusPx, kArcHandleRadiusPx);
    }
    const double h = 0.5 * kVertexHandlePx;
    for (int i = 0; i < n; ++i) {
        const QPointF c = mapFromModel({vs[i].x, vs[i].y});
        if (m_readOnly) {
            p.setPen(Qt::NoPen);
            p.setBrush(diagramStrokeColor(DiagramRole::Conduit, pal));
            p.drawEllipse(c, kVertexDotRadiusPx, kVertexDotRadiusPx);
            continue;
        }
        const bool selected = m_selection.contains(i);
        p.setPen(QPen(i == m_hoverVertex ? highlight : pal.color(QPalette::WindowText), 1.2));
        p.setBrush(selected ? highlight : handleFill);
        p.drawRect(QRectF(c.x() - h, c.y() - h, kVertexHandlePx, kVertexHandlePx));
    }

    // The source's dimension handles: a diamond at each, filled while hovered or dragged, and
    // the name and value of those under the pointer, or of the one dragged, beside it.
    const QVector<SectionPoints::Dimension> ds =
        m_readOnly ? QVector<SectionPoints::Dimension>{} : m_points->dimensions();
    const QVector<int> named = m_drag == Drag::SourceDimension && m_dragMoved
                                   ? QVector<int>{m_dragIndex}
                                   : m_hoverDimensions;
    const QPointF namedAt = named.isEmpty() ? QPointF() : ds.value(named.first()).at;
    const double r = 0.5 * kDimensionHandlePx;
    for (const SectionPoints::Dimension &d : ds) {
        const QPointF c = mapFromModel(d.at);
        p.setPen(QPen(diagramStrokeColor(DiagramRole::Accent, pal), 1.2));
        p.setBrush(!named.isEmpty() && d.at == namedAt ? highlight : handleFill);
        p.drawPolygon(QPolygonF({c + QPointF(0.0, -r), c + QPointF(r, 0.0), c + QPointF(0.0, r),
                                 c + QPointF(-r, 0.0)}));
    }
    if (!named.isEmpty()) {
        QStringList labels;
        for (const int i : named)
            labels << ds.value(i).label;
        const QString text = labels.join(QStringLiteral(" \u00b7 "));
        const QPointF c = mapFromModel(namedAt);
        const double w = fm.horizontalAdvance(text);
        const QPointF at(std::clamp(c.x() + r + 4.0, 2.0, std::max(2.0, width() - w - 2.0)),
                         std::clamp(c.y() - r - 4.0, fm.ascent() + 2.0, height() - 2.0));
        QColor back = pal.color(QPalette::Base);
        back.setAlphaF(0.85);
        p.fillRect(QRectF(at.x() - 2.0, at.y() - fm.ascent() - 1.0, w + 4.0, fm.height() + 2.0),
                   back);
        p.setPen(pal.color(QPalette::WindowText));
        p.drawText(at, text);
    }

    if (hasFocus()) {
        p.setPen(QPen(highlight, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5));
    }
}

void SectionGeometryCanvas::paintWater_(QPainter &p, const QPainterPath &outline)
{
    const double level = waterLevel();
    if (!std::isfinite(level))
        return;
    const QPalette &pal = palette();
    const double y = mapFromModel({0.0, level}).y();
    QPainterPath below;
    below.addRect(QRectF(QPointF(0.0, y), QPointF(width(), height())));
    p.fillPath(outline.intersected(below), diagramFillColor(DiagramRole::Water, pal));
    // The surface, only where it is inside the section.
    p.save();
    p.setClipPath(outline);
    p.setPen(QPen(diagramStrokeColor(DiagramRole::Accent, pal), 1.2));
    p.drawLine(QPointF(0.0, y), QPointF(width(), y));
    p.restore();
}

void SectionGeometryCanvas::paintParametric_(QPainter &p)
{
    const QPalette &pal = palette();
    const QVector<sg::SectionVertex> vs = outlineBoundary(m_parametric->outline());
    if (vs.size() < 3) {
        p.setPen(pal.color(QPalette::PlaceholderText));
        p.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, m_parametric->validation().message);
        return;
    }
    QPen wall(diagramStrokeColor(DiagramRole::Conduit, pal), 1.6);
    wall.setJoinStyle(Qt::RoundJoin);
    // A filled pipe's fill, below the flow area.
    if (const QPolygonF fill = m_parametric->fill(); !fill.isEmpty()) {
        QPolygonF px;
        for (const QPointF &q : fill)
            px << mapFromModel(q);
        p.setPen(wall);
        p.setBrush(diagramFillColor(DiagramRole::Soil, pal));
        p.drawPolygon(px);
    }
    QPolygonF walls; // the left wall down, the bed, the right wall up; the top closes it
    for (const sg::SectionVertex &v : vs)
        walls << mapFromModel({v.x, v.y});
    QPainterPath outline;
    outline.addPolygon(walls);
    outline.closeSubpath();
    p.fillPath(outline, diagramFillColor(DiagramRole::Conduit, pal));
    paintWater_(p, outline);

    p.setBrush(Qt::NoBrush);
    p.setPen(wall);
    p.drawPolyline(walls);
    // An open channel's top is its free surface at the full depth, drawn dashed.
    p.setPen(m_parametric->isOpen() ? QPen(pal.color(QPalette::Mid), 1.0, Qt::DashLine) : wall);
    p.drawLine(walls.last(), walls.first());

    // The dimension the dragged handle, or else the focused box, sets is accented.
    const int accent = m_drag == Drag::Dimension && m_dragMoved ? m_dragIndex : m_accentSlot;
    QVector<DiagramDim> dims = sectionDimensions(vs, m_parametric->isOpen(), 1.0, m_units);
    accentSlotDimension(dims, m_parametric->shape(), m_parametric->geometry(), accent);
    const QFontMetricsF dimMetrics(font());
    p.setFont(font());
    for (const DiagramDim &d : std::as_const(dims))
        paintDiagramDimension(p, mapFromModel(d.from), mapFromModel(d.to), d.text, d.pixelOffset,
                              d.accent, pal, dimMetrics);

    // A diamond on each dimension handle, filled while hovered, dragged or accented.
    if (m_readOnly)
        return;
    const double r = 0.5 * kDimensionHandlePx;
    for (const XsectDimensionHandle &h : dimensionHandles_()) {
        const QPointF c = mapFromModel(h.anchor);
        const bool hot = h.slot == m_hoverSlot || h.slot == accent ||
                         (m_drag == Drag::Dimension && h.slot == m_dragIndex);
        p.setPen(QPen(diagramStrokeColor(DiagramRole::Accent, pal), 1.2));
        p.setBrush(pal.color(hot ? QPalette::Highlight : QPalette::Base));
        p.drawPolygon(QPolygonF({c + QPointF(0.0, -r), c + QPointF(r, 0.0), c + QPointF(0.0, r),
                                 c + QPointF(-r, 0.0)}));
    }
}

} // namespace openswmmvis::sectionview
