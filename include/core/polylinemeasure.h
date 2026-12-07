/**
 * @file      polylinemeasure.h
 * @brief     Polyline length in SWMM model units — one pure implementation shared by
 *            SWMMModelLayer::polylineLengthInModelUnits (auto-length while drawing) and the
 *            Import Feature Layer planner (derived conduit length on a worker thread).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 *
 * Qt Core only, so the planner's unit tests link it without GDAL or the engine.
 */

#ifndef OPENSWMMVIS_CORE_POLYLINEMEASURE_H
#define OPENSWMMVIS_CORE_POLYLINEMEASURE_H

#include "core/swmmunits.h"

#include <QPointF>
#include <QVector>
#include <QtMath>

#include <cmath>

namespace openswmmvis::geometry
{

/*! How to measure coordinates of one CRS. Captured on the GUI thread from the model layer's
 *  SpatialReferenceSystem and the project's FLOW_UNITS, then passed by value to workers. */
struct LengthFrame {
    bool geographic = false; ///< x = longitude, y = latitude in degrees
    double toMeters = 1.0;   ///< projected linear unit → meters; 1 when unknown
    bool si = false;         ///< model length unit: meters (SI flow units) or feet (US)
};

/**
 * @brief Length of a polyline in meters.
 * @param[in] vertices Ordered vertices in the frame's CRS; fewer than two give zero.
 * @param[in] frame Geographic coordinates use great-circle distance on the WGS-84 sphere
 *   (radius 6378137 m) per segment; otherwise the planar sum of segment lengths times
 *   frame.toMeters.
 * @return Non-negative meters for finite input. Pure; no CRS lookups.
 */
inline double polylineLengthMeters(const QVector<QPointF> &vertices, const LengthFrame &frame)
{
    if (vertices.size() < 2)
        return 0.0;
    double meters = 0.0;
    if (frame.geographic) {
        constexpr double R = 6378137.0; // WGS-84 sphere
        for (int i = 1; i < vertices.size(); ++i) {
            const double lon1 = qDegreesToRadians(vertices[i - 1].x());
            const double lat1 = qDegreesToRadians(vertices[i - 1].y());
            const double lon2 = qDegreesToRadians(vertices[i].x());
            const double lat2 = qDegreesToRadians(vertices[i].y());
            const double dlat = lat2 - lat1;
            const double dlon = lon2 - lon1;
            const double a =
                std::sin(dlat / 2) * std::sin(dlat / 2) +
                std::cos(lat1) * std::cos(lat2) * std::sin(dlon / 2) * std::sin(dlon / 2);
            meters += R * 2.0 * std::atan2(std::sqrt(a), std::sqrt(1.0 - a));
        }
    } else {
        double raw = 0.0;
        for (int i = 1; i < vertices.size(); ++i)
            raw += std::hypot(vertices[i].x() - vertices[i - 1].x(),
                              vertices[i].y() - vertices[i - 1].y());
        meters = raw * frame.toMeters;
    }
    return meters;
}

/**
 * @brief Length of a polyline in the model's linear unit (feet for US flow units, meters for SI),
 *   the unit SWMM stores conduit length in.
 * @param[in] vertices Ordered vertices in the frame's CRS.
 * @param[in] frame Measuring frame; see polylineLengthMeters.
 * @return Model-unit length; zero for fewer than two vertices.
 */
inline double polylineLengthModelUnits(const QVector<QPointF> &vertices, const LengthFrame &frame)
{
    const double meters = polylineLengthMeters(vertices, frame);
    return frame.si ? meters : meters / openswmmvis::core::units::kFtToM;
}

} // namespace openswmmvis::geometry

#endif // OPENSWMMVIS_CORE_POLYLINEMEASURE_H
