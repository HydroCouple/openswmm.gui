/**
 * @file      test_scene_mesh_locator.cpp
 * @brief     Scalability S2: the per-pixel cell locator (meshlocator.h, MeshPass::setLocator)
 *            against the M5 prism decal (MeshPass on the ground without one).
 * @details   locatorFindsThePickedCell: the locator's own search on the CPU names the cell
 *            SWMM2DResultsLayer::pickCellAt names at a million random points (a point on a shared
 *            edge may take either side). leafFramesHoldToACentimeter: over three kilometers of
 *            mesh on the globe every leaf's affine frame places its box's corners within a
 *            centimeter of the geo frame. The picture comparisons draw the mesh fixture on a
 *            level terrain by the prism decal and by the locator from the same cameras and allow
 *            at most 1 % of the footprint's pixels to differ by more than 8 levels after a 3 x 3
 *            box blur (sub-pixel anti-aliasing along lines is no difference, a pixel-wide one
 *            is), from headings off the fixture's grid (a pixel column exactly on a shared edge
 *            is a tie: the decal paints both neighbors there, the locator one): the cells,
 *            edges and selection (locatorMatchesTheDecal), the per-edge strokes
 *            (locatorStrokesMatchTheDecal), the fields of every kind, two in one draw and three
 *            over two (locatorFieldsMatchTheDecal), the selected edges
 *            (locatorSelectedEdgesMatchTheDecal). locatorYieldsToThePrismOnRequest:
 *            SWMMVIS_MESH_GROUND=prism keeps the prism decal. locatorMeasurement (gated:
 *            GLOBE_MESH_H5 names a scale fixture's results, GLOBE_SCALE_SIZE the frame,
 *            GLOBE_SCALE_OUT the folder): both drawn at the S0 terrain views (overview, street,
 *            orbit), the medians of twenty frames each, the pictures and their difference, in
 *            locate-<folder>-<width>x<height>.json.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmm2dresultslayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "project/openswmmvisworkspace.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/heightfield.h"
#include "scene/meshlocator.h"
#include "scene/meshpass.h"
#include "scene/meshsnapshot.h"
#include "scene/scenecameramodel.h"
#include "scene/surfacekind.h"
#include "scene/tilepyramid.h"
#include "swmmvisprojectwindow.h"
#include "mesh_locator_harness.h"
#include "particletrace_fixture.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOffscreenSurface>
#include <QQuickWindow>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QTest>

#include <rhi/qrhi.h>

#if defined(Q_OS_MACOS)
#include <mach/mach.h>
#endif

#include <algorithm>
#include <cstring>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <vector>

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

using namespace mesh_harness;

class TestSceneMeshLocator : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void locatorFindsThePickedCell_data();
    void locatorFindsThePickedCell();
    void leafFramesHoldToACentimeter();
    void locatorTablesIgnoreTheTerrain();
    void theTablesTakeUnder76BytesAQuadCell();
    void aLeafsTablesAreItsOwn();
    void bandsCoverTheGroundUnderEachLeaf();
    void bandsUploadWithoutTheTables();
    void locatorMatchesTheDecal_data();
    void locatorMatchesTheDecal();
    void locatorStrokesMatchTheDecal();
    void locatorFieldsMatchTheDecal_data();
    void locatorFieldsMatchTheDecal();
    void locatorSelectedEdgesMatchTheDecal();
    void locatorYieldsToThePrismOnRequest();
    void locatorDrawsAChunklessSnapshot();
    void locatorMeasurement();
    void locatorScale();
};

void TestSceneMeshLocator::initTestCase()
{
    QQuickWindow::setSceneGraphBackend(QStringLiteral("rhi"));
    QDir().mkpath(QStringLiteral(SCENE_TEST_OUTPUT));
}

void TestSceneMeshLocator::locatorFindsThePickedCell_data()
{
    QTest::addColumn<QString>("h5");
    QTest::addColumn<QString>("inp");
    const QDir data(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")));
    QTest::newRow("fixture") << data.filePath(QStringLiteral("globe3d_mesh/mesh2d.2d.h5"))
                             << data.filePath(QStringLiteral("globe3d_mesh/mesh2d.inp"));
    if (const QString h5 = qEnvironmentVariable("GLOBE_MESH_H5"); !h5.isEmpty())
        QTest::newRow("GLOBE_MESH_H5") << h5 << modelFor(h5);
}

void TestSceneMeshLocator::locatorFindsThePickedCell()
{
    QFETCH(QString, h5);
    QFETCH(QString, inp);
    QVERIFY2(QFileInfo::exists(h5) && QFileInfo::exists(inp),
             qPrintable(h5 + QStringLiteral(", ") + inp));
    Loaded loaded;
    QString error;
    QVERIFY2(loaded.open(inp, h5, &error), qPrintable(error));
    SWMM2DResultsLayer *results = loaded.results;
    GeoFrame frame(loaded.window->canvas()->canvasSRS());
    const MeshTopology topology = meshTopology(*results);
    QVERIFY(!topology.triangles.empty());
    QElapsedTimer clock;
    clock.start();
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, nullptr);
    const double buildMs = msSince(clock);
    QVERIFY(locator);
    qInfo("locator: %zu triangles, %zu leaves, %zu candidates, %.1f MiB, built in %.0f ms",
          locator->triangles, locator->leaves.size(), locator->candidates.size(),
          double(locator->gpuBytes()) / (1024.0 * 1024.0), buildMs);
    // Every leaf is small enough for its affine frame.
    for (const MeshLocatorLeaf &leaf : locator->leaves) {
        QVERIFY(2.0 * leaf.halfX <= MeshLocatorSnapshot::kLeafExtent + 1e-6);
        QVERIFY(2.0 * leaf.halfY <= MeshLocatorSnapshot::kLeafExtent + 1e-6);
        QVERIFY(leaf.triangleCount <= quint32(MeshLocatorSnapshot::kLeafTriangles));
    }

    // A million random points over the mesh's box (a tenth of a side beyond it).
    double minX = 1e300, minY = 1e300, maxX = -1e300, maxY = -1e300;
    for (const QPointF &p : topology.scene) {
        minX = std::min(minX, p.x());
        maxX = std::max(maxX, p.x());
        minY = std::min(minY, p.y());
        maxY = std::max(maxY, p.y());
    }
    const double marginX = 0.1 * (maxX - minX);
    const double marginY = 0.1 * (maxY - minY);
    QRandomGenerator random(20261210u);
    constexpr int kPoints = 1000000;
    int inside = 0;
    int mismatches = 0;
    int ties = 0;
    int wrongTriangles = 0;
    QString firstMismatch;
    QString firstWrongTriangle;
    clock.restart();
    for (int i = 0; i < kPoints; ++i) {
        const double x = minX - marginX + random.generateDouble() * (maxX - minX + 2.0 * marginX);
        const double y = minY - marginY + random.generateDouble() * (maxY - minY + 2.0 * marginY);
        const int picked = results->pickCellAt(QPointF(x, y));
        quint32 tri = MeshLocatorSnapshot::kNoTriangle;
        const int located = locateMeshCell(*locator, x, y, &tri);
        if (picked >= 0)
            ++inside;
        // Slice D: the triangle named is the topology's own (not a table slot), the cell's.
        if (located >= 0 &&
            (tri >= topology.triangles.size() ||
             topology.triangleCell[std::size_t(tri)] != located) &&
            ++wrongTriangles == 1)
            firstWrongTriangle = QStringLiteral("point (%1, %2): cell %3, triangle %4")
                                     .arg(x, 0, 'f', 4)
                                     .arg(y, 0, 'f', 4)
                                     .arg(located)
                                     .arg(tri);
        if (picked == located)
            continue;
        // A point within the tolerance of a shared edge may take either side: both cells must
        // contain it within the locator's tolerance.
        const auto contains = [&](int cell) {
            if (cell < 0)
                return false;
            for (int t = topology.cellTriangle0[std::size_t(cell)];
                 t < topology.cellTriangle0[std::size_t(cell) + 1]; ++t) {
                const std::array<int, 3> &tri = topology.triangles[std::size_t(t)];
                const QPointF a = topology.scene[tri[0]];
                const QPointF b = topology.scene[tri[1]];
                const QPointF c = topology.scene[tri[2]];
                const double det =
                    (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x());
                if (std::abs(det) < 1e-300)
                    continue;
                const double l1 =
                    ((x - a.x()) * (c.y() - a.y()) - (y - a.y()) * (c.x() - a.x())) / det;
                const double l2 =
                    ((b.x() - a.x()) * (y - a.y()) - (b.y() - a.y()) * (x - a.x())) / det;
                const double l0 = 1.0 - l1 - l2;
                if (l0 >= -1e-4 && l1 >= -1e-4 && l2 >= -1e-4)
                    return true;
            }
            return false;
        };
        if (contains(picked) && contains(located)) {
            ++ties;
            continue;
        }
        if (++mismatches == 1)
            firstMismatch = QStringLiteral("point (%1, %2): picked %3, located %4")
                                .arg(x, 0, 'f', 4)
                                .arg(y, 0, 'f', 4)
                                .arg(picked)
                                .arg(located);
    }
    qInfo("%d points, %d inside, %d ties on shared edges, %.0f ms", kPoints, inside, ties,
          msSince(clock));
    QVERIFY2(inside > kPoints / 4, "too few points land on the mesh");
    QVERIFY2(
        mismatches == 0,
        qPrintable(QStringLiteral("%1 mismatches; first: %2").arg(mismatches).arg(firstMismatch)));
    QVERIFY2(wrongTriangles == 0, qPrintable(QStringLiteral("%1 points named a triangle not the"
                                                            " cell's; first: %2")
                                                 .arg(wrongTriangles)
                                                 .arg(firstWrongTriangle)));
}

void TestSceneMeshLocator::leafFramesHoldToACentimeter()
{
    // Three kilometers of 30 m quads in UTM zone 32 N (the fixture's zone), at their bed.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    QVERIFY(frame.isGlobe());
    const MeshTopology topology = gridTopology(QPointF(500000.0, -6100000.0), 100, 30.0);
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, nullptr);
    QVERIFY(locator);
    QVERIFY2(locator->leaves.size() >= 100,
             qPrintable(QStringLiteral("%1 leaves over 3 km").arg(locator->leaves.size())));
    // Every corner of every leaf's box, by the leaf's frame and by the geo frame; and back.
    double worst = 0.0;
    double worstBack = 0.0;
    for (const MeshLocatorLeaf &leaf : locator->leaves)
        for (int c = 0; c < 8; ++c) {
            const double lx = (c & 1) ? leaf.halfX : -leaf.halfX;
            const double ly = (c & 2) ? leaf.halfY : -leaf.halfY;
            const double lh = (c & 4) ? leaf.maxHeight : leaf.minHeight;
            const std::array<double, 9> &m = leaf.toWorld;
            const Vec3d byLeaf = leaf.anchor + Vec3d{m[0] * lx + m[3] * ly + m[6] * lh,
                                                     m[1] * lx + m[4] * ly + m[7] * lh,
                                                     m[2] * lx + m[5] * ly + m[8] * lh};
            Vec3d exact;
            QVERIFY(frame.canvasToWorld(locator->originX + leaf.centerX + lx,
                                        -(locator->originY + leaf.centerY + ly),
                                        leaf.midHeight + lh, exact));
            worst = std::max(worst, (byLeaf - exact).length());
            const Vec3d d = exact - leaf.anchor;
            const std::array<double, 9> &r = leaf.fromWorld;
            const double bx = r[0] * d.x + r[1] * d.y + r[2] * d.z;
            const double by = r[3] * d.x + r[4] * d.y + r[5] * d.z;
            const double bh = r[6] * d.x + r[7] * d.y + r[8] * d.z;
            worstBack = std::max(worstBack, std::hypot(bx - lx, by - ly, bh - lh));
        }
    qInfo("%zu leaves: worst corner %.4f m by the leaf's frame, %.4f back", locator->leaves.size(),
          worst, worstBack);
    QVERIFY2(worst < 0.01, qPrintable(QStringLiteral("%1 m off").arg(worst)));
    QVERIFY2(worstBack < 0.01, qPrintable(QStringLiteral("%1 units off back").arg(worstBack)));
}

void TestSceneMeshLocator::locatorTablesIgnoreTheTerrain()
{
    // Slice B2: the tables depend on the geometry and the relief, never on the terrain, so a
    // tile landing never rebuilds them; the terrain reaches the leaves through the bands alone.
    const QDir data(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")));
    Loaded loaded;
    QString error;
    QVERIFY2(loaded.open(data.filePath(QStringLiteral("globe3d_mesh/mesh2d.inp")),
                         data.filePath(QStringLiteral("globe3d_mesh/mesh2d.2d.h5")), &error),
             qPrintable(error));
    GeoFrame frame(loaded.window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());
    const MeshTopology topology = meshTopology(*loaded.results);
    PlateauHeights low(10.0f);
    PlateauHeights high(60.0f);
    HeightField onLow;
    onLow.setProvider(&low);
    onLow.setMeshPlacement(MeshPlacement::Draped);
    HeightField onHigh;
    onHigh.setProvider(&high);
    onHigh.setMeshPlacement(MeshPlacement::Draped);
    const std::shared_ptr<const MeshLocatorSnapshot> a = buildMeshLocator(topology, frame, &onLow);
    const std::shared_ptr<const MeshLocatorSnapshot> b = buildMeshLocator(topology, frame, &onHigh);
    QVERIFY(a && b);
    QCOMPARE(b->leafVertexXY, a->leafVertexXY);
    QCOMPARE(b->triangleWords, a->triangleWords);
    QCOMPARE(b->leafTables, a->leafTables);
    QCOMPARE(b->bins, a->bins);
    QCOMPARE(b->candidates, a->candidates);
    QCOMPARE(b->leaves.size(), a->leaves.size());
    for (std::size_t l = 0; l < a->leaves.size(); ++l) {
        const MeshLocatorLeaf &la = a->leaves[l];
        const MeshLocatorLeaf &lb = b->leaves[l];
        QVERIFY2(lb.midHeight == la.midHeight && lb.minHeight == la.minHeight &&
                     lb.maxHeight == la.maxHeight,
                 qPrintable(QStringLiteral("leaf %1: mid %2 vs %3, band %4..%5 vs %6..%7")
                                .arg(l)
                                .arg(la.midHeight)
                                .arg(lb.midHeight)
                                .arg(la.minHeight)
                                .arg(la.maxHeight)
                                .arg(lb.minHeight)
                                .arg(lb.maxHeight)));
        QCOMPARE(lb.anchor.x, la.anchor.x);
        QCOMPARE(lb.anchor.y, la.anchor.y);
        QCOMPARE(lb.anchor.z, la.anchor.z);
        QCOMPARE(lb.toWorld, la.toWorld);
        QCOMPARE(lb.centerX, la.centerX);
        QCOMPARE(lb.halfX, la.halfX);
    }
    // The bands tell the terrains apart: the plateau 50 m higher, every band 50 m higher.
    const std::shared_ptr<const MeshLocatorBands> bandsA = buildMeshLocatorBands(*a, onLow);
    const std::shared_ptr<const MeshLocatorBands> bandsB = buildMeshLocatorBands(*b, onHigh);
    QVERIFY(bandsA && bandsB);
    QCOMPARE(bandsA->locatorRevision, a->revision);
    QCOMPARE(bandsA->minMax.size(), a->leaves.size() * 2);
    QCOMPARE(bandsB->minMax.size(), bandsA->minMax.size());
    for (std::size_t i = 0; i < bandsA->minMax.size(); ++i)
        QVERIFY2(std::abs(double(bandsB->minMax[i]) - double(bandsA->minMax[i]) - 50.0) < 1e-3,
                 qPrintable(QStringLiteral("band value %1: %2 on the low plateau, %3 on the high")
                                .arg(i)
                                .arg(bandsA->minMax[i])
                                .arg(bandsB->minMax[i])));
}

void TestSceneMeshLocator::theTablesTakeUnder76BytesAQuadCell()
{
    // Slice D (owner 2026-12-12, option (a)): the tables are each leaf's own, contiguous and
    // 16-bit where they index into the leaf, so 10M quads fit the 1.2 GB graphics budget
    // beside the colors and strokes: at most 76 bytes a quad cell (760 MB at 10M).
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    const MeshTopology topology = gridTopology(QPointF(500000.0, -6100000.0), 300, 2.0);
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, nullptr);
    QVERIFY(locator);
    const double perCell = double(locator->gpuBytes()) / double(topology.cellCount);
    qInfo("%d quad cells in %zu leaves: %.2f MiB of tables, %.1f bytes a cell", topology.cellCount,
          locator->leaves.size(), double(locator->gpuBytes()) / (1024.0 * 1024.0), perCell);
    QVERIFY2(perCell <= 76.0,
             qPrintable(QStringLiteral("%1 bytes a quad cell, over 76").arg(perCell, 0, 'f', 1)));
}

void TestSceneMeshLocator::aLeafsTablesAreItsOwn()
{
    // Slice D: a pixel's search reads only its leaf's own tables. Every record of a leaf names
    // its vertices by entries of the leaf (equal to the topology's positions), its edges by the
    // leaf's edge table (the wireframe index the strokes use; none exactly on a quad's
    // diagonal), its cell by the topology's; every candidate of the leaf's bins is one of its
    // records; every triangle has one record; leafTables is the records' topology triangles
    // followed by the edge tables, then (S3) each leaf's vertex entries' topology vertex ids.
    const auto check = [&](const MeshTopology &topology, const GeoFrame &frame) {
        const std::shared_ptr<const MeshLocatorSnapshot> locator =
            buildMeshLocator(topology, frame, nullptr);
        QVERIFY(locator);
        const std::size_t records = locator->records();
        QCOMPARE(records, topology.triangles.size());
        QCOMPARE(locator->triangleWords.size(),
                 records * std::size_t(MeshLocatorSnapshot::kWordsPerTriangle));
        QVERIFY(locator->leafTables.size() >= records);
        QVERIFY2(locator->candidates.size() % 2 == 0, "the candidates are not padded to pairs");
        QVERIFY2((locator->leafVertexXY.size() / 2) % 2 == 0,
                 "the vertex entries are not padded to pairs");
        std::map<std::pair<int, int>, quint32> wire; // the wireframe index of each edge
        for (const std::array<int, 2> &edge : topology.edges)
            if (edge[0] != edge[1])
                wire.try_emplace({std::min(edge[0], edge[1]), std::max(edge[0], edge[1])},
                                 quint32(wire.size()));
        std::vector<char> seen(topology.triangles.size(), 0);
        std::size_t edgeEntries = 0;
        std::size_t vertexEntries = 0;
        const int G = MeshLocatorSnapshot::kGrid;
        for (std::size_t l = 0; l < locator->leaves.size(); ++l) {
            const MeshLocatorLeaf &leaf = locator->leaves[l];
            const QString where = QStringLiteral("leaf %1").arg(l);
            QVERIFY2(leaf.triangleCount <= quint32(MeshLocatorSnapshot::kLeafTriangles),
                     qPrintable(where));
            QVERIFY2(std::size_t(leaf.firstTriangle) + leaf.triangleCount <= records,
                     qPrintable(where));
            QVERIFY2(leaf.vertexCount <= 3 * leaf.triangleCount &&
                         leaf.vertexCount <= MeshLocatorSnapshot::kMaxLeafEntries,
                     qPrintable(where));
            QVERIFY2(std::size_t(leaf.firstVertex + leaf.vertexCount) * 2 <=
                         locator->leafVertexXY.size(),
                     qPrintable(where));
            QVERIFY2(leaf.firstEdge >= records && leaf.edgeCount <= 3 * leaf.triangleCount &&
                         std::size_t(leaf.firstEdge) + leaf.edgeCount <= locator->leafTables.size(),
                     qPrintable(where));
            edgeEntries += leaf.edgeCount;
            QVERIFY2(leaf.firstVertexId >= records &&
                         std::size_t(leaf.firstVertexId) + leaf.vertexCount <=
                             locator->leafTables.size(),
                     qPrintable(where));
            vertexEntries += leaf.vertexCount;
            for (quint32 j = leaf.firstTriangle; j < leaf.firstTriangle + leaf.triangleCount; ++j) {
                const quint32 *w =
                    locator->triangleWords.data() +
                    std::size_t(MeshLocatorSnapshot::kWordsPerTriangle) * std::size_t(j);
                const quint32 tri = locator->topologyTriangle(j);
                QVERIFY2(
                    tri < topology.triangles.size() && !seen[tri],
                    qPrintable(where +
                               QStringLiteral(": record %1 names triangle %2").arg(j).arg(tri)));
                seen[tri] = 1;
                QCOMPARE(int(w[3] & MeshLocatorSnapshot::kMaxCells),
                         topology.triangleCell[std::size_t(tri)]);
                const std::array<int, 3> &corners = topology.triangles[std::size_t(tri)];
                const quint32 lv[3] = {w[0] & 0xffffu, w[0] >> 16, w[1] & 0xffffu};
                const quint32 le[3] = {w[1] >> 16, w[2] & 0xffffu, w[2] >> 16};
                const quint32 mask = (w[3] >> 24) & 7u;
                for (std::size_t k = 0; k < 3; ++k) {
                    QVERIFY2(lv[k] < leaf.vertexCount,
                             qPrintable(where + QStringLiteral(": record %1 vertex %2 is entry %3")
                                                    .arg(j)
                                                    .arg(k)
                                                    .arg(lv[k])));
                    const std::size_t entry = 2 * (std::size_t(leaf.firstVertex) + lv[k]);
                    const QPointF p = topology.scene[corners[k]];
                    QCOMPARE(locator->leafVertexXY[entry], float(p.x() - locator->originX));
                    QCOMPARE(locator->leafVertexXY[entry + 1], float(p.y() - locator->originY));
                    // S3: the entry names its topology vertex, for the values' per-vertex texels.
                    QCOMPARE(locator->leafTables[std::size_t(leaf.firstVertexId) + lv[k]],
                             quint32(corners[k]));
                    const int a = corners[(k + 1) % 3];
                    const int b = corners[(k + 2) % 3];
                    const auto it = wire.find({std::min(a, b), std::max(a, b)});
                    const bool diagonal = (mask >> k) & 1u;
                    if (it == wire.end()) {
                        QCOMPARE(le[k], MeshLocatorSnapshot::kNoLocalEdge);
                        continue;
                    }
                    QVERIFY2(!diagonal, qPrintable(where + QStringLiteral(": record %1 edge %2 is"
                                                                          " a wireframe edge and"
                                                                          " a diagonal")
                                                               .arg(j)
                                                               .arg(k)));
                    QVERIFY2(le[k] < leaf.edgeCount,
                             qPrintable(where + QStringLiteral(": record %1 edge %2 is entry %3")
                                                    .arg(j)
                                                    .arg(k)
                                                    .arg(le[k])));
                    QCOMPARE(locator->leafTables[std::size_t(leaf.firstEdge) + le[k]], it->second);
                }
            }
            for (std::size_t bin = leaf.firstBin; bin < std::size_t(leaf.firstBin) + G * G; ++bin) {
                const quint32 offset = locator->bins[2 * bin];
                const quint32 count = locator->bins[2 * bin + 1];
                QVERIFY2(std::size_t(offset) + count <= locator->candidates.size(),
                         qPrintable(where));
                for (quint32 c = 0; c < count; ++c)
                    QVERIFY2(locator->candidates[offset + c] < leaf.triangleCount,
                             qPrintable(where + QStringLiteral(": candidate %1 of bin %2")
                                                    .arg(locator->candidates[offset + c])
                                                    .arg(bin)));
            }
        }
        QCOMPARE(locator->leafTables.size(), records + edgeEntries + vertexEntries);
        // One id per entry; leafVertexXY alone is padded to pairs.
        QVERIFY(vertexEntries == locator->leafVertexXY.size() / 2 ||
                vertexEntries + 1 == locator->leafVertexXY.size() / 2);
        QCOMPARE(std::size_t(std::count(seen.begin(), seen.end(), char(1))), records);
        qInfo("%zu triangles in %zu leaves: %zu vertex entries, %zu edge entries, %zu candidates",
              records, locator->leaves.size(), locator->leafVertexXY.size() / 2, edgeEntries,
              locator->candidates.size());
    };
    // Quads, with their diagonals, on the globe.
    {
        SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
        GeoFrame frame(&srs);
        check(gridTopology(QPointF(500000.0, -6100000.0), 120, 5.0), frame);
    }
    // The Bellinge fixture.
    {
        const QDir data(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")));
        Loaded loaded;
        QString error;
        QVERIFY2(loaded.open(data.filePath(QStringLiteral("globe3d_mesh/mesh2d.inp")),
                             data.filePath(QStringLiteral("globe3d_mesh/mesh2d.2d.h5")), &error),
                 qPrintable(error));
        GeoFrame frame(loaded.window->canvas()->canvasSRS());
        check(meshTopology(*loaded.results), frame);
    }
}

void TestSceneMeshLocator::bandsCoverTheGroundUnderEachLeaf()
{
    // Slice B2: the band of each leaf spans the displayed ground over its box, as HeightField
    // reads it (feathered to the base, exaggerated), with the slab's margin and little more.
    const QDir data(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")));
    Loaded loaded;
    QString error;
    QVERIFY2(loaded.open(data.filePath(QStringLiteral("globe3d_mesh/mesh2d.inp")),
                         data.filePath(QStringLiteral("globe3d_mesh/mesh2d.2d.h5")), &error),
             qPrintable(error));
    GeoFrame frame(loaded.window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());
    const MeshTopology topology = meshTopology(*loaded.results);
    const std::unique_ptr<BumpHeights> bumps = fixtureBumps();
    HeightField relief;
    relief.setProvider(bumps.get());
    relief.setMeshPlacement(MeshPlacement::Draped);
    relief.setRelief(1.5, 4.0);
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, &relief);
    QVERIFY(locator);
    const std::shared_ptr<const MeshLocatorBands> bands = buildMeshLocatorBands(*locator, relief);
    QVERIFY(bands);
    QCOMPARE(bands->locatorRevision, locator->revision);
    QCOMPARE(bands->terrainRevision, bumps->revision());
    QCOMPARE(bands->minMax.size(), locator->leaves.size() * 2);
    for (std::size_t l = 0; l < locator->leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = locator->leaves[l];
        const double bandMin = leaf.midHeight + bands->minMax[2 * l];
        const double bandMax = leaf.midHeight + bands->minMax[2 * l + 1];
        double groundMin = std::numeric_limits<double>::infinity();
        double groundMax = -std::numeric_limits<double>::infinity();
        // Half a meter apart: the bumps' crests (every 15 m) within a few centimeters.
        const int nx = std::clamp(int(std::ceil(4.0 * leaf.halfX)) + 1, 2, 400);
        const int ny = std::clamp(int(std::ceil(4.0 * leaf.halfY)) + 1, 2, 400);
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
                const double x =
                    locator->originX + leaf.centerX + leaf.halfX * (2.0 * i / (nx - 1) - 1.0);
                const double y =
                    locator->originY + leaf.centerY + leaf.halfY * (2.0 * j / (ny - 1) - 1.0);
                double lon = 0.0;
                double lat = 0.0;
                QVERIFY(frame.canvasToGeodetic(x, -y, lon, lat));
                const double h = relief.heightAt(lon, lat);
                groundMin = std::min(groundMin, h);
                groundMax = std::max(groundMax, h);
                QVERIFY2(h >= bandMin && h <= bandMax,
                         qPrintable(QStringLiteral("leaf %1: ground %2 m outside the band %3..%4")
                                        .arg(l)
                                        .arg(h)
                                        .arg(bandMin)
                                        .arg(bandMax)));
            }
        qInfo("leaf %zu: ground %.2f..%.2f, band %.2f..%.2f (slab %.2f)", l, groundMin, groundMax,
              bandMin, bandMax, leaf.slab);
        QVERIFY2(groundMax - groundMin > 2.0, "the ground is nearly level under this leaf");
        QVERIFY2(bandMax - bandMin <= groundMax - groundMin + 2.0 * leaf.slab + 1.0,
                 qPrintable(QStringLiteral("leaf %1: the band %2 m wide spans far more than the "
                                           "ground's %3 m and two slabs of %4 m")
                                .arg(l)
                                .arg(bandMax - bandMin)
                                .arg(groundMax - groundMin)
                                .arg(leaf.slab)));
    }
}

void TestSceneMeshLocator::bandsUploadWithoutTheTables()
{
    // Slice B2: new bands rewrite the leaves' texels alone (one tile landing, one small upload);
    // bands built for another locator are left aside.
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    GlobeRenderer renderer;
    renderer.setHeightProvider(scene.heights());
    auto owned = std::make_unique<MeshPass>();
    MeshPass *mesh = owned.get();
    renderer.addPass(std::move(owned));
    mesh->setMesh(scene.ground);
    mesh->setLocator(scene.locator);
    mesh->setLocatorBands(scene.bands);
    mesh->setColors(scene.colors);
    mesh->setEdgeStyle(scene.colors->edgeWidth, scene.colors->edgeColor);
    mesh->setSelection(scene.selection);
    const auto settled = [&] {
        for (int i = 0; i < 60; ++i) {
            if (scene.target->frame(renderer, input) < 0.0)
                return false;
            if (!renderer.stats().pending)
                return true;
        }
        return false;
    };
    QVERIFY(settled());
    MeshPass::Stats first = mesh->stats();
    QVERIFY2(first.locator && first.uploadedLocator && first.uploadedBands,
             "the first frame did not write the tables and the bands");
    // The leaves' table, whole rows of it (uploadTable pads a row).
    const qint64 leafTexels =
        qint64(scene.locator->leaves.size()) * MeshLocatorSnapshot::kTexelsPerLeaf;
    const qint64 leafBytes = (leafTexels + MeshPass::kLocatorTableWidth - 1) /
                             MeshPass::kLocatorTableWidth * MeshPass::kLocatorTableWidth * 16;
    // A second frame writes nothing.
    QVERIFY(scene.target->frame(renderer, input) >= 0.0);
    MeshPass::Stats steady = mesh->stats();
    QVERIFY(!steady.uploadedLocator && !steady.uploadedBands && steady.uploadedBytes == 0);
    // New bands: the leaves alone.
    auto raised = std::make_shared<MeshLocatorBands>(*scene.bands);
    raised->revision = scene.bands->revision + 1000;
    for (std::size_t l = 0; l < scene.locator->leaves.size(); ++l)
        raised->minMax[2 * l + 1] += 1.0f;
    mesh->setLocatorBands(raised);
    QVERIFY(scene.target->frame(renderer, input) >= 0.0);
    MeshPass::Stats rewritten = mesh->stats();
    QVERIFY2(rewritten.uploadedBands && !rewritten.uploadedLocator,
             qPrintable(QStringLiteral("new bands: bands written %1, tables written %2")
                            .arg(rewritten.uploadedBands)
                            .arg(rewritten.uploadedLocator)));
    QVERIFY2(rewritten.uploadedBytes == leafBytes && leafBytes < first.uploadedBytes,
             qPrintable(QStringLiteral("new bands wrote %1 bytes; the leaves are %2, the first "
                                       "frame wrote %3")
                            .arg(rewritten.uploadedBytes)
                            .arg(leafBytes)
                            .arg(first.uploadedBytes)));
    // Another locator's bands: left aside, the leaves back on their own bands (the bed's), then
    // nothing more.
    auto stale = std::make_shared<MeshLocatorBands>(*raised);
    stale->revision += 1;
    stale->locatorRevision += 1;
    mesh->setLocatorBands(stale);
    QVERIFY(scene.target->frame(renderer, input) >= 0.0);
    MeshPass::Stats own = mesh->stats();
    QVERIFY2(own.uploadedBands && !own.uploadedLocator && own.uploadedBytes == leafBytes,
             qPrintable(QStringLiteral("another locator's bands: bands written %1, tables "
                                       "written %2, %3 bytes")
                            .arg(own.uploadedBands)
                            .arg(own.uploadedLocator)
                            .arg(own.uploadedBytes)));
    QVERIFY(scene.target->frame(renderer, input) >= 0.0);
    MeshPass::Stats quiet = mesh->stats();
    QVERIFY2(!quiet.uploadedBands && !quiet.uploadedLocator && quiet.uploadedBytes == 0,
             "the frame after another locator's bands wrote again");
    renderer.release();
}

void TestSceneMeshLocator::locatorMatchesTheDecal_data()
{
    QTest::addColumn<bool>("bumps");
    QTest::addColumn<bool>("quads");
    QTest::newRow("plateau") << false << false;
    QTest::newRow("bumps") << true << false;
    // Slice D: several leaves and diagonals (the 800-triangle fixture is one leaf without any).
    QTest::newRow("quadsPlateau") << false << true;
    QTest::newRow("quadsBumps") << true << true;
}

void TestSceneMeshLocator::locatorMatchesTheDecal()
{
    QFETCH(bool, bumps);
    QFETCH(bool, quads);
    Scene scene;
    if (bumps)
        scene.terrain = fixtureBumps();
    scene.quads = quads;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    // The fixture is dry at every step (its depth formula never rises above the bed over so small
    // a mesh): the fills are compared on the scale fixtures by locatorMeasurement.
    qInfo("%d of %d cells have a fill, %zu leaves", filledCells(*scene.colors),
          scene.loaded.results->cellCount(), scene.locator->leaves.size());
    if (quads)
        QVERIFY2(scene.locator->leaves.size() >= 8,
                 qPrintable(QStringLiteral("%1 leaves: the quad fixture must span several")
                                .arg(scene.locator->leaves.size())));
    scene.compareViews(QStringLiteral("match-") + QLatin1String(QTest::currentDataTag()),
                       [](const MeshPass::Stats &, const char *) {});
}

void TestSceneMeshLocator::locatorStrokesMatchTheDecal()
{
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    // The fixture's own colors: 2D's slope emphasis gives every edge its own stroke (C6b), drawn
    // under one edge style that lets edges draw at all.
    const std::shared_ptr<const MeshColorsSnapshot> built =
        buildMeshColors(*scene.loaded.results, nullptr, scene.ground.get(), false);
    QVERIFY(built);
    auto styled = std::make_shared<MeshColorsSnapshot>(*built);
    styled->edgeWidth = 1.0;
    styled->edgeColor = QColor(20, 20, 20, 230);
    QVERIFY2(styled->edgeColors.size() == scene.ground->edgeSlopes.size() &&
                 styled->edgeWidths.size() == scene.ground->edgeSlopes.size() &&
                 !styled->edgeColors.empty(),
             "the fixture's colors carry no stroke per edge");
    const int stroked = int(std::count_if(styled->edgeColors.begin(), styled->edgeColors.end(),
                                          [](quint32 c) { return (c >> 24) != 0u; }));
    qInfo("%d of %zu edges have a stroke of their own", stroked, styled->edgeColors.size());
    QVERIFY2(stroked > 0, "no edge has a stroke of its own");
    scene.colors = styled;
    scene.compareViews(QStringLiteral("strokes"), [](const MeshPass::Stats &s, const char *who) {
        QVERIFY2(s.styledEdges > 0,
                 qPrintable(QStringLiteral("%1 drew no stroke per edge").arg(QLatin1String(who))));
    });
}

void TestSceneMeshLocator::locatorFieldsMatchTheDecal_data()
{
    QTest::addColumn<QList<int>>("kinds");
    QTest::newRow("colors") << QList<int>{int(MeshFieldLayer::Kind::Colors)};
    QTest::newRow("bands") << QList<int>{int(MeshFieldLayer::Kind::Bands)};
    QTest::newRow("isolines") << QList<int>{int(MeshFieldLayer::Kind::Isolines)};
    // Two layers in one locator draw; three take two.
    QTest::newRow("bandsAndIsolines")
        << QList<int>{int(MeshFieldLayer::Kind::Bands), int(MeshFieldLayer::Kind::Isolines)};
    QTest::newRow("threeLayers") << QList<int>{int(MeshFieldLayer::Kind::Colors),
                                               int(MeshFieldLayer::Kind::Bands),
                                               int(MeshFieldLayer::Kind::Isolines)};
}

void TestSceneMeshLocator::locatorFieldsMatchTheDecal()
{
    QFETCH(QList<int>, kinds);
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    // The fills left to the fields (fieldsApart), the fields synthetic: the fixture is dry.
    scene.colors = scene.plainColors(true);
    QVERIFY(scene.colors);
    auto fields = std::make_shared<MeshFieldsSnapshot>();
    for (int kind : kinds)
        fields->layers.push_back(syntheticField(scene.topology, MeshFieldLayer::Kind(kind)));
    fields->triangles = scene.topology.triangles.size();
    fields->geomRevision = scene.ground->geomRevision;
    fields->revision = 1000u + quint64(kinds.size());
    scene.fields = fields;
    const int layers = int(kinds.size());
    scene.compareViews(QStringLiteral("fields-") + QLatin1String(QTest::currentDataTag()),
                       [layers](const MeshPass::Stats &s, const char *who) {
                           QVERIFY2(s.fieldLayers == layers,
                                    qPrintable(QStringLiteral("%1 drew %2 field layers, not %3")
                                                   .arg(QLatin1String(who))
                                                   .arg(s.fieldLayers)
                                                   .arg(layers)));
                       });
}

void TestSceneMeshLocator::locatorSelectedEdgesMatchTheDecal()
{
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    // Every fifth cell and every seventh edge selected (owner 2026-12-10: the mesh layer's
    // selected edges wear 2D's cyan stroke).
    auto selection = std::make_shared<MeshSelectionSnapshot>(*scene.selection);
    const int cells = scene.loaded.results->cellCount();
    selection->cellCount = cells;
    selection->flags.assign(std::size_t(cells), 0);
    selection->selectedCount = 0;
    for (int c = 0; c < cells; c += 5) {
        selection->flags[std::size_t(c)] = 1;
        ++selection->selectedCount;
    }
    selection->edgeFlags.assign(scene.ground->edgeSlopes.size(), 0);
    selection->selectedEdges = 0;
    for (std::size_t e = 0; e < selection->edgeFlags.size(); e += 7) {
        selection->edgeFlags[e] = 1;
        ++selection->selectedEdges;
    }
    selection->revision = 20261211u;
    QVERIFY(selection->selectedEdges > 0 && selection->selectedCount > 0);
    scene.selection = selection;
    scene.compareViews(
        QStringLiteral("selected-edges"), [](const MeshPass::Stats &s, const char *who) {
            QVERIFY2(s.selected > 0 && s.selectedEdges > 0,
                     qPrintable(QStringLiteral("%1 drew %2 selected cells and %3 selected edges")
                                    .arg(QLatin1String(who))
                                    .arg(s.selected)
                                    .arg(s.selectedEdges)));
        });
}

void TestSceneMeshLocator::locatorYieldsToThePrismOnRequest()
{
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    // The switch back to M5's prism, for a comparison on any machine.
    qputenv("SWMMVIS_MESH_GROUND", "prism");
    const auto restore = qScopeGuard([] { qunsetenv("SWMMVIS_MESH_GROUND"); });
    scene.camera.setMode(Mode::Plan);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 0.0, 0.0);
    QImage image;
    MeshPass::Stats stats;
    QVERIFY(scene.draw(inputFor(scene.camera), 2, &image, &stats));
    QVERIFY2(stats.decal && !stats.locator,
             "SWMMVIS_MESH_GROUND=prism did not keep the prism decal with a locator set");
}

void TestSceneMeshLocator::locatorDrawsAChunklessSnapshot()
{
    // S2 (B3, 2026-12-11): the view's geometry for a mesh on the ground carries no triangles
    // (MeshGroundGeometry::Locator); the pass draws it by its locator alone, the same picture as
    // the prism decal of the whole geometry, submitting no cell triangle and uploading no vertex.
    // Without a locator such a geometry draws nothing, and its stats say so.
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    QVERIFY2(scene.bare->chunks.empty() && scene.bare->skirt.empty(),
             qPrintable(QStringLiteral("the Locator geometry still carries %1 chunks")
                            .arg(scene.bare->chunks.size())));
    QCOMPARE(scene.bare->cellCount, scene.ground->cellCount);
    QCOMPARE(scene.bare->triangles, scene.ground->triangles);
    QCOMPARE(scene.bare->geomRevision, scene.ground->geomRevision);
    scene.compareViews(
        QStringLiteral("chunkless"),
        [](const MeshPass::Stats &s, const char *who) {
            if (std::strcmp(who, "the locator") != 0)
                return;
            QVERIFY2(s.triangles == 0 && s.skirtTriangles == 0 && !s.uploadedGeometry,
                     qPrintable(QStringLiteral("%1 drew %2 cell and %3 skirt triangles from a "
                                               "geometry without any")
                                    .arg(QLatin1String(who))
                                    .arg(s.triangles)
                                    .arg(s.skirtTriangles)));
            QVERIFY2(s.leaves > 0, "the locator drew no leaf");
        },
        3);
    if (QTest::currentTestFailed())
        return;
    // No locator: nothing drawn, the terrain alone.
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    QImage terrain, alone;
    MeshPass::Stats none;
    QVERIFY(scene.draw(input, 0, &terrain, nullptr));
    QVERIFY(scene.draw(input, 4, &alone, &none));
    QVERIFY2(!none.decal && !none.locator && none.draws == 0 && none.triangles == 0,
             qPrintable(QStringLiteral("without a locator the chunk-less geometry recorded %1 "
                                       "draws (decal %2)")
                            .arg(none.draws)
                            .arg(none.decal)));
    QCOMPARE(differing(alone, terrain, 2), 0);
}

void TestSceneMeshLocator::locatorMeasurement()
{
    const QString h5 = qEnvironmentVariable("GLOBE_MESH_H5");
    if (h5.isEmpty())
        QSKIP("Set GLOBE_MESH_H5 to a 2D results file (tests/tools/make_synthetic_2d_project.py).");
    const QString inp = modelFor(h5);
    QVERIFY2(QFileInfo::exists(inp), qPrintable(QStringLiteral("no model at %1").arg(inp)));
    Device device = openDevice(QRhi::EnableTimestamps);
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    QRhi &rhi = *device.rhi;
    const QSize size = frameSize();
    QJsonObject report;
    report.insert(QStringLiteral("h5"), h5);
    report.insert(QStringLiteral("backend"), QString::fromUtf8(rhi.backendName()));
    report.insert(QStringLiteral("adapter"), QString::fromUtf8(rhi.driverInfo().deviceName));
    report.insert(QStringLiteral("frameWidth"), size.width());
    report.insert(QStringLiteral("frameHeight"), size.height());

    Loaded loaded;
    QString error;
    QVERIFY2(loaded.open(inp, h5, &error), qPrintable(error));
    SWMM2DResultsLayer *results = loaded.results;
    report.insert(QStringLiteral("cells"), results->cellCount());
    GeoFrame frame(loaded.window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());

    PlateauHeights plateau(10.0f);
    HeightField relief;
    relief.setProvider(&plateau);
    relief.setMeshPlacement(MeshPlacement::Draped);
    QElapsedTimer clock;
    clock.start();
    const std::shared_ptr<const MeshSnapshot> ground = buildMeshSnapshot(*results, frame, &relief);
    report.insert(QStringLiteral("decalSnapshotMs"), msSince(clock));
    QVERIFY(ground && ground->onGround);
    clock.restart();
    const MeshTopology topology = meshTopology(*results);
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, &relief);
    report.insert(QStringLiteral("locatorBuildMs"), msSince(clock));
    QVERIFY(locator);
    report.insert(QStringLiteral("locatorLeaves"), qint64(locator->leaves.size()));
    report.insert(QStringLiteral("locatorCandidates"), qint64(locator->candidates.size()));
    report.insert(QStringLiteral("locatorTableMiB"),
                  double(locator->gpuBytes()) / (1024.0 * 1024.0));
    // The same colors for both, as in locatorMatchesTheDecal: the layer's slope emphasis
    // dropped, one edge style set on both and the depth fill baked into the cells' colors
    // (fieldsApart false).
    const std::shared_ptr<const MeshColorsSnapshot> colors = [&] {
        auto plain = std::make_shared<MeshColorsSnapshot>(
            *buildMeshColors(*results, nullptr, ground.get(), false));
        plain->edgeColors.clear();
        plain->edgeWidths.clear();
        plain->edgeWidth = 1.0;
        plain->edgeColor = QColor(20, 20, 20, 230);
        return std::shared_ptr<const MeshColorsSnapshot>(plain);
    }();
    const std::shared_ptr<const MeshSelectionSnapshot> selection = buildMeshSelection(*results);
    QVERIFY(colors);
    report.insert(QStringLiteral("filledCells"), filledCells(*colors));
    QVERIFY2(filledCells(*colors) > 0, "no cell has a fill: the comparison would skip the fills");

    Target target(rhi, size);
    QVERIFY(target.ok);
    const MapExtent extent = loaded.window->canvas()->layerExtentInCanvasCRS(results);
    QVERIFY(extent.isValid());
    const double cx = 0.5 * (extent.xMin() + extent.xMax());
    const double cy = 0.5 * (extent.yMin() + extent.yMax());
    const double diagonal =
        std::hypot(extent.xMax() - extent.xMin(), extent.yMax() - extent.yMin());
    Vec3d center;
    Vec3d corner;
    QVERIFY(frame.canvasToWorld(cx, cy, 0.0, center));
    QVERIFY(frame.canvasToWorld(extent.xMin() + 40.0, extent.yMin() + 40.0, 10.0, corner));
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize(size);
    const QString dir = qEnvironmentVariable("GLOBE_SCALE_OUT", QStringLiteral(SCENE_TEST_OUTPUT));
    QDir().mkpath(dir);
    const QString name = QFileInfo(QFileInfo(h5).path()).fileName();
    const QString label = QStringLiteral("%1-%2x%3").arg(name).arg(size.width()).arg(size.height());

    // One renderer per method, kept across the views (the uploads land once).
    GlobeRenderer decalRenderer;
    decalRenderer.setHeightProvider(&plateau);
    MeshPass *mesh = nullptr;
    {
        auto owned = std::make_unique<MeshPass>();
        mesh = owned.get();
        decalRenderer.addPass(std::move(owned));
        mesh->setMesh(ground);
        mesh->setColors(colors);
        mesh->setEdgeStyle(colors->edgeWidth, colors->edgeColor);
        mesh->setSelection(selection);
    }
    GlobeRenderer locatorRenderer;
    locatorRenderer.setHeightProvider(&plateau);
    MeshPass *located = nullptr;
    {
        auto owned = std::make_unique<MeshPass>();
        located = owned.get();
        locatorRenderer.addPass(std::move(owned));
        located->setMesh(ground);
        located->setLocator(locator);
        located->setColors(colors);
        located->setEdgeStyle(colors->edgeWidth, colors->edgeColor);
        located->setSelection(selection);
    }
    GlobeRenderer bareRenderer;
    bareRenderer.setHeightProvider(&plateau);
    const auto release = qScopeGuard([&] {
        decalRenderer.release();
        locatorRenderer.release();
        bareRenderer.release();
    });

    const auto frames = [&](GlobeRenderer &renderer, const GlobeRenderer::FrameInput &input,
                            QImage *image, QJsonObject *out) {
        constexpr int kFrames = 20;
        std::vector<double> wall, gpu;
        for (int i = 0; i < 60; ++i) {
            if (target.frame(renderer, input) < 0.0)
                return false;
            if (!renderer.stats().pending)
                break;
        }
        for (int i = 0; i < kFrames; ++i) {
            const double ms = target.frame(renderer, input, i == kFrames - 1 ? image : nullptr);
            if (ms < 0.0)
                return false;
            wall.push_back(ms);
            gpu.push_back(renderer.stats().gpuMs);
        }
        if (out) {
            out->insert(QStringLiteral("wallMedianMs"), median(wall));
            out->insert(QStringLiteral("wallMaxMs"), *std::max_element(wall.begin(), wall.end()));
            out->insert(QStringLiteral("gpuMedianMs"), median(gpu));
        }
        return true;
    };
    const auto view = [&](const char *which) {
        const GlobeRenderer::FrameInput input = inputFor(camera);
        QImage bare, decal, picture;
        QJsonObject decalOut, locatorOut;
        QVERIFY(frames(bareRenderer, input, &bare, nullptr));
        QVERIFY(frames(decalRenderer, input, &decal, &decalOut));
        QVERIFY2(mesh->stats().decal && !mesh->stats().locator, "the decal did not draw");
        decalOut.insert(QStringLiteral("trianglesSubmitted"), mesh->stats().trianglesSubmitted);
        decalOut.insert(QStringLiteral("draws"), mesh->stats().draws);
        QVERIFY(frames(locatorRenderer, input, &picture, &locatorOut));
        QVERIFY2(located->stats().locator, "the locator did not draw");
        locatorOut.insert(QStringLiteral("leaves"), located->stats().leaves);
        locatorOut.insert(QStringLiteral("draws"), located->stats().draws);
        decal.save(dir +
                   QStringLiteral("/locate-%1-%2-decal.png").arg(label, QLatin1String(which)));
        picture.save(dir +
                     QStringLiteral("/locate-%1-%2-locator.png").arg(label, QLatin1String(which)));
        const int footprint = differing(decal, bare, 2);
        const int differ = differing(picture, decal, 8);
        QJsonObject out;
        out.insert(QStringLiteral("decal"), decalOut);
        out.insert(QStringLiteral("locator"), locatorOut);
        out.insert(QStringLiteral("footprintPx"), footprint);
        out.insert(QStringLiteral("differPx"), differ);
        out.insert(QStringLiteral("differShare"), footprint > 0 ? double(differ) / footprint : 0.0);
        // About how many device pixels a cell spans in this view.
        out.insert(QStringLiteral("pixelsPerCell"),
                   footprint > 0 ? double(footprint) / results->cellCount() : 0.0);
        out.insert(QStringLiteral("eyeAltitudeM"), camera.eyeAltitude());
        report.insert(QLatin1String(which), out);
        qInfo("%s: decal %.1f ms, locator %.1f ms (gpu %.1f / %.1f), %d of %d px differ", which,
              decalOut.value(QStringLiteral("wallMedianMs")).toDouble(),
              locatorOut.value(QStringLiteral("wallMedianMs")).toDouble(),
              decalOut.value(QStringLiteral("gpuMedianMs")).toDouble(),
              locatorOut.value(QStringLiteral("gpuMedianMs")).toDouble(), differ, footprint);
    };
    const auto save = [&] {
        QFile file(dir + QStringLiteral("/locate-%1.json").arg(label));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return false;
        file.write(QJsonDocument(report).toJson(QJsonDocument::Indented));
        return true;
    };
    camera.setMode(Mode::Plan);
    camera.lookAt(center, 0.7 * diagonal, 0.0, 0.0);
    view("groundOverview");
    QVERIFY(save());
    if (QTest::currentTestFailed())
        return;
    camera.setMode(Mode::Perspective);
    camera.lookAt(corner, 60.0, 35.0, 70.0);
    view("groundStreet");
    QVERIFY(save());
    if (QTest::currentTestFailed())
        return;
    camera.lookAt(center, 0.25 * diagonal, 45.0, 60.0);
    view("groundOrbit");
    QVERIFY(save());
    // The orbit as navigation: 24 headings, every frame a camera move, each method.
    const auto orbit = [&](GlobeRenderer &renderer, const char *key) {
        std::vector<double> wall;
        for (int i = 0; i <= 24; ++i) {
            camera.lookAt(center, 0.25 * diagonal, 15.0 * i, 60.0);
            const double ms = target.frame(renderer, inputFor(camera));
            QVERIFY(ms >= 0.0);
            wall.push_back(ms);
        }
        report.insert(QLatin1String(key), median(wall));
    };
    orbit(decalRenderer, "orbitDecalMedianMs");
    orbit(locatorRenderer, "orbitLocatorMedianMs");
    QVERIFY(save());
}

void TestSceneMeshLocator::locatorScale()
{
    // Scalability S2 Slice C: the on-ground mesh at scale as the view builds and draws it after
    // S2 B3: the geometry without triangles (GUI thread), the topology copy (GUI), the locator
    // (the worker's), the bands (GUI: a tile landing's cost, at a coarse and at lidar-deep DEM
    // zooms), the colors; then the first frame (uploads) and the frames at three views and
    // along an orbit, the locator alone (locatorMeasurement holds the comparison with the prism).
    const QString h5 = qEnvironmentVariable("GLOBE_MESH_H5");
    if (h5.isEmpty())
        QSKIP("Set GLOBE_MESH_H5 to a 2D results file (tests/tools/make_synthetic_2d_project.py).");
    const QString inp = modelFor(h5);
    QVERIFY2(QFileInfo::exists(inp), qPrintable(QStringLiteral("no model at %1").arg(inp)));
    Device device = openDevice(QRhi::EnableTimestamps);
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    QRhi &rhi = *device.rhi;
    const QSize size = frameSize();
    QJsonObject report;
    report.insert(QStringLiteral("h5"), h5);
    report.insert(QStringLiteral("backend"), QString::fromUtf8(rhi.backendName()));
    report.insert(QStringLiteral("adapter"), QString::fromUtf8(rhi.driverInfo().deviceName));
    report.insert(QStringLiteral("frameWidth"), size.width());
    report.insert(QStringLiteral("frameHeight"), size.height());

    const qint64 footprintStart = footprintBytes();
    QElapsedTimer clock;
    clock.start();
    Loaded loaded;
    QString error;
    QVERIFY2(loaded.open(inp, h5, &error), qPrintable(error));
    report.insert(QStringLiteral("loadMs"), msSince(clock));
    report.insert(QStringLiteral("loadFootprintMiB"), mib(footprintBytes() - footprintStart));
    SWMM2DResultsLayer *results = loaded.results;
    report.insert(QStringLiteral("cells"), results->cellCount());
    GeoFrame frame(loaded.window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());

    PlateauHeights plateau(10.0f);
    HeightField relief;
    relief.setProvider(&plateau);
    relief.setMeshPlacement(MeshPlacement::Draped);
    // GlobeView::rebuildMesh on a terrain: the geometry without triangles, on the GUI thread.
    const qint64 footprintLoaded = footprintBytes();
    clock.restart();
    const std::shared_ptr<const MeshSnapshot> bare =
        buildMeshSnapshot(*results, frame, &relief, MeshGroundGeometry::Locator);
    const double bareMs = msSince(clock);
    report.insert(QStringLiteral("bareSnapshotMs"), bareMs);
    QVERIFY(bare && bare->onGround && bare->chunks.empty());
    // GlobeView::rebuildMeshLocator: the topology copied on the GUI thread, the locator built
    // on the worker.
    clock.restart();
    const MeshTopology topology = meshTopology(*results);
    const double topologyMs = msSince(clock);
    report.insert(QStringLiteral("topologyCopyMs"), topologyMs);
    clock.restart();
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, &relief);
    const double locatorMs = msSince(clock);
    report.insert(QStringLiteral("locatorBuildMs"), locatorMs);
    QVERIFY(locator);
    report.insert(QStringLiteral("locatorLeaves"), qint64(locator->leaves.size()));
    report.insert(QStringLiteral("locatorCandidates"), qint64(locator->candidates.size()));
    report.insert(QStringLiteral("locatorTableMiB"), mib(qint64(locator->gpuBytes())));
    // The bands (GUI thread: what a tile landing costs) under a plateau whose tiles exist at
    // every zoom to the DEM's deepest (10 a coarse DEM, 16 a 10 m one, 20 a lidar one): every
    // tile under the mesh cached at that zoom, the most a landing can read.
    QJsonObject bandsOut;
    std::shared_ptr<const MeshLocatorBands> bands;
    for (const int zoom : {10, 16, 20}) {
        PlateauHeights deep(10.0f, zoom);
        HeightField onDeep;
        onDeep.setProvider(&deep);
        onDeep.setMeshPlacement(MeshPlacement::Draped);
        std::vector<double> ms;
        for (int i = 0; i < 3; ++i) {
            clock.restart();
            const std::shared_ptr<const MeshLocatorBands> built =
                buildMeshLocatorBands(*locator, onDeep);
            ms.push_back(msSince(clock));
            QVERIFY(built);
            if (zoom == 10)
                bands = built;
        }
        bandsOut.insert(QStringLiteral("zoom%1").arg(zoom), median(ms));
        qInfo("bands at zoom %d: %.1f ms", zoom, median(ms));
    }
    report.insert(QStringLiteral("bandsBuildMs"), bandsOut);
    QVERIFY(bands);
    // GlobeView::rebuildMesh: the colors with the fields apart, the fields, the selection.
    clock.restart();
    const std::shared_ptr<const MeshColorsSnapshot> colors =
        buildMeshColors(*results, nullptr, bare.get(), true);
    const double colorsMs = msSince(clock);
    report.insert(QStringLiteral("colorsMs"), colorsMs);
    clock.restart();
    const std::shared_ptr<const MeshFieldsSnapshot> fields = buildMeshFields(*results);
    const double fieldsMs = msSince(clock);
    report.insert(QStringLiteral("fieldsMs"), fieldsMs);
    clock.restart();
    const std::shared_ptr<const MeshSelectionSnapshot> selection =
        buildMeshSelection(*results, nullptr, bare.get(), &frame, &relief);
    const double selectionMs = msSince(clock);
    report.insert(QStringLiteral("selectionMs"), selectionMs);
    QVERIFY(colors);
    report.insert(QStringLiteral("filledCells"), filledCells(*colors));
    report.insert(QStringLiteral("buildsFootprintMiB"), mib(footprintBytes() - footprintLoaded));
    // The GUI thread's work before the first frame (the bands once, at zoom 10).
    const double guiMs = bareMs + topologyMs + bandsOut.value(QStringLiteral("zoom10")).toDouble() +
                         colorsMs + fieldsMs + selectionMs;
    report.insert(QStringLiteral("guiBuildMs"), guiMs);

    Target target(rhi, size);
    QVERIFY(target.ok);
    const MapExtent extent = loaded.window->canvas()->layerExtentInCanvasCRS(results);
    QVERIFY(extent.isValid());
    const double cx = 0.5 * (extent.xMin() + extent.xMax());
    const double cy = 0.5 * (extent.yMin() + extent.yMax());
    const double diagonal =
        std::hypot(extent.xMax() - extent.xMin(), extent.yMax() - extent.yMin());
    Vec3d center;
    Vec3d corner;
    QVERIFY(frame.canvasToWorld(cx, cy, 0.0, center));
    QVERIFY(frame.canvasToWorld(extent.xMin() + 40.0, extent.yMin() + 40.0, 10.0, corner));
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize(size);
    const QString dir = qEnvironmentVariable("GLOBE_SCALE_OUT", QStringLiteral(SCENE_TEST_OUTPUT));
    QDir().mkpath(dir);
    const QString name = QFileInfo(QFileInfo(h5).path()).fileName();
    const QString label = QStringLiteral("%1-%2x%3").arg(name).arg(size.width()).arg(size.height());

    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    MeshPass *located = nullptr;
    {
        auto owned = std::make_unique<MeshPass>();
        located = owned.get();
        renderer.addPass(std::move(owned));
        located->setMesh(bare);
        located->setLocator(locator);
        located->setLocatorBands(bands);
        located->setColors(colors);
        located->setFields(fields);
        located->setEdgeStyle(colors->edgeWidth, colors->edgeColor);
        located->setSelection(selection);
    }
    const auto release = qScopeGuard([&] { renderer.release(); });

    const auto view = [&](const char *which) {
        const GlobeRenderer::FrameInput input = inputFor(camera);
        // The first frame at the view (the uploads, at the first view), the frames until the
        // terrain's tiles have landed, then 20 frames timed.
        const double first = target.frame(renderer, input);
        QVERIFY(first >= 0.0);
        QVERIFY2(located->stats().locator, "the locator did not draw");
        const bool uploaded = located->stats().uploadedLocator;
        for (int i = 0; i < 60 && renderer.stats().pending; ++i)
            QVERIFY(target.frame(renderer, input) >= 0.0);
        constexpr int kFrames = 20;
        std::vector<double> wall, gpu;
        QImage picture;
        for (int i = 0; i < kFrames; ++i) {
            const double ms = target.frame(renderer, input, i == kFrames - 1 ? &picture : nullptr);
            QVERIFY(ms >= 0.0);
            wall.push_back(ms);
            gpu.push_back(renderer.stats().gpuMs);
        }
        picture.save(dir + QStringLiteral("/scale-%1-%2.png").arg(label, QLatin1String(which)));
        const double max = *std::max_element(wall.begin(), wall.end());
        QJsonObject out;
        out.insert(QStringLiteral("firstFrameMs"), first);
        out.insert(QStringLiteral("uploadedLocator"), uploaded);
        out.insert(QStringLiteral("wallMedianMs"), median(wall));
        out.insert(QStringLiteral("wallMaxMs"), max);
        out.insert(QStringLiteral("gpuMedianMs"), median(gpu));
        out.insert(QStringLiteral("leaves"), located->stats().leaves);
        out.insert(QStringLiteral("draws"), located->stats().draws);
        out.insert(QStringLiteral("passOwnedMiB"), mib(located->stats().ownedBytes));
        out.insert(QStringLiteral("eyeAltitudeM"), camera.eyeAltitude());
        report.insert(QLatin1String(which), out);
        qInfo("%s: first %.1f ms, then %.1f ms (max %.1f, gpu %.1f), %d leaves, %d draws", which,
              first, median(wall), max, median(gpu), located->stats().leaves,
              located->stats().draws);
    };
    const auto save = [&] {
        QFile file(dir + QStringLiteral("/scale-%1.json").arg(label));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return false;
        file.write(QJsonDocument(report).toJson(QJsonDocument::Indented));
        return true;
    };
    camera.setMode(Mode::Plan);
    camera.lookAt(center, 0.7 * diagonal, 0.0, 0.0);
    view("groundOverview");
    if (QTest::currentTestFailed())
        return;
    // The first display: the GUI thread's builds, the worker's locator, the first frame.
    const double firstFrameMs = report.value(QStringLiteral("groundOverview"))
                                    .toObject()
                                    .value(QStringLiteral("firstFrameMs"))
                                    .toDouble();
    report.insert(QStringLiteral("firstDisplayMs"), guiMs + locatorMs + firstFrameMs);
    QVERIFY(save());
    camera.setMode(Mode::Perspective);
    camera.lookAt(corner, 60.0, 35.0, 70.0);
    view("groundStreet");
    if (QTest::currentTestFailed())
        return;
    QVERIFY(save());
    camera.lookAt(center, 0.25 * diagonal, 45.0, 60.0);
    view("groundOrbit");
    if (QTest::currentTestFailed())
        return;
    QVERIFY(save());
    // The orbit as navigation: 24 headings, every frame a camera move.
    std::vector<double> wall;
    for (int i = 0; i <= 24; ++i) {
        camera.lookAt(center, 0.25 * diagonal, 15.0 * i, 60.0);
        const double ms = target.frame(renderer, inputFor(camera));
        QVERIFY(ms >= 0.0);
        wall.push_back(ms);
    }
    report.insert(QStringLiteral("orbitLocatorMedianMs"), median(wall));
    report.insert(QStringLiteral("framesFootprintMiB"), mib(footprintBytes() - footprintStart));
    QVERIFY(save());
    // S3: the step as the app takes it on the ground in the fast regime (the async surface on,
    // the values on the GPU): the GUI thread pays the request, the publication, the values
    // snapshot and the fields (no arrays), then the frames that upload the values in slices
    // (kUploadBudgetBytes a frame) until the step is whole on screen. The gate: on screen
    // <= 250 ms, the GUI thread blocked <= 16 ms a frame.
    {
        camera.setMode(Mode::Plan);
        camera.lookAt(center, 0.7 * diagonal, 0.0, 0.0);
        const GlobeRenderer::FrameInput input = inputFor(camera);
        results->setAsyncSurface(true);
        clock.restart();
        const std::shared_ptr<const MeshColorsSnapshot> colorsOnGpu =
            buildMeshColors(*results, nullptr, bare.get(), true, false, true);
        const double colorsOnGpuMs = msSince(clock);
        QVERIFY(colorsOnGpu);
        located->setColors(colorsOnGpu);
        std::vector<double> request, published, valuesMs, fieldsMs, frameMax, onScreen, gui,
            uploaded, recordMax, gpuMax;
        std::vector<double> frames;
        for (int i = 0; i < 6; ++i) {
            const int want = (results->currentTimeIndex() + 1) % 2;
            QElapsedTimer all;
            all.start();
            results->setCurrentTimeIndex(want);
            const double requestMs = msSince(all);
            QVERIFY(QTest::qWaitFor(
                [&] {
                    return results->currentTimeIndex() == want && !results->surfaceBusy() &&
                           results->fastSurfaceValues() &&
                           results->fastSurfaceValues()->frame == want;
                },
                600000));
            const double publishedMs = msSince(all);
            const SWMM2DResultsLayer::SurfaceTiming timing = results->lastSurfaceTiming();
            QElapsedTimer part;
            part.start();
            const std::shared_ptr<const MeshValuesSnapshot> values = buildMeshValues(*results);
            const double v = msSince(part);
            QVERIFY2(values, "the fast surface published no values");
            part.restart();
            const std::shared_ptr<const MeshFieldsSnapshot> stepFields =
                buildMeshFields(*results, true);
            const double f = msSince(part);
            QVERIFY2(stepFields && !stepFields->layers.empty(), "no field layer from the values");
            located->setValues(values);
            located->setFields(stepFields);
            double worst = 0.0;
            double worstRecord = 0.0; // the GUI thread's own time: prepare, uploads, record
            double worstGpu = 0.0;
            double framesMs = 0.0;
            double recordMs = 0.0;
            qint64 bytes = 0;
            int count = 0;
            do {
                const double ms = target.frame(renderer, input);
                QVERIFY(ms >= 0.0);
                worst = std::max(worst, ms);
                worstRecord = std::max(worstRecord, renderer.stats().recordMs);
                worstGpu = std::max(worstGpu, renderer.stats().gpuMs);
                framesMs += ms;
                recordMs += renderer.stats().recordMs;
                bytes += located->stats().uploadedBytes;
                ++count;
            } while (located->stats().uploadsPending && count < 400);
            QVERIFY2(!located->stats().uploadsPending, "the step never became whole");
            const double onScreenMs = msSince(all);
            if (i == 0)
                continue; // the first fit after the switch bootstraps on the caller's thread
            request.push_back(requestMs);
            published.push_back(publishedMs);
            valuesMs.push_back(v);
            fieldsMs.push_back(f);
            frameMax.push_back(worst);
            recordMax.push_back(worstRecord);
            gpuMax.push_back(worstGpu);
            frames.push_back(count);
            onScreen.push_back(onScreenMs);
            uploaded.push_back(mib(bytes));
            gui.push_back(requestMs + timing.publishMs + v + f + recordMs);
        }
        QJsonObject out;
        out.insert(QStringLiteral("colorsOnGpuMs"), colorsOnGpuMs);
        out.insert(QStringLiteral("requestMedianMs"), median(request));
        out.insert(QStringLiteral("requestToPublishedMedianMs"), median(published));
        out.insert(QStringLiteral("valuesSnapshotMedianMs"), median(valuesMs));
        out.insert(QStringLiteral("fieldsMedianMs"), median(fieldsMs));
        out.insert(QStringLiteral("framesToWholeMedian"), median(frames));
        out.insert(QStringLiteral("frameMaxMedianMs"), median(frameMax));
        out.insert(QStringLiteral("frameMaxMs"),
                   *std::max_element(frameMax.begin(), frameMax.end()));
        out.insert(QStringLiteral("recordMaxMedianMs"), median(recordMax));
        out.insert(QStringLiteral("recordMaxMs"),
                   *std::max_element(recordMax.begin(), recordMax.end()));
        out.insert(QStringLiteral("gpuMaxMedianMs"), median(gpuMax));
        out.insert(QStringLiteral("onScreenMedianMs"), median(onScreen));
        out.insert(QStringLiteral("onScreenMaxMs"),
                   *std::max_element(onScreen.begin(), onScreen.end()));
        out.insert(QStringLiteral("guiThreadMedianMs"), median(gui));
        out.insert(QStringLiteral("uploadedMiBMedian"), median(uploaded));
        out.insert(QStringLiteral("fieldLayers"), int(located->stats().fieldLayers));
        report.insert(QStringLiteral("stepAsync"), out);
        QVERIFY(save());
        qInfo("S3 step: on screen %.0f ms (max %.0f; published at %.0f), GUI %.0f ms (values %.1f, "
              "fields %.1f, worst frame %.1f ms wall / %.1f ms GUI record / %.1f ms GPU over %.0f "
              "frames, %.1f MiB)",
              median(onScreen), *std::max_element(onScreen.begin(), onScreen.end()),
              median(published), median(gui), median(valuesMs), median(fieldsMs), median(frameMax),
              median(recordMax), median(gpuMax), median(frames), median(uploaded));
    }
    qInfo("first display %.1f ms (gui %.1f, locator %.1f, first frame %.1f), orbit %.1f ms",
          guiMs + locatorMs + firstFrameMs, guiMs, locatorMs, firstFrameMs, median(wall));
}

QTEST_MAIN(TestSceneMeshLocator)
#include "test_scene_mesh_locator.moc"
