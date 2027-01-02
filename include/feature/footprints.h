/**
 * @file      footprints.h
 * @brief     Polygons of a vector layer in another projection: the building outlines cut out of a
 *            mesh, and the roofs made from them.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_FEATURE_FOOTPRINTS_H
#define OPENSWMMVIS_FEATURE_FOOTPRINTS_H

#include <QPolygonF>
#include <QString>
#include <QVector>

namespace openswmmvis::feature
{

struct FootprintSource {
    QString path;      ///< OGR data source.
    QString layerName; ///< Empty = first layer.
    QString crsWkt;    ///< The layer's projection; empty = already in the target's.
    QString nameField; ///< Attribute read into Footprint::name; empty = none.
};

/*! One polygon. A multipart feature gives one per part, all with the feature's name. */
struct Footprint {
    QString name;
    QPolygonF outline;         ///< Closed exterior ring.
    QVector<QPolygonF> courts; ///< Interior rings.
    double area = 0;           ///< Without the courts, in square target units.
};

/*! Read every polygon of @p source in the @p targetWkt projection, invalid ones repaired. Opens its
 *  own GDAL handle, so any thread may call it. @return False with @p problem set when the layer
 *  cannot be read or projected. */
bool readFootprints(const FootprintSource &source, const QString &targetWkt,
                    QVector<Footprint> *out, QString *problem);

} // namespace openswmmvis::feature

#endif // OPENSWMMVIS_FEATURE_FOOTPRINTS_H
