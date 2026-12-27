/**
 * @file      test_plot_batch_counts.cpp
 * @brief     Tests for plot batch counts.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Counts reads and resolutions for multi-series plots
 * (workplans/RAINFALL_2D_AND_PLOTTING_PLAN_2026-09-25.md, steps 3–4):
 *   - Adding S series through ComparisonPlotDialog's batch entry points
 *     resolves each series ONCE — not S(S+1)/2 times, which is what one chart
 *     rebuild per addition cost.
 *   - A live-tail refresh resolves each series' tail once, in one batch.
 *   - Mesh2DRunLayer::getSeriesBatch reads each frame of each dataset once,
 *     however many cells are selected, and returns exactly what the
 *     per-series path returns (values, tails, failed-read and missing-geometry
 *     refusals).
 *
 * Registered in tests/gui/CMakeLists.txt with the full-app link pattern
 * (swmmvis_link_full_app_deps): it drives the real ComparisonPlotDialog,
 * SWMM2DResultsLayer and Mesh2DRunLayer. Recreates a reviewable HDF5 artifact
 * under test_artifacts; the opt-in external-file benchmark reads its input only.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "layers/swmm2dresultslayer.h"
#include "plot/comparisonplotmodel.h"
#include "plot/mesh2drunlayer.h"
#include "plot/utctimeaxis.h"
#include "ui/dialogs/comparisonplotdialog.h"

#include <hdf5.h>

#include <QChart>
#include <QChartView>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QPushButton>
#include <QFileInfo>
#include <QGraphicsTextItem>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QSplitter>
#include <QTest>
#include <QTextDocument>
#include <QTimeZone>
#include <QTimer>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

using namespace openswmmvis::plot;
using openswmmvis::ui::ComparisonPlotDialog;

namespace
{

// Three samples per series; counts every per-series resolution.
class CountingRunLayer : public IRunLayer
{
public:
    mutable int calls = 0;

    /**
     *
     * @brief Read the fixed Counting scenario label.
     * @return Owned QString; no model or file lookup.
     *
     */
    QString scenarioName() const override { return QStringLiteral("Counting"); }
    /**
     *
     * @brief Report synthetic plotting units.
     * @return SI enum, independent of requested attribute or generated integer values.
     *
     */
    UnitSystem unitSystem() const override { return UnitSystem::SI; }
    /**
     *
     * @brief Report the synthetic run start in engine SWMM datetime days.
     * @return Constant 46023.0; no astronomical Julian-date conversion is performed.
     *
     */
    double startDateJulian() const override { return 46023.0; }
    /**
     *
     * @brief Read the mutable available-period count.
     * @return periods, initially three, without nonnegative validation.
     *
     */
    int periodCount() const override { return periods; }
    /**
     *
     * @brief Report the fixed synthetic one-minute output interval.
     * @return Sixty seconds.
     *
     */
    int reportStepSeconds() const override { return 60; }
    /**
     *
     * @brief Count a resolution and append synthetic minute-spaced samples to a caller buffer.
     * @param ref Unused borrowed object reference; identity/index validity is not checked.
     * @param attribute Unused attribute; every request receives the same integer ramp.
     * @param out Borrowed mutable series. Requires firstPeriod>=0 and sensible periods;
     * appends start+i/1440 day timestamps and numeric i for firstPeriod..periods-1
     * without clearing old vectors. Sets ok=true/periodCount and increments calls even
     * for an empty range; other metadata/error text is retained. Allocation failures
     * can leave partial buffers. No file IO or synchronization.
     *
     */
    void getSeriesAt(const ObjectRef &ref, PlotAttribute attribute, SeriesData &out) const override
    {
        ++calls;
        out.ok = true;
        out.periodCount = periods;
        for (int i = out.firstPeriod; i < periods; ++i) {
            out.timesJulian.push_back(startDateJulian() + i / 1440.0);
            out.values.push_back(i);
        }
    }

    int periods = 3;
};

// One row per attribute with its own time extent and y-label width: depth covers periods
// 20..59 with values below one, HGL covers all of 0..59 with six-digit values.
class UnevenRunLayer : public CountingRunLayer
{
public:
    UnevenRunLayer() { periods = 60; }
    /**
     * @brief Append minute samples from the attribute's own first period.
     * @param ref Unused object reference.
     * @param attribute Depth starts at depthStart; any other attribute starts at zero.
     * @param out Series appended from the later of its cursor and the attribute's start.
     */
    void getSeriesAt(const ObjectRef &, PlotAttribute attribute, SeriesData &out) const override
    {
        const bool depth = attribute == PlotAttribute::Mesh2DDepth;
        out.ok = true;
        out.periodCount = periods;
        for (int i = std::max(out.firstPeriod, depth ? depthStart : 0); i < periods; ++i) {
            out.timesJulian.push_back(startDateJulian() + i / 1440.0);
            out.values.push_back(depth ? i / 100.0 : 123456.0 + i);
        }
    }
    int depthStart = 20;
};

/**
 * @brief List the dialog's current time-series charts, top row first.
 * @param dlg Live dialog; charts replaced by a rebuild are deleted first.
 * @return Borrowed charts, valid until the next rebuild.
 */
QVector<QChart *> timeCharts(ComparisonPlotDialog &dlg)
{
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVector<QChart *> charts;
    auto *rows = dlg.findChild<QSplitter *>(QStringLiteral("charts"));
    for (int r = 0; rows && r < rows->count(); ++r)
        for (auto *view : rows->widget(r)->findChildren<QChartView *>())
            for (auto *axis : view->chart()->axes(Qt::Horizontal))
                if (qobject_cast<UtcTimeAxis *>(axis))
                    charts.append(view->chart());
    return charts;
}

/** @brief The UTC time axis of a chart from timeCharts(). */
UtcTimeAxis *timeAxis(QChart *chart)
{
    return qobject_cast<UtcTimeAxis *>(chart->axes(Qt::Horizontal).first());
}

/** @brief The time-axis labels that are not drawn on the chart; empty when all are. */
QStringList undrawnLabels(QChart *chart)
{
    QStringList drawn;
    for (auto *item : chart->scene()->items())
        if (auto *text = qgraphicsitem_cast<QGraphicsTextItem *>(item); text && text->isVisible())
            drawn.append(text->toPlainText());
    QStringList missing;
    for (const QString &label : timeAxis(chart)->categoriesLabels()) {
        QTextDocument plain;
        plain.setHtml(label);
        if (!drawn.contains(plain.toPlainText()))
            missing.append(label);
    }
    return missing;
}

