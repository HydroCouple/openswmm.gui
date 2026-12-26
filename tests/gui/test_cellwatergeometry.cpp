/**
 * @file      test_cellwatergeometry.cpp
 * @brief     Tests for cellwatergeometry.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/cellwatergeometry.h"
#include "contour/marchingtriangles.h"
#include <QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <random>

namespace
{
using Cell = VertexDepthReconstruct::CellSplit;
/**
 *
 * @brief Build the unit right-triangle cell split used by storage fixtures.
 * @return By-value native triangle (0,1,2), one subtriangle of area 0.5 and unused
 * fourth index -1; coordinates/elevations are supplied separately by each case.
 *
 */
Cell triangle()
{
    Cell c;
    c.v = {0, 1, 2, -1};
    c.sub[0] = {0, 1, 2};
    c.area[0] = 0.5;
    return c;
}
// Integrate an affine depth over a clipped polygon using triangle moments.
// This does not call the VFR forward formula or its inverse.
/**
 *
 * @brief Integrate affine depth over a convex ordered clipped-polygon triangle fan.
 * @param p Borrowed WetPolygon with size within its vertex-array bounds; depths
 * and points must describe the same affine field for the fixture interpretation.
 * Coordinates/depths are in meters, giving cubic-meter volume. No validation.
 * @return Sum of absolute fan areas times three-corner mean depth; zero for fewer
 * than three vertices. Nonfinite/negative depths propagate algebraically; no mutation.
 *
 */
double volume(const CellWaterGeometry::WetPolygon &p)
{
    double sum = 0;
    for (int k = 1; k + 1 < p.size; ++k) {
        const auto &a = p.vertices[0];
        const auto &b = p.vertices[k];
        const auto &c = p.vertices[k + 1];
        const auto ab = b.point - a.point, ac = c.point - a.point;
        const double area = 0.5 * std::abs(ab.x() * ac.y() - ab.y() * ac.x());
        sum += area * (a.depth + b.depth + c.depth) / 3;
    }
    return sum;
}
}

class TestCellWaterGeometry : public QObject
{
    Q_OBJECT
private slots:
    /**
     *
     * @brief Check 2000 seeded random and selected limiting triangle cases against independent
     * clipped-volume integration.
     * Requires stored half-area times mean depth within scaled 1e-10 tolerance.
     *
     */
    void triangleConservesStorage();
    /**
     *
     * @brief Require unequal-area quad halves to close total storage under one common stage for
     * four depth scales.
     *
     */
    void quadUsesOneStage();
    /**
     *
     * @brief Require a 0.001-m flat depth to survive bed datum offsets through 100000 m within
     * 1e-15.
     *
     */
    void datumDoesNotChangeDepth();
    /**
     *
     * @brief Pin signed-depth wet fractions and triangle segment-entry/exit intervals in both
     * directions, including an on-edge segment.
     *
     */
    void wetIntervalsAndTerrainCrossings();
    /**
     *
     * @brief Require dry/NaN reconstruction and NaN contour callbacks to produce invalid depths
     * or no polygons/segments.
     * This checks geometry output, without invoking a painter.
     *
     */
    void invalidAndDryNeverPaint();
    /**
     *
     * @brief Require an analytic partial-pool stage/shoreline and an independent flat pool
     * without shared-vertex averaging.
     *
     */
    void equilibriumAndIndependentPools();
    /**
     *
     * @brief Require shared wet-edge corner values and interpolated traces to agree at two datums
     * while dry neighbors borrow no water.
     *
     */
    void smoothConnectedStages();
    /**
     *
     * @brief Require partially wet connected cells to retain a 1.5-m lake stage at every corner,
     * including negative signed depths.
     *
     */
    void smoothLakeStaysLevelAtDryCorners();
    /**
     *
     * @brief Require dry ridges, disjoint wet-edge intervals and vertex-only contacts to retain
     * separate pool traces.
     *
     */
    void smoothDoesNotCrossCrestsOrPointContacts();
    /**
     *
     * @brief Distinguish uniform thin-film visibility from deeper partial pools at tiny
     * whole-cell depth for triangles/quads and two datums.
     *
     */
    void thinFilmsAndPartialPoolsAreDistinct();
    /**
     *
     * @brief Compare compact and full corner classification against an independent formula over
     * 10000 special/random cases.
     * Exercises zero-to-four corners, four film cutoffs, both film flags and nonfinite/
     * float-threshold edge cases; requires identical display state and visibility.
     *
     */
    void compactVisibilityMatchesCornerClassification();
    /**
     *
     * @brief Require hidden thin-film corners to be NaN and leave a wet neighbor unchanged, while
     * showing films permits smoothing influence.
     *
     */
    void hiddenFilmCannotChangeNeighbourStage();
    /**
     *
     * @brief Check 250 seeded random slope/depth choices per mixed-strip cell using independent
     * clipped integration of inclined corners.
     *
     */
    void inclinedSurfaceConservesStorage();
    /**
     *
     * @brief Require a one-centimeter moving sheet to retain uniform raw/smoothed depths for
     * tri/mixed cells, two datums, rotation and reversed flow.
     *
     */
    void flowingSlopeHasNoCellStacks();
    /**
     *
     * @brief Require reused fit workspace/output to match fresh outputs, NaN masks and iteration
     * statistics across reordered frames.
     * Also requires repeated identical work not to increase workspace-reported bytes.
     *
     */
    void workspaceReuseDoesNotWarmStart();
    /**
     *
     * @brief Require absent/zero/inconsistent flow to return no moving fit, dry cells to retain
     * NaNs and an equal-stage partial lake to remain level.
     *
     */
    void flowReconstructionPreservesPoolsAndDryCells();
    /**
     *
     * @brief Require a level pool in a bowl to stay level within 1 mm at every fully wet
     * corner while thin draining films on the slopes above it share its fitted component.
     *
     */
    void levelPoolBelowDrainingFilmsStaysLevel();
    /**
     *
     * @brief Require 100 seeded random mixed-strip fits to stay below the maximum reconstructed
     * source corner depth within 1e-9.
     *
     */
    void flowingSurfaceDepthsStayBounded();
    /**
     *
     * @brief Require raw and smoothed two-dimensional moving-sheet corners to retain the
     * one-centimeter depth within 1e-7.
     *
     */
    void flowingPatchHasNoCornerPockets();
    /**
     *
     * @brief Check 1000 seeded signed-depth triples against independent clipped volume and
     * central-difference derivatives.
     * Uses 1e-6 perturbations, 1e-8 derivative tolerance and derivative bounds [0,1/3].
     *
     */
    void clippedStorageDerivativeMatchesGeometry();
    /**
     *
     * @brief Require perturbed-coordinate/bed triangle and mixed strips to retain uniform
     * moving-sheet depths without mutating source means.
     *
     */
    void irregularMovingSheetStaysContinuous();
    /**
     *
     * @brief Require separate storage closure on either side of a dry strip and exact shared-edge
     * continuity within wet regions.
     * Checks dry-cell NaNs and independent clipped integrals within relative 1e-9.
     *
     */
    void neighborhoodClosesVolumeWithoutCrossingDryGap();
    /**
     *
     * @brief Require the 2000-cell/five-frame road fixture to avoid dry corner pockets in the
     * selected flat strip.
     * Frames two through four must exceed 1 mm; final corners must remain below 12 mm.
     * Reads the fixture through RoadOnset; writes no result file.
     *
     */
    void roadOnsetKeepsWetFlatCells();
    /**
     *
     * @brief Require all road-frame corner fits to agree exactly across film visibility/cutoff
     * policies.
     * Also bounds one selected inter-frame corner change below 0.2 mm; reads fixture JSON.
     *
     */
    void roadFitIndependentOfFilmVisibility();
    /**
     *
     * @brief Require all five road-frame fitted depths to close aggregate stored volume within
     * relative 1e-9.
     * Uses triangleStorage for the fitted integral and reads the maintained fixture JSON.
     *
     */
    void roadFitClosesStorage();
};

