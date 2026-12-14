/**
 * @file      xsectsampler.cpp
 * @brief     Slice SP.1 (workplans/SECTION_PREVIEW_WORKPLAN.md).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/xsectsampler.h"

#include <openswmm/engine/openswmm_infrastructure.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_xsect.h>

#include <algorithm>
#include <QtMath> // M_PI on MSVC

#include <cmath>
#include <utility>

namespace openswmmvis::sectionview
{

namespace
{

//! Engine handles are `void*`; keep the cast in one place.
/**
 * @param[in] p Borrowed opaque handle, null permitted as cast value; no ownership transfer.
 * @return Same pointer cast to engine alias, no validation/dereference/free.
 */
inline SWMM_XSect h(void *p)
{
    return static_cast<SWMM_XSect>(p);
}

/**
 * @param[in] si True SI, false US.
 * @return SWMM_UNITS_SI or SWMM_UNITS_US, pure mapping independent of global UnitSystem.
 */
inline int unitCode(bool si)
{
    return si ? SWMM_UNITS_SI : SWMM_UNITS_US;
}

} // namespace

XsectSampler::~XsectSampler()
{
    reset();
}

XsectSampler::XsectSampler(XsectSampler &&other) noexcept
    : m_handle(std::exchange(other.m_handle, nullptr))
{
}

XsectSampler &XsectSampler::operator=(XsectSampler &&other) noexcept
{
    if (this != &other) {
        reset();
        m_handle = std::exchange(other.m_handle, nullptr);
    }
    return *this;
}

void XsectSampler::reset() noexcept
{
    if (m_handle) {
        swmm_xsect_free(h(m_handle));
        m_handle = nullptr;
    }
}

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

XsectSampler XsectSampler::fromShape(int shape, double geom1, double geom2, double geom3,
                                     double geom4, bool si)
{
    SWMM_XSect x = nullptr;
    if (swmm_xsect_create(shape, geom1, geom2, geom3, geom4, unitCode(si), &x) != SWMM_OK)
        return {};
    return XsectSampler(x);
}

XsectSampler XsectSampler::fromLink(SWMM_Engine engine, int linkIdx)
{
    if (!engine || linkIdx < 0)
        return {};
    SWMM_XSect x = nullptr;
    // Returns SWMM_ERR_LIFECYCLE while the model is still BUILDING, and
    // SWMM_ERR_BADPARAM for links with no cross-section (pumps). Both are
    // ordinary "nothing to draw" outcomes here, not errors worth logging.
    if (swmm_link_create_xsect(engine, linkIdx, &x) != SWMM_OK)
        return {};
    return XsectSampler(x);
}

XsectSampler XsectSampler::fromTransect(const QVector<double> &stations,
                                        const QVector<double> &elevations, double xLeftBank,
                                        double xRightBank, double nLeft, double nChannel,
                                        double nRight, double lengthFactor, bool si)
{
    const int n = static_cast<int>(std::min(stations.size(), elevations.size()));
    if (n < 2 || nChannel <= 0.0)
        return {};

    SWMM_XSect x = nullptr;
    if (swmm_xsect_create_irregular(stations.constData(), elevations.constData(), n, xLeftBank,
                                    xRightBank, nLeft, nChannel, nRight, lengthFactor, unitCode(si),
                                    &x) != SWMM_OK)
        return {};
    return XsectSampler(x);
}

XsectSampler XsectSampler::fromStreet(double width, double curbHeight, double slope,
                                      double roughness, double gutterDepression, double gutterWidth,
                                      int sides, double backWidth, double backSlope,
                                      double backRoughness, bool si)
{
    SWMM_XSect x = nullptr;
    if (swmm_xsect_create_street(width, curbHeight, slope, roughness, gutterDepression, gutterWidth,
                                 sides, backWidth, backSlope, backRoughness, unitCode(si),
                                 &x) != SWMM_OK)
        return {};
    return XsectSampler(x);
}

XsectSampler XsectSampler::fromCurve(double yFull, const QVector<double> &normDepths,
                                     const QVector<double> &normWidths, bool si)
{
    const int n = static_cast<int>(std::min(normDepths.size(), normWidths.size()));
    if (n < 2 || yFull <= 0.0)
        return {};

    SWMM_XSect x = nullptr;
    if (swmm_xsect_create_custom(yFull, normDepths.constData(), normWidths.constData(), n,
                                 unitCode(si), &x) != SWMM_OK)
        return {};
    return XsectSampler(x);
}

// ---------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------

int XsectSampler::shape() const
{
    if (!m_handle)
        return -1;
    int s = -1;
    if (swmm_xsect_get_shape(h(m_handle), &s) != SWMM_OK)
        return -1;
    return s;
}

