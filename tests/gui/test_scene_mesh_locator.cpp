/**
 * @file      test_scene_mesh_locator.cpp
 * @brief     Scalability S2: the per-pixel cell locator (meshlocator.h, MeshPass::setLocator)
 *            against the M5 prism decal (MeshPass on the ground without one).
 * @details   locatorFindsThePickedCell: the locator's own search on the CPU names the cell
 *            SWMM2DResultsLayer::pickCellAt names at a million random points (a point on a shared
 *            edge may take either side). leafFramesHoldToACentimeter: over three kilometers of
 *            mesh on the globe every leaf's affine frame places its box's corners within a
 *            centimeter of the geo frame. aSharedCornerHasOnePlace: a vertex two leaves share,
 *            or one on the mesh's rim, has one place, the same float in each (the seams).
 *            theWallsShareTheBedsCorners: each leaf's rim walls are its triangles' rim edges, from
 *            those places, their feet one place per vertex at the base. The picture comparisons draw the mesh fixture on a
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
 *            theMortonOrderIsTheStableOne (Morton sort, 2026-12-19): the Morton order sorted across
 *            the pool is the stable sort's, ties by id, with one thread and with all.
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
#include <QThreadPool>

#include <rhi/qrhi.h>

#if defined(Q_OS_MACOS)
#include <mach/mach.h>
#endif

#include <algorithm>
#include <cstring>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <tuple>
#include <vector>

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

using namespace mesh_harness;

namespace
{

/*!
 * \brief S4c: \p side x \p side quads of \p step scene units about \p center (scene coordinates,
 *        y down), the cells \p keep admits, on a bed of sine bumps of \p amplitude m with
 *        \p wavelength scene units east (one and a half times it north): a bed the far grid
 *        cannot follow node for node.
 */
MeshTopology bumpyQuads(const QPointF &center, int side, double step, double amplitude,
                        double wavelength, const std::function<bool(int, int)> &keep)
{
    MeshTopology topology;
    const int n = side + 1;
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const double x = center.x() + (i - 0.5 * side) * step;
            const double y = center.y() + (j - 0.5 * side) * step;
            topology.scene.push_back(QPointF(x, y));
            topology.bed.push_back(10.0 + amplitude * std::sin(2.0 * M_PI * x / wavelength) *
                                              std::cos(2.0 * M_PI * y / (1.5 * wavelength)));
        }
    std::set<std::pair<int, int>> seen;
    const auto edge = [&](int a, int b) {
        if (seen.insert({std::min(a, b), std::max(a, b)}).second)
            topology.edges.push_back({a, b});
    };
    for (int j = 0; j < side; ++j)
        for (int i = 0; i < side; ++i) {
            if (!keep(i, j))
                continue;
            const int v00 = j * n + i;
            const int v10 = v00 + 1;
            const int v01 = v00 + n;
            const int v11 = v01 + 1;
            topology.cellTriangle0.push_back(int(topology.triangles.size()));
            topology.triangles.push_back({v00, v10, v11});
            topology.triangles.push_back({v00, v11, v01});
            topology.triangleCell.push_back(topology.cellCount);
            topology.triangleCell.push_back(topology.cellCount);
            topology.cells.push_back({v00, v10, v11, v01});
            edge(v00, v10);
            edge(v10, v11);
            edge(v11, v01);
            edge(v01, v00);
            ++topology.cellCount;
        }
    topology.cellTriangle0.push_back(int(topology.triangles.size()));
    topology.geomRevision = 1;
    topology.edgeIndex = meshEdgeIndex(topology.edges, topology.scene.size()); // S5a
    return topology;
}

/*!
 * \brief S4c: a far grid's height at leaf-local (\p x, \p y) from its kFarGrid x kFarGrid nodes
 *        in \p words (rows from the box's low corner), each grid quad split from its low corner
 *        to its high one, as the far shader draws it.
 */
double farGridAt(const quint32 *words, const MeshLocatorLeaf &leaf, double x, double y)
{
    constexpr int N = MeshLocatorSnapshot::kFarGrid;
    const auto node = [&](int i, int j) {
        float value = 0.0f;
        std::memcpy(&value, words + j * N + i, sizeof value);
        return double(value);
    };
    const double gx = std::clamp((x + leaf.halfX) / (2.0 * leaf.halfX) * (N - 1), 0.0, N - 1.0);
    const double gy = std::clamp((y + leaf.halfY) / (2.0 * leaf.halfY) * (N - 1), 0.0, N - 1.0);
    const int i = std::min(int(gx), N - 2);
    const int j = std::min(int(gy), N - 2);
    const double fx = gx - i;
    const double fy = gy - j;
    const double h00 = node(i, j);
    const double h11 = node(i + 1, j + 1);
    if (fx >= fy)
        return h00 + fx * (node(i + 1, j) - h00) + fy * (h11 - node(i + 1, j));
    return h00 + fy * (node(i, j + 1) - h00) + fx * (h11 - node(i, j + 1));
}

/*!
 * \brief G-D2 (2026-12-16): \p nx x \p ny quads of \p step scene units about \p center (scene
 *        coordinates, y down), every node moved by up to \p jitter of a square on each axis (a
 *        fixed seed): a mesh in general position, whose cells never line up with a leaf's bins.
 */
MeshTopology jitteredQuads(const QPointF &center, int nx, int ny, double step, double jitter)
{
    MeshTopology topology;
    QRandomGenerator random(20261216);
    const int columns = nx + 1;
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i <= nx; ++i) {
            const double x =
                center.x() + (i - 0.5 * nx + jitter * (2.0 * random.generateDouble() - 1.0)) * step;
            const double y =
                center.y() + (j - 0.5 * ny + jitter * (2.0 * random.generateDouble() - 1.0)) * step;
            topology.scene.push_back(QPointF(x, y));
            topology.bed.push_back(10.0);
        }
    std::set<std::pair<int, int>> seen;
    const auto edge = [&](int a, int b) {
        if (seen.insert({std::min(a, b), std::max(a, b)}).second)
            topology.edges.push_back({a, b});
    };
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const int v00 = j * columns + i;
            const int v10 = v00 + 1;
            const int v01 = v00 + columns;
            const int v11 = v01 + 1;
            topology.cellTriangle0.push_back(int(topology.triangles.size()));
            topology.triangles.push_back({v00, v10, v11});
            topology.triangles.push_back({v00, v11, v01});
            topology.triangleCell.push_back(topology.cellCount);
            topology.triangleCell.push_back(topology.cellCount);
            topology.cells.push_back({v00, v10, v11, v01});
            edge(v00, v10);
            edge(v10, v11);
            edge(v11, v01);
            edge(v01, v00);
            ++topology.cellCount;
        }
    topology.cellTriangle0.push_back(int(topology.triangles.size()));
    topology.geomRevision = 1;
    topology.edgeIndex = meshEdgeIndex(topology.edges, topology.scene.size());
    return topology;
}

/*!
 * \brief G-D2: the work of the ground shader's search at scene point (\p x, \p y), walked on the
 *        snapshot's own tables as mesh_locate.frag walks them: every leaf whose box holds the
 *        point (\p boxes counts them) tests its bin's candidates in order until one contains the
 *        point, all of them when none does. Returns the point-in-triangle tests.
 */
int searchTests(const MeshLocatorSnapshot &locator, double x, double y, int &boxes)
{
    const double px = x - locator.originX;
    const double py = y - locator.originY;
    const int G = MeshLocatorSnapshot::kGrid;
    int tests = 0;
    boxes = 0;
    for (const MeshLocatorLeaf &leaf : locator.leaves) {
        const double lx = px - leaf.centerX;
        const double ly = py - leaf.centerY;
        if (std::abs(lx) > leaf.halfX + 1.0e-3 || std::abs(ly) > leaf.halfY + 1.0e-3)
            continue;
        ++boxes;
        const int bx = std::clamp(int((lx + leaf.halfX) / (2.0 * leaf.halfX) * G), 0, G - 1);
        const int by = std::clamp(int((ly + leaf.halfY) / (2.0 * leaf.halfY) * G), 0, G - 1);
        const std::size_t bin = std::size_t(leaf.firstBin) + std::size_t(by * G + bx);
        const quint32 offset = locator.bins[bin * 2];
        const quint32 count = locator.bins[bin * 2 + 1];
        const float *entries = locator.leafVertexXY.data() + 2 * std::size_t(leaf.firstVertex);
        for (quint32 c = 0; c < count; ++c) {
            ++tests;
            const quint32 *w =
                locator.triangleWords.data() +
                std::size_t(MeshLocatorSnapshot::kWordsPerTriangle) *
                    (std::size_t(leaf.firstTriangle) + locator.candidates[offset + c]);
            const float *a = entries + 2 * std::size_t(w[0] & 0xffffu);
            const float *b = entries + 2 * std::size_t(w[0] >> 16);
            const float *d = entries + 2 * std::size_t(w[1] & 0xffffu);
            const double ex = double(b[0]) - a[0], ey = double(b[1]) - a[1];
            const double fx = double(d[0]) - a[0], fy = double(d[1]) - a[1];
            const double qx = px - a[0], qy = py - a[1];
            const double det = ex * fy - ey * fx;
            if (std::abs(det) < 1e-300)
                continue;
            const double l1 = (qx * fy - qy * fx) / det;
            const double l2 = (ex * qy - ey * qx) / det;
            if (l1 >= -1.0e-5 && l2 >= -1.0e-5 && 1.0 - l1 - l2 >= -1.0e-5)
                break;
        }
    }
    return tests;
}

/*! \brief The bed under scene point (\p x, \p y) by the locator's search, NaN off the mesh;
 *         \p triangle the display triangle found. */
double bedAt(const MeshLocatorSnapshot &locator, const MeshTopology &topology, double x, double y,
             quint32 &triangle)
{
    if (locateMeshCell(locator, x, y, &triangle) < 0)
        return std::numeric_limits<double>::quiet_NaN();
    const std::array<int, 3> &t = topology.triangles[triangle];
    const QPointF a = topology.scene[t[0]];
    const QPointF b = topology.scene[t[1]];
    const QPointF c = topology.scene[t[2]];
    const double d = (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x());
    const double l1 = ((x - a.x()) * (c.y() - a.y()) - (y - a.y()) * (c.x() - a.x())) / d;
    const double l2 = ((b.x() - a.x()) * (y - a.y()) - (b.y() - a.y()) * (x - a.x())) / d;
    return (1.0 - l1 - l2) * topology.bed[std::size_t(t[0])] +
           l1 * topology.bed[std::size_t(t[1])] + l2 * topology.bed[std::size_t(t[2])];
}

} // namespace

