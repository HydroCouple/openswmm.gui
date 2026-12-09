/**
 * @file      test_terrain_pick.cpp
 * @brief     3D globe viewer P3.4: the camera's picks meet the terrain (HeightField).
 * @details   An analytic height field, served as height tiles at one zoom, is the surface. The
 *            field reads the deepest cached tile with the display's exaggeration; worldAt() of
 *            the pixel of a surface point returns that point to a centimeter at tilts 0, 45 and 80
 *            degrees from 200 m and 20 km; the orbit pivot stays under the cursor on a slope.
 *            Reports go to tests/output/globe3d/p3/pick.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/spatialreferencesystem.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/heightfield.h"
#include "scene/scenecameramodel.h"
#include "scene/scenemath.h"
#include "scene/tilepyramid.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <memory>

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

namespace
{

constexpr int kZoom = 12; ///< The field's tiles: 15 m texels at 50 N.

/*! \brief The surface: a plane rising east and north with 200 m waves 12 km apart. */
double surface(double lon, double lat)
{
    return 100.0 + 1000.0 * (lon - 10.0) + 500.0 * (lat - 50.0) +
           200.0 * std::sin(2000.0 * lon * kDegree) * std::cos(2000.0 * lat * kDegree);
}

/*! \brief Mercator y of a latitude in degrees. */
double mercatorY(double latDeg)
{
    return std::asinh(std::tan(latDeg * kDegree));
}

/*! \brief Height tiles of surface() at kZoom, made on demand; weight 1 everywhere. */
class AnalyticHeights : public HeightTileProvider
{
public:
    std::shared_ptr<const HeightTile> heightTile(const TileId &tile, bool) override
    {
        if (tile.z != kZoom)
            return nullptr;
        if (const auto it = m_tiles.constFind(tile); it != m_tiles.cend())
            return *it;
        auto t = std::make_shared<HeightTile>();
        t->texels.assign(size_t(HeightTile::kSize * HeightTile::kSize * HeightTile::kChannels),
                         0.0f);
        const TileBounds b = TilePyramid::bounds(tile);
        const double yNorth = mercatorY(b.north);
        const double ySouth = mercatorY(b.south);
        constexpr double n = HeightTile::kSize - 1;
        t->minHeight = 1.0e9f;
        t->maxHeight = -1.0e9f;
        for (int j = 0; j < HeightTile::kSize; ++j)
            for (int i = 0; i < HeightTile::kSize; ++i) {
                const double lon = b.west + i / n * (b.east - b.west);
                const double lat =
                    std::atan(std::sinh(yNorth + j / n * (ySouth - yNorth))) / kDegree;
                const float h = float(surface(lon, lat));
                float *texel =
                    &t->texels[size_t((j * HeightTile::kSize + i) * HeightTile::kChannels)];
                texel[0] = h;
                texel[1] = 1.0f;
                t->minHeight = std::min(t->minHeight, h);
                t->maxHeight = std::max(t->maxHeight, h);
            }
        t->anyValid = true;
        m_tiles.insert(tile, t);
        ++m_made;
        return t;
    }
    int maxDataZoom() const override { return kZoom; }
    /*! \brief A bound over the whole field (tiles are made as the ray asks for them). */
    double maxCachedHeight() const override { return 3300.0; }
    quint64 revision() const override { return 1; }
    [[nodiscard]] int made() const { return m_made; }

private:
    QHash<TileId, std::shared_ptr<const HeightTile>> m_tiles;
    int m_made = 0;
};