namespace
{
struct SlopeStrip {
    std::vector<double> x, y, z;
    std::vector<Cell> cells;
    std::vector<float> depths, flux;
    std::vector<CellWaterGeometry::Surface> surfaces;
    /**
     *
     * @brief Construct a five-square sloping strip with uniform 0.01-m stored depths and
     * through-flow.
     * @param mixed If true, even squares are native quads; other squares split into triangles.
     * @param datum Common meter bed offset, normally finite; does not alter relative slope.
     * Allocates geometry, stride-four edge flux slots and initial reconstructed surfaces;
     * no model/file access. Allocation errors propagate during construction.
     *
     */
    SlopeStrip(bool mixed = false, double datum = 0)
    {
        for (int j = 0; j <= 5; ++j)
            for (int k = 0; k < 2; ++k) {
                x.push_back(j);
                y.push_back(k);
                z.push_back(datum + 10 - j);
            }
        for (int j = 0; j < 5; ++j) {
            Cell a;
            a.v = {2 * j, 2 * j + 2, 2 * j + 3, -1};
            a.sub[0] = {2 * j, 2 * j + 2, 2 * j + 3};
            a.area[0] = 0.5;
            if (mixed && j % 2 == 0) {
                a.v[3] = 2 * j + 1;
                a.nSub = 2;
                a.sub[1] = {2 * j, 2 * j + 3, 2 * j + 1};
                a.area[1] = 0.5;
                cells.push_back(a);
            } else {
                cells.push_back(a);
                a.v = {2 * j, 2 * j + 3, 2 * j + 1, -1};
                a.sub[0] = {2 * j, 2 * j + 3, 2 * j + 1};
                cells.push_back(a);
            }
        }
        depths.assign(cells.size(), 0.01f);
        flux.assign(4 * cells.size(), 0);
        for (size_t c = 0; c < cells.size(); ++c) {
            const auto &cell = cells[c];
            const int nv = cell.vertexCount();
            for (int e = 0; e < nv; ++e) // uniform discharge in +x; integrated outward flux
                flux[4 * c + e] =
                    0.1f * float(y[size_t(cell.v[(e + 2) % nv])] - y[size_t(cell.v[(e + 1) % nv])]);
        }
        update();
    }
    /**
     *
     * @brief Rebuild strip surfaces from current cell depths and bed elevations.
     * Requires depths.size()>=cells.size() and valid cell vertex indices into z.
     * Clears/repopulates surfaces, so allocation/reconstruction failure can leave it
     * partially filled. Does not alter source depths, flux or topology.
     *
     */
    void update()
    {
        surfaces.clear();
        for (size_t c = 0; c < cells.size(); ++c)
            surfaces.push_back(CellWaterGeometry::reconstruct(cells[c], depths[c], z));
    }
    /**
     *
     * @brief Fit strip corner depths using fresh topology and a 0.001-m hidden-film policy.
     * @return Owned corner-depth vector, possibly empty when flux cannot support a
     * flowing fit; signed depths are in meters with algorithm NaN sentinels. Requires
     * coherent cells/surfaces/coordinate/depth/stride-four flux arrays. Does not cache
     * a workspace or mutate source arrays; allocation exceptions propagate.
     *
     */
    std::vector<CellWaterGeometry::CornerDepths> reconstruct()
    {
        return CellWaterGeometry::flowingCornerDepths(cells, surfaces, x, y, z,
                                                      CellWaterGeometry::smoothTopology(cells),
                                                      depths, flux, {0.001, false});
    }
};

struct RoadOnset {
    std::vector<double> x, y, z;
    std::vector<Cell> cells;
    QJsonArray frames;
    std::vector<float> depths, flux;
    std::vector<CellWaterGeometry::Surface> surfaces;
    CellWaterGeometry::SmoothTopology topology;
    /**
     *
     * @brief Load the road/culvert wet-onset geometry and five report frames from fixture JSON.
     * Uses QFINDTESTDATA for data/road_culvert_onset.json. A failed open leaves an empty
     * fixture without throwing an explicit error; malformed JSON/indices are not
     * validated. Valid input must contain three-coordinate vertices and valid triangle
     * indices. Builds topology but depths/flux/surfaces remain unloaded until load().
     *
     */
    RoadOnset()
    {
        QFile file(QFINDTESTDATA("data/road_culvert_onset.json"));
        if (!file.open(QIODevice::ReadOnly))
            return;
        const auto data = QJsonDocument::fromJson(file.readAll()).object();
        for (const auto v : data["vertices"].toArray()) {
            const auto a = v.toArray();
            x.push_back(a[0].toDouble());
            y.push_back(a[1].toDouble());
            z.push_back(a[2].toDouble());
        }
        for (const auto v : data["cells"].toArray()) {
            const auto a = v.toArray();
            Cell c;
            c.v = {a[0].toInt(), a[1].toInt(), a[2].toInt(), -1};
            c.sub[0] = {c.v[0], c.v[1], c.v[2]};
            const int i = c.v[0], j = c.v[1], k = c.v[2];
            c.area[0] =
                .5 * std::abs((x[j] - x[i]) * (y[k] - y[i]) - (x[k] - x[i]) * (y[j] - y[i]));
            cells.push_back(c);
        }
        topology = CellWaterGeometry::smoothTopology(cells);
        frames = data["frames"].toArray();
    }
    /**
     *
     * @brief Replace road depths, stride-four flux and reconstructed surfaces from one JSON
     * frame.
     * @param frame Zero-based valid index into frames. Requires initialized valid
     * geometry and a complete depth entry/three-edge flux array per cell; no validation.
     * Depths/bed are meters, integrated outward edge flux is m3/s. Fourth slots remain
     * zero. Allocation/index failures can leave partial fixture state; no file write.
     *
     */
    void load(int frame)
    {
        const auto data = frames[frame].toObject();
        const auto h = data["depth"].toArray(), q = data["flux"].toArray();
        depths.resize(cells.size());
        flux.assign(4 * cells.size(), 0);
        surfaces.resize(cells.size());
        for (size_t i = 0; i < cells.size(); ++i) {
            depths[i] = float(h[int(i)].toDouble());
            const auto edges = q[int(i)].toArray();
            for (int k = 0; k < 3; ++k)
                flux[4 * i + k] = float(edges[k].toDouble());
            surfaces[i] = CellWaterGeometry::reconstruct(cells[i], depths[i], z);
        }
    }
    /**
     *
     * @brief Fit road corner depths using its loaded hydraulic frame and cached topology.
     * @param policy Visibility cutoff in meters and thin-film display flag; defaults
     * to 0.001 m/hidden films. The test requires physical fit independence from this policy.
     * @return Owned vector of signed meter corner depths, or the algorithm empty/NaN
     * result for unsupported data. Requires load() and coherent arrays; source state
     * is borrowed and not changed. Allocations and numerical work are synchronous.
     *
     */
    auto fit(CellWaterGeometry::VisibilityPolicy policy = {.001, false})
    {
        return CellWaterGeometry::flowingCornerDepths(cells, surfaces, x, y, z, topology, depths,
                                                      flux, policy);
    }
};
}

