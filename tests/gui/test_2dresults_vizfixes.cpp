/**
 * @file      test_2dresults_vizfixes.cpp
 * @brief     Tests for 2dresults vizfixes.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Pins the SWMM2DResultsLayer behavior changed by the 2D visualization
 * refinement (PLAN_2D_VIZ_REFINEMENT.md):
 *   - Issue 3: rebuildSceneGeometry_ deduplicates mesh edges (each undirected
 *     edge stored once → m_sceneEdges.size() = unique-edge count, not 3·nTri).
 *   - Issue 2: scrubbing a LIVE source via setCurrentSimTime clears follow-live
 *     so refreshTimeRange() no longer snaps the cursor back to the newest frame;
 *     seeking to the last frame re-arms follow-live.
 *   - Issue 4: at a cell's peak frame the animated interpolated depth
 *     (depthAtSceneInterp) equals the max-depth envelope sample
 *     (maxDepthAtSceneInterp) — they share one reduction.
 *   - Issue 5: velocityAtScene returns false with no flux data and off-mesh.
 *
 * Issue #155 adds the coordinate-scale cases: a declared /crs factor scales
 * the source's SI meters to model units, a metric declaration is a no-op, an
 * undeclared source takes the caller's fallback, and no declaration + no
 * fallback leaves the coordinates alone.
 *
 * Registered in tests/gui/CMakeLists.txt with the full-app link pattern
 * (swmmvis_link_full_app_deps) — it drives the real SWMM2DResultsLayer, whose
 * link closure is most of the app. Synthetic cases use in-memory fixtures;
 * optional environment-selected datasets and artifact directories enable saved/live
 * comparisons, timing CSVs and CPU/GPU image capture as documented on each slot.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "layers/swmm2dresultslayer.h"
#include "map/spatialreferencesystem.h"
#include "particletrace_fixture.h"
#include "scene/meshsnapshot.h"
#include "plot/meshprofilesampler.h"
#include "plot/meshprofileplotwidget.h"
#include "plot/meshprofileplotoptions.h"
#include "ui/dialogs/swmm2dresultsstylepanel.h"
#include "ui/dialogs/layerstyledialog.h"
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QUndoStack>
#include "map/swmm2dresultsqsgrenderer.h"
#include "map/scalarbandmaterial.h"
#include "map/scalarfillmaterial.h"
#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/scalarfillsublayer.h"
#include "render/contourjob.h"
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>
#include <QSGGeometryNode>
#include <QGraphicsScene>
#include <QPainter>
#include <QQuickWindow>
#include <QSurfaceFormat>

#include <QDateTime>
#include <QObject>
#include <QTest>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QThread>
#include <QtConcurrent/QtConcurrentRun>

#include <atomic>
#include <QThreadPool>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QtEndian>

#include "io/hdf5lock.h"
#include <hdf5.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

namespace
{

// Compare rendered triangles regardless of whether their vertices are
// expanded or shared through exact GPU attribute indices.
struct ColoredVertexView {
    const QSGGeometry *geometry;
    /**
     * @brief Count primitive elements in a borrowed colored-point geometry.
     * @return Index count when indexed, otherwise vertex count; geometry must be non-null and
     * remain alive.
     */
    int size() const
    {
        return geometry->indexCount() ? geometry->indexCount() : geometry->vertexCount();
    }
    /**
     * @brief Resolve one primitive element to its borrowed colored vertex.
     * @param[in] i Element index in [0, size()); an indexed geometry must use unsigned-int or
     * unsigned-short indices.
     * @return Reference into the non-null geometry's colored-point vertex storage, valid while
     * that storage is alive and unchanged. The fixture performs no bounds or attribute-layout
     * validation.
     */
    const QSGGeometry::ColoredPoint2D &operator[](int i) const
    {
        if (geometry->indexCount())
            i = geometry->indexType() == QSGGeometry::UnsignedIntType
                    ? int(geometry->indexDataAsUInt()[i])
                    : int(geometry->indexDataAsUShort()[i]);
        return geometry->vertexDataAsColoredPoint2D()[i];
    }
};

// Minimal synthetic source: a unit square split into two triangles sharing the
// 0–2 diagonal. Flat bed (z = 0) so the free-surface reconstruction reduces to
// η = depth and per-vertex blends are exact. Depth is spatially uniform per
// frame and rises each frame, so every cell/vertex peaks at the LAST frame.
//
//   v3(0,1) ---- v2(1,1)
//     |  \  tri1   |
//     |    \       |
//   v0(0,0) ---- v1(1,0)
//   tri0 = {0,1,2}   tri1 = {0,2,3}
class FakeSource : public IMesh2DSource
{
public:
    /**
     * @brief Own uniform cell-depth frames for a flat two-triangle unit square.
     * @param[in] live Whether isLive() reports a streaming source; the fixture does not append
     * frames itself.
     * @param[in] perFrameDepth Owned vector of per-frame depths in meters, moved into the
     * source; each value supplies both cells. The constructor accepts empty or non-monotonic
     * data without validation.
     */
    explicit FakeSource(bool live, std::vector<float> perFrameDepth)
        : m_live(live), m_frameDepth(std::move(perFrameDepth))
    {
    }

    /**
     * @brief Report the fixed flat-square vertex count.
     * @return Four vertices.
     */
    int vertexCount() const override { return 4; }
    /**
     * @brief Report the fixed flat-square triangle and cell count.
     * @return Two triangular cells.
     */
    int triangleCount() const override { return 2; }
    /**
     * @brief Count owned depth frames.
     * @return Number of entries in the constructor-supplied frame vector.
     */
    int timeCount() const override { return int(m_frameDepth.size()); }
    /**
     * @brief Expose the constructor-selected streaming flag.
     * @return True for a fixture declared live; false for a saved-source fixture.
     */
    bool isLive() const override { return m_live; }

    /**
     * @brief Replace output arrays with the flat unit square and its 0-to-2 diagonal.
     * @param[out] vx Four x coordinates in stored meters, ordered (0,1,1,0).
     * @param[out] vy Four y coordinates in stored meters, ordered (0,0,1,1).
     * @param[out] vz Four zero bed elevations in meters.
     * @param[out] tris Two zero-based triples {0,1,2} and {0,2,3}.
     * @return Always true; existing output contents are replaced.
     */
    bool readMeshGeometry(std::vector<double> &vx, std::vector<double> &vy, std::vector<double> &vz,
                          std::vector<std::array<int, 3>> &tris) override
    {
        vx = {0.0, 1.0, 1.0, 0.0};
        vy = {0.0, 0.0, 1.0, 1.0};
        vz = {0.0, 0.0, 0.0, 0.0};
        tris = {{0, 1, 2}, {0, 2, 3}};
        return true;
    }

    /**
     * @brief Copy a frame's uniform depth to both triangular cells.
     * @param[in] t Zero-based frame index; must be less than timeCount() and nonnegative.
     * @param[out] depths Replaced by two equal cell-mean depths in meters on success; unchanged
     * for an invalid index.
     * @return True for a valid frame, false otherwise.
     */
    bool readDepthsAt(int t, std::vector<float> &depths) override
    {
        if (t < 0 || t >= timeCount())
            return false;
        depths.assign(2, m_frameDepth[size_t(t)]); // uniform over both cells
        return true;
    }

    /**
     * @brief Derive a one-minute fixture timestamp without checking frame bounds.
     * @param[in] t Integer minute offset from midnight on 1 January 2026; any integer is
     * accepted.
     * @return Base QDateTime plus 60*t seconds, using the base's default Qt time specification.
     */
    QDateTime simTimeAt(int t) const override
    {
        return m_t0.addSecs(qint64(t) * 60); // 1-minute frames
    }

    // Issue #155 — lets a case declare the meters-per-model-unit factor the
    // engine's /crs variable would carry. Default: undeclared (pre-6.0 file).
    /**
     * @brief Mark the fixture's stored meter coordinates as belonging to a model CRS.
     * @param[in] crs CRS identifier copied into the declaration; not validated here.
     * @param[in] metresPerModelUnit Meters per model coordinate unit copied without validation,
     * for example 0.3048 for international feet.
     * @details Sets storedUnits to "m" and declared to true; later layer loading applies the
     * model-unit conversion.
     */
    void declareCoordinateReference(const QString &crs, double metresPerModelUnit)
    {
        m_ref.crs = crs;
        m_ref.metresPerModelUnit = metresPerModelUnit;
        m_ref.storedUnits = QStringLiteral("m");
        m_ref.declared = true;
    }

    /**
     * @brief Copy the current fixture coordinate declaration.
     * @return Value copy, initially undeclared until declareCoordinateReference() is called.
     */
    openswmmvis::io::CoordinateReference coordinateReference() const override { return m_ref; }

private:
    bool m_live;
    std::vector<float> m_frameDepth;
    QDateTime m_t0 = QDateTime(QDate(2026, 1, 1), QTime(0, 0));
    openswmmvis::io::CoordinateReference m_ref;
};

// Mixed triangle/quad source (workplans/TRI_QUAD_MESHING_PLAN_2026-09-06.md):
// a unit-square QUAD (cell 0) sharing its right edge v1–v2 with a triangle
// (cell 1). Flat bed. Cell depths are constant in time.
//
//   v3(0,1) ---- v2(1,1)
//     |            |  \
//     |   quad 0   |   tri 1  v4(2,0.5)
//     |            |  /
//   v0(0,0) ---- v1(1,0)
//   cells = {0,1,2,3}, {1,4,2,-1}
class FakeMixedSource : public IMesh2DSource
{
public:
    /**
     * @brief Store one frame for a quad sharing an edge with a triangle.
     * @param[in] quadDepth Cell-mean depth in meters for quad cell zero, copied without
     * validation.
     * @param[in] triDepth Cell-mean depth in meters for triangle cell one, copied without
     * validation.
     */
    FakeMixedSource(float quadDepth, float triDepth) : m_quadDepth(quadDepth), m_triDepth(triDepth)
    {
    }

    /**
     * @brief Report the mixed-cell fixture's geometry size.
     * @return Five vertices.
     */
    int vertexCount() const override { return 5; }
    /**
     * @brief Report source cells before display triangulation.
     * @return Two cells, one quad and one triangle; the layer generates three display triangles.
     */
    int triangleCount() const override { return 2; } // CELLS
    /**
     * @brief Report the mixed fixture's fixed frame count.
     * @return One frame.
     */
    int timeCount() const override { return 1; }

    /**
     * @brief Replace outputs with the flat quad-and-triangle source mesh.
     * @param[out] vx Five stored x coordinates in meters spanning zero to two.
     * @param[out] vy Five stored y coordinates in meters spanning zero to one.
     * @param[out] vz Five zero bed elevations in meters.
     * @param[out] cells Zero-based cells {0,1,2,3} and {1,4,2,-1}, where -1 marks the triangle's
     * unused fourth vertex.
     * @return Always true; replaces all output contents.
     */
    bool readCells(std::vector<double> &vx, std::vector<double> &vy, std::vector<double> &vz,
                   std::vector<std::array<int, 4>> &cells) override
    {
        vx = {0.0, 1.0, 1.0, 0.0, 2.0};
        vy = {0.0, 0.0, 1.0, 1.0, 0.5};
        vz = {0.0, 0.0, 0.0, 0.0, 0.0};
        cells = {{0, 1, 2, 3}, {1, 4, 2, -1}};
        return true;
    }

    // Display fan (not consulted by the layer, which calls readCells and
    // splits with mesh::cellGeom itself).
    /**
     * @brief Supply a legacy display fan for callers requesting triangles directly.
     * @param[out] vx Five x coordinates in meters from readCells().
     * @param[out] vy Five y coordinates in meters from readCells().
     * @param[out] vz Five zero bed elevations in meters.
     * @param[out] tris Three zero-based triples splitting the quad and retaining the triangle.
     * @return Always true; replaces outputs. The results layer instead calls readCells() and
     * performs its own triangulation.
     */
    bool readMeshGeometry(std::vector<double> &vx, std::vector<double> &vy, std::vector<double> &vz,
                          std::vector<std::array<int, 3>> &tris) override
    {
        std::vector<std::array<int, 4>> cells;
        readCells(vx, vy, vz, cells);
        tris = {{0, 1, 3}, {1, 2, 3}, {1, 4, 2}};
        return true;
    }

    /**
     * @brief Copy the sole frame's quad and triangle depths.
     * @param[in] t Frame index, which must equal zero.
     * @param[out] depths Two cell-mean depths in meters in quad/triangle order; unchanged if t
     * is not zero.
     * @return True for frame zero, false otherwise.
     */
    bool readDepthsAt(int t, std::vector<float> &depths) override
    {
        if (t != 0)
            return false;
        depths = {m_quadDepth, m_triDepth};
        return true;
    }

    /**
     * @brief Derive a one-minute timestamp independently of the one-frame limit.
     * @param[in] t Unchecked integer minute offset from midnight on 1 January 2026.
     * @return Base QDateTime plus 60*t seconds, with the base's default Qt time specification.
     */
    QDateTime simTimeAt(int t) const override
    {
        return QDateTime(QDate(2026, 1, 1), QTime(0, 0)).addSecs(qint64(t) * 60);
    }

private:
    float m_quadDepth, m_triDepth;
};

class VfrSource : public IMesh2DSource
{
public:
    std::vector<double> x{0, 1, 0, 1}, y{0, 0, 1, 1}, z{0, 0, 4, 4};
    std::vector<std::vector<float>> frames{{0.4921875f, 0.0f}};
    /**
     * @brief Count the fixture's current x-coordinate array.
     * @return x.size() converted to int; companion array consistency is the test's
     * responsibility.
     */
    int vertexCount() const override { return int(x.size()); }
    /**
     * @brief Report the fixed sloping-square topology size.
     * @return Two triangular cells.
     */
    int triangleCount() const override { return 2; }
    /**
     * @brief Count stored cell-depth frames.
     * @return frames.size() converted to int.
     */
    int timeCount() const override { return int(frames.size()); }
    /**
     * @brief Copy editable sloping-square coordinates and the fixed two-cell topology.
     * @param[out] ox Copy of x coordinates in stored meters.
     * @param[out] oy Copy of y coordinates in stored meters.
     * @param[out] oz Copy of bed elevations z in meters, initially zero on the low edge and four
     * on the high edge.
     * @param[out] tris Replaced by zero-based triples {0,1,2} and {1,3,2}.
     * @return Always true; performs no size or index validation of the editable coordinate
     * arrays.
     */
    bool readMeshGeometry(std::vector<double> &ox, std::vector<double> &oy, std::vector<double> &oz,
                          std::vector<std::array<int, 3>> &tris) override
    {
        ox = x;
        oy = y;
        oz = z;
        tris = {{0, 1, 2}, {1, 3, 2}};
        return true;
    }
    /**
     * @brief Copy an editable cell-depth frame for reconstruction tests.
     * @param[in] t Zero-based nonnegative index below timeCount().
     * @param[out] d Copy of the selected frame in meters; unchanged when the index is invalid.
     * Test setup controls frame length and values.
     * @return True for an existing frame, false otherwise; NaNs and negative depths are
     * preserved.
     */
    bool readDepthsAt(int t, std::vector<float> &d) override
    {
        if (t < 0 || t >= timeCount())
            return false;
        d = frames[size_t(t)];
        return true;
    }
    /**
     * @brief Supply an intentionally incompatible legacy node-depth field.
     * @param[out] d Replaced by x.size() entries of 100 meters to prove cell reconstruction
     * ignores this legacy field.
     * @return Always true. The unnamed time argument is deliberately ignored; no frame bounds
     * are checked.
     */
    bool readVertexDepthsAt(int, std::vector<float> &d) override
    {
        d.assign(x.size(), 100.0f);
        return true; // deliberately incompatible legacy smoothing
    }
    /**
     * @brief Derive fixture timestamps one second apart without frame validation.
     * @param[in] t Integer second offset from midnight on 1 January 2026; not bounds-checked.
     * @return Base QDateTime plus t seconds, using its default Qt time specification.
     */
    QDateTime simTimeAt(int t) const override
    {
        return QDateTime(QDate(2026, 1, 1), QTime(0, 0)).addSecs(t);
    }
};

// Same sloping fixture with a spatially uniform RT0 flow. Reversing speed
// exercises both dense and grid-sampled velocity snapshots during handoff.
// A strip of 125,001 unit squares (250,002 cells, just above the fast-surface threshold) on a
// flat bed. Cells below kSquares are wet, alternating 0.3 m and 0.5 m by square; the rest are dry.
class LargeStripSource : public VfrSource
{
public:
    static constexpr int kSquares = 125001;
    LargeStripSource()
    {
        x.clear();
        y.clear();
        for (int i = 0; i <= kSquares; ++i) {
            x.insert(x.end(), {double(i), double(i)});
            y.insert(y.end(), {0., 1.});
        }
        z.assign(x.size(), 0.);
        frames = {std::vector<float>(size_t(2 * kSquares), 0.f)};
        for (int c = 0; c < kSquares; ++c)
            frames[0][size_t(c)] = (c / 2) % 2 ? 0.5f : 0.3f;
    }
    int triangleCount() const override { return 2 * kSquares; }
    bool readMeshGeometry(std::vector<double> &ox, std::vector<double> &oy, std::vector<double> &oz,
                          std::vector<std::array<int, 3>> &tris) override
    {
        ox = x;
        oy = y;
        oz = z;
        tris.clear();
        for (int i = 0; i < kSquares; ++i) {
            const int a = 2 * i, b = a + 2, c = a + 3, d = a + 1;
            tris.push_back({a, b, c});
            tris.push_back({a, c, d});
        }
        return true;
    }
};

// LargeStripSource with zero edge flux: its fast frames carry flux, so the native streak capture
// runs on them.
class LargeStripFlowSource : public LargeStripSource
{
public:
    /**
     * @brief Stride-four edge records of every strip triangle (counter-clockwise, so the outward
     * normal of edge k, from corner k to k + 1, is (dy, -dx) / length); slot three is padding.
     * @return Always true.
     */
    bool readEdgeGeometry(std::vector<float> &lengths, std::vector<float> &nx,
                          std::vector<float> &ny) override
    {
        std::vector<double> ox, oy, oz;
        std::vector<std::array<int, 3>> tris;
        readMeshGeometry(ox, oy, oz, tris);
        lengths.assign(4 * tris.size(), 0.f);
        nx.assign(lengths.size(), 0.f);
        ny.assign(lengths.size(), 0.f);
        for (size_t t = 0; t < tris.size(); ++t)
            for (size_t k = 0; k < 3; ++k) {
                const size_t a = size_t(tris[t][k]), b = size_t(tris[t][(k + 1) % 3]);
                const double dx = ox[b] - ox[a], dy = oy[b] - oy[a], length = std::hypot(dx, dy);
                lengths[4 * t + k] = float(length);
                nx[4 * t + k] = float(dy / length);
                ny[4 * t + k] = float(-dx / length);
            }
        return true;
    }
    /** @brief Zero flux on every edge record. @return Always true. */
    bool readEdgeFluxAt(int, std::vector<float> &flux) override
    {
        flux.assign(4 * size_t(triangleCount()), 0.f);
        return true;
    }
};

// A 360-by-360 grid of unit squares (259,200 cells, above the fast-surface threshold) on a flat
// bed. Depth grows smoothly eastward with a north-south wave, so filled contours form wide bands
// at screen scale; the westernmost 20 columns are dry (a waterline).
class LargeGridSource : public VfrSource
{
public:
    static constexpr int kSide = 360;
    LargeGridSource()
    {
        x.clear();
        y.clear();
        for (int j = 0; j <= kSide; ++j)
            for (int i = 0; i <= kSide; ++i) {
                x.push_back(i);
                y.push_back(j);
            }
        z.assign(x.size(), 0.);
        frames = {std::vector<float>(size_t(2 * kSide * kSide), 0.f)};
        for (int j = 0; j < kSide; ++j)
            for (int i = 20; i < kSide; ++i) {
                const float d = float(.05 + .6 * (i + .5) / kSide *
                                                (.6 + .4 * std::sin((j + .5) / 30.)));
                const size_t c = size_t(2 * (j * kSide + i));
                frames[0][c] = frames[0][c + 1] = d;
            }
    }
    int triangleCount() const override { return 2 * kSide * kSide; }
    bool readMeshGeometry(std::vector<double> &ox, std::vector<double> &oy, std::vector<double> &oz,
                          std::vector<std::array<int, 3>> &tris) override
    {
        ox = x;
        oy = y;
        oz = z;
        tris.clear();
        for (int j = 0; j < kSide; ++j)
            for (int i = 0; i < kSide; ++i) {
                const int a = j * (kSide + 1) + i, b = a + 1, c = a + kSide + 2, d = a + kSide + 1;
                tris.push_back({a, b, c});
                tris.push_back({a, c, d});
            }
        return true;
    }
};

class FlowVfrSource : public VfrSource
{
public:
    float speed = 1.0f;
    /**
     * @brief Replace edge arrays with outward normals for two stride-four triangle records.
     * @param[out] lengths Eight edge lengths in stored meters, including zero padding at slots
     * three and seven.
     * @param[out] nx Eight dimensionless outward x-normal components; padding is zero.
     * @param[out] ny Eight dimensionless outward y-normal components; padding is zero.
     * @return Always true; actual triangle edges occupy the first three slots of each four-entry
     * record.
     */
    bool readEdgeGeometry(std::vector<float> &lengths, std::vector<float> &nx,
                          std::vector<float> &ny) override
    {
        const float diagonal = std::sqrt(2.0f), n = 1.0f / diagonal;
        lengths = {1, diagonal, 1, 0, 1, 1, diagonal, 0};
        nx = {0, n, -1, 0, 1, 0, -n, 0};
        ny = {-1, n, 0, 0, 0, 1, -n, 0};
        return true;
    }
    /**
     * @brief Replace stride-four edge fluxes with a spatially uniform x-directed RT0 field.
     * @param[out] flux Eight values length*nx*speed in cubic meters per second; padding is zero
     * and reversing speed reverses flow.
     * @return Always true. The unnamed time argument is ignored, so this spatial field is
     * identical at every requested time.
     */
    bool readEdgeFluxAt(int, std::vector<float> &flux) override
    {
        std::vector<float> length, nx, ny;
        readEdgeGeometry(length, nx, ny);
        flux.resize(length.size());
        for (size_t i = 0; i < flux.size(); ++i)
            flux[i] = length[i] * nx[i] * speed;
        return true;
    }
};

// Shallow sheet flowing down ten sloping triangles. Horizontal per-cell VFR
// leaves disconnected low-corner wedges despite flow across every cell edge.
class FlowingSlopeSource : public IMesh2DSource
{
public:
    bool fluxEnabled = true;
    std::vector<float> frames{0.04f, 0.08f, 0.12f};
    /**
     * @brief Report vertices on the six two-point cross sections.
     * @return Twelve vertices.
     */
    int vertexCount() const override { return 12; }
    /**
     * @brief Report cells on the five split strips.
     * @return Ten triangular cells.
     */
    int triangleCount() const override { return 10; }
    /**
     * @brief Count editable uniform-depth frames for the flowing sheet.
     * @return frames.size() converted to int.
     */
    int timeCount() const override { return int(frames.size()); }
    /**
     * @brief Replace geometry with ten triangles on a gently descending 50-by-10 meter strip.
     * @param[out] x Twelve x coordinates in meters, increasing by ten per cross section.
     * @param[out] y Twelve y coordinates alternating zero and ten meters.
     * @param[out] z Twelve bed elevations in meters, decreasing from 27 by 0.7 per cross
     * section.
     * @param[out] tris Ten zero-based triangles, two per strip in deterministic order.
     * @return Always true; clears all outputs before appending the fixture geometry.
     */
    bool readMeshGeometry(std::vector<double> &x, std::vector<double> &y, std::vector<double> &z,
                          std::vector<std::array<int, 3>> &tris) override
    {
        x.clear();
        y.clear();
        z.clear();
        tris.clear();
        for (int j = 0; j <= 5; ++j)
            for (int k = 0; k < 2; ++k) {
                x.push_back(10 * j);
                y.push_back(10 * k);
                z.push_back(27 - 0.7 * j);
            }
        for (int j = 0; j < 5; ++j) {
            tris.push_back({2 * j, 2 * j + 2, 2 * j + 3});
            tris.push_back({2 * j, 2 * j + 3, 2 * j + 1});
        }
        return true;
    }
    /**
     * @brief Expand one flowing-sheet depth to all ten cells.
     * @param[in] t Zero-based nonnegative frame index below timeCount().
     * @param[out] d Ten copies of frames[t] in meters on success, unchanged for an invalid
     * index.
     * @return True for an existing frame, false otherwise.
     */
    bool readDepthsAt(int t, std::vector<float> &d) override
    {
        if (t < 0 || t >= timeCount())
            return false;
        d.assign(10, frames[size_t(t)]);
        return true;
    }
    /**
     * @brief Supply a fixed through-flow stencil when flux is enabled.
     * @param[in] t Zero-based nonnegative index below timeCount(); validates availability but
     * does not vary the stencil.
     * @param[out] q Forty stride-four edge-flux entries in cubic meters per second for ten triangles; selected real edges
     * contain +/-1 and other entries, including padding, are zero. Unchanged on failure.
     * @return False when fluxEnabled is false or t is out of range; true after replacing q
     * otherwise.
     */
    bool readEdgeFluxAt(int t, std::vector<float> &q) override
    {
        if (!fluxEnabled || t < 0 || t >= timeCount())
            return false;
        q.assign(40, 0);
        for (int c = 0; c < 10; c += 2) {
            q[4 * c] = 1;
            q[4 * c + 1] = -1;
            q[4 * (c + 1) + 1] = -1;
            q[4 * (c + 1) + 2] = 1;
        }
        return true;
    }
    /**
     * @brief Derive one-second flowing-sheet timestamps without frame validation.
     * @param[in] t Unchecked second offset from midnight on 1 January 2026.
     * @return Base QDateTime plus t seconds, using its default Qt time specification.
     */
    QDateTime simTimeAt(int t) const override
    {
        return QDateTime(QDate(2026, 1, 1), QTime(0, 0)).addSecs(t);
    }
};

// 3D 10M open (2026-12-22): a small saved run of the 3D view's fixtures (6 frames, EPSG:25832).
std::unique_ptr<HDF5Mesh2DSource> openSavedRun(const QString &folder)
{
    auto file = std::make_unique<HDF5Mesh2DSource>();
    const QString path = QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
                             .filePath(folder + QStringLiteral("/mesh2d.2d.h5"));
    if (!file->open(path))
        return nullptr;
    return file;
}

// 3D 10M open (2026-12-23): globe3d_mesh_regional with its last frame's depths set to 0, so its
// peak (frame 4) is not the frame an untuned open shows (the last, 5). Written to tests/output.
QString peakBeforeTheLastRun()
{
    const QDir dir(QFileInfo(QString::fromUtf8(__FILE__))
                       .absoluteDir()
                       .absoluteFilePath(QStringLiteral("../output/2dresults_peak_tune")));
    if (!dir.mkpath(QStringLiteral(".")))
        return {};
    const QString path = dir.filePath(QStringLiteral("mesh2d.2d.h5"));
    QFile::remove(path);
    if (!QFile::copy(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
                         .filePath(QStringLiteral("globe3d_mesh_regional/mesh2d.2d.h5")),
                     path))
        return {};
    const openswmmvis::io::Hdf5Lock lock(openswmmvis::io::hdf5Mutex());
    bool ok = false;
    const hid_t file = H5Fopen(path.toUtf8().constData(), H5F_ACC_RDWR, H5P_DEFAULT);
    if (file >= 0) {
        const hid_t depth = H5Dopen2(file, "Mesh2_face_depth", H5P_DEFAULT);
        if (depth >= 0) {
            const hid_t space = H5Dget_space(depth);
            hsize_t dims[2] = {0, 0};
            if (space >= 0 && H5Sget_simple_extent_ndims(space) == 2 &&
                H5Sget_simple_extent_dims(space, dims, nullptr) == 2 && dims[0] == 6) {
                const hsize_t start[2] = {5, 0}, count[2] = {1, dims[1]};
                const hid_t row = H5Screate_simple(1, &dims[1], nullptr);
                const std::vector<float> zeros(dims[1], 0.0f);
                ok = H5Sselect_hyperslab(space, H5S_SELECT_SET, start, nullptr, count, nullptr) >=
                         0 &&
                     H5Dwrite(depth, H5T_NATIVE_FLOAT, row, space, H5P_DEFAULT, zeros.data()) >= 0;
                H5Sclose(row);
            }
            if (space >= 0)
                H5Sclose(space);
            H5Dclose(depth);
        }
        ok = H5Fclose(file) >= 0 && ok;
    }
    return ok ? path : QString();
}

// D5-O1 (2026-12-23): saved runs for the topology hand-over, written to tests/output.
enum class HandOverRun { Triangles, DegenerateTriangle, NonFiniteVertex, Quads };
QString handOverRun(HandOverRun kind)
{
    const QDir dir(QFileInfo(QString::fromUtf8(__FILE__))
                       .absoluteDir()
                       .absoluteFilePath(QStringLiteral("../output/2dresults_hand_over")));
    if (!dir.mkpath(QStringLiteral(".")))
        return {};
    if (kind == HandOverRun::Quads) { // 12 x 10 quads on a bumpy bed, 3 frames
        // Under the app's HDF5 lock: a worker of an earlier source may be reading.
        const openswmmvis::io::Hdf5Lock lock(openswmmvis::io::hdf5Mutex());
        return particletrace_fixture::writeResults(dir.path(), QStringLiteral("quads.2d.h5"), 12,
                                                   10, QPointF(0.5, 0.0), 3, 60.0, true, QPointF(),
                                                   0.0, 1.0, 0.3)
            .path;
    }
    const QString name = kind == HandOverRun::Triangles            ? QStringLiteral("triangles")
                         : kind == HandOverRun::DegenerateTriangle ? QStringLiteral("degenerate")
                                                                   : QStringLiteral("nonfinite");
    const QString path = dir.filePath(name + QStringLiteral(".2d.h5"));
    QFile::remove(path);
    if (!QFile::copy(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
                         .filePath(QStringLiteral("globe3d_mesh/mesh2d.2d.h5")),
                     path))
        return {};
    if (kind == HandOverRun::Triangles)
        return path;
    // A degenerate triangle: vertex 1 moved onto vertex 0 (cell 0 is 0, 1, 22: two of its
    // corners in one place, so the layer collapses it by its area). A non-finite vertex:
    // vertex 0's x NaN.
    const openswmmvis::io::Hdf5Lock lock(openswmmvis::io::hdf5Mutex());
    bool ok = false;
    const hid_t file = H5Fopen(path.toUtf8().constData(), H5F_ACC_RDWR, H5P_DEFAULT);
    if (file >= 0) {
        const hid_t ds = H5Dopen2(file, "Mesh2_node_x", H5P_DEFAULT);
        if (ds >= 0) {
            const hid_t space = H5Dget_space(ds);
            hsize_t n = 0;
            if (H5Sget_simple_extent_dims(space, &n, nullptr) == 1 && n > 1) {
                std::vector<double> x(n);
                if (H5Dread(ds, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, x.data()) >= 0) {
                    if (kind == HandOverRun::DegenerateTriangle)
                        x[1] = x[0]; // y already equal (6100000)
                    else
                        x[0] = std::numeric_limits<double>::quiet_NaN();
                    ok = H5Dwrite(ds, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, x.data()) >=
                         0;
                }
            }
            H5Sclose(space);
            H5Dclose(ds);
        }
        ok = H5Fclose(file) >= 0 && ok;
    }
    return ok ? path : QString();
}