class TestSceneMeshLocator : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void locatorFindsThePickedCell_data();
    void locatorFindsThePickedCell();
    void leafFramesHoldToACentimeter();
    void locatorTablesIgnoreTheTerrain();
    void theTablesTakeUnder90BytesAQuadCell();
    // 4K ground fps G-D2b (2026-12-17): compact leaves, likeliest candidates first
    void aGroundPointLiesInFewLeafBoxes();
    void theSearchTestsFewCandidates();
    void aLeafsTablesAreItsOwn();
    void aSharedCornerHasOnePlace_data();
    void aSharedCornerHasOnePlace();
    // Rim walls (G-D2b R, 2026-12-16): the bed's edge and its skirt share their corners
    void theWallsShareTheBedsCorners();
    void aLeafsGridLiesUnderItsBed();
    void aFarGridTakesItsNeighborsFromTheirBins();
    void theAreaOrderClipsOnlyTheSidesThatCut();
    // Scalability S5c (2026-12-12): the far grids built across the pool
    void theTablesDoNotDependOnTheThreads_data();
    void theTablesDoNotDependOnTheThreads();
    void theMortonOrderIsTheStableOne_data();
    void theMortonOrderIsTheStableOne();
    void aLeafLeavingTheMeshIsNeverFar();
    void aLeafsDepthToleranceCoversItsNeighbors();
    void bandsCoverTheGroundUnderEachLeaf();
    void bandsUploadWithoutTheTables();
    void thePassMemoryAddsUpByPart();
    void theGroundDrawsWithTheGroundShader();
    void locatorMatchesTheDecal_data();
    void locatorMatchesTheDecal();
    void locatorStrokesMatchTheDecal();
    void slopeStrokesDrawAsTheirArrays();
    void locatorFieldsMatchTheDecal_data();
    void locatorFieldsMatchTheDecal();
    void locatorSelectedEdgesMatchTheDecal();
    void locatorRingAndCoupledCellsMatchTheDecal();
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

void TestSceneMeshLocator::theTablesTakeUnder90BytesAQuadCell()
{
    // Slice D (owner 2026-12-12, option (a)): the tables are each leaf's own, contiguous and
    // 16-bit where they index into the leaf, so 10M quads fit the 1.2 GB graphics budget
    // beside the colors and strokes: at most 76 bytes a quad cell (760 MB at 10M). S4
    // (2026-12-12): plus the entries' bed heights (4 bytes an entry, about 4.7 a quad cell): at
    // most 81 (810 MB; with the colors, strokes and values about 1.16 GB). S4c: plus each
    // leaf's far grid (81 words a leaf of 512 quads: about 0.6 bytes a quad cell). Seams (owner
    // 2026-12-12): plus each leaf's seam points, 16 bytes a seam entry (about 175 a leaf of 512
    // quads, the Morton runs' ragged edges: 5.5 bytes a quad cell): at most 87. Rim walls (G-D2b
    // R, 2026-12-17): plus 40 bytes a rim edge and a 16-byte seam point for each rim vertex that
    // was none; they follow the rim's length, not the cells (0.8 bytes a quad cell here, about
    // 0.06 at 10M): at most 88. Compact leaves (G-D2b, 2026-12-17; owner: memory reasonable
    // on a standard workstation): their bins hold more candidates (+3.6 bytes a quad cell
    // here) and their straight edges need fewer seam points and shared entries (-1.9):
    // 87.2 -> 88.8 bytes, at most 90.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    const MeshTopology topology = gridTopology(QPointF(500000.0, -6100000.0), 300, 2.0);
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, nullptr);
    QVERIFY(locator);
    const double perCell = double(locator->gpuBytes()) / double(topology.cellCount);
    qInfo("%d quad cells in %zu leaves: %.2f MiB of tables, %.1f bytes a cell", topology.cellCount,
          locator->leaves.size(), double(locator->gpuBytes()) / (1024.0 * 1024.0), perCell);
    QVERIFY2(perCell <= 90.0,
             qPrintable(QStringLiteral("%1 bytes a quad cell, over 90").arg(perCell, 0, 'f', 1)));
}

void TestSceneMeshLocator::aGroundPointLiesInFewLeafBoxes()
{
    // G-D2 (2026-12-16): at 4K on a terrain the per-pixel search was 70 % of the frame (G-D1),
    // and every leaf box holding a ground pixel searches there. Leaves were runs of the Morton
    // curve, which jump across the mesh: their boxes overlapped (a point lay in about 2.7 of
    // them) and were mostly empty, so their bins were coarse. Compact leaves (median splits
    // along the longer side) put a point in about one box, and keep a strip's leaves from
    // being slivers.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    const QPointF center(500000.0, -6100000.0);
    {
        const std::shared_ptr<const MeshLocatorSnapshot> locator =
            buildMeshLocator(jitteredQuads(center, 300, 300, 2.0, 0.3), frame, nullptr);
        QVERIFY(locator);
        QRandomGenerator random(7);
        double boxes = 0.0;
        int points = 0;
        for (int k = 0; k < 20000; ++k) {
            const double x = center.x() + (580.0 * random.generateDouble() - 290.0);
            const double y = center.y() + (580.0 * random.generateDouble() - 290.0);
            if (locateMeshCell(*locator, x, y) < 0)
                continue;
            int holding = 0;
            searchTests(*locator, x, y, holding);
            boxes += holding;
            ++points;
        }
        QVERIFY(points > 19000);
        const double mean = boxes / points;
        qInfo("jittered quads: %zu leaves, a ground point in %.2f leaf boxes on average",
              locator->leaves.size(), mean);
        QVERIFY2(mean <= 1.3, qPrintable(QStringLiteral("a ground point lies in %1 leaf boxes on "
                                                        "average, over 1.3")
                                             .arg(mean, 0, 'f', 2)));
    }
    {
        const std::shared_ptr<const MeshLocatorSnapshot> locator =
            buildMeshLocator(jitteredQuads(center, 1600, 20, 2.0, 0.3), frame, nullptr);
        QVERIFY(locator);
        double worst = 0.0;
        for (const MeshLocatorLeaf &leaf : locator->leaves)
            if (leaf.triangleCount >= 64)
                worst = std::max(worst, std::max(leaf.halfX, leaf.halfY) /
                                            std::min(leaf.halfX, leaf.halfY));
        qInfo("strip: %zu leaves, the longest %.1f times its width", locator->leaves.size(), worst);
        QVERIFY2(worst <= 3.0, qPrintable(QStringLiteral("a strip's leaf is %1 times as long as "
                                                         "it is wide, over 3")
                                              .arg(worst, 0, 'f', 1)));
    }
}