void TestCellWaterGeometry::roadOnsetKeepsWetFlatCells()
{
    RoadOnset road;
    QCOMPARE(road.cells.size(), size_t(2000));
    QCOMPARE(road.frames.size(), 5);
    for (int frame = 2; frame < 5; ++frame) {
        road.load(frame);
        const auto field = road.fit();
        QCOMPARE(field.size(), road.cells.size());
        for (size_t c = 0; c < road.cells.size(); ++c) {
            const auto &cell = road.cells[c];
            const double x = (road.x[cell.v[0]] + road.x[cell.v[1]] + road.x[cell.v[2]]) / 3;
            if (!(x > 440 && x < 480))
                continue;
            for (int k = 0; k < 3; ++k) {
                QVERIFY2(field[c][k] > .001,
                         qPrintable(QString("frame %1 cell %2 corner %3: artificial dry pocket %4")
                                        .arg(frame)
                                        .arg(c)
                                        .arg(k)
                                        .arg(field[c][k])));
                // The one-hour strip contains 10.7–10.9 mm of stored water.
                // Permit a small resolved gradient, not the original 27 mm peaks.
                if (frame == 4)
                    QVERIFY2(field[c][k] < .012,
                             qPrintable(
                                 QString("cell %1: unsupported peak %2").arg(c).arg(field[c][k])));
            }
        }
    }
}

void TestCellWaterGeometry::roadFitIndependentOfFilmVisibility()
{
    RoadOnset road;
    QCOMPARE(road.frames.size(), 5);
    for (int f = 0; f < 5; ++f) {
        road.load(f);
        const auto hidden = road.fit(), shown = road.fit({.001, true}),
                   threshold = road.fit({.005, false});
        QCOMPARE(hidden.size(), road.cells.size());
        QCOMPARE(shown.size(), hidden.size());
        QCOMPARE(threshold.size(), hidden.size());
        for (size_t c = 0; c < hidden.size(); ++c)
            for (int k = 0; k < 3; ++k) {
                QCOMPARE(hidden[c][k], shown[c][k]);
                QCOMPARE(hidden[c][k], threshold[c][k]);
            }
    }
    road.load(0);
    const auto before = road.fit();
    road.load(1);
    const auto after = road.fit();
    QVERIFY(std::abs(after[1092][1] - before[1092][1]) < .0002);
}

void TestCellWaterGeometry::roadFitClosesStorage()
{
    using namespace CellWaterGeometry;
    RoadOnset road;
    QCOMPARE(road.frames.size(), 5);
    for (int f = 0; f < 5; ++f) {
        road.load(f);
        const auto field = road.fit();
        QCOMPARE(field.size(), road.cells.size());
        double stored = 0, shown = 0;
        for (size_t c = 0; c < field.size(); ++c) {
            const auto &cell = road.cells[c];
            std::array<double, 3> derivative;
            stored += cell.area[0] * road.depths[c];
            shown += cell.area[0] * NeighborhoodFit::triangleStorage(
                                        {field[c][0], field[c][1], field[c][2]}, derivative);
        }
        QVERIFY(std::abs(shown - stored) < 1e-9 * stored);
    }
}

void TestCellWaterGeometry::inclinedSurfaceConservesStorage()
{
    using namespace CellWaterGeometry;
    SlopeStrip strip(true);
    std::mt19937 rng(20261001);
    std::uniform_real_distribution<double> slope(-3, 3), amount(1e-7, 2);
    for (int run = 0; run < 250; ++run)
        for (const auto &c : strip.cells) {
            CornerDepths offsets{};
            const double gx = slope(rng), gy = slope(rng), h = amount(rng);
            for (int k = 0; k < c.vertexCount(); ++k)
                offsets[k] = gx * strip.x[c.v[k]] + gy * strip.y[c.v[k]];
            double level;
            const auto q = inclinedCorners(c, h, strip.z, offsets, level);
            double integrated = 0, area = 0;
            for (int s = 0; s < c.nSub; ++s) {
                int local[3];
                QPointF p[3];
                for (int k = 0; k < 3; ++k) {
                    const int v = c.sub[s][k];
                    local[k] = int(std::find(c.v.begin(), c.v.end(), v) - c.v.begin());
                    p[k] = {strip.x[v], strip.y[v]};
                }
                integrated += volume(
                    clipTriangle(p[0], p[1], p[2], q[local[0]], q[local[1]], q[local[2]], 0));
                area += c.area[s];
            }
            QVERIFY(std::abs(integrated - area * h) < 1e-9 * std::max(h, 1e-5));
        }
}

void TestCellWaterGeometry::flowingSlopeHasNoCellStacks()
{
    using namespace CellWaterGeometry;
    for (bool mixed : {false, true})
        for (double datum : {0.0, 100000.0})
            for (double angle : {0.0, 0.47}) {
                SlopeStrip strip(mixed, datum);
                for (size_t v = 0; v < strip.x.size(); ++v) {
                    const double x = strip.x[v], y = strip.y[v];
                    strip.x[v] = 500000 + std::cos(angle) * x - std::sin(angle) * y;
                    strip.y[v] = 6000000 + std::sin(angle) * x + std::cos(angle) * y;
                }
                for (float direction : {1.0f, -1.0f}) {
                    for (auto &q : strip.flux)
                        q *= direction;
                    const auto raw = strip.reconstruct();
                    QCOMPARE(raw.size(), strip.cells.size());
                    std::vector<CornerDepths> field;
                    smoothCornerDepths(strip.cells, strip.surfaces, strip.z,
                                       smoothTopology(strip.cells), field, {0.001, false}, raw);
                    for (size_t c = 0; c < strip.cells.size(); ++c)
                        for (int k = 0; k < strip.cells[c].vertexCount(); ++k) {
                            // One-centimeter sheet over one-meter cell relief stays wet
                            // at BOTH ends, rather than becoming low-corner wedges.
                            QVERIFY2(std::abs(raw[c][k] - strip.depths[c]) < 1e-7,
                                     qPrintable(QString("cell %1 corner %2 depth %3")
                                                    .arg(c)
                                                    .arg(k)
                                                    .arg(raw[c][k], 0, 'g', 12)));
                            QVERIFY(std::abs(field[c][k] - strip.depths[c]) < 1e-7);
                        }
                }
            }
}

