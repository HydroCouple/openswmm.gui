/**
 * @file      streetsection.cpp
 * @brief     A street's cross-section as the section geometry canvas draws it, with a handle on
 *            each of its dimensions (issue #15, Phase 5d-2d).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/streetsection.h"

#include <QUndoCommand>

#include <algorithm>

namespace openswmmvis::sectionview
{

namespace sg = sectiongeometry;
using street::StreetProvider;
using Params = StreetProvider::Params;

namespace
{
/// The least curb height and road width a drag leaves, in the street's lengths.
constexpr double kLeast = 1e-3;

/*! The street's elevations as the engine builds them: the top of the curb, the gutter's outer
 *  edge, the crown and the top of the backing (raised to the crown when the crown is higher). */
struct Elevations {
    double curb = 0.0;
    double gutter = 0.0;
    double crown = 0.0;
    double top = 0.0;
};

Elevations elevationsOf(const Params &p)
{
    const double sx = p.crossSlope / 100.0;
    Elevations e;
    e.curb = p.curbHeight + p.gutterDepression;
    e.gutter = p.gutterDepression + sx * p.gutterWidth;
    e.crown = e.gutter + sx * (p.crownWidth - p.gutterWidth);
    e.top = std::max(p.backingSlope / 100.0 * p.backingWidth + e.curb, e.crown);
    return e;
}

/*! The value of a street's dimension, by its place among StreetSection's fields. */
double &valueOf(Params &p, int field)
{
    double *const values[] = {&p.backingWidth, &p.curbHeight,   &p.gutterWidth, &p.gutterDepression,
                              &p.crownWidth,   &p.backingSlope, &p.crossSlope};
    return *values[field];
}

XsectSampler samplerOf(const Params &p, bool si)
{
    return XsectSampler::fromStreet(p.crownWidth, p.curbHeight, p.crossSlope, p.roadRoughness,
                                    p.gutterDepression, p.gutterWidth, p.sides, p.backingWidth,
                                    p.backingSlope, p.backingRoughness, si);
}

/*! One change of a street: its values before and after. */
class SetStreetParamsCommand : public QUndoCommand
{
public:
    SetStreetParamsCommand(StreetProvider *street, const Params &before, const Params &after,
                           const QString &text)
        : QUndoCommand(text), m_street(street), m_before(before), m_after(after)
    {
    }
    void undo() override
    {
        if (m_street)
            m_street->setParams(m_before);
    }
    void redo() override
    {
        if (m_street)
            m_street->setParams(m_after);
    }

private:
    QPointer<StreetProvider> m_street;
    Params m_before;
    Params m_after;
};
} // namespace

StreetSection::StreetSection(StreetProvider *street, bool si, QObject *parent)
    : SectionPoints(parent), m_street(street), m_si(si)
{
    if (m_street)
        connect(m_street, &StreetProvider::paramsChanged, this, [this] {
            recompute_();
            emit pointsChanged();
        });
    recompute_();
}

QVector<sg::SectionVertex> StreetSection::boundary() const
{
    if (!m_street)
        return {};
    const Params p = m_street->params();
    const Elevations e = elevationsOf(p);
    QVector<sg::SectionVertex> b{{-p.backingWidth, e.top, 0.0},
                                 {0.0, e.curb, 0.0},
                                 {0.0, 0.0, 0.0},
                                 {p.gutterWidth, e.gutter, 0.0},
                                 {p.crownWidth, e.crown, 0.0}};
    if (p.sides == 1) {
        b.append({p.crownWidth, e.top, 0.0}); // a half street is closed at its crown
        return b;
    }
    const double curb = 2.0 * p.crownWidth; // the right curb's face
    b.append({curb - p.gutterWidth, e.gutter, 0.0});
    b.append({curb, 0.0, 0.0});
    b.append({curb, e.curb, 0.0});
    b.append({curb + p.backingWidth, e.top, 0.0});
    return b;
}

QVector<StreetSection::Field> StreetSection::fields_() const
{
    if (!m_street)
        return {};
    QVector<Field> fields{Field::BackingWidth, Field::CurbHeight, Field::GutterWidth,
                          Field::GutterDepression, Field::RoadWidth};
    if (m_street->backingWidth() > 0.0)
        fields << Field::BackingSlope;
    if (m_street->crownWidth() > m_street->gutterWidth())
        fields << Field::CrossSlope;
    return fields;
}

QString StreetSection::name_(Field field)
{
    switch (field) {
    case Field::BackingWidth:
        return tr("Backing width");
    case Field::CurbHeight:
        return tr("Curb height");
    case Field::GutterWidth:
        return tr("Gutter width");
    case Field::GutterDepression:
        return tr("Gutter depression");
    case Field::RoadWidth:
        return tr("Road width");
    case Field::BackingSlope:
        return tr("Backing slope");
    case Field::CrossSlope:
        return tr("Cross slope");
    }
    return {};
}

