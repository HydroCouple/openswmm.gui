/**
 * @file      test_scene_geoframe.cpp
 * @brief     3D globe viewer P2.1: the scene's world frame against PROJ, and the anchor rule.
 * @details   Plan section 4.4 and P2 sub-plan section 4. The closed-form WGS84 conversion must agree
 *            with PROJ to 0.1 mm at the test sites and four extreme points; a canvas point must land
 *            where PROJ puts it; and a float vertex 16 km from its anchor (a 32 km batch) must stay
 *            within 1.1 mm, the G0a measurement. A report goes to SCENE_TEST_OUTPUT.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/spatialreferencesystem.h"
#include "scene/geoframe.h"

#include <cpl_error.h>
#include <ogr_spatialref.h>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

using namespace openswmmvis::scene;

namespace
{

/*! \brief A test position: longitude, latitude, height. */
struct Site {
    const char *name;
    double lon;
    double lat;
    double height;
};

/*! \brief The sites of the sub-plan: the two models' regions and four extreme points. */
const Site kSites[] = {
    {"bellinge", 10.43, 55.32, 20.0},
    {"site (Lake Powell)", -111.484, 36.9375, 1100.0},
    {"north pole", 0.0, 90.0, 0.0},
    {"south pole, deep", 45.0, -90.0, -430.0},
    {"antimeridian, Everest height", 179.9999, 0.0, 8848.0},
    {"Web Mercator edge, orbit height", -179.9999, -85.0511, 2.0e7},
};

/*! \brief A PROJ transformation between two EPSG codes, traditional axis order. */
struct ProjTransform {
    OGRSpatialReference source;
    OGRSpatialReference target;
    std::unique_ptr<OGRCoordinateTransformation, void (*)(OGRCoordinateTransformation *)> ct{
        nullptr, [](OGRCoordinateTransformation *t) { OGRCoordinateTransformation::DestroyCT(t); }};

    ProjTransform(int from, int to)
    {
        source.importFromEPSG(from);
        target.importFromEPSG(to);
        source.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        target.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        ct.reset(OGRCreateCoordinateTransformation(&source, &target));
    }

    bool apply(double &x, double &y, double &z) const { return ct && ct->Transform(1, &x, &y, &z); }
};

QString outputDir()
{
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT);
    QDir().mkpath(dir);
    return dir;
}

} // namespace

class TestSceneGeoFrame : public QObject
{
    Q_OBJECT

private:
    QJsonObject m_report;

private slots:
    void closedFormMatchesProj();
    void inverseRoundTrips();
    void canvasPointLandsWherePROJPutsIt();
    void framesWithoutAnEarthCrsAreFlat();
    void localBasisIsOrthonormal();
    void anchoredFloatVerticesStayWithinG0a();
    void rayMeetsTheEllipsoid();
    void gridNorthFollowsTheProjection();
    void pointsOutsideTheProjectionFailQuietly();
    void cleanupTestCase();
};

void TestSceneGeoFrame::closedFormMatchesProj()
{
    // WGS 84 3D (lon, lat, ellipsoidal height) to WGS 84 geocentric.
    ProjTransform proj(4979, 4978);
    QVERIFY2(proj.ct, "PROJ has no EPSG:4979 -> EPSG:4978 transformation");
    QJsonArray rows;
    for (const Site &site : kSites) {
        double x = site.lon;
        double y = site.lat;
        double z = site.height;
        QVERIFY(proj.apply(x, y, z));
        const Vec3d ours = GeoFrame::ecefFromGeodetic(site.lon, site.lat, site.height);
        const double errorMm = (ours - Vec3d{x, y, z}).length() * 1000.0;
        rows.append(
            QJsonObject{{QStringLiteral("site"), site.name}, {QStringLiteral("errorMm"), errorMm}});
        QVERIFY2(errorMm <= 0.1,
                 qPrintable(QStringLiteral("%1: %2 mm from PROJ").arg(site.name).arg(errorMm)));
    }
    m_report.insert(QStringLiteral("closedFormVsProj"), rows);
}

