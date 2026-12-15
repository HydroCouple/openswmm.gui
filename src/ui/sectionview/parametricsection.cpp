/**
 * @file      parametricsection.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — a parametric cross-section as the section geometry editor shows it.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/parametricsection.h"

#include "ui/properties/xsectshapegeom.h"

namespace openswmmvis::sectionview
{

namespace sg = sectiongeometry;

ParametricSection::ParametricSection(QObject *parent) : sg::SectionSource(parent)
{
    m_validation.message = tr("Pick a shape.");
}

void ParametricSection::setGeometry(int shape, double geom1, double geom2, double geom3,
                                    double geom4, bool si)
{
    const std::array<double, 4> geom{geom1, geom2, geom3, geom4};
    if (shape == m_shape && geom == m_geom && si == m_si)
        return;
    m_shape = shape;
    m_geom = geom;
    m_si = si;
    m_sampler = XsectSampler::fromShape(shape, geom1, geom2, geom3, geom4, si);
    m_outline = m_sampler.outline();
    m_open = m_sampler.fullProps().open;

    sg::SectionValidation v;
    if (m_sampler.isValid() && !m_outline.isEmpty()) {
        v.code = 0;
    } else {
        m_sampler = XsectSampler();
        m_outline.clear();
        v.message =
            tr("Enter the dimensions for a %1 section.").arg(openswmmvis::xsectShapeName(shape));
    }
    m_validation = v;
    emit sectionChanged();
}

double ParametricSection::geom(int slot) const
{
    return slot >= 1 && slot <= 4 ? m_geom[slot - 1] : 0.0;
}

bool ParametricSection::fullProperties(sg::SectionFullProperties *out) const
{
    if (!out || !m_sampler.isValid())
        return false;
    const XsectFullProps p = m_sampler.fullProps();
    if (p.yFull <= 0.0)
        return false;
    out->depth = p.yFull;
    out->area = p.aFull;
    out->hydraulicRadius = p.rFull;
    out->maxWidth = p.wMax;
    out->sectionFactor = p.sFull;
    out->maxFlowArea = p.aMax;
    return true;
}

bool ParametricSection::propertiesAtDepth(double depth, sg::SectionDepthProperties *out) const
{
    sg::SectionDepthProperties d;
    if (!out || !m_sampler.propertiesAtDepth(depth, &d.area, &d.width, &d.hydraulicRadius))
        return false;
    *out = d;
    return true;
}

} // namespace openswmmvis::sectionview