void TestSceneMeshLocator::theSearchTestsFewCandidates()
{
    // G-D2: the search's work itself, on the snapshot's own tables (searchTests walks them as
    // the shader does): a ground point on jittered quads ran about 13 point-in-triangle tests
    // (CPU model, ground_diag1/model_search.py; 13.39 measured here); compact leaves whose bins
    // list the triangle covering most of the bin first run about 4.2.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    const QPointF center(500000.0, -6100000.0);
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(jitteredQuads(center, 300, 300, 2.0, 0.3), frame, nullptr);
    QVERIFY(locator);
    QRandomGenerator random(11);
    double tests = 0.0;
    int points = 0;
    for (int k = 0; k < 20000; ++k) {
        const double x = center.x() + (580.0 * random.generateDouble() - 290.0);
        const double y = center.y() + (580.0 * random.generateDouble() - 290.0);
        if (locateMeshCell(*locator, x, y) < 0)
            continue;
        int boxes = 0;
        tests += searchTests(*locator, x, y, boxes);
        ++points;
    }
    QVERIFY(points > 19000);
    const double mean = tests / points;
    qInfo("jittered quads: %.2f point-in-triangle tests a ground point", mean);
    QVERIFY2(mean <= 4.5, qPrintable(QStringLiteral("%1 point-in-triangle tests a ground point, "
                                                    "over 4.5")
                                         .arg(mean, 0, 'f', 2)));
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
        // S3's vertex ids and S4's bed heights: one word each per entry; rim walls: two words a
        // wall after them; S4c's far grids, one after another in leaf order, kFarGrid x kFarGrid
        // words each.
        std::size_t wallWords = 0;
        for (const MeshLocatorLeaf &leaf : locator->leaves)
            wallWords += 2 * std::size_t(leaf.wallCount);
        constexpr std::size_t kGridWords =
            std::size_t(MeshLocatorSnapshot::kFarGrid) * MeshLocatorSnapshot::kFarGrid;
        QCOMPARE(locator->leafTables.size(), records + edgeEntries + 2 * vertexEntries + wallWords +
                                                 kGridWords * locator->leaves.size());
        for (std::size_t l = 0; l < locator->leaves.size(); ++l)
            QCOMPARE(std::size_t(locator->leaves[l].firstGrid),
                     records + edgeEntries + 2 * vertexEntries + wallWords + kGridWords * l);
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

void TestSceneMeshLocator::aSharedCornerHasOnePlace_data()
{
    QTest::addColumn<int>("epsg");
    QTest::addColumn<QPointF>("center"); // scene coordinates (y down)
    QTest::newRow("UTM 32 N") << 32632 << QPointF(500000.0, -6100000.0);
    QTest::newRow("Web Mercator") << 3857 << QPointF(1000000.0, -7404000.0); // 55 N
}

void TestSceneMeshLocator::aSharedCornerHasOnePlace()
{
    // Seams (owner 2026-12-12): each leaf's frame, a linearization about its center, put its own
    // copy of a seam vertex up to millimeters from its neighbor's, and the bed's depth cracked
    // along the seam (a ray through the sliver showed what lies under the bed). Three kilometers
    // of 30 m quads on bumps in UTM 32 N, and in Web Mercator at 55 N (its scale changes by
    // 1e-5 across a leaf there): a leaf's first seamCount entries are exactly its
    // vertices another leaf uses too; such a vertex's seam point is the same float in every
    // leaf; it lies within a centimeter of the geo frame's place for it; each leaf's seamSlack
    // covers how far its frame, as the GPU takes it (the anchor a float about the locator's),
    // puts any seam point from its own entry, and stays under a centimeter; every triangle is a
    // candidate of the bins at its box's corners grown by the slack (mesh_locate.frag's bin rule).
    // S5c (2026-12-12): the place is its first leaf's (the first using the vertex), by that
    // leaf's frame, whichever leaf is built first.
    // Rim walls (G-D2b R, 2026-12-16): a vertex on the mesh's rim (an end of a mesh edge one
    // located triangle has) has its one place too, its leaves' walls drawn from it.
    QFETCH(int, epsg);
    QFETCH(QPointF, center);
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), epsg);
    GeoFrame frame(&srs);
    QVERIFY(frame.isGlobe());
    const MeshTopology topology =
        bumpyQuads(center, 100, 30.0, 5.0, 400.0, [](int, int) { return true; });
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, nullptr);
    QVERIFY(locator);
    const std::vector<MeshLocatorLeaf> &leaves = locator->leaves;
    QVERIFY2(leaves.size() >= 100,
             qPrintable(QStringLiteral("%1 leaves over 3 km").arg(leaves.size())));
    // The leaves using each vertex, by their records.
    std::vector<std::set<std::size_t>> users(topology.scene.size());
    for (std::size_t l = 0; l < leaves.size(); ++l)
        for (quint32 j = leaves[l].firstTriangle;
             j < leaves[l].firstTriangle + leaves[l].triangleCount; ++j)
            for (int v : topology.triangles[locator->topologyTriangle(j)])
                users[std::size_t(v)].insert(l);
    const std::size_t shared = std::size_t(std::count_if(
        users.cbegin(), users.cend(), [](const std::set<std::size_t> &u) { return u.size() > 1; }));
    // Rim walls: the vertices on the rim, by the located triangles' mesh edges one alone has.
    std::map<std::pair<int, int>, int> uses;
    for (std::size_t j = 0; j < locator->records(); ++j) {
        const std::array<int, 3> &t = topology.triangles[locator->topologyTriangle(j)];
        for (int k = 0; k < 3; ++k) {
            const int a = t[std::size_t((k + 1) % 3)];
            const int b = t[std::size_t((k + 2) % 3)];
            if (topology.edgeIndex.find(a, b) != kNoMeshEdge)
                ++uses[{std::min(a, b), std::max(a, b)}];
        }
    }
    std::vector<char> onRim(topology.scene.size(), 0);
    for (const auto &[edge, count] : uses)
        if (count == 1)
            onRim[std::size_t(edge.first)] = onRim[std::size_t(edge.second)] = 1;
    std::size_t onePlace = 0;
    for (std::size_t v = 0; v < users.size(); ++v)
        onePlace += (users[v].size() > 1 || (onRim[v] && !users[v].empty())) ? 1 : 0;
    std::map<quint32, std::array<float, 3>> placeOf; // each one-place vertex's seam point
    const int G = MeshLocatorSnapshot::kGrid;
    double worstTruth = 0.0;
    double worstSlack = 0.0;
    // A leaf's place for vertex v, its entry's x and y as the tables carry them, cast to float
    // as the build does; the same as another's to a float's last bit or so.
    const auto placeBy = [&](const MeshLocatorLeaf &by, quint32 v, float x, float y) {
        const double lx = double(x) - by.centerX;
        const double ly = double(y) - by.centerY;
        const double lh = topology.bed[v] - by.midHeight;
        const std::array<double, 9> &m = by.toWorld;
        const Vec3d place =
            (by.anchor - locator->anchor) + Vec3d{m[0] * lx + m[3] * ly + m[6] * lh,
                                                  m[1] * lx + m[4] * ly + m[7] * lh,
                                                  m[2] * lx + m[5] * ly + m[8] * lh};
        return std::array<float, 3>{float(place.x), float(place.y), float(place.z)};
    };
    const auto near = [](const std::array<float, 3> &a, const float *b) {
        for (int c = 0; c < 3; ++c)
            if (std::abs(a[std::size_t(c)] - b[c]) >
                2.0f * std::numeric_limits<float>::epsilon() * std::abs(b[c]))
                return false;
        return true;
    };
    int otherwise = 0; // seams another user leaf would have put elsewhere
    for (std::size_t l = 0; l < leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = leaves[l];
        const QString where = QStringLiteral("leaf %1").arg(l);
        for (quint32 k = 0; k < leaf.vertexCount; ++k) {
            const quint32 v = locator->leafTables[std::size_t(leaf.firstVertexId) + k];
            const bool isShared = users[v].size() > 1 || onRim[v];
            QVERIFY2(
                isShared == (k < leaf.seamCount),
                qPrintable(where + QStringLiteral(": entry %1 (vertex %2, %3 leaves%4) of %5 "
                                                  "seam entries")
                                       .arg(k)
                                       .arg(v)
                                       .arg(users[v].size())
                                       .arg(onRim[v] ? QStringLiteral(", on the rim") : QString())
                                       .arg(leaf.seamCount)));
        }
        QVERIFY2(std::size_t(leaf.firstSeam + leaf.seamCount) * 4 <= locator->seamPoints.size(),
                 qPrintable(where));
        // The leaf's anchor as the GPU has it (meshpass: a float about the locator's).
        const Vec3d rel = leaf.anchor - locator->anchor;
        const Vec3d anchorF{double(float(rel.x)), double(float(rel.y)), double(float(rel.z))};
        const std::array<double, 9> &r = leaf.fromWorld;
        double deviation = 0.0;
        for (quint32 k = 0; k < leaf.seamCount; ++k) {
            const quint32 v = locator->leafTables[std::size_t(leaf.firstVertexId) + k];
            const float *s = locator->seamPoints.data() + 4 * (std::size_t(leaf.firstSeam) + k);
            const auto [it, fresh] = placeOf.try_emplace(v, std::array<float, 3>{s[0], s[1], s[2]});
            QVERIFY2(fresh || std::memcmp(it->second.data(), s, 3 * sizeof(float)) == 0,
                     qPrintable(where + QStringLiteral(": vertex %1 has another place").arg(v)));
            if (fresh) {
                const std::size_t own = 2 * (std::size_t(leaf.firstVertex) + k);
                const float x = locator->leafVertexXY[own];
                const float y = locator->leafVertexXY[own + 1];
                const std::size_t first = *users[v].cbegin();
                QVERIFY2(near(placeBy(leaves[first], v, x, y), s),
                         qPrintable(where + QStringLiteral(": vertex %1 is not where its first "
                                                           "leaf %2 puts it")
                                                .arg(v)
                                                .arg(first)));
                otherwise += near(placeBy(leaves[*users[v].crbegin()], v, x, y), s) ? 0 : 1;
            }
            Vec3d exact;
            QVERIFY(frame.canvasToWorld(topology.scene[int(v)].x(), -topology.scene[int(v)].y(),
                                        topology.bed[v], exact));
            const Vec3d point{double(s[0]), double(s[1]), double(s[2])};
            worstTruth = std::max(worstTruth, (locator->anchor + point - exact).length());
            const Vec3d d = point - anchorF;
            const double lx = r[0] * d.x + r[1] * d.y + r[2] * d.z;
            const double ly = r[3] * d.x + r[4] * d.y + r[5] * d.z;
            const std::size_t entry = 2 * (std::size_t(leaf.firstVertex) + k);
            deviation = std::max(
                {deviation, std::abs(lx - (double(locator->leafVertexXY[entry]) - leaf.centerX)),
                 std::abs(ly - (double(locator->leafVertexXY[entry + 1]) - leaf.centerY))});
        }
        QVERIFY2(leaf.seamSlack >= deviation,
                 qPrintable(where + QStringLiteral(": slack %1 m, a seam point %2 m off")
                                        .arg(leaf.seamSlack)
                                        .arg(deviation)));
        worstSlack = std::max(worstSlack, leaf.seamSlack);
        // The bins at each record's box corners, grown by the slack, list it.
        for (quint32 j = 0; j < leaf.triangleCount; ++j) {
            const quint32 *w = locator->triangleWords.data() +
                               std::size_t(MeshLocatorSnapshot::kWordsPerTriangle) *
                                   std::size_t(leaf.firstTriangle + j);
            double minX = std::numeric_limits<double>::infinity();
            double minY = minX;
            double maxX = -minX;
            double maxY = -minX;
            for (quint32 local : {w[0] & 0xffffu, w[0] >> 16, w[1] & 0xffffu}) {
                const std::size_t entry = 2 * (std::size_t(leaf.firstVertex) + local);
                minX = std::min(minX, double(locator->leafVertexXY[entry]) - leaf.centerX);
                maxX = std::max(maxX, double(locator->leafVertexXY[entry]) - leaf.centerX);
                minY = std::min(minY, double(locator->leafVertexXY[entry + 1]) - leaf.centerY);
                maxY = std::max(maxY, double(locator->leafVertexXY[entry + 1]) - leaf.centerY);
            }
            const auto binOf = [&](double x, double half) {
                return std::clamp(int((x + half) / (2.0 * half) * G), 0, G - 1);
            };
            for (int c = 0; c < 4; ++c) {
                const int gx =
                    binOf((c & 1) ? maxX + leaf.seamSlack : minX - leaf.seamSlack, leaf.halfX);
                const int gy =
                    binOf((c & 2) ? maxY + leaf.seamSlack : minY - leaf.seamSlack, leaf.halfY);
                const std::size_t bin = std::size_t(leaf.firstBin) + std::size_t(gy * G + gx);
                const quint32 offset = locator->bins[2 * bin];
                const quint32 count = locator->bins[2 * bin + 1];
                const auto first = locator->candidates.cbegin() + offset;
                QVERIFY2(std::find(first, first + count, quint16(j)) != first + count,
                         qPrintable(where + QStringLiteral(": record %1 is no candidate of bin "
                                                           "(%2, %3)")
                                                .arg(j)
                                                .arg(gx)
                                                .arg(gy)));
            }
        }
    }
    qInfo("%zu leaves, %zu shared vertices, %zu with one place (the rim's too): worst %.4f m "
          "from the geo frame, slack up to %.4f m",
          leaves.size(), shared, onePlace, worstTruth, worstSlack);
    QCOMPARE(placeOf.size(), onePlace);
    QVERIFY2(otherwise > 0, "every seam's last leaf puts it where its first does: the owner "
                            "is not tested");
    QVERIFY2(worstTruth < 0.01,
             qPrintable(QStringLiteral("a seam point %1 m off").arg(worstTruth)));
    QVERIFY2(worstSlack < 0.01, qPrintable(QStringLiteral("a slack of %1 m").arg(worstSlack)));
}