// D5-O3 (2026-12-24): 320 x 240 unit quads (76,800 cells, 77,441 vertices: each of the scene build's loops spans
// several blocks of 65,536) at integer coordinates; every seventh cell a triangle (its fourth vertex dropped);
// with \p collapsed, cell 70,000 a zero-area triangle along its row (collapsed, in the second block); the bed
// 10 m plus multiples of 1/8 m. No libm in its values. Written to tests/output. The scene build leaves the
// collapsed triangle out of both grids (C-5).
QString largeMixedRun(bool collapsed)
{
    const QDir dir(QFileInfo(QString::fromUtf8(__FILE__))
                       .absoluteDir()
                       .absoluteFilePath(QStringLiteral("../output/2dresults_scene_digests")));
    if (!dir.mkpath(QStringLiteral(".")))
        return {};
    constexpr int nx = 320, ny = 240;
    // Under the app's HDF5 lock: a worker of an earlier source may be reading.
    const openswmmvis::io::Hdf5Lock lock(openswmmvis::io::hdf5Mutex());
    const QString path =
        particletrace_fixture::writeResults(
            dir.path(), collapsed ? QStringLiteral("mixed.2d.h5") : QStringLiteral("valid.2d.h5"),
            nx, ny, QPointF(0.5, 0.0), 2, 60.0, false, QPointF(500000.0, 6100000.0))
            .path;
    std::vector<double> z;
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i <= nx; ++i)
            z.push_back(10.0 + ((7 * i + 13 * j) % 11) / 8.0);
    const auto id = [](int i, int j) { return j * (nx + 1) + i; };
    std::vector<int> nodes;
    std::vector<signed char> count;
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const int c = j * nx + i;
            if (collapsed && c == 70000) { // three vertices of its row
                nodes.insert(nodes.end(), {id(i, j), id(i + 1, j), id(i + 2, j), -1});
                count.push_back(3);
            } else if (c % 7 == 0) {
                nodes.insert(nodes.end(), {id(i, j), id(i + 1, j), id(i + 1, j + 1), -1});
                count.push_back(3);
            } else {
                nodes.insert(nodes.end(), {id(i, j), id(i + 1, j), id(i + 1, j + 1), id(i, j + 1)});
                count.push_back(4);
            }
        }
    bool ok = false;
    const hid_t file = H5Fopen(path.toUtf8().constData(), H5F_ACC_RDWR, H5P_DEFAULT);
    if (file >= 0) {
        const auto rewrite = [file](const char *name, hid_t type, const void *values) {
            const hid_t ds = H5Dopen2(file, name, H5P_DEFAULT);
            const bool done =
                ds >= 0 && H5Dwrite(ds, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, values) >= 0;
            if (ds >= 0)
                H5Dclose(ds);
            return done;
        };
        ok = rewrite("Mesh2_node_z", H5T_NATIVE_DOUBLE, z.data()) &&
             rewrite("Mesh2_face_nodes", H5T_NATIVE_INT, nodes.data()) &&
             rewrite("Mesh2_face_nv", H5T_NATIVE_SCHAR, count.data());
        ok = H5Fclose(file) >= 0 && ok;
    }
    return ok ? path : QString();
}

// D5-O3 (2026-12-24): the scene build's fixtures, by the name their digests are recorded under.
enum class SceneRun { DegenerateTriangle, NonFiniteVertex, LargeMixed, LargeValid };
QString sceneRunName(SceneRun kind)
{
    return kind == SceneRun::DegenerateTriangle ? QStringLiteral("triangles, one degenerate")
           : kind == SceneRun::NonFiniteVertex  ? QStringLiteral("a non-finite vertex")
           : kind == SceneRun::LargeMixed       ? QStringLiteral("large, mixed")
                                                : QStringLiteral("large, all valid");
}
QString sceneRun(SceneRun kind)
{
    return kind == SceneRun::DegenerateTriangle ? handOverRun(HandOverRun::DegenerateTriangle)
           : kind == SceneRun::NonFiniteVertex  ? handOverRun(HandOverRun::NonFiniteVertex)
                                                : largeMixedRun(kind == SceneRun::LargeMixed);
}

// D5-O3 (2026-12-24): a SHA-256 over little-endian bytes, doubles and floats by their bits.
class ProductDigest
{
public:
    void add(double v) { addBits(std::bit_cast<quint64>(v)); }
    void add(float v) { addBits(std::bit_cast<quint32>(v)); }
    void add(int v) { addBits(quint32(v)); }
    void add(const QPointF &p)
    {
        add(p.x());
        add(p.y());
    }
    void add(const QRectF &r)
    {
        add(r.left());
        add(r.top());
        add(r.right());
        add(r.bottom());
    }
    [[nodiscard]] QString hex() const { return QString::fromLatin1(hash_.result().toHex()); }

private:
    template <class T> void addBits(T bits)
    {
        const T little = qToLittleEndian(bits);
        hash_.addData(QByteArrayView(reinterpret_cast<const char *>(&little), sizeof little));
    }
    QCryptographicHash hash_{QCryptographicHash::Sha256};
};

// D5-O3 (2026-12-24): the scene build's file path and recorded digests.
QString sceneDigestsPath()
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
        .filePath(QStringLiteral("scene_build_digests.json"));
}
QJsonObject readSceneDigests(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

// Counts the frame reads made through the layer's own source, on the GUI thread. The scene build
// and the surface fits read the file with readers of their own.
class CountedSavedRun : public HDF5Mesh2DSource
{
public:
    int depthReads = 0, fluxReads = 0;
    bool readDepthsAt(int t, std::vector<float> &depths) override
    {
        ++depthReads;
        return HDF5Mesh2DSource::readDepthsAt(t, depths);
    }
    bool readEdgeFluxAt(int t, std::vector<float> &flux) override
    {
        ++fluxReads;
        return HDF5Mesh2DSource::readEdgeFluxAt(t, flux);
    }
};

} // namespace

class Test2DResultsVizFixes : public QObject
{
    Q_OBJECT
private slots:
    /**
     * @brief Verify cell-volume reconstruction yields the exact sloping-cell signed corners,
     * clips dry uphill queries, and leaves a dry neighboring cell without surface.
     *
     * @details The
     * deliberately incompatible 100-meter node field must not determine maximum depth.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void cellVfrKeepsDryNeighborsDry();
    /**
     * @brief Verify mixed-cell profile stations equal the layer's reconstructed signed field and
     * one-frame maximum, vary continuously within cells, and agree across the shared wet edge.
     *
     * @details Optionally writes profile-continuous-surface.png into the existing
     * VFR_TEST_ARTIFACTS
     * directory.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void smoothProfilesAndContoursShareOneSurface();
    /**
     * @brief Verify the reconstructed historical maximum dominates every finite sampled frame at
     * triangle centroids, then replace a stored frame with a lower peak and require the affected
     * maximum to decrease without reducing the other cell's peak.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void smoothMaximumContainsEveryFrame();
    /**
     * @brief Check smooth/flat contour bands and smooth/cell fills have the analytical clipped
     * wet area and uphill shoreline.
     *
     * @details Replacing depth at the same timestamp must shrink coverage;
     * an enabled asynchronous contour worker must retain the complete previous shoreline until
     * the replacement is ready.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void mapFillsStopAtExactShoreline();
    /**
     * @brief Cycle partial-wet, all-dry and both-wet frames and verify the displayed revision
     * follows the layer, retained water triangles track visible cells, and direct fills retain
     * no duplicate water-attribute snapshot.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void waterSnapshotTracksWetArea();
    /**
     * @brief Verify repeated synchronization, selecting the already-current frame and panning
     * the map preserve the initialized scene-node ordering without increasing its mutation
     * counter.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void unchangedSyncKeepsSceneOrder();
    /**
     * @brief Build 60,000 synthetic display triangles and verify indexed direct-fill chunks
     * preserve every primitive's position, alternating color and total area with at most 65,532
     * stored vertices per geometry.
     *
     * @details Panning to a small extent must cull geometry and returning
     * must recover the complete result.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void largeDirectFillKeepsPrimitiveChunks();
    /**
     * @brief Exercise worker handoff across fast frame replacement, panning, dry/re-wet
     * transitions, style changes and a layer switch.
     *
     * @details Fills and lines must publish complete
     * matching revisions, keep the prior frame while pending, reject obsolete work and settle
     * capture without extra completions. Skips unless OPENSWMM_QSG_ASYNC_CONTOURS equals one.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void contourAnimationPublishesCompleteFrames();
    /**
     * @brief Cycle direct-only, contour-only and companion-fill modes through dry and wet
     * frames, drain pending capture and compare reused vertex/index bytes with an independently
     * initialized renderer.
     *
     * @details Verify water-attribute snapshots exist only when companion geometry
     * needs them.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void contourSnapshotsSurviveStyleAndFrameChanges();
    /**
     * @brief Verify large-mesh contour synchronization defers publication to the background
     * worker, eventually shows replacements, rejects superseded viewport coverage, recomputes
     * newly exposed regions, handles style edits and clears all-dry geometry.
     *
     * @details Uses at least
     * 60,000 synthetic triangles, configurable by OPENSWMM_RENDER_TEST_TRIANGLES, and skips when
     * async contours are explicitly disabled. Optional OPENSWMM_RENDER_TEST_OVERVIEW=1 measures
     * whole-domain publication; timing is logged without a performance threshold.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void largeContoursNeverMarchDuringSync();
    /**
     * @brief Verify global automatic quantile samples, class edges and maximum remain stable
     * across playback and bound every finite corner.
     *
     * @details Per-frame auto-stretch must change samples,
     * while a user-specified maximum of seven remains fixed.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void depthClassificationRemainsStableDuringPlayback();
    /**
     * @brief Render smooth and flat CPU contour bands into transparent images and require wet
     * pixels only below the analytical shoreline and outside the dry neighbor.
     *
     * @details Optionally writes
     * map-smooth-bands.png and map-flat-bands.png into VFR_TEST_ARTIFACTS, then depopulates the
     * scene.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void cpuContoursStopAtExactShoreline();
    /**
     * @brief Compare coarse and very fine profile spacing against exact cell intersections,
     * requiring identical stations and the analytical shoreline.
     *
     * @details Check off-mesh endpoints retain
     * chainage with NaN ground, shared-edge paths choose the same cell in both directions, and
     * reversed paths retain bed elevations.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void exactProfileIgnoresStationSpacing();
    /**
     * @brief Sample the shared diagonal in both directions, retain both incident triangle
     * references, and query unchanged stations as either side wets or both dry.
     *
     * @details Wet samples must
     * preserve the 1.5-meter lake stage and remain within their historical maximum; all-dry
     * queries return NaN.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void boundaryProfileKeepsWetSideAcrossFrames();
    /**
     * @brief Compare flat and smooth CPU/QSG contour clipping for manual class breaks and custom
     * ranges.
     *
     * @details Values below the range minimum are hidden, high values saturate to their class
     * color and physical dry terrain remains hidden; QSG area must match the analytical scalar
     * clip. Optionally saves two saturated contour images in SWMMVIS_SHORELINE_ARTIFACT_DIR.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void contourRangesSaturateCpuAndQsg();
    /**
     * @brief Verify smooth and cell-valued direct QSG fills clip at custom minimum depth while
     * values above the maximum saturate to premultiplied red.
     *
     * @details Compare total and fully saturated
     * triangle area with analytical shoreline integrals for three minimum depths.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void directFillRangesClipAndSaturateQsg();
    /**
     * @brief Lower an existing stored frame and verify per-cell maxima decrease, refresh
     * advances the frame revision, and appending a new frame updates only cells whose peaks
     * grow.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void latestFrameReplacementCanReduceEnvelope();
    /**
     * @brief Verify the two-triangle square stores five unique undirected wireframe edges,
     * including one shared diagonal, instead of six per-cell edges.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void edgesAreDeduplicated();
    // 3D 10M open (2026-12-22): the wireframe's order and directions
    void theWireframeIsFiledInCellOrderByTheFirstWriter();
    // Scalability S5b (2026-12-12): a worker reading the geometry holds it
    void aGeometryChangeWaitsForAHeldReader();
    // 3D 10M open (2026-12-22): a saved run's scene is built off the GUI thread
    void aSavedRunOpensOffTheGuiThreadAsTheSyncOpenDoes();
    void aFrameAskedForWhileTheSceneBuildsIsTheOneShown();
    void aBuildOvertakenWhileItRunsIsDropped();
    void aCrsChangeWhileTheSceneBuildsRebuildsInTheNewCrs();
    void aWorkerOpenFitsItsFirstFrameOnTheWorker();
    // 3D 10M open (2026-12-23): the open's peak tune is found by the scene build, and the open's
    // questions are answered without waiting for a worker's HDF5 read
    void anOpenTunesToItsPeakOnTheWorkerAsTheSyncOpenDoes();
    void aMaxDepthSetWhileTheSceneBuildsBeatsThePeakTune();
    void aFrameAskedWhileTheSceneBuildsBeatsThePeakFrame();
    void aSavedRunAnswersTheOpenWithoutWaitingForAWorker();
    void aTuneIsForOneOpenOnly();
    // 3D 10M open (D5-O1, 2026-12-23): a worker open hands the 3D view its topology
    void aSavedRunHandsThe3DViewItsTopologyBeforeItsAdoption_data();
    void aSavedRunHandsThe3DViewItsTopologyBeforeItsAdoption();
    void aSavedRunHandsOverNoTopologyUnaskedOrWithoutItsScene();
    void aSourceReplacedWhileItBuildsHandsOverOnlyTheNewOnes();
    // C-6 M1 (2026-12-24): a built scene is allocated at the size it holds
    void aBuiltSceneTakesTheMemoryItUses();
    // C-6 D1 (2026-12-24): the wireframe's edges are filed when first asked
    void aBuiltSceneFilesNoWireframeUntilAsked_data();
    void aBuiltSceneFilesNoWireframeUntilAsked();
    void aMapDrawFilesTheWireframeOnlyWhenItShows();
    // C-6 D1b (2026-12-24): a new scene rekeys the wireframe; a closed source keeps none
    void aWireframeRedrawnOverANewSceneDrawsItsEdges();
    void aClosedSourceKeepsNoWireframe();
    // C-6 D2c (2026-12-24): a scene triangle computes its centroid where it is read
    void aSceneTriangleHoldsNoCentroid();
    // D5-O3 (2026-12-24): the scene build spread over the pool builds what the serial build built
    void aSavedRunsSceneIsTheOneTheSerialBuildMade_data();
    void aSavedRunsSceneIsTheOneTheSerialBuildMade();
    // C-5 (2026-12-24): a triangle the scene build skips stays out of both grids
    void aSkippedTriangleKeepsTheGridsOnTheMesh_data();
    void aSkippedTriangleKeepsTheGridsOnTheMesh();
    /**
     * @brief Verify seeking a live source to an earlier timestamp clears follow-live and
     * subsequent time-range refresh preserves the user-selected frame.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void liveScrubHoldsFrame();
    /**
     * @brief Verify seeking to an older live frame disables follow-live, then seeking to the
     * latest available frame re-enables it and selects that frame.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void liveSeekToLastReArmsFollow();
    /**
     * @brief Verify the interpolated animated depth at a wet interior point in the all-cells
     * peak frame matches the reconstructed per-vertex historical envelope within 1e-4 meters.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void maxDepthMatchesAnimatedAtPeak();
    /**
     * @brief Verify a source lacking edge flux yields false velocity queries both inside and
     * outside the mesh, and resets the interior query's prefilled output components to zero.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void velocityFalseWithoutFlux();
    /**
     * @brief Verify declared stored-meter coordinates with a 0.3048 meters-per-model-unit factor
     * produce an extent of 1/0.3048 model units on each axis.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void declaredMetreFactorScalesToModelUnits();
    /**
     * @brief Verify a declared metric CRS with factor one preserves both unit-square extent
     * dimensions exactly.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void metricModelIsUnscaled();
    /**
     * @brief Verify an undeclared stored-meter source uses the caller's 0.3048 coordinate
     * fallback and expands the unit-square width to model feet.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void undeclaredSourceUsesCallerFallback();
    /**
     * @brief Verify an undeclared source without a caller fallback preserves both stored
     * coordinate dimensions exactly rather than guessing a CRS conversion.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void undeclaredSourceDefaultsToNoScaling();
    /**
     * @brief Verify mixed-cell triangulation maps two quad display triangles back to one cell,
     * preserves raw cell depths for picking, deduplicates true boundary edges without a quad
     * diagonal, uses the expected shared-edge reconstruction weight and returns each
     * rectangle-selected cell once.
     * @details Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void mixedMeshQuadRendersAsFanOfItsCell();
    /**
     * @brief Verify thin-film visibility and reconstructed maxima respond to dry/film thresholds
     * without changing stored cell depths.
     *
     * @details Showing films restores their surfaces, while shallow
     * cell means on a slope retain genuine partial pools and unit-correct profiles. Non-finite
     * depths classify invalid and negative/zero finite depths classify dry.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void thinFilmPolicyPreservesRawWaterAndPartialPools();
    /**
     * @brief Exercise the style panel's model/user film threshold controls, policy JSON
     * round-trip and rejection of malformed policy input.
     *
     * @details Verify dialog cancellation restores
     * the previous policy without undo entries, while acceptance creates one undoable/redoable
     * change.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void thinFilmSettingsRoundTrip();
    /**
     * @brief Verify changing the film threshold hides/reveals thin water consistently in CPU
     * contour pixels, QSG contour/direct-fill geometry and profile samples.
     *
     * @details If async contours
     * are enabled, an older pending result must not restore hidden geometry under the new
     * policy.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void thinFilmVisibilityCpuQsgAndPendingFrames();
    /**
     * @brief Compare all saved and streamed cell states at road-culvert frame 70 under a
     * 0.005-meter film policy, requiring hidden films, retained partial pools and unchanged
     * source depths.
     *
     * @details Skips without VFR_TEST_ROAD_CULVERT; optional VFR_TEST_ARTIFACTS writes a
     * state report and shown/hidden profile/map PNGs into the existing directory.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void thinFilmSavedAndLiveParity();
    /**
     * @brief Verify flux-aware reconstruction makes a flowing sheet continuous across profile
     * stations, contour corners and stored/live replay in meter and foot coordinate systems.
     *
     * @details Flux removal at the same time must invalidate the moving fit, restored flux
     * restores it,
     * lower historical depth reduces the envelope and thin-film policy controls visibility.
     * Optional VFR_TEST_ARTIFACTS writes before/after profile images.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void flowingSlopeProfilesContoursAndHistory();
    /**
     * @brief Compare preserved Bellinge HDF5 output with a live source seeded from the last
     * depth/flux frame, including exact corner parity, shared wet-edge continuity, repeat seeks
     * and raw-depth preservation.
     *
     * @details Skips without VFR_TEST_BELLINGE. Optional VFR_TEST_ARTIFACTS
     * writes CPU map/profile images; VFR_TEST_GPU=1 additionally opens a QQuickWindow and saves
     * GPU grabs, including whole-mesh coverage.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void bellingeNeighborhoodSavedLiveAndRendering();
    /**
     * @brief Record cold/warm envelope, profile construction/station refresh, contour marching,
     * source reads and frame-change timings for preserved Bellinge output without imposing speed
     * thresholds.
     *
     * @details Skips unless VFR_TEST_BELLINGE and VFR_PERF_OUT are set; opens layer-perf.csv
     * in the existing output directory with truncating write semantics.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void bellingePerfBaseline();
    /**
     * @brief Compare asynchronous and synchronous fitted corners, cell display states and
     * interpolated depths through forward/backward seeks with both a 64-MiB cache and caching
     * disabled.
     *
     * @details Await publication before comparing; revisiting a cached frame must publish
     * immediately without another fit.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void surfaceWorkerMatchesSynchronousFit();
    /**
     * @brief Verify rapid surface requests keep the previous display until publication, coalesce
     * the waiting middle frame, publish increasing requested indices and perform only the
     * first/latest fits.
     *
     * @details Returning to the displayed frame must withdraw an in-flight replacement
     * without another time-change signal.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void surfaceWorkerPublishesInRequestOrder();
    /**
     * @brief Verify station-only profile construction neither fits history nor supplies maxima,
     * then explicitly request an asynchronous envelope and compare corner fields/profile maxima
     * with the synchronous path.
     *
     * @details Repeating a completed request is immediate and fits nothing; a
     * film-policy change invalidates and rebuilds history consistently.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void surfaceWorkerEnvelopeAndStations();
    /**
     * @brief Disable frame caching and verify playback retains no auxiliary history, uses less
     * visibility memory than synchronous fitting and reuses stable scratch storage without stale
     * velocity data.
     *
     * @details Explicitly requested history must survive later frame publication; policy
     * changes during a pending fit must classify the displayed water using the new threshold and
     * eventually match synchronous results.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void surfaceWorkerRetainsOnlyRequestedHistory();
    /**
     * @brief Push five closely spaced live depth/flux frames under a 400-ms minimum fit interval
     * and await the latest publication.
     *
     * @details Require at most three additional fits and final corner
     * depths of 0.09 meters, proving live fitting coalesces ticks without losing the newest
     * frame.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void surfaceWorkerLimitsLiveFits();
    /**
     * @brief Replay all preserved Bellinge frames through synchronous and asynchronous layers,
     * compare exact fitted corners, verify cached seeks require no extra fit and compare
     * explicitly requested envelope/profile maxima.
     *
     * @details Skips without VFR_TEST_BELLINGE; optional
     * VFR_PERF_OUT truncates worker-latency.csv to record request, publication, cache and
     * envelope timings without speed thresholds. Worker waits permit up to 120 seconds per frame
     * and 240 seconds for the envelope.
     * Qt Test invokes this no-argument slot on the GUI thread; assertion failures are
     * reported through the test framework.
     */
    void bellingeWorkerEqualityAndLatency();
    /**
     * @brief Time 2D depth animation on a large saved result, display pass by display pass.
     *
     * @details Skips unless VFR_LARGE_MESH names a .2d.h5 (for example one written by
     * tests/tools/make_synthetic_2d_results_h5.py) and VFR_PERF_OUT a reviewable directory.
     * Writes large-mesh-animation.csv with, per pass and frame: GUI-thread request call,
     * request-to-published wall time, the layer's worker read/fit and GUI publish times, the
     * longest GUI-thread stall while waiting, and renderer synchronization before and after the
     * background contour job, at full extent in a 1600x1000 view. No speed thresholds; waits
     * allow 10 minutes per frame.
     */
    void largeMeshAnimationBaseline();
    /**
     * @brief Require a zoomed-out view of a mesh above 250,000 cells to show the fast
     * vertex-averaged surface: one depth per shared vertex (the fitted surface keeps
     * cell-owned corners), bounded by the incident wet depths, and dry cells undrawn.
     */
    void largeMeshesShowTheFastVertexSurface();
    /**
     * @brief Require the fast surface spread over the thread pool to equal the one-thread result
     * bit for bit, as installed on the display triangles (corner and cell depths): its per-cell
     * and per-triangle blocks write disjoint elements, and the shared vertex scatters stay serial.
     */
    void fastVertexSurfaceIsIndependentOfThreadCount();
    /**
     * @brief Require the fast surface's compact corner depths (fastSceneCorners, read by the
     * renderer's per-frame passes) to equal the display triangles' corners bit for bit once
     * those are synchronized after each publish, including frames that hand their buffers over
     * as a 6M frame does, to vanish with the source, and to be absent from a synchronous
     * layer's fitted surface. Also require a later frame's deepest cell, found on the worker, to
     * grow the automatic depth range past every vertex average.
     */
    void fastSurfaceKeepsCompactCornerDepths();
    /**
     * @brief Require a fast publish to leave the triangle records untouched while every reader
     * sees the published frame: native streak capture, point query, profile, the renderer's
     * flat cell fill, the CPU painter (which synchronizes the records), and the records
     * themselves once the compact copy is dropped.
     */
    void fastPublishLeavesTriangleRecordsToReaders();
    /**
     * @brief Require depth contours of the fast surface to be drawn on the GPU: filled contours,
     * isolines without labels and classified smooth fills each take one sync with no contour
     * job, ScalarBandMaterial nodes index exactly the wet triangles with their shared corner
     * depths, and no CPU geometry is left. OPENSWMM_QSG_GPU_BANDS=0 restores marched bands and
     * isolines; a continuous smooth fill stays on the CPU path.
     */
    void fastSurfaceBandsClassifyOnTheGpu();
    /**
     * @brief Require the fast-surface passes to share one wet-triangle scan without changing what
     * each draws: classified fill, filled contours and isolines shown together give exactly the
     * geometry each gives alone; the geometry of every pass is identical with one or several pool
     * threads; and filled contours read from a marched frame's snapshot (labeled isolines at mid
     * zoom) equal those of an immediate frame.
     */
    void fastSurfacePassesShareOneScan();
    /**
     * @brief Opt-in (VFR_TEST_GPU=1, a real window): GPU contours of the fast surface look like
     * the marched ones of the same frame. Bands: at most 2% of colored pixels may differ by more
     * than 24 levels in a channel (rasterization along band edges). Isolines: at least 95% of
     * either image's line pixels have a line pixel of the other within one pixel. Saves the
     * images to VFR_TEST_ARTIFACTS or tests/output/gpu_bands_2026-11-12.
     */
    void gpuBandsMatchMarchedBandsOnScreen();

private:
    // D5-O3 (2026-12-24): one digest per product of the layer's scene build (installScene_'s list and the
    // validated cells). Counts lead each list, so an empty product differs from a missing one.
    static QMap<QString, QString> sceneDigests(const SWMM2DResultsLayer &layer);
};

void Test2DResultsVizFixes::bellingeNeighborhoodSavedLiveAndRendering()
{
    const QString path = qEnvironmentVariable("VFR_TEST_BELLINGE");
    if (path.isEmpty())
        QSKIP("Set VFR_TEST_BELLINGE to the preserved partial output");
    const QString dir = qEnvironmentVariable("VFR_TEST_ARTIFACTS");
    auto file = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(file->open(path));
    std::vector<double> x, y, z;
    std::vector<std::array<int, 4>> cells;
    QVERIFY(file->readCells(x, y, z, cells));
    QVERIFY(cells.size() > 40000);
    const int last = file->timeCount() - 1;
    QVERIFY(last >= 11);
    std::vector<float> depths, flux;
    QVERIFY(file->readDepthsAt(last, depths));
    QVERIFY(file->readEdgeFluxAt(last, flux));
    auto live = std::make_unique<EngineMesh2DSource>(x, y, z, cells);
    live->pushDepths(depths, file->simTimeAt(last), 0);
    live->pushFlux(flux, file->simTimeAt(last), 0);
    SWMM2DResultsLayer saved, stream;
    saved.setSource(std::move(file));
    stream.setSource(std::move(live));
    for (auto *layer : {&saved, &stream})
        layer->setDryDepth(0.0001);
    saved.setCurrentTimeIndex(last);
    stream.setCurrentTimeIndex(0);
    const auto reference = saved.m_sceneTris;
    QCOMPARE(reference.size(), stream.m_sceneTris.size());
    for (int i = 0; i < reference.size(); ++i) {
        const auto &a = reference[i];
        const auto &b = stream.m_sceneTris[i];
        for (auto pair :
             {std::pair{a.dv0, b.dv0}, std::pair{a.dv1, b.dv1}, std::pair{a.dv2, b.dv2}})
            QVERIFY((std::isnan(pair.first) && std::isnan(pair.second)) ||
                    pair.first == pair.second);
    }
    // Return to the same frame after reverse seeking: no accumulated smoothing.
    for (int frame : {3, last, 8, last})
        saved.setCurrentTimeIndex(frame);
    for (int i = 0; i < reference.size(); ++i) {
        const auto &a = reference[i];
        const auto &b = saved.m_sceneTris[i];
        for (auto pair :
             {std::pair{a.dv0, b.dv0}, std::pair{a.dv1, b.dv1}, std::pair{a.dv2, b.dv2}})
            QVERIFY((std::isnan(pair.first) && std::isnan(pair.second)) ||
                    pair.first == pair.second);
    }
    std::vector<float> after;
    QVERIFY(saved.source()->readDepthsAt(last, after));
    QCOMPARE(after, depths);
    // A triangle's scene depths are the same shared signed field used by queries
    // and profiles. Compare both traces of every visible interior edge.
    std::vector<VertexDepthReconstruct::CellSplit> splits(cells.size());
    for (size_t c = 0; c < cells.size(); ++c)
        splits[c].v = cells[c];
    const auto topology = CellWaterGeometry::smoothTopology(splits);
    auto corner = [&](int c) {
        const auto &t = reference[c / 4];
        return c % 4 == 0 ? t.dv0 : (c % 4 == 1 ? t.dv1 : t.dv2);
    };
    int shared = 0;
    for (const auto &e : topology.edges) {
        if (!std::isfinite(corner(e.a0)) || !std::isfinite(corner(e.a1)))
            continue;
        QCOMPARE(corner(e.a0), corner(e.a1));
        QCOMPARE(corner(e.b0), corner(e.b1));
        ++shared;
    }
    qInfo() << "Matching visible Bellinge shared edges:" << shared;
    QVERIFY(shared > 1000);
    const MapExtent extent(583950, 6132800, 584550, 6133150);
    const QRectF sourceRect(583950, -6133150, 600, 350);
    const QVector<QPointF> section{{583970, -6132980}, {584530, -6132980}};
    auto profile = MeshProfileSampler::buildMeshProfile(nullptr, &saved, section, 100);
    QVERIFY(profile.samples.size() > 20);
    for (const auto &s : profile.samples) {
        if (s.displayTriIdx < 0)
            continue; // off-mesh end markers have no surface
        double q = saved.signedDepthAtDisplayTriangle(s.displayTriIdx, s.scenePt);
        if (!std::isfinite(q))
            q = saved.signedDepthAtDisplayTriangle(s.boundaryTriIdx, s.scenePt);
        q *= saved.depthToMeshUnits();
        QVERIFY((std::isnan(q) && std::isnan(s.signedDepthNow)) ||
                std::abs(q - s.signedDepthNow) < 1e-10);
    }
    if (dir.isEmpty())
        return;
    saved.setVisible(true);
    for (auto *sub : saved.sublayers())
        sub->setVisible(false);
    auto *band = saved.contourBandSublayer();
    band->setVisible(true);
    band->setOpacity(0.6);
    QGraphicsScene scene;
    saved.populateScene(&scene, extent, nullptr);
    MeshProfilePlotOptions options;
    options.setShowTimeLabel(false);
    MeshProfilePlotWidget plot;
    plot.setOptions(&options);
    plot.resize(1200, 450);
    for (bool smooth : {true, false}) {
        band->bandStyle()->setSmoothBands(smooth);
        for (int frame : {3, 8, last}) {
            saved.setCurrentTimeIndex(frame);
            QImage map(1200, 700, QImage::Format_ARGB32_Premultiplied);
            map.fill(Qt::white);
            QPainter painter(&map);
            scene.render(&painter, QRectF(0, 0, 1200, 700), sourceRect);
            painter.end();
            const QString stem =
                QString("/bellinge-%1-%2").arg(smooth ? "smooth" : "bands").arg(frame);
            QVERIFY(map.save(dir + stem + "-cpu.png"));
            if (smooth) {
                plot.setProfile(
                    MeshProfileSampler::buildMeshProfile(nullptr, &saved, section, 100));
                QImage image(plot.size(), QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::white);
                plot.render(&image);
                QVERIFY(image.save(dir + stem + "-profile.png"));
            }
            if (qEnvironmentVariableIntValue("VFR_TEST_GPU") == 1) {
                QQuickWindow window;
                QSurfaceFormat format = window.format();
                format.setSamples(4);
                window.setFormat(format);
                window.setColor(Qt::white);
                window.resize(1200, 700);
                auto *renderer = new SWMM2DResultsQSGRenderer(window.contentItem());
                renderer->setSize(QSizeF(1200, 700));
                renderer->setLayer(&saved);
                renderer->setMapExtent(extent);
                window.show();
                QVERIFY(QTest::qWaitForWindowExposed(&window));
                QTRY_COMPARE_WITH_TIMEOUT(renderer->displayedFrameRevision(), saved.frameRevision(),
                                          10000);
                const auto image = window.grabWindow();
                QVERIFY(!image.isNull());
                QVERIFY(image.save(dir + stem + "-gpu.png"));
                if (smooth && frame == last) {
                    // The full mesh exercises multiple GPU geometry chunks;
                    // a small region cannot expose large-buffer raster defects.
                    const auto box = saved.m_sceneBBox;
                    QSignalSpy swapped(&window, &QQuickWindow::frameSwapped);
                    renderer->setMapExtent(
                        MapExtent(box.left(), -box.bottom(), box.right(), -box.top()));
                    QTRY_VERIFY_WITH_TIMEOUT(swapped.count() > 0, 10000);
                    const auto whole = window.grabWindow();
                    QVERIFY(!whole.isNull());
                    QVERIFY(whole.save(dir + "/bellinge-whole-gpu.png"));
                    QImage cpu(1200, 700, QImage::Format_ARGB32_Premultiplied);
                    cpu.fill(Qt::white);
                    QPainter full(&cpu);
                    scene.render(&full, QRectF(0, 0, 1200, 700), box, Qt::IgnoreAspectRatio);
                    full.end();
                    QVERIFY(cpu.save(dir + "/bellinge-whole-cpu.png"));
                }
                window.close();
            }
        }
    }
}