/** @brief Add one depth row and one HGL row for cell 0 of @p layer. */
void addUnevenRows(ComparisonPlotDialog &dlg, const std::shared_ptr<UnevenRunLayer> &layer)
{
    RunSource rs;
    rs.layer = layer;
    const int run = dlg.model()->addRunSource(std::move(rs));
    dlg.addCellSeries(run, {0}, {PlotAttribute::Mesh2DDepth, PlotAttribute::Mesh2DHGL});
}

// Unit square split into two triangles; flat bed at z = 1. Five 1-minute
// frames. Depth differs per cell and frame; rainfall is present, the
// cumulative rain-volume dataset is absent, and there is no edge geometry.
class CountingMeshSource : public IMesh2DSource
{
public:
    static constexpr int kFrames = 5;
    int depthReads = 0;
    int rainReads = 0;

    /**
     *
     * @brief Report four unit-square fixture vertices.
     * @return Four, with no mesh allocation.
     *
     */
    int vertexCount() const override { return 4; }
    /**
     *
     * @brief Report two native triangle fixture cells.
     * @return Two, sharing the square diagonal.
     *
     */
    int triangleCount() const override { return 2; }
    /**
     *
     * @brief Report the synthetic output clock length.
     * @return Five frames.
     *
     */
    int timeCount() const override { return kFrames; }

    /**
     *
     * @brief Replace output arrays with a meter unit-square mesh at one-meter bed elevation.
     * @param vx Borrowed output four x coordinates.
     * @param vy Borrowed output four matching y coordinates.
     * @param vz Borrowed output four elevations, all one meter.
     * @param tris Borrowed output zero-based triangles (0,1,2)/(0,2,3).
     * @return True on completion; sequential allocations may partially update outputs
     * on exception. No pointers retained or read counters changed.
     *
     */
    bool readMeshGeometry(std::vector<double> &vx, std::vector<double> &vy, std::vector<double> &vz,
                          std::vector<std::array<int, 3>> &tris) override
    {
        vx = {0.0, 1.0, 1.0, 0.0};
        vy = {0.0, 0.0, 1.0, 1.0};
        vz = {1.0, 1.0, 1.0, 1.0};
        tris = {{0, 1, 2}, {0, 2, 3}};
        return true;
    }

    /**
     *
     * @brief Read two increasing synthetic native-cell depths and count valid reads.
     * @param t Zero-based frame index 0..4.
     * @param depths Borrowed output replaced by 0.1*(t+1),0.2*(t+1) meters.
     * @return False for invalid time with output/counter unchanged; true after incrementing
     * depthReads and filling. Allocation failure may leave the counter incremented.
     *
     */
    bool readDepthsAt(int t, std::vector<float> &depths) override
    {
        if (t < 0 || t >= kFrames)
            return false;
        ++depthReads;
        depths = {0.1f * float(t + 1), 0.2f * float(t + 1)};
        return true;
    }

    /**
     *
     * @brief Read the synthetic instantaneous rainfall dataset and count valid reads.
     * @param dataset Borrowed nonnull null-terminated dataset ID; only exact
     * Mesh2_face_rainfall is accepted.
     * @param t Zero-based frame index 0..4.
     * @param values Borrowed output two rainfall rates 1e-6/2e-6*(t+1) in m/s.
     * @return False on invalid time/name without writes; true after incrementing rainReads
     * and assignment. No field-name normalization or output-reference retention.
     *
     */
    bool readFaceFieldAt(const char *dataset, int t, std::vector<float> &values) override
    {
        if (t < 0 || t >= kFrames || std::strcmp(dataset, "Mesh2_face_rainfall") != 0)
            return false;
        ++rainReads;
        values = {1.0e-6f * float(t + 1), 2.0e-6f * float(t + 1)}; // m/s
        return true;
    }

    /**
     *
     * @brief Map any representable synthetic index to the one-minute UTC clock.
     * @param t Frame index, normally 0..4 but not checked.
     * @return UTC 1 Jan 2026 plus 60*t seconds, including out-of-range extrapolation.
     *
     */
    QDateTime simTimeAt(int t) const override
    {
        return QDateTime(QDate(2026, 1, 1), QTime(0, 0), QTimeZone::UTC).addSecs(qint64(t) * 60);
    }
};

// Adds a cumulative rain volume in which cell 0 is a DRY cell whose rain
// falls between frames: its instantaneous rainfall snapshot is zero at every
// frame, while rain_cum grows. Frame 2 of rain_cum cannot be read.
class RainCumMeshSource : public CountingMeshSource
{
public:
    static constexpr float kCum0[kFrames] = {0.0f, 2.5e-4f, 2.5e-4f, 7.5e-4f, 7.5e-4f}; // m³

    /**
     *
     * @brief Advertise the cumulative rain-volume field for derived-rainfall tests.
     * @param dataset Borrowed nonnull null-terminated dataset ID.
     * @return True only for exact Mesh2_face_rain_cum, despite readFaceFieldAt also
     * supporting inherited instantaneous rainfall. No reads or counter changes.
     *
     */
    bool hasFaceField(const char *dataset) const override
    {
        return std::strcmp(dataset, "Mesh2_face_rain_cum") == 0;
    }

    /**
     *
     * @brief Use base depth/counter behavior then force the first native cell dry.
     * @param t Zero-based frame 0..4, rejected by the base otherwise.
     * @param depths Borrowed output base two-cell depths with index zero overwritten zero.
     * @return Base false without writes, otherwise true. Keeps second cell and read count;
     * requires successful base output of two entries before indexing.
     *
     */
    bool readDepthsAt(int t, std::vector<float> &depths) override
    {
        if (!CountingMeshSource::readDepthsAt(t, depths))
            return false;
        depths[0] = 0.0f;
        return true;
    }