/*! \brief One tile of a constant height at kZoom with the apron weight \p weight everywhere. */
class WeightedHeights : public HeightTileProvider
{
public:
    WeightedHeights(float height, float weight) : m_height(height), m_weight(weight) {}
    std::shared_ptr<const HeightTile> heightTile(const TileId &tile, bool) override
    {
        if (tile.z != kZoom)
            return nullptr;
        auto t = std::make_shared<HeightTile>();
        t->texels.assign(size_t(HeightTile::kSize * HeightTile::kSize * HeightTile::kChannels),
                         0.0f);
        for (int k = 0; k < HeightTile::kSize * HeightTile::kSize; ++k) {
            t->texels[size_t(k * HeightTile::kChannels)] = m_height;
            t->texels[size_t(k * HeightTile::kChannels + 1)] = m_weight;
        }
        t->minHeight = t->maxHeight = m_height;
        t->anyValid = true;
        return t;
    }
    int maxDataZoom() const override { return kZoom; }
    double maxCachedHeight() const override { return m_height; }
    quint64 revision() const override { return 1; }

private:
    float m_height;
    float m_weight;
};

/*! \brief A 2D mesh bed: a plateau of \p bed meters inside a lon/lat box, nothing outside. */
class PlateauBed : public MeshBedProvider
{
public:
    PlateauBed(double bed, double west, double east, double south, double north)
        : m_bed(bed), m_west(west), m_east(east), m_south(south), m_north(north)
    {
    }
    std::optional<double> bedAt(double lonDeg, double latDeg) const override
    {
        if (lonDeg < m_west || lonDeg > m_east || latDeg < m_south || latDeg > m_north)
            return std::nullopt;
        return m_bed;
    }
    double minBed() const override { return m_bed; }
    double maxBed() const override { return m_bed; }
    double cellMeters() const override { return 10.0; }

private:
    double m_bed;
    double m_west;
    double m_east;
    double m_south;
    double m_north;
};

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

double distance(const QPointF &a, const QPointF &b)
{
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

QString outputDir()
{
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT);
    QDir().mkpath(dir);
    return dir;
}

/*! \brief Pixels the tests probe in a 1200 x 800 view: center, insides of the corners, others. */
const QPointF kProbePixels[] = {{600.0, 400.0},  {150.0, 120.0},  {1050.0, 130.0}, {140.0, 700.0},
                                {1080.0, 690.0}, {823.5, 411.25}, {377.0, 555.0}};

} // namespace

class TestTerrainPick : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<SpatialReferenceSystem> m_utm;
    std::unique_ptr<GeoFrame> m_globe;
    QJsonObject m_report;

    /*! \brief A camera on the globe looking at the surface point over 10.5 E 50.5 N. */
    std::unique_ptr<SceneCameraModel> camera(const HeightField &field, double range, double heading,
                                             double tilt, Mode mode)
    {
        auto c = std::make_unique<SceneCameraModel>();
        c->setFrame(m_globe.get());
        c->setHeightField(&field);
        c->setViewportSize(QSize(1200, 800));
        c->setMode(mode);
        c->lookAt(GeoFrame::ecefFromGeodetic(10.5, 50.5, field.heightAt(10.5, 50.5)), range,
                  heading, tilt);
        return c;
    }

private slots:
    void initTestCase();
    void cleanupTestCase();
    void fieldReadsTheDeepestTile();
    void referencePlaneWithoutATerrain();
    void meshBedIsTheSurface();
    void terrainFeathersToTheBase();
    void meshPlacementPutsTheMeshOnTheGround();
    void rayMeetsTheTerrain_data();
    void rayMeetsTheTerrain();
    void pivotStaysUnderTheCursorOnASlope();
};

void TestTerrainPick::initTestCase()
{
    m_utm = std::make_unique<SpatialReferenceSystem>(QStringLiteral("EPSG"), 25832);
    m_globe = std::make_unique<GeoFrame>(m_utm.get());
    QVERIFY(m_globe->isGlobe());
}

void TestTerrainPick::cleanupTestCase()
{
    QFile file(outputDir() + QStringLiteral("/report.json"));
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        file.write(QJsonDocument(m_report).toJson());
}

