/**
 * @file      sectiongeometrycanvas.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — the section geometry editor's canvas.
 *
 * An equal-aspect view of one SectionGeometryProvider's boundary in the curve's own coordinates
 * (what the vertex table shows), with a labeled grid, the water below the depth scrubber, a square
 * handle on every vertex and a round handle halfway along every element. Any other boundary (a
 * transect, a shape curve) is edited the same way through its SectionPoints adapter, with its own
 * rules and undo commands, and without round handles when its elements cannot be arcs.
 *
 * - Drag a vertex to move it (Shift: Y only, Ctrl: X only, Alt: no snapping, Esc cancels); the
 *   move is one undo step on release.
 * - Drag a round handle to bend the element into an arc; double-click it to straighten it.
 * - Double-click an element elsewhere to insert a vertex there; an arc is split so its shape stays.
 * - Click selects a vertex, Ctrl/Cmd+click toggles it; Delete removes the selection; the arrow
 *   keys move it by one grid step.
 * - Scroll to zoom, hold the middle button to pan, double-click it to zoom to extents. The view
 *   is not re-fitted when the boundary changes, so the picture stays put while editing.
 *
 * Dimension lines give the section's overall height and width and its bed width, drawn as the
 * Section View draws them. A boundary the engine refuses is drawn in the theme's error color:
 * the two crossing segments when they cross, the whole outline otherwise.
 *
 * With an undo stack set, each edit is one command on it; without one, edits go straight to the
 * provider. Nothing is computed here that the engine computes: the water level comes from the
 * depth the host passes in.
 *
 * A parametric shape (ParametricSection) is shown instead of a provider with its engine outline,
 * the water and the same dimension lines, and no vertices to edit: a diamond handle sits on each
 * dimension the shape has (xsectDimensionHandles). Dragging one reports the value where it is
 * (dimensionDragged; Esc reports the start again) and its end (dimensionDragFinished); the host
 * sets the value. A filled pipe is drawn from its own invert, with its fill.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONVIEW_SECTIONGEOMETRYCANVAS_H
#define OPENSWMMVIS_SECTIONVIEW_SECTIONGEOMETRYCANVAS_H

#include "ui/sectionview/sectiondiagram.h"
#include "ui/sectionview/sectiongeometrysnap.h"
#include "ui/sectionview/xsectdimensionhandles.h"

#include <QPointF>
#include <QPointer>
#include <QPolygonF>
#include <QVector>
#include <QWidget>

#include <array>
#include <memory>
#include <utility>

class QItemSelectionModel;
class QUndoCommand;
class QUndoStack;

namespace openswmmvis::sectiongeometry
{
class SectionGeometryProvider;
}

namespace openswmmvis::sectionview
{

class ParametricSection;
class PolygonPoints;
class SectionPoints;

/*! \brief The canvas's dimension lines for a boundary, in the curve's coordinates: overall height
 *  (left), overall width (top) and, when the lowest part of the boundary is a straight horizontal
 *  segment narrower than the section, its bed width (below).
 * @param[in] vertices The boundary.
 * @param[in] open True when the closing segment is the section's open top (never a bed).
 * @param[in] scale The section's scale; the text gives the scaled size.
 * @param[in] units Length unit appended to the text, e.g. "m"; empty for none.
 * @return Dimensions with text such as "1.2 m" (4 significant digits); none for an empty or
 *         degenerate boundary. */
QVector<DiagramDim> sectionDimensions(const QVector<sectiongeometry::SectionVertex> &vertices,
                                      bool open, double scale, const QString &units);

/*! \brief A parametric section's engine outline (right half bottom to top, then left half top to
 *  bottom, as XsectSampler::outline() gives it) as a boundary of straight elements whose closing
 *  element is the top: the left half first, then the right half.
 * @param[in] outline The outline, x across the centerline, y up from the invert.
 * @return The boundary; empty for an empty outline. */
QVector<sectiongeometry::SectionVertex> outlineBoundary(const QPolygonF &outline);

/*! \brief Accent the dimension line in \p dims (from sectionDimensions of a parametric section's
 *  outline) that shows geometry value \p slot of \p shape at \p geom: the height for the depth,
 *  the width for a width handle, a trapezoid's bed for its bottom width; none for another slot. */
void accentSlotDimension(QVector<DiagramDim> &dims, int shape, const std::array<double, 4> &geom,
                         int slot);