    /**
     *
     * @brief Read cumulative rain volumes or inherited rainfall with dry-cell snapshots zeroed.
     * @param dataset Borrowed nonnull null-terminated ID. Exact Mesh2_face_rain_cum
     * selects cumulative cubic meters; other names delegate to the base rainfall reader.
     * @param t Frame 0..4; cumulative frame two is deliberately unavailable.
     * @param values Borrowed output two values on success, unchanged on refused reads.
     * @return False for invalid/unavailable cumulative frame or base refusal; true with
     * fixed cumulative first-cell sequence/1e-4*t second volume, or base m/s rainfall
     * with first rate zero. Only delegated successful rainfall increments rainReads.
     *
     */
    bool readFaceFieldAt(const char *dataset, int t, std::vector<float> &values) override
    {
        if (std::strcmp(dataset, "Mesh2_face_rain_cum") != 0) {
            if (!CountingMeshSource::readFaceFieldAt(dataset, t, values))
                return false;
            values[0] = 0.0f;
            return true;
        }
        if (t < 0 || t >= kFrames || t == 2)
            return false;
        values = {kCum0[t], 1.0e-4f * float(t)};
        return true;
    }
};

/**
 *
 * @brief Assert selected series payload fields agree using QtTest comparisons.
 * @param a Borrowed first series, with at least values.size() timestamps.
 * @param b Borrowed second series with coherent parallel arrays.
 * Checks ok, periodCount, both vector lengths and every value/timestamp; errors and
 * other metadata are not compared. A failed assertion returns from this helper
 * only, leaving the outer test running; inputs are never modified.
 *
 */
void compareSeries(const SeriesData &a, const SeriesData &b)
{
    QCOMPARE(a.ok, b.ok);
    QCOMPARE(a.periodCount, b.periodCount);
    QCOMPARE(a.timesJulian.size(), b.timesJulian.size());
    QCOMPARE(a.values.size(), b.values.size());
    for (std::size_t i = 0; i < a.values.size(); ++i) {
        QCOMPARE(a.timesJulian[i], b.timesJulian[i]);
        QCOMPARE(a.values[i], b.values[i]);
    }
}

// A real saved-results file: a zigzag strip of triangles (cell f uses
// vertices f, f+1, f+2), absolute SWMM times one minute apart, and depth,
// rainfall and edge-flux frames that vary per cell and frame. Written under
// the working directory so it can be inspected (transparent-IO rule).
/**
 *
 * @brief Create a deterministic native HDF5 plotting fixture under the current test_artifacts
 * directory.
 * @param faces Positive triangle count; faces+2 vertices form a zigzag strip.
 * @param frames Positive minute-spaced report count; counts/products must fit int,
 * hsize_t and allocation capacity. No argument validation.
 * @return Fixed plot_batch_saved_results.h5 path, or empty only if H5Fcreate fails.
 * Recreates/truncates this file, storing meter coordinates/depth, m/s rainfall, m3
 * cumulative rain and m3/s edge flux with SWMM-day times. Other HDF5 creation/write/
 * close statuses and directory creation are unchecked, so a returned path can hold
 * partial data. Allocations can throw; no model simulation is run.
 *
 */