// Layer-level timing on the preserved Bellinge output. Self-skips unless both
// VFR_TEST_BELLINGE (fixture) and VFR_PERF_OUT (a reviewable output directory)
// are set. See workplans/2D_VFR_PERF_RECOVERY_PLAN_2026-10-02.md (M2).
void Test2DResultsVizFixes::bellingePerfBaseline()
{
    const QString path = qEnvironmentVariable("VFR_TEST_BELLINGE"),
                  out = qEnvironmentVariable("VFR_PERF_OUT");
    if (path.isEmpty() || out.isEmpty())
        QSKIP("Set VFR_TEST_BELLINGE and VFR_PERF_OUT");
    QFile csv(out + "/layer-perf.csv");
    QVERIFY(csv.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream row(&csv);
    row << "metric,value_ms,count\n";
    QElapsedTimer timer;
    auto ms = [&timer] { return double(timer.nsecsElapsed()) / 1e6; };
    {
        // What opening a profile pays on a fresh layer.
        auto file = std::make_unique<HDF5Mesh2DSource>();
        QVERIFY(file->open(path));
        SWMM2DResultsLayer layer;
        layer.setSource(std::move(file));
        layer.setDryDepth(0.0001);
        const int last = layer.source()->timeCount() - 1;
        layer.setCurrentTimeIndex(last);
        timer.start();
        const auto cold = layer.maxSurfaceDepths();
        const double coldMs = ms();
        timer.start();
        const auto warm = layer.maxSurfaceDepths();
        const double warmMs = ms();
        QCOMPARE(cold.size(), warm.size());
        row << "envelope_cold," << coldMs << "," << last + 1 << "\n"
            << "envelope_warm," << warmMs << ",1\n";
        const auto box = layer.m_sceneBBox;
        const double cx = box.center().x(), cy = box.center().y();
        const QVector<QPointF> sections[2] = {
            {{583970, -6132980}, {584530, -6132980}},
            {{std::max(box.left(), cx - 1000), cy}, {std::min(box.right(), cx + 1000), cy}}};
        const char *names[2] = {"profile_560m", "profile_2km"};
        for (int i = 0; i < 2; ++i) {
            timer.start();
            const auto profile =
                MeshProfileSampler::buildMeshProfile(nullptr, &layer, sections[i], 100);
            const double buildMs = ms();
            timer.start();
            double sum = 0;
            for (const auto &s : profile.samples) {
                if (s.displayTriIdx < 0)
                    continue;
                const double q = MeshProfileSampler::signedWaterDepth(&layer, s.displayTriIdx,
                                                                      s.boundaryTriIdx, s.scenePt);
                if (std::isfinite(q))
                    sum += q;
            }
            const double refreshMs = ms();
            Q_UNUSED(sum)
            row << names[i] << "_build," << buildMs << "," << profile.samples.size() << "\n"
                << names[i] << "_station_refresh," << refreshMs << "," << profile.samples.size()
                << "\n";
        }
        // Whole-mesh contour march of the current frame, as the scene-graph
        // sync pays it for meshes below the background-marching threshold.
        const auto &tris = layer.m_sceneTris;
        auto positions = std::make_shared<std::vector<OpenSWMM::Render::ContourJobInput::TriPos>>(
            size_t(tris.size()));
        auto scalars = std::make_shared<std::vector<std::array<float, 3>>>(size_t(tris.size()));
        for (int i = 0; i < tris.size(); ++i) {
            const auto &t = tris[i];
            (*positions)[size_t(i)] = {float(t.a.x() - box.left()), float(t.a.y() - box.top()),
                                       float(t.b.x() - box.left()), float(t.b.y() - box.top()),
                                       float(t.c.x() - box.left()), float(t.c.y() - box.top())};
            (*scalars)[size_t(i)] = {t.dv0, t.dv1, t.dv2};
        }
        OpenSWMM::Render::ContourJobInput input;
        input.positions = positions;
        input.scalars = scalars;
        input.minimumVisibleValue = 0.0;
        const double maxDepth = std::max(layer.maxDepth(), 1e-9);
        const auto &scheme = layer.contourBandSublayer()->bandStyle()->scheme();
        const auto edges =
            scheme.levelEdges(0.0, maxDepth, layer.depthClassificationSamples(scheme));
        input.bandLevels.assign(edges.cbegin(), edges.cend());
        timer.start();
        const auto bands = OpenSWMM::Render::computeContourJob(input);
        const double bandMs = ms();
        input.bandLevels.clear();
        input.isoLevels = OpenSWMM::Contour::evenlySpacedLevels(0.0, maxDepth, 8);
        timer.start();
        const auto lines = OpenSWMM::Render::computeContourJob(input);
        const double isoMs = ms();
        row << "contour_bands," << bandMs << "," << bands.bands.size() << "\n"
            << "contour_isolines," << isoMs << "," << lines.segs.size() << "\n";
    }
    // GUI-thread cost of one frame change, with the source reads it contains.
    auto file = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(file->open(path));
    SWMM2DResultsLayer layer;
    layer.setSource(std::move(file));
    layer.setDryDepth(0.0001);
    const int count = layer.source()->timeCount();
    std::vector<float> depths, flux;
    for (int f = 0; f < count; ++f) {
        if (layer.currentTimeIndex() == f)
            layer.setCurrentTimeIndex((f + 1) % count);
        timer.start();
        QVERIFY(layer.source()->readDepthsAt(f, depths));
        const double depthMs = ms();
        timer.start();
        layer.source()->readEdgeFluxAt(f, flux);
        const double fluxMs = ms();
        timer.start();
        layer.setCurrentTimeIndex(f);
        const double frameMs = ms();
        QCOMPARE(layer.currentTimeIndex(), f);
        row << "frame_" << f << "_read_depths," << depthMs << ",1\n"
            << "frame_" << f << "_read_flux," << fluxMs << ",1\n"
            << "frame_" << f << "_set_time_index," << frameMs << ",1\n";
    }
}

// ---------------------------------------------------------------------------
// Fitted-surface worker (workplans/2D_VFR_PERF_RECOVERY_PLAN_2026-10-02.md).
// The worker must show exactly what the synchronous path shows.
// ---------------------------------------------------------------------------
namespace
{
/**
 * @brief Compare scalar fixture attributes exactly while treating two NaNs as equal.
 * @param[in] a First float value.
 * @param[in] b Second float value.
 * @return True when both values are NaN or a == b, including equal signed infinities; no
 * tolerance is applied.
 */
bool sameFloat(float a, float b)
{
    return (std::isnan(a) && std::isnan(b)) || a == b;
}
/**
 * @brief Compare current layer depth attributes without comparing scene geometry or velocities.
 * @param[in] a First borrowed layer, read without mutation.
 * @param[in] b Second borrowed layer, read without mutation.
 * @return True for equal triangle counts and pairwise sameFloat() matches of dv0, dv1, dv2 and
 * depth.
 */
bool sameSceneCorners(const SWMM2DResultsLayer &a, const SWMM2DResultsLayer &b)
{
    if (a.m_sceneTris.size() != b.m_sceneTris.size())
        return false;
    for (int i = 0; i < a.m_sceneTris.size(); ++i) {
        const auto &p = a.m_sceneTris[i], &q = b.m_sceneTris[i];
        if (!sameFloat(p.dv0, q.dv0) || !sameFloat(p.dv1, q.dv1) || !sameFloat(p.dv2, q.dv2) ||
            !sameFloat(p.depth, q.depth))
            return false;
    }
    return true;
}
/**
 * @brief Compare four depth corners per cell with exact, NaN-aware equality.
 * @param[in] a First borrowed corner-depth vector.
 * @param[in] b Second borrowed corner-depth vector.
 * @return True when vector lengths match and every corresponding corner is equal or a pair of
 * NaNs; no tolerance is applied.
 */
bool sameField(const std::vector<CellWaterGeometry::CornerDepths> &a,
               const std::vector<CellWaterGeometry::CornerDepths> &b)
{
    if (a.size() != b.size())
        return false;
    for (size_t c = 0; c < a.size(); ++c)
        for (int k = 0; k < 4; ++k)
            if (!((std::isnan(a[c][k]) && std::isnan(b[c][k])) || a[c][k] == b[c][k]))
                return false;
    return true;
}
/**
 * @brief Compare selected maximum-envelope and station identity fields of two profiles.
 * @param[in] a First borrowed profile.
 * @param[in] b Second borrowed profile.
 * @return True for matching sample counts, exact maxDepth, chainage and display/boundary
 * indices, and exact or paired-NaN signedMaxDepth. Other profile fields are not compared.
 */
bool sameMaximum(const MeshProfileSampler::MeshProfile &a, const MeshProfileSampler::MeshProfile &b)
{
    if (a.samples.size() != b.samples.size())
        return false;
    for (int i = 0; i < a.samples.size(); ++i) {
        const auto &p = a.samples[i], &q = b.samples[i];
        const bool sameSigned = (std::isnan(p.signedMaxDepth) && std::isnan(q.signedMaxDepth)) ||
                                p.signedMaxDepth == q.signedMaxDepth;
        if (!sameSigned || p.maxDepth != q.maxDepth || p.chainage != q.chainage ||
            p.displayTriIdx != q.displayTriIdx || p.boundaryTriIdx != q.boundaryTriIdx)
            return false;
    }
    return true;
}
/**
 * @brief Allocate a results layer owning a five-frame flowing-slope source.
 * @param[in] async Whether surface fitting uses the background worker rather than synchronous
 * fitting.
 * @return Unique ownership of the layer with depths {0.04,0.08,0.12,0.06,0.10} meters and dry
 * cutoff 0.001 meters. An asynchronous initial fit may still be pending; callers keep the GUI
 * event loop and layer alive until their awaited publication completes.
 */
std::unique_ptr<SWMM2DResultsLayer> flowingLayer(bool async)
{
    auto layer = std::make_unique<SWMM2DResultsLayer>();
    auto source = std::make_unique<FlowingSlopeSource>();
    source->frames = {0.04f, 0.08f, 0.12f, 0.06f, 0.10f};
    layer->setAsyncSurface(async);
    layer->setSource(std::move(source));
    layer->setDryDepth(0.001);
    return layer;
}
} // namespace

void Test2DResultsVizFixes::surfaceWorkerMatchesSynchronousFit()
{
    for (size_t cacheBytes : {size_t(64) << 20, size_t(0)}) {
        auto sync = flowingLayer(false), async = flowingLayer(true);
        async->setSurfaceCacheBytes(cacheBytes);
        for (int frame : {3, 1, 4, 1, 0, 3}) {
            sync->setCurrentTimeIndex(frame);
            async->setCurrentTimeIndex(frame);
            QCOMPARE(async->requestedTimeIndex(), frame);
            QTRY_COMPARE_WITH_TIMEOUT(async->currentTimeIndex(), frame, 10000);
            QVERIFY(sameSceneCorners(*sync, *async));
            for (int cell = 0; cell < sync->cellCount(); ++cell)
                QCOMPARE(async->cellWaterDisplayState(cell), sync->cellWaterDisplayState(cell));
            const QPointF point(12, -4);
            const double expected = sync->depthAtSceneInterp(point),
                         actual = async->depthAtSceneInterp(point);
            QVERIFY(sameFloat(float(expected), float(actual)));
        }
        QTRY_VERIFY_WITH_TIMEOUT(!async->surfaceBusy(), 10000);
        if (cacheBytes == 0)
            continue;
        // A fitted frame is shown again at once, without another fit.
        const int fits = async->surfaceFitCount();
        async->setCurrentTimeIndex(1);
        QCOMPARE(async->currentTimeIndex(), 1);
        QCOMPARE(async->surfaceFitCount(), fits);
        sync->setCurrentTimeIndex(1);
        QVERIFY(sameSceneCorners(*sync, *async));
    }
}

void Test2DResultsVizFixes::surfaceWorkerPublishesInRequestOrder()
{
    auto layer = flowingLayer(true);
    layer->setCurrentTimeIndex(0);
    QTRY_VERIFY_WITH_TIMEOUT(!layer->surfaceBusy() && layer->currentTimeIndex() == 0, 10000);
    QSignalSpy shown(layer.get(), &SWMM2DResultsLayer::currentTimeChanged);
    const quint64 revision = layer->frameRevision();
    const int fits = layer->surfaceFitCount();
    for (int frame : {1, 2, 3})
        layer->setCurrentTimeIndex(frame);
    QCOMPARE(layer->requestedTimeIndex(), 3);
    // The previous fitted frame stays on display until a new one is ready.
    QCOMPARE(layer->currentTimeIndex(), 0);
    QCOMPARE(layer->frameRevision(), revision);
    QTRY_COMPARE_WITH_TIMEOUT(layer->currentTimeIndex(), 3, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!layer->surfaceBusy(), 10000);
    int previous = 0;
    for (const auto &arguments : shown) {
        const int frame = arguments.at(0).toInt();
        QVERIFY(frame > previous);
        previous = frame;
    }
    QCOMPARE(previous, 3);
    // Only the latest waiting request is kept: frame 2 was never fitted.
    QCOMPARE(layer->surfaceFitCount() - fits, 2);
    // Returning to the displayed frame withdraws a newer request in flight.
    // Frame 2 has no fitted surface yet, so asking for it starts a fit.
    shown.clear();
    layer->setCurrentTimeIndex(2);
    layer->setCurrentTimeIndex(3);
    QCOMPARE(layer->requestedTimeIndex(), 3);
    QTRY_VERIFY_WITH_TIMEOUT(!layer->surfaceBusy(), 10000);
    QCOMPARE(layer->currentTimeIndex(), 3);
    QCOMPARE(shown.count(), 0);
}

void Test2DResultsVizFixes::surfaceWorkerEnvelopeAndStations()
{
    auto sync = flowingLayer(false), async = flowingLayer(true);
    sync->setCurrentTimeIndex(2);
    async->setCurrentTimeIndex(2);
    QTRY_VERIFY_WITH_TIMEOUT(!async->surfaceBusy() && async->currentTimeIndex() == 2, 10000);
    const QVector<QPointF> path{{0, -5}, {50, -5}};
    // Stations alone never reconstruct a historical frame.
    const int fits = async->surfaceFitCount();
    auto stations = MeshProfileSampler::buildMeshProfile(nullptr, async.get(), path, 100, false);
    QCOMPARE(async->surfaceFitCount(), fits);
    QVERIFY(stations.samples.size() >= 20);
    for (const auto &s : stations.samples)
        QVERIFY(std::isnan(s.signedMaxDepth));
    QVERIFY(!async->envelopeComplete());
    QSignalSpy ready(async.get(), &SWMM2DResultsLayer::envelopeReady);
    async->requestEnvelope();
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 20000);
    QVERIFY(async->envelopeComplete());
    QVERIFY(sameField(async->maxSurfaceDepths(), sync->maxSurfaceDepths()));
    MeshProfileSampler::applyMaximum(stations, async.get());
    QVERIFY(sameMaximum(stations,
                        MeshProfileSampler::buildMeshProfile(nullptr, sync.get(), path, 100)));
    // A complete envelope answers at once and fits nothing.
    const int complete = async->surfaceFitCount();
    ready.clear();
    async->requestEnvelope();
    QCOMPARE(ready.count(), 1);
    QCOMPARE(async->surfaceFitCount(), complete);
    // A visibility change invalidates the history; it is rebuilt to the same result.
    sync->setThinFilmDepth(0.05);
    async->setThinFilmDepth(0.05);
    QTRY_VERIFY_WITH_TIMEOUT(!async->surfaceBusy(), 10000);
    QVERIFY(sameSceneCorners(*sync, *async));
    ready.clear();
    async->requestEnvelope();
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 20000);
    QVERIFY(sameField(async->maxSurfaceDepths(), sync->maxSurfaceDepths()));
}

void Test2DResultsVizFixes::surfaceWorkerRetainsOnlyRequestedHistory()
{
    auto sync = flowingLayer(false), async = flowingLayer(true);
    async->setSurfaceCacheBytes(0);
    for (int frame : {0, 4, 1, 3}) {
        sync->setCurrentTimeIndex(frame);
        async->setCurrentTimeIndex(frame);
        QTRY_VERIFY_WITH_TIMEOUT(!async->surfaceBusy() && async->currentTimeIndex() == frame,
                                 10000);
        QVERIFY(sameSceneCorners(*sync, *async));
        // Playback and station-only queries do not own a historical envelope
        // or an uncached copy of a previously published full frame.
        QCOMPARE(async->surfaceAuxiliaryBytes(), size_t(0));
        QVERIFY(async->waterVisibilityBytes() * 2 < sync->waterVisibilityBytes());
        for (int cell = 0; cell < sync->cellCount(); ++cell)
            QCOMPARE(async->cellWaterDisplayState(cell), sync->cellWaterDisplayState(cell));
    }
    const size_t workingBytes = async->surfaceWorkingBytes();
    for (int frame : {0, 4, 1, 3}) {
        sync->setCurrentTimeIndex(frame);
        async->setCurrentTimeIndex(frame);
        QTRY_VERIFY_WITH_TIMEOUT(!async->surfaceBusy() && async->currentTimeIndex() == frame,
                                 10000);
        QCOMPARE(async->surfaceWorkingBytes(), workingBytes);
        // Reused velocity scratch must be fully overwritten on every frame,
        // including backward seeks, just like the independent synchronous fit.
        QCOMPARE(async->m_sceneTris.size(), sync->m_sceneTris.size());
        for (int i = 0; i < sync->m_sceneTris.size(); ++i) {
            const auto &a = async->m_sceneTris[i];
            const auto &b = sync->m_sceneTris[i];
            QCOMPARE(a.vx, b.vx);
            QCOMPARE(a.vy, b.vy);
            QCOMPARE(a.vmag, b.vmag);
            float ax = 0, ay = 0, bx = 0, by = 0;
            QCOMPARE(async->velocityAtScene(a.centroid(), ax, ay),
                     sync->velocityAtScene(b.centroid(), bx, by));
            QCOMPARE(ax, bx);
            QCOMPARE(ay, by);
        }
    }
    QSignalSpy ready(async.get(), &SWMM2DResultsLayer::envelopeReady);
    async->requestEnvelope();
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 20000);
    QVERIFY(async->envelopeComplete());
    QVERIFY(sameField(async->maxSurfaceDepths(), sync->maxSurfaceDepths()));
    // An uncached current frame may be transferred while requested history
    // remains valid across subsequent publications.
    async->setCurrentTimeIndex(2);
    sync->setCurrentTimeIndex(2);
    QTRY_VERIFY_WITH_TIMEOUT(!async->surfaceBusy() && async->currentTimeIndex() == 2, 10000);
    QVERIFY(sameSceneCorners(*sync, *async));
    QVERIFY(sameField(async->maxSurfaceDepths(), sync->maxSurfaceDepths()));
    // Changing policy while the replacement fit is pending must classify
    // the displayed frame using the new threshold, not a cached enum.
    const auto revision = async->frameRevision();
    async->setThinFilmDepth(100);
    QCOMPARE(async->frameRevision(), revision);
    QVERIFY(async->surfaceBusy());
    for (int cell = 0; cell < async->cellCount(); ++cell)
        QCOMPARE(async->cellWaterDisplayState(cell), CellWaterGeometry::DisplayState::ThinFilm);
    sync->setThinFilmDepth(100);
    QTRY_VERIFY_WITH_TIMEOUT(!async->surfaceBusy(), 10000);
    for (double film : {0., 0.001, 0.05})
        for (bool show : {true, false}) {
            sync->setThinFilmDepth(film);
            sync->setShowThinFilms(show);
            async->setThinFilmDepth(film);
            async->setShowThinFilms(show);
            QTRY_VERIFY_WITH_TIMEOUT(!async->surfaceBusy(), 10000);
            QVERIFY(sameSceneCorners(*sync, *async));
            for (int cell = 0; cell < sync->cellCount(); ++cell)
                QCOMPARE(async->cellWaterDisplayState(cell), sync->cellWaterDisplayState(cell));
            QVERIFY(async->waterVisibilityBytes() * 2 < sync->waterVisibilityBytes());
        }
}

void Test2DResultsVizFixes::surfaceWorkerLimitsLiveFits()
{
    FlowingSlopeSource shape;
    std::vector<double> x, y, z;
    std::vector<std::array<int, 3>> tris;
    QVERIFY(shape.readMeshGeometry(x, y, z, tris));
    std::vector<std::array<int, 4>> cells;
    for (const auto &t : tris)
        cells.push_back({t[0], t[1], t[2], -1});
    std::vector<float> flux;
    QVERIFY(shape.readEdgeFluxAt(0, flux));
    auto live = std::make_unique<EngineMesh2DSource>(x, y, z, cells);
    auto *raw = live.get();
    const QDateTime start(QDate(2026, 1, 1), QTime(0, 0));
    raw->pushDepths(std::vector<float>(10, 0.04f), start, 0);
    raw->pushFlux(flux, start, 0);
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setLiveMinFitIntervalMs(400);
    layer.setSource(std::move(live));
    layer.setDryDepth(0.001);
    layer.refreshTimeRange();
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy() && layer.currentTimeIndex() == 0, 10000);
    const int fits = layer.surfaceFitCount();
    for (int tick = 1; tick <= 5; ++tick) {
        raw->pushDepths(std::vector<float>(10, 0.04f + 0.01f * float(tick)), start.addSecs(tick),
                        tick);
        raw->pushFlux(flux, start.addSecs(tick), tick);
        layer.refreshTimeRange();
        QTest::qWait(5);
    }
    QTRY_COMPARE_WITH_TIMEOUT(layer.currentTimeIndex(), 5, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 10000);
    // Five ticks inside one interval: the first one and the latest one.
    QVERIFY2(layer.surfaceFitCount() - fits <= 3,
             qPrintable(QString::number(layer.surfaceFitCount() - fits)));
    for (const auto &tri : layer.m_sceneTris)
        for (float d : {tri.dv0, tri.dv1, tri.dv2})
            QVERIFY(std::abs(d - 0.09f) < 1e-6f);
}

// Worker equality and latency on the preserved Bellinge output. Self-skips
// without VFR_TEST_BELLINGE; writes worker-latency.csv when VFR_PERF_OUT is set.
void Test2DResultsVizFixes::bellingeWorkerEqualityAndLatency()
{
    const QString path = qEnvironmentVariable("VFR_TEST_BELLINGE"),
                  out = qEnvironmentVariable("VFR_PERF_OUT");
    if (path.isEmpty())
        QSKIP("Set VFR_TEST_BELLINGE to the preserved partial output");
    SWMM2DResultsLayer sync, async;
    async.setAsyncSurface(true);
    for (auto *layer : {&sync, &async}) {
        auto file = std::make_unique<HDF5Mesh2DSource>();
        QVERIFY(file->open(path));
        layer->setSource(std::move(file));
        layer->setDryDepth(0.0001);
    }
    QTRY_VERIFY_WITH_TIMEOUT(!async.surfaceBusy(), 120000);
    const int count = sync.source()->timeCount(), last = count - 1;
    QFile csv(out + "/worker-latency.csv");
    if (!out.isEmpty())
        QVERIFY(csv.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream row(&csv);
    row << "metric,value_ms,count\n";
    QElapsedTimer timer;
    auto ms = [&timer] { return double(timer.nsecsElapsed()) / 1e6; };
    for (int frame = 0; frame < count; ++frame) {
        sync.setCurrentTimeIndex(frame);
        timer.start();
        async.setCurrentTimeIndex(frame);
        const double callMs = ms();
        QTRY_COMPARE_WITH_TIMEOUT(async.currentTimeIndex(), frame, 120000);
        const double shownMs = ms();
        QVERIFY(sameSceneCorners(sync, async));
        row << "frame_" << frame << "_request_call," << callMs << ",1\n"
            << "frame_" << frame << "_request_to_shown," << shownMs << ",1\n";
    }
    QTRY_VERIFY_WITH_TIMEOUT(!async.surfaceBusy(), 120000);
    // Every frame is fitted now: seeking is immediate and identical.
    const int fits = async.surfaceFitCount();
    for (int frame : {3, last, 8, last, 0}) {
        timer.start();
        async.setCurrentTimeIndex(frame);
        const double seekMs = ms();
        QCOMPARE(async.currentTimeIndex(), frame);
        sync.setCurrentTimeIndex(frame);
        QVERIFY(sameSceneCorners(sync, async));
        row << "seek_cached_frame_" << frame << "," << seekMs << ",1\n";
    }
    QCOMPARE(async.surfaceFitCount(), fits);
    // Envelope from the fitted frames equals the synchronous fold.
    QSignalSpy ready(&async, &SWMM2DResultsLayer::envelopeReady);
    timer.start();
    async.requestEnvelope();
    const double requestMs = ms();
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 240000);
    timer.start();
    const auto maximum = async.maxSurfaceDepths();
    const double readMs = ms();
    QVERIFY(sameField(maximum, sync.maxSurfaceDepths()));
    row << "envelope_request_call," << requestMs << "," << count << "\n"
        << "envelope_read," << readMs << ",1\n";
    // Stations without the maximum, then the maximum applied: same section.
    const QVector<QPointF> section{{583970, -6132980}, {584530, -6132980}};
    timer.start();
    auto profile = MeshProfileSampler::buildMeshProfile(nullptr, &async, section, 100, false);
    const double stationMs = ms();
    timer.start();
    MeshProfileSampler::applyMaximum(profile, &async);
    const double applyMs = ms();
    QVERIFY(
        sameMaximum(profile, MeshProfileSampler::buildMeshProfile(nullptr, &sync, section, 100)));
    row << "profile_560m_stations," << stationMs << "," << profile.samples.size() << "\n"
        << "profile_560m_apply_maximum," << applyMs << "," << profile.samples.size() << "\n";
}

void Test2DResultsVizFixes::fastVertexSurfaceIsIndependentOfThreadCount()
{
    auto *pool = QThreadPool::globalInstance();
    const int threads = pool->maxThreadCount();
    const auto restore = qScopeGuard([pool, threads] { pool->setMaxThreadCount(threads); });
    std::vector<std::array<float, 4>> corners[2]; // corner depths and the cell depth
    for (int run = 0; run < 2; ++run) {
        pool->setMaxThreadCount(run == 0 ? 1 : std::max(threads, 4));
        SWMM2DResultsLayer layer;
        layer.setAsyncSurface(true); // saved results: the parallel worker path
        layer.setSource(std::make_unique<LargeStripSource>());
        QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 120000);
        QVERIFY(layer.fastSurfacePublished());
        layer.syncSceneTriangleDepths(); // a fast publish leaves the records behind
        for (const auto &t : layer.m_sceneTris)
            corners[run].push_back({t.dv0, t.dv1, t.dv2, t.depth});
    }
    QCOMPARE(corners[0].size(), corners[1].size());
    QVERIFY(std::memcmp(corners[0].data(), corners[1].data(),
                        corners[0].size() * sizeof(corners[0][0])) == 0);
}