void TestSceneMeshLocator::theWallsShareTheBedsCorners()
{
    // Rim walls (G-D2b R, 2026-12-16): at its bed the mesh's edge cracked from its skirt up close
    // (the G-D2b design: the bed drew its rim corners by each leaf's flat frame, millimeters off
    // the skirt's exact top). Each leaf now has a wall for every rim edge of its triangles (a
    // mesh edge one located triangle has; a quad's diagonal is none): the edge's two entries, both
    // seam entries (a rim vertex has its one place, the bed's corner there), in the triangle's
    // order, and its cell; its feet, the vertex at the base height (the old skirt's: 0 without a
    // relief), one place per vertex. 100 x 100 quads of 30 m on bumps in UTM 32 N with a 10 x 10
    // hole (an inner rim): 400 + 40 walls.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    const MeshTopology topology =
        bumpyQuads(QPointF(500000.0, -6100000.0), 100, 30.0, 5.0, 400.0,
                   [](int i, int j) { return !(i >= 40 && i < 50 && j >= 40 && j < 50); });
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, nullptr);
    QVERIFY(locator);
    QVERIFY2(locator->leaves.size() >= 20,
             qPrintable(QStringLiteral("%1 leaves").arg(locator->leaves.size())));
    // The rim edges by the located triangles' mesh edges.
    std::map<std::pair<int, int>, int> uses;
    for (std::size_t j = 0; j < locator->records(); ++j) {
        const std::array<int, 3> &t = topology.triangles[locator->topologyTriangle(j)];
        for (int k = 0; k < 3; ++k) {
            const int a = t[std::size_t((k + 1) % 3)];
            const int b = t[std::size_t((k + 2) % 3)];
            if (topology.edgeIndex.find(a, b) != kNoMeshEdge)
                ++uses[{std::min(a, b), std::max(a, b)}];
        }
    }
    std::size_t walls = 0;
    std::map<int, std::array<float, 3>> footOf; // each rim vertex's foot
    double worstFoot = 0.0;
    for (std::size_t l = 0; l < locator->leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = locator->leaves[l];
        const QString where = QStringLiteral("leaf %1").arg(l);
        // Its walls as its triangles give them: (first vertex, second vertex, cell).
        std::vector<std::array<int, 3>> want;
        for (quint32 j = leaf.firstTriangle; j < leaf.firstTriangle + leaf.triangleCount; ++j) {
            const quint32 t = locator->topologyTriangle(j);
            const std::array<int, 3> &tri = topology.triangles[t];
            for (int k = 0; k < 3; ++k) {
                const int a = tri[std::size_t((k + 1) % 3)];
                const int b = tri[std::size_t((k + 2) % 3)];
                if (topology.edgeIndex.find(a, b) != kNoMeshEdge &&
                    uses[{std::min(a, b), std::max(a, b)}] == 1)
                    want.push_back({a, b, topology.triangleCell[t]});
            }
        }
        std::vector<std::array<int, 3>> have;
        for (quint32 w = 0; w < leaf.wallCount; ++w) {
            const quint32 ends = locator->leafTables[std::size_t(leaf.firstWall) + 2 * w];
            const quint32 cell = locator->leafTables[std::size_t(leaf.firstWall) + 2 * w + 1];
            const quint32 a = ends & 0xffffu;
            const quint32 b = ends >> 16;
            QVERIFY2(a < leaf.seamCount && b < leaf.seamCount,
                     qPrintable(where + QStringLiteral(": wall %1's ends %2, %3 are no seam "
                                                       "entries (%4)")
                                            .arg(w)
                                            .arg(a)
                                            .arg(b)
                                            .arg(leaf.seamCount)));
            const int va = int(locator->leafTables[std::size_t(leaf.firstVertexId) + a]);
            const int vb = int(locator->leafTables[std::size_t(leaf.firstVertexId) + b]);
            have.push_back({va, vb, int(cell)});
            for (int e = 0; e < 2; ++e) {
                const std::size_t at = 4 * (2 * (std::size_t(leaf.firstWallIndex) + w) + e);
                QVERIFY2(at + 4 <= locator->wallFeet.size(), qPrintable(where));
                const float *f = locator->wallFeet.data() + at;
                const int v = e == 0 ? va : vb;
                const auto [it, fresh] =
                    footOf.try_emplace(v, std::array<float, 3>{f[0], f[1], f[2]});
                QVERIFY2(fresh || std::memcmp(it->second.data(), f, 3 * sizeof(float)) == 0,
                         qPrintable(where + QStringLiteral(": vertex %1 has another foot").arg(v)));
                Vec3d exact;
                QVERIFY(
                    frame.canvasToWorld(topology.scene[v].x(), -topology.scene[v].y(), 0.0, exact));
                worstFoot =
                    std::max(worstFoot, (locator->anchor +
                                         Vec3d{double(f[0]), double(f[1]), double(f[2])} - exact)
                                            .length());
            }
        }
        std::sort(want.begin(), want.end());
        std::sort(have.begin(), have.end());
        QVERIFY2(have == want,
                 qPrintable(where + QStringLiteral(": %1 walls, its triangles have %2 rim edges")
                                        .arg(have.size())
                                        .arg(want.size())));
        walls += have.size();
    }
    qInfo("%zu leaves, %zu walls, %zu feet: a foot at most %.4f m from the geo frame's",
          locator->leaves.size(), walls, footOf.size(), worstFoot);
    QCOMPARE(walls, std::size_t(440));
    QVERIFY2(worstFoot < 0.01, qPrintable(QStringLiteral("a foot %1 m off").arg(worstFoot)));
}

void TestSceneMeshLocator::aLeafsGridLiesUnderItsBed()
{
    // S4c: a leaf whose cells are under a pixel draws a 9 x 9 grid of its bed instead of its
    // triangles. The grid lies under the true bed everywhere in its box (so it never hides a
    // neighbor's true triangles, whose depth then wins) and within the leaf's tolerance of the
    // bed anywhere in its box, over its neighbors' cells too (a ray slipping under a neighbor's
    // edge meets the grid there); the box's band reaches down to it. On 2 m quads with bumps
    // every 37 m the grid's nodes, 4 to 14 m apart, cannot follow the bed, so the bound is
    // tested where it matters.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    const MeshTopology topology = bumpyQuads(QPointF(500000.0, -6100000.0), 320, 2.0, 3.0, 37.0,
                                             [](int, int) { return true; });
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, nullptr);
    QVERIFY(locator);
    constexpr int N = MeshLocatorSnapshot::kFarGrid;
    // Each topology triangle's leaf, from the records.
    std::vector<int> leafOf(topology.triangles.size(), -1);
    for (std::size_t l = 0; l < locator->leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = locator->leaves[l];
        for (quint32 r = leaf.firstTriangle; r < leaf.firstTriangle + leaf.triangleCount; ++r)
            leafOf[locator->topologyTriangle(r)] = int(l);
    }
    constexpr double kSlack = 1.0e-3; // the tables' floats, a millimeter
    int eligible = 0;
    int samples = 0;
    double widest = 0.0;  // the largest gap under the bed met in a leaf's box
    double largest = 0.0; // the largest tolerance
    int wider = 0; // leaves whose grid lies further under a neighbor's cell than under their own
    for (std::size_t l = 0; l < locator->leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = locator->leaves[l];
        QVERIFY2(std::size_t(leaf.firstGrid) + N * N <= locator->leafTables.size(),
                 qPrintable(QStringLiteral("leaf %1's grid lies past the tables").arg(l)));
        QVERIFY2(leaf.longestEdge > 0.0,
                 qPrintable(QStringLiteral("leaf %1 has no longest edge").arg(l)));
        if (leaf.gridTolerance < 0.0)
            continue;
        ++eligible;
        largest = std::max(largest, leaf.gridTolerance);
        const quint32 *words = locator->leafTables.data() + leaf.firstGrid;
        double ownGap = 0.0;
        double otherGap = 0.0;
        for (int k = 0; k < N * N; ++k) {
            float node = 0.0f;
            std::memcpy(&node, words + k, sizeof node);
            QVERIFY2(double(node) >= leaf.minHeight - kSlack,
                     qPrintable(QStringLiteral("leaf %1's node %2 at %3 lies under its band, %4")
                                    .arg(l)
                                    .arg(k)
                                    .arg(node)
                                    .arg(leaf.minHeight)));
        }
        for (int b = 0; b <= 40; ++b)
            for (int a = 0; a <= 40; ++a) {
                const double x = -leaf.halfX + 2.0 * leaf.halfX * a / 40.0;
                const double y = -leaf.halfY + 2.0 * leaf.halfY * b / 40.0;
                quint32 triangle = 0;
                const double bed = bedAt(*locator, topology, locator->originX + leaf.centerX + x,
                                         locator->originY + leaf.centerY + y, triangle);
                if (!std::isfinite(bed))
                    continue;
                ++samples;
                const double grid = farGridAt(words, leaf, x, y);
                const double under = bed - leaf.midHeight - grid; // the gap under the bed
                QVERIFY2(under >= -kSlack,
                         qPrintable(QStringLiteral("leaf %1's grid stands %2 m over the bed at "
                                                   "(%3, %4)")
                                        .arg(l)
                                        .arg(-under)
                                        .arg(x)
                                        .arg(y)));
                widest = std::max(widest, under);
                double &gap = leafOf[triangle] == int(l) ? ownGap : otherGap;
                gap = std::max(gap, under);
                QVERIFY2(under <= leaf.gridTolerance + kSlack,
                         qPrintable(QStringLiteral("leaf %1's grid lies %2 m under the bed at "
                                                   "(%3, %4) (leaf %5's cell), past its "
                                                   "tolerance %6")
                                        .arg(l)
                                        .arg(under)
                                        .arg(x)
                                        .arg(y)
                                        .arg(leafOf[triangle])
                                        .arg(leaf.gridTolerance)));
            }
        if (otherGap > ownGap + kSlack)
            ++wider;
    }
    qInfo("%zu leaves, %d with a far grid; %d samples; the widest gap %.3f m, the largest "
          "tolerance %.3f m",
          locator->leaves.size(), eligible, samples, widest, largest);
    QVERIFY2(eligible * 2 >= int(locator->leaves.size()),
             qPrintable(QStringLiteral("only %1 of %2 leaves have a far grid")
                            .arg(eligible)
                            .arg(locator->leaves.size())));
    QVERIFY2(widest > 0.05, "the grid follows the bed: the bumps do not test the bound");
    QVERIFY2(wider > 0, "no grid lies further under a neighbor's cell than under its own: the "
                        "whole box tests nothing the own cells do not");
}