QString writeSavedResults(int faces, int frames)
{
    QDir out(QDir::currentPath() + QStringLiteral("/test_artifacts"));
    QDir().mkpath(out.absolutePath());
    const QString path = out.filePath(QStringLiteral("plot_batch_saved_results.h5"));
    const hid_t fid = H5Fcreate(path.toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    if (fid < 0)
        return {};
    auto write = [&](const char *name, hid_t type, std::vector<hsize_t> dims, const void *data) {
        const hid_t sp = H5Screate_simple(int(dims.size()), dims.data(), nullptr);
        const hid_t ds = H5Dcreate2(fid, name, type, sp, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
        H5Dwrite(ds, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, data);
        H5Dclose(ds);
        H5Sclose(sp);
    };
    const int verts = faces + 2;
    std::vector<double> x(verts), y(verts), z(verts);
    for (int v = 0; v < verts; ++v) {
        x[v] = 0.5 * v;
        y[v] = v % 2;
        z[v] = 10.0 + 0.01 * v;
    }
    write("Mesh2_node_x", H5T_NATIVE_DOUBLE, {hsize_t(verts)}, x.data());
    write("Mesh2_node_y", H5T_NATIVE_DOUBLE, {hsize_t(verts)}, y.data());
    write("Mesh2_node_z", H5T_NATIVE_DOUBLE, {hsize_t(verts)}, z.data());
    std::vector<int> conn;
    for (int f = 0; f < faces; ++f)
        conn.insert(conn.end(), {f, f + 1, f + 2});
    write("Mesh2_face_nodes", H5T_NATIVE_INT, {hsize_t(faces), 3}, conn.data());
    std::vector<double> times(frames);
    for (int t = 0; t < frames; ++t)
        times[t] = 46023.0 + t / 1440.0;
    write("time", H5T_NATIVE_DOUBLE, {hsize_t(frames)}, times.data());
    std::vector<double> depth, rain, rainCum, flux;
    for (int t = 0; t < frames; ++t)
        for (int f = 0; f < faces; ++f) {
            depth.push_back(0.05 + 0.001 * t + 0.0001 * f);
            rain.push_back(1.0e-6 * (1 + (t + f) % 5));
            rainCum.push_back(1.0e-4 * t * (1 + f % 3));
            for (int e = 0; e < 3; ++e)
                flux.push_back(0.001 * (e + 1) * std::sin(0.1 * t + f));
        }
    write("Mesh2_face_depth", H5T_NATIVE_DOUBLE, {hsize_t(frames), hsize_t(faces)}, depth.data());
    write("Mesh2_face_rainfall", H5T_NATIVE_DOUBLE, {hsize_t(frames), hsize_t(faces)}, rain.data());
    write("Mesh2_face_rain_cum", H5T_NATIVE_DOUBLE, {hsize_t(frames), hsize_t(faces)},
          rainCum.data());
    write("Mesh2_edge_flux", H5T_NATIVE_DOUBLE, {hsize_t(frames), hsize_t(faces), 3}, flux.data());
    H5Fclose(fid);
    return path;
}

/**
 *
 * @brief Build the standard saved-result extraction request matrix.
 * @return Eighteen owned cell/attribute requests: cells zero/three/seven, six depth/
 * HGL/rainfall/velocity/rain-depth/mean-rainfall attributes, all from period zero.
 * Requires a consuming source with at least eight cells; performs no reads.
 *
 */
QVector<SeriesRequest> savedRequests()
{
    QVector<SeriesRequest> requests;
    for (int c : {0, 3, 7})
        for (PlotAttribute a : {PlotAttribute::Mesh2DDepth, PlotAttribute::Mesh2DHGL,
                                PlotAttribute::Mesh2DRainfall, PlotAttribute::Mesh2DVelocityMag,
                                PlotAttribute::Mesh2DRainDepth, PlotAttribute::Mesh2DRainfallAvg})
            requests.append({ObjectRef::forMesh2DCell(c), ResultDescriptor::forAttribute(a), 0});
    return requests;
}

/**
 *
 * @brief Open an HDF5 fixture into a caller-owned source reader.
 * @param path Borrowed readable saved-result filename, converted by the reader.
 * @return Unique open source or nullptr after failed-open cleanup. Allocation errors
 * propagate; the source file is read, not modified or owned by this pointer.
 *
 */
std::unique_ptr<HDF5Mesh2DSource> openSaved(const QString &path)
{
    auto source = std::make_unique<HDF5Mesh2DSource>();
    return source->open(path) ? std::move(source) : nullptr;
}

} // namespace

class TestPlotBatchCounts : public QObject
{
    Q_OBJECT
private slots:
    /**
     *
     * @brief Require batch additions to resolve every resulting series once per chart/statistics
     * consumer, rather than once per insertion.
     * Checks invalid vertex skipping and linear two-consumer counts for 20 then 25 series.
     *
     */
    void dialogBatchAddResolvesEachSeriesOnce();
    /**
     *
     * @brief Require a four-series live-tail refresh after two new periods to invoke four source
     * resolutions.
     *
     */
    void dialogLiveTailResolvesEachSeriesOnce();
    /** @brief Require rows with different data extents to open on one common time range. */
    void rowsOpenOnOneTimeRange();
    /** @brief Require a live tail to keep one range when a row receives its first points. */
    void liveTailKeepsRowsOnOneTimeRange();
    /** @brief Require a zoom on any row to redraw every other row's time labels. */
    void zoomOnOneRowRedrawsLabelsOnOthers();
    /** @brief Require the plot areas of all rows to line up despite unequal y labels. */
    void rowsLineUpDespiteYLabelWidth();
    /**
     *
     * @brief Require depth/HGL/rainfall for two cells to reuse five depth/rain reads each and
     * convert final rainfall to mm/hour.
     *
     */
    void meshBatchReadsEachFrameOnce();
    /**
     *
     * @brief Require batch/full-tail outputs to match single-series reads, with explicit missing
     * cumulative-data and edge-geometry refusals.
     *
     */
    void meshBatchMatchesPerSeriesPath();
    /**
     *
     * @brief Require cumulative rain-derived interval means/depth to reveal between-report
     * rainfall on a dry cell.
     * Checks batch/single equality, missing cumulative frame widening the next interval
     * and integration of mean mm/hour back to cumulative mm, including tail requests.
     *
     */
    void derivedRainSeriesShowRainOnDryCells();
    /**
     *
     * @brief Require a deferred saved-file extraction job to run on its own thread, read 40
     * frames and reproduce direct payloads.
     * Checks Loading states, one in-flight job, result acceptance and cached retrieval;
     * recreates the test HDF5 file through writeSavedResults.
     *
     */
    void workerJobMatchesDirectRead();
    /**
     *
     * @brief Require pre-canceled extraction to read zero frames and stay canceled until
     * explicit retry queues a new job.
     * Recreates the test HDF5 artifact and performs no asynchronous dialog work.
     *
     */
    void cancelledJobWaitsForRetry();
    /**
     *
     * @brief Require results for a prior source identity to be rejected after reopening the same
     * HDF5 path, then queue fresh loading.
     *
     */
    void staleJobIsRejected();
    /**
     *
     * @brief Require added saved-result series to start Loading, complete within ten seconds and
     * match direct reads with the loading strip hidden.
     *
     */
    void dialogLoadsSavedResultsOnWorker();
    /**
     *
     * @brief Require dialog Cancel to discard loading, Retry to complete and mid-load destruction
     * to finish within five seconds.
     * Recreates the test HDF5 artifact and requires a functioning GUI event loop; checks
     * Canceled/Loading display states and worker cleanup, not OS disk-cache eviction.
     *
     */
    void dialogCancelRetryAndCloseWhileLoading();
    /**
     *
     * @brief Optionally benchmark saved-result batched/cache/scalar/dialog extraction without
     * timing thresholds.
     * Skips without SWMMVIS_PLOT_BENCHMARK_FILE; requires readable depth/rainfall/velocity
     * results, nonempty cells/frames and GUI event handling. Tests 1/10/50 selected cells
     * when available and one/three attributes; SWMMVIS_PLOT_BENCHMARK_SCALAR enables
     * separate single-series comparison. Logs JSON timing/event-gap diagnostics, with
     * a fifteen-minute readiness timeout per dialog. Reads the supplied file without
     * writing it; uncached means a fresh adapter, not a flushed OS cache.
     *
     */
    void savedResultsBenchmark();
};

void TestPlotBatchCounts::dialogBatchAddResolvesEachSeriesOnce()
{
    ComparisonPlotDialog dlg;
    auto layer = std::make_shared<CountingRunLayer>();
    RunSource rs;
    rs.layer = layer;
    rs.label = QStringLiteral("Run");
    const int run = dlg.model()->addRunSource(std::move(rs));

    QVector<int> cells;
    for (int c = 0; c < 20; ++c)
        cells.append(c);
    QCOMPARE(dlg.addCellSeries(run, cells, {PlotAttribute::Mesh2DDepth}), 20);
    QCOMPARE(dlg.model()->seriesCount(), 20);
    // Each series resolves once for the charts and once for the statistics
    // panel (its own consumer, refreshed once per batch) — linear in S. One
    // rebuild per addition cost 20·21/2 = 210 for the charts alone.
    QCOMPARE(layer->calls, 2 * 20);

    // The generic batch entry point (vertex / all-attribute / picker paths)
    // costs one rebuild too — which re-resolves the existing 20 once each
    // (charts + statistics, as above).
    layer->calls = 0;
    QVector<QPair<ObjectRef, ResultDescriptor>> items;
    for (int v = 0; v < 5; ++v)
        items.append({ObjectRef::forMesh2DVertex(v),
                      ResultDescriptor::forAttribute(PlotAttribute::Mesh2DDepth)});
    items.append({ObjectRef::forMesh2DVertex(-1), // invalid: skipped
                  ResultDescriptor::forAttribute(PlotAttribute::Mesh2DDepth)});
    QCOMPARE(dlg.addSeriesBatch(run, items), 5);
    QCOMPARE(dlg.model()->seriesCount(), 25);
    QCOMPARE(layer->calls, 2 * 25);
}

void TestPlotBatchCounts::dialogLiveTailResolvesEachSeriesOnce()
{
    ComparisonPlotDialog dlg;
    auto layer = std::make_shared<CountingRunLayer>();
    RunSource rs;
    rs.layer = layer;
    const int run = dlg.model()->addRunSource(std::move(rs));
    QCOMPARE(dlg.addCellSeries(run, {0, 1, 2, 3}, {PlotAttribute::Mesh2DDepth}), 4);

    layer->calls = 0;
    layer->periods = 5; // the run grew two frames
    QVERIFY(QMetaObject::invokeMethod(&dlg, "appendChartTails", Qt::DirectConnection));
    QCOMPARE(layer->calls, 4);
}

void TestPlotBatchCounts::rowsOpenOnOneTimeRange()
{
    ComparisonPlotDialog dlg;
    auto layer = std::make_shared<UnevenRunLayer>();
    addUnevenRows(dlg, layer);
    const auto charts = timeCharts(dlg);
    QCOMPARE(charts.size(), 2);
    const QDateTime start(QDate(2026, 1, 1), QTime(0, 0), QTimeZone::UTC);
    for (auto *chart : charts) {
        QCOMPARE(timeAxis(chart)->min(), start);
        QCOMPARE(timeAxis(chart)->max(), start.addSecs(59 * 60));
    }
}

void TestPlotBatchCounts::liveTailKeepsRowsOnOneTimeRange()
{
    ComparisonPlotDialog dlg;
    auto layer = std::make_shared<UnevenRunLayer>();
    layer->depthStart = 60; // the depth row has no points yet
    addUnevenRows(dlg, layer);
    layer->periods = 70;
    QVERIFY(QMetaObject::invokeMethod(&dlg, "appendChartTails", Qt::DirectConnection));
    const auto charts = timeCharts(dlg);
    QCOMPARE(charts.size(), 2);
    const QDateTime start(QDate(2026, 1, 1), QTime(0, 0), QTimeZone::UTC);
    for (auto *chart : charts) {
        QCOMPARE(timeAxis(chart)->min(), start);
        QCOMPARE(timeAxis(chart)->max(), start.addSecs(69 * 60));
    }
}

void TestPlotBatchCounts::zoomOnOneRowRedrawsLabelsOnOthers()
{
    ComparisonPlotDialog dlg;
    addUnevenRows(dlg, std::make_shared<UnevenRunLayer>());
    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    QTest::qWait(100);
    const auto charts = timeCharts(dlg);
    QCOMPARE(charts.size(), 2);
    const QDateTime start(QDate(2026, 1, 1), QTime(0, 0), QTimeZone::UTC);
    for (int source : {1, 0}) {
        const QDateTime lo = start.addSecs((25 + 5 * source) * 60);
        timeAxis(charts[source])->setRange(lo, lo.addSecs(12 * 60));
        QTest::qWait(50);
        for (auto *chart : charts) {
            QCOMPARE(timeAxis(chart)->min(), lo);
            QVERIFY(!timeAxis(chart)->categoriesLabels().isEmpty());
            QCOMPARE(undrawnLabels(chart), QStringList());
        }
    }
}

void TestPlotBatchCounts::rowsLineUpDespiteYLabelWidth()
{
    ComparisonPlotDialog dlg;
    addUnevenRows(dlg, std::make_shared<UnevenRunLayer>());
    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    for (int width : {1100, 1400, 900}) {
        dlg.resize(width, 720);
        QTest::qWait(150);
        const auto charts = timeCharts(dlg);
        QCOMPARE(charts.size(), 2);
        const QRectF a = charts[0]->plotArea(), b = charts[1]->plotArea();
        QVERIFY2(std::abs(a.left() - b.left()) <= 1.0 && std::abs(a.right() - b.right()) <= 1.0,
                 qPrintable(QStringLiteral("%1..%2 against %3..%4")
                                .arg(a.left()).arg(a.right()).arg(b.left()).arg(b.right())));
    }
}

void TestPlotBatchCounts::meshBatchReadsEachFrameOnce()
{
    SWMM2DResultsLayer layer;
    auto owned = std::make_unique<CountingMeshSource>();
    CountingMeshSource *src = owned.get();
    layer.setSource(std::move(owned));
    Mesh2DRunLayer run(&layer);

    QVector<SeriesRequest> requests;
    for (int c : {0, 1})
        for (PlotAttribute a :
             {PlotAttribute::Mesh2DDepth, PlotAttribute::Mesh2DHGL, PlotAttribute::Mesh2DRainfall})
            requests.append({ObjectRef::forMesh2DCell(c), ResultDescriptor::forAttribute(a), 0});

    src->depthReads = src->rainReads = 0;
    QVector<SeriesData> out;
    run.getSeriesBatch(requests, out);
    QCOMPARE(out.size(), requests.size());
    for (const auto &d : out)
        QVERIFY2(d.ok, qPrintable(d.errorMessage));
    // Six series over two cells: each frame's depth and rainfall read once.
    QCOMPARE(src->depthReads, CountingMeshSource::kFrames);
    QCOMPARE(src->rainReads, CountingMeshSource::kFrames);

    // Rainfall is reported in mm/hr: 2e-6 m/s at frame 4 of cell 1 → 36 mm/hr.
    QVERIFY(std::fabs(out[5].values[4] - 2.0e-6f * 5.0f * 3.6e6) < 1e-6);
}

void TestPlotBatchCounts::meshBatchMatchesPerSeriesPath()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<CountingMeshSource>());
    Mesh2DRunLayer run(&layer);

    const QVector<PlotAttribute> attrs = {
        PlotAttribute::Mesh2DDepth, PlotAttribute::Mesh2DHGL, PlotAttribute::Mesh2DRainfall,
        PlotAttribute::Mesh2DRainVolume, PlotAttribute::Mesh2DVelocityMag};
    for (int firstPeriod : {0, 3}) {
        QVector<SeriesRequest> requests;
        for (int c : {0, 1})
            for (PlotAttribute a : attrs)
                requests.append(
                    {ObjectRef::forMesh2DCell(c), ResultDescriptor::forAttribute(a), firstPeriod});
        QVector<SeriesData> batch;
        run.getSeriesBatch(requests, batch);
        for (int k = 0; k < requests.size(); ++k) {
            // A non-HDF5 source is never cached, so getSeriesAt is the
            // per-series path the batch must reproduce.
            SeriesData single;
            single.firstPeriod = firstPeriod;
            run.getSeriesAt(requests[k].ref, requests[k].descriptor.attr, single);
            compareSeries(batch[k], single);
        }
        // A missing dataset is a refusal, not a silent run of gaps or zeros.
        const int volume = attrs.indexOf(PlotAttribute::Mesh2DRainVolume);
        const int velocity = attrs.indexOf(PlotAttribute::Mesh2DVelocityMag);
        if (firstPeriod == 0) {
            QVERIFY(!batch[volume].ok);
            QVERIFY(!batch[volume].errorMessage.isEmpty());
        }
        QVERIFY(!batch[velocity].ok);
        QVERIFY(batch[velocity].errorMessage.contains(QStringLiteral("Edge geometry")));
        // A tail request returns only frames >= firstPeriod.
        QCOMPARE(int(batch[0].values.size()), CountingMeshSource::kFrames - firstPeriod);
    }
}

