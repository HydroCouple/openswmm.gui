/**
 * @file      test_scene_meshbed.cpp
 * @brief     3D globe viewer, datum round (owner 2026-12-09, plan A5): LayerMeshBed, the 2D mesh's
 *            bed as the HeightField's ground without a terrain.
 * @details   A planar bed (20 m + 0.1 east + 0.05 north) over a 2 x 2 grid of squares, two
 *            triangles each, in EPSG:32632. The results layer gives each cell's bed (the mean of its
 *            vertices' beds), the mesh layer its barycentric bed times the model's meters per unit;
 *            outside the mesh there is no bed. A HeightField with the sampler is of the Mesh kind,
 *            stands on the bed exaggerated about the datum, and hit() lands there. A layer that
 *            went away leaves no bed.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "map/spatialreferencesystem.h"
#include "scene/geoframe.h"
#include "scene/heightfield.h"
#include "scene/meshbed.h"

#include <QTest>

#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

using namespace openswmmvis::scene;

namespace
{

constexpr double kX0 = 500000.0;  ///< EPSG:32632 easting of the mesh's southwest corner.
constexpr double kY0 = 6100000.0; ///< EPSG:32632 northing of the mesh's southwest corner.
constexpr double kSpacing = 10.0; ///< Vertex spacing, meters.
constexpr double kBase = 20.0;    ///< The bed at the southwest corner, meters.

/*! \brief The planar bed. */
double bedOf(double x, double y)
{
    return kBase + 0.1 * (x - kX0) + 0.05 * (y - kY0);
}

/*! \brief A 2 x 2 grid of squares, two triangles each, with the planar bed. */
class PlanarSource : public IMesh2DSource
{
public:
    PlanarSource()
    {
        for (int j = 0; j <= 2; ++j)
            for (int i = 0; i <= 2; ++i) {
                m_vx.push_back(kX0 + i * kSpacing);
                m_vy.push_back(kY0 + j * kSpacing);
                m_vz.push_back(bedOf(m_vx.back(), m_vy.back()));
            }
        const auto vid = [](int i, int j) { return j * 3 + i; };
        for (int j = 0; j < 2; ++j)
            for (int i = 0; i < 2; ++i) {
                m_tris.push_back({vid(i, j), vid(i + 1, j), vid(i + 1, j + 1)});
                m_tris.push_back({vid(i, j), vid(i + 1, j + 1), vid(i, j + 1)});
            }
    }
    int vertexCount() const override { return int(m_vx.size()); }
    int triangleCount() const override { return int(m_tris.size()); }
    int timeCount() const override { return 1; }
    bool readMeshGeometry(std::vector<double> &vx, std::vector<double> &vy, std::vector<double> &vz,
                          std::vector<std::array<int, 3>> &tris) override
    {
        vx = m_vx;
        vy = m_vy;
        vz = m_vz;
        tris = m_tris;
        return true;
    }
    bool readDepthsAt(int t, std::vector<float> &depths) override
    {
        if (t != 0)
            return false;
        depths.assign(m_tris.size(), 0.0f);
        return true;
    }
    openswmmvis::io::CoordinateReference coordinateReference() const override
    {
        openswmmvis::io::CoordinateReference ref;
        ref.crs = QStringLiteral("EPSG:32632");
        ref.metresPerModelUnit = 1.0;
        ref.storedUnits = QStringLiteral("m");
        ref.declared = true;
        return ref;
    }

    /*! \brief The same cells as a 2D mesh layer's mesh, as the app reads one from an .inp. */
    mesh::MeshResult meshResult() const
    {
        mesh::MeshResult result;
        for (std::size_t i = 0; i < m_vx.size(); ++i) {
            mesh::MeshVertex vertex;
            vertex.xy = QPointF(m_vx[i], m_vy[i]);
            vertex.z = m_vz[i];
            result.vertices.append(vertex);
        }
        for (const auto &tri : m_tris) {
            mesh::MeshTriangle triangle;
            triangle.v0 = tri[0];
            triangle.v1 = tri[1];
            triangle.v2 = tri[2];
            triangle.v3 = -1;
            result.triangles.append(triangle);
        }
        return result;
    }

private:
    std::vector<double> m_vx, m_vy, m_vz;
    std::vector<std::array<int, 3>> m_tris;
};

/*! \brief Longitude and latitude of a canvas (EPSG:32632) point. */
struct Geo {
    double lon = 0.0;
    double lat = 0.0;
};
Geo geoAt(const GeoFrame &frame, double x, double y)
{
    Geo g;
    frame.canvasToGeodetic(x, y, g.lon, g.lat);
    return g;
}

/*! \brief A ray from \p height meters over \p lon, \p lat straight down the ellipsoid normal. */
struct DownRay {
    Vec3d origin;
    Vec3d direction;
    DownRay(double lon, double lat, double height)
        : origin(GeoFrame::ecefFromGeodetic(lon, lat, height))
    {
        const Vec3d below = GeoFrame::ecefFromGeodetic(lon, lat, 0.0);
        direction = (below - origin) * (1.0 / (below - origin).length());
    }
};