void TestSceneMeshLocator::aFarGridTakesItsNeighborsFromTheirBins()
{
    // Step B (2026-12-20): a leaf's far grid is bounded by clipping to its box the edges of its
    // own triangles and of its neighbors' triangles that meet the box. Every neighbor's triangle
    // was box-tested, and each edge clipped once from each triangle having it: on the 10M mesh
    // 127 M tests and 73.5 M clips, half of them repeats. A neighbor's triangles now come from
    // its bins over the box, and each edge is clipped once a leaf: the clips equal the distinct
    // edges of the triangles meeting each grid leaf's box (counted here from the tables), and
    // the tests are under half of the neighbors' triangles.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    const MeshTopology topology = bumpyQuads(QPointF(500000.0, -6100000.0), 320, 2.0, 3.0, 37.0,
                                             [](int, int) { return true; });
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, nullptr);
    QVERIFY(locator);
    // The vertices as the build has them: scene minus the origin, as floats.
    const auto at = [&](int v, int axis) {
        const QPointF &p = topology.scene[v];
        return double(float(axis == 0 ? p.x() - locator->originX : p.y() - locator->originY));
    };
    quint64 distinct = 0;
    quint64 neighbors = 0; // the grid leaves' neighbors' triangles
    int grids = 0;
    for (std::size_t l = 0; l < locator->leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = locator->leaves[l];
        if (leaf.gridTolerance < 0.0)
            continue; // no grid: on the mesh's rim, or a node off the mesh
        ++grids;
        const double x0 = leaf.centerX - leaf.halfX;
        const double y0 = leaf.centerY - leaf.halfY;
        std::set<std::pair<int, int>> edges;
        for (quint32 k = 0; k < leaf.meetingCount; ++k) {
            const quint32 m = locator->meetingLeaves[leaf.firstMeeting + k];
            const MeshLocatorLeaf &other = locator->leaves[m];
            if (m != quint32(l))
                neighbors += other.triangleCount;
            for (quint32 r = other.firstTriangle; r < other.firstTriangle + other.triangleCount;
                 ++r) {
                const std::array<int, 3> &t = topology.triangles[locator->topologyTriangle(r)];
                if (m != quint32(l)) {
                    const double minX = std::min({at(t[0], 0), at(t[1], 0), at(t[2], 0)});
                    const double maxX = std::max({at(t[0], 0), at(t[1], 0), at(t[2], 0)});
                    const double minY = std::min({at(t[0], 1), at(t[1], 1), at(t[2], 1)});
                    const double maxY = std::max({at(t[0], 1), at(t[1], 1), at(t[2], 1)});
                    if (maxX < x0 || minX > x0 + 2.0 * leaf.halfX || maxY < y0 ||
                        minY > y0 + 2.0 * leaf.halfY)
                        continue;
                }
                for (int e = 0; e < 3; ++e) {
                    const int a = t[std::size_t(e)];
                    const int b = t[std::size_t((e + 1) % 3)];
                    edges.insert({std::min(a, b), std::max(a, b)});
                }
            }
        }
        distinct += edges.size();
    }
    QVERIFY2(grids >= 50, qPrintable(QStringLiteral("%1 far grids: too few").arg(grids)));
    QVERIFY2(locator->farGridClips == distinct,
             qPrintable(QStringLiteral("the far grids clipped %1 edges; the triangles meeting "
                                       "their boxes have %2 distinct ones")
                            .arg(locator->farGridClips)
                            .arg(distinct)));
    QVERIFY2(locator->farGridTested * 2 < neighbors,
             qPrintable(QStringLiteral("the far grids box-tested %1 of their neighbors' %2 "
                                       "triangles")
                            .arg(locator->farGridTested)
                            .arg(neighbors)));
}

void TestSceneMeshLocator::theAreaOrderClipsOnlyTheSidesThatCut()
{
    // Step A (2026-12-21): each bin's candidates are ordered by the area of their triangle
    // inside the bin (G-D2), the triangle clipped by the bin's four sides in turn. Every side
    // was clipped, though a side every point is inside of leaves the polygon as it is: on the
    // 10M mesh 65.6 M areas took 2.9 CPU s. Such a side is now skipped, and the areas are the
    // same to the bit. One area for each candidate of a bin holding two or more (counted here
    // from the tables), and fewer than two sides clipped an area (about four before).
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    const MeshTopology topology = bumpyQuads(QPointF(500000.0, -6100000.0), 320, 2.0, 3.0, 37.0,
                                             [](int, int) { return true; });
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, nullptr);
    QVERIFY(locator);
    quint64 areas = 0;
    for (std::size_t b = 0; b + 1 < locator->bins.size(); b += 2)
        if (locator->bins[b + 1] >= 2)
            areas += locator->bins[b + 1];
    QVERIFY2(areas >= 100000, qPrintable(QStringLiteral("%1 areas: too few").arg(areas)));
    QVERIFY2(locator->orderAreas == areas,
             qPrintable(QStringLiteral("the area order took %1 areas; the bins holding two or "
                                       "more candidates have %2 candidates")
                            .arg(locator->orderAreas)
                            .arg(areas)));
    QVERIFY2(locator->orderClipSides > 0 && locator->orderClipSides < 2 * locator->orderAreas,
             qPrintable(QStringLiteral("the area order clipped %1 sides for %2 areas")
                            .arg(locator->orderClipSides)
                            .arg(locator->orderAreas)));
}

void TestSceneMeshLocator::theTablesDoNotDependOnTheThreads_data()
{
    QTest::addColumn<int>("epsg");
    QTest::addColumn<QPointF>("center"); // scene coordinates (y down)
    QTest::addColumn<int>("side");
    QTest::addColumn<double>("step");
    QTest::addColumn<double>("amplitude");
    QTest::addColumn<double>("wave");
    // The far-grid fixture (bumps every 37 m under 2 m quads), and the seams' (3 km of 30 m
    // quads in Web Mercator at 55 N).
    QTest::newRow("UTM 32 N far grids")
        << 32632 << QPointF(500000.0, -6100000.0) << 320 << 2.0 << 3.0 << 37.0;
    QTest::newRow("Web Mercator seams")
        << 3857 << QPointF(1000000.0, -7404000.0) << 100 << 30.0 << 5.0 << 400.0;
}