// A dry cell whose rain fell between report instants: the instantaneous
// rainfall reads zero at every frame, but the interval mean and cumulative
// depth show the rain. Cell area is 0.5 m², frames are 60 s apart.
void TestPlotBatchCounts::derivedRainSeriesShowRainOnDryCells()
{
    SWMM2DResultsLayer layer;
    layer.setSource(std::make_unique<RainCumMeshSource>());
    Mesh2DRunLayer run(&layer);
    QVERIFY(run.supportsAttribute(PlotAttribute::Mesh2DRainfallAvg));
    QVERIFY(run.supportsAttribute(PlotAttribute::Mesh2DRainDepth));

    const QVector<PlotAttribute> attrs = {
        PlotAttribute::Mesh2DRainfall, PlotAttribute::Mesh2DRainfallAvg,
        PlotAttribute::Mesh2DRainDepth, PlotAttribute::Mesh2DDepth};
    for (int firstPeriod : {0, 3, 4}) {
        QVector<SeriesRequest> requests;
        for (int c : {0, 1})
            for (PlotAttribute a : attrs)
                requests.append(
                    {ObjectRef::forMesh2DCell(c), ResultDescriptor::forAttribute(a), firstPeriod});
        QVector<SeriesData> batch;
        run.getSeriesBatch(requests, batch);
        for (int k = 0; k < requests.size(); ++k) {
            SeriesData single;
            single.firstPeriod = firstPeriod;
            run.getSeriesAt(requests[k].ref, requests[k].descriptor.attr, single);
            compareSeries(batch[k], single);
        }
        if (firstPeriod != 0)
            continue;
        for (double v : batch[0].values)
            QCOMPARE(v, 0.0); // snapshot: no rain seen
        for (double v : batch[3].values)
            QCOMPARE(v, 0.0); // and the cell is dry
        // Interval means: frame 0 has no interval; unreadable frame 2 widens
        // frame 3's interval to 120 s instead of reading as zero.
        const auto &mean = batch[1];
        QCOMPARE(int(mean.values.size()), 3);
        const double mmhr = 3600000.0 / 0.5; // m³/s over 0.5 m² → mm/hr
        QVERIFY(std::fabs(mean.values[0] - double(2.5e-4f) / 60.0 * mmhr) < 1e-9);
        QVERIFY(std::fabs(mean.values[1] - (double(7.5e-4f) - double(2.5e-4f)) / 120.0 * mmhr) <
                1e-9);
        QCOMPARE(mean.values[2], 0.0);
        QVERIFY(mean.values[0] > 29.0);
        const auto &depth = batch[2]; // mm
        QCOMPARE(int(depth.values.size()), 4);
        QCOMPARE(depth.values[0], 0.0);
        QVERIFY(std::fabs(depth.values[3] - double(7.5e-4f) / 0.5 * 1000.0) < 1e-12);
        // The means integrate back to the depth the cell received.
        double integral = 0.0;
        for (std::size_t i = 0; i < mean.values.size(); ++i) {
            const double seconds =
                (mean.timesJulian[i] - (i ? mean.timesJulian[i - 1] : batch[2].timesJulian[0])) *
                86400.0;
            integral += mean.values[i] * seconds / 3600.0;
        }
        QVERIFY(std::fabs(integral - depth.values[3]) < 1e-6);
    }
}