void Test2DResultsVizFixes::fastSurfaceKeepsCompactCornerDepths()
{
    auto source = std::make_unique<LargeStripSource>();
    auto *raw = source.get();
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setSurfaceCacheBytes(0); // every frame hands its buffers over, as a 6M frame does
    layer.setSource(std::move(source));
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 120000);
    QVERIFY(layer.fastSurfacePublished());
    // A fast publish leaves the triangle records behind; synchronized, they equal the copy.
    auto mirrors = [](SWMM2DResultsLayer &layer) {
        if (!layer.sceneTriangleDepthsDeferred())
            return false;
        layer.syncSceneTriangleDepths();
        const auto *corners = layer.fastSceneCorners();
        if (!corners || corners->size() != size_t(layer.m_sceneTris.size()))
            return false;
        for (qsizetype i = 0; i < layer.m_sceneTris.size(); ++i) {
            const auto &t = layer.m_sceneTris[i];
            const std::array<float, 3> scene{t.dv0, t.dv1, t.dv2};
            if (std::memcmp(scene.data(), (*corners)[size_t(i)].data(), sizeof scene) != 0)
                return false;
        }
        return true;
    };
    QVERIFY(mirrors(layer));
    // A frame appended later (as a live run grows) with one cell deeper than any so far.
    auto deeper = raw->frames[0];
    deeper[7] = 2.5f;
    raw->frames.push_back(deeper);
    QVERIFY(layer.maxDepth() < 2.5);
    layer.setCurrentTimeIndex(1);
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy() && layer.currentTimeIndex() == 1, 120000);
    QVERIFY(mirrors(layer)); // the first frame's corner buffer went back to the worker
    float cornerPeak = 0.f;
    for (const auto &t : layer.m_sceneTris)
        for (float d : {t.dv0, t.dv1, t.dv2})
            if (std::isfinite(d))
                cornerPeak = std::max(cornerPeak, d);
    QVERIFY(cornerPeak < 2.5f); // vertex averages: only the cell's own depth reaches 2.5
    QCOMPARE(layer.maxDepth(), 2.5);
    layer.closeSource();
    QVERIFY(!layer.fastSceneCorners());

    // A synchronous layer (the application's are asynchronous) fits even a large mesh in place,
    // under a key that still reads fast: it has no compact copy, so the renderer reads its
    // fitted triangles.
    SWMM2DResultsLayer direct;
    direct.setSource(std::make_unique<LargeStripSource>());
    QVERIFY(direct.fastSurfacePublished());
    QVERIFY(!direct.fastSceneCorners());
    QVERIFY(!direct.sceneTriangleDepthsDeferred());
}

void Test2DResultsVizFixes::fastPublishLeavesTriangleRecordsToReaders()
{
    auto source = std::make_unique<LargeStripFlowSource>();
    auto *raw = source.get();
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setSurfaceCacheBytes(0); // every frame hands its buffers over, as a 6M frame does
    layer.setSource(std::move(source));
    layer.setVisible(true);
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 120000);
    QVERIFY(layer.fastSurfacePublished());
    layer.flowStreakSublayer()->setVisible(true); // later frames read the edge flux
    layer.syncSceneTriangleDepths();              // the records now hold frame 0
    using Water = std::array<float, 4>;           // dv0, dv1, dv2 and the cell depth
    const auto &owner = layer.triCellMap();
    auto records = [&layer] {
        std::vector<Water> out;
        out.reserve(size_t(layer.m_sceneTris.size()));
        for (const auto &t : layer.m_sceneTris)
            out.push_back({t.dv0, t.dv1, t.dv2, t.depth});
        return out;
    };
    // Bit for bit, so NaN corners compare equal.
    auto same = [](const auto &a, const auto &b) {
        static_assert(sizeof a == sizeof b);
        return std::memcmp(&a, &b, sizeof a) == 0;
    };
    // First triangle whose records differ from the frame's corners and cell depths, or -1.
    auto firstStale = [&](const std::vector<Water> &got,
                          const std::vector<std::array<float, 3>> &corners,
                          const std::vector<float> &depths) {
        for (size_t i = 0; i < got.size(); ++i) {
            const Water want{corners[i][0], corners[i][1], corners[i][2], depths[size_t(owner[i])]};
            if (!same(got[i], want))
                return qsizetype(i);
        }
        return got.size() == corners.size() ? qsizetype(-1) : qsizetype(got.size());
    };
    auto publishFrame = [&](int t) {
        auto next = raw->frames.back();
        for (int c = 0; c < LargeStripSource::kSquares; ++c)
            next[size_t(c)] += 0.1f; // every wet cell deeper
        raw->frames.push_back(next);
        layer.setCurrentTimeIndex(t);
        return QTest::qWaitFor(
            [&] { return !layer.surfaceBusy() && layer.currentTimeIndex() == t; }, 120000);
    };
    const auto frame0 = records();
    QVERIFY(publishFrame(1));
    QVERIFY(layer.fastSurfacePublished());

    // The publish wrote no triangle record.
    QVERIFY(layer.sceneTriangleDepthsDeferred());
    const auto stale = records();
    QVERIFY(stale.size() == frame0.size() &&
            std::memcmp(stale.data(), frame0.data(), stale.size() * sizeof(Water)) == 0);
    const auto *fast = layer.fastSceneCorners();
    QVERIFY(fast);
    const auto &depths = raw->frames[1];

    // Native streak capture: the published frame's corner depths.
    const QRectF box = layer.m_sceneBBox;
    const auto capture =
        layer.captureFlowParticleInput(QRectF(box.left(), box.top(), 40, box.height()), 20.0);
    QVERIFY(capture && capture->mesh && !capture->triangles.empty());
    QCOMPARE(capture->triangles.size(), capture->mesh->sourceTriangles.size());
    for (size_t k = 0; k < capture->triangles.size(); ++k)
        QVERIFY2(
            same(capture->triangles[k].depth, (*fast)[size_t(capture->mesh->sourceTriangles[k])]),
            qPrintable(QString("streak triangle %1").arg(k)));

    // Point queries and a profile read the published cell depths, before and after the records
    // are synchronized.
    std::vector<std::pair<QPointF, float>> probes;
    for (int i : {0, 1, 2, 3, 1000, 2001, 50000})
        probes.emplace_back(layer.m_sceneTris[i].centroid(), depths[size_t(owner[size_t(i)])]);
    for (const auto &[at, depth] : probes)
        QCOMPARE(layer.depthAtSceneNow(at), depth);
    const QVector<QPointF> section{{box.left() + 0.5, box.center().y()},
                                   {box.left() + 300.5, box.center().y()}};
    const auto profileBefore = MeshProfileSampler::buildMeshProfile(nullptr, &layer, section, 200);
    QVERIFY(!profileBefore.samples.isEmpty());

    // The renderer's flat cell fill colors each triangle by its cell's published depth.
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this test.
         * @param[in,out] old Previous owned root or null; ownership passes in and back out.
         * @return Updated root owned by the caller. */
        QSGNode *sync(QSGNode *old) { return updatePaintNode(old, nullptr); }
    };
    const MapExtent extent(box.left(), -box.bottom(), box.right(), -box.top());
    auto cellFill = [&] {
        Renderer renderer;
        renderer.setWidth(1600);
        renderer.setHeight(200);
        renderer.setMapExtent(extent);
        renderer.setLayer(&layer);
        std::unique_ptr<QSGNode> root(renderer.sync(nullptr));
        std::vector<QSGGeometry::ColoredPoint2D> out;
        QVector<QSGNode *> pending{root.get()};
        for (qsizetype n = 0; n < pending.size(); ++n) {
            for (auto *c = pending[n]->firstChild(); c; c = c->nextSibling())
                pending.append(c);
            if (pending[n]->type() != QSGNode::GeometryNodeType)
                continue;
            const auto *g = static_cast<QSGGeometryNode *>(pending[n])->geometry();
            if (!g || g->attributeCount() != 2)
                continue;
            const ColoredVertexView view{g};
            for (int k = 0; k < view.size(); ++k)
                out.push_back(view[k]);
        }
        return out;
    };
    for (auto *s : layer.sublayers())
        s->setVisible(false);
    layer.cellDepthFillSublayer()->setVisible(true);
    const auto fillBefore = cellFill();
    QVERIFY(!fillBefore.empty());

    // The CPU painter synchronizes the records before reading them.
    QGraphicsScene scene;
    layer.populateScene(&scene, extent, nullptr);
    QImage image(400, 40, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        scene.render(&painter, QRectF(image.rect()), box);
    }
    QVERIFY(!layer.sceneTriangleDepthsDeferred());
    QCOMPARE(firstStale(records(), *fast, depths), qsizetype(-1));

    for (const auto &[at, depth] : probes)
        QCOMPARE(layer.depthAtSceneNow(at), depth);
    const auto profileAfter = MeshProfileSampler::buildMeshProfile(nullptr, &layer, section, 200);
    QCOMPARE(profileAfter.samples.size(), profileBefore.samples.size());
    for (qsizetype i = 0; i < profileAfter.samples.size(); ++i) {
        const auto &p = profileBefore.samples[i], &q = profileAfter.samples[i];
        QVERIFY2(same(p.depthNow, q.depthNow) && same(p.signedDepthNow, q.signedDepthNow) &&
                     p.triIdx == q.triIdx,
                 qPrintable(QString("profile sample %1").arg(i)));
    }
    const auto fillAfter = cellFill();
    QVERIFY(fillAfter.size() == fillBefore.size() &&
            std::memcmp(fillAfter.data(), fillBefore.data(),
                        fillAfter.size() * sizeof(fillAfter[0])) == 0);

    // Dropping the compact copy (here: switching the worker off) writes its frame first.
    QVERIFY(publishFrame(2));
    QVERIFY(layer.sceneTriangleDepthsDeferred());
    const std::vector<std::array<float, 3>> corners2 = *layer.fastSceneCorners();
    layer.setAsyncSurface(false);
    QVERIFY(!layer.fastSceneCorners());
    QVERIFY(!layer.sceneTriangleDepthsDeferred());
    QCOMPARE(firstStale(records(), corners2, raw->frames[2]), qsizetype(-1));
}

void Test2DResultsVizFixes::fastSurfaceBandsClassifyOnTheGpu()
{
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this test.
         * @param[in,out] old Previous owned root or null; ownership passes in and back out.
         * @return Updated root owned by the caller. */
        QSGNode *sync(QSGNode *old) { return updatePaintNode(old, nullptr); }
    };
    struct Counts {
        int gpuNodes = 0, gpuIsolineNodes = 0, gpuIndices = 0, cpuVertices = 0, cpuLineVertices = 0;
        float minValue = 1e30f, maxValue = -1e30f;
        size_t levels = 0, colors = 0;
    };
    auto count = [](QSGNode *root) {
        Counts c;
        QVector<QSGNode *> pending{root};
        for (qsizetype n = 0; n < pending.size(); ++n) {
            for (auto *child = pending[n]->firstChild(); child; child = child->nextSibling())
                pending.append(child);
            if (pending[n]->type() != QSGNode::GeometryNodeType)
                continue;
            auto *node = static_cast<QSGGeometryNode *>(pending[n]);
            auto *g = node->geometry();
            if (!g || !node->material())
                continue;
            if (node->material()->type() == ScalarBandMaterial().type()) {
                const auto *m = static_cast<const ScalarBandMaterial *>(node->material());
                ++c.gpuNodes;
                c.gpuIsolineNodes += m->isolines();
                c.gpuIndices += g->indexCount();
                const auto *v = static_cast<const ScalarFillVertex *>(g->vertexData());
                const quint16 *index = g->indexDataAsUShort();
                for (int i = 0; i < g->indexCount(); ++i) {
                    c.minValue = std::min(c.minValue, v[index[i]].value);
                    c.maxValue = std::max(c.maxValue, v[index[i]].value);
                }
                c.levels = m->levels().size();
                c.colors = m->colors().size();
            } else if (g->attributeCount() == 2) {
                for (int i = 0; i < g->vertexCount(); ++i)
                    c.cpuVertices += g->vertexDataAsColoredPoint2D()[i].a > 0;
            } else if (g->attributeCount() == 1) {
                c.cpuLineVertices += g->vertexCount();
            }
        }
        return c;
    };
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setSource(std::make_unique<LargeStripSource>());
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 120000);
    QVERIFY(layer.fastSurfacePublished());
    layer.setVisible(true);
    const auto box = layer.m_sceneBBox;
    const MapExtent extent(box.left(), -box.bottom(), box.right(), -box.top());
    const auto previous = qgetenv("OPENSWMM_QSG_GPU_BANDS");
    const auto restore = qScopeGuard([previous] {
        if (previous.isNull())
            qunsetenv("OPENSWMM_QSG_GPU_BANDS");
        else
            qputenv("OPENSWMM_QSG_GPU_BANDS", previous);
    });
    enum class Show { Bands, Isolines, ClassifiedFill, ContinuousFill };
    struct Case {
        const char *name;
        Show show;
        bool gpu;
    };
    const Case cases[] = {{"bands", Show::Bands, true},
                          {"bands, GPU off", Show::Bands, false},
                          {"isolines", Show::Isolines, true},
                          {"isolines, GPU off", Show::Isolines, false},
                          {"classified smooth fill", Show::ClassifiedFill, true},
                          {"continuous smooth fill", Show::ContinuousFill, true}};
    for (const auto &k : cases) {
        for (auto *s : layer.sublayers())
            s->setVisible(false);
        switch (k.show) {
        case Show::Bands:
            layer.contourBandSublayer()->bandStyle()->setSmoothBands(true);
            layer.contourBandSublayer()->setVisible(true);
            break;
        case Show::Isolines:
            layer.isolineSublayer()->isolineStyle()->setLabels(false);
            layer.isolineSublayer()->setVisible(true);
            break;
        case Show::ClassifiedFill:
        case Show::ContinuousFill:
            layer.smoothDepthFillSublayer()->fillStyle()->setClassified(k.show ==
                                                                        Show::ClassifiedFill);
            layer.smoothDepthFillSublayer()->setVisible(true);
            break;
        }
        if (k.gpu)
            qunsetenv("OPENSWMM_QSG_GPU_BANDS");
        else
            qputenv("OPENSWMM_QSG_GPU_BANDS", "0");
        Renderer renderer;
        renderer.setWidth(1600);
        renderer.setHeight(400);
        renderer.setMapExtent(extent);
        renderer.setLayer(&layer);
        QSignalSpy ready(&renderer, &SWMM2DResultsQSGRenderer::contentReady);
        std::unique_ptr<QSGNode> root(renderer.sync(nullptr));
        const bool marched = !k.gpu && (k.show == Show::Bands || k.show == Show::Isolines);
        if (marched) { // marched in the background on a mesh this size
            QVERIFY2(ready.wait(120000), k.name);
            root.reset(renderer.sync(root.release()));
        }
        const auto c = count(root.get());
        if (!k.gpu || k.show == Show::ContinuousFill) {
            QVERIFY2(c.gpuNodes == 0, k.name);
            QVERIFY2(c.cpuVertices + c.cpuLineVertices > 0, k.name);
            continue;
        }
        QVERIFY2(ready.count() == 0, k.name); // no contour job
        QVERIFY2(c.gpuNodes > 0, k.name);
        QVERIFY2(c.gpuIndices == 3 * LargeStripSource::kSquares, k.name); // the wet triangles
        QVERIFY2(c.minValue >= .3f - 1e-6f && c.maxValue <= .5f + 1e-6f, k.name);
        QVERIFY2(c.cpuVertices == 0 && c.cpuLineVertices == 0, k.name);
        if (k.show == Show::Isolines) {
            QVERIFY2(c.gpuIsolineNodes == c.gpuNodes && c.levels >= 1 && c.colors == 1, k.name);
        } else {
            QVERIFY2(c.gpuIsolineNodes == 0, k.name);
            QVERIFY2(c.colors >= 1 && c.levels + 1 == c.colors, k.name);
        }
    }
}

void Test2DResultsVizFixes::fastSurfacePassesShareOneScan()
{
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this test.
         * @param[in,out] old Previous owned root or null; ownership passes in and back out.
         * @return Updated root owned by the caller. */
        QSGNode *sync(QSGNode *old) { return updatePaintNode(old, nullptr); }
    };
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setSource(std::make_unique<LargeGridSource>());
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 120000);
    QVERIFY(layer.fastSurfacePublished());
    layer.setVisible(true);
    const auto box = layer.m_sceneBBox;
    const MapExtent extent(box.left(), -box.bottom(), box.right(), -box.top());
    enum Pass { Bands = 1, Isolines = 2, ClassifiedFill = 4, ContinuousFill = 8, Labels = 16 };
    // Vertex and index bytes of every indexed geometry node in tree order; with gpuOnly, only
    // ScalarBandMaterial nodes.
    auto render = [&](int passes, int sizePx, bool gpuOnly) {
        for (auto *s : layer.sublayers())
            s->setVisible(false);
        if (passes & Bands) {
            auto *style = layer.contourBandSublayer()->bandStyle();
            style->setSmoothBands(true);
            // Like the fills below: a first level above the dry cutoff drops scanned triangles.
            style->setUseCustomRange(true);
            style->setRangeMin(.2);
            style->setRangeMax(.65);
            layer.contourBandSublayer()->setVisible(true);
        }
        if (passes & Isolines) {
            layer.isolineSublayer()->isolineStyle()->setLabels((passes & Labels) != 0);
            layer.isolineSublayer()->setVisible(true);
        }
        if (passes & (ClassifiedFill | ContinuousFill)) {
            auto *style = layer.smoothDepthFillSublayer()->fillStyle();
            style->setClassified((passes & ClassifiedFill) != 0);
            // A floor above the dry cutoff: the fills drop scanned triangles below it.
            style->setUseCustomRange(true);
            style->setRangeMin(.3);
            style->setRangeMax(.65);
            layer.smoothDepthFillSublayer()->setVisible(true);
        }
        Renderer renderer;
        renderer.setWidth(sizePx);
        renderer.setHeight(sizePx);
        renderer.setMapExtent(extent);
        renderer.setLayer(&layer);
        QSignalSpy ready(&renderer, &SWMM2DResultsQSGRenderer::contentReady);
        std::unique_ptr<QSGNode> root(renderer.sync(nullptr));
        QList<QByteArray> out;
        if (passes & Labels) { // labeled isolines are marched; bands then read the snapshot
            if (!ready.wait(120000))
                return out;
            root.reset(renderer.sync(root.release()));
        }
        QVector<QSGNode *> pending{root.get()};
        while (!pending.isEmpty()) { // depth-first, children in order
            QSGNode *n = pending.takeLast();
            QVector<QSGNode *> children;
            for (auto *child = n->firstChild(); child; child = child->nextSibling())
                children.append(child);
            for (auto it = children.crbegin(); it != children.crend(); ++it)
                pending.append(*it);
            if (n->type() != QSGNode::GeometryNodeType)
                continue;
            auto *node = static_cast<QSGGeometryNode *>(n);
            const auto *g = node->geometry();
            const bool gpu =
                node->material() && node->material()->type() == ScalarBandMaterial().type();
            if (!g || g->indexCount() == 0 || (gpuOnly && !gpu))
                continue;
            out << QByteArray(static_cast<const char *>(g->vertexData()),
                              qsizetype(g->vertexCount()) * g->sizeOfVertex()) +
                       QByteArray(static_cast<const char *>(g->indexData()),
                                  qsizetype(g->indexCount()) * g->sizeOfIndex());
        }
        return out;
    };
    constexpr int kFar = 1000, kMid = 3000; // about 4 and 35 px per triangle
    const auto fill = render(ClassifiedFill, kFar, true);
    const auto bands = render(Bands, kFar, true);
    const auto isolines = render(Isolines, kFar, true);
    QVERIFY(!fill.isEmpty() && !bands.isEmpty() && !isolines.isEmpty());
    QVERIFY(render(ClassifiedFill | Bands | Isolines, kFar, true) == fill + bands + isolines);

    auto *pool = QThreadPool::globalInstance();
    const int threads = pool->maxThreadCount();
    const auto restore = qScopeGuard([pool, threads] { pool->setMaxThreadCount(threads); });
    QList<QByteArray> runs[2];
    for (int run = 0; run < 2; ++run) {
        pool->setMaxThreadCount(run == 0 ? 1 : std::max(threads, 4));
        runs[run] = render(ClassifiedFill | Bands | Isolines, kFar, false) +
                    render(ContinuousFill, kFar, false);
    }
    QVERIFY(runs[0].size() > fill.size() + bands.size() + isolines.size()); // + continuous fill
    QVERIFY(runs[0] == runs[1]);

    const auto immediate = render(Bands, kMid, true);
    const auto snapshot = render(Bands | Isolines | Labels, kMid, true);
    QVERIFY(!immediate.isEmpty());
    QVERIFY2(snapshot == immediate, "bands of a marched frame differ from an immediate frame");
}

void Test2DResultsVizFixes::gpuBandsMatchMarchedBandsOnScreen()
{
    if (qEnvironmentVariableIntValue("VFR_TEST_GPU") != 1)
        QSKIP("Set VFR_TEST_GPU=1 with QT_QPA_PLATFORM=cocoa (needs a GPU window)");
    const QString dir = qEnvironmentVariable(
        "VFR_TEST_ARTIFACTS", QFileInfo(QString::fromUtf8(__FILE__))
                                  .absoluteDir()
                                  .absoluteFilePath("../output/gpu_bands_2026-11-12"));
    QVERIFY(QDir().mkpath(dir));
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setSource(std::make_unique<LargeGridSource>());
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 120000);
    QVERIFY(layer.fastSurfacePublished());
    for (auto *s : layer.sublayers())
        s->setVisible(false);
    layer.contourBandSublayer()->bandStyle()->setSmoothBands(true);
    layer.contourBandSublayer()->setVisible(true);
    layer.setVisible(true);
    const auto box = layer.m_sceneBBox;
    const MapExtent extent(box.left(), -box.bottom(), box.right(), -box.top());
    const auto previous = qgetenv("OPENSWMM_QSG_GPU_BANDS");
    const auto restore = qScopeGuard([previous] {
        if (previous.isNull())
            qunsetenv("OPENSWMM_QSG_GPU_BANDS");
        else
            qputenv("OPENSWMM_QSG_GPU_BANDS", previous);
    });
    // Render the current displays once with GPU contours and once marched.
    auto capture = [&](bool gpu, const QString &stem) -> QImage {
        if (gpu)
            qunsetenv("OPENSWMM_QSG_GPU_BANDS");
        else
            qputenv("OPENSWMM_QSG_GPU_BANDS", "0");
        QQuickWindow window;
        QSurfaceFormat format = window.format();
        format.setSamples(0); // no edge antialiasing on either path
        window.setFormat(format);
        window.setColor(Qt::white);
        window.resize(800, 800);
        auto *renderer = new SWMM2DResultsQSGRenderer(window.contentItem());
        renderer->setSize(QSizeF(800, 800));
        renderer->setLayer(&layer);
        renderer->setMapExtent(extent);
        window.show();
        if (!QTest::qWaitForWindowExposed(&window))
            return {};
        if (!QTest::qWaitFor(
                [&] { return renderer->displayedFrameRevision() == layer.frameRevision(); },
                60000))
            return {};
        QSignalSpy swapped(&window, &QQuickWindow::frameSwapped);
        renderer->update();
        if (!QTest::qWaitFor([&] { return swapped.count() > 0; }, 10000))
            return {};
        auto image = window.grabWindow().convertToFormat(QImage::Format_ARGB32);
        image.save(dir + QStringLiteral("/%1-%2.png").arg(stem, gpu ? "gpu" : "marched"));
        window.close();
        return image;
    };
    auto white = [](QRgb p) { return qRed(p) > 245 && qGreen(p) > 245 && qBlue(p) > 245; };

    // Filled contours: the same pixels except along band edges.
    QImage images[2] = {capture(true, "bands"), capture(false, "bands")};
    QVERIFY(!images[0].isNull() && !images[1].isNull());
    QCOMPARE(images[0].size(), images[1].size());
    QImage diff(images[0].size(), QImage::Format_ARGB32);
    diff.fill(Qt::white);
    qint64 coloured = 0, differing = 0;
    for (int yy = 0; yy < images[0].height(); ++yy)
        for (int xx = 0; xx < images[0].width(); ++xx) {
            const QRgb a = images[0].pixel(xx, yy), b = images[1].pixel(xx, yy);
            if (a == qRgb(255, 255, 255) && b == qRgb(255, 255, 255))
                continue;
            ++coloured;
            const int delta = std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                                        std::abs(qBlue(a) - qBlue(b))});
            if (delta > 24) {
                ++differing;
                diff.setPixel(xx, yy, qRgb(220, 0, 0));
            }
        }
    QVERIFY(diff.save(dir + QStringLiteral("/bands-difference.png")));
    QVERIFY2(coloured > images[0].width() * images[0].height() / 4,
             qPrintable(QStringLiteral("only %1 colored pixels").arg(coloured)));
    QVERIFY2(differing * 50 <= coloured,
             qPrintable(QStringLiteral("%1 of %2 colored pixels differ").arg(differing).arg(coloured)));

    // Isolines: the GPU lines are antialiased and the marched ones are not, so compare where
    // lines are: at least 95% of each image's line pixels have a line pixel of the other
    // within one pixel.
    layer.contourBandSublayer()->setVisible(false);
    layer.isolineSublayer()->isolineStyle()->setLabels(false);
    layer.isolineSublayer()->setVisible(true);
    const QImage lines[2] = {capture(true, "isolines"), capture(false, "isolines")};
    QVERIFY(!lines[0].isNull() && !lines[1].isNull());
    auto near = [&](const QImage &image, int x, int y) {
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int xx = x + dx, yy = y + dy;
                if (xx >= 0 && yy >= 0 && xx < image.width() && yy < image.height() &&
                    !white(image.pixel(xx, yy)))
                    return true;
            }
        return false;
    };
    for (int side = 0; side < 2; ++side) {
        qint64 line = 0, matched = 0;
        for (int yy = 0; yy < lines[side].height(); ++yy)
            for (int xx = 0; xx < lines[side].width(); ++xx)
                if (!white(lines[side].pixel(xx, yy))) {
                    ++line;
                    matched += near(lines[1 - side], xx, yy);
                }
        QVERIFY2(line > 500, qPrintable(QStringLiteral("only %1 line pixels").arg(line)));
        QVERIFY2(matched * 100 >= line * 95,
                 qPrintable(QStringLiteral("%1 %2 of %3 line pixels have no line nearby")
                                .arg(side ? "marched:" : "GPU:")
                                .arg(line - matched)
                                .arg(line)));
    }
}

void Test2DResultsVizFixes::largeMeshesShowTheFastVertexSurface()
{
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true); // as the application constructs saved-result layers
    layer.setSource(std::make_unique<LargeStripSource>());
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 120000);
    const auto &ids = layer.triVertexIndices();
    const auto &owner = layer.triCellMap();
    QCOMPARE(qsizetype(ids.size()), layer.m_sceneTris.size());
    const auto *displayed = layer.fastSceneCorners(); // what the renderer draws
    QVERIFY(displayed);
    std::vector<float> atVertex(layer.m_sceneVerts.size(), std::numeric_limits<float>::quiet_NaN());
    int wet = 0;
    for (qsizetype i = 0; i < layer.m_sceneTris.size(); ++i) {
        const auto &corners = (*displayed)[size_t(i)];
        if (owner[size_t(i)] >= LargeStripSource::kSquares) {
            for (float d : corners)
                QVERIFY(std::isnan(d)); // dry cells are not drawn
            continue;
        }
        ++wet;
        for (int k = 0; k < 3; ++k) {
            QVERIFY(corners[k] >= .3f - 1e-6f && corners[k] <= .5f + 1e-6f);
            float &shared = atVertex[size_t(ids[size_t(i)][size_t(k)])];
            if (std::isnan(shared))
                shared = corners[k];
            else
                QVERIFY2(std::abs(shared - corners[k]) < 1e-6f,
                         qPrintable(QString("vertex %1: %2 vs %3")
                                        .arg(ids[size_t(i)][size_t(k)])
                                        .arg(shared)
                                        .arg(corners[k])));
        }
    }
    QCOMPARE(wet, LargeStripSource::kSquares);

    // The smooth depth fill draws each wet triangle once, indexed over shared vertices.
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this test.
         * @param[in,out] old Previous owned root or null; ownership passes in and back out.
         * @return Updated root owned by the caller. */
        QSGNode *sync(QSGNode *old) { return updatePaintNode(old, nullptr); }
    };
    for (auto *s : layer.sublayers())
        s->setVisible(false);
    layer.smoothDepthFillSublayer()->setVisible(true);
    layer.setVisible(true);
    Renderer renderer;
    renderer.setWidth(1600);
    renderer.setHeight(200);
    const auto box = layer.m_sceneBBox;
    renderer.setMapExtent(MapExtent(box.left(), -box.bottom(), box.right(), -box.top()));
    renderer.setLayer(&layer);
    std::unique_ptr<QSGNode> root(renderer.sync(nullptr));
    int references = 0;
    QVector<QSGNode *> pending{root.get()};
    for (qsizetype n = 0; n < pending.size(); ++n) {
        for (auto *c = pending[n]->firstChild(); c; c = c->nextSibling())
            pending.append(c);
        if (pending[n]->type() != QSGNode::GeometryNodeType)
            continue;
        auto *g = static_cast<QSGGeometryNode *>(pending[n])->geometry();
        if (!g || g->attributeCount() != 2 || g->indexType() != QSGGeometry::UnsignedShortType)
            continue;
        const auto *v = g->vertexDataAsColoredPoint2D();
        const quint16 *index = g->indexDataAsUShort();
        for (int k = 0; k < g->indexCount(); ++k)
            QVERIFY(v[index[k]].a > 0);
        references += g->indexCount();
    }
    QCOMPARE(references, 3 * wet);
}

