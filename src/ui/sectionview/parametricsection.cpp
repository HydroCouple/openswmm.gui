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

#include <openswmm/engine/openswmm_links.h>

#include <cmath>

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
    // The engine measures a filled pipe from its fill; the drawing, from the pipe's invert.
    if (shape == SWMM_XSECT_FILLED_CIRCULAR)
        m_outline.translate(0.0, geom2);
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

double ParametricSection::flowInvert() const noexcept
{
    return m_shape == SWMM_XSECT_FILLED_CIRCULAR && m_validation.ok() ? m_geom[1] : 0.0;
}

QPolygonF ParametricSection::fill() const
{
    const double top = flowInvert();
    if (top <= 0.0)
        return {};
    // The circle from its invert up each side to the fill, by angle, so the points crowd where
    // it curves most.
    constexpr int kSamples = 32;
    const double r = 0.5 * m_geom[0];
    const double reach = std::acos(1.0 - top / r);
    QPolygonF poly;
    poly.reserve(2 * kSamples + 1);
    for (int i = 0; i <= kSamples; ++i) {
        const double a = reach * i / kSamples;
        poly << QPointF(r * std::sin(a), r * (1.0 - std::cos(a)));
    }
    for (int i = kSamples; i > 0; --i)
        poly << QPointF(-poly[i].x(), poly[i].y());
    return poly;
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
