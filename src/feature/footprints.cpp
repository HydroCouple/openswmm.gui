/**
 * @file      footprints.cpp
 * @brief     Polygons of a vector layer in another projection.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "feature/footprints.h"

#include <QObject>
#include <QScopeGuard>

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

namespace openswmmvis::feature
{

bool readFootprints(const FootprintSource &source, const QString &targetWkt,
                    QVector<Footprint> *out, QString *problem)
{
    const QString label = source.layerName.isEmpty() ? source.path : source.layerName;
    OGRSpatialReference from, to;
    from.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    to.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    OGRCoordinateTransformation *ct = nullptr;
    const auto destroyCT = qScopeGuard([&ct] {
        if (ct)
            OGRCoordinateTransformation::DestroyCT(ct);
    });
    if (!source.crsWkt.isEmpty() && !targetWkt.isEmpty() &&
        (from.importFromWkt(source.crsWkt.toUtf8().constData()) != OGRERR_NONE ||
         to.importFromWkt(targetWkt.toUtf8().constData()) != OGRERR_NONE ||
         (!from.IsSame(&to) && !(ct = OGRCreateCoordinateTransformation(&from, &to))))) {
        *problem = QObject::tr("The building layer %1 cannot be transformed to the model's "
                               "projection.")
                       .arg(label);
        return false;
    }
    GDALDatasetUniquePtr ds(
        GDALDataset::Open(source.path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    OGRLayer *layer = nullptr;
    if (ds)
        layer = source.layerName.isEmpty()
                    ? ds->GetLayer(0)
                    : ds->GetLayerByName(source.layerName.toUtf8().constData());
    if (!layer) {
        *problem = QObject::tr("The building layer %1 could not be read.").arg(label);
        return false;
    }
    const int field = source.nameField.isEmpty()
                          ? -1
                          : layer->GetLayerDefn()->GetFieldIndex(
                                source.nameField.toUtf8().constData());
    layer->ResetReading();
    while (OGRFeatureUniquePtr feature{layer->GetNextFeature()}) {
        if (!feature->GetGeometryRef())
            continue;
        OGRGeometryUniquePtr geometry(feature->GetGeometryRef()->clone());
        geometry->flattenTo2D();
        if (ct && geometry->transform(ct) != OGRERR_NONE) {
            *problem = QObject::tr("A building in %1 cannot be transformed to the model's "
                                   "projection.")
                           .arg(label);
            return false;
        }
        if (!geometry->IsValid())
            geometry.reset(geometry->MakeValid());
        if (!geometry)
            continue;
        const auto add = [&](const OGRGeometry *part) {
            if (wkbFlatten(part->getGeometryType()) != wkbPolygon || part->IsEmpty())
                return;
            const auto points = [](const OGRLinearRing *ring) {
                QPolygonF p;
                for (int i = 0; i < ring->getNumPoints(); ++i)
                    p.append(QPointF(ring->getX(i), ring->getY(i)));
                return p;
            };
            const OGRPolygon *polygon = part->toPolygon();
            Footprint footprint;
            if (field >= 0 && feature->IsFieldSetAndNotNull(field))
                footprint.name = QString::fromUtf8(feature->GetFieldAsString(field)).trimmed();
            footprint.outline = points(polygon->getExteriorRing());
            for (int i = 0; i < polygon->getNumInteriorRings(); ++i)
                footprint.courts.append(points(polygon->getInteriorRing(i)));
            footprint.area = polygon->get_Area();
            out->append(footprint);
        };
        if (OGR_GT_IsSubClassOf(wkbFlatten(geometry->getGeometryType()), wkbGeometryCollection))
            for (const OGRGeometry *part : *geometry->toGeometryCollection())
                add(part);
        else
            add(geometry.get());
    }
    return true;
}

} // namespace openswmmvis::feature