void Test2DResultsVizFixes::largeMeshAnimationBaseline()
{
    const QString path = qEnvironmentVariable("VFR_LARGE_MESH"),
                  out = qEnvironmentVariable("VFR_PERF_OUT");
    if (path.isEmpty() || out.isEmpty())
        QSKIP("Set VFR_LARGE_MESH and VFR_PERF_OUT");
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this benchmark.
         * @param[in,out] old Previous owned root or null; ownership passes in and back out.
         * @return Updated root owned by the caller. */
        QSGNode *sync(QSGNode *old) { return updatePaintNode(old, nullptr); }
    };
    QFile csv(out + "/large-mesh-animation.csv");
    QVERIFY(csv.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream row(&csv);
    QElapsedTimer timer;
    auto ms = [&timer] { return double(timer.nsecsElapsed()) / 1e6; };
    timer.start();
    auto file = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(file->open(path));
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true); // as the application constructs saved-result layers
    layer.setSource(std::move(file));
    layer.setVisible(true);
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 600000);
    row << "# open_and_first_frame_ms," << ms() << ",cells," << layer.source()->triangleCount()
        << "\n";
    row << "pass,frame,request_call_ms,request_to_published_ms,worker_read_ms,worker_fit_ms,"
           "publish_ms,max_gui_stall_ms,sync_ms,contour_ready_ms,sync_after_contours_ms\n";
    const auto box = layer.m_sceneBBox;
    const MapExtent extent(box.left(), -box.bottom(), box.right(), -box.top());
    // The longest gap between 1 ms timer ticks is the longest GUI-thread block.
    QElapsedTimer beat;
    double maxGap = 0;
    QTimer pulse;
    pulse.setInterval(1);
    connect(&pulse, &QTimer::timeout, &pulse, [&] {
        maxGap = std::max(maxGap, beat.nsecsElapsed() / 1e6);
        beat.restart();
    });
    struct Pass {
        const char *name;
        bool contours;
        std::function<void()> show;
    };
    const Pass passes[] = {
        {"bands", true, [&] { layer.contourBandSublayer()->setVisible(true); }},
        {"bands_isolines", true,
         [&] {
             layer.contourBandSublayer()->setVisible(true);
             layer.isolineSublayer()->setVisible(true);
         }},
        {"smooth_fill", false, [&] { layer.smoothDepthFillSublayer()->setVisible(true); }},
    };
    const int count = layer.source()->timeCount();
    for (const auto &pass : passes) {
        for (auto *s : layer.sublayers())
            s->setVisible(false);
        pass.show();
        Renderer renderer;
        renderer.setWidth(1600);
        renderer.setHeight(1000);
        renderer.setMapExtent(extent);
        renderer.setLayer(&layer);
        QSignalSpy ready(&renderer, &SWMM2DResultsQSGRenderer::contentReady);
        std::unique_ptr<QSGNode> root(renderer.sync(nullptr));
        // Marched contours arrive from a background job; GPU-classified bands draw at once.
        const auto pending = [&] { return renderer.displayedFrameRevision() != layer.frameRevision(); };
        if (pass.contours && pending() && ready.wait(600000))
            root.reset(renderer.sync(root.release()));
        // Frames 1..last, then 0: every request changes the displayed frame (each pass
        // ends on frame 0), so every request starts a new surface and contour job.
        for (int k = 1; k <= count; ++k) {
            const int frame = k % count;
            ready.clear();
            maxGap = 0;
            beat.start();
            pulse.start();
            timer.start();
            layer.setCurrentTimeIndex(frame);
            const double callMs = ms();
            QTRY_COMPARE_WITH_TIMEOUT(layer.currentTimeIndex(), frame, 600000);
            const double shownMs = ms();
            pulse.stop();
            const auto timing = layer.lastSurfaceTiming();
            timer.start();
            root.reset(renderer.sync(root.release()));
            const double syncMs = ms();
            double readyMs = -1, afterMs = -1;
            timer.start();
            if (pass.contours && pending() && (ready.count() > 0 || ready.wait(600000))) {
                readyMs = ms();
                timer.start();
                root.reset(renderer.sync(root.release()));
                afterMs = ms();
            }
            row << pass.name << "," << frame << "," << callMs << "," << shownMs << ","
                << timing.readMs << "," << timing.fitMs << "," << timing.publishMs << ","
                << std::max(maxGap, callMs) << "," << syncMs << "," << readyMs << "," << afterMs
                << "\n";
            row.flush();
        }
    }
}

void Test2DResultsVizFixes::flowingSlopeProfilesContoursAndHistory()
{
    const QString dir = qEnvironmentVariable("VFR_TEST_ARTIFACTS");
    for (double scale : {1.0, 0.3048}) {
        SWMM2DResultsLayer layer;
        layer.setFallbackCoordinateScale(scale);
        auto source = std::make_unique<FlowingSlopeSource>();
        auto *raw = source.get();
        const auto stored = raw->frames;
        layer.setSource(std::move(source));
        layer.setDryDepth(0.001);
        const double factor = layer.depthToMeshUnits();
        for (int frame : {1, 0, 2, 1}) {
            layer.setCurrentTimeIndex(frame);
            const auto profile = MeshProfileSampler::buildMeshProfile(
                nullptr, &layer, {{0, -5 * factor}, {50 * factor, -5 * factor}}, 100);
            QVERIFY(profile.samples.size() >= 20);
            for (const auto &s : profile.samples) {
                QVERIFY(std::abs(s.signedDepthNow - double(stored[size_t(frame)]) * factor) < 1e-6);
                QVERIFY(std::abs(s.signedMaxDepth - double(stored.back()) * factor) < 1e-6);
                QVERIFY(std::abs(s.signedDepthNow -
                                 layer.signedDepthAtDisplayTriangle(s.displayTriIdx, s.scenePt) *
                                     factor) < 1e-9);
            }
            // These are the exact corner attributes fed to CPU and GPU contours.
            for (const auto &tri : layer.m_sceneTris)
                for (float d : {tri.dv0, tri.dv1, tri.dv2})
                    QVERIFY(std::abs(d - stored[size_t(frame)]) < 1e-6);
            if (scale == 1 && frame == 1 && !dir.isEmpty()) {
                MeshProfilePlotOptions options;
                options.setShowTimeLabel(false);
                MeshProfilePlotWidget plot;
                plot.setOptions(&options);
                plot.resize(1100, 400);
                plot.setProfile(profile);
                QImage image(plot.size(), QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::white);
                plot.render(&image);
                QVERIFY(image.save(dir + "/flowing-slope-after.png"));
            }
        }
        QCOMPARE(raw->frames, stored);
        // Same-time flux loss must not reuse a previous moving surface.
        raw->fluxEnabled = false;
        layer.refreshCurrentFrame();
        QVERIFY(std::abs(layer.m_sceneTris[0].dv0 - stored[1]) > 0.01);
        raw->fluxEnabled = true;
        layer.refreshCurrentFrame();
        QVERIFY(std::abs(layer.m_sceneTris[0].dv0 - stored[1]) < 1e-6);
        raw->frames.back() = 0.09f;
        const auto reduced = layer.maxSurfaceDepths();
        for (const auto &cell : reduced)
            for (int k = 0; k < 3; ++k)
                QVERIFY(std::abs(cell[k] - 0.09) < 1e-6);
        layer.setThinFilmDepth(0.1); // classify inclined sheet BEFORE corner projection
        for (int c = 0; c < layer.cellCount(); ++c) {
            QCOMPARE(layer.cellWaterDisplayState(c), CellWaterGeometry::DisplayState::ThinFilm);
            QVERIFY(!layer.cellHasSurface(c));
        }
        layer.setShowThinFilms(true);
        for (int c = 0; c < layer.cellCount(); ++c)
            QVERIFY(layer.cellHasSurface(c));
    }
    if (!dir.isEmpty()) {
        SWMM2DResultsLayer before;
        auto legacy = std::make_unique<FlowingSlopeSource>();
        legacy->fluxEnabled = false;
        before.setSource(std::move(legacy));
        before.setCurrentTimeIndex(1);
        MeshProfilePlotOptions options;
        options.setShowTimeLabel(false);
        MeshProfilePlotWidget plot;
        plot.setOptions(&options);
        plot.resize(1100, 400);
        plot.setProfile(
            MeshProfileSampler::buildMeshProfile(nullptr, &before, {{0, -5}, {50, -5}}, 100));
        QImage image(plot.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::white);
        plot.render(&image);
        QVERIFY(image.save(dir + "/flowing-slope-before.png"));
    }
    FlowingSlopeSource fixture;
    std::vector<double> x, y, z;
    std::vector<std::array<int, 3>> tris;
    fixture.readMeshGeometry(x, y, z, tris);
    auto live = std::make_unique<EngineMesh2DSource>(x, y, z, tris);
    for (int t = 0; t < fixture.timeCount(); ++t) {
        std::vector<float> depth, flux;
        fixture.readDepthsAt(t, depth);
        fixture.readEdgeFluxAt(t, flux);
        live->pushDepths(depth, fixture.simTimeAt(t), t);
        live->pushFlux(flux, fixture.simTimeAt(t), t);
    }
    SWMM2DResultsLayer stream;
    stream.setSource(std::move(live));
    for (int t : {2, 0, 1}) {
        stream.setCurrentTimeIndex(t);
        for (const auto &tri : stream.m_sceneTris)
            for (float depth : {tri.dv0, tri.dv1, tri.dv2})
                QVERIFY(std::abs(depth - fixture.frames[size_t(t)]) < 1e-6);
    }
}

void Test2DResultsVizFixes::thinFilmPolicyPreservesRawWaterAndPartialPools()
{
    using S = CellWaterGeometry::DisplayState;
    SWMM2DResultsLayer layer;
    layer.setDryDepth(0.001);
    auto source = std::make_unique<VfrSource>();
    auto *raw = source.get();
    source->z.assign(4, 0);
    source->frames = {{1.0f, 0.0005f}, {0.0005f, 0.003f}, {0.0f, 0.0005f}};
    const auto original = source->frames;
    layer.setSource(std::move(source));
    for (int t : {0, 2, 1, 0, 1, 2}) {
        layer.setCurrentTimeIndex(t);
        for (int c = 0; c < 2; ++c) {
            const bool visible = original[t][c] > 0.001;
            QCOMPARE(layer.cellHasSurface(c), visible);
            QCOMPARE(std::isfinite(layer.m_sceneTris[c].dv0), visible);
            QCOMPARE(layer.m_sceneTris[c].depth, original[t][c]);
        }
    }
    QCOMPARE(layer.cellWaterDisplayState(0), S::Dry);
    QCOMPARE(layer.cellWaterDisplayState(1), S::ThinFilm);
    const auto peaks = layer.maxSurfaceDepths();
    QVERIFY(std::abs(peaks[0][0] - 1.0) < 1e-6);
    QVERIFY(std::abs(peaks[1][0] - 0.003) < 1e-6); // independent of current dry frame
    QSignalSpy changed(&layer, &SWMM2DResultsLayer::waterDisplayPolicyChanged);
    const auto revision = layer.frameRevision();
    layer.setThinFilmDepth(0.005);
    QCOMPARE(changed.count(), 1);
    QVERIFY(layer.frameRevision() > revision);
    QVERIFY(std::isnan(layer.maxSurfaceDepths()[1][0])); // threshold invalidates history
    layer.setShowThinFilms(true);
    QVERIFY(layer.cellHasSurface(1));
    QVERIFY(!layer.cellHasSurface(0));
    QVERIFY(std::isfinite(layer.maxSurfaceDepths()[1][0]));
    QCOMPARE(raw->frames, original);
    layer.setShowThinFilms(false);
    layer.setThinFilmDepth(-1);
    // On a slope, a low whole-cell mean can hold a real deeper pool.
    layer.setFallbackCoordinateScale(0.3048);
    auto slope = std::make_unique<VfrSource>();
    slope->frames = {{0.00001f, 0}};
    layer.setSource(std::move(slope));
    QCOMPARE(layer.cellWaterDisplayState(0), S::PartiallyWet);
    const auto profile =
        MeshProfileSampler::buildMeshProfile(nullptr, &layer, {{0.1, 0}, {0.1, -3}}, 100);
    QVERIFY(profile.hasResults);
    bool found = false;
    for (const auto &s : profile.samples)
        if (s.triIdx == 0) {
            QCOMPARE(s.signedDepthNow,
                     layer.signedDepthAtDisplayTriangle(s.displayTriIdx, s.scenePt) *
                         layer.depthToMeshUnits());
            found = true;
        }
    QVERIFY(found);
    auto invalid = std::make_unique<VfrSource>();
    invalid->z.assign(4, 0);
    invalid->frames = {
        {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()},
        {-1.0f, 0.0f}};
    layer.setSource(std::move(invalid));
    QCOMPARE(layer.cellWaterDisplayState(0), S::Invalid);
    QCOMPARE(layer.cellWaterDisplayState(1), S::Dry);
    layer.setCurrentTimeIndex(0);
    for (int c = 0; c < 2; ++c) {
        QCOMPARE(layer.cellWaterDisplayState(c), S::Invalid);
        QVERIFY(!layer.cellHasSurface(c));
    }
}

void Test2DResultsVizFixes::thinFilmSettingsRoundTrip()
{
    SWMM2DResultsLayer layer;
    layer.setDryDepth(0.001);
    openswmmvis::ui::Swmm2DResultsStylePanel panel(&layer);
    auto *model = panel.findChild<QCheckBox *>("useModelThinFilmDepth");
    auto *depth = panel.findChild<QDoubleSpinBox *>("thinFilmDepth");
    auto *show = panel.findChild<QCheckBox *>("showThinFilms");
    QVERIFY(model);
    QVERIFY(depth);
    QVERIFY(show);
    QVERIFY(model->isChecked());
    QVERIFY(!depth->isEnabled());
    QVERIFY(!show->isChecked());
    model->setChecked(false);
    QVERIFY(depth->isEnabled());
    depth->setValue(0.005);
    QCOMPARE(layer.thinFilmDepth(), 0.005);
    show->setChecked(true);
    QVERIFY(layer.showThinFilms());
    SWMM2DResultsLayer restored;
    restored.restoreWaterDisplayPolicy(layer.waterDisplayPolicyToJson());
    QCOMPARE(restored.thinFilmDepth(), 0.005);
    QVERIFY(restored.showThinFilms());
    QVERIFY(!restored.usesModelThinFilmDepth());
    model->setChecked(true);
    layer.setDryDepth(0.002);
    QCOMPARE(depth->value(), 0.002);
    restored.setDryDepth(0.003);
    restored.restoreWaterDisplayPolicy(layer.waterDisplayPolicyToJson());
    QVERIFY(restored.usesModelThinFilmDepth());
    QCOMPARE(restored.thinFilmDepth(), 0.003);
    const auto saved = restored.waterDisplayPolicyToJson();
    restored.restoreWaterDisplayPolicy(
        {{"version", 1}, {"thinFilmDepthMetres", "bad"}, {"showThinFilms", false}});
    QCOMPARE(restored.waterDisplayPolicyToJson(), saved);
    QUndoStack undo;
    {
        openswmmvis::ui::LayerStyleDialog dialog(&restored, {}, nullptr, &undo);
        restored.setThinFilmDepth(0.05);
        restored.setShowThinFilms(false);
        dialog.reject();
        QCOMPARE(restored.waterDisplayPolicyToJson(), saved);
        QCOMPARE(undo.count(), 0);
    }
    {
        openswmmvis::ui::LayerStyleDialog dialog(&restored, {}, nullptr, &undo);
        restored.setThinFilmDepth(0.05);
        restored.setShowThinFilms(false);
        dialog.accept();
    }
    QCOMPARE(undo.count(), 1);
    undo.undo();
    QCOMPARE(restored.waterDisplayPolicyToJson(), saved);
    undo.redo();
    QCOMPARE(restored.thinFilmDepth(), 0.05);
    QVERIFY(!restored.showThinFilms());
}

void Test2DResultsVizFixes::thinFilmVisibilityCpuQsgAndPendingFrames()
{
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this fixture.
         * @param[in,out] old Previous owned root, or null for first synchronization; pass
         * ownership out of the fixture's unique_ptr before calling, since sync may reuse it.
         * @return Updated root transferred back to the caller, which owns and destroys it.
         * Run on this test's GUI thread; no concurrent rendering thread is started here.
         */
        QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
    };
    SWMM2DResultsLayer layer;
    auto source = std::make_unique<VfrSource>();
    auto *raw = source.get();
    source->z.assign(4, 0);
    source->frames = {{0.003f, 0.003f}};
    layer.setSource(std::move(source));
    layer.setDryDepth(0.001);
    layer.setVisible(true);
    QGraphicsScene scene;
    layer.populateScene(&scene, MapExtent(0, 0, 1, 1), nullptr);
    for (int pass = 0; pass < 4; ++pass) {
        for (auto *s : layer.sublayers())
            s->setVisible(false);
        if (pass < 2) {
            layer.contourBandSublayer()->setVisible(true);
            layer.contourBandSublayer()->bandStyle()->setSmoothBands(pass == 0);
        } else if (pass == 2)
            layer.cellDepthFillSublayer()->setVisible(true);
        else
            layer.smoothDepthFillSublayer()->setVisible(true);
        layer.setShowThinFilms(false);
        layer.setThinFilmDepth(0.001);
        Renderer renderer;
        renderer.setWidth(400);
        renderer.setHeight(400);
        renderer.setMapExtent(MapExtent(0, 0, 1, 1));
        renderer.setLayer(&layer);
        QSignalSpy ready(&renderer, &SWMM2DResultsQSGRenderer::contentReady);
        std::unique_ptr<QSGNode> root(renderer.sync());
        auto vertexCount = [&] {
            int count = 0;
            for (auto *n = root->firstChild(); n; n = n->nextSibling()) {
                if (n->type() != QSGNode::GeometryNodeType)
                    continue;
                auto *g = static_cast<QSGGeometryNode *>(n)->geometry();
                if (g && g->attributeCount() == 2)
                    count += g->vertexCount();
            }
            return count;
        };
        auto cpuAlpha = [&] {
            QImage img(400, 400, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter p(&img);
            scene.render(&p, QRectF(0, 0, 400, 400), QRectF(0, -1, 1, 1));
            p.end();
            return img.pixelColor(100, 300).alpha();
        };
        QVERIFY(vertexCount() > 0);
        if (pass < 2)
            QVERIFY(cpuAlpha() > 0);
        raw->frames[0] = {0.004f, 0.004f};
        layer.refreshCurrentFrame();
        root.reset(renderer.sync(root.release())); // may launch an old-policy worker
        layer.setThinFilmDepth(0.005);
        root.reset(renderer.sync(root.release()));
        QCOMPARE(vertexCount(), 0);
        if (pass < 2)
            QCOMPARE(cpuAlpha(), 0);
        if (pass == 0 && qEnvironmentVariableIntValue("OPENSWMM_QSG_ASYNC_CONTOURS") == 1) {
            QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 5000);
            root.reset(renderer.sync(root.release()));
            QCOMPARE(vertexCount(), 0);
        }
        const auto profile =
            MeshProfileSampler::buildMeshProfile(nullptr, &layer, {{0, -0.5}, {1, -0.5}});
        for (const auto &sample : profile.samples)
            QVERIFY(std::isnan(sample.signedDepthNow));
        layer.setShowThinFilms(true);
        root.reset(renderer.sync(root.release()));
        QVERIFY(vertexCount() > 0);
        if (pass < 2)
            QVERIFY(cpuAlpha() > 0);
        const auto visible =
            MeshProfileSampler::buildMeshProfile(nullptr, &layer, {{0, -0.5}, {1, -0.5}});
        for (const auto &sample : visible.samples)
            QVERIFY(std::isfinite(sample.signedDepthNow));
    }
}

void Test2DResultsVizFixes::thinFilmSavedAndLiveParity()
{
    const QString path = qEnvironmentVariable("VFR_TEST_ROAD_CULVERT");
    if (path.isEmpty())
        QSKIP("Set VFR_TEST_ROAD_CULVERT to verify the saved culvert fixture");
    auto file = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(file->open(path));
    std::vector<double> x, y, z;
    std::vector<std::array<int, 4>> cells;
    QVERIFY(file->readCells(x, y, z, cells));
    std::vector<float> depths;
    QVERIFY(file->readDepthsAt(70, depths));
    auto live = std::make_unique<EngineMesh2DSource>(x, y, z, cells);
    live->pushDepths(depths, file->simTimeAt(70), 0);
    std::vector<float> flux;
    if (file->readEdgeFluxAt(70, flux))
        live->pushFlux(flux, file->simTimeAt(70), 0);
    SWMM2DResultsLayer saved, stream;
    saved.setSource(std::move(file));
    saved.setCurrentTimeIndex(70);
    stream.setSource(std::move(live));
    stream.setCurrentTimeIndex(0);
    for (auto *layer : {&saved, &stream}) {
        layer->setDryDepth(0.001);
        layer->setThinFilmDepth(0.005);
    }
    int films = 0, partial = 0;
    for (int c = 0; c < saved.cellCount(); ++c) {
        QCOMPARE(saved.cellWaterDisplayState(c), stream.cellWaterDisplayState(c));
        QCOMPARE(saved.cellHasSurface(c), stream.cellHasSurface(c));
        if (saved.cellWaterDisplayState(c) == CellWaterGeometry::DisplayState::ThinFilm) {
            ++films;
            QVERIFY(!saved.cellHasSurface(c));
        }
        if (saved.cellWaterDisplayState(c) == CellWaterGeometry::DisplayState::PartiallyWet) {
            ++partial;
            QVERIFY(saved.cellHasSurface(c));
        }
    }
    QVERIFY(films > 0);
    QVERIFY(partial > 0);
    std::vector<float> after;
    QVERIFY(saved.source()->readDepthsAt(70, after));
    QCOMPARE(after, depths);
    const QString dir = qEnvironmentVariable("VFR_TEST_ARTIFACTS");
    if (!dir.isEmpty()) {
        QFile report(dir + "/road-culvert-film-states.txt");
        QVERIFY(report.open(QIODevice::WriteOnly));
        report.write(
            QString(
                "Frame 70; film threshold 0.005 m; %1 hidden film cells; %2 partially wet cells retained.\n"
                "Saved and live classifications agree for all %3 cells; stored depths unchanged.\n")
                .arg(films)
                .arg(partial)
                .arg(saved.cellCount())
                .toUtf8());
        for (int cell : {898, 899, 900, 901, 902, 903})
            report.write(QString("cell %1: raw depth %2 m, display state %3\n")
                             .arg(cell)
                             .arg(depths[size_t(cell)], 0, 'g', 9)
                             .arg(int(saved.cellWaterDisplayState(cell)))
                             .toUtf8());
        MeshProfilePlotOptions options;
        options.setShowMaxEnvelopeFill(false);
        options.setShowMaxEnvelopeLine(false);
        options.setShowTimeLabel(false);
        options.setLegendVisible(false);
        MeshProfilePlotWidget plot;
        plot.setOptions(&options);
        plot.resize(1000, 400);
        saved.setVisible(true);
        for (auto *sub : saved.sublayers())
            sub->setVisible(false);
        saved.contourBandSublayer()->setVisible(true);
        QGraphicsScene scene;
        saved.populateScene(&scene, MapExtent(470, 35, 535, 65), nullptr);
        for (bool show : {true, false}) {
            saved.setShowThinFilms(show);
            plot.setProfile(
                MeshProfileSampler::buildMeshProfile(nullptr, &saved, {{470, -50}, {535, -50}}));
            QImage profile(plot.size(), QImage::Format_ARGB32_Premultiplied);
            profile.fill(Qt::white);
            plot.render(&profile);
            const QString suffix = show ? "shown" : "hidden";
            QVERIFY(profile.save(dir + "/road-profile-films-" + suffix + ".png"));
            QImage map(900, 450, QImage::Format_ARGB32_Premultiplied);
            map.fill(Qt::white);
            QPainter painter(&map);
            scene.render(&painter, QRectF(0, 0, 900, 450), QRectF(470, -65, 65, 30));
            painter.end();
            QVERIFY(map.save(dir + "/road-map-films-" + suffix + ".png"));
        }
    }
}

void Test2DResultsVizFixes::smoothProfilesAndContoursShareOneSurface()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<FakeMixedSource>(0.4f, 0.2f));
    const auto profile =
        MeshProfileSampler::buildMeshProfile(nullptr, &layer, {{0, -0.5}, {2, -0.5}}, 100);
    QVERIFY(profile.samples.size() >= 4);
    bool slopes = false, sharedEdge = false;
    for (int i = 0; i < profile.samples.size(); ++i) {
        const auto &s = profile.samples[i];
        QVERIFY(std::abs(s.signedDepthNow -
                         layer.signedDepthAtDisplayTriangle(s.displayTriIdx, s.scenePt)) < 1e-12);
        QVERIFY(std::abs(s.signedMaxDepth - s.signedDepthNow) < 1e-12);
        if (i == 0)
            continue;
        const auto &before = profile.samples[i - 1];
        if (s.breakBefore && std::abs(before.chainage - s.chainage) < 1e-12) {
            QVERIFY(std::abs(before.signedDepthNow - s.signedDepthNow) < 1e-12);
            sharedEdge = true;
        } else if (!s.breakBefore && std::abs(s.signedDepthNow - before.signedDepthNow) > 0.01)
            slopes = true;
    }
    QVERIFY2(sharedEdge, "The test must cross a cell boundary");
    QVERIFY2(slopes, "The water surface is still a series of flat cell plateaus");
    const double left = layer.depthAtCellInterp(0, {1 - 1e-7, -0.5});
    const double right = layer.depthAtCellInterp(1, {1 + 1e-7, -0.5});
    QVERIFY2(std::abs(left - right) < 1e-6, "Water surface jumps at the shared wet edge");
    MeshProfilePlotOptions options;
    options.setShowMaxEnvelopeFill(false);
    options.setShowMaxEnvelopeLine(false);
    options.setShowTimeLabel(false);
    options.setLegendVisible(false);
    MeshProfilePlotWidget widget;
    widget.setOptions(&options);
    widget.resize(800, 400);
    widget.setProfile(profile);
    const QString dir = qEnvironmentVariable("VFR_TEST_ARTIFACTS");
    if (!dir.isEmpty()) {
        QImage image(widget.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::white);
        widget.render(&image);
        QVERIFY(image.save(dir + "/profile-continuous-surface.png"));
    }
}

void Test2DResultsVizFixes::smoothMaximumContainsEveryFrame()
{
    SWMM2DResultsLayer layer;
    auto source = std::make_unique<VfrSource>();
    auto *raw = source.get();
    source->z.assign(4, 0);
    source->frames = {{1.0f, 0.0f}, {0.0f, 0.2f}};
    layer.setSource(std::move(source));
    const auto maximum = layer.maxSurfaceDepths();
    for (int frame = 0; frame < 2; ++frame) {
        layer.setCurrentTimeIndex(frame);
        for (int tri = 0; tri < 2; ++tri) {
            const QPointF p = layer.m_sceneTris[tri].centroid();
            const double now = layer.signedDepthAtDisplayTriangle(tri, p);
            const double peak = layer.signedDepthAtDisplayTriangle(tri, p, maximum);
            if (std::isfinite(now))
                QVERIFY(peak >= now - 1e-12);
        }
    }
    raw->frames[1][1] = 0.05f;
    const auto reduced = layer.maxSurfaceDepths();
    QVERIFY(std::abs(reduced[1][0] - 0.05) < 1e-7);
    QVERIFY(std::abs(reduced[0][0] - 1.0) < 1e-12);
}

void Test2DResultsVizFixes::unchangedSyncKeepsSceneOrder()
{
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this fixture.
         * @param[in,out] old Previous owned root, or null for first synchronization; pass
         * ownership out of the fixture's unique_ptr before calling, since sync may reuse it.
         * @return Updated root transferred back to the caller, which owns and destroys it.
         * Run on this test's GUI thread; no concurrent rendering thread is started here.
         */
        QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
    };
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<VfrSource>());
    layer.setVisible(true);
    for (auto *sub : layer.sublayers())
        sub->setVisible(false);
    layer.smoothDepthFillSublayer()->setVisible(true);
    Renderer renderer;
    renderer.setWidth(400);
    renderer.setHeight(400);
    renderer.setMapExtent(MapExtent(0, 0, 1, 1));
    renderer.setLayer(&layer);
    std::unique_ptr<QSGNode> root(renderer.sync());
    const auto mutations = renderer.sceneOrderMutationCount();
    QVERIFY(mutations > 0);
    for (int i = 0; i < 5; ++i)
        root.reset(renderer.sync(root.release()));
    QCOMPARE(renderer.sceneOrderMutationCount(), mutations);
    layer.setCurrentTimeIndex(0);
    root.reset(renderer.sync(root.release()));
    QCOMPARE(renderer.sceneOrderMutationCount(), mutations);
    renderer.setMapExtent(MapExtent(.1, 0, 1.1, 1));
    root.reset(renderer.sync(root.release()));
    QCOMPARE(renderer.sceneOrderMutationCount(), mutations);
}

void Test2DResultsVizFixes::largeDirectFillKeepsPrimitiveChunks()
{
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this fixture.
         * @param[in,out] old Previous owned root, or null for first synchronization; pass
         * ownership out of the fixture's unique_ptr before calling, since sync may reuse it.
         * @return Updated root transferred back to the caller, which owns and destroys it.
         * Run on this test's GUI thread; no concurrent rendering thread is started here.
         */
        QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
    };
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<VfrSource>());
    layer.setVisible(true);
    for (auto *sub : layer.sublayers())
        sub->setVisible(false);
    layer.smoothDepthFillSublayer()->setVisible(true);
    constexpr int cols = 300, rows = 200;
    layer.m_sceneTris.resize(cols * rows);
    for (int i = 0; i < cols * rows; ++i) {
        auto &t = layer.m_sceneTris[i];
        const double x = i % cols, y = -(i / cols);
        t.a = {x, y};
        t.b = {x + 1, y};
        t.c = {x, y - 1};
        t.depth = t.dv0 = t.dv1 = t.dv2 = i % 2 ? .75f : .25f;
    }
    auto *style = layer.smoothDepthFillSublayer()->fillStyle();
    style->setUseCustomRange(true);
    style->setRangeMin(0);
    style->setRangeMax(1);
    style->setColorRampName(QString());
    style->setLowColor(Qt::blue);
    style->setHighColor(Qt::red);
    layer.smoothDepthFillSublayer()->setOpacity(1);
    layer.m_sceneBBox = QRectF(0, -rows, cols, rows);
    Renderer renderer;
    renderer.setWidth(600);
    renderer.setHeight(400);
    renderer.setMapExtent(MapExtent(0, 0, cols, rows));
    renderer.setLayer(&layer);
    std::unique_ptr<QSGNode> root(renderer.sync());
    size_t uniqueVertices = 0;
    auto measure = [&](bool complete = false) {
        size_t vertices = 0;
        double area = 0;
        uniqueVertices = 0;
        std::array<std::array<unsigned char, 4>, 2> colors{};
        auto visit = [&](auto &&self, QSGNode *node) -> void {
            if (node->type() == QSGNode::GeometryNodeType) {
                const auto *g = static_cast<QSGGeometryNode *>(node)->geometry();
                if (g && g->attributeCount() == 2) {
                    const ColoredVertexView v{g};
                    QVERIFY(g->vertexCount() <= 65532);
                    QCOMPARE(v.size() % 3, 0);
                    uniqueVertices += size_t(g->vertexCount());
                    if (complete && vertices == 0 && v.size() >= 6) {
                        colors[0] = {v[1].r, v[1].g, v[1].b, v[1].a};
                        colors[1] = {v[4].r, v[4].g, v[4].b, v[4].a};
                        QVERIFY(colors[0] != colors[1]);
                    }
                    for (int i = 0; i < v.size(); i += 3) {
                        area += .5 * std::abs(double(v[i + 1].x - v[i].x) * (v[i + 2].y - v[i].y) -
                                              double(v[i + 1].y - v[i].y) * (v[i + 2].x - v[i].x));
                        if (complete)
                            for (int k = 0; k < 3; ++k) {
                                const int triangle = int(vertices / 3) + i / 3;
                                QCOMPARE(v[i + k].x, float(triangle % cols + (k == 1) - cols / 2));
                                QCOMPARE(v[i + k].y,
                                         float(-(triangle / cols) - (k == 2) + rows / 2));
                                QCOMPARE((std::array<unsigned char, 4>{v[i + k].r, v[i + k].g,
                                                                       v[i + k].b, v[i + k].a}),
                                         colors[size_t(triangle % 2)]);
                            }
                    }
                    vertices += size_t(v.size());
                }
            }
            for (auto *child = node->firstChild(); child; child = child->nextSibling())
                self(self, child);
        };
        visit(visit, root.get());
        return std::make_pair(vertices, area);
    };
    const auto full = measure(true);
    QCOMPARE(full.first, size_t(cols * rows * 3));
    QCOMPARE(full.second, .5 * cols * rows);
    QVERIFY2(uniqueVertices < full.first, "Direct fills still duplicate every GPU vertex");
    renderer.setMapExtent(MapExtent(0, 0, 2, 2));
    root.reset(renderer.sync(root.release()));
    const auto small = measure();
    QVERIFY(small.first > 0);
    QVERIFY(small.first < 65532);
    renderer.setMapExtent(MapExtent(0, 0, cols, rows));
    root.reset(renderer.sync(root.release()));
    QCOMPARE(measure(true), full);
}