constexpr double kInsideX = kX0 + 6.0; ///< Inside cell 0, the first square's lower triangle.
constexpr double kInsideY = kY0 + 3.0;
constexpr double kOutsideX = kX0 - 5.0;
constexpr double kOutsideY = kY0 - 5.0;

} // namespace

class TestSceneMeshBed : public QObject
{
    Q_OBJECT

private slots:
    void resultsBedIsTheCellsMean();
    void meshBedIsSampledOnItsPlane();
    void theFieldStandsOnTheBed();
    void aGoneLayerLeavesNoBed();
    void theSameGeometryKeepsItsRange();
};

void TestSceneMeshBed::resultsBedIsTheCellsMean()
{
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    QVERIFY(frame.isGlobe());
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<PlanarSource>());
    QCOMPARE(layer.cellCount(), 8);

    LayerMeshBed bed;
    QVERIFY(bed.isEmpty());
    QVERIFY(!bed.bedAt(0.0, 0.0));
    bed.setResults(&layer, &frame);
    QVERIFY(!bed.isEmpty());
    QCOMPARE(bed.source(), static_cast<const QObject *>(&layer));
    QCOMPARE(bed.geomRevision(), layer.geomRevision());
    QCOMPARE(bed.minBed(), kBase);       // the southwest vertex
    QCOMPARE(bed.maxBed(), kBase + 3.0); // the northeast vertex: 20 + 2 + 1
    // Cell 0 is {(0,0), (10,0), (10,10)}: beds 20, 21, 21.5.
    const Geo inside = geoAt(frame, kInsideX, kInsideY);
    const std::optional<double> z = bed.bedAt(inside.lon, inside.lat);
    QVERIFY(z);
    QVERIFY2(std::abs(*z - (20.0 + 21.0 + 21.5) / 3.0) < 1.0e-9,
             qPrintable(QStringLiteral("%1 m").arg(*z, 0, 'f', 6)));
    const Geo outside = geoAt(frame, kOutsideX, kOutsideY);
    QVERIFY2(!bed.bedAt(outside.lon, outside.lat), "a bed outside the mesh");
    // The march step: about one cell's side (20 x 20 m over 8 cells).
    QVERIFY2(bed.cellMeters() > 3.0 && bed.cellMeters() < 12.0,
             qPrintable(QStringLiteral("%1 m").arg(bed.cellMeters())));

    bed.clear();
    QVERIFY(bed.isEmpty());
    QVERIFY(!bed.bedAt(inside.lon, inside.lat));
    QCOMPARE(bed.geomRevision(), quint64(0));
}

void TestSceneMeshBed::meshBedIsSampledOnItsPlane()
{
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    PlanarSource source;
    SWMM2DMeshLayer layer(source.meshResult());
    QCOMPARE(layer.triangleCount(), 8);

    LayerMeshBed bed;
    for (const double metersPerUnit : {1.0, 0.3048}) {
        bed.setMesh(&layer, metersPerUnit, &frame);
        QVERIFY(!bed.isEmpty());
        QCOMPARE(bed.source(), static_cast<const QObject *>(&layer));
        QVERIFY(std::abs(bed.minBed() - kBase * metersPerUnit) < 1.0e-9);
        QVERIFY(std::abs(bed.maxBed() - (kBase + 3.0) * metersPerUnit) < 1.0e-9);
        const Geo inside = geoAt(frame, kInsideX, kInsideY);
        const std::optional<double> z = bed.bedAt(inside.lon, inside.lat);
        QVERIFY(z);
        // Barycentric on the plane: exact.
        QVERIFY2(std::abs(*z - bedOf(kInsideX, kInsideY) * metersPerUnit) < 1.0e-6,
                 qPrintable(QStringLiteral("%1 for %2 m per unit").arg(*z).arg(metersPerUnit)));
        const Geo outside = geoAt(frame, kOutsideX, kOutsideY);
        QVERIFY2(!bed.bedAt(outside.lon, outside.lat), "a bed outside the mesh");
    }
}

