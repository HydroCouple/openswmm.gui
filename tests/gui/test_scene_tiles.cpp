/**
 * @file      test_scene_tiles.cpp
 * @brief     3D globe viewer P2.1: the Web Mercator tile pyramid and the tiles a view draws.
 * @details   P2 sub-plan section 4: a known longitude and latitude land on the right tile (both
 *            caps included); selection covers every visible surface pixel with disjoint tiles, culls
 *            beyond the horizon and outside the frustum, refines near the eye, and keeps to its tile
 *            budget. A report of counts goes to SCENE_TEST_OUTPUT.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/spatialreferencesystem.h"
#include "scene/geoframe.h"
#include "scene/scenecameramodel.h"
#include "scene/tilepyramid.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <memory>

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

namespace
{

QString outputDir()
{
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT);
    QDir().mkpath(dir);
    return dir;
}

/*! \brief The threshold the renderer uses: 384 device pixels per tile edge at a ratio of 2. */
constexpr double kEdgePixels = 192.0;

bool contains(const TileBounds &b, double lon, double lat)
{
    return lon >= b.west && lon <= b.east && lat >= b.south && lat <= b.north;
}

/*! \brief True when \p a is \p b or one of its ancestors. */
bool coversOrEquals(const TileId &a, const TileId &b)
{
    if (a.z > b.z)
        return false;
    const int shift = b.z - a.z;
    return (b.x >> shift) == a.x && (b.y >> shift) == a.y;
}

} // namespace

class TestSceneTiles : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<SpatialReferenceSystem> m_utm;
    std::unique_ptr<GeoFrame> m_globe;
    QJsonObject m_report;

    /*! \brief A globe camera looking at a point. */
    std::unique_ptr<SceneCameraModel> camera(double lon, double lat, double range, double heading,
                                             double tilt, Mode mode)
    {
        auto c = std::make_unique<SceneCameraModel>();
        c->setFrame(m_globe.get());
        c->setViewportSize(QSize(1200, 800));
        c->setMode(mode);
        c->lookAt(GeoFrame::ecefFromGeodetic(lon, lat), range, heading, tilt);
        return c;
    }

    /*!
     * \brief Checks the selection over a grid of screen pixels: every pixel that sees the surface
     *        outside the caps lies in exactly one selected tile.
     */
    void checkCoverage(const SceneCameraModel &c, const TilePyramid::Selection &s)
    {
        for (int j = 0; j < 9; ++j)
            for (int i = 0; i < 13; ++i) {
                const QPointF px(5.0 + i * 99.0, 5.0 + j * 98.0);
                const auto world = c.worldAt(px);
                if (!world)
                    continue;
                const GeoPoint g = GeoFrame::geodeticFromEcef(*world);
                if (TilePyramid::inPolarCap(g.lat))
                    continue;
                int holders = 0;
                for (const TileId &t : s.tiles)
                    if (contains(TilePyramid::bounds(t), g.lon, g.lat))
                        ++holders;
                // A point on a shared edge may lie in two.
                QVERIFY2(holders >= 1,
                         qPrintable(QStringLiteral("pixel (%1, %2) at %3, %4 has no tile")
                                        .arg(px.x())
                                        .arg(px.y())
                                        .arg(g.lon)
                                        .arg(g.lat)));
                QVERIFY(holders <= 4);
            }
        // Disjoint: no selected tile is another's ancestor.
        for (const TileId &a : s.tiles)
            for (const TileId &b : s.tiles)
                if (a != b)
                    QVERIFY(!coversOrEquals(a, b));
    }

    /*! \brief Selection counts for the report. */
    void record(const QString &name, const TilePyramid::Selection &s)
    {
        int zmin = 99;
        int zmax = 0;
        for (const TileId &t : s.tiles) {
            zmin = std::min(zmin, t.z);
            zmax = std::max(zmax, t.z);
        }
        m_report.insert(name, QJsonObject{{QStringLiteral("tiles"), int(s.tiles.size())},
                                          {QStringLiteral("visited"), s.visited},
                                          {QStringLiteral("culledHorizon"), s.culledHorizon},
                                          {QStringLiteral("culledFrustum"), s.culledFrustum},
                                          {QStringLiteral("zoomMin"), zmin},
                                          {QStringLiteral("zoomMax"), zmax},
                                          {QStringLiteral("budgetReached"), s.budgetReached}});
    }