void Test2DResultsVizFixes::waterSnapshotTracksWetArea()
{
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this fixture.
         * @param[in,out] old Previous owned root, or null for first synchronization; pass
         * ownership out of the fixture's unique_ptr before calling, since sync may reuse it.
         * @return Updated root transferred back to the caller, which owns and destroys it.
         * Run on this test's GUI thread; no concurrent rendering thread is started here.
         */
        QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
    };
    auto source = std::make_unique<VfrSource>();
    source->frames = {{0.4921875f, 0}, {0, 0}, {0, 0.0703125f}, {0.4921875f, 0.0703125f}};
    SWMM2DResultsLayer layer;
    layer.setSource(std::move(source));
    layer.setVisible(true);
    for (auto *sub : layer.sublayers())
        sub->setVisible(false);
    layer.smoothDepthFillSublayer()->setVisible(true);
    Renderer renderer;
    renderer.setWidth(400);
    renderer.setHeight(400);
    renderer.setMapExtent(MapExtent(0, 0, 1, 1));
    renderer.setLayer(&layer);
    std::unique_ptr<QSGNode> root;
    const size_t counts[] = {1, 0, 1, 2};
    for (int frame : {0, 1, 2, 3, 0}) {
        layer.setCurrentTimeIndex(frame);
        root.reset(renderer.sync(root.release()));
        QCOMPARE(renderer.displayedFrameRevision(), layer.frameRevision());
        QCOMPARE(renderer.retainedWaterTriangleCount(), counts[frame]);
        QCOMPARE(renderer.retainedWaterAttributeBytes(), size_t(0));
    }
}

void Test2DResultsVizFixes::mapFillsStopAtExactShoreline()
{
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this fixture.
         * @param[in,out] old Previous owned root, or null for first synchronization; pass
         * ownership out of the fixture's unique_ptr before calling, since sync may reuse it.
         * @return Updated root transferred back to the caller, which owns and destroys it.
         * Run on this test's GUI thread; no concurrent rendering thread is started here.
         */
        QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
    };
    SWMM2DResultsLayer layer;
    auto source = std::make_unique<VfrSource>();
    auto *raw = source.get();
    layer.setSource(std::move(source));
    layer.setVisible(true);
    for (int pass = 0; pass < 4; ++pass) {
        raw->frames[0][0] = 0.4921875f;
        layer.refreshCurrentFrame();
        for (auto *sub : layer.sublayers())
            sub->setVisible(false);
        if (pass < 2) {
            layer.contourBandSublayer()->setVisible(true);
            layer.contourBandSublayer()->bandStyle()->setSmoothBands(pass == 0);
        } else if (pass == 2)
            layer.cellDepthFillSublayer()->setVisible(true);
        else
            layer.smoothDepthFillSublayer()->setVisible(true);
        Renderer renderer;
        renderer.setWidth(400);
        renderer.setHeight(400);
        renderer.setMapExtent(MapExtent(0, 0, 1, 1));
        renderer.setLayer(&layer);
        QSignalSpy ready(&renderer, &SWMM2DResultsQSGRenderer::contentReady);
        std::unique_ptr<QSGNode> root(renderer.sync());
        QVERIFY(root);
        auto measure = [&]() {
            double area = 0, minY = 1;
            for (QSGNode *child = root->firstChild(); child; child = child->nextSibling()) {
                if (child->type() != QSGNode::GeometryNodeType)
                    continue;
                const auto *g = static_cast<QSGGeometryNode *>(child)->geometry();
                if (!g || g->vertexCount() == 0 || g->attributeCount() != 2)
                    continue;
                const ColoredVertexView v{g};
                for (int i = 0; i < v.size(); i += 3) {
                    for (int k = 0; k < 3; ++k)
                        minY = std::min(minY, double(v[i + k].y));
                    area += 0.5 * std::abs(double(v[i + 1].x - v[i].x) * (v[i + 2].y - v[i].y) -
                                           double(v[i + 1].y - v[i].y) * (v[i + 2].x - v[i].x));
                }
            }
            return std::make_pair(area, minY);
        };
        const double shore = 1.5 / 4.0;
        auto [area, minY] = measure();
        QVERIFY2(std::abs(minY - (0.5 - shore)) < 1e-6,
                 "Map pass extended uphill past its wet boundary");
        QVERIFY2(std::abs(area - (shore - 0.5 * shore * shore)) < 1e-6,
                 "Map pass filled dry terrain or drew overlapping base water");
        // Same timestamp, lower stored volume: the renderer must discard
        // cached contours even though its time index and ramp are unchanged.
        raw->frames[0][0] = 0.1f;
        layer.refreshCurrentFrame();
        root.reset(renderer.sync(root.release()));
        if (pass == 0 && qEnvironmentVariableIntValue("OPENSWMM_QSG_ASYNC_CONTOURS") == 1) {
            // Keep the complete previous shoreline until the replacement is ready.
            QCOMPARE(measure(), std::make_pair(area, minY));
            QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 5000);
            root.reset(renderer.sync(root.release()));
        }
        const auto smaller = measure();
        QVERIFY(smaller.first < area);
        QVERIFY(smaller.second > minY);
    }
}

void Test2DResultsVizFixes::contourAnimationPublishesCompleteFrames()
{
    if (qEnvironmentVariableIntValue("OPENSWMM_QSG_ASYNC_CONTOURS") != 1)
        QSKIP("Run with OPENSWMM_QSG_ASYNC_CONTOURS=1 to exercise worker handoff");
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this fixture.
         * @param[in,out] old Previous owned root, or null for first synchronization; pass
         * ownership out of the fixture's unique_ptr before calling, since sync may reuse it.
         * @return Updated root transferred back to the caller, which owns and destroys it.
         * Run on this test's GUI thread; no concurrent rendering thread is started here.
         */
        QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
    };
    SWMM2DResultsLayer layer;
    auto source = std::make_unique<FlowVfrSource>();
    auto *raw = source.get();
    layer.setSource(std::move(source));
    layer.setMaxDepth(2.0); // fixed scale also permits dry/re-wet frames below
    layer.setVisible(true);
    for (auto *sub : layer.sublayers())
        sub->setVisible(false);
    layer.contourBandSublayer()->setVisible(true);
    layer.isolineSublayer()->setVisible(true);
    layer.isolineSublayer()->isolineStyle()->setLabels(false);
    layer.velocityVectorSublayer()->setVisible(true);
    layer.smoothDepthFillSublayer()->setVisible(true); // must use the same frame
    Renderer renderer;
    renderer.setWidth(400);
    renderer.setHeight(400);
    renderer.setMapExtent(MapExtent(0, 0, 1, 1));
    renderer.setLayer(&layer);
    QSignalSpy ready(&renderer, &SWMM2DResultsQSGRenderer::contentReady);
    std::unique_ptr<QSGNode> root(renderer.sync());
    auto signature = [&](bool colored) {
        QByteArray bytes;
        for (auto *child = root->firstChild(); child; child = child->nextSibling()) {
            if (child->type() != QSGNode::GeometryNodeType)
                continue;
            const auto *g = static_cast<QSGGeometryNode *>(child)->geometry();
            if (!g || (g->attributeCount() == 2) != colored)
                continue;
            bytes.append(reinterpret_cast<const char *>(g->vertexData()),
                         g->vertexCount() * g->sizeOfVertex());
        }
        return bytes;
    };
    const auto initialFill = signature(true), initialLines = signature(false);
    QVERIFY(!initialFill.isEmpty());
    QVERIFY(!initialLines.isEmpty());
    QCOMPARE(renderer.displayedFrameRevision(), layer.frameRevision());
    raw->speed = -1.0f;
    raw->frames[0][0] = 0.1f;
    layer.refreshCurrentFrame();
    const auto firstReplacement = layer.frameRevision();
    root.reset(renderer.sync(root.release()));
    QCOMPARE(signature(true), initialFill);
    QCOMPARE(signature(false), initialLines);
    renderer.setMapExtent(MapExtent(0.2, 0, 1.2, 1));
    root.reset(renderer.sync(root.release()));
    QCOMPARE(signature(true), initialFill);
    QCOMPARE(signature(false), initialLines);
    renderer.setMapExtent(MapExtent(0, 0, 1, 1));
    // A faster producer must neither queue every snapshot nor starve the map.
    raw->frames[0][0] = 0.25f;
    layer.refreshCurrentFrame();
    root.reset(renderer.sync(root.release()));
    raw->frames[0][0] = 0.35f;
    layer.refreshCurrentFrame();
    root.reset(renderer.sync(root.release()));
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 5000);
    root.reset(renderer.sync(root.release()));
    QCOMPARE(renderer.displayedFrameRevision(), firstReplacement);
    QVERIFY(signature(true) != initialFill);
    QVERIFY(signature(false) != initialLines);
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 1, 5000);
    root.reset(renderer.sync(root.release()));
    QCOMPARE(renderer.displayedFrameRevision(), layer.frameRevision());
    // Completed empty geometry is a real dry frame, never a cache miss.
    raw->frames[0][0] = 0;
    layer.refreshCurrentFrame();
    root.reset(renderer.sync(root.release()));
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 2, 5000);
    root.reset(renderer.sync(root.release()));
    QVERIFY(signature(true).isEmpty());
    QVERIFY(signature(false).isEmpty());
    QCOMPARE(renderer.displayedFrameRevision(), layer.frameRevision());
    // Style edits bootstrap the requested frame; a pending older result cannot undo it.
    raw->frames[0][0] = 0.2f;
    layer.refreshCurrentFrame();
    root.reset(renderer.sync(root.release()));
    raw->frames[0][0] = 0.4f;
    layer.refreshCurrentFrame();
    layer.contourBandSublayer()->bandStyle()->setBandCount(5);
    root.reset(renderer.sync(root.release()));
    const auto editedFill = signature(true), editedLines = signature(false);
    QCOMPARE(renderer.displayedFrameRevision(), layer.frameRevision());
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 3, 5000);
    root.reset(renderer.sync(root.release()));
    QCOMPARE(signature(true), editedFill);
    QCOMPARE(signature(false), editedLines);
    // A layer switch while work is pending must reject the old mesh/source.
    raw->frames[0][0] = 0.3f;
    layer.refreshCurrentFrame();
    root.reset(renderer.sync(root.release()));
    SWMM2DResultsLayer other;
    other.setSource(std::make_unique<VfrSource>());
    other.setVisible(true);
    renderer.setLayer(&other);
    root.reset(renderer.sync(root.release()));
    const auto otherFill = signature(true), otherLines = signature(false);
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 4, 5000);
    root.reset(renderer.sync(root.release()));
    QCOMPARE(signature(true), otherFill);
    QCOMPARE(signature(false), otherLines);
    renderer.finishPendingCapture();
    root.reset(renderer.sync(root.release()));
    const int settled = ready.count();
    QTest::qWait(75);
    QCOMPARE(ready.count(), settled);
    QVERIFY(renderer.captureReady());
}

void Test2DResultsVizFixes::contourSnapshotsSurviveStyleAndFrameChanges()
{
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this fixture.
         * @param[in,out] old Previous owned root, or null for first synchronization; pass
         * ownership out of the fixture's unique_ptr before calling, since sync may reuse it.
         * @return Updated root transferred back to the caller, which owns and destroys it.
         * Run on this test's GUI thread; no concurrent rendering thread is started here.
         */
        QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
    };
    SWMM2DResultsLayer layer;
    auto source = std::make_unique<FlowVfrSource>();
    auto *raw = source.get();
    layer.setSource(std::move(source));
    layer.setMaxDepth(2);
    layer.setVisible(true);
    const auto setup = [&](Renderer &r) {
        r.setWidth(400);
        r.setHeight(400);
        r.setMapExtent(MapExtent(0, 0, 1, 1));
        r.setLayer(&layer);
    };
    const auto signature = [](QSGNode *root) {
        QByteArray bytes;
        auto visit = [&](auto &&self, QSGNode *node) -> void {
            if (node->type() == QSGNode::GeometryNodeType) {
                const auto *g = static_cast<QSGGeometryNode *>(node)->geometry();
                if (g) {
                    bytes.append(reinterpret_cast<const char *>(g->vertexData()),
                                 g->vertexCount() * g->sizeOfVertex());
                    bytes.append(reinterpret_cast<const char *>(g->indexData()),
                                 g->indexCount() * g->sizeOfIndex());
                }
            }
            for (auto *child = node->firstChild(); child; child = child->nextSibling())
                self(self, child);
        };
        visit(visit, root);
        return bytes;
    };
    Renderer renderer;
    setup(renderer);
    std::unique_ptr<QSGNode> root;
    // Alternate immediate fills, contour-only snapshots, and companion fills
    // through dry/re-wet frames. Reused storage must match a fresh renderer.
    for (int round = 0; round < 3; ++round)
        for (int mode : {0, 1, 2, 1}) {
            for (auto *sub : layer.sublayers())
                sub->setVisible(false);
            layer.contourBandSublayer()->setVisible(mode != 0);
            layer.smoothDepthFillSublayer()->setVisible(mode != 1);
            for (float depth : {0.15f, 0.0f, 0.7f, 0.35f}) {
                raw->frames[0][0] = depth;
                layer.refreshCurrentFrame();
                root.reset(renderer.sync(root.release()));
                renderer.finishPendingCapture();
                root.reset(renderer.sync(root.release()));
                QCOMPARE(renderer.displayedFrameRevision(), layer.frameRevision());
                if (mode != 2)
                    QCOMPARE(renderer.retainedWaterAttributeBytes(), size_t(0));
                else if (renderer.retainedWaterTriangleCount() > 0)
                    QVERIFY(renderer.retainedWaterAttributeBytes() > 0);
                Renderer fresh;
                setup(fresh);
                std::unique_ptr<QSGNode> reference(fresh.sync());
                fresh.finishPendingCapture();
                reference.reset(fresh.sync(reference.release()));
                QCOMPARE(signature(root.get()), signature(reference.get()));
            }
        }
}

// Renderer-only scale fixture: fitted corners are supplied directly so this
// measures synchronization/contouring independently of the surface solver.
void Test2DResultsVizFixes::largeContoursNeverMarchDuringSync()
{
    if (qEnvironmentVariableIsSet("OPENSWMM_QSG_ASYNC_CONTOURS") &&
        qEnvironmentVariableIntValue("OPENSWMM_QSG_ASYNC_CONTOURS") == 0)
        QSKIP("This regression requires the default or enabled background worker");
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this fixture.
         * @param[in,out] old Previous owned root, or null for first synchronization; pass
         * ownership out of the fixture's unique_ptr before calling, since sync may reuse it.
         * @return Updated root transferred back to the caller, which owns and destroys it.
         * Run on this test's GUI thread; no concurrent rendering thread is started here.
         */
        QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
    };
    SWMM2DResultsLayer layer;
    auto source = std::make_unique<FlowVfrSource>();
    auto *raw = source.get();
    layer.setSource(std::move(source));
    layer.setVisible(true);
    for (auto *sub : layer.sublayers())
        sub->setVisible(false);
    layer.contourBandSublayer()->setVisible(true);
    layer.isolineSublayer()->setVisible(true);
    layer.isolineSublayer()->isolineStyle()->setLabels(false);
    int count = qEnvironmentVariableIntValue("OPENSWMM_RENDER_TEST_TRIANGLES");
    count = std::max(60000, count);
    const int cols = 1600, rows = (count + cols - 1) / cols;
    auto expand = [&] {
        const auto fitted = layer.m_sceneTris.front();
        layer.m_sceneTris.resize(count);
        for (int i = 0; i < count; ++i) {
            auto t = fitted;
            const double x = i % cols, y = -(i / cols);
            t.a = QPointF(x, y);
            t.b = QPointF(x + 1, y);
            t.c = QPointF(x, y - 1);
            layer.m_sceneTris[i] = t;
        }
        layer.m_sceneBBox = QRectF(0, -rows, cols, rows);
    };
    expand();
    Renderer renderer;
    renderer.setWidth(800);
    renderer.setHeight(500);
    renderer.setMapExtent(MapExtent(0, 0, 16, 10));
    renderer.setLayer(&layer);
    QSignalSpy ready(&renderer, &SWMM2DResultsQSGRenderer::contentReady);
    QElapsedTimer timer;
    timer.start();
    std::unique_ptr<QSGNode> root(renderer.sync());
    qInfo() << "scale triangles" << count << "initial sync ms" << timer.nsecsElapsed() / 1e6;
    // Before the fix this already presents the frame: marching was inline.
    QVERIFY(renderer.displayedFrameRevision() != layer.frameRevision());
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 10000);
    root.reset(renderer.sync(root.release()));
    QCOMPARE(renderer.displayedFrameRevision(), layer.frameRevision());
    qInfo() << "initial presented ms" << timer.nsecsElapsed() / 1e6;
    ready.clear();
    const auto oldFrame = renderer.displayedFrameRevision();
    for (float depth : {0.4f, 0.6f, 0.8f}) {
        layer.m_sceneTris.resize(2);
        raw->frames[0][0] = depth;
        layer.refreshCurrentFrame();
        expand();
        // Auto-range growth must not force synchronous work or reject every
        // completed intermediate frame while the producer keeps advancing.
        layer.setMaxDepth(depth * 10);
        timer.restart();
        root.reset(renderer.sync(root.release()));
        qInfo() << "replacement sync ms" << timer.nsecsElapsed() / 1e6;
        QCOMPARE(renderer.displayedFrameRevision(), oldFrame);
    }
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 10000);
    root.reset(renderer.sync(root.release()));
    QVERIFY(renderer.displayedFrameRevision() > oldFrame);
    for (int i = 0; i < 20 && renderer.displayedFrameRevision() != layer.frameRevision(); ++i) {
        QTest::qWait(20);
        root.reset(renderer.sync(root.release()));
    }
    QCOMPARE(renderer.displayedFrameRevision(), layer.frameRevision());
    // Supersede a coverage request before delivering its completion. Reject
    // the old packet, then show only the newly requested side of the mesh.
    for (int pass = 0; pass < 3; ++pass) {
        const double finalX = 40 + 40 * pass;
        int before = ready.count();
        renderer.setMapExtent(MapExtent(800, 0, 816, 10));
        root.reset(renderer.sync(root.release()));
        renderer.setMapExtent(MapExtent(finalX, 0, finalX + 16, 10));
        root.reset(renderer.sync(root.release()));
        QTRY_VERIFY_WITH_TIMEOUT(ready.count() > before, 10000);
        before = ready.count();
        root.reset(renderer.sync(root.release()));
        QTRY_VERIFY_WITH_TIMEOUT(ready.count() > before, 10000);
        root.reset(renderer.sync(root.release()));
        QCOMPARE(renderer.displayedFrameRevision(), layer.frameRevision());
        QVERIFY(renderer.captureReady());
        size_t vertices = 0;
        auto check = [&](auto &&self, QSGNode *node) -> void {
            if (node->type() == QSGNode::GeometryNodeType) {
                const auto *g = static_cast<QSGGeometryNode *>(node)->geometry();
                if (g && g->attributeCount() == 2)
                    for (int i = 0; i < g->vertexCount(); ++i) {
                        const double x =
                            g->vertexDataAsColoredPoint2D()[i].x + layer.m_sceneBBox.center().x();
                        QVERIFY(x >= finalX - 10 && x <= finalX + 26);
                        ++vertices;
                    }
            }
            for (auto *child = node->firstChild(); child; child = child->nextSibling())
                self(self, child);
        };
        check(check, root.get());
        QVERIFY(vertices > 0);
    }
    // Pan outside the prepared coverage: recompute the newly exposed area.
    renderer.setMapExtent(MapExtent(800, 0, 816, 10));
    const int before = ready.count();
    root.reset(renderer.sync(root.release()));
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > before, 10000);
    root.reset(renderer.sync(root.release()));
    int vertices = 0;
    for (auto *child = root->firstChild(); child; child = child->nextSibling())
        if (child->type() == QSGNode::GeometryNodeType) {
            auto *g = static_cast<QSGGeometryNode *>(child)->geometry();
            if (g)
                vertices += g->vertexCount();
        }
    QVERIFY(vertices > 0);
    // Geometry is proportional to the view rather than the 1.6M-cell domain.
    QVERIFY(vertices < 100000);
    // Same-time style replacement also runs in the background and cannot be
    // undone by an earlier completed job.
    const int styleBefore = ready.count();
    layer.contourBandSublayer()->bandStyle()->setBandCount(5);
    root.reset(renderer.sync(root.release()));
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > styleBefore, 10000);
    root.reset(renderer.sync(root.release()));
    QCOMPARE(renderer.displayedFrameRevision(), layer.frameRevision());
    // All-dry is a completed empty result, not a reason to retain stale flood.
    layer.m_sceneTris.resize(2);
    raw->frames[0][0] = 0;
    layer.refreshCurrentFrame();
    expand();
    const int dryBefore = ready.count();
    root.reset(renderer.sync(root.release()));
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > dryBefore, 10000);
    root.reset(renderer.sync(root.release()));
    for (auto *child = root->firstChild(); child; child = child->nextSibling())
        if (child->type() == QSGNode::GeometryNodeType) {
            auto *g = static_cast<QSGGeometryNode *>(child)->geometry();
            if (g)
                QCOMPARE(g->vertexCount(), 0);
        }
    if (qEnvironmentVariableIntValue("OPENSWMM_RENDER_TEST_OVERVIEW") == 1) {
        layer.m_sceneTris.resize(2);
        raw->frames[0][0] = 0.8f;
        layer.refreshCurrentFrame();
        expand();
        renderer.setMapExtent(MapExtent(0, 0, cols, rows));
        const int overviewBefore = ready.count();
        timer.restart();
        root.reset(renderer.sync(root.release()));
        qInfo() << "overview request sync ms" << timer.nsecsElapsed() / 1e6;
        QTRY_VERIFY_WITH_TIMEOUT(ready.count() > overviewBefore, 60000);
        qInfo() << "overview worker ready ms" << timer.nsecsElapsed() / 1e6;
        timer.restart();
        root.reset(renderer.sync(root.release()));
        qInfo() << "overview presentation sync ms" << timer.nsecsElapsed() / 1e6;
        QCOMPARE(renderer.displayedFrameRevision(), layer.frameRevision());
    }
}

void Test2DResultsVizFixes::depthClassificationRemainsStableDuringPlayback()
{
    using namespace OpenSWMM::Render;
    auto source = std::make_unique<VfrSource>();
    source->frames = {{0.8f, 0.0f}, {0.1f, 0.15f}};
    SWMM2DResultsLayer layer;
    layer.setSource(std::move(source));
    const double maximum = layer.maxDepth();
    QVERIFY(maximum > 0.8); // surface depth, not the cell mean
    ClassificationScheme scheme;
    scheme.setMethod(BinMethod::Quantile);
    scheme.setClassCount(3);
    const auto samples = layer.depthClassificationSamples(scheme);
    const auto edges = scheme.levelEdges(layer.dryDepth(), maximum, samples);
    for (int t : {0, 1, 0, 1}) {
        layer.setCurrentTimeIndex(t);
        QCOMPARE(layer.maxDepth(), maximum);
        QCOMPARE(layer.depthClassificationSamples(scheme), samples);
        QCOMPARE(
            scheme.levelEdges(layer.dryDepth(), maximum, layer.depthClassificationSamples(scheme)),
            edges);
        for (const auto &tri : layer.m_sceneTris)
            for (float d : {tri.dv0, tri.dv1, tri.dv2})
                if (std::isfinite(d))
                    QVERIFY(d <= maximum);
    }
    scheme.setRangeMode(RangeMode::PerFrameAutoStretch);
    const auto perFrame = layer.depthClassificationSamples(scheme);
    layer.setCurrentTimeIndex(0);
    QVERIFY(layer.depthClassificationSamples(scheme) != perFrame);
    layer.setMaxDepth(7.0);
    layer.setCurrentTimeIndex(1);
    QCOMPARE(layer.maxDepth(), 7.0); // explicit user range is preserved
}

void Test2DResultsVizFixes::cpuContoursStopAtExactShoreline()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<VfrSource>());
    layer.setVisible(true);
    for (auto *sub : layer.sublayers())
        sub->setVisible(false);
    layer.contourBandSublayer()->setVisible(true);
    QGraphicsScene scene;
    layer.populateScene(&scene, MapExtent(0, 0, 1, 1), nullptr);
    for (bool smooth : {false, true}) {
        layer.contourBandSublayer()->bandStyle()->setSmoothBands(smooth);
        QImage image(400, 400, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        scene.render(&painter, QRectF(0, 0, 400, 400), QRectF(0, -1, 1, 1));
        painter.end();
        QVERIFY(image.pixelColor(100, 320).alpha() > 0); // y=.2, wet
        QCOMPARE(image.pixelColor(100, 240).alpha(), 0); // y=.4, uphill/dry
        QCOMPARE(image.pixelColor(360, 320).alpha(), 0); // dry adjacent cell
        const QString dir = qEnvironmentVariable("VFR_TEST_ARTIFACTS");
        if (!dir.isEmpty())
            QVERIFY(image.save(dir + (smooth ? "/map-smooth-bands.png" : "/map-flat-bands.png")));
    }
    layer.depopulateScene(&scene);
}

void Test2DResultsVizFixes::boundaryProfileKeepsWetSideAcrossFrames()
{
    auto source = std::make_unique<VfrSource>();
    source->frames = {{0, 0.0703125f}, {0.4921875f, 0}, {0, 0}, {0.4921875f, 0.0703125f}};
    SWMM2DResultsLayer layer;
    layer.setSource(std::move(source));
    for (const QVector<QPointF> path :
         {QVector<QPointF>{{1, 0}, {0, -1}}, QVector<QPointF>{{0, -1}, {1, 0}}}) {
        layer.setCurrentTimeIndex(0);
        const auto profile = MeshProfileSampler::buildMeshProfile(nullptr, &layer, path);
        QCOMPARE(profile.samples.size(), 2);
        for (const auto &s : profile.samples)
            QVERIFY(s.boundaryTriIdx >= 0);
        for (int t : {0, 1, 2, 3}) {
            layer.setCurrentTimeIndex(t);
            for (const auto &s : profile.samples) {
                const double d = MeshProfileSampler::signedWaterDepth(&layer, s.displayTriIdx,
                                                                      s.boundaryTriIdx, s.scenePt);
                if (t == 2) {
                    QVERIFY(std::isnan(d));
                    continue;
                }
                // Exact lake-at-rest stage, even with a dry cell on one side
                // and independently when both cells have matching volumes.
                QVERIFY(std::abs(s.ground + d - 1.5) < 1e-6);
                QVERIFY(s.signedMaxDepth >= d - 1e-6);
            }
        }
        layer.setCurrentTimeIndex(0);
        QCOMPARE(layer.depthAtCellInterp(0, {0.1, -0.1}), 0.0f);
    }
}

void Test2DResultsVizFixes::directFillRangesClipAndSaturateQsg()
{
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Build a fresh scene-graph root through the protected fixture hook.
         * @return Root owned by the caller; no previous tree is supplied. The test
         * calls this on the GUI thread without a concurrent rendering thread.
         */
        QSGNode *sync() { return updatePaintNode(nullptr, nullptr); }
    };
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<VfrSource>());
    layer.setVisible(true);
    for (bool smooth : {false, true})
        for (double minimum : {0.25, 0.75, 2.0}) {
            for (auto *sub : layer.sublayers())
                sub->setVisible(false);
            auto *style = smooth ? layer.smoothDepthFillSublayer()->fillStyle()
                                 : layer.cellDepthFillSublayer()->fillStyle();
            if (smooth)
                layer.smoothDepthFillSublayer()->setVisible(true);
            else
                layer.cellDepthFillSublayer()->setVisible(true);
            style->setUseCustomRange(true);
            style->setRangeMin(minimum);
            style->setRangeMax(minimum + 0.2);
            style->setColorRampName(QString());
            style->setLowColor(Qt::blue);
            style->setHighColor(Qt::red);
            Renderer renderer;
            renderer.setWidth(400);
            renderer.setHeight(400);
            renderer.setMapExtent(MapExtent(0, 0, 1, 1));
            renderer.setLayer(&layer);
            std::unique_ptr<QSGNode> root(renderer.sync());
            double area = 0, saturatedArea = 0;
            for (auto *node = root->firstChild(); node; node = node->nextSibling()) {
                if (node->type() != QSGNode::GeometryNodeType)
                    continue;
                const auto *g = static_cast<QSGGeometryNode *>(node)->geometry();
                if (!g || g->attributeCount() != 2)
                    continue;
                const ColoredVertexView v{g};
                for (int i = 0; i + 2 < v.size(); i += 3) {
                    const double a = std::abs((v[i + 1].x - v[i].x) * (v[i + 2].y - v[i].y) -
                                              (v[i + 1].y - v[i].y) * (v[i + 2].x - v[i].x)) *
                                     0.5;
                    area += a;
                    bool saturated = true;
                    for (int j = 0; j < 3; ++j) {
                        // QSG coordinates are relative to the scene's center.
                        const double depth = 1.5 - 4 * (0.5 - v[i + j].y);
                        if (smooth)
                            QVERIFY(depth >= minimum - 1e-6);
                        if (smooth && depth >= minimum + 0.2 - 1e-6) {
                            QCOMPARE(v[i + j].g, uchar(0));
                            QCOMPARE(v[i + j].b, uchar(0));
                            QCOMPARE(v[i + j].r, v[i + j].a);
                        } else
                            saturated = false;
                    }
                    if (saturated)
                        saturatedArea += a;
                }
            }
            const double y =
                smooth ? std::max(0.0, (1.5 - minimum) / 4) : (minimum <= 0.4921875 ? 1.5 / 4 : 0);
            QVERIFY(std::abs(area - (y - y * y / 2)) < 1e-6);
            if (smooth) {
                const double ymax = std::max(0.0, (1.5 - minimum - 0.2) / 4);
                QVERIFY(std::abs(saturatedArea - (ymax - ymax * ymax / 2)) < 1e-6);
            }
        }
}

