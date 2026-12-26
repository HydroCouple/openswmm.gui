/**
 * @file      shapepoints.cpp
 * @brief     A SHAPE curve's points as the boundary the section geometry canvas edits (issue #15,
 *            Phase 5d-2c).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/shapepoints.h"

#include "curve/curveprovider.h"
#include "curve/curveundocommands.h"

#include <QUndoCommand>

#include <algorithm>
#include <cmath>

namespace openswmmvis::sectionview
{

namespace sg = sectiongeometry;
using curve::CurvePoint;
using curve::CurveProvider;

namespace
{
/*! A drawn point back on the curve: (depth, width) from (width / 2, depth), exactly. */
CurvePoint onCurve(const QPointF &at)
{
    return {at.y(), 2.0 * at.x()};
}

/*! True for points the editor makes: depths rising strictly within [0, 1], widths 0 or more. */
bool editable(const QVector<CurvePoint> &points)
{
    for (int i = 0; i < points.size(); ++i) {
        const CurvePoint &p = points[i];
        if (!(p.x >= 0.0 && p.x <= 1.0 && p.y >= 0.0) || (i > 0 && !(p.x > points[i - 1].x)))
            return false;
    }
    return true;
}
} // namespace

ShapePoints::ShapePoints(CurveProvider *curve, double fullDepth, bool si, QObject *parent)
    : SectionPoints(parent), m_curve(curve), m_depth(fullDepth), m_si(si)
{
    if (m_curve) {
        connect(m_curve, &CurveProvider::pointsChanged, this, [this] {
            recompute_();
            emit pointsChanged();
        });
        const auto restructured = [this] {
            recompute_();
            emit pointsRestructured();
        };
        connect(m_curve, &CurveProvider::pointsInserted, this, restructured);
        connect(m_curve, &CurveProvider::pointsRemoved, this, restructured);
    }
    recompute_();
}

void ShapePoints::setFullDepth(double depth)
{
    if (depth == m_depth)
        return;
    m_depth = depth;
    recompute_();
}

QVector<sg::SectionVertex> ShapePoints::vertices() const
{
    QVector<sg::SectionVertex> vs;
    if (!m_curve)
        return vs;
    vs.reserve(m_curve->pointCount());
    for (const CurvePoint &p : m_curve->points())
        vs.append({0.5 * p.y, p.x, 0.0});
    return vs;
}

QVector<sg::SectionVertex> ShapePoints::boundary() const
{
    // The right wall as the engine reads the curve (legacy shape.c computeShapeTables and
    // getNextInterval): from the invert at width 0 when the curve starts above it, depths cut at
    // the crown and nothing read past it, the last width held up to it.
    QVector<sg::SectionVertex> wall;
    if (!m_curve || m_curve->pointCount() == 0)
        return wall;
    const QVector<CurvePoint> &points = m_curve->points();
    if (points.first().x > 0.0)
        wall.append({0.0, 0.0, 0.0});
    for (const CurvePoint &p : points) {
        wall.append({0.5 * p.y, std::min(p.x, 1.0), 0.0});
        if (p.x >= 1.0)
            break;
    }
    if (wall.last().y < 1.0)
        wall.append({wall.last().x, 1.0, 0.0});
    // Then the left wall, crown down, with no doubled point on the axis where the walls meet.
    QVector<sg::SectionVertex> b = wall;
    for (int k = int(wall.size()) - 1; k >= 0; --k)
        if (wall[k].x != 0.0 || (k != 0 && k != wall.size() - 1))
            b.append({-wall[k].x, wall[k].y, 0.0});
    return b;
}

int ShapePoints::editableElements() const
{
    return m_curve ? std::max(0, m_curve->pointCount() - 1) : 0;
}

void ShapePoints::setVertexLive(int i, const QPointF &at)
{
    if (!m_curve || i < 0 || i >= m_curve->pointCount())
        return;
    // Depths rise strictly and stay within [0, 1]; widths stay at 0 or more.
    const QVector<CurvePoint> &points = m_curve->points();
    const double lo = i > 0 ? std::max(std::nextafter(points[i - 1].x, 2.0), 0.0) : 0.0;
    const double hi =
        i + 1 < points.size() ? std::min(std::nextafter(points[i + 1].x, -1.0), 1.0) : 1.0;
    if (lo > hi)
        return;
    const CurvePoint p = onCurve(at);
    m_curve->setPointAt(i, std::clamp(p.x, lo, hi), std::max(p.y, 0.0));
}