QVector<SectionPoints::Dimension> StreetSection::dimensions() const
{
    QVector<Dimension> dims;
    if (!m_street || !m_validation.ok())
        return dims;
    Params p = m_street->params();
    const Elevations e = elevationsOf(p);
    const QString length = m_si ? QStringLiteral("m") : QStringLiteral("ft");
    for (const Field field : fields_()) {
        QPointF at;
        Qt::Orientation axis = Qt::Vertical;
        switch (field) {
        case Field::BackingWidth:
            at = {-p.backingWidth, e.top};
            axis = Qt::Horizontal;
            break;
        case Field::BackingSlope:
            at = {-p.backingWidth, e.top};
            break;
        case Field::CurbHeight:
            at = {0.0, e.curb};
            break;
        case Field::GutterWidth:
            at = {p.gutterWidth, e.gutter};
            axis = Qt::Horizontal;
            break;
        case Field::GutterDepression:
            at = {p.gutterWidth, e.gutter};
            break;
        case Field::RoadWidth:
            at = {p.crownWidth, e.crown};
            axis = Qt::Horizontal;
            break;
        case Field::CrossSlope:
            at = {p.crownWidth, e.crown};
            break;
        }
        const double value = valueOf(p, int(field));
        const bool slope = field == Field::BackingSlope || field == Field::CrossSlope;
        dims.append({at, axis, value,
                     QStringLiteral("%1 %2 %3")
                         .arg(name_(field), QString::number(value, 'g', 4),
                              slope ? QStringLiteral("%") : length)});
    }
    return dims;
}

void StreetSection::setDimensionLive(int i, const QPointF &at)
{
    const QVector<Field> fields = fields_();
    if (i < 0 || i >= fields.size())
        return;
    Params p = m_street->params();
    const Elevations e = elevationsOf(p);
    switch (fields[i]) {
    case Field::BackingWidth:
        p.backingWidth = std::max(-at.x(), 0.0);
        break;
    case Field::BackingSlope:
        p.backingSlope = 100.0 * std::max((at.y() - e.curb) / p.backingWidth, 0.0);
        break;
    case Field::CurbHeight:
        p.curbHeight = std::max(at.y() - p.gutterDepression, kLeast);
        break;
    case Field::GutterWidth:
        p.gutterWidth = std::clamp(at.x(), 0.0, p.crownWidth);
        break;
    case Field::GutterDepression:
        p.gutterDepression = std::max(at.y() - p.crossSlope / 100.0 * p.gutterWidth, 0.0);
        break;
    case Field::RoadWidth:
        p.crownWidth = std::max(at.x(), std::max(p.gutterWidth, kLeast));
        break;
    case Field::CrossSlope: // the gutter tilts with it: the crown stands at a + Sx Tcrown
        p.crossSlope = 100.0 * std::max((at.y() - p.gutterDepression) / p.crownWidth, 0.0);
        break;
    }
    m_street->setParams(p);
}

void StreetSection::restoreDimension(int i, double value)
{
    const QVector<Field> fields = fields_();
    if (i < 0 || i >= fields.size())
        return;
    Params p = m_street->params();
    valueOf(p, int(fields[i])) = value;
    m_street->setParams(p);
}

QUndoCommand *StreetSection::dimensionCommand(int i, double from)
{
    const QVector<Field> fields = fields_();
    if (i < 0 || i >= fields.size())
        return nullptr;
    const Params after = m_street->params();
    Params before = after;
    valueOf(before, int(fields[i])) = from;
    if (before == after)
        return nullptr;
    return new SetStreetParamsCommand(m_street, before, after,
                                      tr("Change %1").arg(name_(fields[i]).toLower()));
}

bool StreetSection::fullProperties(sg::SectionFullProperties *out) const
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

bool StreetSection::propertiesAtDepth(double depth, sg::SectionDepthProperties *out) const
{
    sg::SectionDepthProperties d;
    if (!out || !m_validation.ok() ||
        !m_sampler.propertiesAtDepth(depth, &d.area, &d.width, &d.hydraulicRadius))
        return false;
    *out = d;
    return true;
}

void StreetSection::recompute_()
{
    sg::SectionValidation v;
    m_sampler = m_street ? samplerOf(m_street->params(), m_si) : XsectSampler();
    if (m_sampler.isValid()) {
        v.code = 0;
    } else {
        v.code = 1;
        v.message = tr("The engine cannot build a section from this street.");
    }
    m_validation = v;
    emit sectionChanged();
}

} // namespace openswmmvis::sectionview