void Test2DResultsVizFixes::contourRangesSaturateCpuAndQsg()
{
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        /* @brief Expose the protected scene-graph synchronization hook for this fixture.
         * @param[in,out] old Previous owned root, or null for first synchronization; pass
         * ownership out of the fixture's unique_ptr before calling, since sync may reuse it.
         * @return Updated root transferred back to the caller, which owns and destroys it.
         * Run on this test's GUI thread; no concurrent rendering thread is started here.
         */
        QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
    };
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<VfrSource>());
    layer.setVisible(true);
    for (auto *sub : layer.sublayers())
        sub->setVisible(false);
    auto *bands = layer.contourBandSublayer();
    bands->setVisible(true);
    auto *style = bands->bandStyle();
    style->setUseCustomRange(true);
    auto scheme = style->scheme();
    scheme.setMethod(OpenSWMM::Render::BinMethod::Manual);
    scheme.setManualBreaks({0.15, 0.3, 0.6});
    scheme.setColorOverride(1, QColor(13, 87, 173));
    style->setScheme(scheme);
    QGraphicsScene scene;
    layer.populateScene(&scene, MapExtent(0, 0, 1, 1), nullptr);
    Renderer renderer;
    renderer.setWidth(400);
    renderer.setHeight(400);
    renderer.setMapExtent(MapExtent(0, 0, 1, 1));
    renderer.setLayer(&layer);
    std::unique_ptr<QSGNode> root;
    for (bool smooth : {false, true}) {
        style->setSmoothBands(smooth);
        // Above maximum, below minimum, and a color range wholly below dry cutoff.
        for (const auto range :
             {QPointF(0.1, 0.2), QPointF(2, 3), QPointF(0.25, 0.5), QPointF(0, 0.00001)}) {
            style->setRangeMin(range.x());
            style->setRangeMax(range.y());
            QImage img(400, 400, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter p(&img);
            scene.render(&p, QRectF(0, 0, 400, 400), QRectF(0, -1, 1, 1));
            p.end();
            const QColor actual = img.pixelColor(100, 320); // depth 0.7, above max or below min
            const auto edges = style->scheme().levelEdges(0, layer.maxDepth());
            const int count = edges.size() - 1;
            const double sample = smooth ? 0.7 : 0.4921875;
            const bool hidden = sample < range.x();
            if (hidden)
                QCOMPARE(actual.alpha(), 0);
            else {
                const QColor expected = style->colorForBand(
                    OpenSWMM::Render::ClassificationScheme::classIndexFor(sample, edges), count);
                QVERIFY(actual.alpha() > 0);
                QVERIFY(std::abs(actual.red() - expected.red()) <= 2);
                QVERIFY(std::abs(actual.green() - expected.green()) <= 2);
                QVERIFY(std::abs(actual.blue() - expected.blue()) <= 2);
            }
            QCOMPARE(img.pixelColor(100, 240).alpha(), 0); // physical dry area still hidden
            root.reset(renderer.sync(root.release()));
            double area = 0;
            for (auto *n = root->firstChild(); n; n = n->nextSibling()) {
                if (n->type() != QSGNode::GeometryNodeType)
                    continue;
                auto *g = static_cast<QSGGeometryNode *>(n)->geometry();
                if (!g || g->attributeCount() != 2)
                    continue;
                const ColoredVertexView v{g};
                for (int i = 0; i + 2 < v.size(); i += 3)
                    area += std::abs((v[i + 1].x - v[i].x) * (v[i + 2].y - v[i].y) -
                                     (v[i + 1].y - v[i].y) * (v[i + 2].x - v[i].x)) *
                            0.5;
            }
            const double y = smooth ? std::clamp((1.5 - range.x()) / 4.0, 0.0, 1.5 / 4.0)
                                    : (0.4921875 < range.x() ? 0.0 : 1.5 / 4.0);
            QVERIFY2(std::abs(area - (y - y * y / 2)) < 1e-6,
                     "Minimum did not clip the expected scalar area");
            const QString dir = qEnvironmentVariable("SWMMVIS_SHORELINE_ARTIFACT_DIR");
            if (!dir.isEmpty() && range == QPointF(0.1, 0.2))
                QVERIFY(img.save(dir + (smooth ? "/contours-saturated-smooth.png"
                                               : "/contours-saturated-flat.png")));
        }
    }
    layer.depopulateScene(&scene);
}

void Test2DResultsVizFixes::cellVfrKeepsDryNeighborsDry()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<VfrSource>());
    layer.setCurrentTimeIndex(0);
    const auto &t = layer.m_sceneTris[0];
    QVERIFY(std::abs(t.dv0 - 1.5) < 1e-6);
    QVERIFY(std::abs(t.dv1 - 1.5) < 1e-6);
    QVERIFY(std::abs(t.dv2 + 2.5) < 1e-6);
    QCOMPARE(layer.depthAtCellInterp(0, {0.3, -0.4}), 0.0f);
    QVERIFY(std::abs(layer.depthAtCellInterp(0, {0.35, -0.3}) - 0.3) < 1e-6);
    QVERIFY(!layer.cellHasSurface(1));
    QVERIFY(std::isnan(layer.m_sceneTris[1].dv0));
    QCOMPARE(layer.depthAtCellInterp(1, {0.9, -0.2}), 0.0f);
    // The source's incompatible node field (100 m) is deliberately ignored.
    QVERIFY(layer.maxDepth() < 2.0);
}

void Test2DResultsVizFixes::exactProfileIgnoresStationSpacing()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<VfrSource>());
    layer.setCurrentTimeIndex(0);
    const QVector<QPointF> path{{0.25, 0}, {0.25, -1}};
    const auto coarse = MeshProfileSampler::buildMeshProfile(nullptr, &layer, path, 100);
    const auto fine = MeshProfileSampler::buildMeshProfile(nullptr, &layer, path, 0.0001);
    QVERIFY(coarse.exactWaterGeometry);
    QCOMPARE(coarse.samples.size(), fine.samples.size());
    QVERIFY(coarse.samples.size() >= 4);
    bool crossed = false;
    for (int i = 1; i < coarse.samples.size(); ++i) {
        const auto &a = coarse.samples[i - 1];
        const auto &b = coarse.samples[i];
        QCOMPARE(a.chainage, fine.samples[i - 1].chainage);
        if (b.breakBefore)
            continue;
        double lo, hi;
        if (CellWaterGeometry::wetInterval(a.signedDepthNow, b.signedDepthNow, 0, lo, hi)) {
            const double shoreline = a.chainage + hi * (b.chainage - a.chainage);
            QVERIFY(std::abs(shoreline - 0.375) < 1e-6);
            crossed = true;
        }
    }
    QVERIFY(crossed);
    const auto offMesh =
        MeshProfileSampler::buildMeshProfile(nullptr, &layer, {{0.25, 0.25}, {0.25, -1.25}}, 100);
    QCOMPARE(offMesh.samples.first().chainage, 0.0);
    QCOMPARE(offMesh.samples.last().chainage, 1.5);
    QVERIFY(std::isnan(offMesh.samples.first().ground));
    QVERIFY(std::isnan(offMesh.samples.last().ground));
    const auto edge = MeshProfileSampler::buildMeshProfile(nullptr, &layer, {{0, -1}, {1, 0}}, 100);
    const auto edgeReverse =
        MeshProfileSampler::buildMeshProfile(nullptr, &layer, {{1, 0}, {0, -1}}, 100);
    QCOMPARE(edge.samples.size(), 2);
    QCOMPARE(edgeReverse.samples.size(), 2);
    for (int i = 0; i < 2; ++i) {
        QCOMPARE(edge.samples[i].triIdx, 0);
        QCOMPARE(edgeReverse.samples[i].triIdx, 0);
        QVERIFY(std::abs(edge.samples[i].signedDepthNow -
                         edgeReverse.samples[1 - i].signedDepthNow) < 1e-12);
    }
    const auto reverse =
        MeshProfileSampler::buildMeshProfile(nullptr, &layer, {{0.25, -1}, {0.25, 0}}, 100);
    QCOMPARE(reverse.samples.size(), coarse.samples.size());
    for (int i = 0; i < coarse.samples.size(); ++i)
        QVERIFY(std::abs(coarse.samples[i].ground -
                         reverse.samples[reverse.samples.size() - 1 - i].ground) < 1e-10);
}

void Test2DResultsVizFixes::latestFrameReplacementCanReduceEnvelope()
{
    SWMM2DResultsLayer layer;
    auto source = std::make_unique<VfrSource>();
    auto *raw = source.get();
    raw->frames = {{0.1f, 0.0f}, {0.8f, 0.0f}};
    layer.setSource(std::move(source));
    QCOMPARE(layer.maxDepthPerCell()[0], 0.8f);
    raw->frames[1][0] = 0.2f;
    QCOMPARE(layer.maxDepthPerCell()[0], 0.2f);
    const auto before = layer.frameRevision();
    layer.refreshCurrentFrame();
    QVERIFY(layer.frameRevision() > before);
    raw->frames.push_back({0.05f, 0.1f});
    QCOMPARE(layer.maxDepthPerCell()[0], 0.2f);
    QCOMPARE(layer.maxDepthPerCell()[1], 0.1f);
}

// Tri-quad G1/G4 — a quad is displayed as its two VFR sub-triangles, both
// carrying the QUAD's value and both hit-testing back to the quad's cell
// index; the wireframe strokes the true quad boundary (no diagonal); and the
// vertex reconstruction weights the quad's vote by 3/4 of a triangle's
// (the plan's 1/nv rule, normalized so triangles are unchanged).
void Test2DResultsVizFixes::mixedMeshQuadRendersAsFanOfItsCell()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<FakeMixedSource>(/*quad=*/0.4f, /*tri=*/0.2f));
    layer.setCurrentTimeIndex(0);

    // Fan: 2 sub-triangles for the quad + 1 for the triangle; cells stay 2.
    QCOMPARE(layer.cellCount(), 2);
    QCOMPARE(layer.m_sceneTris.size(), 3);
    QCOMPARE(layer.triVertexIndices().size(), size_t(3));
    QCOMPARE(layer.triCellMap(), (std::vector<int>{0, 0, 1}));
    QCOMPARE(layer.cellTriRange(), (std::vector<int>{0, 2, 3}));

    // Both halves of the quad answer with cell 0 (scene y = -model y).
    const QPointF inLowerHalf(0.25, -0.25);
    const QPointF inUpperHalf(0.75, -0.75);
    QCOMPARE(layer.pickCellAt(inLowerHalf), 0);
    QCOMPARE(layer.pickCellAt(inUpperHalf), 0);
    QCOMPARE(layer.pickCellAt(QPointF(1.5, -0.5)), 1);

    // ...and both read the quad's cell value.
    QCOMPARE(layer.depthAtSceneNow(inLowerHalf), 0.4f);
    QCOMPARE(layer.depthAtSceneNow(inUpperHalf), 0.4f);
    QCOMPARE(layer.depthAtSceneNow(QPointF(1.5, -0.5)), 0.2f);
    QVERIFY(layer.cellHasSurface(0));
    QVERIFY(layer.cellHasSurface(1));

    // Wireframe: 4 quad edges + 3 triangle edges − 1 shared = 6, no diagonal.
    QCOMPARE(layer.sceneEdges().size(), 6);

    // The wet shared edge has one smooth stage from the two cell supports.
    // Stored cell means above remain unchanged.
    const float atShared = layer.depthAtSceneInterp(QPointF(1.0, 0.0));
    const float atQuadOnly = layer.depthAtSceneInterp(QPointF(0.0, 0.0));
    QVERIFY(std::abs(atShared - 0.32f) < 1e-5f);
    QVERIFY(std::abs(atQuadOnly - 0.40f) < 1e-5f);

    // Rect pick answers in cell indices, once per cell.
    const QVector<int> picked = layer.pickCellsInRect(QRectF(-1.0, -2.0, 4.0, 3.0));
    QCOMPARE(picked, (QVector<int>{0, 1}));
}

// Issue #155 — the source hands over SI meters; a foot-based model CRS needs
// them divided by metres_per_model_unit before they mean anything on a canvas
// in that CRS. The unit square (0..1 m) must land at 0..3.2808 ft, matching
// where the .2dm-backed SWMM2DMeshLayer draws the same terrain.
void Test2DResultsVizFixes::declaredMetreFactorScalesToModelUnits()
{
    auto src = std::make_unique<FakeSource>(false, std::vector<float>{0.5f});
    src->declareCoordinateReference(QStringLiteral("EPSG:2249"), 0.3048);

    SWMM2DResultsLayer layer;
    layer.setSource(std::move(src));

    const MapExtent e = layer.extent();
    QVERIFY(qAbs(e.width() - 1.0 / 0.3048) < 1e-9);
    QVERIFY(qAbs(e.height() - 1.0 / 0.3048) < 1e-9);
}

// The same path must be a no-op for a metric model — a factor of 1.0 leaves
// the coordinates exactly as stored, with no round-trip drift.
void Test2DResultsVizFixes::metricModelIsUnscaled()
{
    auto src = std::make_unique<FakeSource>(false, std::vector<float>{0.5f});
    src->declareCoordinateReference(QStringLiteral("EPSG:26986"), 1.0);

    SWMM2DResultsLayer layer;
    layer.setSource(std::move(src));

    const MapExtent e = layer.extent();
    QCOMPARE(e.width(), 1.0);
    QCOMPARE(e.height(), 1.0);
}

// A pre-6.0 .2d.h5 and the live engine source declare nothing, so the caller
// supplies the factor (swmmvis.cpp derives it from FLOW_UNITS + the mesh's
// `;; UNITS:` header, the same rule the engine applies).
void Test2DResultsVizFixes::undeclaredSourceUsesCallerFallback()
{
    SWMM2DResultsLayer layer;
    layer.setFallbackCoordinateScale(0.3048);
    layer.setSource(std::make_unique<FakeSource>(false, std::vector<float>{0.5f}));

    const MapExtent e = layer.extent();
    QVERIFY(qAbs(e.width() - 1.0 / 0.3048) < 1e-9);
}

// With no declaration and no fallback the layer must leave the coordinates
// alone — the pre-#155 behavior, which at least agrees with SWMM2DMeshLayer.
// Guessing here (e.g. from the layer CRS's linear unit) would invent a new
// offset on models whose mesh units and CRS units disagree.
void Test2DResultsVizFixes::undeclaredSourceDefaultsToNoScaling()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<FakeSource>(false, std::vector<float>{0.5f}));

    const MapExtent e = layer.extent();
    QCOMPARE(e.width(), 1.0);
    QCOMPARE(e.height(), 1.0);
}

// Issue 3 — a 2-triangle mesh sharing one diagonal has 5 unique edges
// (4 boundary + 1 diagonal), not 6 (2 tris × 3). The dedup is what stops the
// shared edge being stroked twice (the dark-edge artifact).
void Test2DResultsVizFixes::edgesAreDeduplicated()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<FakeSource>(false, std::vector<float>{0.5f}));
    QCOMPARE(layer.sceneEdges().size(), 5);
}

// 3D 10M open (2026-12-22): the wireframe's edges, each once, in
// cell order, the first writer of a shared edge keeping it in its
// own direction; a quad's diagonal never. Pinned by hand: the 3D
// view's topology files them with the same walk, so comparing the
// two cannot catch a fault in it.
void Test2DResultsVizFixes::theWireframeIsFiledInCellOrderByTheFirstWriter()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<FakeMixedSource>(0.4f, 0.2f));
    // The quad {0,1,2,3}, then the triangle {1,4,2}, whose side
    // 2-1 the quad filed as 1-2. Scene y = -y.
    const std::vector<std::pair<QPointF, QPointF>> expected{
        {{0, 0}, {1, 0}},  {{1, 0}, {1, -1}},   {{1, -1}, {0, -1}},
        {{0, -1}, {0, 0}}, {{1, 0}, {2, -0.5}}, {{2, -0.5}, {1, -1}}};
    QCOMPARE(layer.sceneEdges().size(), int(expected.size()));
    for (int e = 0; e < layer.sceneEdges().size(); ++e) {
        QCOMPARE(layer.sceneEdges()[e].a, expected[size_t(e)].first);
        QCOMPARE(layer.sceneEdges()[e].b, expected[size_t(e)].second);
    }
}

// Scalability S5b (2026-12-12): the 3D view reads the layer's topology on a worker (holdGeometryFor);
// closing the source (a geometry change) and destroying the layer wait for that read, as they wait
// for the surface fit, so the worker never reads freed or rebuilt arrays.
void Test2DResultsVizFixes::aGeometryChangeWaitsForAHeldReader()
{
    const auto heldRead = [](std::atomic<bool> &done) {
        return QtConcurrent::run([&done] {
            QThread::msleep(300);
            done = true;
        });
    };
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<FakeSource>(false, std::vector<float>{0.5f}));
        std::atomic<bool> done{false};
        QFuture<void> reader = heldRead(done);
        layer.holdGeometryFor(reader);
        // A reader held after it that is already done prunes only the finished ones.
        QFuture<void> instant = QtConcurrent::run([] {});
        instant.waitForFinished();
        layer.holdGeometryFor(instant);
        layer.closeSource();
        QVERIFY2(done, "closeSource returned while a held reader still read the geometry");
    }
    std::atomic<bool> done{false};
    QFuture<void> reader;
    {
        auto layer = std::make_unique<SWMM2DResultsLayer>();
        layer->setSource(std::make_unique<FakeSource>(false, std::vector<float>{0.5f}));
        reader = heldRead(done);
        layer->holdGeometryFor(reader);
    }
    QVERIFY2(done, "the layer was destroyed while a held reader still read its geometry");
    reader.waitForFinished();
}

void Test2DResultsVizFixes::aSavedRunOpensOffTheGuiThreadAsTheSyncOpenDoes()
{
    SWMM2DResultsLayer sync; // the open as it was: the scene built inside setSource
    sync.setAsyncSurface(true);
    sync.setSource(openSavedRun(QStringLiteral("globe3d_mesh")));
    QCOMPARE(sync.cellCount(), 800);
    QTRY_VERIFY_WITH_TIMEOUT(!sync.surfaceBusy(), 30000);

    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setAsyncOpen(true); // as the application opens a saved run
    QSignalSpy changed(&layer, &SWMM2DResultsLayer::sourceChanged);
    auto file = openSavedRun(QStringLiteral("globe3d_mesh"));
    QVERIFY(file);
    const IMesh2DSource *raw = file.get();
    layer.setSource(std::move(file));
    // setSource returned before the scene was built: the source is held, the layer is loading.
    QCOMPARE(layer.source(), raw);
    QVERIFY(layer.sourceLoading());
    QCOMPARE(layer.cellCount(), 0);
    QVERIFY(layer.m_sceneTris.isEmpty());
    QCOMPARE(changed.count(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 30000);
    QCOMPARE(changed.count(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 30000);

    // The same scene, and the same first frame on it, as the synchronous open.
    QVERIFY(layer.extent() == sync.extent());
    QCOMPARE(layer.m_sceneBBox, sync.m_sceneBBox);
    QCOMPARE(layer.m_sceneVerts, sync.m_sceneVerts);
    QCOMPARE(layer.cellVertexIndices(), sync.cellVertexIndices());
    QCOMPARE(layer.triVertexIndices(), sync.triVertexIndices());
    QCOMPARE(layer.triCellMap(), sync.triCellMap());
    QCOMPARE(layer.cellTriRange(), sync.cellTriRange());
    const auto same = [](float x, float y) { return x == y || (std::isnan(x) && std::isnan(y)); };
    QCOMPARE(layer.m_sceneTris.size(), sync.m_sceneTris.size());
    for (qsizetype i = 0; i < layer.m_sceneTris.size(); ++i) {
        const auto &got = layer.m_sceneTris[i], &want = sync.m_sceneTris[i];
        QVERIFY(got.a == want.a && got.b == want.b && got.c == want.c &&
                got.centroid() == want.centroid());
        // The fitted frame reads the topology and the neighbors built with the scene.
        QVERIFY(same(got.depth, want.depth) && same(got.dv0, want.dv0) && same(got.dv1, want.dv1) &&
                same(got.dv2, want.dv2));
    }
    QCOMPARE(layer.sceneEdges().size(), sync.sceneEdges().size());
    for (qsizetype i = 0; i < layer.sceneEdges().size(); ++i) {
        const auto &got = layer.sceneEdges()[i], &want = sync.sceneEdges()[i];
        QVERIFY(got.a == want.a && got.b == want.b && got.slope == want.slope);
    }
    QCOMPARE(layer.m_maxEdgeSlope, sync.m_maxEdgeSlope);
    // The pick grid and the cell centroids.
    for (const auto &t : sync.m_sceneTris)
        QCOMPARE(layer.pickCellAt(t.centroid()), sync.pickCellAt(t.centroid()));
    const QRectF half(sync.m_sceneBBox.topLeft(), sync.m_sceneBBox.size() / 2);
    QCOMPARE(layer.pickCellsInRect(half), sync.pickCellsInRect(half));
    QCOMPARE(layer.currentTimeIndex(), sync.currentTimeIndex()); // the last frame, as before
    QCOMPARE(layer.maxDepth(), sync.maxDepth());                 // the seed ran
    QCOMPARE(layer.hasEdgeFluxData(), sync.hasEdgeFluxData());   // the flux probe
    // Built by the worker too: the surface neighbors (regional fits, flow
    // particles) and the edge geometry (velocity from the edge flux).
    QVERIFY(!sync.surfaceNeighbors_.empty());
    QVERIFY(layer.surfaceNeighbors_ == sync.surfaceNeighbors_);
    QVERIFY(sync.have_edge_geom_);
    QCOMPARE(layer.have_edge_geom_, sync.have_edge_geom_);
    QVERIFY(layer.edge_length_ == sync.edge_length_ && layer.edge_nx_ == sync.edge_nx_ &&
            layer.edge_ny_ == sync.edge_ny_);
}

void Test2DResultsVizFixes::aFrameAskedForWhileTheSceneBuildsIsTheOneShown()
{
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setAsyncOpen(true);
    layer.setSource(openSavedRun(QStringLiteral("globe3d_mesh")));
    QVERIFY(layer.sourceLoading());
    // Set while the scene builds: a ramp top (a project's saved style) and a frame (a step).
    layer.setMaxDepth(0.25);
    layer.setCurrentTimeIndex(2);
    QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 30000);
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 30000);
    QCOMPARE(layer.currentTimeIndex(), 2); // not the last frame (5)
    QCOMPARE(layer.maxDepth(), 0.25);      // the seed does not overwrite it
}

void Test2DResultsVizFixes::aBuildOvertakenWhileItRunsIsDropped()
{
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setAsyncOpen(true);
    QSignalSpy changed(&layer, &SWMM2DResultsLayer::sourceChanged);
    // A second run opened while the first one's scene builds: only the second is adopted.
    layer.setSource(openSavedRun(QStringLiteral("globe3d_mesh_regional"))); // 7,200 cells
    auto second = openSavedRun(QStringLiteral("globe3d_mesh"));             // 800 cells
    QVERIFY(second);
    const IMesh2DSource *raw = second.get();
    layer.setSource(std::move(second));
    QVERIFY(QThreadPool::globalInstance()->waitForDone(30000)); // both builds have ended
    QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 30000);
    QCoreApplication::processEvents(); // the first build's finish, if still queued
    QCOMPARE(layer.source(), raw);
    QCOMPARE(layer.cellCount(), 800);
    QCOMPARE(changed.count(), 1);

    // Closed while it builds: nothing is adopted after the close.
    layer.setSource(openSavedRun(QStringLiteral("globe3d_mesh_regional")));
    layer.closeSource();
    QVERIFY(QThreadPool::globalInstance()->waitForDone(30000));
    QCoreApplication::processEvents();
    QVERIFY(!layer.source());
    QVERIFY(!layer.sourceLoading());
    QCOMPARE(layer.cellCount(), 0);
    QCOMPARE(changed.count(), 2); // the second run's adoption and the close
}

void Test2DResultsVizFixes::aCrsChangeWhileTheSceneBuildsRebuildsInTheNewCrs()
{
    // The fixture's model CRS (EPSG:25832) on a canvas one UTM zone east.
    SpatialReferenceSystem model(QStringLiteral("EPSG"), 25832);
    SpatialReferenceSystem canvas(QStringLiteral("EPSG"), 32633);
    SWMM2DResultsLayer sync;
    sync.setAsyncSurface(true);
    sync.setSRS(new SpatialReferenceSystem(model, &sync), true);
    sync.setSource(openSavedRun(QStringLiteral("globe3d_mesh")));
    sync.onCanvasCRSChanged(&canvas);

    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setAsyncOpen(true);
    layer.setSRS(new SpatialReferenceSystem(model, &layer), true);
    layer.setSource(openSavedRun(QStringLiteral("globe3d_mesh")));
    QVERIFY(layer.sourceLoading());
    layer.onCanvasCRSChanged(&canvas); // while the scene builds
    QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 30000);
    QCOMPARE(layer.m_sceneBBox, sync.m_sceneBBox);
    QCOMPARE(layer.m_sceneVerts, sync.m_sceneVerts);
}

void Test2DResultsVizFixes::aWorkerOpenFitsItsFirstFrameOnTheWorker()
{
    // The synchronous open still fits its first frame at once, so its map never starts empty.
    SWMM2DResultsLayer sync;
    sync.setAsyncSurface(true);
    sync.setSource(openSavedRun(QStringLiteral("globe3d_mesh")));
    QCOMPARE(sync.published_key_.frame, 5); // the last of the fixture's 6 frames

    // After the worker open the map was empty while the scene built: at the adoption
    // (sourceChanged) the first frame is on the surface worker, not fitted on the GUI thread.
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setAsyncOpen(true);
    bool adopted = false, shownAtAdoption = true, busyAtAdoption = false;
    QObject::connect(&layer, &SWMM2DResultsLayer::sourceChanged, &layer, [&] {
        adopted = true;
        shownAtAdoption = layer.published_key_.frame >= 0;
        busyAtAdoption = layer.surfaceBusy();
    });
    layer.setSource(openSavedRun(QStringLiteral("globe3d_mesh")));
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 30000);
    QVERIFY(!shownAtAdoption);
    QVERIFY(busyAtAdoption);
    QCOMPARE(layer.requestedTimeIndex(), 5); // asked for: the last frame, as before
    // Then shown (aSavedRunOpensOffTheGuiThreadAsTheSyncOpenDoes compares the fitted frame).
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 30000);
    QCOMPARE(layer.currentTimeIndex(), 5);
    QCOMPARE(layer.published_key_.frame, 5);
}

void Test2DResultsVizFixes::anOpenTunesToItsPeakOnTheWorkerAsTheSyncOpenDoes()
{
    const QString path = peakBeforeTheLastRun();
    QVERIFY2(!path.isEmpty(), "the fixture was not written");

    // The synchronous open tunes inside setSource: the peak frame (4, not the last) and the ramp's
    // top at the wet depths' 98th percentile (0.11 m, under the peak of 0.110069 m).
    SWMM2DResultsLayer sync;
    sync.setAsyncSurface(true);
    sync.setTuneToPeakOnOpen(true);
    QSignalSpy syncTuned(&sync, &SWMM2DResultsLayer::tunedToPeak);
    auto syncFile = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(syncFile->open(path));
    sync.setSource(std::move(syncFile));
    QCOMPARE(syncTuned.count(), 1);
    QCOMPARE(syncTuned.at(0).at(0).toInt(), 6); // frames
    QCOMPARE(syncTuned.at(0).at(1).toInt(), 4); // the peak frame
    QVERIFY(std::abs(syncTuned.at(0).at(2).toDouble() - 0.110069) < 1e-6);
    QCOMPARE(sync.currentTimeIndex(), 4);
    QCOMPARE(sync.maxDepth(), double(0.11f));

    // The worker open reads no frame on the GUI thread, before or at the adoption. The layer tree
    // asks for the edge fluxes while the scene builds. A maximum velocity set first keeps the
    // velocity seed (a GUI scan of small runs, not this step's) out of the count.
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setAsyncOpen(true);
    layer.setTuneToPeakOnOpen(true);
    layer.setMaxVelocity(0.5);
    QSignalSpy tuned(&layer, &SWMM2DResultsLayer::tunedToPeak);
    auto file = std::make_unique<CountedSavedRun>();
    QVERIFY(file->open(path));
    const CountedSavedRun *counted = file.get();
    layer.setSource(std::move(file));
    QVERIFY(layer.sourceLoading());
    QVERIFY(layer.hasEdgeFluxData());
    QCOMPARE(tuned.count(), 0);
    int frameAtAdoption = -1, depthReadsAtAdoption = -1, fluxReadsAtAdoption = -1;
    double maxDepthAtAdoption = 0;
    QObject::connect(&layer, &SWMM2DResultsLayer::sourceChanged, &layer, [&] {
        frameAtAdoption = layer.requestedTimeIndex(); // published later, by the worker (D4c)
        maxDepthAtAdoption = layer.maxDepth();
        depthReadsAtAdoption = counted->depthReads;
        fluxReadsAtAdoption = counted->fluxReads;
    });
    QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 30000);
    QCOMPARE(frameAtAdoption, 4);
    QCOMPARE(maxDepthAtAdoption, sync.maxDepth());
    QCOMPARE(depthReadsAtAdoption, 0);
    QCOMPARE(fluxReadsAtAdoption, 0);
    QCOMPARE(tuned.count(), 1);
    QCOMPARE(tuned.at(0), syncTuned.at(0));
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 30000);
    QCOMPARE(layer.published_key_.frame, 4);
}

