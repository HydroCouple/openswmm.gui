/**
 * @file      streetsection.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 Phase 5d-2d — a street's cross-section as the section geometry canvas draws
 *            it, with a handle on each of its dimensions.
 * The drawing is the street the engine builds (its street transect: from the top of the backing,
 * the curb, the depressed gutter and the road up to the crown, mirrored for a street of two sides,
 * closed by a wall at the crown for one). x runs across from the face of the left curb and y up
 * from the bottom of the curb, in the street's lengths. Each dimension has a handle where it
 * shows: the backing's width and slope at its top, the curb height at the top of the curb, the
 * gutter's width and depression at its outer edge, and the road width and cross slope at the
 * crown. A drag holds a dimension where the street stays one: lengths and slopes 0 or more, the
 * gutter within the road, a curb and a road above 0. The engine's values come from its own street
 * section.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONVIEW_STREETSECTION_H
#define OPENSWMMVIS_SECTIONVIEW_STREETSECTION_H

#include "street/streetprovider.h"
#include "ui/sectionview/sectionpoints.h"
#include "ui/sectionview/xsectsampler.h"

#include <QPointer>

namespace openswmmvis::sectionview
{

/*! \brief Street \p street (borrowed) as the section the canvas draws, its dimensions as handles,
 *  each drag one undo step of the street. */
class StreetSection : public SectionPoints
{
    Q_OBJECT

public:
    /** @param si True for meters (SI), false for feet: the street's lengths. */
    StreetSection(street::StreetProvider *street, bool si, QObject *parent = nullptr);

    street::StreetProvider *street() const noexcept { return m_street; }

    /** @return None: a street is set by its dimensions. */
    QVector<sectiongeometry::SectionVertex> vertices() const override { return {}; }
    /** @return The street the engine builds, left to right; the closing element is the open top. */
    QVector<sectiongeometry::SectionVertex> boundary() const override;
    bool isOpen() const override { return true; }
    int editableElements() const override { return 0; }
    /** @return One handle per dimension the street has, none when the engine refuses it. */
    QVector<Dimension> dimensions() const override;

    void setVertexLive(int, const QPointF &) override {}
    void setDimensionLive(int i, const QPointF &at) override;
    void restoreDimension(int i, double value) override;
    QUndoCommand *moveCommand(int, const QPointF &, const QPointF &) override { return nullptr; }
    QUndoCommand *nudgeCommand(const QVector<int> &, const QPointF &) override { return nullptr; }
    QUndoCommand *insertCommand(int, const QPointF &) override { return nullptr; }
    QUndoCommand *deleteCommand(const QVector<int> &) override { return nullptr; }
    QUndoCommand *dimensionCommand(int i, double from) override;

    const sectiongeometry::SectionValidation &validation() const override { return m_validation; }
    bool fullProperties(sectiongeometry::SectionFullProperties *out) const override;
    bool propertiesAtDepth(double depth,
                           sectiongeometry::SectionDepthProperties *out) const override;

private:
    /*! The dimensions, in the order dimensions() lists those the street has: the two that come
     *  and go last, so a drag never moves the handle it holds to another index. */
    enum class Field {
        BackingWidth,
        CurbHeight,
        GutterWidth,
        GutterDepression,
        RoadWidth,
        BackingSlope,
        CrossSlope
    };
    /*! The dimensions with a handle: the backing's slope only with a backing, the cross slope
     *  only with road beyond the gutter. */
    QVector<Field> fields_() const;
    static QString name_(Field field);
    /*! Build the engine's section again, and announce it. */
    void recompute_();

    QPointer<street::StreetProvider> m_street;
    bool m_si = false;
    XsectSampler m_sampler;
    sectiongeometry::SectionValidation m_validation;
};

} // namespace openswmmvis::sectionview

#endif // OPENSWMMVIS_SECTIONVIEW_STREETSECTION_H