XsectFullProps XsectSampler::fullProps() const
{
    XsectFullProps p;
    if (!m_handle)
        return p;

    if (swmm_xsect_full_properties(h(m_handle), &p.yFull, &p.aFull, &p.rFull, &p.wMax, &p.sFull,
                                   &p.aMax) != SWMM_OK)
        return XsectFullProps{};

    int isOpen = 0;
    if (swmm_xsect_is_open(h(m_handle), &isOpen) == SWMM_OK)
        p.open = (isOpen != 0);
    return p;
}

QVector<double> XsectSampler::widthsAtDepths(const QVector<double> &depths) const
{
    if (!m_handle || depths.isEmpty())
        return {};

    QVector<double> widths(depths.size(), 0.0);
    // A single out-of-domain input fails the whole call, so the caller's
    // depth ladder must already be finite and non-negative — outline() below
    // builds it from yFull, which fullProps() guarantees.
    if (swmm_xsect_width_of_depth_array(h(m_handle), depths.constData(),
                                        static_cast<int>(depths.size()), widths.data()) != SWMM_OK)
        return {};
    return widths;
}

bool XsectSampler::propertiesAtDepth(double depth, double *area, double *width,
                                     double *hydraulicRadius) const
{
    double a = 0.0, w = 0.0, r = 0.0;
    if (!m_handle || swmm_xsect_area_of_depth(h(m_handle), depth, &a) != SWMM_OK ||
        swmm_xsect_width_of_depth(h(m_handle), depth, &w) != SWMM_OK ||
        swmm_xsect_hydrad_of_depth(h(m_handle), depth, &r) != SWMM_OK)
        return false;
    if (area)
        *area = a;
    if (width)
        *width = w;
    if (hydraulicRadius)
        *hydraulicRadius = r;
    return true;
}

QPolygonF XsectSampler::outline(int samples) const
{
    if (!m_handle)
        return {};

    const XsectFullProps p = fullProps();
    if (!(p.yFull > 0.0) || !std::isfinite(p.yFull))
        return {}; // DUMMY, or a degenerate section — nothing to draw.

    const int n = std::clamp(samples, 8, 512);

    // Chebyshev (cosine) spacing rather than a uniform ladder.
    //
    // Sampling depth uniformly is the wrong distribution for a section outline:
    // width changes fastest where the boundary is closest to horizontal — at
    // the invert and the crown — so a uniform ladder puts the fewest points
    // exactly where curvature is highest, and a circular pipe comes out looking
    // faceted at the top and bottom while the springline is over-sampled.
    // y_i = yFull * (1 - cos(pi*i/n))/2 clusters points towards both ends,
    // which is where the detail is.
    //
    // The endpoints stay exact (i = 0 → 0, i = n → yFull) and, for even n, so
    // does mid-depth (i = n/2 → yFull/2) — which matters because that is where
    // the widest chord of a circular or elliptical section lies, and the
    // outline's bounding box is checked against the engine's own wMax.
    QVector<double> depths(n + 1);
    for (int i = 0; i <= n; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(n);
        depths[i] = p.yFull * 0.5 * (1.0 - std::cos(M_PI * t));
    }
    // Guard the ends against rounding drift so the polygon still closes exactly
    // on the invert and the crown.
    depths.front() = 0.0;
    depths.back() = p.yFull;

    const QVector<double> widths = widthsAtDepths(depths);
    if (widths.size() != depths.size())
        return {};

    // Right half bottom→top, then the mirrored left half top→bottom, so the
    // result is a single closed ring in CCW order with y measured up from the
    // invert.
    QPolygonF poly;
    poly.reserve(2 * (n + 1));
    for (int i = 0; i <= n; ++i)
        poly << QPointF(0.5 * widths[i], depths[i]);
    for (int i = n; i >= 0; --i)
        poly << QPointF(-0.5 * widths[i], depths[i]);

    return poly;
}

// ---- Link geometry resolution -------------------------------------------

XsectSampler samplerFromStreetIndex(SWMM_Engine engine, int streetIdx, bool si)
{
    if (!engine || streetIdx < 0 || streetIdx >= swmm_street_count(engine))
        return {};

    double tCrown = 0.0, hCurb = 0.0, sx = 0.0, nRoad = 0.0;
    double gutterDepress = 0.0, gutterWidth = 0.0;
    int sides = 1;
    double backWidth = 0.0, backSlope = 0.0, backN = 0.0;

    if (swmm_street_get_params(engine, streetIdx, &tCrown, &hCurb, &sx, &nRoad, &gutterDepress,
                               &gutterWidth, &sides, &backWidth, &backSlope, &backN) != SWMM_OK)
        return {};

    return XsectSampler::fromStreet(tCrown, hCurb, sx, nRoad, gutterDepress, gutterWidth, sides,
                                    backWidth, backSlope, backN, si);
}