namespace
{
/**
 *
 * @brief Resolve every dialog series and check its current ok flags.
 * @param dlg Borrowed live GUI-thread dialog/model; resolution may initiate or
 * inspect extraction/cache work, so this is not a side-effect-free status accessor.
 * @return True when every resolved series is ok, including a vacuously empty list.
 * The fixture callers assert added series counts before using this predicate.
 *
 */
bool allLoaded(ComparisonPlotDialog &dlg)
{
    const auto data = dlg.model()->resolveAllSeries();
    return std::all_of(data.cbegin(), data.cend(), [](const SeriesData &d) { return d.ok; });
}
const QString kLoading = QStringLiteral("Loading…");
const QString kCancelled = QStringLiteral("Loading canceled");
} // namespace

// A deferred adapter reads nothing itself; the job it hands out, run on
// another thread with its own reader, reproduces the direct read exactly.
void TestPlotBatchCounts::workerJobMatchesDirectRead()
{
    const QString path = writeSavedResults(12, 40);
    QVERIFY(!path.isEmpty());
    SWMM2DResultsLayer layer;
    layer.setSource(openSaved(path));
    Mesh2DRunLayer direct(&layer), deferred(&layer);
    deferred.setDeferFileReads(true);
    const auto requests = savedRequests();

    QVector<SeriesData> expected, pending, loaded;
    direct.getSeriesBatch(requests, expected);
    for (const auto &d : expected)
        QVERIFY2(d.ok, qPrintable(d.errorMessage));
    deferred.getSeriesBatch(requests, pending);
    for (const auto &d : pending) {
        QVERIFY(!d.ok);
        QCOMPARE(d.errorMessage, kLoading);
    }

    const Mesh2DExtractionJob job = deferred.takeExtractionJob();
    QCOMPARE(job.requests.size(), requests.size());
    QCOMPARE(job.frames, 40);
    // In flight: resolving again neither reads nor queues a second job.
    deferred.getSeriesBatch(requests, pending);
    QVERIFY(deferred.takeExtractionJob().isEmpty());

    QVector<SeriesData> results;
    std::atomic<bool> cancel{false};
    std::atomic<int> frames{0};
    bool ok = false;
    std::thread worker([&]() { ok = job.run(results, cancel, frames); });
    worker.join();
    QVERIFY(ok);
    QCOMPARE(frames.load(), 40);
    QVERIFY(deferred.acceptExtraction(job, results));
    deferred.getSeriesBatch(requests, loaded);
    for (int k = 0; k < requests.size(); ++k)
        compareSeries(loaded[k], expected[k]);
}

