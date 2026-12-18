/**
 * @file      sectionboundarygis.h
 * @brief     Issue #19 — a section boundary read from the line and polygon features of a GIS file.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * GDAL reads the file (GeoPackage, shapefile, GeoJSON and the rest). Coordinates are kept as the
 * file stores them, with no unit conversion; the layer's unit is reported so a mismatch shows.
 * A polygon gives its exterior ring, a line an open channel built as a transect is. Curves are
 * densified, since a boundary from these formats is made of straight segments.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONGEOMETRY_SECTIONBOUNDARYGIS_H
#define OPENSWMMVIS_SECTIONGEOMETRY_SECTIONBOUNDARYGIS_H

#include "sectiongeometry/sectiongeometryprovider.h"

#include <QString>
#include <QStringList>
#include <QVector>

namespace openswmmvis::sectiongeometry
{

/*! \brief How a feature's points become the section's offset and elevation. */
enum class GisSectionAxes {
    XY,        ///< x is the offset, y the elevation: a section drawn in section coordinates.
    DistanceZ, ///< Distance along the line is the offset, z the elevation: a surveyed cut line.
};

/*! \brief A point of a feature as the file stores it; z is 0 when the file has none. */
struct GisPoint {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    bool operator==(const GisPoint &o) const noexcept { return x == o.x && y == o.y && z == o.z; }
};

/*! \brief One line, or one polygon's exterior ring, of a layer: a boundary to choose from. */
struct GisSectionFeature {
    qint64 fid = -1;          ///< The feature's id in the file.
    int part = 1;             ///< Its part, from 1, of a multi-part feature.
    int parts = 1;            ///< The feature's line or polygon parts.
    bool ring = false;        ///< A polygon's exterior ring (closed); else a line.
    bool hasZ = false;        ///< The geometry has z values.
    QStringList values;       ///< Its attribute values, in the layer's field order.
    QVector<GisPoint> points; ///< A ring without its closing repeat; a line as stored.
};

/*! \brief A layer of the file with at least one line or polygon feature. */
struct GisSectionLayer {
    QString name;                        ///< The layer's name.
    QString unit;                        ///< The CRS's linear unit name; "degree" for a geographic
                                         ///< CRS; empty without a CRS.
    bool geographic = false;             ///< Coordinates are latitude and longitude.
    QStringList fields;                  ///< Attribute field names.
    QVector<GisSectionFeature> features; ///< In file order, one entry per part.
};

/**
 * @brief Every layer of a GIS file that has a line or polygon feature.
 *
 * Points are skipped, as are lines of fewer than two points and rings of fewer than three. A
 * multi-part feature is listed one part at a time. Curves are densified by GDAL.
 * @param[in] path The file.
 * @param[out] error Receives the reason when the list is empty; names the file. May be null.
 * @return The layers in file order; empty when the file cannot be read or has no such feature.
 */
QVector<GisSectionLayer> readBoundaryLayers(const QString &path, QString *error);

/**
 * @brief The boundary \p feature describes, read with \p axes.
 *
 * A ring is its points as (x, y): the section's open flag is left to the caller. A line is an
 * open channel built as a transect is (transectBoundary()): vertical walls up to its higher end,
 * closed by the top edge, the invert at y = 0. With DistanceZ the offset is the distance along
 * the line in plan, from its first point, and the elevation is z.
 * @return The vertices; empty when they enclose no height (a flat line) or for DistanceZ on a ring.
 */
QVector<SectionVertex> gisFeatureBoundary(const GisSectionFeature &feature, GisSectionAxes axes);

} // namespace openswmmvis::sectiongeometry

#endif // OPENSWMMVIS_SECTIONGEOMETRY_SECTIONBOUNDARYGIS_H