QUndoCommand *ShapePoints::moveCommand(int i, const QPointF &from, const QPointF &)
{
    if (!m_curve || i < 0 || i >= m_curve->pointCount())
        return nullptr;
    // The curve holds the new place already.
    CurveProvider::Params before = m_curve->params();
    before.points[i] = onCurve(from);
    return new curve::SetCurveParamsCommand(m_curve, before, m_curve->params(), tr("Move Point"));
}

QUndoCommand *ShapePoints::nudgeCommand(const QVector<int> &indices, const QPointF &by)
{
    if (!m_curve)
        return nullptr;
    CurveProvider::Params after = m_curve->params();
    for (int i : indices) {
        if (i < 0 || i >= after.points.size())
            return nullptr;
        after.points[i].x += by.y();
        after.points[i].y += 2.0 * by.x();
    }
    if (!editable(after.points))
        return nullptr;
    return new curve::SetCurveParamsCommand(m_curve, m_curve->params(), after, tr("Move Points"));
}

QUndoCommand *ShapePoints::insertCommand(int element, const QPointF &at)
{
    if (!m_curve || element < 0 || element >= editableElements())
        return nullptr;
    const QVector<sg::SectionVertex> vs = vertices();
    QPointF on;
    double bulgeFirst = 0.0, bulgeSecond = 0.0;
    if (!sg::splitElement(vs[element], vs[element + 1], at, &on, &bulgeFirst, &bulgeSecond))
        return nullptr;
    CurveProvider::Params after = m_curve->params();
    after.points.insert(element + 1, onCurve(on));
    if (!editable(after.points))
        return nullptr;
    return new curve::SetCurveParamsCommand(m_curve, m_curve->params(), after, tr("Add Point"));
}

QUndoCommand *ShapePoints::deleteCommand(const QVector<int> &indices)
{
    if (!m_curve)
        return nullptr;
    CurveProvider::Params after = m_curve->params();
    QVector<CurvePoint> kept;
    for (int i = 0; i < after.points.size(); ++i)
        if (!indices.contains(i))
            kept.append(after.points[i]);
    if (kept.size() == after.points.size() || kept.size() < 2)
        return nullptr; // nothing removed, or a curve keeps two points
    after.points = kept;
    return new curve::SetCurveParamsCommand(m_curve, m_curve->params(), after, tr("Delete Points"));
}

bool ShapePoints::fullProperties(sg::SectionFullProperties *out) const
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

bool ShapePoints::propertiesAtDepth(double depth, sg::SectionDepthProperties *out) const
{
    sg::SectionDepthProperties d;
    if (!out || !m_validation.ok() ||
        !m_sampler.propertiesAtDepth(depth, &d.area, &d.width, &d.hydraulicRadius))
        return false;
    *out = d;
    return true;
}

void ShapePoints::recompute_()
{
    sg::SectionValidation v;
    m_sampler = XsectSampler();
    if (!m_curve || m_curve->pointCount() < 2) {
        v.code = 1;
        v.message = tr("A shape curve needs at least two points.");
    } else if (!(m_depth > 0.0)) {
        v.code = 1;
        v.message = tr("The conduit's full depth must be above 0.");
    } else {
        QVector<double> depths, widths;
        for (const CurvePoint &p : m_curve->points()) {
            depths << p.x;
            widths << p.y;
        }
        m_sampler = XsectSampler::fromCurve(m_depth, depths, widths, m_si);
        if (m_sampler.isValid() && m_sampler.fullProps().yFull > 0.0) {
            v.code = 0;
        } else {
            m_sampler = XsectSampler();
            v.code = 1;
            v.message = tr("The engine cannot build a section from this shape curve.");
        }
    }
    m_validation = v;
    emit sectionChanged();
}

} // namespace openswmmvis::sectionview