void TestSceneGeoFrame::inverseRoundTrips()
{
    QJsonArray rows;
    for (const Site &site : kSites) {
        const Vec3d ecef = GeoFrame::ecefFromGeodetic(site.lon, site.lat, site.height);
        const GeoPoint back = GeoFrame::geodeticFromEcef(ecef);
        const double errorMm =
            (GeoFrame::ecefFromGeodetic(back.lon, back.lat, back.height) - ecef).length() * 1000.0;
        rows.append(
            QJsonObject{{QStringLiteral("site"), site.name}, {QStringLiteral("errorMm"), errorMm}});
        QVERIFY2(errorMm <= 0.1,
                 qPrintable(QStringLiteral("%1: %2 mm").arg(site.name).arg(errorMm)));
        QVERIFY2(std::abs(back.height - site.height) <= 1.0e-4,
                 qPrintable(QStringLiteral("%1: height %2").arg(site.name).arg(back.height)));
    }
    m_report.insert(QStringLiteral("inverseRoundTrip"), rows);
}

void TestSceneGeoFrame::canvasPointLandsWherePROJPutsIt()
{
    // Bellinge's canvas CRS, ETRS89 / UTM 32N; PROJ straight to geocentric.
    SpatialReferenceSystem utm(QStringLiteral("EPSG"), 25832);
    QVERIFY(utm.ogrSpatialReference());
    GeoFrame frame(&utm);
    QVERIFY(frame.isGlobe());
    QCOMPARE(frame.metersPerUnit(), 1.0);
    ProjTransform proj(25832, 4978);
    QVERIFY(proj.ct);
    QJsonArray rows;
    for (const auto &[ex, ny] : {std::pair{580000.0, 6135000.0}, std::pair{575123.4, 6129876.5}}) {
        Vec3d world;
        QVERIFY(frame.canvasToWorld(ex, ny, 0.0, world));
        double x = ex;
        double y = ny;
        double z = 0.0;
        QVERIFY(proj.apply(x, y, z));
        // ETRS89 and WGS 84 are one datum to PROJ here (no time-dependent transformation).
        const double errorMm = (world - Vec3d{x, y, z}).length() * 1000.0;
        rows.append(errorMm);
        QVERIFY2(errorMm <= 0.1, qPrintable(QStringLiteral("%1 mm").arg(errorMm)));
        double bx = 0.0;
        double by = 0.0;
        double bh = 0.0;
        QVERIFY(frame.worldToCanvas(world, bx, by, bh));
        QVERIFY(std::hypot(bx - ex, by - ny) <= 1.0e-4);
        QVERIFY(std::abs(bh) <= 1.0e-4);
    }
    m_report.insert(QStringLiteral("canvasVsProjMm"), rows);

    // A geographic canvas: degrees in, the same Earth out.
    SpatialReferenceSystem wgs84(QStringLiteral("EPSG"), 4326);
    GeoFrame geographic(&wgs84);
    QVERIFY(geographic.isGlobe());
    Vec3d world;
    QVERIFY(geographic.canvasToWorld(10.43, 55.32, 20.0, world));
    QVERIFY((world - GeoFrame::ecefFromGeodetic(10.43, 55.32, 20.0)).length() <= 1.0e-4);
}

void TestSceneGeoFrame::framesWithoutAnEarthCrsAreFlat()
{
    const GeoFrame none;
    QVERIFY(!none.isGlobe());
    const GeoFrame nullSrs(nullptr);
    QVERIFY(!nullSrs.isGlobe());
    std::unique_ptr<SpatialReferenceSystem> local(
        SpatialReferenceSystem::localFromMapUnits(QStringLiteral("FEET")));
    QVERIFY(local);
    const GeoFrame flat(local.get());
    QVERIFY(!flat.isGlobe());
    Vec3d world;
    QVERIFY(flat.canvasToWorld(1234.5, -678.25, 3.0, world));
    QCOMPARE(world.x, 1234.5);
    QCOMPARE(world.y, -678.25);
    QCOMPARE(world.z, 3.0);
    QCOMPARE(flat.upAt(world).z, 1.0);
    QCOMPARE(flat.northAt(world).y, 1.0);
    QCOMPARE(flat.eastAt(world).x, 1.0);
    QCOMPARE(flat.gridNorthHeading(world), 0.0);
    const auto hit = flat.intersectSurface({10.0, 20.0, 100.0}, Vec3d{0.6, 0.0, -0.8}, 4.0);
    QVERIFY(hit);
    QVERIFY(std::abs(hit->z - 4.0) < 1.0e-12);
    QVERIFY(std::abs(hit->x - (10.0 + 0.6 * 120.0)) < 1.0e-9);
}