void TestCellWaterGeometry::flowReconstructionPreservesPoolsAndDryCells()
{
    using namespace CellWaterGeometry;
    SlopeStrip strip;
    // Missing/zero/inconsistent flow must not invent a moving sheet.
    const auto flux = strip.flux;
    strip.flux.clear();
    QVERIFY(strip.reconstruct().empty());
    strip.flux.assign(flux.size(), 0);
    QVERIFY(strip.reconstruct().empty());
    strip.flux = flux;
    for (auto &q : strip.flux)
        q = std::abs(q);
    QVERIFY(strip.reconstruct().empty());
    strip.flux = flux;
    strip.depths[4] = 0;
    strip.update();
    const auto q = strip.reconstruct();
    QVERIFY(!q.empty());
    for (int k = 0; k < 3; ++k)
        QVERIFY(std::isnan(q[4][k]));
    // Even with a through-flow stencil, equal stages remain a lake, including
    // partially wet banks. Varying mean depths must not be mistaken for slope.
    const double eta = 9.5;
    for (size_t c = 0; c < strip.cells.size(); ++c) {
        const auto &v = strip.cells[c].v;
        strip.depths[c] = float(VertexDepthReconstruct::triMeanDepthFromEta(
            eta, strip.z[v[0]], strip.z[v[1]], strip.z[v[2]]));
    }
    strip.update();
    const auto lake = strip.reconstruct();
    QVERIFY(!lake.empty());
    for (size_t c = 0; c < strip.cells.size(); ++c)
        for (int k = 0; k < 3; ++k)
            QVERIFY(std::abs(strip.z[strip.cells[c].v[k]] + lake[c][k] - eta) < 1e-6);
}

void TestCellWaterGeometry::levelPoolBelowDrainingFilmsStaysLevel()
{
    using namespace CellWaterGeometry;
    // 50 m bowl on a 5 m grid with alternating diagonals: bed 0 at the middle,
    // 0.4 m at 25 m. Cell volumes cannot see an alternating corner mode on it.
    const int n = 10;
    const double eta = 0.1;
    std::vector<double> x, y, z;
    for (int j = 0; j <= n; ++j)
        for (int i = 0; i <= n; ++i) {
            x.push_back(5.0 * i);
            y.push_back(5.0 * j);
            z.push_back(0.4 * (std::pow(x.back() - 25, 2) + std::pow(y.back() - 25, 2)) / 625);
        }
    std::vector<Cell> cells;
    auto add = [&](int a, int b, int c) {
        Cell cell;
        cell.v = {a, b, c, -1};
        cell.sub[0] = {a, b, c};
        cell.area[0] = 12.5;
        cells.push_back(cell);
    };
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const int a = j * (n + 1) + i, b = a + 1, d = a + n + 1, c = d + 1;
            if ((i + j) % 2 == 0) {
                add(a, b, c);
                add(a, c, d);
            } else {
                add(a, b, d);
                add(b, c, d);
            }
        }
    // A level pool, and a 2 mm film draining over every cell the pool leaves dry.
    std::vector<float> depths(cells.size()), flux(4 * cells.size(), 0);
    std::vector<Surface> surfaces(cells.size());
    for (size_t c = 0; c < cells.size(); ++c) {
        const auto &v = cells[c].v;
        const double pool = VertexDepthReconstruct::triMeanDepthFromEta(eta, z[size_t(v[0])],
                                                                        z[size_t(v[1])],
                                                                        z[size_t(v[2])]);
        depths[c] = float(pool > 0 ? pool : 0.002);
        surfaces[c] = reconstruct(cells[c], depths[c], z);
        for (int e = 0; e < 3; ++e) // uniform discharge in +x; integrated outward flux
            flux[4 * c + size_t(e)] =
                0.01f * float(y[size_t(v[(e + 2) % 3])] - y[size_t(v[(e + 1) % 3])]);
    }
    const auto shown =
        flowingCornerDepths(cells, surfaces, x, y, z, smoothTopology(cells), depths, flux);
    QCOMPARE(shown.size(), cells.size());
    int checked = 0;
    for (size_t c = 0; c < cells.size(); ++c) {
        const auto &v = cells[c].v;
        if (std::max({z[size_t(v[0])], z[size_t(v[1])], z[size_t(v[2])]}) > eta - 0.02)
            continue; // fully wet pool cells only
        for (int k = 0; k < 3; ++k, ++checked)
            QVERIFY2(std::abs(z[size_t(v[k])] + shown[c][size_t(k)] - eta) < 1e-3,
                     qPrintable(QStringLiteral("cell %1 corner %2 shows stage %3, pool is at %4")
                                    .arg(c)
                                    .arg(k)
                                    .arg(z[size_t(v[k])] + shown[c][size_t(k)], 0, 'f', 4)
                                    .arg(eta)));
    }
    QVERIFY(checked > 30);
}

void TestCellWaterGeometry::flowingSurfaceDepthsStayBounded()
{
    SlopeStrip strip(true);
    std::mt19937 rng(20261001);
    std::uniform_real_distribution<float> depth(0.0001f, 3.0f);
    for (int run = 0; run < 100; ++run) {
        for (auto &h : strip.depths)
            h = depth(rng);
        strip.update();
        double bound = 0;
        for (size_t c = 0; c < strip.cells.size(); ++c)
            for (int k = 0; k < strip.cells[c].vertexCount(); ++k)
                bound =
                    std::max(bound, strip.surfaces[c].signedDepth(strip.z[strip.cells[c].v[k]]));
        const auto result = strip.reconstruct();
        QVERIFY(!result.empty());
        for (size_t c = 0; c < strip.cells.size(); ++c)
            for (int k = 0; k < strip.cells[c].vertexCount(); ++k)
                QVERIFY(result[c][k] <= bound + 1e-9);
    }
}

