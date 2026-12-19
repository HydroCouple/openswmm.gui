/**
 * @file      transectpoints.cpp
 * @brief     A transect's stations as the boundary the section geometry canvas edits (issue #15,
 *            Phase 5d-2b).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/transectpoints.h"

#include "transect/transectprovider.h"
#include "transect/transectundocommands.h"

#include <QUndoCommand>

#include <algorithm>
#include <cmath>

namespace openswmmvis::sectionview
{

namespace sg = sectiongeometry;
using transect::TransectPoint;
using transect::TransectProvider;

namespace
{
/*! The station multiplier the engine applies: 0 is read as 1. */
double multiplierOf(const TransectProvider &t)
{
    return t.stationMultiplier() == 0.0 ? 1.0 : t.stationMultiplier();
}

/*! Station \p i of \p t as (station, elevation). */
QPointF pointOf(const TransectProvider &t, int i)
{
    const TransectPoint &p = t.pointAt(i);
    return {p.station, p.elevation};
}

/*! Exactly equal: QPointF's own comparison allows a little. */
bool same(const QPointF &a, const QPointF &b)
{
    return a.x() == b.x() && a.y() == b.y();
}

/*! Every station of a transect at once (arrow keys), as one step. */
class SetStationsCommand : public QUndoCommand
{
public:
    SetStationsCommand(TransectProvider *transect, QVector<TransectPoint> after)
        : QUndoCommand(QObject::tr("Move Stations")), m_transect(transect),
          m_before(transect->points()), m_after(std::move(after))
    {
    }
    void redo() override
    {
        if (m_transect)
            m_transect->setAllPoints(m_after);
    }
    void undo() override
    {
        if (m_transect)
            m_transect->setAllPoints(m_before);
    }

private:
    QPointer<TransectProvider> m_transect;
    QVector<TransectPoint> m_before, m_after;
};
} // namespace

XsectSampler transectSectionSampler(const TransectProvider &transect, bool si)
{
    const double m = multiplierOf(transect);
    QVector<double> stations, elevations;
    for (const TransectPoint &p : transect.points()) {
        stations << p.station * m;
        elevations << p.elevation;
    }
    return XsectSampler::fromTransect(stations, elevations, transect.xLeftBank() * m,
                                      transect.xRightBank() * m, transect.nLeftBank(),
                                      transect.nChannel(), transect.nRightBank(),
                                      transect.meanderFactor(), si);
}

TransectPoints::TransectPoints(TransectProvider *transect, bool si, QObject *parent)
    : SectionPoints(parent), m_transect(transect), m_si(si)
{
    if (m_transect) {
        const auto changed = [this] {
            recompute_();
            emit pointsChanged();
        };
        const auto restructured = [this] {
            recompute_();
            emit pointsRestructured();
        };
        connect(m_transect, &TransectProvider::pointsChanged, this, changed);
        connect(m_transect, &TransectProvider::modifiersChanged, this, changed); // the stretch
        connect(m_transect, &TransectProvider::pointsInserted, this, restructured);
        connect(m_transect, &TransectProvider::pointsRemoved, this, restructured);
        connect(m_transect, &TransectProvider::roughnessChanged, this, &TransectPoints::recompute_);
        connect(m_transect, &TransectProvider::bankStationsChanged, this,
                &TransectPoints::recompute_);
    }
    recompute_();
}

double TransectPoints::stationScale() const
{
    return m_transect ? multiplierOf(*m_transect) : 1.0;
}

QVector<sg::SectionVertex> TransectPoints::vertices() const
{
    QVector<sg::SectionVertex> vs;
    if (!m_transect)
        return vs;
    const double m = multiplierOf(*m_transect);
    vs.reserve(m_transect->pointCount());
    for (const TransectPoint &p : m_transect->points())
        vs.append({p.station * m, p.elevation, 0.0});
    return vs;
}

int TransectPoints::editableElements() const
{
    return m_transect ? std::max(0, m_transect->pointCount() - 1) : 0;
}

void TransectPoints::setVertexLive(int i, const QPointF &at)
{
    if (!m_transect || i < 0 || i >= m_transect->pointCount())
        return;
    const double m = multiplierOf(*m_transect);
    // A drag begins with another vertex, or with this one moved since by something else.
    if (i != m_liveIndex || !same(pointOf(*m_transect, i), m_liveAt)) {
        m_liveIndex = i;
        m_liveFrom = pointOf(*m_transect, i);
    }
    // Back where the drag began (Esc): that station, not its drawing divided by m.
    if (same(at, {m_liveFrom.x() * m, m_liveFrom.y()}))
        m_transect->setPointLive(i, m_liveFrom.x(), m_liveFrom.y());
    else
        m_transect->setPointLive(i, at.x() / m, at.y());
    m_liveAt = pointOf(*m_transect, i);
}

QUndoCommand *TransectPoints::moveCommand(int i, const QPointF &from, const QPointF &to)
{
    if (!m_transect)
        return nullptr;
    const double m = multiplierOf(*m_transect);
    QPointF before(from.x() / m, from.y()), after(to.x() / m, to.y());
    // The drag that ended here: the stations it began and ended at, exactly.
    if (i == m_liveIndex && i < m_transect->pointCount() &&
        same(pointOf(*m_transect, i), m_liveAt) &&
        same(from, {m_liveFrom.x() * m, m_liveFrom.y()}) &&
        same(to, {m_liveAt.x() * m, m_liveAt.y()})) {
        before = m_liveFrom;
        after = m_liveAt;
    }
    m_liveIndex = -1;
    return new transect::MoveStationPointCommand(m_transect, i, before.x(), before.y(), after.x(),
                                                 after.y());
}