private slots:
    void initTestCase();
    void knownPointsLandOnTheirTiles();
    void bothPolarCapsFallInTheEdgeRows();
    void tileArithmetic();
    void orbitViewKeepsTheNearSide();
    void siteViewRefinesAndCullsTheFrustum();
    void horizonViewMixesZoomsWithinBudget();
    void budgetStopsSplitting();
    void budgetLeavesTheLeastMagnifiedCoarse();
    void cleanupTestCase();
};

void TestSceneTiles::initTestCase()
{
    m_utm = std::make_unique<SpatialReferenceSystem>(QStringLiteral("EPSG"), 25832);
    m_globe = std::make_unique<GeoFrame>(m_utm.get());
    QVERIFY(m_globe->isGlobe());
}

void TestSceneTiles::knownPointsLandOnTheirTiles()
{
    // Denver, worked by hand from the XYZ formulas: x = floor((lon + 180) / 360 x 2^z),
    // y = floor((1 - asinh(tan(lat)) / pi) / 2 x 2^z).
    QCOMPARE(TilePyramid::tileAt(-105.0, 39.74, 10), (TileId{10, 213, 388}));
    QCOMPARE(TilePyramid::tileAt(-105.0, 39.74, 2), (TileId{2, 0, 1}));
    // Null Island sits on the corner of the four zoom-1 tiles: it belongs to the south-east one.
    QCOMPARE(TilePyramid::tileAt(0.0, 0.0, 1), (TileId{1, 1, 1}));
    QCOMPARE(TilePyramid::tileAt(-0.0001, 0.0001, 1), (TileId{1, 0, 0}));
    // The antimeridian: 180 east wraps to the first column; just west of it is the last.
    QCOMPARE(TilePyramid::tileAt(180.0, 0.0, 3).x, 0);
    QCOMPARE(TilePyramid::tileAt(179.9999, 0.0, 3).x, 7);
    QCOMPARE(TilePyramid::tileAt(-180.0, 0.0, 3).x, 0);
    QCOMPARE(TilePyramid::tileAt(540.0 - 0.0001, 0.0, 3).x, 7);
    // Bellinge at zoom 0 to 18: always inside its tile.
    for (int z = 0; z <= 18; ++z) {
        const TileId t = TilePyramid::tileAt(10.43, 55.32, z);
        QVERIFY2(contains(TilePyramid::bounds(t), 10.43, 55.32), qPrintable(QString::number(z)));
    }
}

void TestSceneTiles::bothPolarCapsFallInTheEdgeRows()
{
    QVERIFY(TilePyramid::inPolarCap(89.5));
    QVERIFY(TilePyramid::inPolarCap(-85.06));
    QVERIFY(!TilePyramid::inPolarCap(85.05));
    QVERIFY(!TilePyramid::inPolarCap(-85.0));
    for (const int z : {0, 1, 5, 12}) {
        const int last = TilePyramid::tilesAcross(z) - 1;
        QCOMPARE(TilePyramid::tileAt(30.0, 89.5, z),
                 (TileId{z, TilePyramid::tileAt(30.0, 0.0, z).x, 0}));
        QCOMPARE(TilePyramid::tileAt(30.0, -89.5, z).y, last);
        QCOMPARE(TilePyramid::tileAt(30.0, 90.0, z).y, 0);
        QCOMPARE(TilePyramid::tileAt(30.0, -90.0, z).y, last);
    }
    // The pyramid's edges are the caps' edges.
    QVERIFY(std::abs(TilePyramid::latitudeOf(0, 7) - TilePyramid::kMaxLatitude) < 1.0e-9);
    QVERIFY(std::abs(TilePyramid::latitudeOf(128, 7) + TilePyramid::kMaxLatitude) < 1.0e-9);
}

