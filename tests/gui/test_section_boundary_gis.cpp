/**
 * @file      test_section_boundary_gis.cpp
 * @brief     Issue #19 — a section boundary read from the line and polygon features of a GIS file.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The fixtures are section_geometry/cut_lines.geojson and section_shapes.geojson; sections.gpkg
 * and the files written here go to SECTION_BOUNDARY_GIS_OUT (tests/output/section_boundary_gis).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "sectiongeometry/sectionboundarygis.h"

#include "section_gis_fixture.h"

#include <QDir>
#include <QFile>
#include <QTest>

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <cmath>

using namespace openswmmvis::sectiongeometry;

namespace
{

QString outputDir()
{
    const QString dir = QStringLiteral(SECTION_BOUNDARY_GIS_OUT);
    QDir().mkpath(dir);
    return dir;
}

QString writeText(const QString &name, const QByteArray &text)
{
    QFile file(QDir(outputDir()).filePath(name));
    if (!file.open(QIODevice::WriteOnly))
        return QString();
    file.write(text);
    return file.fileName();
}

QString describe(const QVector<SectionVertex> &v)
{
    QStringList rows;
    for (const SectionVertex &p : v)
        rows << QStringLiteral("(%1, %2, %3)")
                    .arg(p.x, 0, 'g', 17)
                    .arg(p.y, 0, 'g', 17)
                    .arg(p.bulge, 0, 'g', 17);
    return rows.join(QLatin1Char(' '));
}

/*! The feature of \p layer whose "name" is \p name and whose part is \p part. */
const GisSectionFeature *featureNamed(const GisSectionLayer &layer, const QString &name,
                                      int part = 1)
{
    const qsizetype field = layer.fields.indexOf(QStringLiteral("name"));
    for (const GisSectionFeature &f : layer.features)
        if (f.values.value(field) == name && f.part == part)
            return &f;
    return nullptr;
}

} // namespace

class TestSectionBoundaryGis : public QObject
{
    Q_OBJECT

    QString m_gpkg;
    QVector<GisSectionLayer> m_layers;

private slots:
    void initTestCase()
    {
        m_gpkg = sectiongisfixture::buildSectionsGpkg(outputDir());
        QVERIFY2(!m_gpkg.isEmpty(), "sections.gpkg could not be built from the GeoJSON fixtures");
        QString error;
        m_layers = readBoundaryLayers(m_gpkg, &error);
        QVERIFY2(m_layers.size() == 2, qPrintable(error));
    }