void TestPlotBatchCounts::cancelledJobWaitsForRetry()
{
    const QString path = writeSavedResults(12, 40);
    SWMM2DResultsLayer layer;
    layer.setSource(openSaved(path));
    Mesh2DRunLayer run(&layer);
    run.setDeferFileReads(true);
    const auto requests = savedRequests();
    QVector<SeriesData> out, results;
    run.getSeriesBatch(requests, out);
    const Mesh2DExtractionJob job = run.takeExtractionJob();

    std::atomic<bool> cancel{true};
    std::atomic<int> frames{0};
    QVERIFY(!job.run(results, cancel, frames));
    QCOMPARE(frames.load(), 0); // checked before the first frame
    run.cancelExtraction(job);
    QVERIFY(run.hasCancelled());
    run.getSeriesBatch(requests, out);
    for (const auto &d : out)
        QCOMPARE(d.errorMessage, kCancelled);
    QVERIFY(run.takeExtractionJob().isEmpty()); // no reload until asked

    run.retryCancelled();
    run.getSeriesBatch(requests, out);
    QCOMPARE(run.takeExtractionJob().requests.size(), requests.size());
}

void TestPlotBatchCounts::staleJobIsRejected()
{
    const QString path = writeSavedResults(12, 40);
    SWMM2DResultsLayer layer;
    layer.setSource(openSaved(path));
    Mesh2DRunLayer run(&layer);
    run.setDeferFileReads(true);
    const auto requests = savedRequests();
    QVector<SeriesData> out, results;
    run.getSeriesBatch(requests, out);
    const Mesh2DExtractionJob job = run.takeExtractionJob();
    std::atomic<bool> cancel{false};
    std::atomic<int> frames{0};
    QVERIFY(job.run(results, cancel, frames));

    // The same file reopened is a new source: results prepared for the old
    // one are dropped and the series queue again against the new one.
    layer.setSource(openSaved(path));
    QVERIFY(!run.acceptExtraction(job, results));
    run.getSeriesBatch(requests, out);
    for (const auto &d : out)
        QCOMPARE(d.errorMessage, kLoading);
    QCOMPARE(run.takeExtractionJob().requests.size(), requests.size());
}

void TestPlotBatchCounts::dialogLoadsSavedResultsOnWorker()
{
    const QString path = writeSavedResults(12, 40);
    SWMM2DResultsLayer layer;
    layer.setSource(openSaved(path));
    ComparisonPlotDialog dlg;
    RunSource rs;
    rs.layer = std::make_shared<Mesh2DRunLayer>(&layer);
    const int run = dlg.model()->addRunSource(std::move(rs));

    const QVector<PlotAttribute> attrs{PlotAttribute::Mesh2DDepth, PlotAttribute::Mesh2DRainfall};
    QCOMPARE(dlg.addCellSeries(run, {0, 3, 7}, attrs), 6);
    // The addition returned without reading the file on the GUI thread.
    for (const auto &d : dlg.model()->resolveAllSeries())
        QCOMPARE(d.errorMessage, kLoading);

    QTRY_VERIFY_WITH_TIMEOUT(allLoaded(dlg), 10000);
    QVERIFY(!dlg.isLoadingResults());
    auto *strip = dlg.findChild<QWidget *>(QStringLiteral("loadStrip"));
    QVERIFY(strip && strip->isHidden());

    Mesh2DRunLayer direct(&layer);
    const auto loaded = dlg.model()->resolveAllSeries();
    for (int i = 0; i < loaded.size(); ++i) {
        const auto &spec = dlg.model()->spec(i);
        SeriesData expected;
        direct.getSeriesAt(spec.objectRef, spec.attribute, expected);
        compareSeries(loaded[i], expected);
    }
}

void TestPlotBatchCounts::dialogCancelRetryAndCloseWhileLoading()
{
    const QString path = writeSavedResults(12, 40);
    SWMM2DResultsLayer layer;
    layer.setSource(openSaved(path));
    auto *dlg = new ComparisonPlotDialog;
    RunSource rs;
    rs.layer = std::make_shared<Mesh2DRunLayer>(&layer);
    const int run = dlg->model()->addRunSource(std::move(rs));
    auto *button = dlg->findChild<QPushButton *>(QStringLiteral("loadButton"));
    auto *strip = dlg->findChild<QWidget *>(QStringLiteral("loadStrip"));
    QVERIFY(button && strip);

    QCOMPARE(dlg->addCellSeries(run, {0, 3}, {PlotAttribute::Mesh2DDepth}), 2);
    QTRY_VERIFY(dlg->isLoadingResults());
    QCOMPARE(button->text(), QStringLiteral("Cancel"));
    button->click(); // a pressed Cancel always discards
    QTRY_VERIFY(!dlg->isLoadingResults());
    QVERIFY(!strip->isHidden());
    QCOMPARE(button->text(), QStringLiteral("Retry"));
    for (const auto &d : dlg->model()->resolveAllSeries())
        QCOMPARE(d.errorMessage, kCancelled);

    button->click(); // Retry
    QTRY_VERIFY_WITH_TIMEOUT(allLoaded(*dlg), 10000);
    QTRY_VERIFY(strip->isHidden());

    // Closing mid-load cancels the worker and waits for at most one frame.
    QCOMPARE(dlg->addCellSeries(run, {5, 9}, {PlotAttribute::Mesh2DRainfall}), 2);
    QTRY_VERIFY(dlg->isLoadingResults());
    QElapsedTimer timer;
    timer.start();
    delete dlg;
    QVERIFY(timer.elapsed() < 5000);
}