QUndoCommand *TransectPoints::nudgeCommand(const QVector<int> &indices, const QPointF &by)
{
    if (!m_transect)
        return nullptr;
    const double m = multiplierOf(*m_transect);
    QVector<TransectPoint> moved = m_transect->points();
    for (int i : indices) {
        if (i < 0 || i >= moved.size())
            return nullptr;
        moved[i].station += by.x() / m;
        moved[i].elevation += by.y();
    }
    // The stations must stay in order: try them on a scratch transect first.
    TransectProvider check{QString()};
    if (!check.setAllPoints(moved))
        return nullptr;
    return new SetStationsCommand(m_transect, std::move(moved));
}

QUndoCommand *TransectPoints::insertCommand(int element, const QPointF &at)
{
    if (!m_transect || element < 0 || element >= editableElements())
        return nullptr;
    const QVector<sg::SectionVertex> vs = vertices();
    QPointF on;
    double bulgeFirst = 0.0, bulgeSecond = 0.0;
    if (!sg::splitElement(vs[element], vs[element + 1], at, &on, &bulgeFirst, &bulgeSecond))
        return nullptr;
    return new transect::InsertStationCommand(m_transect, on.x() / multiplierOf(*m_transect),
                                              on.y());
}

QUndoCommand *TransectPoints::deleteCommand(const QVector<int> &indices)
{
    if (!m_transect)
        return nullptr;
    int removed = 0;
    for (int i = 0; i < m_transect->pointCount(); ++i)
        removed += indices.contains(i) ? 1 : 0;
    if (removed == 0 || m_transect->pointCount() - removed < 2)
        return nullptr; // a transect keeps two stations
    return new transect::DeleteStationsCommand(m_transect, indices);
}

QVector<SectionPoints::Marker> TransectPoints::markers() const
{
    if (!m_transect)
        return {};
    const double m = multiplierOf(*m_transect);
    const double left = m_transect->xLeftBank(), right = m_transect->xRightBank();
    return {{left * m, left, tr("Left bank")}, {right * m, right, tr("Right bank")}};
}

void TransectPoints::setMarkerLive(int i, double x)
{
    if (!m_transect || m_transect->pointCount() == 0 || (i != 0 && i != 1))
        return;
    // The engine splits off an overbank only at a bank on a station: take the nearest.
    const double at = x / multiplierOf(*m_transect);
    double bank = m_transect->pointAt(0).station;
    for (const TransectPoint &p : m_transect->points())
        if (std::abs(p.station - at) < std::abs(bank - at))
            bank = p.station;
    // The banks stay in order: one dragged past the other stops there.
    const double left = m_transect->xLeftBank(), right = m_transect->xRightBank();
    if (i == 0)
        m_transect->setBankStations(std::min(bank, right), right);
    else
        m_transect->setBankStations(left, std::max(bank, left));
}

void TransectPoints::restoreMarker(int i, double value)
{
    if (!m_transect)
        return;
    if (i == 0)
        m_transect->setBankStations(value, m_transect->xRightBank());
    else if (i == 1)
        m_transect->setBankStations(m_transect->xLeftBank(), value);
}

QUndoCommand *TransectPoints::markerCommand(int i, double from)
{
    if (!m_transect || (i != 0 && i != 1))
        return nullptr;
    const double left = m_transect->xLeftBank(), right = m_transect->xRightBank();
    // The command takes the banks it replaces from the transect: put them back first.
    restoreMarker(i, from);
    return new transect::SetBankStationsCommand(m_transect, left, right);
}

bool TransectPoints::fullProperties(sg::SectionFullProperties *out) const
{
    if (!out || !m_validation.ok())
        return false;
    const XsectFullProps p = m_sampler.fullProps();
    out->depth = p.yFull;
    out->area = p.aFull;
    out->hydraulicRadius = p.rFull;
    out->maxWidth = p.wMax;
    out->sectionFactor = p.sFull;
    out->maxFlowArea = p.aMax;
    return true;
}

bool TransectPoints::propertiesAtDepth(double depth, sg::SectionDepthProperties *out) const
{
    sg::SectionDepthProperties d;
    if (!out || !m_validation.ok() ||
        !m_sampler.propertiesAtDepth(depth, &d.area, &d.width, &d.hydraulicRadius))
        return false;
    *out = d;
    return true;
}

void TransectPoints::recompute_()
{
    sg::SectionValidation v;
    if (!m_transect || m_transect->pointCount() < 2) {
        m_sampler = XsectSampler();
        v.code = 1;
        v.message = tr("A transect needs at least two stations.");
    } else if (m_transect->nChannel() <= 0.0) {
        m_sampler = XsectSampler();
        v.code = 1;
        v.message = tr("The channel's Manning n must be above 0.");
    } else {
        m_sampler = transectSectionSampler(*m_transect, m_si);
        if (m_sampler.isValid() && m_sampler.fullProps().yFull > 0.0) {
            v.code = 0;
        } else {
            m_sampler = XsectSampler();
            v.code = 1;
            v.message = tr("The engine cannot build a section from this transect.");
        }
    }
    m_validation = v;
    emit sectionChanged();
}

} // namespace openswmmvis::sectionview