void TestSceneGeoFrame::localBasisIsOrthonormal()
{
    for (const Site &site : kSites) {
        if (std::abs(site.lat) >= 90.0)
            continue;
        const Vec3d up = GeoFrame::normalAt(site.lon, site.lat);
        const Vec3d north = GeoFrame::northAt(site.lon, site.lat);
        const Vec3d east = GeoFrame::eastAt(site.lon);
        QVERIFY(std::abs(up.length() - 1.0) < 1.0e-12);
        QVERIFY(std::abs(up.dot(north)) < 1.0e-12);
        QVERIFY(std::abs(up.dot(east)) < 1.0e-12);
        QVERIFY(std::abs(north.dot(east)) < 1.0e-12);
        // Right-handed east, north, up.
        QVERIFY((east.cross(north) - up).length() < 1.0e-12);
    }
}

void TestSceneGeoFrame::anchoredFloatVerticesStayWithinG0a()
{
    QCOMPARE(GeoFrame::kAnchorSpan, 32000.0);
    // G0a (HydroCoupleComposer tests/gui/test_spike_globe.cpp): a 32 km tile at Lake Powell,
    // 129 x 129 points at four heights, float offsets from the tile's center anchor.
    constexpr double lon0 = -111.4840;
    constexpr double lat0 = 36.9375;
    const double sideKm = GeoFrame::kAnchorSpan / 1000.0;
    const Vec3d anchor = GeoFrame::ecefFromGeodetic(lon0, lat0, 0.0);
    const double halfLat = sideKm / 2.0 / 111.0;
    const double halfLon = sideKm / 2.0 / (111.0 * std::cos(lat0 * kDegree));
    constexpr int side = 129;
    double worst = 0.0;
    for (int j = 0; j < side; ++j)
        for (int i = 0; i < side; ++i)
            for (const double h : {-200.0, 0.0, 1100.0, 3000.0}) {
                const Vec3d p =
                    GeoFrame::ecefFromGeodetic(lon0 - halfLon + 2.0 * halfLon * i / (side - 1),
                                               lat0 - halfLat + 2.0 * halfLat * j / (side - 1), h);
                const Vec3d r = p - anchor;
                const Vec3d f{double(float(r.x)), double(float(r.y)), double(float(r.z))};
                worst = std::max(worst, (f - r).length());
            }
    const Vec3d far = GeoFrame::ecefFromGeodetic(lon0, lat0, 1100.0);
    const double unanchored =
        (Vec3d{double(float(far.x)), double(float(far.y)), double(float(far.z))} - far).length();
    m_report.insert(QStringLiteral("anchor32kmWorstMm"), worst * 1000.0);
    m_report.insert(QStringLiteral("noAnchorMm"), unanchored * 1000.0);
    QVERIFY2(worst * 1000.0 <= 1.1, qPrintable(QStringLiteral("%1 mm").arg(worst * 1000.0)));
    // Without an anchor the same point is off by centimeters: the anchor is what holds it.
    QVERIFY(unanchored * 1000.0 > 10.0);
}