void TestCellWaterGeometry::flowingPatchHasNoCornerPockets()
{
    using namespace CellWaterGeometry;
    SlopeStrip patch;
    patch.x.clear();
    patch.y.clear();
    patch.z.clear();
    patch.cells.clear();
    constexpr int n = 8;
    auto vertex = [](int j, int k) { return j * (n + 1) + k; };
    for (int j = 0; j <= n; ++j)
        for (int k = 0; k <= n; ++k) {
            patch.x.push_back(5 * j);
            patch.y.push_back(5 * k);
            patch.z.push_back(30 - 0.35 * j + 0.15 * k);
        }
    for (int j = 0; j < n; ++j)
        for (int k = 0; k < n; ++k) {
            const int a = vertex(j, k), b = vertex(j + 1, k), c = vertex(j + 1, k + 1),
                      d = vertex(j, k + 1);
            Cell t;
            t.area[0] = 12.5;
            t.v = {a, b, c, -1};
            t.sub[0] = {a, b, c};
            patch.cells.push_back(t);
            t.v = {a, c, d, -1};
            t.sub[0] = {a, c, d};
            patch.cells.push_back(t);
        }
    patch.depths.assign(patch.cells.size(), .01f);
    patch.flux.assign(4 * patch.cells.size(), 0);
    for (size_t c = 0; c < patch.cells.size(); ++c)
        for (int e = 0; e < 3; ++e) {
            const int a = patch.cells[c].v[(e + 1) % 3], b = patch.cells[c].v[(e + 2) % 3];
            patch.flux[4 * c + e] =
                float(.1 * (patch.y[b] - patch.y[a]) - .03 * (patch.x[b] - patch.x[a]));
        }
    patch.update();
    const auto raw = patch.reconstruct();
    QCOMPARE(raw.size(), patch.cells.size());
    std::vector<CornerDepths> field;
    smoothCornerDepths(patch.cells, patch.surfaces, patch.z, smoothTopology(patch.cells), field, {},
                       raw);
    for (size_t c = 0; c < patch.cells.size(); ++c)
        for (int k = 0; k < 3; ++k) {
            QVERIFY(std::abs(raw[c][k] - patch.depths[c]) < 1e-7);
            QVERIFY(std::abs(field[c][k] - patch.depths[c]) < 1e-7);
        }
}

void TestCellWaterGeometry::workspaceReuseDoesNotWarmStart()
{
    using namespace CellWaterGeometry;
    NeighborhoodFit::Workspace workspace;
    std::vector<CornerDepths> reused;
    for (bool mixed : {false, true})
        for (int frame : {0, 1, 2, 0, 2, 1, 0}) {
            SlopeStrip strip(mixed);
            for (size_t c = 0; c < strip.cells.size(); ++c)
                strip.depths[c] =
                    frame == 1 && c % 3 == 0 ? 0 : float(.004 + .001 * (c + 1) * (frame + 1));
            strip.update();
            const auto topology = smoothTopology(strip.cells);
            NeighborhoodFit::Stats directStats, reuseStats;
            const auto direct =
                flowingCornerDepths(strip.cells, strip.surfaces, strip.x, strip.y, strip.z,
                                    topology, strip.depths, strip.flux, {}, &directStats);
            reused = flowingCornerDepths(strip.cells, strip.surfaces, strip.x, strip.y, strip.z,
                                         topology, strip.depths, strip.flux, {}, &reuseStats,
                                         &workspace, std::move(reused));
            QCOMPARE(reused.size(), direct.size());
            for (size_t c = 0; c < direct.size(); ++c)
                for (int k = 0; k < 4; ++k) {
                    if (std::isnan(direct[c][k]))
                        QVERIFY(std::isnan(reused[c][k]));
                    else
                        QCOMPARE(reused[c][k], direct[c][k]);
                }
            QCOMPARE(reuseStats.gaussNewton, directStats.gaussNewton);
            QCOMPARE(reuseStats.cgRhs, directStats.cgRhs);
            QCOMPARE(reuseStats.cgMass, directStats.cgMass);
            const size_t bytes = workspace.bytes();
            reused = flowingCornerDepths(strip.cells, strip.surfaces, strip.x, strip.y, strip.z,
                                         topology, strip.depths, strip.flux, {}, nullptr,
                                         &workspace, std::move(reused));
            QCOMPARE(workspace.bytes(), bytes);
        }
}

void TestCellWaterGeometry::clippedStorageDerivativeMatchesGeometry()
{
    using namespace CellWaterGeometry;
    std::mt19937 rng(20261002);
    std::uniform_real_distribution<double> depth(-3, 3);
    for (int run = 0; run < 1000; ++run) {
        std::array<double, 3> q{depth(rng), depth(rng), depth(rng)}, derivative;
        const double mean = NeighborhoodFit::triangleStorage(q, derivative);
        QVERIFY(std::abs(0.5 * mean - volume(clipTriangle({0, 0}, {1, 0}, {0, 1}, q[0], q[1], q[2],
                                                          0))) < 1e-12);
        for (int k = 0; k < 3; ++k) {
            auto plus = q, minus = q;
            plus[k] += 1e-6;
            minus[k] -= 1e-6;
            std::array<double, 3> scratch;
            const double finite = (NeighborhoodFit::triangleStorage(plus, scratch) -
                                   NeighborhoodFit::triangleStorage(minus, scratch)) /
                                  2e-6;
            QVERIFY(std::abs(finite - derivative[k]) < 1e-8);
            QVERIFY(derivative[k] >= 0 && derivative[k] <= 1.0 / 3 + 1e-12);
        }
    }
}

void TestCellWaterGeometry::irregularMovingSheetStaysContinuous()
{
    using namespace CellWaterGeometry;
    for (bool mixed : {false, true}) {
        SlopeStrip strip(mixed);
        for (size_t v = 0; v < strip.z.size(); ++v) {
            strip.x[v] += 0.1 * std::sin(2.1 * v);
            strip.y[v] += 0.1 * std::cos(1.3 * v);
            strip.z[v] += 0.7 * std::sin(2.8 * v) + 0.4 * std::cos(0.7 * v);
        }
        for (size_t c = 0; c < strip.cells.size(); ++c) {
            auto &cell = strip.cells[c];
            for (int s = 0; s < cell.nSub; ++s) {
                const auto t = cell.sub[s];
                const QPointF a(strip.x[t[0]], strip.y[t[0]]), b(strip.x[t[1]], strip.y[t[1]]),
                    d(strip.x[t[2]], strip.y[t[2]]);
                cell.area[s] = 0.5 * std::abs((b.x() - a.x()) * (d.y() - a.y()) -
                                              (b.y() - a.y()) * (d.x() - a.x()));
            }
            for (int e = 0; e < cell.vertexCount(); ++e) {
                const int a = cell.v[(e + 1) % cell.vertexCount()],
                          b = cell.v[(e + 2) % cell.vertexCount()];
                strip.flux[4 * c + e] =
                    float(.1 * (strip.y[b] - strip.y[a]) - .03 * (strip.x[b] - strip.x[a]));
            }
        }
        strip.update();
        const auto source = strip.depths;
        const auto field = strip.reconstruct();
        QCOMPARE(field.size(), strip.cells.size());
        for (size_t c = 0; c < strip.cells.size(); ++c)
            for (int k = 0; k < strip.cells[c].vertexCount(); ++k)
                QVERIFY(std::abs(field[c][k] - source[c]) < 1e-8);
        QCOMPARE(strip.depths, source);
    }
}

