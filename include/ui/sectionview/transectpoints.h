/**
 * @file      transectpoints.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 Phase 5d-2b — a transect's stations as the boundary the section geometry
 *            canvas edits.
 *
 * The drawing shows the section the engine builds: each station times the transect's station
 * multiplier (0 meaning 1) across, its elevation up, open at the top. Stations stay in order: a
 * dragged one is held between its neighbors, a vertex is added only between two stations, and a
 * transect keeps at least two. The engine's values come from the transect as the engine reads
 * it, roughness and banks included.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONVIEW_TRANSECTPOINTS_H
#define OPENSWMMVIS_SECTIONVIEW_TRANSECTPOINTS_H

#include "ui/sectionview/sectionpoints.h"
#include "ui/sectionview/xsectsampler.h"

#include <QPointer>

namespace openswmmvis::transect
{
class TransectProvider;
}

namespace openswmmvis::sectionview
{

/*! \brief The engine's section for transect \p transect: its stations and banks times its station
 *  multiplier, 0 meaning 1, as the engine reads the transect. */
XsectSampler transectSectionSampler(const transect::TransectProvider &transect, bool si);

/*! \brief Transect \p transect's stations (borrowed) as the boundary the canvas edits, with the
 *  transect's own undo commands. */
class TransectPoints : public SectionPoints
{
    Q_OBJECT

public:
    /** @param si True for meters (SI), false for feet. */
    explicit TransectPoints(transect::TransectProvider *transect, bool si,
                            QObject *parent = nullptr);

    transect::TransectProvider *transect() const noexcept { return m_transect; }
    /** @return The station multiplier the drawing applies (0 read as 1). */
    double stationScale() const;

    QVector<sectiongeometry::SectionVertex> vertices() const override;
    bool isOpen() const override { return true; }
    int editableElements() const override;

    void setVertexLive(int i, const QPointF &at) override;
    QUndoCommand *moveCommand(int i, const QPointF &from, const QPointF &to) override;
    QUndoCommand *nudgeCommand(const QVector<int> &indices, const QPointF &by) override;
    QUndoCommand *insertCommand(int element, const QPointF &at) override;
    QUndoCommand *deleteCommand(const QVector<int> &indices) override;
    /** @return The left and right banks, where the engine reads them. */
    QVector<Marker> markers() const override;
    /** @brief A bank dragged lands on the nearest station (the engine splits off an overbank only
     *  at a bank on a station) and stops at the other bank. */
    void setMarkerLive(int i, double x) override;
    void restoreMarker(int i, double value) override;
    QUndoCommand *markerCommand(int i, double from) override;

    const sectiongeometry::SectionValidation &validation() const override { return m_validation; }
    bool fullProperties(sectiongeometry::SectionFullProperties *out) const override;
    bool propertiesAtDepth(double depth,
                           sectiongeometry::SectionDepthProperties *out) const override;

private:
    /*! Build the engine's section again, and announce it. */
    void recompute_();

    QPointer<transect::TransectProvider> m_transect;
    bool m_si = false;
    // A vertex drag remembers the station it began at, as (station, elevation), so Esc and the
    // undo step give it back exactly: the drawing's x divided by the multiplier can differ from
    // it in the last bit.
    int m_liveIndex = -1;
    QPointF m_liveFrom; ///< Vertex m_liveIndex before the drag.
    QPointF m_liveAt;   ///< Where the last live move left it.
    XsectSampler m_sampler;
    sectiongeometry::SectionValidation m_validation;
};

} // namespace openswmmvis::sectionview

#endif // OPENSWMMVIS_SECTIONVIEW_TRANSECTPOINTS_H
