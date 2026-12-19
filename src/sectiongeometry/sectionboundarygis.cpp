/**
 * @file      sectionboundarygis.cpp
 * @brief     Issue #19 — a section boundary read from the line and polygon features of a GIS file.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "sectiongeometry/sectionboundarygis.h"

#include "sectiongeometry/sectionconversion.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QPair>

#include <gdal_priv.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <cmath>
#include <memory>

namespace openswmmvis::sectiongeometry
{

namespace
{

QString tr(const char *source)
{
    return QCoreApplication::translate("sectiongeometry", source);
}

void registerDrivers()
{
    static const bool registered = [] {
        GDALAllRegister();
        return true;
    }();
    (void)registered;
}

/*! The points of \p curve; a ring without the repeat of its first point at the end. */
QVector<GisPoint> pointsOf(const OGRSimpleCurve &curve, bool ring)
{
    QVector<GisPoint> points;
    points.reserve(curve.getNumPoints());
    for (int i = 0; i < curve.getNumPoints(); ++i)
        points.push_back({curve.getX(i), curve.getY(i), curve.getZ(i)});
    if (ring && points.size() > 1 && points.front().x == points.back().x &&
        points.front().y == points.back().y)
        points.removeLast();
    return points;
}

/*! The lines and exterior rings of the linear geometry \p g, in order: (points, ring). */
void collectParts(const OGRGeometry &g, QVector<QPair<QVector<GisPoint>, bool>> *parts)
{
    switch (wkbFlatten(g.getGeometryType())) {
    case wkbLineString:
        parts->push_back({pointsOf(*g.toLineString(), false), false});
        break;
    case wkbPolygon:
        if (const OGRLinearRing *ring = g.toPolygon()->getExteriorRing())
            parts->push_back({pointsOf(*ring, true), true});
        break;
    case wkbMultiLineString:
    case wkbMultiPolygon:
    case wkbGeometryCollection:
        for (const OGRGeometry *part : *g.toGeometryCollection())
            if (part)
                collectParts(*part, parts);
        break;
    default:
        break; // points, and nothing else describes a boundary
    }
}

} // namespace

QVector<GisSectionLayer> readBoundaryLayers(const QString &path, QString *error)
{
    registerDrivers();
    QString reason;
    QVector<GisSectionLayer> layers;
    GDALDatasetUniquePtr ds(
        GDALDataset::Open(path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (!ds) {
        reason = tr("Cannot open %1 as a GIS file.").arg(QDir::toNativeSeparators(path));
    } else {
        for (OGRLayer *layer : ds->GetLayers()) {
            GisSectionLayer out;
            out.name = QString::fromUtf8(layer->GetName());
            if (const OGRSpatialReference *srs = layer->GetSpatialRef()) {
                const char *unit = nullptr;
                out.geographic = srs->IsGeographic();
                if (out.geographic)
                    srs->GetAngularUnits(&unit);
                else
                    srs->GetLinearUnits(&unit);
                out.unit = QString::fromUtf8(unit ? unit : "");
            }
            const OGRFeatureDefn *defn = layer->GetLayerDefn();
            for (int i = 0; i < defn->GetFieldCount(); ++i)
                out.fields << QString::fromUtf8(defn->GetFieldDefn(i)->GetNameRef());
            layer->ResetReading();
            for (const auto &feature : *layer) {
                const OGRGeometry *g = feature->GetGeometryRef();
                if (!g)
                    continue;
                // A curve comes in densified: these boundaries are made of straight segments.
                std::unique_ptr<OGRGeometry> linear;
                if (g->hasCurveGeometry()) {
                    linear.reset(g->getLinearGeometry());
                    if (!linear)
                        continue;
                    g = linear.get();
                }
                QVector<QPair<QVector<GisPoint>, bool>> parts;
                collectParts(*g, &parts);
                QStringList values;
                for (int i = 0; i < defn->GetFieldCount(); ++i)
                    values << (feature->IsFieldSetAndNotNull(i)
                                   ? QString::fromUtf8(feature->GetFieldAsString(i))
                                   : QString());
                for (int k = 0; k < parts.size(); ++k) {
                    const auto &[points, ring] = parts.at(k);
                    if (points.size() < (ring ? 3 : 2))
                        continue;
                    GisSectionFeature f;
                    f.fid = feature->GetFID();
                    f.part = k + 1;
                    f.parts = int(parts.size());
                    f.ring = ring;
                    f.hasZ = g->Is3D();
                    f.values = values;
                    f.points = points;
                    out.features.push_back(std::move(f));
                }
            }
            if (!out.features.isEmpty())
                layers.push_back(std::move(out));
        }
        if (layers.isEmpty())
            reason = tr("%1 has no line or polygon features.").arg(QFileInfo(path).fileName());
    }
    if (error)
        *error = reason;
    return layers;
}

QVector<SectionVertex> gisFeatureBoundary(const GisSectionFeature &feature, GisSectionAxes axes)
{
    if (feature.ring) {
        if (axes != GisSectionAxes::XY)
            return {};
        QVector<SectionVertex> v;
        v.reserve(feature.points.size());
        for (const GisPoint &p : feature.points)
            v.push_back({p.x, p.y, 0.0});
        return v;
    }
    QVector<QPair<double, double>> profile;
    profile.reserve(feature.points.size());
    double along = 0.0;
    for (qsizetype i = 0; i < feature.points.size(); ++i) {
        const GisPoint &p = feature.points.at(i);
        if (axes == GisSectionAxes::XY) {
            profile.push_back({p.x, p.y});
            continue;
        }
        if (i > 0) {
            const GisPoint &q = feature.points.at(i - 1);
            along += std::hypot(p.x - q.x, p.y - q.y);
        }
        profile.push_back({along, p.z});
    }
    return transectBoundary(profile, 1.0);
}

} // namespace openswmmvis::sectiongeometry
