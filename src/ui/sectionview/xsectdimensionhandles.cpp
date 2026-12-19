/**
 * @file      xsectdimensionhandles.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — the dimension handles of a parametric cross-section.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/xsectdimensionhandles.h"

#include "ui/sectionview/xsectsampler.h"

#include <openswmm/engine/openswmm_links.h>

#include <algorithm>
#include <cmath>

namespace openswmmvis::sectionview
{

namespace
{
using Geom = std::array<double, 4>;

constexpr double kInside = 1e-6; ///< Keeps a value inside an open limit, as a fraction.
constexpr double kShrink = 1e-3; ///< A length shrinks to this fraction of its start at most.
constexpr int kBisections = 48;  ///< Steps toward the nearest value the engine takes.
constexpr int kRoundingSteps = 8; ///< Places a rounded value steps back at most.

//! The engine builds a section from \p geom.
bool accepted(int shape, const Geom &geom, bool si)
{
    const XsectSampler s = XsectSampler::fromShape(shape, geom[0], geom[1], geom[2], geom[3], si);
    return s.isValid() && s.fullProps().yFull > 0.0;
}

//! The rise of an arc of radius \p radius (at least half the chord, as the engine takes it) over a
//! chord \p chord.
double arcRise(double radius, double chord)
{
    const double r = std::max(radius, 0.5 * chord);
    return r - std::sqrt(std::max(0.0, r * r - 0.25 * chord * chord));
}

//! The radius of the arc that rises \p rise over a chord \p chord.
double radiusForRise(double rise, double chord)
{
    return (rise * rise + 0.25 * chord * chord) / (2.0 * rise);
}

//! Where an ellipse or arch is widest, as a fraction of its height (the engine's yw_max).
double widestFraction(int shape)
{
    return shape == SWMM_XSECT_ARCH ? 0.28 : 0.48;
}
} // namespace

QVector<XsectDimensionHandle> xsectDimensionHandles(int shape, const Geom &geom)
{
    const double h = geom[0];
    const double w = geom[1];
    const XsectDimensionHandle crown{1, {0.0, h}, Qt::Vertical};
    switch (shape) {
    case SWMM_XSECT_CIRCULAR:
    case SWMM_XSECT_FORCE_MAIN:
    case SWMM_XSECT_EGGSHAPED:
    case SWMM_XSECT_HORSESHOE:
    case SWMM_XSECT_GOTHIC:
    case SWMM_XSECT_CATENARY:
    case SWMM_XSECT_SEMIELLIPTICAL:
    case SWMM_XSECT_BASKETHANDLE:
    case SWMM_XSECT_SEMICIRCULAR:
        return {crown};
    case SWMM_XSECT_FILLED_CIRCULAR: // the pipe from its own invert, the fill's top above it
        return {crown, {2, {0.0, w}, Qt::Vertical}};
    case SWMM_XSECT_RECT_CLOSED:
    case SWMM_XSECT_RECT_OPEN:
        return {crown, {2, {0.5 * w, 0.5 * h}, Qt::Horizontal}};
    case SWMM_XSECT_TRAPEZOIDAL: {
        // The engine's widths are symmetric, with the mean of the two slopes on each side.
        const double top = 0.5 * w + 0.5 * h * (geom[2] + geom[3]);
        return {crown,
                {2, {0.5 * w, 0.0}, Qt::Horizontal},
                {3, {-top, h}, Qt::Horizontal},
                {4, {top, h}, Qt::Horizontal}};
    }
    case SWMM_XSECT_TRIANGULAR:
    case SWMM_XSECT_PARABOLIC:
        return {crown, {2, {0.5 * w, h}, Qt::Horizontal}};
    case SWMM_XSECT_POWER: // width = top width * (y / depth)^(1 / exponent)
        return {crown,
                {2, {0.5 * w, h}, Qt::Horizontal},
                {3, {0.5 * w * std::pow(0.5, 1.0 / geom[2]), 0.5 * h}, Qt::Horizontal}};
    case SWMM_XSECT_RECT_TRIANG:
        return {crown,
                {2, {0.5 * w, 0.5 * (geom[2] + h)}, Qt::Horizontal},
                {3, {0.5 * w, geom[2]}, Qt::Vertical}};
    case SWMM_XSECT_RECT_ROUND: {
        const double rise = arcRise(geom[2], w); // the bottom arc meets the walls here
        return {crown,
                {2, {0.5 * w, 0.5 * (rise + h)}, Qt::Horizontal},
                {3, {0.5 * w, rise}, Qt::Vertical}};
    }
    case SWMM_XSECT_MOD_BASKET: {
        const double walls = h - arcRise(geom[2], w); // the top arc meets the walls here
        return {crown,
                {2, {0.5 * w, 0.5 * walls}, Qt::Horizontal},
                {3, {0.5 * w, walls}, Qt::Vertical}};
    }
    case SWMM_XSECT_HORIZ_ELLIPSE:
    case SWMM_XSECT_VERT_ELLIPSE:
    case SWMM_XSECT_ARCH:
        // A size code (geom3, or geom1 alone in the SWMM 5.0 form) picks a standard pipe.
        if (geom[2] != 0.0 || w <= 0.0)
            return {};
        return {crown, {2, {0.5 * w, widestFraction(shape) * h}, Qt::Horizontal}};
    default:
        return {};
    }
}

double xsectDimensionValue(int shape, int slot, const Geom &geom, const QPointF &point, bool si)
{
    if (slot < 1 || slot > 4)
        return 0.0;
    const double start = geom[slot - 1];
    const QVector<XsectDimensionHandle> handles = xsectDimensionHandles(shape, geom);
    if (std::none_of(handles.cbegin(), handles.cend(),
                     [slot](const XsectDimensionHandle &h) { return h.slot == slot; }))
        return start;

    const double h = geom[0];
    const double w = geom[1];
    const double least = kShrink * std::abs(start);
    double target = start;
    switch (slot) {
    case 1:
        target = std::max(point.y(), least);
        if (shape == SWMM_XSECT_RECT_TRIANG) // the triangle stays below the crown
            target = std::max(target, geom[2] * (1.0 + kInside));
        break;
    case 2:
        if (shape == SWMM_XSECT_FILLED_CIRCULAR)
            target = std::clamp(point.y(), 0.0, h * (1.0 - kInside));
        else if (shape == SWMM_XSECT_TRAPEZOIDAL)
            target = std::max(2.0 * point.x(), 0.0);
        else
            target = std::max(2.0 * point.x(), least);
        break;
    case 3:
        if (shape == SWMM_XSECT_TRAPEZOIDAL) {
            target = std::max(2.0 * (-point.x() - 0.5 * w) / h - geom[3], 0.0);
        } else if (shape == SWMM_XSECT_POWER) {
            const double q = std::clamp(2.0 * point.x() / w, kInside, 1.0 - kInside);
            target = std::log(0.5) / std::log(q);
        } else if (shape == SWMM_XSECT_RECT_TRIANG) {
            target = std::clamp(point.y(), least, h * (1.0 - kInside));
        } else if (shape == SWMM_XSECT_RECT_ROUND) {
            target = radiusForRise(std::clamp(point.y(), kInside * w, 0.5 * w), w);
        } else if (shape == SWMM_XSECT_MOD_BASKET) {
            target = radiusForRise(std::clamp(h - point.y(), kInside * w, 0.5 * w), w);
        }
        break;
    case 4: // TRAPEZOIDAL's right slope
        target = std::max(2.0 * (point.x() - 0.5 * w) / h - geom[2], 0.0);
        break;
    }

    // Past a limit only the engine knows (an arc taller than the section, say), the nearest value
    // it takes between the start and the target.
    Geom trial = geom;
    trial[slot - 1] = target;
    if (accepted(shape, trial, si))
        return target;
    double good = start;
    double bad = target;
    for (int i = 0; i < kBisections; ++i) {
        trial[slot - 1] = 0.5 * (good + bad);
        (accepted(shape, trial, si) ? good : bad) = trial[slot - 1];
    }
    return good;
}

double xsectDimensionRounded(int shape, int slot, const Geom &geom, double value, int decimals,
                             bool si)
{
    if (slot < 1 || slot > 4)
        return 0.0;
    const double start = geom[slot - 1];
    if (!std::isfinite(value))
        return start;
    // Counted in places, and divided back: k / 10^decimals is the double a box with that many
    // places holds for the same text.
    const double places = std::pow(10.0, decimals);
    const long long from = std::llround(start * places);
    long long k = std::llround(value * places);
    if (k == 0 && value > 0.0)
        k = 1; // a length the rounding would close
    Geom trial = geom;
    for (int i = 0; i < kRoundingSteps && k != from; ++i, k += k < from ? 1 : -1) {
        trial[slot - 1] = double(k) / places;
        if (accepted(shape, trial, si))
            return trial[slot - 1];
    }
    return start;
}

} // namespace openswmmvis::sectionview