void TestTerrainPick::fieldReadsTheDeepestTile()
{
    HeightField field;
    QVERIFY(!field.hasTerrain());
    QCOMPARE(field.heightAt(10.5, 50.5), 0.0);
    QCOMPARE(field.maxHeight(), 0.0);

    AnalyticHeights heights;
    field.setProvider(&heights);
    QVERIFY(field.hasTerrain());
    // At a texel's position the field is the surface itself; between, its bilinear.
    const TileId tile = TilePyramid::tileAt(10.5, 50.5, kZoom);
    const TileBounds b = TilePyramid::bounds(tile);
    constexpr double n = HeightTile::kSize - 1;
    const double lon = b.west + 20.0 / n * (b.east - b.west);
    const double lat = std::atan(std::sinh(mercatorY(b.north) +
                                           30.0 / n * (mercatorY(b.south) - mercatorY(b.north)))) /
                       kDegree;
    QVERIFY(std::abs(field.heightAt(lon, lat) - surface(lon, lat)) < 1.0e-3);
    QVERIFY(std::abs(field.heightAt(10.5, 50.5) - surface(10.5, 50.5)) < 0.5);
    QVERIFY(std::abs(field.cellMeters(50.5) -
                     2.0 * kPi * GeoFrame::kSemiMajor * std::cos(50.5 * kDegree) / 4096.0 / 64.0) <
            1.0e-6);
    // Exaggeration 3 about a base of 200 m.
    field.setRelief(3.0, 200.0);
    QVERIFY(std::abs(field.heightAt(lon, lat) - (200.0 + (surface(lon, lat) - 200.0) * 3.0)) <
            1.0e-3);
    QCOMPARE(field.maxHeight(), 200.0 + (3300.0 - 200.0) * 3.0);
    field.setRelief(1.0, 0.0);
    QCOMPARE(field.maxHeight(), 3300.0);
}

/*! \brief Without a terrain or a mesh the surface is the datum plane: heightAt(), maxHeight() and
 *  hit() all meet the base height, not the ellipsoid. */
void TestTerrainPick::referencePlaneWithoutATerrain()
{
    HeightField field;
    QCOMPARE(field.kind(), HeightField::SurfaceKind::Reference);
    QVERIFY(!field.hasSurface());
    field.setRelief(2.0, 50.0);
    QCOMPARE(field.heightAt(10.5, 50.5), 50.0);
    QVERIFY2(!field.groundAt(10.5, 50.5), "the plane is no ground");
    QCOMPARE(field.maxHeight(), 50.0);
    const DownRay ray(10.5, 50.5, 1000.0);
    const auto hit = field.hit(*m_globe, ray.origin, ray.direction);
    QVERIFY(hit);
    const GeoPoint g = GeoFrame::geodeticFromEcef(*hit);
    QVERIFY2(std::abs(g.height - 50.0) < 0.01, qPrintable(QStringLiteral("%1 m").arg(g.height)));
    QVERIFY(std::abs(g.lon - 10.5) < 1.0e-6 && std::abs(g.lat - 50.5) < 1.0e-6);
    // Raised by "above", like the terrain.
    const auto over = field.hit(*m_globe, ray.origin, ray.direction, 5.0);
    QVERIFY(over);
    QVERIFY(std::abs(GeoFrame::geodeticFromEcef(*over).height - 55.0) < 0.01);
}

/*! \brief Without a terrain, a 2D mesh's bed is the surface: exaggerated about the datum inside
 *  the mesh, the datum outside it; a terrain wins over the mesh. */