void Test2DResultsVizFixes::aMaxDepthSetWhileTheSceneBuildsBeatsThePeakTune()
{
    const QString path = peakBeforeTheLastRun();
    QVERIFY2(!path.isEmpty(), "the fixture was not written");
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setAsyncOpen(true);
    layer.setTuneToPeakOnOpen(true);
    auto file = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(file->open(path));
    layer.setSource(std::move(file));
    QVERIFY(layer.sourceLoading());
    layer.setMaxDepth(0.42); // as the project's saved style does while the scene builds
    QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 30000);
    // the first frame is published by the worker (D4c)
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 30000);
    QCOMPARE(layer.maxDepth(), 0.42);
    QCOMPARE(layer.currentTimeIndex(), 4); // still the peak frame
}

void Test2DResultsVizFixes::aFrameAskedWhileTheSceneBuildsBeatsThePeakFrame()
{
    const QString path = peakBeforeTheLastRun();
    QVERIFY2(!path.isEmpty(), "the fixture was not written");
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setAsyncOpen(true);
    layer.setTuneToPeakOnOpen(true);
    auto file = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(file->open(path));
    layer.setSource(std::move(file));
    QVERIFY(layer.sourceLoading());
    layer.setCurrentTimeIndex(2); // the user's step while the scene builds
    QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 30000);
    // the first frame is published by the worker (D4c)
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 30000);
    QCOMPARE(layer.currentTimeIndex(), 2);
    QCOMPARE(layer.maxDepth(), double(0.11f)); // the ramp is still tuned
}

void Test2DResultsVizFixes::aSavedRunAnswersTheOpenWithoutWaitingForAWorker()
{
    // While the scene build reads the mesh (it holds the HDF5 lock for up to a second at 10M
    // cells), the GUI thread asks the open source for its result catalog, its time axis, whether
    // it holds edge fluxes and which coupling nodes report lid states. Asked first while the lock
    // is held: open() read them.
    auto file = openSavedRun(QStringLiteral("globe3d_mesh"));
    QVERIFY(file);
    std::atomic<bool> held{false};
    std::thread holder([&] {
        const openswmmvis::io::Hdf5Lock lock(openswmmvis::io::hdf5Mutex());
        held = true;
        std::this_thread::sleep_for(std::chrono::seconds(3));
    });
    while (!held)
        std::this_thread::yield();
    QElapsedTimer clock;
    clock.start();
    QStringList warnings;
    const auto variables = file->faceVariables(&warnings);
    const QDateTime last = file->simTimeAt(5);
    const std::optional<bool> edgeFlux = file->edgeFluxPresent();
    QStringList blown{QStringLiteral("stale")};
    const bool lids = file->readBlownOutLidsAt(-1, blown); // asked before a frame is shown
    const qint64 waited = clock.elapsed();
    holder.join(); // before any check: a failed one returns, and the thread must not outlive it
    QVERIFY2(waited < 1000, qPrintable(QStringLiteral("waited %1 ms").arg(waited)));

    // The same answers as a source opened now, with the lock free.
    auto fresh = openSavedRun(QStringLiteral("globe3d_mesh"));
    QVERIFY(fresh);
    QStringList freshWarnings;
    const auto freshVariables = fresh->faceVariables(&freshWarnings);
    QVERIFY(!freshVariables.isEmpty());
    QCOMPARE(variables.size(), freshVariables.size());
    for (qsizetype i = 0; i < variables.size(); ++i)
        QCOMPARE(variables[i].key(), freshVariables[i].key());
    QCOMPARE(warnings, freshWarnings);
    QVERIFY(last.isValid());
    QCOMPARE(last, fresh->simTimeAt(5));
    QVERIFY(edgeFlux.has_value() && *edgeFlux);
    QVERIFY(!lids); // this run has no sealed lids
    QVERIFY(blown.isEmpty());
}

void Test2DResultsVizFixes::aTuneIsForOneOpenOnly()
{
    // The tune is for the open it was asked for. A later open in the same layer (a live run, or
    // the run-finished reload of its .h5) shows its last frame, untuned, as before.
    const QString path = peakBeforeTheLastRun();
    QVERIFY2(!path.isEmpty(), "the fixture was not written");
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setTuneToPeakOnOpen(true);
    QSignalSpy tuned(&layer, &SWMM2DResultsLayer::tunedToPeak);
    auto first = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(first->open(path));
    layer.setSource(std::move(first));
    QCOMPARE(tuned.count(), 1);
    QCOMPARE(layer.currentTimeIndex(), 4); // the peak frame

    auto second = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(second->open(path));
    layer.setSource(std::move(second));
    QCOMPARE(tuned.count(), 1);            // not tuned again
    QCOMPARE(layer.currentTimeIndex(), 5); // the last frame, as an untuned open shows
}

void Test2DResultsVizFixes::aSavedRunHandsThe3DViewItsTopologyBeforeItsAdoption_data()
{
    QTest::addColumn<int>("kind");
    QTest::addColumn<bool>("collapsed");
    QTest::newRow("triangles") << int(HandOverRun::Triangles) << false;
    QTest::newRow("a degenerate triangle") << int(HandOverRun::DegenerateTriangle) << true;
    QTest::newRow("quads") << int(HandOverRun::Quads) << false;
}

void Test2DResultsVizFixes::aSavedRunHandsThe3DViewItsTopologyBeforeItsAdoption()
{
    // 3D 10M open (D5-O1, 2026-12-23): the 3D view's locator waited for the whole scene build,
    // the adoption and a second walk of the edges (about 10 s at 10M cells under load). Asked
    // (the window shows a 3D view), the worker hands the topology over before the adoption: the
    // one the 3D view would read from the adopted layer, which then keeps no copy of it.
    QFETCH(int, kind);
    QFETCH(bool, collapsed);
    const QString run = handOverRun(HandOverRun(kind));
    QVERIFY(!run.isEmpty());
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setAsyncOpen(true);
    layer.setTopologyHandOver(true); // as the application asks for its 3D view
    std::shared_ptr<const openswmmvis::scene::MeshTopology> handed;
    bool loadingAtHandOver = false;
    connect(&layer, &SWMM2DResultsLayer::topologyHandedOver, &layer, [&] {
        handed = layer.handedOverTopology();
        loadingAtHandOver = layer.sourceLoading();
    });
    auto file = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(file->open(run));
    layer.setSource(std::move(file));
    QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 30000);
    QVERIFY2(handed, "no topology was handed over");
    QVERIFY2(loadingAtHandOver, "the topology came after the adoption");
    QVERIFY2(!layer.handedOverTopology(), "the adopted layer keeps a second copy of its topology");

    // The topology the 3D view reads from the adopted layer (meshTopology), field by field.
    const openswmmvis::scene::MeshTopology read = openswmmvis::scene::meshTopology(layer);
    QCOMPARE(handed->scene, read.scene);
    QVERIFY(handed->bed == read.bed);
    QVERIFY(handed->triangles == read.triangles);
    QVERIFY(handed->triangleCell == read.triangleCell);
    QVERIFY(handed->cellTriangle0 == read.cellTriangle0);
    QVERIFY(handed->edges == read.edges);
    QVERIFY(handed->edgeIndex.start == read.edgeIndex.start &&
            handed->edgeIndex.ends == read.edgeIndex.ends &&
            handed->edgeIndex.ids == read.edgeIndex.ids);
    QVERIFY(handed->cells == read.cells);
    QCOMPARE(handed->cellCount, read.cellCount);
    QCOMPARE(handed->geomRevision, read.geomRevision); // the adopted scene's revision
    // A degenerate triangle is collapsed before the hand-over, as the layer collapses it.
    const std::array<int, 3> none{-1, -1, -1};
    QCOMPARE(std::count(read.triangles.cbegin(), read.triangles.cend(), none) > 0, collapsed);
}

void Test2DResultsVizFixes::aSavedRunHandsOverNoTopologyUnaskedOrWithoutItsScene()
{
    // D5-O1 (2026-12-23): 2D alone (no 3D view asks) builds no second topology; nor does a run
    // with a non-finite vertex, whose scene vertices the 3D view never reads (it shows no mesh).
    for (const bool asked : {false, true}) {
        SWMM2DResultsLayer layer;
        layer.setAsyncSurface(true);
        layer.setAsyncOpen(true);
        layer.setTopologyHandOver(asked);
        QSignalSpy handed(&layer, &SWMM2DResultsLayer::topologyHandedOver);
        auto file = std::make_unique<HDF5Mesh2DSource>();
        QVERIFY(
            file->open(handOverRun(asked ? HandOverRun::NonFiniteVertex : HandOverRun::Triangles)));
        layer.setSource(std::move(file));
        QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 30000);
        QVERIFY(layer.cellCount() > 0);
        QCOMPARE(handed.count(), 0);
        QVERIFY(!layer.handedOverTopology());
    }
}

void Test2DResultsVizFixes::aSourceReplacedWhileItBuildsHandsOverOnlyTheNewOnes()
{
    // D5-O1 (2026-12-23): a source replaced while its scene builds leaves that build's hand-over
    // unwanted: only the new source's topology is handed over, and none is held after the
    // adoption.
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setAsyncOpen(true);
    layer.setTopologyHandOver(true);
    std::vector<int> handedCells;
    connect(&layer, &SWMM2DResultsLayer::topologyHandedOver, &layer, [&] {
        handedCells.push_back(layer.handedOverTopology() ? layer.handedOverTopology()->cellCount
                                                         : -1);
    });
    for (const HandOverRun kind : {HandOverRun::Triangles, HandOverRun::Quads}) {
        auto file = std::make_unique<HDF5Mesh2DSource>();
        QVERIFY(file->open(handOverRun(kind)));
        layer.setSource(std::move(file)); // the second before the first's build is adopted
    }
    QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 30000);
    QTest::qWait(100); // the first build's hand-over, posted late, would have come by now
    QCOMPARE(handedCells, std::vector<int>{layer.cellCount()}); // the 120 quads' only
    QVERIFY2(!layer.handedOverTopology(), "a replaced build's topology is held after the adoption");
}

QMap<QString, QString> Test2DResultsVizFixes::sceneDigests(const SWMM2DResultsLayer &layer)
{
    QMap<QString, QString> out;
    const auto digest = [&out](const char *name, const auto &fill) {
        ProductDigest d;
        fill(d);
        out.insert(QString::fromLatin1(name), d.hex());
    };
    const auto grid = [](ProductDigest &d, const MeshSpatialGrid &g) {
        d.add(g.extent); // not cellW and cellH: std::hypot sizes them
        d.add(g.cols);
        d.add(g.rows);
        d.add(int(g.cellOffsets.size()));
        for (int v : g.cellOffsets)
            d.add(v);
        d.add(int(g.cellIndices.size()));
        for (int v : g.cellIndices)
            d.add(v);
    };
    digest("extent", [&](ProductDigest &d) {
        const MapExtent e = layer.extent();
        d.add(e.xMin());
        d.add(e.yMin());
        d.add(e.xMax());
        d.add(e.yMax());
    });
    digest("sceneBBox", [&](ProductDigest &d) { d.add(layer.m_sceneBBox); });
    digest("sceneVerts", [&](ProductDigest &d) {
        d.add(int(layer.m_sceneVerts.size()));
        for (const QPointF &p : layer.m_sceneVerts)
            d.add(p);
    });
    digest("cells", [&](ProductDigest &d) {
        d.add(int(layer.cells_.size()));
        for (const auto &cell : layer.cells_)
            for (int v : cell)
                d.add(v);
    });
    digest("tris", [&](ProductDigest &d) {
        d.add(int(layer.tris_.size()));
        for (const auto &tri : layer.tris_)
            for (int v : tri)
                d.add(v);
    });
    digest("triCell", [&](ProductDigest &d) {
        d.add(int(layer.triCell_.size()));
        for (int v : layer.triCell_)
            d.add(v);
    });
    digest("cellTri0", [&](ProductDigest &d) {
        d.add(int(layer.cellTri0_.size()));
        for (int v : layer.cellTri0_)
            d.add(v);
    });
    digest("cellSplit", [&](ProductDigest &d) {
        d.add(int(layer.cellSplit_.size()));
        for (const auto &s : layer.cellSplit_) {
            for (int v : s.v)
                d.add(v);
            d.add(s.nSub);
            for (const auto &sub : s.sub)
                for (int v : sub)
                    d.add(v);
            d.add(s.area[0]);
            d.add(s.area[1]);
        }
    });
    digest("smoothTopology", [&](ProductDigest &d) {
        d.add(int(layer.surfaceTopology_.edges.size()));
        for (const auto &e : layer.surfaceTopology_.edges) {
            const bool keep = e.a0 < e.a1; // the sides in a fixed order: std::sort's ties differ
            d.add(keep ? e.a0 : e.a1);
            d.add(keep ? e.a1 : e.a0);
            d.add(keep ? e.b0 : e.b1);
            d.add(keep ? e.b1 : e.b0);
        }
    });
    digest("neighbors", [&](ProductDigest &d) {
        d.add(int(layer.surfaceNeighbors_.size()));
        for (const auto &n : layer.surfaceNeighbors_)
            for (int v : n)
                d.add(v);
    });
    digest("sceneTris", [&](ProductDigest &d) { // the geometry; a frame's fit fills the rest
        d.add(int(layer.m_sceneTris.size()));
        for (const auto &t : layer.m_sceneTris) {
            d.add(t.a);
            d.add(t.b);
            d.add(t.c);
            d.add(t.centroid());
        }
    });
    digest("centroids", [&](ProductDigest &d) {
        d.add(int(layer.cellCentroidScene_.size()));
        for (const QPointF &p : layer.cellCentroidScene_)
            d.add(p);
    });
    digest("sceneEdges", [&](ProductDigest &d) {
        d.add(int(layer.sceneEdges().size()));
        for (const auto &e : layer.sceneEdges()) {
            d.add(e.a);
            d.add(e.b);
            d.add(e.slope);
        }
    });
    digest("maxEdgeSlope", [&](ProductDigest &d) { d.add(layer.maxEdgeSlope()); });
    digest("triGrid", [&](ProductDigest &d) { grid(d, layer.m_triGrid); });
    digest("pickGrid", [&](ProductDigest &d) { grid(d, layer.m_pickGrid); });
    return out;
}

void Test2DResultsVizFixes::aBuiltSceneTakesTheMemoryItUses()
{
    // C-6 M1 (2026-12-24): a built scene's per-triangle
    // records, its smoothing topology's edges, its search
    // grids' memberships and the edges handed to the 3D
    // view are allocated at the size they hold. A growing
    // vector rounds up to a power of two; on Windows the
    // whole block is committed (about 2 GB at 10M cells).
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setAsyncOpen(true);
    layer.setTopologyHandOver(true);
    std::shared_ptr<const openswmmvis::scene::MeshTopology> handed;
    connect(&layer, &SWMM2DResultsLayer::topologyHandedOver, &layer,
            [&] { handed = layer.handedOverTopology(); });
    auto file = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(file->open(handOverRun(HandOverRun::Quads)));
    layer.setSource(std::move(file));
    QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 30000);
    QVERIFY(handed);
    QCOMPARE(layer.m_sceneTris.capacity(), layer.m_sceneTris.size());
    const auto &smoothing = layer.surfaceTopology_.edges;
    QVERIFY(!smoothing.empty());
    QCOMPARE(smoothing.capacity(), smoothing.size());
    QVERIFY(!layer.m_triGrid.isEmpty() && !layer.m_pickGrid.isEmpty());
    QCOMPARE(layer.m_triGrid.cellIndices.capacity(), layer.m_triGrid.cellIndices.size());
    QCOMPARE(layer.m_pickGrid.cellIndices.capacity(), layer.m_pickGrid.cellIndices.size());
    QCOMPARE(handed->edges.capacity(), handed->edges.size());
}

void Test2DResultsVizFixes::aBuiltSceneFilesNoWireframeUntilAsked_data()
{
    QTest::addColumn<int>("run");
    QTest::addColumn<bool>("async");
    for (const bool async : {false, true}) {
        const char *mode = async ? "worker" : "setSource";
        QTest::addRow("triangles, %s", mode) << int(HandOverRun::Triangles) << async;
        QTest::addRow("quads, %s", mode) << int(HandOverRun::Quads) << async;
    }
}

void Test2DResultsVizFixes::aBuiltSceneFilesNoWireframeUntilAsked()
{
    // C-6 D1 (2026-12-24): the build files no wireframe
    // edges (763 MB at 10M cells); the first ask files
    // them as the 3D view's walk does, exactly sized.
    QFETCH(int, run);
    QFETCH(bool, async);
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(async);
    layer.setAsyncOpen(async);
    auto file = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(file->open(handOverRun(HandOverRun(run))));
    layer.setSource(std::move(file));
    QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 30000);
    QVERIFY(!layer.m_sceneVerts.isEmpty());
    QVERIFY(layer.m_sceneEdges.isEmpty()); // none filed
    const auto &edges = layer.sceneEdges();
    const auto walk = openswmmvis::scene::meshTopology(layer);
    QCOMPARE(size_t(edges.size()), walk.edges.size());
    QCOMPARE(edges.capacity(), edges.size());
    for (qsizetype e = 0; e < edges.size(); ++e) {
        QCOMPARE(edges[e].a, layer.m_sceneVerts[walk.edges[e][0]]);
        QCOMPARE(edges[e].b, layer.m_sceneVerts[walk.edges[e][1]]);
    }
    QVERIFY(&layer.sceneEdges() == &edges); // filed once
}

void Test2DResultsVizFixes::aMapDrawFilesTheWireframeOnlyWhenItShows()
{
    // C-6 D1b: a 2D map draw without the wireframe
    // files no edges; the first with it files them.
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
    };
    SWMM2DResultsLayer layer;
    auto file = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(file->open(handOverRun(HandOverRun::Quads)));
    layer.setSource(std::move(file));
    layer.setVisible(true);
    for (auto *s : layer.sublayers())
        s->setVisible(false);
    layer.cellDepthFillSublayer()->setVisible(true);
    Renderer renderer;
    renderer.setWidth(400);
    renderer.setHeight(400);
    renderer.setMapExtent(layer.extent());
    renderer.setLayer(&layer);
    std::unique_ptr<QSGNode> root(renderer.sync());
    QVERIFY(layer.m_sceneEdges.isEmpty()); // fills only
    layer.meshEdgeSublayer()->setVisible(true);
    root.reset(renderer.sync(root.release()));
    QCOMPARE(layer.m_sceneEdges.size(), qsizetype(12 * 11 + 10 * 13)); // 262 sides
}

void Test2DResultsVizFixes::aWireframeRedrawnOverANewSceneDrawsItsEdges()
{
    // C-6 D1b: the wireframe's chunk index is rebuilt
    // with the scene: a renderer that drew one mesh's
    // wireframe draws the next mesh's, as a new one does.
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
    };
    auto vertices = [](QSGNode *root) { // all geometry
        qint64 n = 0;
        QVector<QSGNode *> todo{root};
        for (qsizetype i = 0; i < todo.size(); ++i) {
            for (auto *c = todo[i]->firstChild(); c; c = c->nextSibling())
                todo.append(c);
            if (todo[i]->type() == QSGNode::GeometryNodeType)
                n += static_cast<QSGGeometryNode *>(todo[i])->geometry()->vertexCount();
        }
        return n;
    };
    SWMM2DResultsLayer layer;
    auto quads = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(quads->open(handOverRun(HandOverRun::Quads)));
    layer.setSource(std::move(quads));
    layer.setVisible(true);
    for (auto *s : layer.sublayers())
        s->setVisible(false);
    layer.meshEdgeSublayer()->setVisible(true);
    Renderer drawn;
    drawn.setWidth(400);
    drawn.setHeight(400);
    drawn.setMapExtent(layer.extent());
    drawn.setLayer(&layer);
    std::unique_ptr<QSGNode> root(drawn.sync());
    QVERIFY(vertices(root.get()) > 0);
    auto tris = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(tris->open(handOverRun(HandOverRun::Triangles)));
    layer.setSource(std::move(tris)); // elsewhere
    drawn.setMapExtent(layer.extent());
    root.reset(drawn.sync(root.release()));
    Renderer fresh;
    fresh.setWidth(400);
    fresh.setHeight(400);
    fresh.setMapExtent(layer.extent());
    fresh.setLayer(&layer);
    std::unique_ptr<QSGNode> freshRoot(fresh.sync());
    QVERIFY(vertices(freshRoot.get()) > 0);
    QCOMPARE(vertices(root.get()), vertices(freshRoot.get()));
}

void Test2DResultsVizFixes::aClosedSourceKeepsNoWireframe()
{
    // C-6 D1b: closing the source drops its wireframe
    // (filed or not), as before the edges were lazy.
    SWMM2DResultsLayer layer;
    auto file = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(file->open(handOverRun(HandOverRun::Quads)));
    layer.setSource(std::move(file));
    QVERIFY(!layer.m_sceneVerts.isEmpty());
    layer.closeSource();
    QVERIFY(layer.sceneEdges().isEmpty());
    QCOMPARE(layer.maxEdgeSlope(), 0.0f);
}

void Test2DResultsVizFixes::aSceneTriangleHoldsNoCentroid()
{
    // Corners and values, 80 bytes a triangle: 96 held the centroid too (320 MB at 20M triangles).
    // centroid() sums the corners as the build did, so the sceneTris and centroids digests stay as
    // recorded.
    QCOMPARE(sizeof(SWMM2DResultsLayer::SceneTri), std::size_t(80));
}

void Test2DResultsVizFixes::aSavedRunsSceneIsTheOneTheSerialBuildMade_data()
{
    QTest::addColumn<int>("run");
    QTest::addColumn<bool>("onWorker");
    for (const bool worker : {false, true})
        for (const SceneRun run : {SceneRun::DegenerateTriangle, SceneRun::NonFiniteVertex,
                                   SceneRun::LargeMixed, SceneRun::LargeValid})
            QTest::newRow(
                qPrintable(sceneRunName(run) + (worker ? QStringLiteral(", worker open")
                                                       : QStringLiteral(", in setSource"))))
                << int(run) << worker;
}

void Test2DResultsVizFixes::aSavedRunsSceneIsTheOneTheSerialBuildMade()
{
    // D5-O3 (2026-12-24): the scene build, spread over the thread pool, builds what the serial build built,
    // product by product: each product's digest equals the one recorded from the serial build (HEAD 61d7d7455;
    // the grids of the three runs with a skipped triangle re-recorded after C-5, from the fixed build forced
    // serial) in scene_build_digests.json, in setSource (the GUI thread) and on the worker of a saved run's open.
    // SWMMVIS_RECORD_SCENE_DIGESTS names a file to record into instead; both opens of a run must then agree.
    QFETCH(int, run);
    QFETCH(bool, onWorker);
    const QString name = sceneRunName(SceneRun(run));
    const QString path = sceneRun(SceneRun(run));
    QVERIFY(!path.isEmpty());
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setAsyncOpen(onWorker);
    auto file = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(file->open(path));
    layer.setSource(std::move(file));
    QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 60000);
    QVERIFY(layer.cellCount() > 0);
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 60000);
    const QMap<QString, QString> got = sceneDigests(layer);

    const QString record = qEnvironmentVariable("SWMMVIS_RECORD_SCENE_DIGESTS");
    if (!record.isEmpty()) {
        QJsonObject all = readSceneDigests(record);
        if (all.contains(name)) { // the other open of this run recorded it
            const QJsonObject first = all.value(name).toObject();
            for (auto it = got.cbegin(); it != got.cend(); ++it)
                QVERIFY2(first.value(it.key()).toString() == it.value(),
                         qPrintable(it.key() + QStringLiteral(": the two opens differ")));
        } else {
            QJsonObject products;
            for (auto it = got.cbegin(); it != got.cend(); ++it)
                products.insert(it.key(), it.value());
            all.insert(name, products);
            QFile out(record);
            QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
            out.write(QJsonDocument(all).toJson(QJsonDocument::Indented));
        }
        QSKIP("recorded");
    }

    const QJsonObject want = readSceneDigests(sceneDigestsPath()).value(name).toObject();
    QVERIFY2(!want.isEmpty(), "no digests recorded for this run");
    QCOMPARE(want.size(), got.size());
    for (auto it = got.cbegin(); it != got.cend(); ++it)
        QVERIFY2(want.value(it.key()).toString() == it.value(),
                 qPrintable(it.key() + QStringLiteral(" differs from the serial build's")));
}

void Test2DResultsVizFixes::aSkippedTriangleKeepsTheGridsOnTheMesh_data()
{
    QTest::addColumn<int>("run");
    QTest::addColumn<bool>("onWorker");
    for (const bool worker : {false, true})
        for (const SceneRun run : {SceneRun::DegenerateTriangle, SceneRun::LargeMixed})
            QTest::newRow(
                qPrintable(sceneRunName(run) + (worker ? QStringLiteral(", worker open")
                                                       : QStringLiteral(", in setSource"))))
                << int(run) << worker;
}

void Test2DResultsVizFixes::aSkippedTriangleKeepsTheGridsOnTheMesh()
{
    // C-5 (2026-12-24): the scene build leaves a triangle it skips (here one of zero area) out of both grids,
    // so the grids cover the mesh alone. Before, the skipped triangle's empty box sat at (0, 0): the grids of
    // a mesh at x 500,000 m reached the origin, hit their 1024 x 1024 cap, and a point pick scanned every
    // triangle.
    QFETCH(int, run);
    QFETCH(bool, onWorker);
    const QString path = sceneRun(SceneRun(run));
    QVERIFY(!path.isEmpty());
    SWMM2DResultsLayer layer;
    layer.setAsyncSurface(true);
    layer.setAsyncOpen(onWorker);
    auto file = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(file->open(path));
    layer.setSource(std::move(file));
    QTRY_VERIFY_WITH_TIMEOUT(!layer.sourceLoading(), 60000);
    QVERIFY(layer.cellCount() > 0);
    QTRY_VERIFY_WITH_TIMEOUT(!layer.surfaceBusy(), 60000);

    const QRectF mesh = layer.m_sceneBBox;
    QVERIFY(mesh.left() > 1000.0); // the fixture lies far from the origin
    for (const MeshSpatialGrid *grid : {&layer.m_triGrid, &layer.m_pickGrid}) {
        QVERIFY(!grid->isEmpty());
        const QRectF e = grid->extent;
        QVERIFY2(e.left() >= mesh.left() && e.right() <= mesh.right() && e.top() >= mesh.top() &&
                     e.bottom() <= mesh.bottom(),
                 qPrintable(QStringLiteral("a grid reaches (%1, %2), outside the mesh")
                                .arg(e.left())
                                .arg(e.top())));
    }
    // A pick at the mesh's center scans a few dozen candidates, not every triangle.
    const int *begin = nullptr, *end = nullptr;
    layer.m_pickGrid.candidatesAtPoint(mesh.center().x(), mesh.center().y(), begin, end);
    QVERIFY(end - begin > 0);
    QVERIFY2(end - begin <= 64, qPrintable(QStringLiteral("%1 candidates").arg(end - begin)));
}

// Issue 2 — scrubbing a live source to an earlier frame clears follow-live, so
// a subsequent refreshTimeRange() (the per-tick live ingest) does NOT snap the
// cursor back to the newest frame.
void Test2DResultsVizFixes::liveScrubHoldsFrame()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<FakeSource>(
        /*live=*/true, std::vector<float>{0.1f, 0.5f, 1.0f}));

    // Seed at the newest frame (follow-live armed by default).
    layer.refreshTimeRange();
    QVERIFY(layer.followLive());

    // User scrubs back to frame 1 (not the last) → follow-live clears.
    layer.setCurrentSimTime(layer.source()->simTimeAt(1));
    QCOMPARE(layer.currentTimeIndex(), 1);
    QVERIFY(!layer.followLive());

    // The next live tick must NOT advance the held frame.
    layer.refreshTimeRange();
    QCOMPARE(layer.currentTimeIndex(), 1);
}

void Test2DResultsVizFixes::liveSeekToLastReArmsFollow()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<FakeSource>(
        /*live=*/true, std::vector<float>{0.1f, 0.5f, 1.0f}));

    layer.setCurrentSimTime(layer.source()->simTimeAt(0));
    QVERIFY(!layer.followLive());

    // Seeking to the latest frame re-subscribes to live.
    layer.setCurrentSimTime(layer.source()->simTimeAt(2));
    QCOMPARE(layer.currentTimeIndex(), 2);
    QVERIFY(layer.followLive());
}

// Issue 4 — at the peak frame the animated interpolated depth equals the
// max-depth envelope sample at the same point (both reduced through the shared
// reconstruction). All cells peak at the last frame in this fixture.
void Test2DResultsVizFixes::maxDepthMatchesAnimatedAtPeak()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<FakeSource>(
        /*live=*/false, std::vector<float>{0.1f, 0.5f, 1.0f}));

    const QVector<float> vertMax = layer.maxDepthPerVertex();
    QCOMPARE(vertMax.size(), 4);

    // Show the peak frame (index 2). A point inside tri0 (centroid ~ (0.67,0.33)
    // → scene y is flipped, so use a point we know lies in the mesh bbox).
    layer.setCurrentTimeIndex(2);
    const QPointF p(0.6, -0.3); // scene space: y = -modelY (see rebuildSceneGeometry_)

    const float animated = layer.depthAtSceneInterp(p);
    const float envelope = layer.maxDepthAtSceneInterp(p, vertMax);
    QVERIFY(animated > 0.0f);                       // point is wet
    QVERIFY(std::abs(animated - envelope) < 1e-4f); // consistent at the peak
}

// Issue 5 — with no edge-flux data the velocity field is empty, so
// velocityAtScene reports "no flow" everywhere, and an off-mesh point is false.
void Test2DResultsVizFixes::velocityFalseWithoutFlux()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<FakeSource>(false, std::vector<float>{0.5f}));
    layer.setCurrentTimeIndex(0);

    float vx = 1.0f, vy = 1.0f;
    QVERIFY(!layer.velocityAtScene(QPointF(0.5, -0.5), vx, vy)); // in-mesh, no flux
    QCOMPARE(vx, 0.0f);
    QCOMPARE(vy, 0.0f);
    QVERIFY(!layer.velocityAtScene(QPointF(99.0, 99.0), vx, vy)); // off-mesh
}

QTEST_MAIN(Test2DResultsVizFixes)
#include "test_2dresults_vizfixes.moc"
