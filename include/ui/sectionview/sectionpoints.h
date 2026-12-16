/**
 * @file      sectionpoints.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 Phase 5d-2 — the boundary the section geometry canvas edits, whatever it
 *            is drawn from.
 *
 * The canvas's vertex tools (drag with snapping, Esc, double-click insert, Delete, arrow keys,
 * the selection shared with a table) work on a SectionPoints: a POLYGON curve through
 * PolygonPoints, and later a transect or a shape curve through their own adapters. Each source
 * keeps its own rules (a transect's stations stay in order) and makes its own undo commands; the
 * canvas only asks.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONVIEW_SECTIONPOINTS_H
#define OPENSWMMVIS_SECTIONVIEW_SECTIONPOINTS_H

#include "sectiongeometry/sectiongeometryprovider.h"

#include <QPointF>
#include <QPointer>
#include <QString>
#include <QVector>
#include <Qt>

class QUndoCommand;

namespace openswmmvis::sectionview
{

/*! \brief The boundary the canvas edits, in the drawing's coordinates: x across, y up, in the
 *  section's units before scale(). */
class SectionPoints : public sectiongeometry::SectionSource
{
    Q_OBJECT

public:
    using SectionSource::SectionSource;

    /*! \brief A line the canvas draws upright across the drawing and lets the user drag sideways,
     *  such as a transect's bank station. */
    struct Marker {
        double x = 0.0;     ///< Across, in the drawing's coordinates.
        double value = 0.0; ///< In the source's own terms, as restoreMarker() and markerCommand()
                            ///< take it back.
        QString label;
    };

    /*! \brief A handle the canvas draws on the boundary and lets the user drag along one axis to
     *  set one of the source's dimensions, such as a street's curb height. */
    struct Dimension {
        QPointF at;                          ///< Where it sits, in the drawing's coordinates.
        Qt::Orientation axis = Qt::Vertical; ///< The way it is dragged.
        double value = 0.0; ///< In the source's own terms, as restoreDimension() and
                            ///< dimensionCommand() take it back.
        QString label;      ///< Its name and value, as the canvas shows them.
    };

    /** @brief The vertices the canvas edits; vertex i is row i of the host's table. */
    virtual QVector<sectiongeometry::SectionVertex> vertices() const = 0;
    /** @brief The boundary drawn and filled: the vertices, unless the source draws more (a shape
     *  curve's mirrored wall). Its closing element is the open top when isOpen(). */
    virtual QVector<sectiongeometry::SectionVertex> boundary() const { return vertices(); }
    /** @return True when the boundary's closing element is the section's open top. */
    virtual bool isOpen() const = 0;
    /** @return Elements that take a new vertex: element i runs from vertex i to vertex i + 1 (the
     *  last one back to vertex 0 when the vertices close the boundary). */
    virtual int editableElements() const = 0;
    /** @return True when an element can be an arc: round handles and bulge commands. */
    virtual bool hasArcs() const { return false; }
    /** @return The engine's scale: the water stands at the lowest point plus depth / scale(). */
    virtual double scale() const { return 1.0; }
    /** @return True while the engine has a section, so the water can be drawn. */
    virtual bool hasSection() const { return validation().ok(); }
    /** @return The markers, in order across; none unless the source has some. Lines that meet
     *  are told apart by the way a drag leads: to the right takes the last of them. */
    virtual QVector<Marker> markers() const { return {}; }
    /** @return The dimension handles; none unless the source has some. Handles at one point are
     *  told apart by the way a drag leads: across takes a horizontal one, up or down a vertical
     *  one. */
    virtual QVector<Dimension> dimensions() const { return {}; }

    /** @brief Move vertex \p i to \p at while dragging, with no undo step; the source may hold
     *  it within its rules. */
    virtual void setVertexLive(int i, const QPointF &at) = 0;
    /** @brief Bend element \p i to \p bulge while dragging (sources with arcs). */
    virtual void setBulgeLive(int i, double bulge);
    /** @brief Move marker \p i toward \p x (drawing coordinates) while dragging, with no undo
     *  step; the source may snap or hold it within its rules. */
    virtual void setMarkerLive(int i, double x);
    /** @brief Put marker \p i back at \p value (its Marker::value when the drag began), with no
     *  undo step. */
    virtual void restoreMarker(int i, double value);
    /** @brief Move dimension handle \p i toward \p at (drawing coordinates) while dragging, with
     *  no undo step; the source holds the dimension within its rules. */
    virtual void setDimensionLive(int i, const QPointF &at);
    /** @brief Put dimension \p i back at \p value (its Dimension::value when the drag began),
     *  with no undo step. */
    virtual void restoreDimension(int i, double value);

    // Undo commands for the canvas to push, or null when the source refuses the edit.

    /** @brief Vertex \p i moved from \p from to \p to (it is at \p to already). */
    virtual QUndoCommand *moveCommand(int i, const QPointF &from, const QPointF &to) = 0;
    /** @brief The vertices at \p indices moved by \p by. */
    virtual QUndoCommand *nudgeCommand(const QVector<int> &indices, const QPointF &by) = 0;
    /** @brief A vertex added on element \p element near \p at, as vertex element + 1. */
    virtual QUndoCommand *insertCommand(int element, const QPointF &at) = 0;
    /** @brief The vertices at \p indices removed. */
    virtual QUndoCommand *deleteCommand(const QVector<int> &indices) = 0;
    /** @brief Element \p i bent from \p from to \p to (it may be at \p to already). */
    virtual QUndoCommand *bulgeCommand(int i, double from, double to);
    /** @brief Marker \p i moved from \p from (its Marker::value) to where it is now. */
    virtual QUndoCommand *markerCommand(int i, double from);
    /** @brief Dimension \p i changed from \p from (its Dimension::value) to what it is now. */
    virtual QUndoCommand *dimensionCommand(int i, double from);

signals:
    /** @brief A vertex moved or the drawing changed. */
    void pointsChanged();
    /** @brief Vertices were added or removed: indices moved. */
    void pointsRestructured();
};

/*! \brief A POLYGON curve's boundary (SectionGeometryProvider, borrowed), edited with its own
 *  undo commands. */
class PolygonPoints : public SectionPoints
{
    Q_OBJECT

public:
    explicit PolygonPoints(sectiongeometry::SectionGeometryProvider *provider,
                           QObject *parent = nullptr);

    sectiongeometry::SectionGeometryProvider *provider() const noexcept { return m_provider; }

    QVector<sectiongeometry::SectionVertex> vertices() const override;
    bool isOpen() const override;
    int editableElements() const override;
    bool hasArcs() const override { return true; }
    double scale() const override;
    bool hasSection() const override;

    void setVertexLive(int i, const QPointF &at) override;
    void setBulgeLive(int i, double bulge) override;
    QUndoCommand *moveCommand(int i, const QPointF &from, const QPointF &to) override;
    QUndoCommand *nudgeCommand(const QVector<int> &indices, const QPointF &by) override;
    QUndoCommand *insertCommand(int element, const QPointF &at) override;
    QUndoCommand *deleteCommand(const QVector<int> &indices) override;
    QUndoCommand *bulgeCommand(int i, double from, double to) override;

    const sectiongeometry::SectionValidation &validation() const override;
    bool fullProperties(sectiongeometry::SectionFullProperties *out) const override;
    bool propertiesAtDepth(double depth,
                           sectiongeometry::SectionDepthProperties *out) const override;

private:
    QPointer<sectiongeometry::SectionGeometryProvider> m_provider;
};

} // namespace openswmmvis::sectionview

#endif // OPENSWMMVIS_SECTIONVIEW_SECTIONPOINTS_H