void TestSceneMeshLocator::theTablesDoNotDependOnTheThreads()
{
    // S5c (2026-12-12): the far grids, most of a 10M-cell build, and the leaves' entries, bins
    // and records are built across the pool, each leaf's as if alone. The tables built with one
    // pool thread and with all of them are the same, bit for bit; their hash and the leaves'
    // are printed, so a build before a change can be compared with one after.
    QFETCH(int, epsg);
    QFETCH(QPointF, center);
    QFETCH(int, side);
    QFETCH(double, step);
    QFETCH(double, amplitude);
    QFETCH(double, wave);
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), epsg);
    GeoFrame frame(&srs);
    QVERIFY(frame.isGlobe());
    const MeshTopology topology =
        bumpyQuads(center, side, step, amplitude, wave, [](int, int) { return true; });
    HeightField relief;
    relief.setRelief(2.0, 5.0);
    QThreadPool *pool = QThreadPool::globalInstance();
    const int threads = pool->maxThreadCount();
    QVERIFY2(threads > 2, "too few threads to tell");
    const auto restore = qScopeGuard([&] { pool->setMaxThreadCount(threads); });
    pool->setMaxThreadCount(1);
    const std::shared_ptr<const MeshLocatorSnapshot> one =
        buildMeshLocator(topology, frame, &relief);
    pool->setMaxThreadCount(threads);
    const std::shared_ptr<const MeshLocatorSnapshot> all =
        buildMeshLocator(topology, frame, &relief);
    QVERIFY(one && all);
    QVERIFY2(all->leaves.size() >= 100,
             qPrintable(QStringLiteral("%1 leaves: too few to spread").arg(all->leaves.size())));
    int grids = 0;
    for (const MeshLocatorLeaf &leaf : all->leaves)
        grids += leaf.gridTolerance >= 0.0 ? 1 : 0;
    QVERIFY2(grids >= 50, qPrintable(QStringLiteral("%1 far grids: too few").arg(grids)));
    // Every leaf has its own slot in the grids' section, the tables' last, by its index.
    constexpr std::size_t kGridWords =
        std::size_t(MeshLocatorSnapshot::kFarGrid) * MeshLocatorSnapshot::kFarGrid;
    QVERIFY(all->leafTables.size() >= kGridWords * all->leaves.size());
    const std::size_t gridBase = all->leafTables.size() - kGridWords * all->leaves.size();
    for (std::size_t l = 0; l < all->leaves.size(); ++l)
        QVERIFY2(all->leaves[l].firstGrid == gridBase + kGridWords * l,
                 qPrintable(QStringLiteral("leaf %1's grid is at %2, not its own slot %3")
                                .arg(l)
                                .arg(all->leaves[l].firstGrid)
                                .arg(gridBase + kGridWords * l)));
    // FNV-1a over the bytes: the same in every process (qHashBits is seeded per process).
    const auto fnv = [](const void *data, std::size_t size, quint64 hash) {
        const auto *bytes = static_cast<const unsigned char *>(data);
        for (std::size_t i = 0; i < size; ++i)
            hash = (hash ^ bytes[i]) * 1099511628211ull;
        return hash;
    };
    const auto hashOf = [&](const auto &v, quint64 hash) {
        return fnv(v.data(), v.size() * sizeof(v[0]), hash);
    };
    quint64 hash = 14695981039346656037ull;
    hash = hashOf(all->leafTables, hash);
    hash = hashOf(all->triangleWords, hash);
    hash = hashOf(all->bins, hash);
    hash = hashOf(all->candidates, hash);
    hash = hashOf(all->leafVertexXY, hash);
    hash = hashOf(all->seamPoints, hash);
    hash = hashOf(all->meetingLeaves, hash);
    quint64 leafHash = 14695981039346656037ull; // every leaf field (all compared below)
    for (const MeshLocatorLeaf &leaf : all->leaves) {
        for (const double d :
             {leaf.centerX, leaf.centerY, leaf.halfX, leaf.halfY, leaf.midHeight, leaf.minHeight,
              leaf.maxHeight, leaf.slab, leaf.lonMin, leaf.lonMax, leaf.latMin, leaf.latMax,
              leaf.anchor.x, leaf.anchor.y, leaf.anchor.z, leaf.longestEdge, leaf.gridTolerance,
              leaf.depthTolerance, leaf.seamSlack})
            leafHash = fnv(&d, sizeof d, leafHash);
        leafHash = fnv(leaf.toWorld.data(), sizeof leaf.toWorld, leafHash);
        leafHash = fnv(leaf.fromWorld.data(), sizeof leaf.fromWorld, leafHash);
        for (const quint32 w :
             {leaf.firstBin, leaf.firstTriangle, leaf.triangleCount, leaf.firstVertex,
              leaf.vertexCount, leaf.firstEdge, leaf.edgeCount, leaf.firstVertexId,
              leaf.firstHeight, leaf.firstGrid, leaf.firstMeeting, leaf.meetingCount,
              leaf.firstSeam, leaf.seamCount})
            leafHash = fnv(&w, sizeof w, leafHash);
    }
    qInfo("%zu leaves, %d far grids, %d threads: tables %llx, leaves %llx", all->leaves.size(),
          grids, threads, (unsigned long long)hash, (unsigned long long)leafHash);
    const auto same = [](const auto &a, const auto &b) {
        return a.size() == b.size() &&
               (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])) == 0);
    };
    QVERIFY2(same(one->leafTables, all->leafTables), "the leaf tables differ");
    QVERIFY2(same(one->triangleWords, all->triangleWords), "the records differ");
    QVERIFY2(same(one->bins, all->bins) && same(one->candidates, all->candidates),
             "the bins differ");
    QVERIFY2(same(one->leafVertexXY, all->leafVertexXY), "the vertex entries differ");
    QVERIFY2(same(one->seamPoints, all->seamPoints), "the seam points differ");
    QVERIFY2(same(one->meetingLeaves, all->meetingLeaves), "the meeting leaves differ");
    QVERIFY2(same(one->leafGridBins, all->leafGridBins) &&
                 same(one->leafGridLeaves, all->leafGridLeaves),
             "the leaf grid differs");
    QCOMPARE(one->leaves.size(), all->leaves.size());
    const auto bits = [](double a, double b) { return std::memcmp(&a, &b, sizeof a) == 0; };
    for (std::size_t l = 0; l < all->leaves.size(); ++l) {
        const MeshLocatorLeaf &a = one->leaves[l];
        const MeshLocatorLeaf &b = all->leaves[l];
        const bool doubles =
            bits(a.centerX, b.centerX) && bits(a.centerY, b.centerY) && bits(a.halfX, b.halfX) &&
            bits(a.halfY, b.halfY) && bits(a.midHeight, b.midHeight) &&
            bits(a.minHeight, b.minHeight) && bits(a.maxHeight, b.maxHeight) &&
            bits(a.slab, b.slab) && bits(a.lonMin, b.lonMin) && bits(a.lonMax, b.lonMax) &&
            bits(a.latMin, b.latMin) && bits(a.latMax, b.latMax) && bits(a.anchor.x, b.anchor.x) &&
            bits(a.anchor.y, b.anchor.y) && bits(a.anchor.z, b.anchor.z) &&
            std::memcmp(a.toWorld.data(), b.toWorld.data(), sizeof a.toWorld) == 0 &&
            std::memcmp(a.fromWorld.data(), b.fromWorld.data(), sizeof a.fromWorld) == 0 &&
            bits(a.longestEdge, b.longestEdge) && bits(a.gridTolerance, b.gridTolerance) &&
            bits(a.depthTolerance, b.depthTolerance) && bits(a.seamSlack, b.seamSlack);
        const bool words = a.firstBin == b.firstBin && a.firstTriangle == b.firstTriangle &&
                           a.triangleCount == b.triangleCount && a.firstVertex == b.firstVertex &&
                           a.vertexCount == b.vertexCount && a.firstEdge == b.firstEdge &&
                           a.edgeCount == b.edgeCount && a.firstVertexId == b.firstVertexId &&
                           a.firstHeight == b.firstHeight && a.firstGrid == b.firstGrid &&
                           a.firstMeeting == b.firstMeeting && a.meetingCount == b.meetingCount &&
                           a.firstSeam == b.firstSeam && a.seamCount == b.seamCount;
        QVERIFY2(
            doubles && words,
            qPrintable(
                QStringLiteral("leaf %1 differs between one thread and %2").arg(l).arg(threads)));
    }
}

void TestSceneMeshLocator::theMortonOrderIsTheStableOne_data()
{
    QTest::addColumn<int>("count");      // triangles
    QTest::addColumn<quint32>("values"); // keys drawn from [0, values); 0: any 32-bit key
    QTest::addColumn<int>("leftOut");    // every n-th triangle invalid (not in the order); 0: none
    QTest::newRow("many ties") << 3000001 << quint32(1000) << 7;
    QTest::newRow("distinct keys") << 3000001 << quint32(0) << 0;
    QTest::newRow("small") << 1001 << quint32(16) << 3;
    QTest::newRow("one") << 1 << quint32(0) << 0;
}

void TestSceneMeshLocator::theMortonOrderIsTheStableOne()
{
    // Morton sort (2026-12-19): the triangles along the Morton curve come in exactly the order
    // of a stable sort of their ids by key (ties by id), with one pool thread and with all of
    // them, so the leaves and tables stay those of the serial build.
    QFETCH(int, count);
    QFETCH(quint32, values);
    QFETCH(int, leftOut);
    std::mt19937 random(20261219u);
    std::vector<quint32> keys(std::size_t(count), 0);
    std::vector<quint32> ids;
    for (int t = 0; t < count; ++t) {
        keys[std::size_t(t)] = values ? quint32(random() % values) : quint32(random());
        if (leftOut == 0 || t % leftOut != 0)
            ids.push_back(quint32(t));
    }
    std::vector<quint32> expected = ids;
    std::stable_sort(expected.begin(), expected.end(),
                     [&](quint32 a, quint32 b) { return keys[a] < keys[b]; });
    QThreadPool *pool = QThreadPool::globalInstance();
    const int threads = pool->maxThreadCount();
    const auto restore = qScopeGuard([&] { pool->setMaxThreadCount(threads); });
    for (const int n : {1, threads}) {
        pool->setMaxThreadCount(n);
        std::vector<quint32> order = ids;
        sortByMortonKey(order, keys);
        QCOMPARE(order.size(), expected.size());
        const auto [got, want] = std::mismatch(order.begin(), order.end(), expected.begin());
        if (got != order.end())
            QFAIL(qPrintable(QStringLiteral("%1 threads: place %2 holds triangle %3 (key %4), the "
                                            "stable order triangle %5 (key %6)")
                                 .arg(n)
                                 .arg(got - order.begin())
                                 .arg(*got)
                                 .arg(keys[*got])
                                 .arg(*want)
                                 .arg(keys[*want])));
    }
}