XsectSampler samplerForLink(SWMM_Engine engine, int linkIdx, int shape, double g1, double g2,
                            double g3, double g4, bool si)
{
    if (shape == SWMM_XSECT_IRREGULAR)
        return XsectSampler::fromLink(engine, linkIdx);

    if (shape == SWMM_XSECT_STREET) {
        XsectSampler s = samplerFromStreetIndex(engine, static_cast<int>(std::lround(g1)), si);
        if (s.isValid())
            return s;
        return XsectSampler::fromLink(engine, linkIdx);
    }
    // CUSTOM's depth lives on its shape curve, POLYGON's on its XPOLYGON curve (geom1 is a scale).
    if (shape == SWMM_XSECT_CUSTOM || shape == SWMM_XSECT_POLYGON)
        return XsectSampler::fromLink(engine, linkIdx);

    return XsectSampler::fromShape(shape, g1, g2, g3, g4, si);
}

double linkFullDepth(SWMM_Engine engine, int linkIdx, int shape, double g1, double g2, double g3,
                     double g4, bool si, bool *outOpenTop)
{
    // Shapes whose geom1 is a table index, not a dimension, plus CUSTOM and
    // POLYGON whose depth lives on the referenced curve. Everything else already
    // has its full depth in g1, so skip building a sampler for the common case.
    const bool needsSampler = (shape == SWMM_XSECT_STREET) || (shape == SWMM_XSECT_IRREGULAR) ||
                              (shape == SWMM_XSECT_CUSTOM) || (shape == SWMM_XSECT_POLYGON);

    // The engine calls a STREET open (engine d08a4348, as legacy xsect_isOpen),
    // so the sampler's flag decides; tests/gui/test_xsectsampler.cpp pins it.
    if (!needsSampler) {
        if (outOpenTop) {
            const XsectSampler s = XsectSampler::fromShape(shape, g1, g2, g3, g4, si);
            *outOpenTop = s.isValid() ? s.fullProps().open : false;
        }
        return g1;
    }

    const XsectSampler s = samplerForLink(engine, linkIdx, shape, g1, g2, g3, g4, si);
    if (!s.isValid()) {
        // Unresolvable geometry (BUILDING lifecycle, missing table). Report no
        // depth rather than the index that sits in g1 — a crown drawn at
        // invert + streetIndex is worse than no crown at all. With no sampler
        // to ask, a street keeps the engine's answer (open).
        if (outOpenTop)
            *outOpenTop = (shape == SWMM_XSECT_STREET);
        return 0.0;
    }

    const XsectFullProps p = s.fullProps();
    if (outOpenTop)
        *outOpenTop = p.open;
    return p.yFull;
}

SectionExtent linkSectionExtent(SWMM_Engine engine, int linkIdx, int shape, double g1, double g2,
                                double g3, double g4, bool si)
{
    // linkFullDepth's rules: geom1 is the depth except where it is a table index (STREET,
    // IRREGULAR) or the depth lives on a curve (CUSTOM, POLYGON); a street with no sampler stays open.
    const bool needsSampler = (shape == SWMM_XSECT_STREET) || (shape == SWMM_XSECT_IRREGULAR) ||
                              (shape == SWMM_XSECT_CUSTOM) || (shape == SWMM_XSECT_POLYGON);
    const XsectSampler s = samplerForLink(engine, linkIdx, shape, g1, g2, g3, g4, si);
    const XsectFullProps p = s.isValid() ? s.fullProps() : XsectFullProps{};
    SectionExtent out;
    out.depth = needsSampler ? (s.isValid() ? p.yFull : 0.0) : g1;
    out.openTop = s.isValid() ? p.open : (shape == SWMM_XSECT_STREET);
    if (!std::isfinite(out.depth) || !(out.depth > 0.0)) {
        out.depth = 0.0;
        return out;
    }
    out.top = out.depth;
    if (shape == SWMM_XSECT_CIRCULAR || shape == SWMM_XSECT_FILLED_CIRCULAR ||
        shape == SWMM_XSECT_FORCE_MAIN || !std::isfinite(p.wMax) || !(p.wMax > 0.0))
        return out;
    out.top = p.wMax;
    if (out.openTop) {
        out.solid = SectionSolid::Trough;
        out.bottom =
            p.yFull > 0.0 ? std::clamp(2.0 * p.aFull / p.yFull - p.wMax, 0.0, p.wMax) : p.wMax;
    } else if (shape == SWMM_XSECT_RECT_CLOSED || shape == SWMM_XSECT_MOD_BASKET ||
               shape == SWMM_XSECT_RECT_TRIANG || shape == SWMM_XSECT_RECT_ROUND) {
        out.solid = SectionSolid::Box;
        out.bottom = p.wMax;
    } else {
        out.solid = SectionSolid::Elliptic;
    }
    return out;
}

} // namespace openswmmvis::sectionview