void TestSceneGeoFrame::rayMeetsTheEllipsoid()
{
    SpatialReferenceSystem utm(QStringLiteral("EPSG"), 25832);
    GeoFrame frame(&utm);
    QVERIFY(frame.isGlobe());
    // Straight down from 1000 km over Bellinge, at the ground and 500 m up.
    const Vec3d up = GeoFrame::normalAt(10.43, 55.32);
    const Vec3d eye = GeoFrame::ecefFromGeodetic(10.43, 55.32, 1.0e6);
    for (const double h : {0.0, 500.0}) {
        const auto hit = frame.intersectSurface(eye, -up, h);
        QVERIFY(hit);
        const GeoPoint g = GeoFrame::geodeticFromEcef(*hit);
        // The raised surface is the ellipsoid with both axes grown by h: within 0.7 mm of the
        // true height h at 500 m.
        QVERIFY2(std::abs(g.height - h) < (h == 0.0 ? 1.0e-6 : 1.0e-3),
                 qPrintable(QString::number(g.height)));
        QVERIFY(std::abs(g.lat - 55.32) < 1.0e-9);
        QVERIFY(std::abs(g.lon - 10.43) < 1.0e-9);
    }
    // Looking up misses; looking past the limb misses.
    QVERIFY(!frame.intersectSurface(eye, up));
    QVERIFY(!frame.intersectSurface(eye, GeoFrame::northAt(10.43, 55.32)));
}

void TestSceneGeoFrame::gridNorthFollowsTheProjection()
{
    // UTM 32N's central meridian is 9 E; Bellinge, at 10.4 E and 55.3 N, has a grid convergence of
    // about (10.43 - 9) x sin(55.32 degrees) = 1.18 degrees: grid north lies east of true north.
    SpatialReferenceSystem utm(QStringLiteral("EPSG"), 25832);
    GeoFrame frame(&utm);
    const double heading = frame.gridNorthHeading(GeoFrame::ecefFromGeodetic(10.43, 55.32));
    m_report.insert(QStringLiteral("bellingeGridNorthDegrees"), heading);
    QVERIFY2(heading > 1.1 && heading < 1.25, qPrintable(QString::number(heading)));
    // On the central meridian grid and true north agree.
    QVERIFY(std::abs(frame.gridNorthHeading(GeoFrame::ecefFromGeodetic(9.0, 55.32))) < 1.0e-6);
    // A geographic canvas: +Y is true north everywhere.
    SpatialReferenceSystem wgs84(QStringLiteral("EPSG"), 4326);
    GeoFrame geographic(&wgs84);
    QVERIFY(std::abs(geographic.gridNorthHeading(GeoFrame::ecefFromGeodetic(10.43, 55.32))) <
            1.0e-6);
}

void TestSceneGeoFrame::pointsOutsideTheProjectionFailQuietly()
{
    // UTM 32N is defined to about 80 degrees either side of its central meridian (9 E) at the
    // equator. Following the 2D canvas samples points past that edge: opening Bellinge in the 3D
    // scene printed six "Point outside of projection domain" GDAL errors (2D: none). Such a point
    // is an answer, not an error: the frame returns false without a GDAL error.
    SpatialReferenceSystem utm(QStringLiteral("EPSG"), 25832);
    GeoFrame frame(&utm);
    QVERIFY(frame.isGlobe());
    static int errors = 0;
    errors = 0;
    CPLPushErrorHandler([](CPLErr, CPLErrorNum, const char *) { ++errors; });
    double x = 0.0;
    double y = 0.0;
    double lon = 0.0;
    double lat = 0.0;
    const bool forward = frame.geodeticToCanvas(95.0, 0.0, x, y);        // 86 degrees east of 9 E.
    const bool inverse = frame.canvasToGeodetic(5.0e7, 6.0e6, lon, lat); // 49,500 km east.
    CPLPopErrorHandler();
    QVERIFY(!forward);
    QVERIFY(!inverse);
    QCOMPARE(errors, 0);
    // Inside the domain the frame still answers.
    QVERIFY(frame.geodeticToCanvas(10.43, 55.32, x, y));
    QVERIFY(frame.canvasToGeodetic(x, y, lon, lat));
    QVERIFY(std::abs(lon - 10.43) < 1.0e-9 && std::abs(lat - 55.32) < 1.0e-9);
}

void TestSceneGeoFrame::cleanupTestCase()
{
    QFile file(outputDir() + QStringLiteral("/test_scene_geoframe.json"));
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        file.write(QJsonDocument(m_report).toJson());
}

QTEST_GUILESS_MAIN(TestSceneGeoFrame)
#include "test_scene_geoframe.moc"