    void readsLayersFeaturesAndUnits()
    {
        const GisSectionLayer &lines = m_layers.at(0);
        const GisSectionLayer &shapes = m_layers.at(1);
        QCOMPARE(lines.name, QStringLiteral("cut_lines"));
        QCOMPARE(shapes.name, QStringLiteral("shapes"));
        QCOMPARE(lines.unit, QStringLiteral("metre")); // EPSG:32617
        QVERIFY(!lines.geographic);
        QVERIFY(lines.fields.contains(QStringLiteral("name")));
        QVERIFY(lines.fields.contains(QStringLiteral("station")));

        // Three surveyed lines with z, in file order.
        QCOMPARE(lines.features.size(), 3);
        const qsizetype name = lines.fields.indexOf(QStringLiteral("name"));
        QStringList names;
        for (const GisSectionFeature &f : lines.features) {
            names << f.values.value(name);
            QVERIFY(!f.ring);
            QVERIFY(f.hasZ);
            QCOMPARE(f.parts, 1);
        }
        QCOMPARE(names, (QStringList{QStringLiteral("XS-100"), QStringLiteral("XS-200"),
                                     QStringLiteral("XS-DENSE")}));
        const QVector<GisPoint> xs200{{500100, 4100100, 104},
                                      {500103, 4100104, 101},
                                      {500106, 4100108, 100},
                                      {500109, 4100112, 101.25},
                                      {500112, 4100116, 103}};
        QVERIFY(lines.features.at(1).points == xs200);
        QCOMPARE(lines.features.at(2).points.size(), 61);

        // The ring without its closing repeat, a multipolygon one part at a time, a 2D line; the
        // point is skipped.
        QCOMPARE(shapes.features.size(), 4);
        const GisSectionFeature *ring = featureNamed(shapes, QStringLiteral("PIPE-RING"));
        QVERIFY(ring && ring->ring && !ring->hasZ);
        QVERIFY(ring->points == (QVector<GisPoint>{{0, 0, 0}, {0, 2, 0}, {3, 2, 0}, {3, 0, 0}}));
        const GisSectionFeature *twin1 = featureNamed(shapes, QStringLiteral("TWIN"), 1);
        const GisSectionFeature *twin2 = featureNamed(shapes, QStringLiteral("TWIN"), 2);
        QVERIFY(twin1 && twin2);
        QCOMPARE(twin1->parts, 2);
        QCOMPARE(twin2->parts, 2);
        QCOMPARE(twin1->fid, twin2->fid);
        QVERIFY(twin2->ring &&
                twin2->points == (QVector<GisPoint>{{5, 0, 0}, {7, 0, 0}, {7, 1, 0}, {5, 1, 0}}));
        const GisSectionFeature *profile = featureNamed(shapes, QStringLiteral("PROFILE"));
        QVERIFY(profile && !profile->ring && !profile->hasZ);
        QVERIFY(!featureNamed(shapes, QStringLiteral("MARK")));
    }

    void surveyedLineByDistanceAndZ()
    {
        // Distance along the plan line (a 3-4-5 diagonal) is the offset, z the elevation; the
        // lower right end gets a wall up to the left end's height; the invert is at 0.
        const GisSectionFeature *xs200 = featureNamed(m_layers.at(0), QStringLiteral("XS-200"));
        QVERIFY(xs200);
        const QVector<SectionVertex> expected{{0, 4, 0},     {5, 1, 0},  {10, 0, 0},
                                              {15, 1.25, 0}, {20, 3, 0}, {20, 4, 0}};
        const QVector<SectionVertex> got = gisFeatureBoundary(*xs200, GisSectionAxes::DistanceZ);
        QVERIFY2(got == expected, qPrintable(describe(got)));

        // Both ends at the top: no wall.
        const GisSectionFeature *xs100 = featureNamed(m_layers.at(0), QStringLiteral("XS-100"));
        QVERIFY(xs100);
        const QVector<SectionVertex> both = gisFeatureBoundary(*xs100, GisSectionAxes::DistanceZ);
        QVERIFY2(both ==
                     (QVector<SectionVertex>{{0, 4.5, 0}, {4, 0.5, 0}, {6, 0, 0}, {10, 4.5, 0}}),
                 qPrintable(describe(both)));
    }

    void drawnLineByXAndY()
    {
        const GisSectionFeature *profile = featureNamed(m_layers.at(1), QStringLiteral("PROFILE"));
        QVERIFY(profile);
        const QVector<SectionVertex> got = gisFeatureBoundary(*profile, GisSectionAxes::XY);
        QVERIFY2(got == (QVector<SectionVertex>{
                            {0, 3, 0}, {2, 0.5, 0}, {4, 0, 0}, {6, 1, 0}, {6, 3, 0}}),
                 qPrintable(describe(got)));
        // A line without z has no elevation to read by distance.
        QVERIFY(gisFeatureBoundary(*profile, GisSectionAxes::DistanceZ).isEmpty());
    }