// Opt-in wall-time benchmark of the real saved-results adapter and dialog.
// Example: SWMMVIS_PLOT_BENCHMARK_FILE=/absolute/results.2d.h5
//          QT_QPA_PLATFORM=offscreen test_plot_batch_counts savedResultsBenchmark
// "Uncached" means a fresh adapter, not a flushed operating-system disk cache.
// No timing assertions: hardware and file compression determine the baseline.
void TestPlotBatchCounts::savedResultsBenchmark()
{
    const QString path = qEnvironmentVariable("SWMMVIS_PLOT_BENCHMARK_FILE");
    if (path.isEmpty())
        QSKIP("Set SWMMVIS_PLOT_BENCHMARK_FILE to benchmark saved results");
    SWMM2DResultsLayer layer;
    auto source = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY2(source->open(path), qPrintable(path));
    const int faces = source->triangleCount();
    const int periods = source->timeCount();
    QVERIFY(faces > 0 && periods > 0);
    layer.setSource(std::move(source));

    const bool compareScalar = qEnvironmentVariableIntValue("SWMMVIS_PLOT_BENCHMARK_SCALAR") != 0;
    for (int count : {1, 10, 50}) {
        if (count > faces)
            continue;
        for (int variables : {1, 3}) {
            QVector<PlotAttribute> attrs{PlotAttribute::Mesh2DDepth};
            if (variables == 3)
                attrs << PlotAttribute::Mesh2DRainfall << PlotAttribute::Mesh2DVelocityMag;
            QVector<int> cells;
            QVector<SeriesRequest> requests;
            for (int c = 0; c < count; ++c) {
                const int cell = c * (faces / count);
                cells.append(cell);
                for (const auto attr : attrs)
                    requests.append(
                        {ObjectRef::forMesh2DCell(cell), ResultDescriptor::forAttribute(attr), 0});
            }
            auto run = std::make_shared<Mesh2DRunLayer>(&layer);
            QVector<SeriesData> batch, cached;
            QElapsedTimer timer;
            timer.start();
            run->getSeriesBatch(requests, batch);
            const double uncachedMs = timer.nsecsElapsed() / 1e6;
            QCOMPARE(batch.size(), requests.size());
            for (const auto &result : batch) {
                QVERIFY2(result.ok, qPrintable(result.errorMessage));
                QCOMPARE(int(result.values.size()), periods);
            }
            timer.restart();
            run->getSeriesBatch(requests, cached);
            const double cachedMs = timer.nsecsElapsed() / 1e6;
            QCOMPARE(cached.size(), batch.size());
            for (int i = 0; i < batch.size(); ++i)
                compareSeries(batch[i], cached[i]);

            QJsonObject record{{"file", QFileInfo(path).fileName()},
                               {"faces", faces},
                               {"periods", periods},
                               {"selected_cells", count},
                               {"variables", variables},
                               {"uncached_batch_ms", uncachedMs},
                               {"cached_batch_ms", cachedMs}};
            if (compareScalar) {
                // Current single-series path with an initially empty cache.
                // This measures repeated extraction, not the historical
                // repeated-dialog-rebuild path (which was more expensive).
                Mesh2DRunLayer singleRun(&layer);
                QVector<SeriesData> scalar(requests.size());
                timer.restart();
                for (int i = 0; i < requests.size(); ++i)
                    singleRun.getSeriesAt(requests[i].ref, requests[i].descriptor.attr, scalar[i]);
                record.insert("separate_series_ms", timer.nsecsElapsed() / 1e6);
                for (int i = 0; i < batch.size(); ++i)
                    compareSeries(batch[i], scalar[i]);
            }

            ComparisonPlotDialog dialog;
            RunSource rs;
            rs.layer = std::make_shared<Mesh2DRunLayer>(&layer);
            rs.label = QStringLiteral("Benchmark");
            const int runIndex = dialog.model()->addRunSource(std::move(rs));
            timer.restart();
            QCOMPARE(dialog.addCellSeries(runIndex, cells, attrs), requests.size());
            // GUI-thread time only: saved files are read on a worker.
            record.insert("dialog_add_ms", timer.nsecsElapsed() / 1e6);
            // Event-loop responsiveness while loading: the longest gap between
            // 10 ms timer ticks. Includes the final chart rebuild, which runs
            // on the GUI thread once the worker's results are accepted.
            QElapsedTimer sinceTick;
            sinceTick.start();
            qint64 maxGapMs = 0, maxGapLoadingMs = 0;
            QTimer ticker;
            ticker.setInterval(10);
            bool wasLoading = false;
            QObject::connect(&ticker, &QTimer::timeout, [&]() {
                const qint64 gap = sinceTick.restart();
                const bool loading = dialog.isLoadingResults();
                maxGapMs = std::max(maxGapMs, gap);
                // Only a gap that starts and ends mid-load is the worker's;
                // one spanning completion includes the chart rebuild.
                if (loading && wasLoading)
                    maxGapLoadingMs = std::max(maxGapLoadingMs, gap);
                wasLoading = loading;
            });
            ticker.start();
            // Resolve only once the worker is idle: like the application, the
            // wait itself then makes no HDF5 calls on the GUI thread.
            QTRY_VERIFY_WITH_TIMEOUT(!dialog.isLoadingResults() && allLoaded(dialog), 900000);
            ticker.stop();
            record.insert("dialog_ready_ms", timer.nsecsElapsed() / 1e6);
            record.insert("max_event_gap_ms", double(maxGapMs));
            record.insert("max_event_gap_while_loading_ms", double(maxGapLoadingMs));
            ComparisonPlotDialog cachedDialog;
            RunSource cachedSource;
            cachedSource.layer = run; // reuse the already-verified cache
            cachedSource.label = QStringLiteral("Benchmark cached");
            const int cachedRun = cachedDialog.model()->addRunSource(std::move(cachedSource));
            timer.restart();
            QCOMPARE(cachedDialog.addCellSeries(cachedRun, cells, attrs), requests.size());
            record.insert("cached_dialog_add_ms", timer.nsecsElapsed() / 1e6);
            qInfo().noquote() << "PLOT_BENCHMARK"
                              << QJsonDocument(record).toJson(QJsonDocument::Compact);
        }
    }
}

QTEST_MAIN(TestPlotBatchCounts)
#include "test_plot_batch_counts.moc"