void TestSceneMeshLocator::aLeafsDepthToleranceCoversItsNeighbors()
{
    // S4c: where far grids draw, the depth over a leaf's cell is its own grid's, or the grid
    // of a leaf whose box meets its own (a ray slipping under an edge meets it; each grid's
    // walls keep the ray over it inside its box). So the leaf's depth tolerance is the largest
    // grid tolerance among the leaves whose boxes meet its own, its own included, and those
    // leaves are listed (the pass draws a backstop grid under a near leaf meeting a far one).
    // The bumps of aLeafsGridLiesUnderItsBed, four times as high (G-D2b, 2026-12-17: compact
    // leaves' grids follow twice as high within their slab), with a notch: leaves at the notch
    // have no grid of their own, yet their neighbors' grids may lie under their cells, deeper
    // than the slab the leaf's box keeps.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    const MeshTopology topology = bumpyQuads(QPointF(500000.0, -6100000.0), 160, 2.0, 12.0, 37.0,
                                             [](int i, int j) { return !(i >= 100 && j >= 100); });
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, nullptr);
    QVERIFY(locator);
    const std::vector<MeshLocatorLeaf> &leaves = locator->leaves;
    int raised = 0;   // leaves whose depth tolerance is a neighbor's, past their own grid's
    int borrowed = 0; // leaves without a grid whose depth tolerance is a neighbor's
    int reached = 0;  // leaves whose slab and own grid alone stop short of the tolerance
    for (std::size_t l = 0; l < leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = leaves[l];
        std::vector<quint32> meeting;
        double tolerance = 0.0;
        for (std::size_t m = 0; m < leaves.size(); ++m) {
            const MeshLocatorLeaf &other = leaves[m];
            if (std::abs(other.centerX - leaf.centerX) > other.halfX + leaf.halfX ||
                std::abs(other.centerY - leaf.centerY) > other.halfY + leaf.halfY)
                continue;
            meeting.push_back(quint32(m));
            tolerance = std::max(tolerance, other.gridTolerance);
        }
        QVERIFY2(std::size_t(leaf.firstMeeting) + leaf.meetingCount <=
                     locator->meetingLeaves.size(),
                 qPrintable(QStringLiteral("leaf %1's meeting leaves lie past the list").arg(l)));
        const std::vector<quint32> listed(locator->meetingLeaves.cbegin() + leaf.firstMeeting,
                                          locator->meetingLeaves.cbegin() + leaf.firstMeeting +
                                              leaf.meetingCount);
        QVERIFY2(listed == meeting,
                 qPrintable(QStringLiteral("leaf %1 lists %2 meeting leaves, %3 boxes meet its own")
                                .arg(l)
                                .arg(listed.size())
                                .arg(meeting.size())));
        QVERIFY2(leaf.depthTolerance == tolerance,
                 qPrintable(QStringLiteral("leaf %1's depth tolerance %2, its neighbors' largest "
                                           "grid tolerance %3")
                                .arg(l)
                                .arg(leaf.depthTolerance)
                                .arg(tolerance)));
        // The box the locator draws reaches that far under the leaf's lowest bed, so a depth
        // on a neighbor's grid or wall over its cells lies in it.
        double lowest = std::numeric_limits<double>::infinity();
        for (quint32 r = 0; r < leaf.triangleCount; ++r)
            for (int v :
                 topology.triangles[std::size_t(locator->leafTables[leaf.firstTriangle + r])])
                lowest = std::min(lowest, topology.bed[std::size_t(v)] - leaf.midHeight);
        QVERIFY2(leaf.minHeight <= lowest - leaf.depthTolerance + 1.0e-9,
                 qPrintable(QStringLiteral("leaf %1's band reaches %2 m, its lowest bed less "
                                           "its depth tolerance %3 m")
                                .arg(l)
                                .arg(leaf.minHeight)
                                .arg(lowest - leaf.depthTolerance)));
        double reach = lowest - leaf.slab; // the slab under its lowest bed, and its own grid
        if (leaf.gridTolerance >= 0.0)
            for (int k = 0; k < MeshLocatorSnapshot::kFarGrid * MeshLocatorSnapshot::kFarGrid;
                 ++k) {
                float node = 0.0f;
                std::memcpy(&node, &locator->leafTables[leaf.firstGrid + quint32(k)], sizeof node);
                reach = std::min(reach, double(node));
            }
        if (reach > lowest - leaf.depthTolerance + 1.0e-9)
            ++reached;
        if (leaf.gridTolerance >= 0.0 && tolerance > leaf.gridTolerance)
            ++raised;
        if (leaf.gridTolerance < 0.0 && tolerance > 0.0)
            ++borrowed;
    }
    qInfo("%zu leaves: %d take a neighbor's larger tolerance, %d without a grid take one, %d "
          "reach past their slab and grid",
          leaves.size(), raised, borrowed, reached);
    QVERIFY2(raised > 0, "no leaf takes a neighbor's tolerance: the neighbors decide nothing");
    QVERIFY2(borrowed > 0, "no leaf without a grid takes one: the notch tests nothing");
    QVERIFY2(reached > 0, "no leaf's tolerance passes its slab and grid: the band's reach tests "
                          "nothing");
}

void TestSceneMeshLocator::aLeafLeavingTheMeshIsNeverFar()
{
    // S4c: a far grid covers its leaf's whole box, so a leaf whose box reaches off the mesh (a
    // grid node where no cell is) never draws far: the grid would stand where nothing is. An
    // L-shaped mesh: the leaves along the notch's inner corner have such nodes; every other
    // node lies on the mesh, its boundary included. Nor has a leaf with a cell on the mesh's rim
    // (a triangle edge no other triangle shares) a grid: the rim's true skirt stands there, and a
    // grid's wall or depth tolerance would take its place.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    const MeshTopology topology = bumpyQuads(QPointF(500000.0, -6100000.0), 300, 5.0, 1.0, 120.0,
                                             [](int i, int j) { return !(i >= 111 && j >= 177); });
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, nullptr);
    QVERIFY(locator);
    constexpr int N = MeshLocatorSnapshot::kFarGrid;
    // The rim: the triangle edges one triangle alone has (a quad's diagonal has both of its).
    std::map<std::pair<int, int>, int> uses;
    const auto key = [](int a, int b) { return std::make_pair(std::min(a, b), std::max(a, b)); };
    for (const std::array<int, 3> &tri : topology.triangles)
        for (int k = 0; k < 3; ++k)
            ++uses[key(tri[std::size_t(k)], tri[std::size_t((k + 1) % 3)])];
    int never = 0;
    int far = 0;
    int rimOnly = 0;
    for (std::size_t l = 0; l < locator->leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = locator->leaves[l];
        bool rim = false;
        for (quint32 r = 0; r < leaf.triangleCount && !rim; ++r) {
            const std::array<int, 3> &tri =
                topology.triangles[std::size_t(locator->leafTables[leaf.firstTriangle + r])];
            for (int k = 0; k < 3 && !rim; ++k)
                rim = uses[key(tri[std::size_t(k)], tri[std::size_t((k + 1) % 3)])] == 1;
        }
        int off = 0;
        for (int j = 0; j < N; ++j)
            for (int i = 0; i < N; ++i) {
                const double x = leaf.centerX - leaf.halfX + 2.0 * leaf.halfX * i / (N - 1);
                const double y = leaf.centerY - leaf.halfY + 2.0 * leaf.halfY * j / (N - 1);
                if (locateMeshCell(*locator, locator->originX + x, locator->originY + y) < 0)
                    ++off;
            }
        QVERIFY2((off > 0 || rim) == (leaf.gridTolerance < 0.0),
                 qPrintable(QStringLiteral("leaf %1: %2 nodes off the mesh, %3 the rim, tolerance "
                                           "%4")
                                .arg(l)
                                .arg(off)
                                .arg(rim ? QStringLiteral("on") : QStringLiteral("off"))
                                .arg(leaf.gridTolerance)));
        (off > 0 ? never : far) += 1;
        if (off == 0 && rim)
            ++rimOnly;
    }
    qInfo("%zu leaves: %d off the mesh, %d more on its rim, %d with a far grid",
          locator->leaves.size(), never, rimOnly, far - rimOnly);
    QVERIFY2(never > 0, "no leaf's box reaches off the mesh: the notch tests nothing");
    QVERIFY2(rimOnly > 0, "no leaf on the mesh owns a rim cell: the rim tests nothing");
    QVERIFY2(far - rimOnly > 0, "no leaf has a far grid");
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

void TestSceneMeshLocator::thePassMemoryAddsUpByPart()
{
    // Quads memory (2026-12-15): the bytes a pass holds, by the buffer or texture each part
    // names, add up to Stats::ownedBytes, the number the 1.2 GB graphics budget is held to, so
    // a 10M measurement can say where that number goes.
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
    mesh->setFields(scene.fields);
    mesh->setEdgeStyle(scene.colors->edgeWidth, scene.colors->edgeColor);
    mesh->setSelection(scene.selection);
    bool settled = false;
    for (int i = 0; i < 60 && !settled; ++i) {
        QVERIFY(scene.target->frame(renderer, input) >= 0.0);
        settled = !renderer.stats().pending;
    }
    QVERIFY2(settled, "the pass never settled");
    QVERIFY2(mesh->stats().locator, "the locator did not draw");
    const auto parts = mesh->ownedBytesByPart();
    qint64 sum = 0;
    QStringList listed;
    for (const auto &[name, bytes] : parts) {
        QVERIFY2(bytes >= 0, name);
        sum += bytes;
        listed << QStringLiteral("%1 %2").arg(QLatin1String(name)).arg(bytes);
    }
    qInfo("%s", qPrintable(listed.join(QStringLiteral(", "))));
    QVERIFY2(sum == mesh->stats().ownedBytes,
             qPrintable(QStringLiteral("the parts add up to %1 bytes, the pass owns %2: %3")
                            .arg(sum)
                            .arg(mesh->stats().ownedBytes)
                            .arg(listed.join(QStringLiteral(", ")))));
    // Each table the locator draws by, and the strokes and colors it reads, is a part of its own.
    for (const char *name :
         {"locatorVertices", "locatorRecords", "locatorBins", "locatorCandidates", "locatorTables",
          "locatorLeaves", "colors", "edgeColors", "edgeWidths"}) {
        const auto found = std::find_if(parts.cbegin(), parts.cend(), [name](const auto &part) {
            return std::strcmp(part.first, name) == 0;
        });
        QVERIFY2(found != parts.cend() && found->second > 0,
                 qPrintable(QStringLiteral("no bytes for %1").arg(QLatin1String(name))));
    }
    renderer.release();
}

void TestSceneMeshLocator::theGroundDrawsWithTheGroundShader()
{
    // 4K quads fps (2026-12-15): on the ground the locator draws with mesh_locate.frag's ground
    // variant, the bed mode's code left out of it (29 to 35 % of a 4K frame at 10M quads).
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    MeshPass::Stats stats;
    QVERIFY(scene.draw(scene.frameInput(), 2, nullptr, &stats));
    QVERIFY2(stats.locator && !stats.bed, "the locator did not draw on the ground");
    QCOMPARE(stats.locatorShader, 2);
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
    // The fixture's own colors: 2D's slope emphasis gives every edge its own stroke (C6b; S5e
    // E3'(b): by the rule in slopeStrokes), drawn under one edge style that lets edges draw.
    const std::shared_ptr<const MeshColorsSnapshot> built =
        buildMeshColors(*scene.loaded.results, nullptr, scene.ground.get(), false);
    QVERIFY(built);
    auto styled = std::make_shared<MeshColorsSnapshot>(*built);
    styled->edgeWidth = 1.0;
    styled->edgeColor = QColor(20, 20, 20, 230);
    QVERIFY2(styled->slopeStrokes.on, "the fixture's colors carry no slope rule");
    const auto &slopes = scene.ground->edgeSlopes;
    const int steep = int(std::count_if(slopes.cbegin(), slopes.cend(),
                                        [&](float s) { return s > styled->slopeStrokes.split; }));
    qInfo("%d of %zu edges are over the slope break", steep, slopes.size());
    QVERIFY2(steep > 0 && steep < int(slopes.size()), "no edge has a stroke of its own");
    scene.colors = styled;
    scene.compareViews(QStringLiteral("strokes"), [](const MeshPass::Stats &s, const char *who) {
        QVERIFY2(s.styledEdges > 0,
                 qPrintable(QStringLiteral("%1 drew no stroke per edge").arg(QLatin1String(who))));
    });
}