class SectionGeometryCanvas : public QWidget
{
    Q_OBJECT

public:
    explicit SectionGeometryCanvas(QWidget *parent = nullptr);
    ~SectionGeometryCanvas() override;

    /** @brief Show \p provider (borrowed; null shows nothing), clear the selection and zoom to
     *  its extents. */
    void setProvider(sectiongeometry::SectionGeometryProvider *provider);
    sectiongeometry::SectionGeometryProvider *provider() const noexcept;
    /** @brief Edit \p points (borrowed; null shows nothing): a transect or shape curve through
     *  its adapter. Clears the selection and zooms to what is drawn. */
    void setPoints(SectionPoints *points);
    /** @return The boundary being edited: the adapter of a provider set with setProvider(). */
    SectionPoints *points() const noexcept;
    /** @brief Show \p section (borrowed; null shows nothing) in place of a provider: its engine
     *  outline, the water and the dimensions, with nothing to edit; zoom to its extents. */
    void setParametricSection(ParametricSection *section);
    ParametricSection *parametricSection() const noexcept;
    /** @brief Push edits on \p stack (borrowed; null edits the provider directly). */
    void setUndoStack(QUndoStack *stack);
    /** @brief Show the section without letting it be edited: the vertices are drawn as points, no
     *  handle is drawn or picked, and no gesture or key changes the source or the selection;
     *  zoom, pan and fit still work. Turning it on drops the selection. */
    void setReadOnly(bool on);
    bool isReadOnly() const noexcept { return m_readOnly; }

    /** @brief Fill the section with water to \p depth, in the engine's section units (measured
     *  from the lowest point, scale applied). A negative or non-finite depth hides the water. */
    void setWaterDepth(double depth);
    double waterDepth() const noexcept { return m_waterDepth; }
    /** @return The water surface in the curve's coordinates, or NaN when no water is shown. */
    double waterLevel() const;

    QVector<int> selectedVertices() const { return m_selection; }
    /** @brief Select \p indices (out-of-range ones are dropped). */
    void setSelectedVertices(QVector<int> indices);
    /** @brief Share the selection with \p selection (borrowed; null keeps the canvas's own), as a
     *  second view of a vertex table: row i of its model is vertex i. A row with any cell
     *  selected is a selected vertex; vertices picked here select their whole rows, and the last
     *  one becomes the current row, so a table on the same model scrolls to it. */
    void setSelectionModel(QItemSelectionModel *selection);

    /** @brief Length unit for the dimension text, e.g. "m"; empty for none. */
    void setUnitsSuffix(const QString &suffix);

    /** @brief Accent the handle and dimension line of a parametric section's geometry value
     *  \p slot (1 to 4), for example while its box has the focus; 0 accents none. */
    void setAccentedSlot(int slot);
    int accentedSlot() const noexcept { return m_accentSlot; }

    void setSnapToGrid(bool on) { m_snap.grid = on; }
    void setSnapToVertices(bool on) { m_snap.vertices = on; }
    void setSnapToAngles(bool on) { m_snap.angles = on; }

    /** @return Grid spacing across in model units at the current zoom (1, 2 or 5 times a power
     *  of 10). */
    double gridStep() const;
    /** @return Grid spacing up and down: gridStep() unless the drawing is exaggerated. */
    double gridStepY() const;
    /** @return Screen pixels per model unit across at the current zoom; up and down it is this
     *  times verticalExaggeration(). */
    double pixelsPerUnit() const noexcept { return m_pixelsPerUnit; }
    /** @return How many times taller than wide the drawing is drawn (V:H): 1 for true shape.
     *  A flat section (a street, a wide channel) is drawn taller, by a conventional ratio taken
     *  from its own proportions when the view is fitted, and the drawing says so. */
    double verticalExaggeration() const noexcept { return m_verticalExaggeration; }
    /** @brief Draw the section \p ratio times taller than wide (V:H) whatever its proportions, and
     *  fit the view; 0, a negative or a non-finite \p ratio goes back to the automatic one. */
    void setVerticalExaggeration(double ratio);
    QPointF mapToModel(const QPointF &px) const;
    QPointF mapFromModel(const QPointF &model) const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

public slots:
    /** @brief Fit the boundary into the widget. */
    void zoomToExtents();

signals:
    void selectionChanged();
    /** @brief A parametric section's dimension handle for geometry value \p slot is dragged to
     *  where the value is \p value; Esc reports the value the drag started from. The canvas
     *  changes nothing itself: the host sets the value. */
    void dimensionDragged(int slot, double value);
    /** @brief The drag of \p slot's handle ended, started at value \p from. */
    void dimensionDragFinished(int slot, double from);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    enum class Drag { None, Vertex, Arc, Pan, Dimension, Marker, SourceDimension };