void TestCellWaterGeometry::neighborhoodClosesVolumeWithoutCrossingDryGap()
{
    using namespace CellWaterGeometry;
    for (bool mixed : {false, true}) {
        SlopeStrip strip(mixed);
        for (size_t c = 0; c < strip.cells.size(); ++c) {
            const double x0 = strip.x[strip.cells[c].v[0]];
            strip.depths[c] = x0 == 2 ? 0 : float(.004 + .01 * (c + 1));
        }
        strip.update();
        const auto topology = smoothTopology(strip.cells);
        const auto field =
            flowingCornerDepths(strip.cells, strip.surfaces, strip.x, strip.y, strip.z, topology,
                                strip.depths, strip.flux, {0, true});
        QCOMPARE(field.size(), strip.cells.size());
        double stored[2]{}, displayed[2]{};
        for (size_t c = 0; c < strip.cells.size(); ++c) {
            const auto &cell = strip.cells[c];
            const double x0 = strip.x[cell.v[0]];
            if (x0 == 2) {
                for (int k = 0; k < cell.vertexCount(); ++k)
                    QVERIFY(std::isnan(field[c][k]));
                continue;
            }
            const int group = x0 < 2 ? 0 : 1;
            for (int half = 0; half < cell.nSub; ++half) {
                const auto t = cell.sub[half];
                int local[3];
                for (int k = 0; k < 3; ++k)
                    local[k] = int(std::find(cell.v.begin(), cell.v.end(), t[k]) - cell.v.begin());
                stored[group] += cell.area[half] * strip.depths[c];
                displayed[group] += volume(
                    clipTriangle({strip.x[t[0]], strip.y[t[0]]}, {strip.x[t[1]], strip.y[t[1]]},
                                 {strip.x[t[2]], strip.y[t[2]]}, field[c][local[0]],
                                 field[c][local[1]], field[c][local[2]], 0));
            }
        }
        for (int g = 0; g < 2; ++g)
            QVERIFY(std::abs(displayed[g] - stored[g]) < 1e-9 * stored[g]);
        for (const auto &e : topology.edges) {
            const auto &a = field[size_t(e.a0 / 4)], &b = field[size_t(e.a1 / 4)];
            if (!std::isfinite(a[0]) || !std::isfinite(b[0]))
                continue;
            QCOMPARE(a[e.a0 % 4], b[e.a1 % 4]);
            QCOMPARE(a[e.b0 % 4], b[e.b1 % 4]);
        }
    }
}

void TestCellWaterGeometry::thinFilmsAndPartialPoolsAreDistinct()
{
    using namespace CellWaterGeometry;
    const VisibilityPolicy policy{0.001, false};
    const auto cell = triangle();
    for (double datum : {0.0, 100000.0}) {
        const std::vector<double> flat(3, datum);
        for (double depth : {0.0005, double(float(0.001))}) {
            const auto surface = reconstruct(cell, depth, flat);
            QCOMPARE(surface.state, State::Wet); // raw storage is retained
            QCOMPARE(displayState(cell, surface, flat, policy), DisplayState::ThinFilm);
            QVERIFY(!visible(DisplayState::ThinFilm, policy));
            QVERIFY(visible(DisplayState::ThinFilm, {0.001, true}));
        }
        const std::vector<double> slope{datum, datum, datum + 4};
        // A small whole-cell mean is a deeper local pool, not a uniform film.
        const auto pool = reconstruct(cell, 0.00001, slope);
        QCOMPARE(displayState(cell, pool, slope, policy), DisplayState::PartiallyWet);
        QVERIFY(pool.level > 0.001);
        double lo, hi;
        QVERIFY(wetInterval(pool.signedDepth(datum), pool.signedDepth(datum + 4), 0, lo, hi));
        QVERIFY(std::abs(hi - pool.level / 4) < 1e-12);
        QCOMPARE(displayState(cell, reconstruct(cell, 0, flat), flat, policy), DisplayState::Dry);
        QCOMPARE(displayState(cell, reconstruct(cell, 0.01, flat), flat, policy),
                 DisplayState::Wet);
        QCOMPARE(displayState(cell, {}, flat, policy), DisplayState::Invalid);
    }
    Cell quad;
    quad.v = {0, 1, 2, 3};
    quad.nSub = 2;
    quad.sub = {{{0, 1, 2}, {0, 2, 3}}};
    quad.area = {1, 1};
    const std::vector<double> slope{0, 0, 4, 4};
    const auto pool = reconstruct(quad, 0.00001, slope);
    QCOMPARE(displayState(quad, pool, slope, policy), DisplayState::PartiallyWet);
}

void TestCellWaterGeometry::compactVisibilityMatchesCornerClassification()
{
    using namespace CellWaterGeometry;
    // Independent pre-summary formula, including the original threshold math.
    const auto reference = [](const CornerDepths &depths, int count,
                              const VisibilityPolicy &policy) {
        double deepest = 0, shallowest = std::numeric_limits<double>::infinity();
        for (int k = 0; k < count; ++k) {
            if (!std::isfinite(depths[k]))
                return DisplayState::Invalid;
            deepest = std::max(deepest, depths[k]);
            shallowest = std::min(shallowest, depths[k]);
        }
        const double tolerance =
            4 * std::numeric_limits<float>::epsilon() * std::max(deepest, policy.filmDepth);
        if (deepest <= policy.filmDepth + tolerance)
            return DisplayState::ThinFilm;
        return shallowest < 0 ? DisplayState::PartiallyWet : DisplayState::Wet;
    };
    std::mt19937 random(20261015);
    std::uniform_real_distribution<double> depth(-2, 2);
    const double nan = std::numeric_limits<double>::quiet_NaN(),
                 inf = std::numeric_limits<double>::infinity();
    const double ulp = std::numeric_limits<float>::epsilon();
    const double special[] = {-0.,
                              0.,
                              -1.,
                              nan,
                              inf,
                              -inf,
                              0.001,
                              0.001 * (1 + 3 * ulp),
                              0.001 * (1 + 4 * ulp),
                              0.001 * (1 + 5 * ulp),
                              std::numeric_limits<double>::denorm_min()};
    for (int sample = 0; sample < 10000; ++sample) {
        CornerDepths corners;
        for (int k = 0; k < 4; ++k)
            corners[k] = sample < 1000 ? special[(sample + 3 * k) % 11] : depth(random);
        for (int count = 0; count <= 4; ++count) {
            const auto summary = summarizeDepths(corners, count);
            // The same summary must survive later changes in visibility policy.
            for (double film : {0., 0.001, 0.5, 2.})
                for (bool show : {false, true}) {
                    const VisibilityPolicy policy{film, show};
                    const auto expected = reference(corners, count, policy);
                    QCOMPARE(displayState(summary, policy), expected);
                    QCOMPARE(displayState(corners, count, policy), expected);
                    QCOMPARE(visible(displayState(summary, policy), policy),
                             visible(expected, policy));
                }
        }
    }
}

