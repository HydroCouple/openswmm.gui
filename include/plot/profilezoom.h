/**
 * @file      profilezoom.h
 * @brief     A profile plot's zoom as saved with a profile: read it from, and show it on, the 1D
 *            network plot or the 2D section plot (both offer the same range calls).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#ifndef OPENSWMMVIS_PROFILEZOOM_H
#define OPENSWMMVIS_PROFILEZOOM_H

#include "plot/profilesectionseries.h"

#include <QRectF>

#include <algorithm>
#include <cmath>
#include <optional>

namespace ProfileSection
{
/**
 * @brief The plot's zoom: none while it fits the profile, else its visible ranges.
 * @return None as well for a range that is not finite or has no width or height.
 */
template <class Plot> std::optional<AxisRanges> zoomOf(const Plot &plot)
{
    if (plot.fitMode())
        return std::nullopt;
    const QRectF r = plot.visibleDataRange();
    const AxisRanges zoom{std::min(r.left(), r.right()), std::max(r.left(), r.right()),
                          std::min(r.top(), r.bottom()), std::max(r.top(), r.bottom())};
    const bool usable = std::isfinite(zoom.xMinimum) && std::isfinite(zoom.xMaximum) &&
                        std::isfinite(zoom.yMinimum) && std::isfinite(zoom.yMaximum) &&
                        zoom.xMinimum < zoom.xMaximum && zoom.yMinimum < zoom.yMaximum;
    return usable ? std::optional(zoom) : std::nullopt;
}

/**
 * @brief Show a saved zoom: fit the profile for none, else set both ranges. The elevation edges
 * are set in the order that keeps the range positive at every step.
 */
template <class Plot> void applyZoom(Plot &plot, const std::optional<AxisRanges> &zoom)
{
    if (!zoom) {
        plot.fitToExtent();
        return;
    }
    using Edge = typename Plot::AxisEdge;
    plot.setVisibleXRange(zoom->xMinimum, zoom->xMaximum);
    const QRectF r = plot.visibleDataRange();
    if (zoom->yMinimum < std::max(r.top(), r.bottom())) {
        plot.setAxisEdgeValue(Edge::YMinimum, zoom->yMinimum);
        plot.setAxisEdgeValue(Edge::YMaximum, zoom->yMaximum);
    } else {
        plot.setAxisEdgeValue(Edge::YMaximum, zoom->yMaximum);
        plot.setAxisEdgeValue(Edge::YMinimum, zoom->yMinimum);
    }
}
} // namespace ProfileSection

#endif // OPENSWMMVIS_PROFILEZOOM_H
