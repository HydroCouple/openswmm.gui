/**
 * @file      sectionconversion.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — turn another section's shape into an XPOLYGON boundary the engine compiles.
 *
 * "Convert to POLYGON" freezes a section into a boundary of straight segments. The engine compiles
 * a boundary into a limited number of pieces (every distinct vertex depth starts one), so a finely
 * sampled outline may need fewer vertices: they are removed smallest triangle first
 * (Visvalingam-Whyatt), so points on a straight line go first and a tight curve keeps its points
 * longest. The lowest and highest points are never removed, so the full depth is kept exactly.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONGEOMETRY_SECTIONCONVERSION_H
#define OPENSWMMVIS_SECTIONGEOMETRY_SECTIONCONVERSION_H

#include "sectiongeometry/sectiongeometryprovider.h"

#include <QPair>
#include <QVector>

namespace openswmmvis::sectiongeometry
{

/*! \brief A boundary fitted to the engine's piece budget. */
struct FittedBoundary {
    QVector<SectionVertex> vertices; ///< The boundary that compiles; empty when none does.
    int sourceCount = 0; ///< Vertices left after dropping repeated points and points on a line.
    int code = -1;       ///< The engine's verdict on those vertices (swmm_xsect_validate_boundary).
    bool ok() const noexcept { return !vertices.isEmpty(); }
    /** @return True when vertices were removed that changed the shape. */
    bool simplified() const noexcept { return ok() && vertices.size() < sourceCount; }
};

/*! \brief A transect's points as the open-channel boundary the engine builds from them: vertical
 *  end walls up to the highest point, stations times the station multiplier, invert at y = 0.
 * @param[in] points (station, elevation) pairs from left to right, in project length units.
 * @param[in] stationMultiplier The transect's station multiplier; 0 means 1, as in the engine.
 * @return The boundary from the top of the left wall around to the top of the right wall (the
 *         top edge closes it); empty for fewer than two points or no height. */
QVector<SectionVertex> transectBoundary(const QVector<QPair<double, double>> &points,
                                        double stationMultiplier);

/*! \brief The \p count vertices of \p boundary that removal smallest triangle first leaves, in
 *  their original order. The lowest and highest points stay unless repeated or on a line.
 * @param[in] boundary Closed boundary of straight segments (the last vertex joins the first).
 * @param[in] count Vertices to keep; at least 3.
 * @return The kept vertices; \p boundary unchanged when it has no more than \p count. */
QVector<SectionVertex> simplifiedBoundary(const QVector<SectionVertex> &boundary, int count);

/*! \brief Fit \p boundary to the engine: repeated points and points on a straight line are
 *  dropped (the section does not change); if the engine still runs out of pieces, the most
 *  vertices of simplifiedBoundary() that compile are kept.
 * @param[in] boundary Closed boundary of straight segments.
 * @param[in] open True for an open channel.
 * @return The fitted boundary; not ok() when nothing compiles, or when the engine refuses the
 *         boundary for any reason but its piece budget (code says which). */
FittedBoundary fitBoundaryToEngine(const QVector<SectionVertex> &boundary, bool open);

} // namespace openswmmvis::sectiongeometry

#endif // OPENSWMMVIS_SECTIONGEOMETRY_SECTIONCONVERSION_H