void TestSceneMeshLocator::slopeStrokesDrawAsTheirArrays()
{
    // S5e E3'(b) (2026-12-14): the slope emphasis drawn by the shaders from the edges' slopes
    // (slopeStrokes) paints what C6b's strokes per edge painted (the same rule expanded into
    // edgeColors and edgeWidths): the prism decal and the locator, from three cameras.
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    const std::shared_ptr<const MeshColorsSnapshot> built =
        buildMeshColors(*scene.loaded.results, nullptr, scene.ground.get(), false);
    QVERIFY(built);
    auto rule = std::make_shared<MeshColorsSnapshot>(*built);
    rule->edgeWidth = 1.0;
    rule->edgeColor = QColor(20, 20, 20, 230);
    QVERIFY2(rule->slopeStrokes.on && rule->edgeColors.empty(),
             "the fixture's colors carry no slope rule");
    // The break exactly at the slope most edges share (inside 0 to 1): those edges are not over
    // it and draw thin, as the strokes per edge drew them (2D's rule: over the break).
    const std::vector<float> &slopes = scene.ground->edgeSlopes;
    std::map<float, int> shared;
    for (float s : slopes)
        if (s > 0.0f && s < 1.0f)
            ++shared[s];
    const auto most =
        std::max_element(shared.cbegin(), shared.cend(),
                         [](const auto &a, const auto &b) { return a.second < b.second; });
    QVERIFY(most != shared.cend());
    rule->slopeStrokes.split = most->first;
    qInfo("the break at %.9g, the slope of %d edges", double(most->first), most->second);
    const MeshColorsSnapshot::SlopeStrokes slope = rule->slopeStrokes;
    QVERIFY(slope.thinColor != slope.wideColor && slope.thinWidth != slope.wideWidth);
    auto arrays = std::make_shared<MeshColorsSnapshot>(*rule);
    arrays->slopeStrokes = {};
    arrays->edgeColors.resize(slopes.size());
    arrays->edgeWidths.resize(slopes.size());
    int steep = 0;
    for (std::size_t e = 0; e < slopes.size(); ++e) {
        const bool wide = slopes[e] > slope.split;
        steep += wide ? 1 : 0;
        arrays->edgeColors[e] = wide ? slope.wideColor : slope.thinColor;
        arrays->edgeWidths[e] = wide ? slope.wideWidth : slope.thinWidth;
    }
    QVERIFY2(steep > 0 && steep < int(slopes.size()), "every edge draws the same stroke");
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/slope-rule");
    QDir().mkpath(dir);
    const struct {
        const char *name;
        double range, tilt, heading;
        bool atCorner;
    } views[] = {{"overview", 0.7, 7.0, 8.0, false},
                 {"street", 60.0, 35.0, 70.0, true},
                 {"orbit", 0.25, 37.0, 60.0, false}};
    for (int which : {1, 2}) {
        for (const auto &view : views) {
            scene.camera.setMode(SceneCameraModel::Mode::Perspective);
            scene.camera.lookAt(view.atCorner ? scene.corner : scene.center,
                                view.atCorner ? view.range : view.range * scene.diagonal, view.tilt,
                                view.heading);
            const GlobeRenderer::FrameInput input = scene.frameInput();
            QImage byRule;
            QImage byArrays;
            MeshPass::Stats ruleStats;
            MeshPass::Stats arrayStats;
            scene.colors = rule;
            QVERIFY(scene.draw(input, which, &byRule, &ruleStats));
            scene.colors = arrays;
            QVERIFY(scene.draw(input, which, &byArrays, &arrayStats));
            const QString tag = QStringLiteral("%1-%2").arg(which == 1 ? "decal" : "locator",
                                                            QLatin1String(view.name));
            byRule.save(dir + QStringLiteral("/rule-") + tag + QStringLiteral(".png"));
            byArrays.save(dir + QStringLiteral("/arrays-") + tag + QStringLiteral(".png"));
            QVERIFY2(ruleStats.styledEdges > 0 && arrayStats.styledEdges > 0,
                     qPrintable(tag + QStringLiteral(": no stroke per edge drawn")));
            QCOMPARE(byRule.size(), byArrays.size());
            int differ = 0;
            int worst = 0;
            for (int y = 0; y < byRule.height(); ++y)
                for (int x = 0; x < byRule.width(); ++x) {
                    const QRgb a = byRule.pixel(x, y);
                    const QRgb b = byArrays.pixel(x, y);
                    const int d =
                        std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                                  std::abs(qBlue(a) - qBlue(b)), std::abs(qAlpha(a) - qAlpha(b))});
                    differ += d > 0 ? 1 : 0;
                    worst = std::max(worst, d);
                }
            qInfo("%s: %d pixels differ, by %d at most", qPrintable(tag), differ, worst);
            QVERIFY2(worst <= 1, qPrintable(QStringLiteral("%1: %2 pixels differ, by %3 at most")
                                                .arg(tag)
                                                .arg(differ)
                                                .arg(worst)));
        }
    }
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

void TestSceneMeshLocator::locatorRingAndCoupledCellsMatchTheDecal()
{
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    // Owner 2026-12-12 (the boundary conditions and coupled cells in 3D): the ring and the
    // coupled cells drawn by the locator as by the prism decal. Every sixth cell coupled, every
    // ninth edge a boundary condition type (1-6 in turn), every thirteenth a Wall under the
    // wireframe (plainColors'); 2D's default palette, straight RGBA8 with red low.
    const auto pack = [](const QColor &c) {
        return quint32(c.red()) | (quint32(c.green()) << 8) | (quint32(c.blue()) << 16) |
               (quint32(c.alpha()) << 24);
    };
    auto ringed = std::make_shared<MeshSelectionSnapshot>(*scene.selection);
    const int cells = scene.loaded.results->cellCount();
    ringed->cellCount = cells;
    ringed->flags.assign(std::size_t(cells), 0);
    ringed->selectedCount = 0;
    ringed->coupledCells = 0;
    for (int c = 0; c < cells; c += 6) {
        ringed->flags[std::size_t(c)] = 2;
        ++ringed->coupledCells;
    }
    ringed->edgeFlags.assign(scene.ground->edgeSlopes.size(), 0);
    ringed->selectedEdges = 0;
    ringed->ringEdges = 0;
    for (std::size_t e = 0; e < ringed->edgeFlags.size(); ++e) {
        const int code = e % 13 == 0 ? 7 : (e % 9 == 0 ? 1 + int(e / 9 % 6) : 0);
        if (code != 0) {
            ringed->edgeFlags[e] = quint8(code << 1);
            ++ringed->ringEdges;
        }
    }
    const std::array<QColor, 8> palette = {QColor(0, 0, 0, 0),
                                           QColor(0x2c, 0xa0, 0x2c, 230),
                                           QColor(0x1f, 0x77, 0xb4, 235),
                                           QColor(0x17, 0xbe, 0xcf, 235),
                                           QColor(0xff, 0x7f, 0x0e, 235),
                                           QColor(0xe3, 0x77, 0xc2, 235),
                                           QColor(0x94, 0x67, 0xbd, 235),
                                           QColor(0, 0, 0, 130)};
    for (std::size_t code = 1; code < palette.size(); ++code) {
        ringed->ringColors[code] = pack(palette[code]);
        ringed->ringWidths[code] = code == 7 ? 0.0f : 3.0f; // the Wall: the wireframe's
    }
    ringed->coupledFill = pack(QColor(255, 140, 0, 90));
    ringed->coupledOutline = pack(QColor(255, 140, 0, 230));
    ringed->coupledOutlineWidthPx = 2.0f;
    ringed->revision = 20261212u;
    QVERIFY(ringed->ringEdges > 0 && ringed->coupledCells > 0);

    // The locator draws them at all: its overview with them against without (the ring and the
    // coupled cells are not faded; a Wall's stroke fades with the wireframe's, so not counted).
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    QImage bare, without, with;
    MeshPass::Stats stats;
    QVERIFY(scene.draw(scene.frameInput(), 0, &bare, nullptr));
    QVERIFY(scene.draw(scene.frameInput(), 2, &without, nullptr));
    scene.selection = ringed;
    QVERIFY(scene.draw(scene.frameInput(), 2, &with, &stats));
    QVERIFY(stats.locator && stats.ringEdges == ringed->ringEdges &&
            stats.coupledCells == ringed->coupledCells);
    const int footprint = differing(boxBlurred(without), boxBlurred(bare), 2);
    const int changed = differing(with, without, 8);
    qInfo("the ring and the coupled cells change %d of %d footprint pixels", changed, footprint);
    QVERIFY2(footprint > 1000 && changed > footprint / 100,
             qPrintable(QStringLiteral("the locator's ring and coupled cells changed %1 of %2 px")
                            .arg(changed)
                            .arg(footprint)));

    scene.compareViews(QStringLiteral("ring-coupled"),
                       [](const MeshPass::Stats &s, const char *who) {
                           QVERIFY2(s.ringEdges > 0 && s.coupledCells > 0,
                                    qPrintable(QStringLiteral("%1 drew %2 ring edges and %3 "
                                                              "coupled cells")
                                                   .arg(QLatin1String(who))
                                                   .arg(s.ringEdges)
                                                   .arg(s.coupledCells)));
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
        plain->slopeStrokes = {}; // S5e E3'(b)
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
        QJsonObject parts; // quads memory: where passOwnedMiB goes
        for (const auto &[name, bytes] : located->ownedBytesByPart())
            parts.insert(QLatin1String(name), mib(bytes));
        out.insert(QStringLiteral("passOwnedPartsMiB"), parts);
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
        out.insert(QStringLiteral("passOwnedMiB"), mib(located->stats().ownedBytes));
        QJsonObject stepParts; // quads memory: the fast regime's (the values on the GPU)
        for (const auto &[name, bytes] : located->ownedBytesByPart())
            stepParts.insert(QLatin1String(name), mib(bytes));
        out.insert(QStringLiteral("passOwnedPartsMiB"), stepParts);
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