    void ringKeepsItsVerticesAsStored()
    {
        // Winding and the invert are the engine's to settle; the ring is taken as drawn.
        const GisSectionFeature *ring = featureNamed(m_layers.at(1), QStringLiteral("PIPE-RING"));
        QVERIFY(ring);
        const QVector<SectionVertex> got = gisFeatureBoundary(*ring, GisSectionAxes::XY);
        QVERIFY2(got == (QVector<SectionVertex>{{0, 0, 0}, {0, 2, 0}, {3, 2, 0}, {3, 0, 0}}),
                 qPrintable(describe(got)));
        QVERIFY(gisFeatureBoundary(*ring, GisSectionAxes::DistanceZ).isEmpty());
    }

    void curvesAreDensified()
    {
        // A circular arc, the lower half of the unit circle about (1, 1), in a GeoPackage.
        const QString path = QDir(outputDir()).filePath(QStringLiteral("arcs.gpkg"));
        QFile::remove(path);
        {
            GDALDriver *driver = GetGDALDriverManager()->GetDriverByName("GPKG");
            QVERIFY(driver);
            GDALDatasetUniquePtr ds(
                driver->Create(path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr));
            QVERIFY(ds);
            OGRLayer *layer = ds->CreateLayer("arcs", nullptr, wkbCircularString, nullptr);
            QVERIFY(layer);
            OGRFeature feature(layer->GetLayerDefn());
            OGRGeometry *arc = nullptr;
            QCOMPARE(
                OGRGeometryFactory::createFromWkt("CIRCULARSTRING (0 1,1 0,2 1)", nullptr, &arc),
                OGRERR_NONE);
            feature.SetGeometryDirectly(arc);
            QCOMPARE(layer->CreateFeature(&feature), OGRERR_NONE);
        }
        QString error;
        const QVector<GisSectionLayer> layers = readBoundaryLayers(path, &error);
        QVERIFY2(layers.size() == 1 && layers.first().features.size() == 1, qPrintable(error));
        const GisSectionFeature &f = layers.first().features.first();
        QVERIFY(!f.ring);
        QVERIFY2(f.points.size() > 3, qPrintable(QString::number(f.points.size())));
        QCOMPARE(f.points.first(), (GisPoint{0, 1, 0}));
        QCOMPARE(f.points.last(), (GisPoint{2, 1, 0}));
        for (const GisPoint &p : f.points)
            QVERIFY(std::abs(std::hypot(p.x - 1.0, p.y - 1.0) - 1.0) < 1e-9);
    }

    void geographicLayerIsFlagged()
    {
        // A GeoJSON without a crs member is WGS 84: its unit is the degree.
        const QString path = writeText(
            QStringLiteral("no_crs.geojson"),
            R"({"type":"FeatureCollection","features":[{"type":"Feature","properties":{},)"
            R"("geometry":{"type":"LineString","coordinates":[[0,3],[2,0],[4,3]]}}]})");
        QString error;
        const QVector<GisSectionLayer> layers = readBoundaryLayers(path, &error);
        QVERIFY2(layers.size() == 1, qPrintable(error));
        QVERIFY(layers.first().geographic);
        QCOMPARE(layers.first().unit, QStringLiteral("degree"));
    }

    void unreadableFilesSayWhy()
    {
        QString error;
        const QString missing = QDir(outputDir()).filePath(QStringLiteral("missing.gpkg"));
        QVERIFY(readBoundaryLayers(missing, &error).isEmpty());
        QVERIFY2(error.contains(QStringLiteral("missing.gpkg")), qPrintable(error));

        const QString points = writeText(
            QStringLiteral("points_only.geojson"),
            R"({"type":"FeatureCollection","features":[{"type":"Feature","properties":{},)"
            R"("geometry":{"type":"Point","coordinates":[1,1]}}]})");
        error.clear();
        QVERIFY(readBoundaryLayers(points, &error).isEmpty());
        QVERIFY2(error.contains(QStringLiteral("points_only.geojson")) &&
                     error.contains(QStringLiteral("line or polygon")),
                 qPrintable(error));
    }
};

QTEST_GUILESS_MAIN(TestSectionBoundaryGis)
#include "test_section_boundary_gis.moc"