void TestSceneTiles::tileArithmetic()
{
    const TileId t{10, 213, 388};
    QCOMPARE(TilePyramid::parent(t), (TileId{9, 106, 194}));
    QCOMPARE(TilePyramid::parent(TileId{}), TileId{});
    const auto kids = TilePyramid::children(t);
    QCOMPARE(kids[0], (TileId{11, 426, 776}));
    QCOMPARE(kids[3], (TileId{11, 427, 777}));
    const TileBounds b = TilePyramid::bounds(t);
    for (const TileId &k : kids) {
        QCOMPARE(TilePyramid::parent(k), t);
        const TileBounds kb = TilePyramid::bounds(k);
        QVERIFY(kb.west >= b.west && kb.east <= b.east && kb.south >= b.south &&
                kb.north <= b.north);
    }
    QVERIFY(b.west < b.east && b.south < b.north);
    QCOMPARE(qHash(t), qHash(TileId{10, 213, 388}));
    QVERIFY(qHash(t) != qHash(TileId{10, 388, 213}));
}

void TestSceneTiles::orbitViewKeepsTheNearSide()
{
    // The whole Earth from 15,000 km over Bellinge: coarse tiles; the far side beyond the horizon.
    const auto c = camera(10.43, 55.32, 1.5e7, 0.0, 0.0, Mode::Perspective);
    const auto s = TilePyramid::select(c->view(), kEdgePixels);
    record(QStringLiteral("orbit"), s);
    checkCoverage(*c, s);
    QVERIFY(s.culledHorizon > 0);
    QVERIFY(!s.budgetReached);
    QVERIFY2(s.tiles.size() >= 4 && s.tiles.size() <= 120,
             qPrintable(QString::number(s.tiles.size())));
    for (const TileId &t : s.tiles)
        QVERIFY2(t.z <= 5, qPrintable(QString::number(t.z)));
    // Nothing on the antipode's side: the tile under the antipode (-169.57, -55.32) is not drawn.
    const TileId antipode = TilePyramid::tileAt(-169.57, -55.32, 3);
    for (const TileId &t : s.tiles)
        QVERIFY(!coversOrEquals(t, antipode) && !coversOrEquals(antipode, t));

    // Orthographic: parallel rays reach the limb of the whole facing hemisphere; no holes there.
    const auto o = camera(10.43, 55.32, 1.5e7, 0.0, 0.0, Mode::Ortho);
    const auto so = TilePyramid::select(o->view(), kEdgePixels);
    record(QStringLiteral("orbit ortho"), so);
    checkCoverage(*o, so);
    QVERIFY(so.culledHorizon > 0);
}

void TestSceneTiles::siteViewRefinesAndCullsTheFrustum()
{
    // Plan view of Bellinge at 1 km: zoom 16 to 18 tiles under the eye, almost all of the globe culled.
    const auto c = camera(10.43, 55.32, 1000.0, 0.0, 0.0, Mode::Plan);
    const auto s = TilePyramid::select(c->view(), kEdgePixels);
    record(QStringLiteral("site plan"), s);
    checkCoverage(*c, s);
    QVERIFY(!s.budgetReached);
    QVERIFY(s.culledFrustum > 0);
    // 1200 x 800 px at 1.1 px/m is 1.1 x 0.7 km: about 8 x 6 zoom-17 tiles (174 m), plus the
    // tiles the frustum's bounding spheres keep at the edges.
    QVERIFY2(s.tiles.size() <= 120, qPrintable(QString::number(s.tiles.size())));
    int zmax = 0;
    for (const TileId &t : s.tiles)
        zmax = std::max(zmax, t.z);
    QVERIFY2(zmax >= 16 && zmax <= 18, qPrintable(QString::number(zmax)));
    // Selection is bounded: deeper zooms are not split past the limit.
    const auto capped = TilePyramid::select(c->view(), kEdgePixels, 12);
    for (const TileId &t : capped.tiles)
        QVERIFY(t.z <= 12);
}