void TestTerrainPick::meshBedIsTheSurface()
{
    const PlateauBed bed(120.0, 10.49, 10.51, 50.49, 50.51);
    HeightField field;
    field.setMeshBed(&bed);
    QCOMPARE(field.kind(), HeightField::SurfaceKind::Mesh);
    QVERIFY(field.hasSurface());
    QVERIFY(!field.hasTerrain());
    field.setRelief(3.0, 100.0);
    QCOMPARE(field.heightAt(10.5, 50.5), 160.0); // 100 + (120 - 100) * 3
    QCOMPARE(field.heightAt(10.6, 50.5), 100.0); // outside the mesh: the datum
    QCOMPARE(field.groundAt(10.5, 50.5), std::optional<double>(160.0));
    QVERIFY2(!field.groundAt(10.6, 50.5), "outside the mesh there is no ground");
    QCOMPARE(field.maxHeight(), 160.0);
    const DownRay inside(10.5, 50.5, 1000.0);
    const auto onBed = field.hit(*m_globe, inside.origin, inside.direction);
    QVERIFY(onBed);
    QVERIFY2(std::abs(GeoFrame::geodeticFromEcef(*onBed).height - 160.0) < 0.01,
             qPrintable(QStringLiteral("%1 m").arg(GeoFrame::geodeticFromEcef(*onBed).height)));
    const DownRay outside(10.6, 50.5, 1000.0);
    const auto onPlane = field.hit(*m_globe, outside.origin, outside.direction);
    QVERIFY(onPlane);
    QVERIFY2(std::abs(GeoFrame::geodeticFromEcef(*onPlane).height - 100.0) < 0.01,
             qPrintable(QStringLiteral("%1 m").arg(GeoFrame::geodeticFromEcef(*onPlane).height)));

    AnalyticHeights heights;
    field.setProvider(&heights);
    QCOMPARE(field.kind(), HeightField::SurfaceKind::Terrain);
    QVERIFY(std::abs(field.heightAt(10.5, 50.5) - (100.0 + (surface(10.5, 50.5) - 100.0) * 3.0)) <
            0.5);
    field.setMeshBed(nullptr);
    QCOMPARE(field.kind(), HeightField::SurfaceKind::Terrain);
    field.setProvider(nullptr);
    QCOMPARE(field.kind(), HeightField::SurfaceKind::Reference);
}

/*! \brief Where the terrain's apron thins, the surface feathers to the datum, not to the
 *  ellipsoid: base + weight * (height - base) * exaggeration. */
void TestTerrainPick::terrainFeathersToTheBase()
{
    WeightedHeights heights(300.0f, 0.5f);
    HeightField field;
    field.setProvider(&heights);
    field.setRelief(2.0, 100.0);
    QCOMPARE(field.kind(), HeightField::SurfaceKind::Terrain);
    QVERIFY(std::abs(field.heightAt(10.5, 50.5) - 300.0) < 1.0e-6); // 100 + 0.5 * 200 * 2
    // A terrain whose tiles are not cached yet: the datum, not the ellipsoid.
    struct NoTiles : HeightTileProvider {
        std::shared_ptr<const HeightTile> heightTile(const TileId &, bool) override
        {
            return nullptr;
        }
        int maxDataZoom() const override { return kZoom; }
        double maxCachedHeight() const override { return 0.0; }
        quint64 revision() const override { return 1; }
    } none;
    HeightField empty;
    empty.setProvider(&none);
    empty.setRelief(2.0, 100.0);
    QCOMPARE(empty.kind(), HeightField::SurfaceKind::Terrain);
    QCOMPARE(empty.heightAt(10.5, 50.5), 100.0);
    QCOMPARE(empty.maxHeight(), 100.0);
}

/*! \brief Mesh drape (owner 2026-12-09): whether the mesh and what lies on it take the ground's
 *  height (meshOnGround) or their bed. Automatic: on a terrain, at the bed without one (a mesh bed
 *  alone is no terrain); Draped: always; At bed: never. */
void TestTerrainPick::meshPlacementPutsTheMeshOnTheGround()
{
    HeightField field;
    QVERIFY(field.meshPlacement() == MeshPlacement::Automatic);
    QVERIFY2(!field.meshOnGround(), "Automatic without a terrain: at the bed");
    const PlateauBed bed(120.0, 10.49, 10.51, 50.49, 50.51);
    field.setMeshBed(&bed);
    QVERIFY2(!field.meshOnGround(), "a mesh bed is no terrain");
    field.setMeshPlacement(MeshPlacement::Draped);
    QVERIFY2(field.meshOnGround(), "Draped without a terrain: on the plane");
    AnalyticHeights heights;
    field.setProvider(&heights);
    field.setMeshPlacement(MeshPlacement::Automatic);
    QVERIFY2(field.meshOnGround(), "Automatic on a terrain: draped");
    field.setMeshPlacement(MeshPlacement::AtBed);
    QVERIFY2(!field.meshOnGround(), "At bed on a terrain: at the bed");
}