void TestCellWaterGeometry::hiddenFilmCannotChangeNeighbourStage()
{
    using namespace CellWaterGeometry;
    Cell a = triangle(), b = triangle();
    b.v = {1, 3, 2, -1};
    b.sub[0] = {1, 3, 2};
    const std::vector<Cell> cells{a, b};
    const std::vector<double> z(4, 0);
    const std::vector<Surface> surfaces{reconstruct(a, 1, z), reconstruct(b, 0.0005, z)};
    std::vector<CornerDepths> depths;
    smoothCornerDepths(cells, surfaces, z, smoothTopology(cells), depths, {0.001, false});
    for (int i = 0; i < 3; ++i) {
        QCOMPARE(depths[0][i], 1.0);
        QVERIFY(std::isnan(depths[1][i]));
    }
    smoothCornerDepths(cells, surfaces, z, smoothTopology(cells), depths, {0.001, true});
    QVERIFY(std::isfinite(depths[1][0]));
    QVERIFY(depths[0][1] < 1.0);
}

void TestCellWaterGeometry::triangleConservesStorage()
{
    std::mt19937 rng(20260930);
    std::uniform_real_distribution<double> bed(-3, 5), amount(0.000001, 4);
    for (int i = 0; i < 2000; ++i) {
        const std::vector<double> z = {bed(rng), bed(rng), bed(rng)};
        const double h = amount(rng);
        const auto s = CellWaterGeometry::reconstruct(triangle(), h, z);
        QCOMPARE(s.state, CellWaterGeometry::State::Wet);
        const auto p = CellWaterGeometry::clipTriangle({0, 0}, {1, 0}, {0, 1}, s.signedDepth(z[0]),
                                                       s.signedDepth(z[1]), s.signedDepth(z[2]), 0);
        QVERIFY2(std::abs(volume(p) - 0.5 * h) < 1e-10 * std::max(h, 1e-6),
                 "Clipped volume differs from stored volume");
    }
    for (const auto &z : {std::vector<double>{0, 0, 4}, {0, 4, 4}, {4, 4, 4}})
        for (double h : {1e-9, 1e-5, 0.1, 5.0}) {
            const auto s = CellWaterGeometry::reconstruct(triangle(), h, z);
            const auto p =
                CellWaterGeometry::clipTriangle({0, 0}, {1, 0}, {0, 1}, s.signedDepth(z[0]),
                                                s.signedDepth(z[1]), s.signedDepth(z[2]), 0);
            QVERIFY(std::abs(volume(p) - h * 0.5) < 1e-10 * std::max(h, 1e-6));
        }
}

void TestCellWaterGeometry::quadUsesOneStage()
{
    Cell c;
    c.v = {0, 1, 2, 3};
    c.nSub = 2;
    c.sub = {{{0, 1, 2}, {0, 2, 3}}};
    c.area = {1, 2};
    const QPointF a(0, 0), b(2, 0), cc(2, 1), d(0, 2);
    const std::vector<double> z = {0, 3, 1, 4};
    for (double h : {1e-8, 0.01, 0.5, 4.0}) {
        const auto s = CellWaterGeometry::reconstruct(c, h, z);
        double q[4];
        for (int i = 0; i < 4; ++i)
            q[i] = s.signedDepth(z[i]);
        const auto p1 = CellWaterGeometry::clipTriangle(a, b, cc, q[0], q[1], q[2], 0);
        const auto p2 = CellWaterGeometry::clipTriangle(a, cc, d, q[0], q[2], q[3], 0);
        QVERIFY(std::abs(volume(p1) + volume(p2) - 3 * h) < 1e-9 * std::max(h, 1e-6));
        for (int i = 1; i < 4; ++i)
            QVERIFY(std::abs(z[i] + q[i] - z[0] - q[0]) < 1e-12);
    }
}

void TestCellWaterGeometry::datumDoesNotChangeDepth()
{
    for (double datum : {0.0, 1000.0, 100000.0}) {
        const auto s = CellWaterGeometry::reconstruct(triangle(), 0.001, {datum, datum, datum});
        QVERIFY(std::abs(s.signedDepth(datum) - 0.001) < 1e-15);
    }
}

void TestCellWaterGeometry::wetIntervalsAndTerrainCrossings()
{
    double lo, hi;
    QVERIFY(CellWaterGeometry::wetInterval(1, -3, 0, lo, hi));
    QCOMPARE(lo, 0.0);
    QCOMPARE(hi, 0.25);
    QVERIFY(CellWaterGeometry::wetInterval(-3, 1, 0, lo, hi));
    QCOMPARE(lo, 0.75);
    QCOMPARE(hi, 1.0);
    QVERIFY(!CellWaterGeometry::wetInterval(0, 0, 0, lo, hi));
    QVERIFY(
        CellWaterGeometry::triangleInterval({-1, 0.25}, {2, 0.25}, {0, 0}, {1, 0}, {0, 1}, lo, hi));
    QVERIFY(std::abs(lo - 1.0 / 3) < 1e-14);
    QVERIFY(std::abs(hi - 1.75 / 3) < 1e-14);
    QVERIFY(
        CellWaterGeometry::triangleInterval({2, 0.25}, {-1, 0.25}, {0, 0}, {1, 0}, {0, 1}, lo, hi));
    QVERIFY(std::abs(lo - 1.25 / 3) < 1e-14);
    QVERIFY(std::abs(hi - 2.0 / 3) < 1e-14);
    QVERIFY(CellWaterGeometry::triangleInterval({0, 0}, {1, 0}, {0, 0}, {1, 0}, {0, 1}, lo, hi));
    QCOMPARE(lo, 0.0);
    QCOMPARE(hi, 1.0);
}

void TestCellWaterGeometry::invalidAndDryNeverPaint()
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    auto dry = CellWaterGeometry::reconstruct(triangle(), 0, {0, 0, 4});
    QCOMPARE(dry.state, CellWaterGeometry::State::Dry);
    QVERIFY(std::isnan(dry.signedDepth(0)));
    QCOMPARE(CellWaterGeometry::reconstruct(triangle(), nan, {0, 0, 4}).state,
             CellWaterGeometry::State::Invalid);
    QCOMPARE(CellWaterGeometry::reconstruct(triangle(), 1, {0, nan, 4}).state,
             CellWaterGeometry::State::Invalid);
    QCOMPARE(CellWaterGeometry::clipTriangle({0, 0}, {1, 0}, {0, 1}, nan, nan, nan, 0).size, 0);
    auto extract = [nan](int, QPointF &a, QPointF &b, QPointF &c, double &q0, double &q1,
                         double &q2) {
        a = {0, 0};
        b = {1, 0};
        c = {0, 1};
        q0 = q1 = q2 = nan;
    };
    QVERIFY(OpenSWMM::Contour::marchingTrianglesIsobands(std::vector<int>{0},
                                                         std::vector<double>{0, 1}, extract)
                .empty());
    QVERIFY(
        OpenSWMM::Contour::marchingTriangles(std::vector<int>{0}, std::vector<double>{0.5}, extract)
            .empty());
}