void TestSceneTiles::horizonViewMixesZoomsWithinBudget()
{
    // Perspective at 85 degrees tilt, 3 km out: fine tiles near the eye, coarse ones toward the horizon.
    const auto c = camera(10.43, 55.32, 3000.0, 60.0, 85.0, Mode::Perspective);
    const auto s = TilePyramid::select(c->view(), kEdgePixels);
    record(QStringLiteral("horizon"), s);
    checkCoverage(*c, s);
    QVERIFY(!s.budgetReached);
    QVERIFY(s.culledFrustum > 0);
    QVERIFY(s.culledHorizon > 0);
    int zmin = 99;
    int zmax = 0;
    for (const TileId &t : s.tiles) {
        zmin = std::min(zmin, t.z);
        zmax = std::max(zmax, t.z);
    }
    QVERIFY2(zmax - zmin >= 6, qPrintable(QStringLiteral("%1..%2").arg(zmin).arg(zmax)));
    // 454 since the facing floor of 2026-12-07 (tilepyramid.cpp): a tile toward the horizon is
    // split until its magnification across the view is within sqrt(2), where before the floor it
    // stayed coarse (within 300 tiles) and blurred. In a view this flat the renderer's own budget
    // (GlobeRenderer::kMaxTiles) caps the count; here, with the default budget, it must stay well
    // under it.
    QVERIFY2(s.tiles.size() <= 480, qPrintable(QString::number(s.tiles.size())));
}

void TestSceneTiles::budgetLeavesTheLeastMagnifiedCoarse()
{
    // The renderer's budget (GlobeRenderer::kMaxTiles, 240) binds in this flat view. Refinement is
    // most magnified first, so the tiles left coarse are the least magnified ones, toward the
    // horizon, and no tile is more than one level short (2026-12-07, the owner's blurry tilted
    // views; splitting level by level left the near field several levels short instead).
    const auto c = camera(10.43, 55.32, 3000.0, 60.0, 85.0, Mode::Perspective);
    const auto s = TilePyramid::select(c->view(), kEdgePixels, TilePyramid::kMaxZoom, 240);
    record(QStringLiteral("horizon, budget 240"), s);
    QVERIFY(s.budgetReached);
    QVERIFY2(s.tiles.size() <= 240, qPrintable(QString::number(s.tiles.size())));
    checkCoverage(*c, s);
    QVERIFY2(s.worstLeft <= s.bestSplit,
             qPrintable(QStringLiteral("left %1 x, split %2 x").arg(s.worstLeft).arg(s.bestSplit)));
    QVERIFY2(s.worstLeft <= 2.0, qPrintable(QString::number(s.worstLeft)));
}

void TestSceneTiles::budgetStopsSplitting()
{
    const auto c = camera(10.43, 55.32, 3000.0, 60.0, 85.0, Mode::Perspective);
    const auto s = TilePyramid::select(c->view(), kEdgePixels, TilePyramid::kMaxZoom, 24);
    record(QStringLiteral("horizon, budget 24"), s);
    QVERIFY(s.budgetReached);
    QVERIFY(s.tiles.size() <= 24);
    // Still no holes: an unsplit tile is drawn whole.
    checkCoverage(*c, s);
}

void TestSceneTiles::cleanupTestCase()
{
    QFile file(outputDir() + QStringLiteral("/test_scene_tiles.json"));
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        file.write(QJsonDocument(m_report).toJson());
}

QTEST_GUILESS_MAIN(TestSceneTiles)
#include "test_scene_tiles.moc"