void TestTerrainPick::rayMeetsTheTerrain_data()
{
    QTest::addColumn<double>("range");
    QTest::addColumn<double>("tilt");
    for (const double range : {200.0, 20000.0})
        for (const double tilt : {0.0, 45.0, 80.0})
            QTest::newRow(qPrintable(QStringLiteral("range %1 tilt %2").arg(range).arg(tilt)))
                << range << tilt;
}

void TestTerrainPick::rayMeetsTheTerrain()
{
    QFETCH(double, range);
    QFETCH(double, tilt);
    AnalyticHeights heights;
    HeightField field;
    field.setProvider(&heights);
    const auto c = camera(field, range, 30.0, tilt, Mode::Perspective);
    double worstCm = 0.0;
    int probed = 0;
    for (const QPointF &px : kProbePixels) {
        // The surface point under the pixel: on the surface, and back under the same pixel.
        const auto world = c->worldAt(px);
        if (!world)
            continue; // The sky.
        const GeoPoint g = GeoFrame::geodeticFromEcef(*world);
        worstCm = std::max(worstCm, std::abs(g.height - field.heightAt(g.lon, g.lat)) * 100.0);
        const auto back = c->pixelAt(*world);
        QVERIFY(back);
        QVERIFY2(distance(*back, px) < 0.01,
                 qPrintable(QStringLiteral("%1 px back").arg(distance(*back, px))));
        // A surface point near it, through its pixel and back.
        const Vec3d p = GeoFrame::ecefFromGeodetic(g.lon + 0.0004, g.lat - 0.0003,
                                                   field.heightAt(g.lon + 0.0004, g.lat - 0.0003));
        const auto at = c->pixelAt(p);
        if (!at || at->x() < 0.0 || at->y() < 0.0 || at->x() > 1200.0 || at->y() > 800.0)
            continue;
        const auto again = c->worldAt(*at);
        QVERIFY(again);
        worstCm = std::max(worstCm, (*again - p).length() * 100.0);
        ++probed;
    }
    QVERIFY(probed >= 3);
    m_report.insert(QStringLiteral("worstCm %1").arg(QTest::currentDataTag()), worstCm);
    m_report.insert(QStringLiteral("tilesMade %1").arg(QTest::currentDataTag()), heights.made());
    QVERIFY2(worstCm <= 1.0, qPrintable(QStringLiteral("%1 cm").arg(worstCm)));
}

void TestTerrainPick::pivotStaysUnderTheCursorOnASlope()
{
    AnalyticHeights heights;
    HeightField field;
    field.setProvider(&heights);
    field.setRelief(2.5, 0.0); // Steeper: the pick has to find the displayed surface.
    const auto c = camera(field, 2000.0, 15.0, 50.0, Mode::Perspective);
    double worstPx = 0.0;
    double worstCm = 0.0;
    for (const QPointF &cursor : kProbePixels) {
        const auto pivot = c->worldAt(cursor);
        if (!pivot)
            continue;
        c->orbitAbout(*pivot, 35.0, 5.0);
        const auto after = c->pixelAt(*pivot);
        QVERIFY(after);
        worstPx = std::max(worstPx, distance(*after, cursor));
        // The new ray through the cursor meets the same surface point.
        const auto hit = c->worldAt(cursor);
        QVERIFY(hit);
        worstCm = std::max(worstCm, (*hit - *pivot).length() * 100.0);
    }
    m_report.insert(QStringLiteral("pivotWorstPx"), worstPx);
    m_report.insert(QStringLiteral("pivotWorstCm"), worstCm);
    QVERIFY2(worstPx <= 0.5, qPrintable(QStringLiteral("%1 px").arg(worstPx)));
    QVERIFY2(worstCm <= 2.0, qPrintable(QStringLiteral("%1 cm").arg(worstCm)));
}

QTEST_MAIN(TestTerrainPick)
#include "test_terrain_pick.moc"