void TestCellWaterGeometry::equilibriumAndIndependentPools()
{
    // z=4y; stage 1.5 has hbar=eta^2/4-eta^3/48.
    const double eta = 1.5, h = eta * eta / 4 - eta * eta * eta / 48;
    const auto s = CellWaterGeometry::reconstruct(triangle(), h, {0, 0, 4});
    QVERIFY(std::abs(s.level - eta) < 1e-12);
    double lo, hi;
    QVERIFY(CellWaterGeometry::wetInterval(s.signedDepth(0), s.signedDepth(4), 0, lo, hi));
    QVERIFY(std::abs(hi - 0.375) < 1e-12);
    const auto p =
        CellWaterGeometry::clipTriangle({0, 0}, {1, 0}, {0, 1}, s.level, s.level, s.level - 4, 0);
    for (int i = 0; i < p.size; ++i)
        QVERIFY(p.vertices[i].point.y() <= 0.375 + 1e-12);
    const auto other = CellWaterGeometry::reconstruct(triangle(), 2, {0, 0, 0});
    QCOMPARE(other.level, 2.0);
    QVERIFY(std::abs(s.level - 1.5) < 1e-12); // no shared-vertex averaging
}
void TestCellWaterGeometry::smoothConnectedStages()
{
    Cell a = triangle(), b = triangle();
    b.v = {1, 3, 2, -1};
    b.sub[0] = {1, 3, 2};
    const std::vector<Cell> cells{a, b};
    const auto topology = CellWaterGeometry::smoothTopology(cells);
    for (double datum : {0.0, 100000.0}) {
        const std::vector<double> z(4, datum);
        std::vector<CellWaterGeometry::Surface> surfaces;
        surfaces.push_back(CellWaterGeometry::reconstruct(a, 1, z));
        surfaces.push_back(CellWaterGeometry::reconstruct(b, 3, z));
        std::vector<CellWaterGeometry::CornerDepths> q;
        CellWaterGeometry::smoothCornerDepths(cells, surfaces, z, topology, q);
        QCOMPARE(q[0][0], 1.0);
        QCOMPARE(q[1][1], 3.0);
        QCOMPARE(q[0][1], 2.0);
        QCOMPARE(q[0][2], 2.0);
        QCOMPARE(q[0][1], q[1][0]);
        QCOMPARE(q[0][2], q[1][2]);
        // The common trace is identical everywhere along the shared edge.
        for (double t : {0.0, 0.25, 0.5, 0.75, 1.0})
            QCOMPARE((1 - t) * q[0][1] + t * q[0][2], (1 - t) * q[1][0] + t * q[1][2]);
        surfaces[1] = CellWaterGeometry::reconstruct(b, 0, z);
        CellWaterGeometry::smoothCornerDepths(cells, surfaces, z, topology, q);
        QCOMPARE(q[0][1], 1.0);
        QVERIFY(std::isnan(q[1][0])); // no borrowed water in the dry cell
    }
}

void TestCellWaterGeometry::smoothLakeStaysLevelAtDryCorners()
{
    Cell a = triangle(), b = triangle();
    b.v = {1, 3, 2, -1};
    b.sub[0] = {1, 3, 2};
    const std::vector<Cell> cells{a, b};
    const std::vector<double> z{0, 0, 4, 4};
    std::vector<CellWaterGeometry::Surface> surfaces{
        CellWaterGeometry::reconstruct(a, 0.4921875, z),
        CellWaterGeometry::reconstruct(b, 0.0703125, z)};
    std::vector<CellWaterGeometry::CornerDepths> q;
    CellWaterGeometry::smoothCornerDepths(cells, surfaces, z,
                                          CellWaterGeometry::smoothTopology(cells), q);
    for (int c = 0; c < 2; ++c)
        for (int k = 0; k < 3; ++k)
            QVERIFY(std::abs(z[cells[c].v[k]] + q[c][k] - 1.5) < 1e-12);
    double lo, hi;
    QVERIFY(CellWaterGeometry::wetInterval(q[1][0], q[1][1], 0, lo, hi));
    QVERIFY(std::abs(hi - 0.375) < 1e-12);
}

void TestCellWaterGeometry::smoothDoesNotCrossCrestsOrPointContacts()
{
    Cell a = triangle(), b = triangle();
    b.v = {1, 3, 2, -1};
    b.sub[0] = {1, 3, 2};
    std::vector<Cell> cells{a, b};
    std::vector<double> z{0, 4, 4, 0};
    std::vector<CellWaterGeometry::Surface> surfaces{
        CellWaterGeometry::reconstruct(a, 1.0 / 48, z),
        CellWaterGeometry::reconstruct(b, 8.0 / 48, z)};
    std::vector<CellWaterGeometry::CornerDepths> q;
    CellWaterGeometry::smoothCornerDepths(cells, surfaces, z,
                                          CellWaterGeometry::smoothTopology(cells), q);
    QVERIFY(std::abs(q[0][1] + 3) < 1e-12);
    QVERIFY(std::abs(q[1][0] + 2) < 1e-12); // ridge remains dry from both sides
    // Inclined traces can wet opposite ends without any common wet length.
    const std::vector<CellWaterGeometry::CornerDepths> separated{{1, 1, -3, 0}, {-3, 1, 1, 0}};
    CellWaterGeometry::smoothCornerDepths(
        cells, surfaces, z, CellWaterGeometry::smoothTopology(cells), q, {}, separated);
    QCOMPARE(q[0][1], 1.0);
    QCOMPARE(q[1][0], -3.0);
    cells[1].v = {0, 3, 4, -1};
    cells[1].sub[0] = {0, 3, 4};
    z.assign(5, 0);
    surfaces = {CellWaterGeometry::reconstruct(cells[0], 1, z),
                CellWaterGeometry::reconstruct(cells[1], 3, z)};
    CellWaterGeometry::smoothCornerDepths(cells, surfaces, z,
                                          CellWaterGeometry::smoothTopology(cells), q);
    QCOMPARE(q[0][0], 1.0);
    QCOMPARE(q[1][0], 3.0); // only a vertex is shared
}

QTEST_APPLESS_MAIN(TestCellWaterGeometry)
#include "test_cellwatergeometry.moc"
