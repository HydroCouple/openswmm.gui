/**
 * @file      shapepoints.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 Phase 5d-2c — a SHAPE curve's points as the boundary the section geometry
 *            canvas edits.
 *
 * A CUSTOM conduit's section is its shape curve (depth / full depth against width / full depth) at
 * the conduit's full depth. The drawing is in the curve's own units with the full depth as its
 * scale: point i stands at (width / 2, depth) on the right wall and is mirrored on the left, so a
 * dragged point reads back exactly. The outline is the section as the engine reads the curve: a
 * point of width 0 at the invert when the curve starts above it, depths cut at 1, the last width
 * held to the crown. Depths stay in order and within [0, 1], widths at or above 0, and a curve
 * keeps two points. The engine's values come from the curve as the engine reads it.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONVIEW_SHAPEPOINTS_H
#define OPENSWMMVIS_SECTIONVIEW_SHAPEPOINTS_H

#include "ui/sectionview/sectionpoints.h"
#include "ui/sectionview/xsectsampler.h"

#include <QPointer>

namespace openswmmvis::curve
{
class CurveProvider;
}

namespace openswmmvis::sectionview
{

/*! \brief SHAPE curve \p curve's points (borrowed) as the boundary the canvas edits, at a conduit's
 *  full depth, each edit one undo step of the curve. */
class ShapePoints : public SectionPoints
{
    Q_OBJECT

public:
    /** @param fullDepth The conduit's full depth (its geom1). @param si True for meters (SI),
     *  false for feet. */
    ShapePoints(curve::CurveProvider *curve, double fullDepth, bool si, QObject *parent = nullptr);

    curve::CurveProvider *curve() const noexcept { return m_curve; }
    /** @brief The conduit's full depth (its geom1): the drawing's scale. */
    void setFullDepth(double depth);

    QVector<sectiongeometry::SectionVertex> vertices() const override;
    /** @return The section as the engine reads the curve, right wall up, left wall down. */
    QVector<sectiongeometry::SectionVertex> boundary() const override;
    bool isOpen() const override { return false; }
    int editableElements() const override;
    double scale() const override { return m_depth; }

    void setVertexLive(int i, const QPointF &at) override;
    QUndoCommand *moveCommand(int i, const QPointF &from, const QPointF &to) override;
    QUndoCommand *nudgeCommand(const QVector<int> &indices, const QPointF &by) override;
    QUndoCommand *insertCommand(int element, const QPointF &at) override;
    QUndoCommand *deleteCommand(const QVector<int> &indices) override;

    const sectiongeometry::SectionValidation &validation() const override { return m_validation; }
    bool fullProperties(sectiongeometry::SectionFullProperties *out) const override;
    bool propertiesAtDepth(double depth,
                           sectiongeometry::SectionDepthProperties *out) const override;

private:
    /*! Build the engine's section again, and announce it. */
    void recompute_();

    QPointer<curve::CurveProvider> m_curve;
    double m_depth = 0.0;
    bool m_si = false;
    XsectSampler m_sampler;
    sectiongeometry::SectionValidation m_validation;
};

} // namespace openswmmvis::sectionview

#endif // OPENSWMMVIS_SECTIONVIEW_SHAPEPOINTS_H