    int vertexAt_(const QPointF &px) const;
    int arcHandleAt_(const QPointF &px) const;
    /*! The first and last of the markers whose line is nearest \p px, within reach (the
     *  same one unless lines meet), or (-1, -1). */
    std::pair<int, int> markersAt_(const QPointF &px) const;
    /*! The source's dimension handles at the point of the one nearest \p px, within reach (more
     *  than one where handles share a point), or none. */
    QVector<int> sourceDimensionsAt_(const QPointF &px) const;
    int elementAt_(const QPointF &px) const;
    void zoomBy_(double factor, const QPointF &anchorPx);
    void apply_(QUndoCommand *command);
    void cancelDrag_();
    void insertOnElement_(int element, const QPointF &modelPoint);
    void nudgeSelection_(double dx, double dy);
    void onStructureChanged_();
    /*! Store \p indices as the selection (sorted, unique, in range); repaint and announce. */
    void storeSelection_(QVector<int> indices);
    /*! Take the selection from the shared selection model's rows. */
    void readSelectionModel_();
    /*! Fill \p outline (pixels) with water below the scrubber's level, and draw its surface. */
    void paintWater_(QPainter &p, const QPainterPath &outline);
    /*! Draw the parametric section: outline, water, walls and dimensions. */
    void paintParametric_(QPainter &p);
    /*! The parametric section's dimension handles; none when the engine refuses its values. */
    QVector<XsectDimensionHandle> dimensionHandles_() const;
    /*! Index in \p handles of the one under \p px, or -1. */
    int dimensionHandleAt_(const QVector<XsectDimensionHandle> &handles, const QPointF &px) const;

    QPointer<sectiongeometry::SectionGeometryProvider> m_provider; ///< Shown through m_polygon.
    std::unique_ptr<PolygonPoints> m_polygon; ///< The adapter of a provider set with setProvider.
    QPointer<SectionPoints> m_points;         ///< The boundary edited, whatever its source.
    QPointer<ParametricSection> m_parametric;
    QPointer<QUndoStack> m_undo;
    QVector<int> m_selection; ///< sorted; mirrors m_selectionModel's rows when there is one
    QPointer<QItemSelectionModel> m_selectionModel;
    QMetaObject::Connection m_selectionReset; ///< the selection model's model was reset
    SectionSnapOptions m_snap;
    SectionSnapResult m_lastSnap; ///< Guides shown while a vertex is dragged.

    double m_pixelsPerUnit = 100.0;
    double m_verticalExaggeration = 1.0; ///< V:H, chosen when the view is fitted.
    double m_fitPixelsPerUnit =
        100.0;                  ///< Zoom of the last fit; zooming stays within a range of it.
    QPointF m_center;           ///< Model point at the widget's center.
    bool m_viewTouched = false; ///< Zoomed or panned: a resize no longer re-fits.

    Drag m_drag = Drag::None;
    int m_dragIndex = -1;
    QPointF m_dragStart; ///< Vertex position, or (bulge, 0) for an arc, when the drag began.
    QPointF m_pressPx;
    bool m_dragMoved = false; ///< The pointer left the press point: the drag edits.
    QPointF m_lastMousePx;
    int m_hoverVertex = -1;
    int m_hoverArc = -1;
    int m_hoverMarker = -1;
    std::pair<int, int> m_markerTie{-1, -1}; ///< The markers pressed; see markersAt_().
    QVector<int> m_hoverDimensions;          ///< The source's dimension handles under the pointer.
    QVector<int> m_dimensionTie;             ///< Those pressed; see sourceDimensionsAt_().
    int m_hoverSlot = 0;                ///< The dimension handle under the pointer, by slot.
    std::array<double, 4> m_dragGeom{}; ///< The parametric section's values when a drag began.

    double m_waterDepth = -1.0;
    bool m_readOnly = false;           ///< Shown, not edited: see setReadOnly().
    double m_pinnedExaggeration = 0.0; ///< V:H held by setVerticalExaggeration(); 0 = automatic.
    QString m_units;
    int m_accentSlot = 0;
};

} // namespace openswmmvis::sectionview

#endif // OPENSWMMVIS_SECTIONVIEW_SECTIONGEOMETRYCANVAS_H
