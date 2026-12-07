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