void TestSceneMeshBed::theFieldStandsOnTheBed()
{
    // The field with the sampler is of the Mesh kind: the bed exaggerated about the datum inside
    // the mesh, the datum outside it (where there is no ground), and a ray from above lands on it.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    PlanarSource source;
    SWMM2DMeshLayer layer(source.meshResult());
    LayerMeshBed bed;
    bed.setMesh(&layer, 1.0, &frame);
    HeightField field;
    field.setMeshBed(&bed);
    field.setRelief(3.0, kBase);
    QCOMPARE(field.kind(), HeightField::SurfaceKind::Mesh);
    QVERIFY(field.hasSurface());
    const Geo inside = geoAt(frame, kInsideX, kInsideY);
    const double expected = kBase + (bedOf(kInsideX, kInsideY) - kBase) * 3.0; // 22.25
    QVERIFY2(std::abs(field.heightAt(inside.lon, inside.lat) - expected) < 1.0e-6,
             qPrintable(QStringLiteral("%1 m").arg(field.heightAt(inside.lon, inside.lat))));
    QCOMPARE(field.groundAt(inside.lon, inside.lat), std::optional<double>(expected));
    QVERIFY(std::abs(field.maxHeight() - (kBase + 3.0 * 3.0)) < 1.0e-6);
    const Geo outside = geoAt(frame, kOutsideX, kOutsideY);
    QCOMPARE(field.heightAt(outside.lon, outside.lat), kBase);
    QVERIFY(!field.groundAt(outside.lon, outside.lat));

    const DownRay ray(inside.lon, inside.lat, 1000.0);
    const std::optional<Vec3d> hit = field.hit(frame, ray.origin, ray.direction);
    QVERIFY(hit);
    const GeoPoint g = GeoFrame::geodeticFromEcef(*hit);
    QVERIFY2(std::abs(g.height - expected) < 0.02,
             qPrintable(QStringLiteral("%1 m").arg(g.height)));
    const DownRay over(outside.lon, outside.lat, 1000.0);
    const std::optional<Vec3d> onPlane = field.hit(frame, over.origin, over.direction);
    QVERIFY(onPlane);
    QVERIFY(std::abs(GeoFrame::geodeticFromEcef(*onPlane).height - kBase) < 0.02);

    // Without the sampler: the plane.
    field.setMeshBed(nullptr);
    QCOMPARE(field.kind(), HeightField::SurfaceKind::Reference);
    QCOMPARE(field.heightAt(inside.lon, inside.lat), kBase);
}

void TestSceneMeshBed::aGoneLayerLeavesNoBed()
{
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    PlanarSource source;
    auto layer = std::make_unique<SWMM2DMeshLayer>(source.meshResult());
    LayerMeshBed bed;
    bed.setMesh(layer.get(), 1.0, &frame);
    HeightField field;
    field.setMeshBed(&bed);
    QCOMPARE(field.kind(), HeightField::SurfaceKind::Mesh);
    layer.reset();
    QVERIFY(bed.isEmpty());
    QVERIFY(!bed.source());
    const Geo inside = geoAt(frame, kInsideX, kInsideY);
    QVERIFY(!bed.bedAt(inside.lon, inside.lat));
    QCOMPARE(field.kind(), HeightField::SurfaceKind::Reference);

    // A layer without cells is no bed either.
    SWMM2DResultsLayer empty;
    bed.setResults(&empty, &frame);
    QVERIFY(bed.isEmpty());
    QCOMPARE(field.kind(), HeightField::SurfaceKind::Reference);
}

void TestSceneMeshBed::theSameGeometryKeepsItsRange()
{
    // Scalability S5e (2026-12-14): the 3D view sets its bed on every pass that waits for a
    // geometry and again when one lands; each read the range from every vertex's bed (7-19 ms a
    // pass at 10M cells). The same layer's same geometry keeps the range it read, its positions
    // through the frame given last; another geometry, another layer or a cleared bed read again.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    SpatialReferenceSystem east(QStringLiteral("EPSG"), 32633);
    GeoFrame frame(&srs);
    GeoFrame shifted(&east); // the same canvas coordinates 6 degrees east
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<PlanarSource>());
    LayerMeshBed bed;
    bed.setResults(&layer, &frame);
    QCOMPARE(bed.rangeReads(), quint64(1));
    bed.setResults(&layer, &shifted);
    QCOMPARE(bed.rangeReads(), quint64(1));
    QCOMPARE(bed.minBed(), kBase);
    QCOMPARE(bed.maxBed(), kBase + 3.0);
    QCOMPARE(bed.geomRevision(), layer.geomRevision());
    const Geo there = geoAt(shifted, kInsideX, kInsideY);
    const std::optional<double> z = bed.bedAt(there.lon, there.lat);
    QVERIFY2(z, "no bed through the frame given last");
    QVERIFY2(std::abs(*z - (20.0 + 21.0 + 21.5) / 3.0) < 1.0e-9,
             qPrintable(QStringLiteral("%1 m").arg(*z, 0, 'f', 6)));
    const Geo here = geoAt(frame, kInsideX, kInsideY);
    QVERIFY2(!bed.bedAt(here.lon, here.lat), "positions still go through the first frame");

    // Another layer at the same geometry revision reads its own.
    SWMM2DResultsLayer second;
    second.setSource(std::make_unique<PlanarSource>());
    QCOMPARE(second.geomRevision(), layer.geomRevision());
    bed.setResults(&second, &frame);
    QCOMPARE(bed.rangeReads(), quint64(2));
    QCOMPARE(bed.source(), static_cast<const QObject *>(&second));
    // A new geometry (the source set again) reads its range; so does the same one after clear().
    const quint64 before = second.geomRevision();
    second.setSource(std::make_unique<PlanarSource>());
    QVERIFY(second.geomRevision() != before);
    bed.setResults(&second, &frame);
    QCOMPARE(bed.rangeReads(), quint64(3));
    QCOMPARE(bed.geomRevision(), second.geomRevision());
    bed.clear();
    bed.setResults(&second, &frame);
    QCOMPARE(bed.rangeReads(), quint64(4));
    QVERIFY(!bed.isEmpty());
}

QTEST_MAIN(TestSceneMeshBed)
#include "test_scene_meshbed.moc"
