/**
 * @file      meshgenerationdialog.cpp
 * @brief     Tools → Generate Mesh… dialog.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "core/swmmunits.h"
namespace swmmunits = openswmmvis::core::units;
#include "ui/widgets/meshresolutionwidget.h"

#include "ui/dialogs/meshgenerationdialog.h"
#include "feature/footprints.h"
#include "map/channelmeshadoptioncommand.h"
#include "ui/theme/themehelpers.h"
#include "ui/widgets/meshregiondefaultswidget.h"
#include "ui/widgets/corridorsourceswidget.h"
#include "ui/models/meshrecipemodel.h"

#include "ui/uiscrollhelpers.h"

#include "core/preferencesmanager.h"
#include "core/unitsystem.h"
#include "core/editgeometry.h"
#include "swmmvisprojectwindow.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "map/mapoverlay.h"
#include "map/imapsurface.h"
#include "core/crsreproject.h"
#include "layers/swmmmodellayer.h"
#include "layers/gisrasterlayer.h"
#include "layers/openswmmvislayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/featurelayer.h"
#include "feature/featureroles.h"

#include "mesh/meshgenerator.h"
#include "mesh/meshcdt.h"
#include "mesh/pipelinereporter.h"
#include "ui/widgets/meshrunlogwidget.h"
#include "ui/widgets/meshconstraintsourceswidget.h"
#include "ui/widgets/meshconstraintpreviewwidget.h"
#include "mesh/constraintaudit.h"
#include "mesh/sizingaudit.h"
#include "mesh/meshnodemapper.h"
#include "mesh/meshenginesync.h" // coupleableNodes / couplingAuthorsCdArea
#include "selection/selectionmanager.h"
#include "ui/widgets/nodecouplingselector.h"
#include "mesh/meshpatch.h"
#include "mesh/meshresult.h"
#include "mesh/meshhierarchicalrefinement.h"
#include <openswmm/engine/openswmm_edit.h>
#include <QKeyEvent>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QTimer>
#include "mesh/dtmraster.h"
#include "mesh/inpmeshwriter.h"
#include "mesh/inpmeshreader.h"
#include "mesh/naturalnbinterpolator.h"
#include "mesh/meshreorder.h"
#include "mesh/boundaryconditioning.h"
#include "mesh/meshstagecache.h"
#include "mesh/pslgprep.h"
#include "mesh/sizefield.h"
#include "mesh/terrainbreaklines.h"
#include "mesh/terrainsizefield.h"
#include "mesh/terrainerrorfield.h"
#include "mesh/terrainlocalcopy.h"
#include "mesh/quadblocks.h"
#include "project/meshcorridorrecipe.h"

#include <openswmm/engine/openswmm_infil2d.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_subcatchments.h>
#include <openswmm/engine/openswmm_model.h>

#include <gdal_priv.h>
#include <ogr_feature.h>
#include <ogr_geometry.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <QtConcurrent/QtConcurrent>

#include <QApplication>
#include <QBitArray>
#include <QButtonGroup>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDebug>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QProgressBar>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QDockWidget>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QLoggingCategory>
#include <QMessageBox>
#include <QPainter>
#include <QPolygonF>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSet>
#include <QSpinBox>
#include <QStringList>
#include <QTableView>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <vector>
#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <sys/sysctl.h>
#else
#include <unistd.h>
#endif

// lcMeshPerf ("openswmm.mesh.perf") is defined in mesh/meshstagecache.cpp
// and declared by its header, included above.

// ---------------------------------------------------------------------------
// PSLG geometry utilities — implementations live in mesh/pslgprep.{h,cpp};
// the using-declarations keep every unqualified call site below unchanged.
// ---------------------------------------------------------------------------

using mesh::pslg::trimByStraightness;
using mesh::pslg::distSqToSegment;
using mesh::pslg::snapAndDedupe;

/*! Terrain cache MiB for the dialog's "Automatic" (0) setting: one eighth of
 *  physical memory, between 256 MiB and 8 GiB. Cache size bounds residency
 *  only; it never changes the generated mesh. */
/**
 * @brief Resolve explicit or automatic terrain-cache residency budget.
 * @param[in] requested Positive MiB budget returned unchanged, otherwise automatic mode.
 * @return One eighth of physical memory clamped [256,8192] MiB; failed platform memory discovery
 * yields 256. This affects residency/performance, not mesh geometry.
 */
static int resolvedTerrainCacheMiB(int requested)
{
    if (requested > 0)
        return requested;
    qint64 bytes = 0;
#if defined(Q_OS_WIN)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status))
        bytes = qint64(status.ullTotalPhys);
#elif defined(Q_OS_MACOS)
    int64_t mem = 0;
    size_t len = sizeof(mem);
    if (sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) == 0)
        bytes = mem;
#else
    const long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGE_SIZE);
    if (pages > 0 && page > 0)
        bytes = qint64(pages) * page;
#endif
    return int(std::clamp<qint64>(bytes / 8 / (1024 * 1024), 256, 8192));
}

// ---------------------------------------------------------------------------
// Checked coordinate transform
// ---------------------------------------------------------------------------

/*! \brief Reproject \p n points in place, marking any PROJ could not convert
 *         as NaN, and return how many failed.
 *
 * The return value of OGRCoordinateTransformation::Transform() is not on its
 * own a reliable failure signal — GDAL's own documentation (ogr_spatialref.h,
 * the 4D overload) warns that "prior to GDAL 3.11, TRUE could be returned if a
 * transformation could be found but not all points may have necessarily
 * succeed to transform". The per-point \c pabSuccess array is authoritative,
 * so this always passes one and ignores the scalar result.
 *
 * OGR leaves HUGE_VAL in a slot it could not transform. Canonicalizing to NaN
 * matters for two reasons:
 *
 *  - NaN is already the pipeline's "no value" sentinel (DTMRaster,
 *    NaturalNeighbourInterpolator both use it), so downstream
 *    finiteness checks catch it uniformly.
 *  - HUGE_VAL passes as an ordinary large coordinate. It survives a bbox
 *    comparison, gets averaged into a centroid, and reaches the generator intact.
 *
 * Failures are real: PROJ rejects points outside a projection's domain of
 * validity (a UTM zone transform far from its meridian), points needing a
 * datum grid that is not installed, and inverse projections that do not
 * converge — all of which occur on the edges of regional datasets.
 */
/**
 * @brief Transform coordinate arrays in place and canonicalize failed/nonfinite outputs to NaN.
 * @param[in,out] ct Nullable borrowed OGR transform, not owned; null means unchanged coordinates.
 * @param[in] n Point count, nonpositive is a no-op; must fit the internal int-sized
 * success-vector/index conversions.
 * @param[in,out] x Required readable/writable array of at least n doubles when ct is nonnull and n
 * positive.
 * @param[in,out] y Required matching coordinate array. Coordinates start in source CRS and finish
 * in target CRS on success.
 * @return Number of per-point failures; zero for null transform/nonpositive count, without checking
 * unchanged coordinates for finiteness. Ignores scalar Transform success in favor of per-point
 * flags.
 */
static qsizetype transformChecked(OGRCoordinateTransformation *ct, qsizetype n, double *x,
                                  double *y)
{
    if (!ct || n <= 0)
        return 0;

    QVector<int> ok(static_cast<int>(n), 0);
    ct->Transform(static_cast<size_t>(n), x, y, nullptr, ok.data());

    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    qsizetype nBad = 0;
    for (qsizetype i = 0; i < n; ++i) {
        if (ok[static_cast<int>(i)] && std::isfinite(x[i]) && std::isfinite(y[i]))
            continue;
        x[i] = kNaN;
        y[i] = kNaN;
        ++nBad;
    }
    return nBad;
}

/*! \brief Single-point form of transformChecked(). Returns false (and leaves
 *         \p x / \p y NaN) when the point could not be reprojected. A null
 *         \p ct means "same CRS" and succeeds unchanged. */
/**
 * @brief Apply the checked coordinate transform to one point.
 * @param[in,out] ct Nullable borrowed transform, not destroyed here.
 * @param[in,out] x Source X replaced by target X or NaN on failure.
 * @param[in,out] y Source Y replaced by target Y or NaN on failure.
 * @return True when checked failure count is zero; null transform succeeds unchanged even for an
 * already nonfinite input.
 */
static bool transformCheckedPt(OGRCoordinateTransformation *ct, double &x, double &y)
{
    return transformChecked(ct, 1, &x, &y) == 0;
}

// ---------------------------------------------------------------------------
// Quad region helpers (QUAD_MESHING_REDESIGN_PLAN_2026-09-06 §3.1)
// ---------------------------------------------------------------------------

// Resolve the shared physical settings into the worker's map and elevation units.
/**
 * @brief Translate optional SI-canonical resolution into worker map/elevation fields.
 * @param[in,out] in Owned worker inputs, requiring validated settings and finite positive
 * horizontal/vertical meter-per-unit scales when resolution exists; absent resolution is a no-op.
 * Writes sizes/tolerances/area limits/refinement/terrain/reference/caps; zero optional maximum
 * means unbounded. Does not open files or validate scales itself.
 */
/**
 * @brief The length unit the engine reads a generated mesh's elevations in.
 * @param[in] meshLinearUnitName The mesh CRS's linear unit name (empty when unknown).
 * @param[in] projectSI Whether the project's flow units are SI.
 * @return 1 (meters) when the mesh is written under `;; UNITS: SI (m)` (a meter CRS: the engine
 * then scales nothing), else the project's length unit in meters (feet for US flow units: the
 * engine scales a project-unit mesh, elevations included, by FLOW_UNITS).
 */
static double engineVerticalUnitToSI(const QString &meshLinearUnitName, bool projectSI)
{
    return mesh::unitsHeaderIsSI(meshLinearUnitName) || projectSI ? 1.0 : swmmunits::kFtToM;
}

static void applyResolution(MeshGenerationDialog::PipelineInputs &in)
{
    if (!in.resolution)
        return;
    const auto &r = *in.resolution;
    in.minCellSize = r.minimumM / in.meshLinearUnitToSI;
    in.cellSize =
        (r.refineFeatures ? r.featureM.value_or(r.minimumM) : r.minimumM) / in.meshLinearUnitToSI;
    in.maximumCellSize = r.maximumM.value_or(0) / in.meshLinearUnitToSI;
    in.sizeRatio = r.transition;
    in.refineAtFeatures = r.refineFeatures;
    in.terrainAdaptive = r.terrain == mesh::ResolutionSettings::Terrain::Adaptive;
    in.terrainAutoTolerance = !r.toleranceM && r.terrain != mesh::ResolutionSettings::Terrain::Off;
    in.terrainTolerance = r.terrain == mesh::ResolutionSettings::Terrain::Off
                              ? 0
                              : r.toleranceM.value_or(0) / in.verticalUnitToSI;
    // Hierarchical: the base mesh is built at the target size with no terrain
    // sizing of its own; the tolerance drives the red-green levels afterwards
    // (an absent tolerance is resolved automatically once the terrain is indexed).
    const bool hierarchical = r.terrain == mesh::ResolutionSettings::Terrain::Hierarchical;
    in.hierarchyLevels = hierarchical ? r.hierarchyLevels : 0;
    in.hierarchyTolerance = hierarchical ? in.terrainTolerance : 0;
    if (hierarchical) {
        in.terrainTolerance = 0;
        in.terrainAutoTolerance = false;
    }
    in.terrainBreaklines = r.alignTerrain;
    in.breaklineTolerance = r.breaklineToleranceM.value_or(0) / in.verticalUnitToSI;
    in.terrainReference = int(r.reference);
    // The averaged reference follows the minimum target; a hierarchy refines below it,
    // so by default its reference is averaged at the finest cell size instead.
    in.terrainAveragingSize =
        r.averagingM.value_or(hierarchical ? r.minimumM / double(1 << r.hierarchyLevels)
                                           : r.minimumM) /
        in.meshLinearUnitToSI;
    in.genOpts.maxArea = 0.4330127018922193 * in.maximumCellSize * in.maximumCellSize;
    in.genOpts.minCellSize = in.minCellSize;
    in.genOpts.coarsenPasses = r.coarsenPasses;
    in.genOpts.coarseningOrder=r.coarseningOrder;
    in.genOpts.coarseningReferenceSize=r.terrainTolerancePolicy.referenceSize/in.meshLinearUnitToSI;
    in.genOpts.normalVerticalToXY=in.verticalUnitToSI/in.meshLinearUnitToSI;
    in.terrainTolerancePolicy=r.terrainTolerancePolicy;
    in.terrainTolerancePolicy.referenceSize/=in.meshLinearUnitToSI;
    in.terrainTolerancePolicy.minimumTolerance/=in.verticalUnitToSI;
    in.terrainTolerancePolicy.maximumTolerance/=in.verticalUnitToSI;

    in.genOpts.verifiedSizing = r.sizing != mesh::ResolutionSettings::Sizing::Legacy;
    in.genOpts.unifiedCellPlanning=r.cellPlanning==mesh::ResolutionSettings::CellPlanning::Unified;
    in.genOpts.minimumRequiredEdge=r.minimumEdgeM.value_or(0)/in.meshLinearUnitToSI;
    if(in.genOpts.unifiedCellPlanning)in.genOpts.preserveConstraintCoordinates=true;
    in.genOpts.maximumAdjacentRatio = in.genOpts.verifiedSizing ? r.transition : 0;
    in.genOpts.terrainMinLineLength =
        r.minimumBreaklineLengthM.value_or(4 * r.minimumM) / in.meshLinearUnitToSI;
    in.maxTerrainBreaklines =
        r.maxBreaklines > 0 ? r.maxBreaklines : std::max(1, in.genOpts.maxCells / 200);
}

// Cells a mesh gets per equilateral triangle of its target size, fit on three example models at
// two scales with a 28 degree minimum angle (workplan section 12.3): refinement stops below the
// size bound, so a mesh has more cells than the size field's area alone gives.
static constexpr double kLegacyCellsPerTarget = 1.25;
static constexpr double kVerifiedCellsPerTarget = 1.7;
// Above this minimum angle, shape refinement can cascade and multiply the cell count.
static constexpr double kEstimateMinAngleDeg = 28;

/**
 * @brief The size preview over the mesh area: the cell count the size field asks for, and squares
 * that show it.
 *
 * Samples @p sizeAt at @p pitch (raised so there are at most 16 million samples) inside @p rings
 * by the even-odd rule (the mesh areas and their holes), and adds up each sample's area over the
 * equilateral triangle of its size. The smallest size in each block of a 256 x 256 grid over
 * @p box is then merged upward into squares no wider than four of their smallest cells, at most
 * @p maxSquares of them, the finest split first.
 * @param[out] squares Squares in mesh coordinates; blocks outside the rings are left out.
 * @param[out] sizes The smallest size inside each square.
 * @param[out] cells The sum, before any calibration.
 * @return False when @p canceled said so.
 */
static bool previewSizes(const QVector<QPolygonF> &rings, const QRectF &box, double pitch,
                         const std::function<double(double, double)> &sizeAt, int maxSquares,
                         const std::function<bool()> &canceled, QVector<QRectF> *squares,
                         QVector<float> *sizes, double *cells)
{
    constexpr double kEquilateral = 0.4330127018922193;
    constexpr int kBlocks = 256; // a power of two
    const double side = std::max(box.width(), box.height());
    pitch = std::max(pitch, side / 4096.0);
    const double block = side / kBlocks;
    std::vector<float> least(size_t(kBlocks) * kBlocks, std::numeric_limits<float>::infinity());
    const int cols = int(std::ceil(box.width() / pitch));
    const int rows = int(std::ceil(box.height() / pitch));
    double count = 0;
    std::vector<double> xs;
    for (int r = 0; r < rows; ++r) {
        if ((r & 63) == 0 && canceled())
            return false;
        const double y = box.top() + (r + 0.5) * pitch;
        xs.clear();
        for (const QPolygonF &ring : rings)
            for (int i = 0, n = int(ring.size()); i < n; ++i) {
                const QPointF &a = ring[i], &b = ring[(i + 1) % n];
                if ((a.y() <= y) != (b.y() <= y))
                    xs.push_back(a.x() + (y - a.y()) * (b.x() - a.x()) / (b.y() - a.y()));
            }
        std::sort(xs.begin(), xs.end());
        const size_t rowBlock = size_t(std::min(int((y - box.top()) / block), kBlocks - 1)) * kBlocks;
        for (size_t k = 0; k + 1 < xs.size(); k += 2) {
            const int c0 = std::max(0, int(std::ceil((xs[k] - box.left()) / pitch - 0.5)));
            const int c1 = std::min(cols - 1, int(std::floor((xs[k + 1] - box.left()) / pitch - 0.5)));
            for (int c = c0; c <= c1; ++c) {
                const double x = box.left() + (c + 0.5) * pitch;
                const double h = sizeAt(x, y);
                if (!(h > 0) || !std::isfinite(h))
                    continue;
                count += pitch * pitch / (kEquilateral * h * h);
                float &m = least[rowBlock + std::min(int((x - box.left()) / block), kBlocks - 1)];
                m = std::min(m, float(h));
            }
        }
    }
    *cells = count;

    // A pyramid of smallest sizes: level L has kBlocks >> L blocks a side.
    std::vector<std::vector<float>> levels;
    levels.push_back(std::move(least));
    for (int n = kBlocks / 2; n >= 1; n /= 2) {
        const std::vector<float> &fine = levels.back();
        std::vector<float> coarse(size_t(n) * n);
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) {
                const size_t f = size_t(2 * j) * 2 * n + 2 * i;
                coarse[size_t(j) * n + i] =
                    std::min({fine[f], fine[f + 1], fine[f + 2 * n], fine[f + 2 * n + 1]});
            }
        levels.push_back(std::move(coarse));
    }
    struct Square {
        int level, i, j;
        float h;
    };
    const auto at = [&](int level, int i, int j) {
        return Square{level, i, j, levels[level][size_t(j) * (kBlocks >> level) + i]};
    };
    std::vector<Square> open{at(int(levels.size()) - 1, 0, 0)}, kept, split;
    while (!open.empty()) {
        split.clear();
        for (const Square &q : open)
            if (!std::isfinite(q.h))
                continue; // outside the mesh area
            else if (q.level > 0 && block * (1 << q.level) > 4 * q.h)
                split.push_back(q);
            else
                kept.push_back(q);
        std::sort(split.begin(), split.end(), [](const Square &a, const Square &b) { return a.h < b.h; });
        open.clear();
        size_t total = kept.size() + split.size();
        for (const Square &q : split) {
            if (total + 3 > size_t(maxSquares)) {
                kept.push_back(q);
                continue;
            }
            total += 3;
            for (int d = 0; d < 4; ++d)
                open.push_back(at(q.level - 1, 2 * q.i + (d & 1), 2 * q.j + (d >> 1)));
        }
    }
    squares->clear();
    sizes->clear();
    squares->reserve(qsizetype(kept.size()));
    sizes->reserve(qsizetype(kept.size()));
    for (const Square &q : kept) {
        const double w = block * (1 << q.level);
        squares->append(QRectF(box.left() + q.i * w, box.top() + q.j * w, w, w));
        sizes->append(q.h);
    }
    return true;
}

/**
 * @brief Execute staged geometry/terrain preparation and pending mesh construction on a worker.
 * @param[in,out] promise Required framework result/progress/cancel channel; appends an ok=false
 * diagnostic on early failure or a moved ok=true result on success. It does not finish the promise
 * itself.
 * @param[in] in Owned copied input snapshot, validated for shared resolution/scales when present;
 * parallel coordinate/elevation/marker arrays must be consistent.
 * Reads fresh source handles, conditions/caches boundaries with bbox fallback where configured
 * reads fail, skips invalid holes, filters constraints, samples/refines terrain and optional quads,
 * reorders/fills elevations and maps coupling. Preserves infiltration row inheritance and reports
 * unresolved accuracy/resource exceptions rather than claiming certification. Cache writes can
 * survive failure/cancel; returns in-memory topology and intended destination only, leaving final
 * .inp/.2dm publication to project Save. Throws to the outer exception-converting wrapper.
 */
static void runMeshPipelineImpl(QPromise<MeshGenerationDialog::PipelineResult> &promise,
                                MeshGenerationDialog::PipelineInputs in)
{
    using PResult = MeshGenerationDialog::PipelineResult;
    mesh::PipelineReporter reporter(in.events);

    // Adds a failure result and marks the promise done.
    // Callers `return` immediately after calling this.
    // Node vertices pinned to their rim (invert + max depth) where a DTM can
    // still lower them: the rim applies only where the terrain is higher.
    QSet<int> rimPinnedMarkers;
    /**
     * @brief Append a failed worker result. Argument `msg`: diagnostic copied into errorMsg.
     * Returns: no value; does not finish the promise, so caller must return immediately. Cache
     * writes already made are not rolled back.
     */
    auto fail = [&](const QString &msg) {
        PResult r;
        r.ok = false;
        r.errorMsg = msg;
        r.status =
            promise.isCanceled() ? meshkit::RunStatus::Cancelled : meshkit::RunStatus::Failed;
        reporter.complete(r.status, msg);
        promise.addResult(r);
    };

    if (in.resolution) {
        const QString error = in.resolution->validate();
        if (!error.isEmpty()) {
            fail(error);
            return;
        }
        if (!(in.meshLinearUnitToSI > 0) || !std::isfinite(in.meshLinearUnitToSI) ||
            !(in.verticalUnitToSI > 0) || !std::isfinite(in.verticalUnitToSI)) {
            fail(QObject::tr(
                "Mesh horizontal and vertical units must have a finite positive scale."));
            return;
        }
        applyResolution(in);
    }
    if (in.maximumCellSize < 0)
        in.maximumCellSize = in.cellSize * std::max(1.0, in.coarsenFactor);
    if (in.breaklineTolerance < 0)
        in.breaklineTolerance = in.terrainTolerance;
    if (in.hierarchyLevels > 0) {
        if (!in.quadRegions.isEmpty() || !in.patches.isEmpty()) {
            fail(QObject::tr("Hierarchical refinement needs an all-triangle base mesh. Remove "
                             "the %1 quad region(s) and %2 patch(es), or choose another terrain "
                             "refinement method.")
                     .arg(in.quadRegions.size())
                     .arg(in.patches.size()));
            return;
        }
        if (in.quadMode != 0)
            reporter.diagnostic(meshkit::Severity::Info,
                                QObject::tr("Hierarchical refinement: automatic quads are off "
                                            "for this run; the base mesh is all triangles."),
                                "geometry");
        in.quadMode = 0;
    }
    in.genOpts.allowQuads = in.quadMode != 0;
    if (!in.genOpts.allowQuads) {
        in.genOpts.quadsBetweenBreaklines = false;
        in.conduitStripWidth = 0;
        for (auto &segment : in.constraintSegs)
            segment.stripWidth = 0;
        reporter.diagnostic(
            meshkit::Severity::Info,
            QObject::tr("Triangles only: all generated quad strips and regions are disabled; "
                        "region outlines, tags and local sizes remain constraints."),
            "cell_mode");
    }
    const double requestedTrimTurn = in.trimTurnDeg;
    const double requestedTrimDeviation = in.trimDeviation;
    if (in.geometryMode < 0 || in.geometryMode > 2) {
        fail(QObject::tr("Invalid geometry policy."));
        return;
    }
    if (in.constraintPreviewOnly && in.geometryMode == 0) {
        fail(QObject::tr("Choose a preserve or bounded geometry policy before previewing constraints."));
        return;
    }
    if (in.geometryMode != 0) {
        for (const auto *source : {&in.boundaryPolicy, &in.conduitPolicy})
            if (const auto error = source->validate(); !error.isEmpty()) {
                fail(error);
                return;
            }
        in.genOpts.preserveConstraintCoordinates = true;
        in.conditionBoundary = false;
        in.trimTurnDeg = 0;
        in.trimDeviation = 0;
    }
    QHash<int, MeshGenerationDialog::PipelineInputs::AuxLine> linePolicies;
    QJsonObject geometryMetrics;
    QVector<mesh::SimplificationFeature> acceptedConstraints;
    mesh::ConstraintPreview constraintPreview;
    int terrainDecimation = 1;
    double actualTerrainPixelSize = 0;
    promise.setProgressRange(0, 100);

    /**
     * @brief Publish worker progress and stage text. Argument `pct`: requested percent in the
     * configured [0,100] range; Qt owns range handling. Argument `msg`: copied human-readable
     * stage. Returns: no value; no widget access.
     */
    int overallProgress = 0;
    auto progress = [&](int pct, const QString &msg) {
        overallProgress = std::max(overallProgress, pct);
        promise.setProgressValueAndText(overallProgress, msg);
        const QString stage = pct < 20   ? QObject::tr("Constraints")
                              : pct < 40 ? QObject::tr("Terrain preparation")
                              : pct < 65 ? QObject::tr("Mesh generation")
                              : pct < 70 ? QObject::tr("Open quad blocks")
                              : pct < 82 ? QObject::tr("Elevations")
                              : pct < 85 ? QObject::tr("Coupling")
                                         : QObject::tr("Validation");
        reporter.progress(pct, msg, stage);
    };

    progress(0, QObject::tr("Reading selected corridor features…"));
    auto corridors = mesh::readCorridorSources(in.corridorSources, in.meshCRSWkt,
                                               [&promise] { return promise.isCanceled(); });
    if (!corridors.ok()) {
        fail(corridors.error);
        return;
    }
    QVector<QPolygonF> featureCorridorRings;
    for (const auto &patch : std::as_const(corridors.patches)) {
        QString error;
        const auto boundary = mesh::orderedPatchBoundary(patch, &error);
        if (!error.isEmpty()) {
            fail(error);
            return;
        }
        featureCorridorRings.append(boundary);
        in.patches.append(patch);
    }
    // A corridor's own Manning's n reaches its cells as a region row would, keeping that
    // region's initial depth.
    for (int i = 0; i < corridors.patches.size(); ++i) {
        const double n = corridors.patchManningsN.value(i);
        if (!(n > 0))
            continue;
        const QString &tag = corridors.patches[i].tag;
        auto rh = in.regionHydraulics.value(tag, {in.manningsN, in.initDepth});
        rh.manningsN = n;
        in.regionHydraulics.insert(tag, rh);
    }

    // 2026-07-19c — sub-stage timing. The 36 %→38 % band (reprojection,
    // Poisson filter, boundary filter) reported no intermediate progress,
    // so a slow stage there was indistinguishable from a hang. stageMark()
    // logs the wall time of the stage that just ended plus the running
    // total; every heavy loop in that band now calls it.
    QElapsedTimer stageClock, totalClock;
    stageClock.start();
    totalClock.start();
    /**
     * @brief Log elapsed substage/running milliseconds. Argument `what`: required stable C-string
     * stage label, read immediately. Returns: no value; restarts the substage timer only.
     */
    auto stageMark = [&](const char *what) {
        const qint64 elapsed = stageClock.restart();
        reporter.stageCompleted(QString::fromUtf8(what), elapsed);
        qCDebug(lcMeshPerf).nospace() << "[Mesh][t] " << what << ": " << elapsed << " ms (total "
                                      << totalClock.elapsed() << " ms)";
    };

    // ── Stage-A cache: prepared boundary (domains + hole rings/seeds) ──
    // A hit skips the feature read, UnaryUnion dissolve, exterior-ring prep,
    // AND the 65k-ring hole preparation below.  Keyed on the boundary source
    // identity (path+mtime+size / subcatchment-vertex hash), both CRS WKTs,
    // and the two ring-prep parameters — anything else changing still hits.
    mesh::MeshStageCache cache(in.inpPath);
    mesh::MeshStageCache::BoundaryPrep bprep;
    bool bprepReady = false;
    QByteArray boundaryCacheKey;
    if (in.geometryMode == 0 &&
        in.boundaryKind != MeshGenerationDialog::PipelineInputs::BoundaryKind::AutoBBox &&
        cache.isUsable()) {
        mesh::MeshStageCache::FileIdentity srcId;
        QByteArray subHash;
        if (in.boundaryKind == MeshGenerationDialog::PipelineInputs::BoundaryKind::VectorFile) {
            const QFileInfo bfi(in.boundaryPath);
            srcId.absPath = bfi.absoluteFilePath();
            srcId.mtimeMs = bfi.lastModified().toMSecsSinceEpoch();
            srcId.sizeBytes = bfi.size();
        } else {
            QByteArray blob;
            {
                QDataStream s(&blob, QIODevice::WriteOnly);
                s.setVersion(QDataStream::Qt_6_0);
                s << in.subcatchPolys;
            }
            subHash = QCryptographicHash::hash(blob, QCryptographicHash::Sha256);
        }
        // The buildings cut out of the boundary are part of the prepared rings.
        for (const auto &spec : std::as_const(in.buildingLayers)) {
            const QFileInfo file(spec.path);
            QDataStream s(&subHash, QIODevice::WriteOnly | QIODevice::Append);
            s.setVersion(QDataStream::Qt_6_0);
            s << file.absoluteFilePath() << file.lastModified().toMSecsSinceEpoch() << file.size()
              << spec.layerName << spec.crsWkt;
        }
        // The trimming parameters participate in the key: the cached
        // payload is the PREPARED rings, so an entry built with different
        // trimming would silently mesh the wrong geometry.
        boundaryCacheKey = mesh::MeshStageCache::boundaryKey(
            srcId, subHash, in.boundaryLayerName, in.boundaryCRSWkt, in.meshCRSWkt, in.trimTurnDeg,
            in.trimDeviation, in.minCellSize, in.conditionBoundary);

        QElapsedTimer cacheClock;
        cacheClock.start();
        if (cache.loadBoundary(boundaryCacheKey, &bprep)) {
            bprepReady = true;
            in.domains = bprep.domains;
            in.holeRings = bprep.holeRings;
            reporter.line(meshkit::Severity::Info)
                << "[Mesh][cache] boundary prep HIT" << boundaryCacheKey.left(12).constData() << "-"
                << bprep.holeRings.size() << "holes," << bprep.domains.size() << "domains in"
                << cacheClock.elapsed() << "ms";
            progress(
                11,
                QObject::tr("Boundary loaded from cache (%1 holes)").arg(bprep.holeRings.size()));
        } else {
            reporter.line(meshkit::Severity::Info)
                << "[Mesh][cache] boundary prep miss" << boundaryCacheKey.left(12).constData();
        }
    }

    // ── Boundary ingestion (worker-side) ─────────────────────────────
    // collectInputs records only the boundary source identity; the feature
    // read, UnaryUnion dissolve, and exterior-ring prep run here so the GUI
    // thread never blocks on them.  Vector sources are re-opened by path —
    // GDAL dataset handles and OGR SRS/CT objects must not cross threads.
    if (!bprepReady) {
        progress(2, QObject::tr("Reading boundary geometry…"));
        if (promise.isCanceled()) {
            fail(QObject::tr("Canceled."));
            return;
        }
        {
            using BoundaryKind = MeshGenerationDialog::PipelineInputs::BoundaryKind;

            OGRCoordinateTransformation *boundaryCT = nullptr; // boundary → mesh CRS
            if (!in.boundaryCRSWkt.isEmpty() && !in.meshCRSWkt.isEmpty()) {
                OGRSpatialReference bSRS, mSRS;
                if (bSRS.importFromWkt(in.boundaryCRSWkt.toUtf8().constData()) == OGRERR_NONE &&
                    mSRS.importFromWkt(in.meshCRSWkt.toUtf8().constData()) == OGRERR_NONE) {
                    bSRS.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
                    mSRS.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
                    if (!mSRS.IsSame(&bSRS))
                        boundaryCT = OGRCreateCoordinateTransformation(&bSRS, &mSRS);
                }
            }

            // Boundary vertices PROJ could not reproject. These define the meshing
            // domain, so a dropped or fabricated one silently deforms it — count
            // them and refuse the run below rather than meshing a wrong outline.
            qsizetype nBoundaryXformFailed = 0;

            /**
             * @brief Copy/reproject one boundary ring. Argument `r`: required borrowed OGR ring.
             * Returns: owned mesh-XY vertices, skipping nonfinite transformed points and
             * accumulating failure count so the enclosing boundary stage can fail. Does not
             * retain/destroy the ring.
             */
            auto ringToMesh = [&](const OGRLinearRing *r) {
                const int n = r->getNumPoints();
                QVector<QPointF> pts;
                pts.reserve(n);
                if (boundaryCT && n > 0) {
                    QVector<double> xs(n), ys(n);
                    for (int i = 0; i < n; ++i) {
                        xs[i] = r->getX(i);
                        ys[i] = r->getY(i);
                    }
                    nBoundaryXformFailed += transformChecked(boundaryCT, n, xs.data(), ys.data());
                    for (int i = 0; i < n; ++i) {
                        // Skip the failures so the ring stays well-formed for the
                        // simplify/densify passes; the count above is what decides
                        // whether the run proceeds.
                        if (std::isfinite(xs[i]) && std::isfinite(ys[i]))
                            pts.append(QPointF(xs[i], ys[i]));
                    }
                } else {
                    for (int i = 0; i < n; ++i)
                        pts.append(QPointF(r->getX(i), r->getY(i)));
                }
                return pts;
            };

            /**
             * @brief Append validated/simplified outer domain and raw hole rings. Argument `poly`:
             * nullable borrowed OGR polygon; absent/short exterior is ignored. Returns: no value;
             * invalid simplified exterior falls back to raw geometry, ring transforms contribute
             * failures.
             */
            auto pushOgrPolygon = [&](const OGRPolygon *poly) {
                if (!poly)
                    return;
                const OGRLinearRing *ext = poly->getExteriorRing();
                if (!ext || ext->getNumPoints() < 3)
                    return;
                // Simplify the exterior ring with RDP, then optionally densify:
                // split edges longer than "Max boundary edge length" (pure vertex
                // insertion — geometry unchanged).
                //
                // Validate the simplified ring the same way prepareHoleRing does
                // for interior rings: RDP on a serpentine/concave boundary can
                // make the exterior self-intersect, and a self-intersecting
                // OUTER ring becomes crossing constrained segments in the PSLG
                // (constraint recovery failure, or a flooded exterior carve).
                // Fall back to the unsimplified ring — GEOS/OGR output is valid by
                // construction; only RDP can break it.
                const QVector<QPointF> rawExt = ringToMesh(ext);
                // A conditioned boundary is already simplified with its holes in
                // view; trimming the exterior alone could cut through a building
                // merged into it as a notch.
                QVector<QPointF> simpExt =
                    in.conditionBoundary && in.minCellSize > 0.0
                        ? rawExt
                        : trimByStraightness(rawExt, in.trimTurnDeg, in.trimDeviation, {}, true);
                {
                    EditGeometry::RingPolygon check;
                    check.exterior = simpExt;
                    if (EditGeometry::validateRingPolygon(check) != EditGeometry::RingValidity::Ok)
                        simpExt = rawExt;
                }
                in.domains.append(QPolygonF(simpExt));
                for (int h = 0; h < poly->getNumInteriorRings(); ++h) {
                    const OGRLinearRing *hole = poly->getInteriorRing(h);
                    if (!hole || hole->getNumPoints() < 3)
                        continue;
                    // Raw — mesh::pslg::prepareHoleRings handles these below.
                    in.holeRings.append(ringToMesh(hole));
                }
            };

            /**
             * @brief Visit polygon or multipolygon boundary components. Argument `geom`: nullable
             * borrowed OGR geometry; other types ignored. Returns: no value; copies rings through
             * pushOgrPolygon without taking ownership.
             */
            auto walkOgrGeom = [&](const OGRGeometry *geom) {
                if (!geom)
                    return;
                const auto gt = wkbFlatten(geom->getGeometryType());
                if (gt == wkbPolygon)
                    pushOgrPolygon(geom->toPolygon());
                else if (gt == wkbMultiPolygon) {
                    const auto *mp = geom->toMultiPolygon();
                    for (int i = 0; i < mp->getNumGeometries(); ++i)
                        pushOgrPolygon(mp->getGeometryRef(i)->toPolygon());
                }
            };

            // Footprint conditioning (MESH_REGIONAL_TRIQUAD_PLAN D-R3): close,
            // open and simplify the dissolved region at the minimum cell size so
            // building detail that adds no shape cannot force tiny cells.
            /**
             * @brief Optionally replace an owned dissolved footprint with minimum-size
             * conditioning. Argument `region`: nonnull owned OGR geometry pointer by reference,
             * destroyed/replaced only on successful conditioning; caller still owns the
             * replacement. Returns: no value; failure logs and retains original.
             */
            auto conditionRegion = [&](OGRGeometry *&region) {
                if (!in.conditionBoundary || !(in.minCellSize > 0.0))
                    return;
                mesh::BoundaryConditionReport rep;
                OGRGeometry *conditioned =
                    mesh::conditionMeshRegion(region, in.minCellSize, 0.25 * in.minCellSize, &rep);
                if (!conditioned) {
                    reporter.line(meshkit::Severity::Warning)
                        << "[Mesh][boundary] conditioning failed; meshing the boundary as drawn";
                    return;
                }
                OGRGeometryFactory::destroyGeometry(region);
                region = conditioned;
                reporter.line(meshkit::Severity::Info).noquote()
                    << QStringLiteral(
                           "[Mesh][boundary] conditioned at %1: polygons %2 -> %3, holes %4 -> %5, vertices %6 -> %7, area %8 -> %9, pinches filled %10 (%11 ms)")
                           .arg(in.minCellSize)
                           .arg(rep.polygonsIn)
                           .arg(rep.polygonsOut)
                           .arg(rep.holesIn)
                           .arg(rep.holesOut)
                           .arg(rep.verticesIn)
                           .arg(rep.verticesOut)
                           .arg(rep.areaIn, 0, 'f', 1)
                           .arg(rep.areaOut, 0, 'f', 1)
                           .arg(rep.pinchesFilled)
                           .arg(rep.milliseconds);
                stageMark("boundary: conditioning");
            };

            // Buildings, dissolved in mesh coordinates. One that cannot be read stops the run:
            // meshing on would put cells inside it.
            OGRGeometry *buildings = nullptr;
            const auto destroyBuildings =
                qScopeGuard([&] { OGRGeometryFactory::destroyGeometry(buildings); });
            if (!in.buildingLayers.isEmpty()) {
                OGRMultiPolygon footprints;
                for (const auto &spec : std::as_const(in.buildingLayers)) {
                    QVector<openswmmvis::feature::Footprint> read;
                    QString problem;
                    if (!openswmmvis::feature::readFootprints(
                            {spec.path, spec.layerName, spec.crsWkt, {}}, in.meshCRSWkt, &read,
                            &problem)) {
                        if (boundaryCT)
                            OGRCoordinateTransformation::DestroyCT(boundaryCT);
                        fail(problem);
                        return;
                    }
                    for (const auto &building : std::as_const(read)) {
                        OGRPolygon polygon;
                        const auto addRing = [&polygon](const QPolygonF &points) {
                            OGRLinearRing ring;
                            for (const QPointF &p : points)
                                ring.addPoint(p.x(), p.y());
                            polygon.addRing(&ring);
                        };
                        addRing(building.outline);
                        for (const QPolygonF &court : building.courts)
                            addRing(court);
                        footprints.addGeometry(&polygon);
                    }
                }
                buildings = footprints.UnaryUnion();
                stageMark("boundary: buildings");
            }
            bool buildingsFailed = false;
            /** @brief Cut the buildings out of an owned region, replacing it. */
            const auto cutBuildings = [&](OGRGeometry *&region) {
                if (!buildings || buildings->IsEmpty())
                    return;
                OGRGeometry *cut = region->Difference(buildings);
                if (!cut) {
                    buildingsFailed = true;
                    return;
                }
                OGRGeometryFactory::destroyGeometry(region);
                region = cut;
            };

            bool cancelled = false;
            if (in.boundaryKind == BoundaryKind::Subcatchments) {
                // Subcatchment rings arrived as POD copies (mesh CRS).  Dissolve
                // with UnaryUnion so internal boundaries between adjacent
                // subcatchments disappear from the PSLG boundary.
                OGRMultiPolygon mp;
                for (const auto &verts : std::as_const(in.subcatchPolys)) {
                    OGRPolygon poly;
                    OGRLinearRing ring;
                    for (const QPointF &p : verts)
                        ring.addPoint(p.x(), p.y());
                    if (verts.first() != verts.last())
                        ring.addPoint(verts.first().x(), verts.first().y());
                    poly.addRing(&ring);
                    mp.addGeometry(&poly);
                }
                OGRGeometry *unioned = mp.UnaryUnion();
                stageMark("boundary: UnaryUnion (subcatchments)");
                if (unioned) {
                    cutBuildings(unioned);
                    conditionRegion(unioned);
                }
                if (unioned) {
                    walkOgrGeom(unioned);
                    OGRGeometryFactory::destroyGeometry(unioned);
                }
                if (in.domains.isEmpty())
                    for (const auto &v : std::as_const(in.subcatchPolys))
                        in.domains.append(QPolygonF(v));
            } else if (in.boundaryKind == BoundaryKind::VectorFile) {
                GDALDataset *ds = GDALDataset::Open(in.boundaryPath.toUtf8().constData(),
                                                    GDAL_OF_VECTOR | GDAL_OF_READONLY);
                if (!ds) {
                    if (in.geometryMode != 0) {
                        if (boundaryCT) OGRCoordinateTransformation::DestroyCT(boundaryCT);
                        fail(QObject::tr("The selected boundary source cannot be opened: %1.").arg(in.boundaryPath));
                        return;
                    }
                    reporter.line(meshkit::Severity::Warning)
                        << "[Mesh] boundary source open failed:" << in.boundaryPath
                        << "— falling back to the model-extent box.";
                } else {
                    OGRLayer *ol =
                        in.boundaryLayerName.isEmpty()
                            ? ds->GetLayer(0)
                            : ds->GetLayerByName(in.boundaryLayerName.toUtf8().constData());
                    if (!ol) {
                        if (in.geometryMode != 0) {
                            GDALClose(ds);
                            if (boundaryCT) OGRCoordinateTransformation::DestroyCT(boundaryCT);
                            fail(QObject::tr("The selected boundary layer does not exist: %1.").arg(in.boundaryLayerName));
                            return;
                        }
                        reporter.line(meshkit::Severity::Warning)
                            << "[Mesh] boundary layer not found:" << in.boundaryLayerName;
                    } else {
                        // Collect every polygon into one multipolygon, dissolve
                        // with UnaryUnion so the boundary is a clean outer shell.
                        // (addGeometry clones, so per-feature destroy is safe.)
                        OGRMultiPolygon mp;
                        ol->ResetReading();
                        OGRFeature *f = nullptr;
                        qint64 nRead = 0;
                        while ((f = ol->GetNextFeature()) != nullptr) {
                            const OGRGeometry *geom = f->GetGeometryRef();
                            if (geom) {
                                const auto gt = wkbFlatten(geom->getGeometryType());
                                if (gt == wkbPolygon)
                                    mp.addGeometry(geom);
                                else if (gt == wkbMultiPolygon) {
                                    const auto *mpSrc = geom->toMultiPolygon();
                                    for (int i = 0; i < mpSrc->getNumGeometries(); ++i)
                                        mp.addGeometry(mpSrc->getGeometryRef(i));
                                }
                            }
                            OGRFeature::DestroyFeature(f);
                            if (((++nRead) & 0xFFF) == 0 && promise.isCanceled()) {
                                cancelled = true;
                                break;
                            }
                        }
                        stageMark("boundary: feature read");

                        if (!cancelled) {
                            // UnaryUnion is a single uninterruptible GEOS call;
                            // Stop takes effect at the next check.
                            OGRGeometry *dissolved = mp.UnaryUnion();
                            stageMark("boundary: UnaryUnion");
                            if (dissolved) {
                                cutBuildings(dissolved);
                                conditionRegion(dissolved);
                            }
                            if (dissolved) {
                                walkOgrGeom(dissolved);
                                OGRGeometryFactory::destroyGeometry(dissolved);
                            } else {
                                // Fallback: walk collected polygons without dissolve.
                                for (int i = 0; i < mp.getNumGeometries(); ++i)
                                    walkOgrGeom(mp.getGeometryRef(i));
                            }
                        }
                    }
                    GDALClose(ds);
                }
            }
            // BoundaryKind::AutoBBox falls through to the margin box below.

            if (boundaryCT)
                OGRCoordinateTransformation::DestroyCT(boundaryCT);
            if (cancelled || promise.isCanceled()) {
                fail(QObject::tr("Canceled."));
                return;
            }

            if (nBoundaryXformFailed > 0) {
                // Those vertices were skipped above, so continuing would mesh a
                // domain whose outline differs from the layer the user picked —
                // silently, and in a way nothing downstream could detect.
                fail(QObject::tr("%1 boundary vertices could not be reprojected from the "
                                 "boundary layer's CRS to the mesh CRS.\n"
                                 "The meshing domain would not match the boundary layer, so "
                                 "generation was stopped. This usually means the two CRSs do "
                                 "not overlap, the boundary extends outside the projection's "
                                 "domain of validity, or a required datum grid is not "
                                 "installed.")
                         .arg(nBoundaryXformFailed));
                return;
            }

            if (in.domains.isEmpty()) {
                const double m = 0.05;
                const MapExtent &me = in.modelExtent;
                const double mdx = me.width() * m, mdy = me.height() * m;
                QPolygonF box;
                box << QPointF(me.xMin() - mdx, me.yMin() - mdy)
                    << QPointF(me.xMax() + mdx, me.yMin() - mdy)
                    << QPointF(me.xMax() + mdx, me.yMax() + mdy)
                    << QPointF(me.xMin() - mdx, me.yMax() + mdy);
                if (buildings) {
                    auto *polygon = new OGRPolygon;
                    OGRLinearRing ring;
                    for (const QPointF &p : std::as_const(box))
                        ring.addPoint(p.x(), p.y());
                    ring.closeRings();
                    polygon->addRing(&ring);
                    OGRGeometry *region = polygon;
                    cutBuildings(region);
                    conditionRegion(region);
                    walkOgrGeom(region);
                    OGRGeometryFactory::destroyGeometry(region);
                }
                if (in.domains.isEmpty())
                    in.domains.append(box);
            }
            if (buildingsFailed) {
                fail(QObject::tr("The buildings could not be cut out of the mesh area. Check "
                                 "their polygons for self-intersections."));
                return;
            }
            stageMark("boundary ingestion");
        }
    } // if (!bprepReady)

    // Read the DEM window once into the mesh cache as float32
    // (MESH_SPEED_DEM_IO_PLAN_2026-10-03.md): break line ranking, vertex
    // elevations and the final check each read the terrain again, and from a
    // large uncompressed DEM on a slow volume every pass was bound by that
    // volume. Later runs reuse the copy.
    if (!in.dtmPath.isEmpty() && in.terrainReference == 0 && !cache.isUsable()) {
        fail(QObject::tr(
            "The averaged terrain reference needs a writable mesh cache. Choose a writable project location or explicitly select Full DEM."));
        return;
    }
    if (!in.dtmPath.isEmpty() && cache.isUsable() && in.terrainReference != 2) {
        QRectF domainBox;
        for (const auto &ring : std::as_const(in.domains))
            domainBox = domainBox.united(ring.boundingRect());
        stageClock.restart();
        progress(14, QObject::tr("Caching the terrain window…"));
        const auto local = mesh::prepareLocalTerrain(
            in.dtmPath, in.meshCRSWkt, domainBox, cache.dir(),
            [&](double) { return !promise.isCanceled(); },
            in.terrainReference == 0
                ? (in.terrainAveragingSize > 0 ? in.terrainAveragingSize : in.minCellSize)
                : 0.0);
        if (promise.isCanceled()) {
            fail(QObject::tr("Canceled."));
            return;
        }
        if (!local.path.isEmpty()) {
            reporter.line(meshkit::Severity::Info).noquote()
                << QStringLiteral(
                       "[Mesh][terrain] local copy %1 (%2 MB, %3 x %3 pixel average): %4")
                       .arg(local.reused ? QStringLiteral("reused") : QStringLiteral("written"))
                       .arg(local.bytes / 1e6, 0, 'f', 0)
                       .arg(local.decimation)
                       .arg(local.path);
            in.dtmPath = local.path;
            terrainDecimation = local.decimation;
            cache.prune();
        } else {
            if (in.terrainReference == 0) {
                fail(
                    QObject::tr(
                        "Could not prepare the selected averaged terrain reference: %1. The full DEM has not been substituted.")
                        .arg(local.note));
                return;
            }
            reporter.line(meshkit::Severity::Info).noquote()
                << "[Mesh][terrain] no local copy:" << local.note;
        }
        stageMark("local terrain copy");
    }
    // ── Candidate filtering + marker assignment (worker-side) ────────
    // Mirrors the original collectInputs sequence exactly — junctions →
    // conduits → aux points → aux lines → region markers → snapAndDedupe —
    // so PSLG marker numbering (from 100) is unchanged.
    progress(12, QObject::tr("Filtering features against the domain…"));
    if (promise.isCanceled()) {
        fail(QObject::tr("Canceled."));
        return;
    }
    {
        mesh::pslg::PointInRingsIndex domIdx;
        domIdx.build(in.domains);
        /**
         * @brief Query the prepared domain ring index. Argument `p`: borrowed point in mesh CRS.
         * Returns: captured index containment result; no geometry mutation.
         */
        auto inDomain = [&domIdx, &in](const QPointF &p) {
            return in.geometryMode == 0 ? domIdx.contains(p) : domIdx.covers(p);
        };

        /**
         * @brief Drop consecutive path points separated by Manhattan distance at most 1e-9 mesh
         * units. Argument `src`: borrowed ordered vertices. Returns: owned path preserving
         * first/nonconsecutive identities; no closure is added.
         */
        auto dedupeSegPath = [&in](const QVector<QPointF> &src) {
            QVector<QPointF> r;
            r.reserve(src.size());
            for (const QPointF &p : src)
                if (r.isEmpty() || (in.geometryMode != 0 ? (p.x() != r.last().x() || p.y() != r.last().y())
                                                         : (p - r.last()).manhattanLength() > 1e-9))
                    r.append(p);
            return r;
        };

        // Strip intermediate vertices that lie outside the domain POLYGON.
        // An unconstrained intermediate vertex outside the domain would
        // make the PSLG non-planar and prevent constraint recovery. Endpoint
        // filtering below is the primary guard; this strips runaway interior vertices.
        // The test must be against the ring, not its bounding box: on a
        // non-rectangular (e.g. DEM-footprint) domain a link whose middle
        // bulges outside the polygon while staying inside the bbox would
        // otherwise carry segments that cross the boundary ring and prevent
        // constraint recovery.
        /**
         * @brief Filter intermediate path vertices by domain containment while retaining both
         * endpoints. Argument `path`: borrowed ordered mesh-XY vertices. Returns: owned
         * filtered/deduplicated path; input of at most two points is copied unchanged. This is
         * vertex filtering, not geometric segment clipping.
         */
        auto clipIntermediateToDomain = [&](const QVector<QPointF> &path) {
            if (path.size() <= 2)
                return path;
            QVector<QPointF> r;
            r.reserve(path.size());
            r.append(path.first());
            for (int k = 1; k < path.size() - 1; ++k)
                if (inDomain(path[k]))
                    r.append(path[k]);
            r.append(path.last());
            return dedupeSegPath(r);
        };

        const bool haveDTM = !in.dtmPath.isEmpty();
        int nextMarker = 100;

        if (in.includeJunctions) {
            // In-domain candidates first (order preserved = category order:
            // junctions → outfalls → storage → dividers, model row order).
            QVector<int> nodeIdx;
            QVector<QPointF> nodeXY;
            nodeIdx.reserve(in.candidateNodes.size());
            nodeXY.reserve(in.candidateNodes.size());
            for (int c = 0; c < in.candidateNodes.size(); ++c) {
                // Skip nodes outside the meshing domain — the mesher ignores
                // them anyway but filtering early shrinks the PSLG.
                if (!inDomain(in.candidateNodes[c].xy))
                    continue;
                nodeIdx.append(c);
                nodeXY.append(in.candidateNodes[c].xy);
            }

            // Minimum node separation: a candidate within minSep of an
            // already-kept node is NOT pinned as a mesh vertex (two pinned
            // vertices centimeters apart force tiny triangles in the initial
            // constrained triangulation, before any quality pass can act).
            // Demoted nodes stay in couplingNodes, so the post-generation
            // mapper couples them via their containing CELL instead.
            //
            // The separation is at least the minimum cell size (the coupling
            // policy of MESH_OVERHAUL_PLAN_2026-09-29.md §3): two pinned
            // nodes closer than h_min share a cell instead of forcing one.
            const double effNodeSep = std::max(in.nodeMinSeparation, in.minCellSize);
            const QVector<bool> keepNode = mesh::pslg::greedyMinSeparation(nodeXY, effNodeSep);

            int demoted = 0;
            for (int k = 0; k < nodeIdx.size(); ++k) {
                if (!keepNode[k]) {
                    ++demoted;
                    continue;
                }
                const auto &cand = in.candidateNodes[nodeIdx[k]];
                mesh::SteinerPoint sp;
                sp.xy = cand.xy;
                sp.marker = nextMarker;
                sp.tag = cand.name;
                // Rim usage:  useRim → pin vertex to rim (+ flatten list);
                // no DTM → rim is the only elevation source (IDW seed).
                if (cand.hasRim && (in.nodesUseRim || !haveDTM)) {
                    sp.z = cand.rimZ;
                    sp.hasZ = true;
                }
                if (cand.hasRim && in.nodesUseRim) {
                    in.nodeRimXY.append(cand.xy);
                    in.nodeRimZ.append(cand.rimZ);
                    if (haveDTM)
                        rimPinnedMarkers.insert(nextMarker);
                }
                in.steinerPoints.append(sp);
                in.nodeMarkerToTag.insert(nextMarker, cand.name);
                ++nextMarker;
            }
            if (demoted > 0)
                reporter.line(meshkit::Severity::Info)
                    << "[Mesh] node min separation" << effNodeSep << "-" << demoted
                    << "node(s) demoted to cell coupling," << (nodeIdx.size() - demoted)
                    << "pinned as vertices";
        }

        if (in.includeConduits) {
            int unfolded = 0;
            for (const auto &link : std::as_const(in.candidateLinks)) {
                // Dedupe, unfold (a vertex list stored backwards or a stray
                // vertex folds the alignment onto itself), then drop
                // intermediate vertices closer than the minimum cell size
                // (deviation-capped, endpoints kept): the alignment keeps its
                // shape and coupling identity, and no conduit vertex pair can
                // demand a sub-floor cell.
                bool changed = false;
                QVector<QPointF> path = dedupeSegPath(link.second);
                if (in.geometryMode == 0)
                    path = mesh::pslg::unfoldPolyline(path, 150.0, &changed);
                if (changed)
                    ++unfolded;
                if (in.geometryMode == 0)
                    path = mesh::pslg::resampleMinLength(clipIntermediateToDomain(path),
                                                         in.minCellSize, 0.1 * in.minCellSize);
                else if (std::any_of(path.begin(), path.end(), inDomain) &&
                         std::any_of(path.begin(), path.end(),
                                     [&](auto p) { return !inDomain(p); })) {
                    fail(
                        QObject::tr(
                            "Conduit %1 has vertices outside the meshing domain. Clip its source geometry before using the preserve/bounded policy.")
                            .arg(link.first));
                    return;
                }
                if (path.size() < 2)
                    continue;
                // Both endpoints must be inside the domain polygon — a link
                // crossing the boundary without a vertex at the crossing
                // makes the PSLG non-planar and prevents constraint recovery.
                if (!inDomain(path.first()) || !inDomain(path.last()))
                    continue;
                mesh::ConstraintSegment cs;
                cs.path = std::move(path);
                cs.marker = nextMarker;
                cs.tag = link.first;
                cs.stripWidth =
                    in.conduitStripWidth; // 0 = plain edges (MESH_TRIANGLE_ENGINE_PLAN D12.4)
                if (in.geometryMode != 0) {
                    MeshGenerationDialog::PipelineInputs::AuxLine metadata;
                    metadata.sourceId = "conduit:" + link.first;
                    metadata.sourceLabel = QObject::tr("Conduit %1").arg(link.first);
                    metadata.sourcePolicy = in.conduitPolicy;
                    linePolicies.insert(in.constraintSegs.size(), std::move(metadata));
                }
                in.constraintSegs.append(cs);
                in.edgeMarkerToTag.insert(nextMarker, link.first);
                ++nextMarker;
            }
            if (unfolded > 0)
                qInfo()
                    << "[Mesh]" << unfolded
                    << "conduit alignment(s) unfolded (vertices stored backwards or a stray vertex)";
        }

        for (const auto &ap : std::as_const(in.auxPoints)) {
            if (!inDomain(ap.xy))
                continue;
            if (ap.hasZ) {
                mesh::SteinerPoint sp;
                sp.xy = ap.xy;
                sp.z = ap.z;
                sp.hasZ = true;
                in.steinerPoints.append(sp);
            } else {
                in.steinerPoints.append({ap.xy, 0, {}});
            }
        }

        for (const auto &al : std::as_const(in.auxLines)) {
            if (al.hasZ && al.z.size() != al.path.size()) {
                fail(QObject::tr("Authored elevation count does not match line %1.").arg(al.sourceId));
                return;
            }
            if (in.geometryMode != 0) {
                if (const auto error = al.sourcePolicy.validate(); !error.isEmpty()) {
                    fail(al.sourceId + ": " + error);
                    return;
                }
                for (int j = 1; al.hasZ && j < al.path.size(); ++j)
                    if (al.path[j].x() == al.path[j - 1].x() && al.path[j].y() == al.path[j - 1].y() && al.z[j] != al.z[j - 1]) {
                        fail(QObject::tr("Line %1 has conflicting authored heights at coincident vertices.").arg(al.sourceId));
                        return;
                    }
                const bool inside = std::any_of(al.path.begin(), al.path.end(), inDomain);
                const bool outside = std::any_of(al.path.begin(), al.path.end(),
                                                 [&](auto p) { return !inDomain(p); });
                if (inside && outside) {
                    fail(
                        QObject::tr(
                            "Line %1 crosses the meshing domain with outside vertices. Clip the source line to the domain before using the preserve/bounded policy.")
                            .arg(al.sourceId));
                    return;
                }
            }
            // Seed elevCache by coordinate from the RAW (pre-simplify)
            // vertices so PSLG simplification can never desync z.
            if (al.hasZ)
                for (int j = 0; j < al.path.size(); ++j) {
                    if (!std::isfinite(al.z[j]))
                        continue;
                    if (!inDomain(al.path[j]))
                        continue;
                    in.featureZSeedXY.append(al.path[j]);
                    in.featureZSeedZ.append(al.z[j]);
                }
            QVector<QPointF> path = trimByStraightness(
                clipIntermediateToDomain(dedupeSegPath(al.path)), in.trimTurnDeg, in.trimDeviation);
            if (path.size() < 2)
                continue;
            // Same planar-graph rule: both endpoints inside the domain.
            if (inDomain(path.first()) && inDomain(path.last())) {
                if (in.geometryMode != 0) {
                    auto metadata = al;
                    metadata.path = path;
                    if (al.hasZ) {
                        QHash<QPair<double, double>, double> heights;
                        for (int j = 0; j < al.path.size(); ++j)
                            heights.insert({al.path[j].x(), al.path[j].y()}, al.z[j]);
                        metadata.z.clear();
                        for (auto p : path)
                            metadata.z.append(heights.value({p.x(), p.y()}, qQNaN()));
                    }
                    linePolicies.insert(in.constraintSegs.size(), std::move(metadata));
                }
                in.constraintSegs.append({std::move(path), 0, {}});
            }
        }

        if (in.includeSubcatch) {
            for (const auto &sc : std::as_const(in.subcatchSeeds)) {
                mesh::RegionMarker rm;
                rm.xy = sc.second;
                rm.attribute = nextMarker;
                rm.tag = QStringLiteral("subcatch_%1").arg(sc.first);
                in.regionMarkers.append(rm);
                ++nextMarker;
            }
        }

        // Merge near-coincident untagged Steiner points from different
        // sources (automatic tolerance, a hundredth of the floor size);
        // tagged SWMM points (marker != 0) are never merged.
        snapAndDedupe(in.steinerPoints, 0.01 * in.minCellSize);
        stageMark("candidate filtering + markers");
    }

    // ── Domain + holes ──────────────────────────────────────────────
    progress(14, QObject::tr("Building input PSLG…"));
    if (promise.isCanceled()) {
        fail(QObject::tr("Canceled."));
        return;
    }

    // Interior rings → constraint segments (hole boundary edges) + a seed
    // point that tells the mesher to leave the region unmeshed.  Rings arrive
    // RAW from the boundary ingestion above; simplification, validation (on
    // the small simplified ring — see pslgprep.h), densification, and the
    // interior seed are computed in parallel chunks — or come straight from
    // the Stage-A cache on a hit.
    if (!bprepReady) {
        QVector<mesh::pslg::PreparedRing> prepared;
        int skippedRings = 0;
        // Conditioned rings are already simplified together; trim no further.
        const bool conditioned = in.conditionBoundary && in.minCellSize > 0.0;
        const bool holesDone = mesh::pslg::prepareHoleRings(
            in.holeRings, 0.0, 0.0, &prepared, [&promise] { return promise.isCanceled(); },
            [&](int done, int total) {
                progress(14 + static_cast<int>(5.0 * done / std::max(total, 1)),
                         QObject::tr("Preparing hole rings… (%1 / %2)").arg(done).arg(total));
            },
            &skippedRings, conditioned ? 0.0 : in.trimTurnDeg,
            conditioned ? 0.0 : in.trimDeviation);
        if (!holesDone) {
            fail(QObject::tr("Canceled."));
            return;
        }

        bprep.domains = in.domains;
        bprep.holeRings.reserve(prepared.size());
        bprep.holeSeeds.reserve(prepared.size());
        bprep.holeValid.reserve(prepared.size());
        for (int k = 0; k < prepared.size(); ++k) {
            // Downstream consumers (PIP band index, constraint-segment hash)
            // must see the same densified geometry the PSLG uses.
            in.holeRings[k] = prepared[k].ring;
            bprep.holeRings.append(prepared[k].ring);
            bprep.holeSeeds.append(prepared[k].seed);
            bprep.holeValid.append(prepared[k].valid);
        }
        bprep.skippedRings = skippedRings;
        stageMark("hole ring prep");

        if (!boundaryCacheKey.isEmpty()) {
            QElapsedTimer storeClock;
            storeClock.start();
            if (cache.storeBoundary(boundaryCacheKey, bprep))
                reporter.line(meshkit::Severity::Info)
                    << "[Mesh][cache] boundary prep stored" << boundaryCacheKey.left(12).constData()
                    << "in" << storeClock.elapsed() << "ms";
        }
    }

    // ── Quad regions (MESH_TRIANGLE_ENGINE_PLAN_2026-09-30.md D12.1) ──
    // A region is a polygon with an optional size (field "h" or
    // "quad_spacing"), an optional "cells" choice and an optional "tag"
    // (field names from the role registry — FEATURE_LAYER_ROLES_AND_FIELDS
    // §4.3); a four-sided one is filled with quads aligned to its sides, any
    // other keeps triangles inside, and cells = triangles keeps triangles
    // whatever its shape. Layer regions are read HERE with a fresh GDAL
    // handle (handles must not cross threads); subcatchment regions arrive
    // resolved from collectInputs and are appended after them.
    QVector<mesh::QuadRegion> quadRegions;
    if (!in.quadRegionLayers.isEmpty()) {
        progress(19, QObject::tr("Reading quad region polygons…"));
        if (promise.isCanceled()) {
            fail(QObject::tr("Canceled."));
            return;
        }
        qsizetype nRegionXformFailed = 0;
        bool invalidRegionPolicy=false,invalidRequiredGeometry=false;
        for (const auto &spec : std::as_const(in.quadRegionLayers)) {
            OGRCoordinateTransformation *regionCT = nullptr; // region layer → mesh CRS
            if (!spec.crsWkt.isEmpty() && !in.meshCRSWkt.isEmpty()) {
                OGRSpatialReference rSRS, mSRS;
                rSRS.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
                mSRS.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
                const bool validCRS=rSRS.importFromWkt(spec.crsWkt.toUtf8().constData())==OGRERR_NONE && mSRS.importFromWkt(in.meshCRSWkt.toUtf8().constData())==OGRERR_NONE;
                if(validCRS && !rSRS.IsSame(&mSRS))regionCT=OGRCreateCoordinateTransformation(&rSRS,&mSRS);
                if(in.genOpts.unifiedCellPlanning && (!validCRS || (!rSRS.IsSame(&mSRS) && !regionCT))) {
                    fail(QObject::tr("The selected quad region source cannot be transformed to the mesh projection."));return;
                }
            }
            GDALDataset *ds = static_cast<GDALDataset *>(
                GDALOpenEx(spec.path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY,
                           nullptr, nullptr, nullptr));
            if (!ds) {
                if (regionCT)
                    OGRCoordinateTransformation::DestroyCT(regionCT);
                if(in.genOpts.unifiedCellPlanning){fail(QObject::tr("The selected quad region source could not be opened: %1").arg(spec.path));return;}
                reporter.line(meshkit::Severity::Warning)
                    << "[Mesh][quad] region layer could not be opened:" << spec.path;
                continue;
            }
            OGRLayer *layer = spec.layerName.isEmpty()
                                  ? ds->GetLayer(0)
                                  : ds->GetLayerByName(spec.layerName.toUtf8().constData());
            if (!layer) {
                GDALClose(ds);
                if (regionCT)
                    OGRCoordinateTransformation::DestroyCT(regionCT);
                if(in.genOpts.unifiedCellPlanning){fail(QObject::tr("The selected quad region layer was not found: %1").arg(spec.layerName));return;}
                reporter.line(meshkit::Severity::Warning)
                    << "[Mesh][quad] region layer not found:" << spec.layerName;
                continue;
            }
            layer->ResetReading();
            const QStringList sizeFields = openswmmvis::feature::regionSizeFieldNames();
            const QByteArray cellsField = openswmmvis::feature::regionCellsFieldName().toUtf8();
            const QByteArray tagField = openswmmvis::feature::regionTagFieldName().toUtf8();
            while (OGRFeature *f = layer->GetNextFeature()) {
                /**
                 * @brief Resolve an attribute column on the current live OGR feature. Argument
                 * `name`: required null-terminated field name. Returns: field index or OGR negative
                 * missing value; no feature ownership transfer.
                 */
                auto fieldIdx = [&](const char *name) { return f->GetFieldIndex(name); };
                // One "cells" choice per feature, whatever its part count. An
                // unknown value is logged and treated as auto (plan §6).
                mesh::QuadRegionMode regionMode = mesh::QuadRegionMode::Auto;
                bool requireMapped=in.requireMappedRegions;
                if (const int i = fieldIdx(cellsField.constData());
                    i >= 0 && f->IsFieldSetAndNotNull(i)) {
                    const QString value = QString::fromUtf8(f->GetFieldAsString(i));
                    bool known = true;
                    const auto cells=openswmmvis::feature::regionCellsFromValue(value,&known);
                    if (cells == openswmmvis::feature::RegionCells::Triangles) {
                        regionMode = mesh::QuadRegionMode::TrianglesOnly;
                        requireMapped=false;
                    } else if(cells==openswmmvis::feature::RegionCells::RequiredQuads)requireMapped=true;
                    if(!known && in.genOpts.unifiedCellPlanning)invalidRegionPolicy=true;
                    if (!known)
                        reporter.line(meshkit::Severity::Warning).noquote()
                            << "[Mesh][quad] region feature" << f->GetFID()
                            << "has cells =" << value << (in.genOpts.unifiedCellPlanning?"— invalid cell policy; unified planning refused":"— unknown cell policy; treated as auto");
                }
                /**
                 * @brief Append one region exterior with feature-level size/cell-mode/tag values.
                 * Argument `poly`: nullable borrowed OGR polygon; short/failed rings are skipped.
                 * Returns: no value; transforms/counts failed vertices, trims geometry and
                 * normalizes nonpositive/nonfinite spacing to zero.
                 */
                auto readRing = [&](const OGRPolygon *poly) {
                    mesh::QuadRegion r;
                    const OGRLinearRing *ext = poly ? poly->getExteriorRing() : nullptr;
                    if (!ext || ext->getNumPoints() < 3){invalidRequiredGeometry|=requireMapped;return;}
                    const int n = ext->getNumPoints();
                    QVector<double> xs(n), ys(n);
                    for (int i = 0; i < n; ++i) {
                        xs[i] = ext->getX(i);
                        ys[i] = ext->getY(i);
                    }
                    if (regionCT)
                        nRegionXformFailed += transformChecked(regionCT, n, xs.data(), ys.data());
                    QVector<QPointF> pts;
                    pts.reserve(n);
                    for (int i = 0; i < n; ++i)
                        if (std::isfinite(xs[i]) && std::isfinite(ys[i]))
                            pts.append(QPointF(xs[i], ys[i]));
                    if (pts.size() < 3){invalidRequiredGeometry|=requireMapped;return;}
                    r.ring = QPolygonF(
                        trimByStraightness(pts, in.trimTurnDeg, in.trimDeviation, {}, true));
                    if(in.genOpts.unifiedCellPlanning)for(int h=0;h<poly->getNumInteriorRings();++h) {
                        const auto *inner=poly->getInteriorRing(h);const int count=inner->getNumPoints();
                        QVector<double> hx(count),hy(count);
                        for(int k=0;k<count;++k){hx[k]=inner->getX(k);hy[k]=inner->getY(k);}
                        if(regionCT)nRegionXformFailed+=transformChecked(regionCT,count,hx.data(),hy.data());
                        QPolygonF hole;
                        for(int k=0;k<count;++k)if(std::isfinite(hx[k]) && std::isfinite(hy[k]))hole.append({hx[k],hy[k]});
                        if(hole.size()<3)invalidRequiredGeometry=true;else r.holes.append(hole);
                    }
                    r.mode = regionMode;
                    r.requireMapped=requireMapped;
                    for (const QString &name : sizeFields)
                        if (const int i = fieldIdx(name.toUtf8().constData());
                            i >= 0 && f->IsFieldSetAndNotNull(i)) {
                            r.spacing = f->GetFieldAsDouble(i);
                            break;
                        }
                    if (const int i = fieldIdx(tagField.constData());
                        i >= 0 && f->IsFieldSetAndNotNull(i))
                        r.tag = QString::fromUtf8(f->GetFieldAsString(i));
                    if (!(r.spacing > 0.0) || !std::isfinite(r.spacing))
                        r.spacing = 0.0;
                    quadRegions.append(std::move(r));
                };
                const auto before=quadRegions.size();
                if (const OGRGeometry *geom = f->GetGeometryRef()) {
                    const OGRwkbGeometryType t = wkbFlatten(geom->getGeometryType());
                    if (t == wkbPolygon)
                        readRing(geom->toPolygon());
                    else if (t == wkbMultiPolygon)
                        for (const auto *poly : *geom->toMultiPolygon())
                            readRing(poly);
                }
                if(requireMapped && quadRegions.size()==before)invalidRequiredGeometry=true;
                OGRFeature::DestroyFeature(f);
            }
            GDALClose(ds);
            if (regionCT)
                OGRCoordinateTransformation::DestroyCT(regionCT);
        }
        if(in.genOpts.unifiedCellPlanning && (nRegionXformFailed>0 || invalidRegionPolicy || invalidRequiredGeometry)) {
            fail(QObject::tr("Quad region geometry or cell policy is invalid. Correct the source geometry, projection, or cells value before unified planning."));return;
        }
        if (nRegionXformFailed > 0)
            reporter.line(meshkit::Severity::Warning)
                << "[Mesh][quad]" << nRegionXformFailed
                << "region vertex(es) failed reprojection and were dropped";
        stageMark("quad region layer read");
    }
    // Size zones (MESH_SIZE_ZONES_RIVER_QUADS_AND_DIALOG_REDESIGN_PLAN section A): no cell
    // touching a polygon is larger than its size. Read here with a fresh GDAL handle, like the
    // region layers. A zone that cannot be read stops the run: meshing on would deliver cells
    // larger than asked.
    struct SizeZone {
        QPolygonF ring;
        QVector<QPolygonF> holes;
        double size = 0;
    };
    QVector<SizeZone> sizeZones;
    if (!in.sizeZoneLayers.isEmpty()) {
        progress(19, QObject::tr("Reading size zones…"));
        qsizetype zonesWithoutSize = 0, zoneXformFailed = 0;
        for (const auto &spec : std::as_const(in.sizeZoneLayers)) {
            OGRCoordinateTransformation *zoneCT = nullptr; // zone layer → mesh CRS
            if (!spec.crsWkt.isEmpty() && !in.meshCRSWkt.isEmpty()) {
                OGRSpatialReference zSRS, mSRS;
                zSRS.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
                mSRS.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
                if (zSRS.importFromWkt(spec.crsWkt.toUtf8().constData()) != OGRERR_NONE ||
                    mSRS.importFromWkt(in.meshCRSWkt.toUtf8().constData()) != OGRERR_NONE ||
                    (!zSRS.IsSame(&mSRS) &&
                     !(zoneCT = OGRCreateCoordinateTransformation(&zSRS, &mSRS)))) {
                    fail(QObject::tr("The size zone layer %1 cannot be transformed to the mesh projection.")
                             .arg(spec.layerName));
                    return;
                }
            }
            const auto destroyCT = qScopeGuard([&zoneCT] {
                if (zoneCT)
                    OGRCoordinateTransformation::DestroyCT(zoneCT);
            });
            GDALDataset *ds = static_cast<GDALDataset *>(
                GDALOpenEx(spec.path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY,
                           nullptr, nullptr, nullptr));
            OGRLayer *layer = !ds                      ? nullptr
                              : spec.layerName.isEmpty() ? ds->GetLayer(0)
                                  : ds->GetLayerByName(spec.layerName.toUtf8().constData());
            if (!layer) {
                if (ds)
                    GDALClose(ds);
                fail(QObject::tr("The size zone layer %1 could not be read: %2")
                         .arg(spec.layerName, spec.path));
                return;
            }
            layer->ResetReading();
            /** @brief Ring points in mesh coordinates; unprojectable points are dropped. */
            const auto toMesh = [&](const OGRLinearRing *ring) {
                const int n = ring ? ring->getNumPoints() : 0;
                QVector<double> xs(n), ys(n);
                for (int i = 0; i < n; ++i) {
                    xs[i] = ring->getX(i);
                    ys[i] = ring->getY(i);
                }
                if (zoneCT && n > 0)
                    zoneXformFailed += transformChecked(zoneCT, n, xs.data(), ys.data());
                QPolygonF pts;
                for (int i = 0; i < n; ++i)
                    if (std::isfinite(xs[i]) && std::isfinite(ys[i]))
                        pts.append(QPointF(xs[i], ys[i]));
                return pts;
            };
            while (OGRFeature *f = layer->GetNextFeature()) {
                double size = spec.maximumSize;
                if (!(size > 0))
                    for (const char *name : {"max_size", "h", "quad_spacing"})
                        if (const int i = f->GetFieldIndex(name);
                            i >= 0 && f->IsFieldSetAndNotNull(i)) {
                            size = f->GetFieldAsDouble(i);
                            break;
                        }
                const OGRGeometry *geom = f->GetGeometryRef();
                if (!(size > 0) || !std::isfinite(size)) {
                    zonesWithoutSize += geom != nullptr;
                } else if (geom) {
                    const auto addPolygon = [&](const OGRPolygon *poly) {
                        SizeZone zone;
                        zone.ring = toMesh(poly->getExteriorRing());
                        if (zone.ring.size() < 3)
                            return;
                        for (int h = 0; h < poly->getNumInteriorRings(); ++h)
                            if (QPolygonF hole = toMesh(poly->getInteriorRing(h));
                                hole.size() >= 3)
                                zone.holes.append(std::move(hole));
                        zone.size = size;
                        sizeZones.append(std::move(zone));
                    };
                    const OGRwkbGeometryType t = wkbFlatten(geom->getGeometryType());
                    if (t == wkbPolygon)
                        addPolygon(geom->toPolygon());
                    else if (t == wkbMultiPolygon)
                        for (const auto *poly : *geom->toMultiPolygon())
                            addPolygon(poly);
                }
                OGRFeature::DestroyFeature(f);
            }
            GDALClose(ds);
        }
        if (zonesWithoutSize > 0)
            reporter.line(meshkit::Severity::Warning)
                << "[Mesh][zones]" << zonesWithoutSize
                << "size zone feature(s) have no size (max_size, h or quad_spacing) and were skipped";
        if (zoneXformFailed > 0)
            reporter.line(meshkit::Severity::Warning)
                << "[Mesh][zones]" << zoneXformFailed
                << "size zone vertex(es) failed reprojection and were dropped";
        reporter.line(meshkit::Severity::Info)
            << "[Mesh][zones]" << sizeZones.size() << "size zone polygon(s) read";
        stageMark("size zones read");
    }
    const int nLayerQuadRegions = quadRegions.size();
    for (const mesh::QuadRegion &src : std::as_const(in.quadRegions)) {
        mesh::QuadRegion r = src;
        if(in.requireMappedRegions && r.mode!=mesh::QuadRegionMode::TrianglesOnly)r.requireMapped=true;
        r.ring =
            QPolygonF(trimByStraightness(src.ring, in.trimTurnDeg, in.trimDeviation, {}, true));
        quadRegions.append(std::move(r));
    }
    if (!quadRegions.isEmpty())
        reporter.line(meshkit::Severity::Info).nospace()
            << "[Mesh][quad] " << quadRegions.size() << " regions (" << nLayerQuadRegions
            << " from layers, " << in.quadRegions.size() << " from subcatchments)";

    // A single graph-wide simplification pass sees domains, holes, regions,
    // lines, fixed patch outlines and mandatory points together.
    if (in.geometryMode != 0) {
        using mesh::SimplificationFeature;
        QVector<SimplificationFeature> graph;
        auto policy = in.geometryPolicy;
        policy.mode = in.geometryMode == 1 ? mesh::ConstraintSimplificationPolicy::Mode::Preserve
                                           : mesh::ConstraintSimplificationPolicy::Mode::Simplify;
        policy.maxTurnDegrees = requestedTrimTurn;
        policy.maxDeviation = requestedTrimDeviation;
        auto append = [&](QString id, const QVector<QPointF> &xy, bool closed, bool editable) {
            SimplificationFeature f;
            f.id = std::move(id);
            f.xy = xy;
            f.closed = closed;
            f.policy = policy;
            if (!editable)
                f.policy.mode = mesh::ConstraintSimplificationPolicy::Mode::Preserve;
            graph.append(std::move(f));
        };
        for (int i = 0; i < in.domains.size(); ++i) {
            append((in.boundarySourceId.isEmpty() ? QString("domain:%1").arg(i)
                : in.boundarySourceId + QString("/domain:%1").arg(i)), in.domains[i], true, true);
            graph.last().role = SimplificationFeature::Role::Domain;
            graph.last().policy = in.boundaryPolicy.resolve(graph.last().policy);
            graph.last().label = QObject::tr("%1 — outer ring %2").arg(in.boundarySourceLabel.isEmpty()
                ? QObject::tr("Domain") : in.boundarySourceLabel).arg(i + 1);
        }
        const int holeStart = graph.size();
        for (int i = 0; i < bprep.holeRings.size(); ++i) {
            if (!bprep.holeValid[i]) {
                fail(
                    QObject::tr("Protected hole %1 is invalid; repair its geometry before meshing.")
                        .arg(i));
                return;
            }
            append(QString("hole:%1").arg(i), bprep.holeRings[i], true, true);
            graph.last().role = SimplificationFeature::Role::Hole;
            graph.last().policy = in.boundaryPolicy.resolve(graph.last().policy);
            graph.last().label = QObject::tr("%1 — hole %2").arg(in.boundarySourceLabel.isEmpty()
                ? QObject::tr("Domain") : in.boundarySourceLabel).arg(i + 1);
        }
        const int lineStart = graph.size();
        for (int i = 0; i < in.constraintSegs.size(); ++i) {
            append(QString("line:%1").arg(i), in.constraintSegs[i].path, false,
                   in.constraintSegs[i].marker == 0);
            graph.last().marker = in.constraintSegs[i].marker;
            graph.last().label = in.constraintSegs[i].tag;
            if (linePolicies.contains(i)) {
                const auto &metadata = linePolicies[i];
                auto &f = graph.last();
                f.policy = metadata.sourcePolicy.resolve(f.policy);
                f.label = metadata.sourceLabel;
                if (!metadata.sourceId.isEmpty())
                    f.id = metadata.sourceId;
                if (metadata.hasZ)
                    f.z = metadata.z;
                if (metadata.simplificationMode >= 0)
                    f.policy.mode = metadata.simplificationMode == 0
                                        ? mesh::ConstraintSimplificationPolicy::Mode::Preserve
                                        : mesh::ConstraintSimplificationPolicy::Mode::Simplify;
                if (metadata.simplificationMode < -1 || metadata.simplificationMode > 1) {
                    fail(QObject::tr("Invalid mesh_simplify value on %1.").arg(f.id));
                    return;
                }
                if (metadata.xyTolerance)
                    f.policy.maxDeviation = *metadata.xyTolerance;
                if (metadata.zTolerance)
                    f.policy.maxZDeviation = *metadata.zTolerance;
            }
        }
        for (int i = 0; i < quadRegions.size(); ++i) {
            append(QString("region:%1").arg(i), quadRegions[i].ring, true, false);
            graph.last().role = SimplificationFeature::Role::Protected;
            graph.last().requiredInMesh = !quadRegions[i].isBackground;
            graph.last().label = QObject::tr("Region %1").arg(quadRegions[i].tag);
            for(int h=0;h<quadRegions[i].holes.size();++h) {
                append(QString("region:%1/hole:%2").arg(i).arg(h),quadRegions[i].holes[h],true,false);
                graph.last().role=SimplificationFeature::Role::Protected;
                graph.last().label=QObject::tr("Region %1 inner ring %2").arg(quadRegions[i].tag).arg(h+1);
            }
        }
        for (int i = 0; i < in.patches.size(); ++i) {
            append(QString("patch:%1").arg(i), mesh::orderedPatchBoundary(in.patches[i]), true,
                   false);
            graph.last().role = SimplificationFeature::Role::Protected;
            graph.last().label = QObject::tr("Fixed patch %1").arg(in.patches[i].tag);
        }
        mesh::ConstraintSimplificationOptions options;
        for (const auto &point : in.steinerPoints)
            options.protectedPoints.append(point.xy);
        options.cancelled = [&promise] { return promise.isCanceled(); };
        progress(19, QObject::tr("Checking constraint simplification…"));
        const auto simplified = mesh::simplifyConstraints(graph, options);
        if (!simplified.ok) {
            fail(simplified.cancelled ? QObject::tr("Canceled.") : simplified.error);
            return;
        }
        mesh::ConstraintAuditOptions auditOptions;
        auditOptions.protectedPoints = options.protectedPoints;
        auditOptions.cancelled = options.cancelled;
        const auto audit = mesh::auditConstraintSimplification(graph, simplified, auditOptions);
        if (!audit.ok) {
            for (const auto &example : audit.examples)
                reporter.line(meshkit::Severity::Error)
                    << "[Mesh][constraint audit]" << example.featureId << "segment"
                    << example.segment << example.message;
            fail(QObject::tr("Constraint preparation failed its independent audit: %1").arg(audit.error));
            return;
        }
        acceptedConstraints = simplified.features;
        constraintPreview = mesh::makeConstraintPreview(graph, simplified, options.cancelled);
        constraintPreview.horizontalUnit = in.meshLinearUnitName;
        constraintPreview.verticalUnit = in.verticalUnitToSI == 1 ? QStringLiteral("m") : QStringLiteral("ft");
        if (constraintPreview.cancelled) {
            fail(QObject::tr("Canceled."));
            return;
        }
        qint64 removed = 0, rollbacks = 0, budget = 0;
        double deviation = 0;
        for (const auto &change : simplified.changes) {
            removed += change.removed;
            rollbacks += change.rolledBack;
            budget += change.budgetRetained;
            deviation = std::max(deviation, change.maxDeviation);
        }
        int reportedChanges = 0;
        for (const auto &change : simplified.changes) {
            if (!(change.removed || change.rolledBack || change.budgetRetained))
                continue;
            if (reportedChanges++ >= 20)
                break;
            reporter.line(change.budgetRetained ? meshkit::Severity::Warning
                                                : meshkit::Severity::Info)
                << "[Mesh][constraints]" << change.id << ": removed" << change.removed
                << "; XY/Z deviation" << change.maxDeviation << change.maxZDeviation
                << "; area change" << change.areaChange << "; rejected shortcuts"
                << change.rejectedShortcuts << "; rolled back" << change.rolledBack
                << "; retained for work limit" << change.budgetRetained;
        }
        for (int i = 0; i < in.domains.size(); ++i)
            in.domains[i] = QPolygonF(simplified.features[i].xy);
        bprep.domains = in.domains;
        for (int i = 0; i < bprep.holeRings.size(); ++i) {
            bprep.holeRings[i] = simplified.features[holeStart + i].xy;
            bprep.holeSeeds[i] = EditGeometry::interiorPoint(bprep.holeRings[i]);
            in.holeRings[i] = bprep.holeRings[i];
        }
        int authoredPathsRetainedAsLines = 0;
        for (int i = 0; i < in.constraintSegs.size(); ++i) {
            in.constraintSegs[i].path = simplified.features[lineStart + i].xy;
            auto &segment = in.constraintSegs[i];
            if (segment.stripWidth > 0 && segment.path.size() > 2) {
                segment.stripWidth = 0;
                ++authoredPathsRetainedAsLines;
            }
        }
        geometryMetrics = {{"mode", in.geometryMode},
                           {"removedVertices", removed},
                           {"maximumXYDeviation", audit.maximumXYDeviation},
                           {"maximumZDeviation", audit.maximumZDeviation},
                           {"sharedSegments", qint64(simplified.sharedSegments)},
                           {"sharedChains", qint64(simplified.sharedChains)},
                           {"preparationAuditPassed", true},
                           {"auditedFeatures", qint64(audit.featuresChecked)},
                           {"auditedSegments", qint64(audit.segmentsChecked)},
                           {"rolledBackFeatures", rollbacks},
                           {"budgetRetainedFeatures", budget}};
        reporter.line(meshkit::Severity::Info)
            << "[Mesh][constraints] removed" << removed << "vertices; maximum XY deviation"
            << deviation << "; rolled back" << rollbacks << "features; retained for work limit"
            << budget << "; holes retained" << bprep.holeRings.size();
        reporter.line(meshkit::Severity::Info)
            << "[Mesh][constraints] independent preparation audit passed; canonical shared chains"
            << simplified.sharedChains << "; shared segments" << simplified.sharedSegments;
        if (authoredPathsRetainedAsLines)
            reporter.line(meshkit::Severity::Info)
                << "[Mesh][constraints]" << authoredPathsRetainedAsLines
                << "multi-vertex conduit paths use constrained triangle edges to retain authored vertices.";
    }
    linePolicies.clear();
    in.auxLines.clear();
    in.candidateLinks.clear();
    if (in.constraintPreviewOnly) {
        if (in.geometryMode == 0) {
            fail(QObject::tr("Choose a preserve or bounded geometry policy before previewing constraints."));
            return;
        }
        PResult preview;
        preview.ok = true;
        preview.constraintPreviewOnly = true;
        preview.status = reporter.hasWarnings() ? meshkit::RunStatus::CompleteWithExceptions
                                                : meshkit::RunStatus::Complete;
        preview.constraintPreview = std::move(constraintPreview);
        preview.metrics["constraintSimplification"] = geometryMetrics;
        preview.summary = QObject::tr("Constraint preview ready. Independent preparation audit passed. No mesh was generated or replaced.");
        progress(100, preview.summary);
        reporter.complete(preview.status, preview.summary);
        promise.addResult(std::move(preview));
        return;
    }
    if(in.resolution && in.resolution->sizing==mesh::ResolutionSettings::Sizing::Strict &&
       in.resolution->minimumEdgeM && in.genOpts.preserveConstraintCoordinates) {
        const double floor=*in.resolution->minimumEdgeM/in.meshLinearUnitToSI;
        for(const auto &feature:acceptedConstraints) {
            const int n=feature.xy.size();
            for(int j=0;j<n-1+int(feature.closed);++j) {
                if((j&4095)==0 && promise.isCanceled()) {fail(QObject::tr("Canceled."));return;}
                const double length=QLineF(feature.xy[j],feature.xy[(j+1)%n]).length();
                if(length>0 && length<floor*(1-1e-9)) {
                    fail(QObject::tr("Strict sizing is infeasible: protected source '%1' has an edge of %2, below the requested minimum edge %3. Reduce the edge floor or explicitly permit a geometry edit.").arg(feature.id).arg(length).arg(floor));return;
                }
            }
        }
    }
    mesh::MeshGenerator g;
    g.setDomains(in.domains);
    for (int k = 0; k < bprep.holeRings.size(); ++k) {
        // Invalid rings would break the PSLG (self-intersecting or
        // degenerate) — skip them so a bad hole produces a logged skip
        // rather than a generic constraint recovery failure failing the whole mesh.
        if (!bprep.holeValid[k])
            continue;

        // Boundary edges of the hole must exist in the PSLG…
        mesh::ConstraintSegment cs;
        cs.path = bprep.holeRings[k];
        if (!cs.path.isEmpty() && cs.path.first() != cs.path.last())
            cs.path.append(cs.path.first());
        cs.marker = 0;
        g.addConstraintSegment(cs);

        // …plus a seed point strictly inside the ring so the mesher carves
        // it.  interiorPoint() is robust for non-convex rings; a vertex
        // centroid could fall outside the ring (or in another region),
        // silently leaving the hole unmeshed or removing the wrong area.
        g.addHole(bprep.holeSeeds[k]);
    }
    if (bprep.skippedRings > 0)
        reporter.line(meshkit::Severity::Warning)
            << "[Mesh] Skipped" << bprep.skippedRings
            << "invalid hole ring(s) — self-intersecting or degenerate.";

    mesh::TerrainErrorField terrainReference;

    for (const auto &cs : std::as_const(in.constraintSegs))
        g.addConstraintSegment(cs);

    // Refinement floor (area of the equilateral triangle of the minimum
    // cell size); region area bounds may not go below it.
    const double areaFloor =
        in.minCellSize > 0.0 ? 0.4330127018922193 * in.minCellSize * in.minCellSize : 0.0;
    for (const auto &rm : std::as_const(in.regionMarkers)) {
        mesh::RegionMarker r = rm;
        if (areaFloor > 0.0 && r.maxArea > 0.0 && r.maxArea < areaFloor)
            r.maxArea = areaFloor;
        g.addRegion(r);
    }
    // Slope match compares cells with the terrain, so it needs adaptive terrain fitting; without
    // it MeshKit would skip thinning and the shape pass altogether.
    if (in.genOpts.slopeMatchDegrees > 0 &&
        !(!in.dtmPath.isEmpty() && in.terrainAdaptive &&
          (in.terrainTolerance > 0 || in.terrainAutoTolerance))) {
        reporter.line(meshkit::Severity::Warning)
            << "[Mesh] Slope match needs adaptive terrain fitting on a terrain raster; it is off "
               "for this run.";
        in.genOpts.slopeMatchDegrees = 0;
    }
    g.setOptions(in.genOpts);
    // G3 structured patches: boundary → PSLG constraints, interior → hole,
    // quads appended after the triangles by generate().
    for (const mesh::PatchMesh &pm : std::as_const(in.patches))
        g.addPatch(pm);
    // PSLG quad regions (layer regions first, then subcatchments — the order
    // quadRegionReports() is indexed in).
    for (const mesh::QuadRegion &qr : std::as_const(quadRegions))
        g.addQuadRegion(qr);
    for (const SizeZone &zone : std::as_const(sizeZones))
        g.addSizeZone(zone.ring, zone.holes, zone.size);

    // ── DTM (optional) — open once, shared for all elevation sampling ──
    // The DEM drives three steps: feature z-interpolation, terrain
    // thinning / grid sampling, and post-mesh vertex elevation fill.
    // A single DTMRaster instance covers all three so the file is only
    // opened once and the same bilinear sampler is used throughout.
    //
    // When no DTM is provided, vertex z is filled by inverse-distance
    // interpolation from junction rim elevations carried on the SWMM
    // node Steiner points (invert + maxDepth, set in collectInputs).
    const bool useDTM = !in.dtmPath.isEmpty();

    mesh::DTMRaster thinner;
    OGRCoordinateTransformation *meshToDTM = nullptr;
    OGRCoordinateTransformation *dtmToMesh = nullptr;

    if (useDTM) {
        progress(20, QObject::tr("Opening DTM raster…"));
        if (promise.isCanceled()) {
            fail(QObject::tr("Canceled."));
            return;
        }

        if (!thinner.open(in.dtmPath)) {
            fail(QObject::tr("DTM open failed: %1").arg(thinner.errorMsg()));
            return;
        }

        // CRS transforms shared by all DTM sampling below.
        // GDAL 3 changed the default axis order for geographic CRSs to the
        // ISO/OGC standard (lat-first for EPSG:4326).  Force traditional
        // GIS order (x=east/lon, y=north/lat) on every SRS object we create
        // so that coordinate transforms and IsSame() behave consistently.
        const QString dtmCRSWkt = thinner.crsWkt();
        qCDebug(lcMeshPerf) << "[CRS] meshCRSWkt empty:" << in.meshCRSWkt.isEmpty()
                            << "| dtmCRSWkt empty:" << dtmCRSWkt.isEmpty();
        if (!in.meshCRSWkt.isEmpty() && !dtmCRSWkt.isEmpty()) {
            OGRSpatialReference mSRS, dSRS;
            mSRS.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            dSRS.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            if (mSRS.importFromWkt(in.meshCRSWkt.toUtf8().constData()) == OGRERR_NONE &&
                dSRS.importFromWkt(dtmCRSWkt.toUtf8().constData()) == OGRERR_NONE) {
                const bool same = mSRS.IsSame(&dSRS);
                qCDebug(lcMeshPerf) << "[CRS] IsSame:" << same;
                if (!same) {
                    meshToDTM = OGRCreateCoordinateTransformation(&mSRS, &dSRS);
                    dtmToMesh = OGRCreateCoordinateTransformation(&dSRS, &mSRS);
                    qCDebug(lcMeshPerf) << "[CRS] transforms created:"
                                        << "meshToDTM=" << (meshToDTM ? "OK" : "FAIL")
                                        << "dtmToMesh=" << (dtmToMesh ? "OK" : "FAIL");
                }
            }
        }
    } else {
        progress(20, QObject::tr("Using junction rim elevations (no DTM selected)…"));
    }

    // elevCache — keeps exact z values for every point we place as a
    // Steiner vertex.  Keyed by quantized mesh-CRS (x,y) at 1e7 precision.
    // The post-mesh elevation loop consults this first so those vertices
    // are never re-sampled.
    QHash<QPair<qint64, qint64>, double> elevCache;

    // Flat seed arrays for IDW fall-back when no DTM is supplied. Populated
    // alongside elevCache below — only steiner points with known z become
    // seeds.
    QVector<QPointF> seedXY;
    QVector<double> seedZ;

    // Provenance: keys (same quantization as elevCache) whose z is already in
    // model/mesh vertical units (rim, feature Z, flattened terrain).  These
    // are excluded from the zConversionFactor multiply, which only applies to
    // raster-unit DTM samples.
    QSet<QPair<qint64, qint64>> modelUnitKeys;
    /**
     * @brief Quantize elevation-cache identity. Arguments `x`, `y`: mesh-CRS coordinates expected
     * finite and within qRound64 scaled range. Returns: pair rounded at 1e7 coordinate precision;
     * does not preserve distinct closer positions.
     */
    auto keyOf = [](double x, double y) { return qMakePair(qRound64(x * 1e7), qRound64(y * 1e7)); };

    // 3D aux-line vertices: exact model-unit z seeded by coordinate.  Aux
    // points travel through in.steinerPoints (handled in Step 1); lines only
    // here — no double-seeding.
    for (int i = 0; i < in.featureZSeedXY.size(); ++i) {
        const QPointF &p = in.featureZSeedXY[i];
        const auto k = keyOf(p.x(), p.y());
        elevCache.insert(k, in.featureZSeedZ[i]);
        modelUnitKeys.insert(k);
        seedXY.append(p);
        seedZ.append(in.featureZSeedZ[i]);
    }

    // ── Node rim-flatten spatial hash ─────────────────────────────────
    // When nodes use rim elevation and a flatten radius is set, terrain and
    // refinement vertices within radius of a node are forced to that node's
    // rim z.  Spatial hash with cell size = radius (mirrors the Poisson-disk
    // grid below); a 3×3 neighbor scan is guaranteed to find any node within
    // the radius.  flattenZ() returns the nearest in-range rim z, or NaN.
    const bool doFlatten = in.nodesUseRim && in.nodeFlattenRadius > 0.0 && !in.nodeRimXY.isEmpty();
    const double flatR2 = in.nodeFlattenRadius * in.nodeFlattenRadius;
    const double invFlat = doFlatten ? 1.0 / in.nodeFlattenRadius : 0.0;
    QHash<QPair<qint32, qint32>, QVector<int>> flatGrid;
    if (doFlatten) {
        flatGrid.reserve(in.nodeRimXY.size());
        for (int n = 0; n < in.nodeRimXY.size(); ++n) {
            const qint32 cx = qint32(std::floor(in.nodeRimXY[n].x() * invFlat));
            const qint32 cy = qint32(std::floor(in.nodeRimXY[n].y() * invFlat));
            flatGrid[qMakePair(cx, cy)].append(n);
        }
    }
    /**
     * @brief Find the nearest rim seed within the active flatten radius. Arguments `px`, `py`:
     * query in mesh XY units. Returns: model/mesh-unit rim elevation or NaN when disabled/outside
     * all radii; equal-distance candidates may replace earlier values. Does not itself decide
     * whether terrain should be lowered.
     */
    auto flattenZ = [&](double px, double py) -> double {
        if (!doFlatten)
            return std::numeric_limits<double>::quiet_NaN();
        const qint32 cx = qint32(std::floor(px * invFlat));
        const qint32 cy = qint32(std::floor(py * invFlat));
        double best2 = flatR2;
        double bestZ = std::numeric_limits<double>::quiet_NaN();
        for (qint32 dy = -1; dy <= 1; ++dy)
            for (qint32 dx = -1; dx <= 1; ++dx) {
                auto it = flatGrid.constFind(qMakePair(cx + dx, cy + dy));
                if (it == flatGrid.constEnd())
                    continue;
                for (const int n : *it) {
                    const double ex = in.nodeRimXY[n].x() - px;
                    const double ey = in.nodeRimXY[n].y() - py;
                    const double d2 = ex * ex + ey * ey;
                    if (d2 <= best2) {
                        best2 = d2;
                        bestZ = in.nodeRimZ[n];
                    }
                }
            }
        return bestZ;
    };

    // ── Step 1: feature Steiner points — assign z from DEM or model ──
    // SWMM nodes, conduit vertices, aux-layer points, etc.  Their (x,y)
    // is already in mesh CRS; we transform to DTM CRS to sample, then
    // store back in mesh CRS.  When no DTM is selected we keep whatever
    // z the input already carries (junctions arrive with rim z set).
    progress(25, useDTM ? QObject::tr("Interpolating feature elevations from DTM…")
                        : QObject::tr("Reading junction rim elevations…"));
    if (promise.isCanceled()) {
        fail(QObject::tr("Canceled."));
        return;
    }

    // Batch DTM sampling for the points that need a z: one CRS transform and
    // one banded read instead of a Transform(1,…) + 2×2 RasterIO per point.
    // The consuming loop below advances through featureZ under the exact same
    // predicate used to collect the batch, so pairing is positional.
    QVector<double> featureZ;
    if (useDTM) {
        QVector<double> fxs, fys;
        for (const auto &sp0 : std::as_const(in.steinerPoints))
            if (!sp0.hasZ) {
                fxs.append(sp0.xy.x());
                fys.append(sp0.xy.y());
            }
        if (!fxs.isEmpty()) {
            // A point PROJ cannot convert becomes NaN, which sampleMany()
            // rejects and answers with a NaN z. That is
            // already handled: the consumer below only accepts a finite z.
            // Log the count so a systematically bad CRS pairing is visible
            // rather than looking like a DEM with no coverage.
            const qsizetype nFail = transformChecked(meshToDTM, fxs.size(), fxs.data(), fys.data());
            if (nFail > 0)
                reporter.line(meshkit::Severity::Warning)
                    << "[Mesh]" << nFail << "of" << fxs.size()
                    << "feature points failed mesh->DTM reprojection;"
                    << "they get no DTM elevation";
            QVector<QPointF> q;
            q.reserve(fxs.size());
            for (qsizetype k = 0; k < fxs.size(); ++k)
                q.append(QPointF(fxs[k], fys[k]));
            thinner.sampleMany(q, &featureZ);
        }
    }

    qsizetype featureZPos = 0;
    for (const auto &sp0 : std::as_const(in.steinerPoints)) {
        mesh::SteinerPoint sp = sp0;
        // wasPreset: z arrived in model units (rim / feature Z); a value
        // sampled from the DTM below is in raster units instead.
        const bool wasPreset = sp.hasZ;
        if (!sp.hasZ && useDTM) {
            const double z = featureZ[featureZPos++];
            if (std::isfinite(z)) {
                sp.z = z;
                sp.hasZ = true;
            }
        }
        // A rim lowers the ground to the node; it never raises it: where the
        // terrain is at or below the rim, the node keeps the terrain.
        if (wasPreset && useDTM && rimPinnedMarkers.contains(sp.marker)) {
            double gx = sp.xy.x(), gy = sp.xy.y();
            if (!meshToDTM || meshToDTM->Transform(1, &gx, &gy)) {
                const double terrain = thinner.sampleAt(gx, gy) * in.zConversionFactor;
                if (std::isfinite(terrain) && terrain <= sp.z)
                    sp.z = terrain;
            }
        }
        if (sp.hasZ) {
            const auto k = keyOf(sp.xy.x(), sp.xy.y());
            elevCache.insert(k, sp.z);
            if (wasPreset)
                modelUnitKeys.insert(k);
            seedXY.append(sp.xy);
            seedZ.append(sp.z);
        }
        g.addSteinerPoint(sp);
    }

    // ── Step 2: terrain fidelity as a size (overhaul Stage 2) ────────
    // Domain bounding box in mesh CRS → transform corners to DTM CRS. No
    // terrain vertices are generated: the DEM's roughness bounds the size
    // field instead (mesh/terrainsizefield.h). Without a DTM, z is filled
    // later via IDW from seedXY/seedZ.
    double bx0 = std::numeric_limits<double>::max(), by0 = bx0;
    double bx1 = std::numeric_limits<double>::lowest(), by1 = bx1;
    for (const auto &dom : std::as_const(in.domains))
        for (const auto &p : dom) {
            if (p.x() < bx0)
                bx0 = p.x();
            if (p.x() > bx1)
                bx1 = p.x();
            if (p.y() < by0)
                by0 = p.y();
            if (p.y() > by1)
                by1 = p.y();
        }

    // Size field inputs (MESH_OVERHAUL_PLAN_2026-09-29.md Stage 2): the
    // cell size at features, the slope from the neighbor ratio, the floor
    // and the coarsening cap. Built after the DTM block so the terrain
    // term can be sampled.
    mesh::SizeFieldOptions sizeOptions;
    sizeOptions.footprintBounds = in.genOpts.verifiedSizing;
    sizeOptions.nearSize = in.cellSize;
    sizeOptions.gradation = std::max(in.sizeRatio - 1.0, 0.0);
    sizeOptions.areaFloor = areaFloor;
    sizeOptions.maxSize = in.maximumCellSize;
    for (const auto &region : quadRegions)
        if (region.spacing > 0) {
            if (in.resolution &&
                (region.spacing < in.minCellSize ||
                 (in.maximumCellSize > 0 && region.spacing > in.maximumCellSize))) {
                fail(
                    QObject::tr(
                        "Region '%1' has a target size outside the requested minimum and maximum. Adjust its local target or the global range.")
                        .arg(region.tag));
                return;
            }
            sizeOptions.regions.append({region.ring, region.spacing});
        }
    // Size zones cap the graded field the refinement follows, so a zone binds with a refine
    // hook too. A zone below the smallest cell cannot be met.
    for (const SizeZone &zone : std::as_const(sizeZones)) {
        if (zone.size < in.minCellSize * (1 - 1e-9)) {
            fail(QObject::tr("A size zone asks for cells of %1, below the smallest cell size %2. "
                             "Raise the zone's size or lower the smallest cell.")
                     .arg(zone.size)
                     .arg(in.minCellSize));
            return;
        }
        mesh::SizeFieldOptions::Region region;
        region.ring = zone.ring;
        region.h = zone.size;
        region.holes = zone.holes;
        sizeOptions.regions.append(region);
    }
    for(const auto &region:quadRegions)if(region.directionalSpacing) {
        const double fine=std::min(region.hAlong,region.hAcross);
        if(!(fine>0) || !std::isfinite(fine)){fail(QObject::tr("Directional region spacing must be finite and positive."));return;}
        sizeOptions.terrainRegions.append({region.ring,fine});
    }
    // Terrain-error size term (Stage 2). Lives here so the size field built
    // after the DTM block can still sample it.
    mesh::TerrainSizeField terrainField;
    QSet<QPair<qint64, qint64>> missingTerrainVertices;
    const bool useAdaptiveTerrain =
        useDTM && in.terrainAdaptive && (in.terrainTolerance > 0.0 || in.terrainAutoTolerance);
    const bool useHierarchy = useDTM && in.hierarchyLevels > 0;
    if (useAdaptiveTerrain || useHierarchy ||
        (useDTM && (in.terrainAutoTolerance || in.terrainBreaklines))) {
        stageClock.restart();
        // Stage T: re-runs on the same DEM and bbox reload the summaries.
        const QRectF referenceBox(bx0, by0, bx1 - bx0, by1 - by0);
        const QString indexFile =
            cache.isUsable() ? cache.terrainIndexPath(mesh::MeshStageCache::terrainIndexKey(
                                   mesh::MeshStageCache::identityOf(in.dtmPath), in.meshCRSWkt,
                                   referenceBox, in.zConversionFactor))
                             : QString();
        if (!terrainReference.open(
                in.dtmPath, in.meshCRSWkt, referenceBox, in.zConversionFactor, in.terrainCacheMiB,
                [&](double f) {
                    progress(30 + int(5 * f),
                             QObject::tr("Indexing terrain for elevation-error refinement…"));
                    return !promise.isCanceled();
                },
                indexFile)) {
            fail(QObject::tr("Terrain error index failed: %1").arg(terrainReference.errorMsg()));
            return;
        }
        if (terrainReference.indexLoaded())
            reporter.line(meshkit::Severity::Info) << "[Mesh][cache] terrain index HIT";
        else if (terrainReference.indexSaved()) {
            reporter.line(meshkit::Severity::Info) << "[Mesh][cache] terrain index stored";
            cache.prune();
        }
        terrainReference.setCancellation([&] { return promise.isCanceled(); });
        if (in.terrainAutoTolerance) {
            // Quantized elevation data cannot justify sub-quantum precision.
            // The 0.1 m baseline is converted to the mesh's vertical unit.
            // Local relief influences breakline detection separately; it is
            // not evidence that a larger elevation error is acceptable.
            in.terrainTolerance =
                std::max(.1 / in.verticalUnitToSI, 3.0 * terrainReference.verticalQuantum());
            progress(
                35,
                QObject::tr(
                    "Automatic elevation tolerance: %1 %2 (0.1 m baseline or three elevation increments)")
                    .arg(in.terrainTolerance)
                    .arg(in.verticalUnitToSI == 1 ? QStringLiteral("m") : QStringLiteral("ft")));
        }
        if (useHierarchy && !(in.hierarchyTolerance > 0)) {
            in.hierarchyTolerance =
                std::max(.1 / in.verticalUnitToSI, 3.0 * terrainReference.verticalQuantum());
            progress(35, QObject::tr("Automatic elevation tolerance for the refinement levels: "
                                     "%1 %2 (0.1 m baseline or three elevation increments)")
                             .arg(in.hierarchyTolerance)
                             .arg(in.verticalUnitToSI == 1 ? QStringLiteral("m")
                                                           : QStringLiteral("ft")));
        }
        if (in.terrainBreaklines && !(in.breaklineTolerance > 0)) {
            const double relief = terrainReference.leafResidualQuantile(.5);
            in.breaklineTolerance =
                std::max({.1 / in.verticalUnitToSI, 3.0 * terrainReference.verticalQuantum(),
                          std::isfinite(relief) ? relief : 0.0});
        }
        reporter.line(meshkit::Severity::Info) << "[Mesh][terrain] leaf residual (16 px planes) P50"
                                               << terrainReference.leafResidualQuantile(.5) << "P90"
                                               << terrainReference.leafResidualQuantile(.9) << "P99"
                                               << terrainReference.leafResidualQuantile(.99);
        reporter.line(meshkit::Severity::Info)
            << "[Mesh][terrain] adaptive reference samples" << terrainReference.referenceSamples()
            << "| summary bytes" << terrainReference.summaryBytes() << "| tolerance"
            << in.terrainTolerance;
        stageMark("terrain error index");
    }
    const bool useTerrainField = useDTM && (in.terrainTolerance > 0.0 || in.terrainBreaklines);
    if (useDTM)
        actualTerrainPixelSize = thinner.pixelSize();

    qCDebug(lcMeshPerf) << "[Mesh] domain bbox (mesh CRS):" << bx0 << by0 << "--" << bx1 << by1;
    if (useDTM)
        qCDebug(lcMeshPerf) << "[Mesh] DTM pixelSize:" << thinner.pixelSize()
                            << "| CRS wkt present:" << !thinner.crsWkt().isEmpty()
                            << "| meshToDTM:" << (meshToDTM ? "YES" : "NO");

    if (useDTM && bx0 < bx1 && by0 < by1) {
        double dx0 = bx0, dy0 = by0, dx1 = bx1, dy1 = by1;
        if (meshToDTM) {
            double xs[4] = {bx0, bx1, bx0, bx1};
            double ys[4] = {by0, by0, by1, by1};
            if (transformChecked(meshToDTM, 4, xs, ys) > 0) {
                // Every DTM read below is windowed by this box. A corner left
                // as HUGE_VAL used to widen it to the whole planet (or, with
                // min/max over a NaN, leave it garbage), so the banded reader
                // would scan far outside the raster.
                OGRCoordinateTransformation::DestroyCT(meshToDTM);
                if (dtmToMesh)
                    OGRCoordinateTransformation::DestroyCT(dtmToMesh);
                fail(QObject::tr("The meshing extent could not be reprojected into the "
                                 "DTM's CRS, so the area to sample cannot be determined.\n"
                                 "Check that the DTM and the model share an overlapping "
                                 "coordinate system."));
                return;
            }
            dx0 = *std::min_element(xs, xs + 4);
            dx1 = *std::max_element(xs, xs + 4);
            dy0 = *std::min_element(ys, ys + 4);
            dy1 = *std::max_element(ys, ys + 4);
        }

        qCDebug(lcMeshPerf) << "[Mesh] DTM bbox (DTM CRS):" << dx0 << dy0 << "--" << dx1 << dy1;
        if (dtmToMesh) {
            const double cx = (dx0 + dx1) * .5, cy = (dy0 + dy1) * .5;
            double x[2] = {cx, cx + thinner.pixelSize()}, y[2] = {cy, cy};
            actualTerrainPixelSize = transformChecked(dtmToMesh, 2, x, y) == 0
                                         ? std::hypot(x[1] - x[0], y[1] - y[0])
                                         : 0;
        }

        if (useTerrainField && (!useAdaptiveTerrain || in.terrainBreaklines)) {
            progress(30, QObject::tr("Measuring terrain roughness…"));
            if (promise.isCanceled()) {
                fail(QObject::tr("Canceled."));
                return;
            }
            // DEM linear unit → mesh unit, from the transform's local scale
            // at the domain center (1 when the CRSs match).
            double unitScale = 1.0;
            if (dtmToMesh) {
                const double cx = (dx0 + dx1) * 0.5, cy = (dy0 + dy1) * 0.5;
                const double step = thinner.pixelSize();
                double xs[2] = {cx, cx + step}, ys[2] = {cy, cy};
                if (dtmToMesh->Transform(2, xs, ys) && step > 0.0) {
                    const double d = std::hypot(xs[1] - xs[0], ys[1] - ys[0]);
                    if (std::isfinite(d) && d > 0.0)
                        unitScale = d / step;
                }
            }
            mesh::TerrainSizeOptions tso;
            // The DEM's vertical unit: the z factor maps DEM z → mesh z.
            tso.tolerance = in.zConversionFactor > 0.0 ? in.terrainTolerance / in.zConversionFactor
                                                       : in.terrainTolerance;
            // Output cells near the size-field pitch (>= nearSize/2).
            const double pitchDem = sizeOptions.nearSize > 0.0 && unitScale > 0.0
                                        ? 0.5 * sizeOptions.nearSize / unitScale
                                        : 0.0;
            tso.outLevel =
                (pitchDem > 0.0 && thinner.pixelSize() > 0.0)
                    ? int(std::clamp(std::floor(std::log2(pitchDem / thinner.pixelSize())), 1.0,
                                     6.0))
                    : 1;
            // Adaptive mode only needs the streaming geometry here; it does
            // not compute or impose the conservative block-size hierarchy.
            if (useAdaptiveTerrain || !(in.terrainTolerance > 0)) {
                tso.rowsOnly = true;
                tso.maxBandBytes = qint64(in.terrainCacheMiB) * 1024 * 1024;
                // Breaklines are detected on a grid about one minimum cell
                // wide (block-averaged, from overviews when present): major
                // features only, and far less DEM to read (D-R4).
                if (in.minCellSize > 0.0 && unitScale > 0.0 && thinner.pixelSize() > 0.0)
                    tso.decimation = int(
                        std::clamp(std::floor(in.minCellSize / (unitScale * thinner.pixelSize())),
                                   1.0, double(std::numeric_limits<int>::max() / 2)));
            }
            // Terrain break lines ride the same row pass but use their own
            // detection tolerance, independent of elevation-error refinement.
            mesh::TerrainBreaklineExtractor breaklines;
            mesh::TerrainBreaklineOptions blo;
            blo.tolerance = in.zConversionFactor > 0 ? in.breaklineTolerance / in.zConversionFactor
                                                     : in.breaklineTolerance;
            blo.cacheMiB = in.terrainCacheMiB;
            // Major features only (MESH_REGIONAL_TRIQUAD_PLAN D-R4): the
            // generator keeps no line shorter than 4 x the minimum cell, so do
            // not trace them. On fine lidar this drops millions of chains. A
            // chain point advances at most sqrt(2) pixels, so this count never
            // drops a line the generator would keep.
            if (in.minCellSize > 0.0 && unitScale > 0.0 && thinner.pixelSize() > 0.0)
                blo.minPixels =
                    std::max(blo.minPixels,
                             int(std::clamp(std::floor((in.genOpts.terrainMinLineLength > 0
                                                            ? in.genOpts.terrainMinLineLength
                                                            : 4.0 * in.minCellSize) /
                                                       (std::sqrt(2.0) * unitScale *
                                                        thinner.pixelSize() * tso.decimation)),
                                            0.0, double(std::numeric_limits<int>::max()))));
            /**
             * @brief Allow the breakline extractor to observe the worker promise cancellation flag.
             * Takes no arguments. Returns: true to request cancellation; no widgets or shared model
             * access.
             */
            blo.cancelled = [&promise] { return promise.isCanceled(); };
            if (in.terrainBreaklines)
                /**
                 * @brief Stream terrain rows into the worker-local breakline extractor. Argument
                 * `row`: borrowed readable float row of cols values, consumed synchronously.
                 * Argument `r`: zero-based row index; zero initializes the extractor with cols/rows
                 * and copied options. Arguments `cols`, `rows`: grid dimensions. Returns: no value;
                 * does not retain the row buffer.
                 */
                tso.rowSink = [&breaklines, &blo](const float *row, int r, int cols, int rows) {
                    if (r == 0)
                        breaklines.begin(cols, rows, blo);
                    breaklines.pushRow(row);
                };
            // Stage L: adaptive mode streams the DEM only for break lines, so a
            // cached result for the same DEM window and parameters skips it.
            const bool cacheBreaklines = tso.rowsOnly && in.terrainBreaklines && cache.isUsable();
            const QByteArray breaklineKey =
                cacheBreaklines ? mesh::MeshStageCache::breaklineKey(
                                      mesh::MeshStageCache::identityOf(in.dtmPath), in.meshCRSWkt,
                                      QRectF(QPointF(dx0, dy0), QPointF(dx1, dy1)), blo.tolerance,
                                      blo.lowRatio, blo.minPixels, blo.maxPixels, tso.decimation)
                                : QByteArray();
            mesh::MeshStageCache::Breaklines cachedLines;
            // Keep the most significant lines only, ranked on the terrain
            // reference after the cache (so the cap can change cheaply).
            /**
             * @brief Select significant terrain breaklines after cache loading/extraction. Argument
             * `all`: borrowed mesh-CRS line collection. Returns: copied full set when cap/floor
             * disabled, otherwise terrain-step-ranked subset with prefetch and diagnostic logging;
             * input remains intact.
             */
            auto rankLines = [&](const QVector<QVector<QPointF>> &all) {
                if (in.maxTerrainBreaklines <= 0 || !(in.minCellSize > 0.0))
                    return all;
                double stats[3] = {};
                QElapsedTimer rankClock;
                rankClock.start();
                auto kept = mesh::rankBreaklinesByStep(
                    all, [&](double x, double y) { return terrainReference.sampleAt(x, y); },
                    in.minCellSize, in.maxTerrainBreaklines, stats,
                    [&](const QVector<QRectF> &boxes) { terrainReference.prefetch(boxes); });
                reporter.line(meshkit::Severity::Info).noquote()
                    << QStringLiteral(
                           "[Mesh][terrain] break lines ranked: kept %1 of %2 (smallest integrated step %3) in %4 ms")
                           .arg(stats[1])
                           .arg(stats[0])
                           .arg(stats[2])
                           .arg(rankClock.elapsed());
                return kept;
            };
            const bool breaklinesCached =
                cacheBreaklines && cache.loadBreaklines(breaklineKey, &cachedLines);
            if (breaklinesCached) {
                g.setTerrainBreaklines(rankLines(cachedLines.lines));
                sizeOptions.steps = g.previewTerrainBreaklines();
                reporter.line(meshkit::Severity::Info)
                    << "[Mesh][cache] terrain break lines HIT:" << cachedLines.lines.size()
                    << "| median length (px)" << cachedLines.medianLength
                    << "| dropped (reprojection)" << cachedLines.dropped
                    << (cachedLines.skipped ? "| SKIPPED: DEM window over the pixel cap" : "");
                stageMark("terrain size field");
            } else {
                stageClock.restart();
                const bool built = terrainField.buildFromFile(
                    in.dtmPath, 1, dx0, dy0, dx1, dy1, tso, [&](double f) -> bool {
                        progress(
                            30 + qBound(0, int(f * 6.0), 6),
                            QObject::tr("Measuring terrain roughness… %1%").arg(int(f * 100.0)));
                        return !promise.isCanceled();
                    });
                stageMark("terrain size field");
                if (promise.isCanceled()) {
                    fail(QObject::tr("Canceled."));
                    return;
                }
                if (!built) {
                    fail(QObject::tr("Terrain size field failed: %1").arg(terrainField.errorMsg()));
                    return;
                }
                reporter.line(meshkit::Severity::Info)
                    << "[Mesh][terrain] size field" << terrainField.outCols() << "x"
                    << terrainField.outRows() << "| levels" << terrainField.levelsUsed()
                    << "| tolerance (DEM units)" << tso.tolerance << "| unit scale" << unitScale;
                {
                    // Window pixels → DEM CRS → mesh CRS. A chain with any point
                    // that fails reprojection is dropped whole (a gap would be
                    // bridged by a straight segment).
                    const QVector<QVector<QPointF>> chains = breaklines.finish();
                    if (!breaklines.errorMsg().isEmpty()) {
                        fail(breaklines.errorMsg());
                        return;
                    }
                    QVector<QVector<QPointF>> lines;
                    lines.reserve(chains.size());
                    qsizetype dropped = 0;
                    for (const QVector<QPointF> &chain : chains) {
                        QVector<double> xs(chain.size()), ys(chain.size());
                        for (int k = 0; k < chain.size(); ++k) {
                            const QPointF geo =
                                terrainField.windowPixelToGeo(chain[k].x(), chain[k].y());
                            xs[k] = geo.x();
                            ys[k] = geo.y();
                        }
                        if (transformChecked(dtmToMesh, xs.size(), xs.data(), ys.data()) > 0) {
                            ++dropped;
                            continue;
                        }
                        QVector<QPointF> line(chain.size());
                        for (int k = 0; k < chain.size(); ++k)
                            line[k] = QPointF(xs[k], ys[k]);
                        lines.append(std::move(line));
                    }
                    g.setTerrainBreaklines(rankLines(lines));
                    // The lines the generator will keep become mesh edges: the size
                    // field must not refine around their steps
                    // (MESH_TRIANGLE_ENGINE_PLAN D13). Lines it drops keep theirs.
                    sizeOptions.steps = g.previewTerrainBreaklines();
                    QVector<int> lengths;
                    lengths.reserve(chains.size());
                    for (const auto &c : chains)
                        lengths.append(int(c.size()));
                    std::sort(lengths.begin(), lengths.end());
                    const int medianLength = lengths.isEmpty() ? 0 : lengths[lengths.size() / 2];
                    reporter.line(meshkit::Severity::Info)
                        << "[Mesh][terrain] break lines extracted" << lines.size()
                        << "| median length (px)" << medianLength << "| dropped (reprojection)"
                        << dropped
                        << (breaklines.skipped() ? "| SKIPPED: DEM window over the pixel cap" : "");
                    if (cacheBreaklines && !promise.isCanceled() &&
                        cache.storeBreaklines(breaklineKey,
                                              {lines, medianLength, dropped, breaklines.skipped()}))
                        reporter.line(meshkit::Severity::Info)
                            << "[Mesh][cache] terrain break lines stored";
                    // Many short chains = the tolerance is inside the DEM's noise
                    // (SRTM stores whole meters: anything under ~3 m traces noise).
                    if (lines.size() > 500 && medianLength < 10)
                        reporter.line(meshkit::Severity::Warning)
                            << "[Mesh][terrain]" << lines.size() << "short break lines (median"
                            << medianLength << "px): the terrain tolerance" << in.terrainTolerance
                            << "looks smaller than the DEM's noise — the mesh will follow noise.";
                }
            }
            if (!useAdaptiveTerrain && in.terrainTolerance > 0)
                /**
                 * @brief Sample a conservative local terrain size in mesh XY units. Arguments `x`,
                 * `y`: query coordinates in mesh CRS. Returns: DEM size times local CRS unitScale,
                 * or zero when the optional transform reports failure. Captured terrain
                 * field/transform remain worker-local and must outlive generator callbacks.
                 */
                sizeOptions.terrainSizeAt = [&terrainField, meshToDTM, unitScale](double x,
                                                                                  double y) {
                    double gx = x, gy = y;
                    if (meshToDTM && !meshToDTM->Transform(1, &gx, &gy))
                        return 0.0;
                    return terrainField.sizeAtGeo(gx, gy) * unitScale;
                };
        }
    } else if (useDTM) {
        qCDebug(lcMeshPerf) << "[Mesh] domain bbox invalid — skipping the terrain size field";
    }

    // ── Generate ────────────────────────────────────────────────────
    progress(40, QObject::tr("Generating mesh…"));
    if (promise.isCanceled()) {
        fail(QObject::tr("Canceled."));
        return;
    }

    // Graded size field (V2 plan Track B).  Keeps the uniform cap AT the
    // constrained features and lets the permitted area grow with distance at
    // the user's Lipschitz slope — strictly fewer cells than the uniform cap,
    // with the slope itself the smooth-transition guarantee.  Built from the
    // CONDITIONED geometry so the field grades away from what the mesher will
    // actually see.  Must outlive generate(): the hook samples it per
    // candidate triangle.
    mesh::SizeField sizeField;
    bool useGrading = false;
    if (sizeOptions.nearSize > 0.0 && sizeOptions.gradation > 0.0) {
        QRectF bbox;
        for (const QPolygonF &d : std::as_const(in.domains))
            bbox = bbox.isValid() ? bbox.united(d.boundingRect()) : d.boundingRect();

        // Seeds: constraint segments, valid hole rings, tagged (SWMM node)
        // Steiner points.  The outer domain ring is deliberately not a seed
        // (see sizefield.h).
        QVector<QVector<QPointF>> ringSeeds;
        ringSeeds.reserve(bprep.holeRings.size());
        for (int k = 0; k < bprep.holeRings.size(); ++k)
            if (k < bprep.holeValid.size() && bprep.holeValid[k])
                ringSeeds.append(bprep.holeRings[k]);
        // Structured patch boundaries seed too (TRI_QUAD_MESHING_PLAN §3.2):
        // the stitch keeps the near-feature cap instead of grading up to
        // whatever the surrounding features permit, which is what fans
        // slivers against the patch's boundary nodes.
        for (const mesh::PatchMesh &pm : std::as_const(in.patches))
            for (const auto &seg : pm.boundarySegments)
                if (seg.first >= 0 && seg.first < pm.xy.size() && seg.second >= 0 &&
                    seg.second < pm.xy.size())
                    ringSeeds.append({pm.xy[seg.first], pm.xy[seg.second]});
        // Quad region rings seed for the same reason (QUAD_MESHING_REDESIGN
        // §6.1): the triangles outside a region grade away from the region's
        // spacing instead of jumping.  Per edge, wrap edge included — the
        // size field treats a ring as an open path.
        for (const mesh::QuadRegion &qr : std::as_const(quadRegions)) {
            const int n = qr.ring.size();
            for (int i = 0; i < n; ++i) {
                const QPointF &a = qr.ring[i], &b = qr.ring[(i + 1) % n];
                if (a != b)
                    ringSeeds.append({a, b});
            }
        }

        useGrading = sizeField.build(
            bbox, in.refineAtFeatures ? in.constraintSegs : QVector<mesh::ConstraintSegment>{},
            in.refineAtFeatures ? ringSeeds : QVector<QVector<QPointF>>{},
            in.refineAtFeatures ? in.steinerPoints : QVector<mesh::SteinerPoint>{}, sizeOptions);
        if (useGrading) {
            reporter.line(meshkit::Severity::Info)
                << "[Mesh][grading] size field" << sizeField.cols() << "x" << sizeField.rows()
                << "at pitch" << sizeField.pitch() << "| near size" << sizeOptions.nearSize
                << "| gradation" << sizeOptions.gradation << "| max size" << sizeOptions.maxSize
                << "| terrain" << (useTerrainField ? "on" : "off");
        } else {
            fail(QObject::tr("Could not construct the requested size field."));
            return;
        }
    }
    if (in.sizePreviewOnly) {
        PResult preview;
        preview.ok = true;
        preview.sizePreviewOnly = true;
        preview.status = meshkit::RunStatus::Complete;
        QVector<QPolygonF> rings = in.domains;
        QRectF box;
        for (const QPolygonF &d : std::as_const(in.domains))
            box = box.isValid() ? box.united(d.boundingRect()) : d.boundingRect();
        for (int k = 0; k < bprep.holeRings.size(); ++k)
            if (k < bprep.holeValid.size() && bprep.holeValid[k])
                rings.append(QPolygonF(bprep.holeRings[k]));
        const double uniform = in.cellSize > 0 ? in.cellSize : in.maximumCellSize;
        if (!useGrading && !(uniform > 0)) {
            fail(QObject::tr("No cell size applies inside the mesh area (no largest cell and no "
                             "refined features), so the cells follow the boundary and the terrain."));
            return;
        }
        progress(60, QObject::tr("Measuring cell sizes…"));
        double raw = 0;
        if (!previewSizes(
                rings, box, useGrading ? sizeField.pitch() : std::max(box.width(), box.height()) / 1024,
                [&](double x, double y) { return useGrading ? sizeField.sizeAt(x, y) : uniform; },
                20000, [&] { return promise.isCanceled(); }, &preview.sizeSquares,
                &preview.sizeSquareSizes, &raw)) {
            fail(QObject::tr("Canceled."));
            return;
        }
        // Input edges shorter than the size there: refinement grades out from each, adding about
        // (1 - s/h) / (kEq * gradation) cells per meshed side for a vertex at spacing s.
        const double grade = std::max(sizeOptions.gradation, 0.25);
        double edgeCells = 0;
        qint64 inputVertices = 0;
        const auto addPath = [&](QVector<QPointF> path, bool closed, int sides) {
            if (path.size() > 2 && path.first() == path.last()) {
                path.removeLast();
                closed = true;
            }
            const int n = int(path.size());
            for (int k = 0; k < n && n > 1; ++k) {
                double s = std::numeric_limits<double>::infinity();
                if (closed || k > 0)
                    s = std::min(s, QLineF(path[k], path[(k + n - 1) % n]).length());
                if (closed || k < n - 1)
                    s = std::min(s, QLineF(path[k], path[(k + 1) % n]).length());
                const double h = useGrading ? sizeField.sizeAt(path[k].x(), path[k].y()) : uniform;
                ++inputVertices;
                if (s > 0 && std::isfinite(h) && h > s)
                    edgeCells += sides * (1 - s / h) / (0.4330127018922193 * grade);
            }
        };
        for (const auto &segment : std::as_const(in.constraintSegs))
            addPath(segment.path, false, 2);
        for (int k = 0; k < bprep.holeRings.size(); ++k)
            if (k < bprep.holeValid.size() && bprep.holeValid[k])
                addPath(bprep.holeRings[k], true, 1);
        for (const QPolygonF &d : std::as_const(in.domains))
            addPath(d, true, 1);
        for (const mesh::QuadRegion &region : std::as_const(quadRegions))
            addPath(region.ring, true, 1);
        preview.estimatedCells =
            raw * (in.genOpts.verifiedSizing ? kVerifiedCellsPerTarget : kLegacyCellsPerTarget) +
            edgeCells;
        preview.metrics["sizePreview"] = QJsonObject{{"fieldCells", raw},
                                                     {"edgeCells", edgeCells},
                                                     {"inputVertices", inputVertices}};
        preview.summary = QObject::tr("Size preview ready. No mesh was generated or replaced.");
        progress(100, preview.summary);
        reporter.complete(preview.status, preview.summary);
        promise.addResult(std::move(preview));
        return;
    }
    int generationPass = 1;
    // Cancellation and progress ride on the hook; the graded field is the
    // size function (it folds in the floor and the coarsening cap).
    const bool scaledTerrainTolerance=in.terrainTolerancePolicy.mode==mesh::TerrainToleranceMode::TargetSize;
    if(!in.terrainTolerancePolicy.valid() || (scaledTerrainTolerance && (!useAdaptiveTerrain || !in.genOpts.verifiedSizing))) {
        fail(QObject::tr("Size-weighted terrain tolerance requires adaptive terrain, a selected DEM and verified sizing."));return;
    }
    auto toleranceForBox=[&](const QRectF &box) {
        if(!scaledTerrainTolerance)return in.terrainTolerance;
        const double target=useGrading?sizeField.minimumTerrainSizeInBox(box):in.maximumCellSize;
        return in.terrainTolerancePolicy.tolerance(in.terrainTolerance,target);
    };
    if(scaledTerrainTolerance && !std::isfinite(toleranceForBox(QRectF(QPointF(bx0,by0),QPointF(bx1,by1))))) {
        fail(QObject::tr("The resolved terrain tolerance floor/cap or prescribed target field is invalid."));return;
    }
    if(scaledTerrainTolerance)reporter.line(meshkit::Severity::Info)<<"[Mesh][terrain] linear target-size tolerance; reference size"<<in.terrainTolerancePolicy.referenceSize
        <<"reference tolerance"<<in.terrainTolerance<<"floor"<<in.terrainTolerancePolicy.minimumTolerance
        <<"cap"<<(in.terrainTolerancePolicy.maximumTolerance>0?in.terrainTolerancePolicy.maximumTolerance:in.terrainTolerance);
    auto footprintBox=[](const QPointF *xy,int count) {
        double x0=xy[0].x(),x1=x0,y0=xy[0].y(),y1=y0;
        for(int k=1;k<count;++k){x0=std::min(x0,xy[k].x());x1=std::max(x1,xy[k].x());y0=std::min(y0,xy[k].y());y1=std::max(y1,xy[k].y());}
        return QRectF(QPointF(x0,y0),QPointF(x1,y1));
    };
    /**
     * @brief Resolve a terrain elevation with prescribed/flatten overrides: the composite the
     * adaptive refinement hook and the hierarchical refinement's midpoints both read.
     * Arguments `x`, `y`: finite mesh XY coordinates. Returns: output vertical-unit
     * terrain/cached/model rim elevation; missing reference coverage is recorded by
     * quantized key even when an override provides a value. Flattening lowers higher
     * terrain to a nearby rim but does not raise finite terrain.
     */
    auto terrainElevationAt = [&](double x, double y) {
        const auto key = keyOf(x, y);
        const double terrainZ = terrainReference.sampleAt(x, y);
        // Keep source coverage even when a rim value or the later
        // coverage fill supplies a finite model elevation here.
        if (!std::isfinite(terrainZ))
            missingTerrainVertices.insert(key);
        const auto it = elevCache.constFind(key);
        if (it != elevCache.constEnd())
            return modelUnitKeys.contains(key) ? *it : *it * in.zConversionFactor;
        // The flatten radius lowers terrain to a nearby rim, never raises it.
        const double flat = flattenZ(x, y);
        return std::isfinite(flat) && (!std::isfinite(terrainZ) || terrainZ > flat)
                   ? flat
                   : terrainZ;
    };
    {
        mesh::RefineHook hook;
        /**
         * @brief Expose promise cancellation to refinement. Takes no arguments. Returns: current
         * cancellation flag; generator decides safe stopping checkpoints.
         */
        hook.isCancelled = [&promise] { return promise.isCanceled(); };
        hook.onDiagnostic = [&](const QString &message) {
            reporter.diagnostic(meshkit::Severity::Info, message, "geometry");
        };
        /**
         * @brief Publish refinement cell-count status. Argument `cells`: current generated/refined
         * count printed at the fixed 45-percent stage. Returns: no value; does not change
         * generation bounds.
         */
        hook.onDetailedProgress = [&](const mesh::GenerationProgress &state) {
            QString stage;
            using Stage = mesh::GenerationProgress::Stage;
            switch (state.stage) {
            case Stage::Refining:
                stage = QObject::tr("Size and shape refinement");
                break;
            case Stage::Smoothing:
                stage = QObject::tr("Smoothing");
                break;
            case Stage::Terrain:
                stage = QObject::tr("Terrain refinement");
                break;
            case Stage::Coarsening:
                stage = QObject::tr("Coarsening");
                break;
            case Stage::Verifying:
                stage = QObject::tr("Terrain verification");
                break;
            }
            stage = QObject::tr("Pass %1: %2").arg(generationPass).arg(stage);
            meshkit::Counts counts;
            counts.workingVertices = state.workingVertices;
            counts.triangles = state.triangles;
            counts.quads = state.quads;
            counts.inserted = state.inserted;
            counts.removed = state.removed;
            const QString message =
                QObject::tr(
                    "%1 — %2 cells (%3 triangles, %4 quads); %5 working vertices; %6 inserted, %7 removed")
                    .arg(stage)
                    .arg(counts.cells())
                    .arg(counts.triangles)
                    .arg(counts.quads)
                    .arg(counts.workingVertices)
                    .arg(counts.inserted)
                    .arg(counts.removed);
            overallProgress = std::max(overallProgress, generationPass == 1 ? 45 : 65);
            promise.setProgressValueAndText(overallProgress, message);
            reporter.progress(overallProgress, message, stage, counts);
        };
        if (useGrading && sizeField.hasSizeBound()) {
            /**
             * @brief Resolve graded area cap. Arguments `x`, `y`: mesh-CRS location. Returns:
             * worker-local size-field target area in squared mesh units; bound field must outlive
             * generation.
             */
            hook.targetAreaAt = [&sizeField](double x, double y) {
                return sizeField.targetAreaAt(x, y);
            };
        }
        // Ground elevation for the street / ditch trough test (DEM units —
        // only compared with itself).
        if (useDTM)
            /**
             * @brief Sample terrain for street/ditch shape checks. Arguments `x`, `y`: mesh XY
             * coordinates, optionally transformed to DEM CRS. Returns: raw DEM vertical-unit
             * elevation, or NaN when transformation fails; no zConversionFactor is applied here.
             */
            hook.elevationAt = [&thinner, meshToDTM](double x, double y) {
                double gx = x, gy = y;
                if (meshToDTM && !meshToDTM->Transform(1, &gx, &gy))
                    return std::numeric_limits<double>::quiet_NaN();
                return thinner.sampleAt(gx, gy);
            };
        if (useAdaptiveTerrain) {
            hook.terrainTolerance = in.terrainTolerance;
            if(scaledTerrainTolerance)hook.terrainToleranceForFootprint=toleranceForBox;
            // Adaptive terrain spends the cell budget worst error first.
            hook.terrainWorstFirst = useAdaptiveTerrain;
            // The final terrain verification below measures every cell of the
            // assembled mesh; a second exact pass inside refinement read the
            // whole DEM again for statistics it then overwrites.
            hook.terrainFinalCheck = !useAdaptiveTerrain;
            hook.terrainElevationAt = terrainElevationAt;
            /**
             * @brief Bound candidate triangle terrain error. Argument `xy`: required array of three
             * mesh XY vertices. Argument `z`: matching three output-unit elevations. Returns:
             * certified reference upper error bound or NaN when coverage is missing/invalid;
             * borrowed arrays are consumed synchronously.
             */
            hook.terrainErrorBound = [&](const QPointF *xy, const double *z) {
                for (int k = 0; k < 3; ++k)
                    if (missingTerrainVertices.contains(keyOf(xy[k].x(), xy[k].y())))
                        return std::numeric_limits<double>::quiet_NaN();
                const auto q = terrainReference.queryTriangle(xy, z, toleranceForBox(footprintBox(xy,3)));
                return q.valid && q.noDataSamples == 0 ? q.upperBound
                                                       : std::numeric_limits<double>::quiet_NaN();
            };
            /**
             * @brief Locate worst adaptive terrain discrepancy. Argument `xy`: required three mesh
             * XY vertices. Argument `z`: matching elevations in output units. Argument `out`:
             * required writable worst-point destination. Returns: measured maximum error for a
             * valid query, otherwise zero; writes query point even for an invalid result. Captures
             * remain valid only through generation.
             */
            if (in.genOpts.slopeMatchDegrees > 0)
                hook.terrainSlope = [&](const QPointF *xy, const double *z) {
                    for (int k = 0; k < 3; ++k)
                        if (missingTerrainVertices.contains(keyOf(xy[k].x(), xy[k].y())))
                            return std::numeric_limits<double>::quiet_NaN();
                    return terrainReference.slopeAngle(xy, z, in.genOpts.normalVerticalToXY,
                                                       in.genOpts.slopeMatchDegrees);
                };
            hook.terrainError = [&](const QPointF *xy, const double *z, QPointF *out) {
                auto q = useAdaptiveTerrain
                             ? terrainReference.queryWorst(xy, z, toleranceForBox(footprintBox(xy,3)))
                             : mesh::TerrainErrorField::Query{};
                double error = q.valid ? q.maxError : 0;
                *out = q.point;
                return error;
            };
        }
        if(in.genOpts.verifiedSizing)
            hook.footprintMaximumSize=[&](const QRectF &box) {
                double bound=useGrading ? sizeField.minimumSizeInBox(box) : 0;
                if(in.maximumCellSize>0) bound=bound>0?std::min(bound,in.maximumCellSize):in.maximumCellSize;
                // The graded field already holds the size zones; without it, cap here (this
                // hook replaces the generator's own zone test). Holes are not subtracted, so
                // this errs small.
                if(!useGrading)
                    for(const SizeZone &zone:std::as_const(sizeZones))
                        if(zone.ring.boundingRect().intersects(box) &&
                           zone.ring.intersects(QPolygonF(box)))
                            bound=bound>0?std::min(bound,zone.size):zone.size;
                return bound;
            };
        g.setRefineHook(hook);
    }

    int plannedOpenCandidates=0;
    if(in.genOpts.unifiedCellPlanning && in.quadMode==2 && useGrading && sizeField.hasSizeBound()) {
        progress(40,QObject::tr("Planning open-area patches from requested sizes…"));
        QRectF bounds;QVector<QVector<QPointF>> blockers;
        for(const auto &ring:in.domains){bounds=bounds.isValid()?bounds.united(ring.boundingRect()):ring.boundingRect();auto path=QVector<QPointF>(ring);if(!path.isEmpty())path.append(path.first());blockers.append(path);}
        for(const auto &ring:bprep.holeRings){auto path=ring;if(!path.isEmpty())path.append(path.first());blockers.append(path);}
        for(const auto &line:in.constraintSegs)blockers.append(line.path);
        for(const auto &region:quadRegions){auto path=QVector<QPointF>(region.ring);if(!path.isEmpty())path.append(path.first());blockers.append(path);}
        for(const auto &patch:in.patches){auto path=QVector<QPointF>(mesh::orderedPatchBoundary(patch));if(!path.isEmpty())path.append(path.first());blockers.append(path);}
        for(const auto &point:in.steinerPoints)blockers.append({point.xy,point.xy});
        for(const auto &line:g.previewTerrainBreaklines())blockers.append(line);
        const double pitch=std::max(4*in.minCellSize,std::max(bounds.width(),bounds.height())/512);
        const auto grid=mesh::quadBlockGridFromField(bounds,pitch,[&](const QRectF &box){return sizeField.minimumSizeInBox(box);},blockers,[&]{return promise.isCanceled();});
        if(promise.isCanceled()){fail(QObject::tr("Canceled."));return;}
        if(!grid.isValid()){fail(QObject::tr("The requested automatic patch planning grid could not be built within its limits."));return;}
        mesh::QuadBlockOptions blocks;blocks.minSpacing=.5*in.minCellSize;blocks.maxBlocks=4096;
        const auto candidates=mesh::placeQuadBlocks(grid,blocks);
        for(auto candidate:candidates){candidate.automaticCandidate=true;candidate.isBackground=true;g.addQuadRegion(candidate);}
        plannedOpenCandidates=candidates.size();
        reporter.line(meshkit::Severity::Info)<<"[Mesh][planning]"<<plannedOpenCandidates<<"automatic candidate blocks from the size field; no triangle pilot pass";
    }
    stageClock.restart();
    mesh::MeshResult result = g.generate();
    mesh::GenerationStats generationStats = g.stats();
    double coarseningSeconds = generationStats.coarsenSeconds;
    stageMark("generate()");
    // Open-area quad blocks (MESH_REGIONAL_TRIQUAD_PLAN phases 2-3): placed
    // where the cells just generated are nearly uniform and no feature runs,
    // then embedded as mapped quad regions in a second pass. The generator
    // checks every block; one that does not fit stays triangles, and a failed
    // second pass keeps the triangle mesh.
    int openBlocks = 0, openBlockQuads = 0;
    if (result.ok && in.quadMode == 2 && !in.genOpts.unifiedCellPlanning && !promise.isCanceled()) {
        progress(65, QObject::tr("Placing open-area quad blocks…"));
        QVector<QVector<QPointF>> blockers;
        for (const auto &ring : std::as_const(in.domains)) {
            QVector<QPointF> r(ring.begin(), ring.end());
            if (!r.isEmpty())
                r.append(r.first());
            blockers.append(r);
        }
        for (const auto &ring : std::as_const(bprep.holeRings)) {
            QVector<QPointF> r(ring);
            if (!r.isEmpty())
                r.append(r.first());
            blockers.append(r);
        }
        for (const auto &cs : std::as_const(in.constraintSegs))
            blockers.append(cs.path);
        for (const auto &line : g.acceptedTerrainBreaklines())
            blockers.append(line);
        for (const auto &sp : std::as_const(in.steinerPoints))
            blockers.append({sp.xy, sp.xy});
        QRectF extent;
        for (const auto &ring : std::as_const(in.domains))
            extent = extent.united(ring.boundingRect());
        const double minCell = in.minCellSize > 0.0 ? in.minCellSize : 0.25 * in.cellSize;
        const double pitch =
            std::max(4.0 * minCell, std::max(extent.width(), extent.height()) / 3000.0);
        const mesh::QuadBlockGrid grid = mesh::quadBlockGridFromMesh(result, pitch, blockers);
        mesh::QuadBlockOptions blockOptions;
        blockOptions.minSpacing = 2.0 * minCell;
        auto blocks = mesh::placeQuadBlocks(grid, blockOptions);
        // Under verified sizes a size zone is a maximum. Block spacings come in steps of the
        // band ratio, so a block in a zone can be coarser than the zone: it stays triangles.
        if (in.genOpts.verifiedSizing && !sizeZones.isEmpty()) {
            const qsizetype placed = blocks.size();
            blocks.removeIf([&](const mesh::QuadRegion &block) {
                for (const SizeZone &zone : std::as_const(sizeZones))
                    if (block.spacing > zone.size && zone.ring.intersects(block.ring))
                        return true;
                return false;
            });
            if (blocks.size() < placed)
                reporter.line(meshkit::Severity::Info)
                    << "[Mesh][zones]" << placed - blocks.size()
                    << "open quad block(s) coarser than a size zone they meet stay triangles";
        }
        stageMark("open quad block placement");
        if (!blocks.isEmpty()) {
            const int quadsBefore = result.quadCount();
            for (const auto &b : blocks)
                g.addQuadRegion(b);
            generationPass = 2;
            mesh::MeshResult withBlocks = g.generate();
            coarseningSeconds += g.stats().coarsenSeconds;
            stageMark("generate() with open blocks");
            if (withBlocks.ok && !promise.isCanceled()) {
                result = std::move(withBlocks);
                generationStats = g.stats();
                openBlockQuads = result.quadCount() - quadsBefore;
                for (int i = quadRegions.size(); i < g.quadRegionReports().size(); ++i)
                    openBlocks += g.quadRegionReports()[i].resolved == mesh::QuadRegionMode::Mapped;
            } else if (!withBlocks.ok) {
                reporter.line(meshkit::Severity::Warning).noquote()
                    << "[Mesh][quad] open blocks dropped:" << withBlocks.errorMsg;
            }
        }
        reporter.line(meshkit::Severity::Info).noquote()
            << QStringLiteral(
                   "[Mesh][quad] open blocks: %1 placed, %2 embedded, %3 quads (grid %4 x %5 at %6)")
                   .arg(blocks.size())
                   .arg(openBlocks)
                   .arg(openBlockQuads)
                   .arg(grid.cols)
                   .arg(grid.rows)
                   .arg(pitch);
    }
    generationStats.coarsenSeconds = coarseningSeconds;
    if(in.genOpts.unifiedCellPlanning){
        for(int i=quadRegions.size();i<g.quadRegionReports().size();++i)openBlocks+=g.quadRegionReports()[i].resolved==mesh::QuadRegionMode::Mapped;
        int shown=0;
        for(const auto &decision:g.cellPlanDecisions()) {
            if(shown++>=100)break;
            const auto outcome=decision.disposition==mesh::PatchDisposition::Accepted?"quads accepted":
                decision.disposition==mesh::PatchDisposition::Repaired?"quads repaired":
                decision.disposition==mesh::PatchDisposition::RequiredFailure?"required quads refused":"triangles";
            reporter.line(meshkit::Severity::Info)<<"[Mesh][planning]"<<decision.source<<"required"<<decision.required
                <<outcome<<"cells"<<decision.cells<<"repair rounds"<<decision.repairRounds<<decision.reason;
        }
        if(g.cellPlanDecisions().size()>100)reporter.line(meshkit::Severity::Info)<<"[Mesh][planning] additional region decisions omitted from log:"<<g.cellPlanDecisions().size()-100;
        reporter.line(meshkit::Severity::Info)<<"[Mesh][planning] accepted region patches"<<generationStats.plannedPatches
            <<"repaired"<<generationStats.repairedPatches<<"triangle fallbacks"<<generationStats.triangleFallbacks
            <<"triangulation passes"<<generationStats.triangulationPasses;
    }
    if (!g.acceptedTerrainBreaklines().isEmpty())
        reporter.line(meshkit::Severity::Info) << "[Mesh][terrain] break lines kept as mesh edges"
                                               << g.acceptedTerrainBreaklines().size();
    {
        const mesh::GenerationStats &st = generationStats;
        reporter.line(meshkit::Severity::Info)
            << "[Mesh] quad strips: regions" << st.regionPatches << "| conduits" << st.conduitStrips
            << "| streets/ditches" << st.breaklineStrips << "| dropped" << st.stripsDropped
            << "| refinement added" << st.refineInserted << "vertices"
            << "| triangles under the angle bound (strip edges, close inputs)"
            << st.trianglesBelowAngle;
        if (st.terrainExemptCells > 0)
            reporter.line(meshkit::Severity::Info)
                << "[Mesh] channel cells not fitted to the terrain" << st.terrainExemptCells;
        if (st.refineCapped)
            reporter.line(meshkit::Severity::Warning)
                << "[Mesh] refinement hit its safety cap — some triangles miss the size or angle bound.";
        reporter.line(meshkit::Severity::Info)
            << "[Mesh][refinement] size" << st.sizeInserted << "| quality" << st.qualityInserted
            << "| terrain" << st.terrainInserted << "| segment splits" << st.segmentSplits;
    }
    if (promise.isCanceled()) {
        if (meshToDTM)
            OGRCoordinateTransformation::DestroyCT(meshToDTM);
        if (dtmToMesh)
            OGRCoordinateTransformation::DestroyCT(dtmToMesh);
        fail(QObject::tr("Canceled."));
        return;
    }
    if (!result.ok) {
        if (meshToDTM)
            OGRCoordinateTransformation::DestroyCT(meshToDTM);
        if (dtmToMesh)
            OGRCoordinateTransformation::DestroyCT(dtmToMesh);
        fail(QObject::tr("Mesh generation: %1").arg(result.errorMsg));
        return;
    }

    // ── Quad region reports ──────────────────────────────────────────
    QStringList alignmentWarnings;
    for (const mesh::QuadRegionReport &rep : g.quadRegionReports()) {
        if(in.genOpts.unifiedCellPlanning)break; // Bounded decisions and complete totals above.
        if (rep.index >= quadRegions.size())
            break; // open blocks are summarized above
        reporter.line(meshkit::Severity::Info).nospace()
            << "[Mesh][quad] region " << rep.index << (rep.accepted ? " accepted" : " skipped")
            << (rep.resolved == mesh::QuadRegionMode::Mapped ? " | quads" : " | triangles")
            << " | h " << rep.spacing
            << (rep.message.isEmpty() ? QString() : QStringLiteral(" | ") + rep.message);
        if (!rep.accepted)
            reporter.line(meshkit::Severity::Warning)
                << "[Mesh] Skipped quad region" << rep.index << "—" << rep.message;
    }

    // ── Hilbert renumbering — locality for the engine's explicit marcher ──
    // Pure permutation applied before any index-keyed consumer.  Elevation
    // fill and node mapping are coordinate-keyed; the coupling map is
    // marker-keyed (both permutation-safe).  The engine's cell/vertex index is
    // the file line order, so a well-ordered file benefits the marcher with
    // zero engine changes (meshreorder.h).
    stageClock.restart();
    const double spreadBefore = mesh::meanVertexIndexSpread(result);
    mesh::reorderMeshHilbert(&result);
    const double spreadAfter = mesh::meanVertexIndexSpread(result);
    stageMark("Hilbert reorder");
    reporter.line(meshkit::Severity::Info).nospace()
        << "[Mesh] Hilbert reorder: mean vertex-index spread " << spreadBefore << " -> "
        << spreadAfter << " (" << result.triangles.size() << " tris)";

    // ── Elevation fill for all mesh vertices ─────────────────────────
    // Vertices that were PSLG Steiner points (features + terrain) already
    // have their exact z in elevCache.  Only mesher-inserted refinement
    // vertices need a fresh value — either by DTM sample (preferred) or
    // by inverse-distance interpolation from the seed points.
    //
    // zInModelUnits marks vertices whose z is already in model/mesh units
    // (rim, feature Z, flattened terrain, or IDW from rim seeds) so they are
    // excluded from the raster-unit zConversionFactor multiply below.
    //
    // Quad regions (plan D7): Free-region smoothing already ran inside
    // generate(), so every vertex xy here is final and the z sampled below
    // is the one the mesh keeps — nothing to re-sample after this step.
    progress(70, useDTM ? QObject::tr("Sampling DTM elevations…")
                        : QObject::tr("Interpolating elevations from junction rims…"));
    if (promise.isCanceled()) {
        fail(QObject::tr("Canceled."));
        return;
    }

    QVector<bool> zInModelUnits(result.vertices.size(), useAdaptiveTerrain);

    if (useDTM && !useAdaptiveTerrain) {
        const int nv = result.vertices.size();

        // Pass 1 — resolve elevCache hits (PSLG Steiner vertices); collect
        // the misses (mesher-inserted refinement vertices) for batching.
        QVector<int> missIdx;
        QVector<double> missX, missY;
        for (int i = 0; i < nv; ++i) {
            const double vx = result.vertices[i].xy.x();
            const double vy = result.vertices[i].xy.y();

            const auto key = keyOf(vx, vy);
            const auto it = elevCache.constFind(key);
            if (it != elevCache.constEnd()) {
                result.vertices[i].z = it.value();
                zInModelUnits[i] = modelUnitKeys.contains(key);
                continue;
            }
            missIdx.append(i);
            missX.append(vx);
            missY.append(vy);
        }

        // Pass 2 — one batched CRS transform + banded DTM read per chunk
        // (was a Transform(1,…) + 2×2 RasterIO per miss).  Chunking keeps
        // cancellation responsive on multi-million-vertex meshes.
        stageClock.restart();
        constexpr qsizetype kElevChunk = 2'000'000;
        for (qsizetype base = 0; base < missIdx.size(); base += kElevChunk) {
            if (promise.isCanceled()) {
                if (meshToDTM)
                    OGRCoordinateTransformation::DestroyCT(meshToDTM);
                if (dtmToMesh)
                    OGRCoordinateTransformation::DestroyCT(dtmToMesh);
                fail(QObject::tr("Canceled."));
                return;
            }
            const qsizetype cn = std::min(kElevChunk, missIdx.size() - base);
            // A vertex PROJ cannot convert becomes NaN, sampleMany() answers
            // NaN, and the DEM-coverage fill below interpolates it from its
            // neighbors — same treatment as a NoData hole, which is the right
            // outcome. Logged so a wholesale CRS failure is distinguishable
            // from genuine DEM gaps.
            const qsizetype nFail =
                transformChecked(meshToDTM, cn, missX.data() + base, missY.data() + base);
            if (nFail > 0)
                reporter.line(meshkit::Severity::Warning)
                    << "[Mesh]" << nFail << "of" << cn
                    << "mesh vertices failed mesh->DTM reprojection;"
                    << "their elevations come from the coverage fill";
            QVector<QPointF> q;
            q.reserve(cn);
            for (qsizetype k = 0; k < cn; ++k)
                q.append(QPointF(missX[base + k], missY[base + k]));
            QVector<double> zs;
            thinner.sampleMany(q, &zs);

            for (qsizetype k = 0; k < cn; ++k) {
                const int i = missIdx[base + k];
                result.vertices[i].z = zs[k]; // raster units

                // Refinement vertices near a rim node flatten to its rim z.
                const double fz = flattenZ(result.vertices[i].xy.x(), result.vertices[i].xy.y());
                // Only where the terrain stands above the rim (model units).
                if (std::isfinite(fz) &&
                    (!std::isfinite(zs[k]) || zs[k] * in.zConversionFactor > fz)) {
                    result.vertices[i].z = fz;
                    zInModelUnits[i] = true;
                }
            }
        }
        stageMark("elevation fill (batched DTM sampling)");
        qCDebug(lcMeshPerf) << "[Mesh] elevation fill:" << nv << "vertices," << missIdx.size()
                            << "DTM-sampled misses";
    } else if (!useDTM) {
        // No DTM: interpolate vertex z from the scattered seeds (junction rims
        // + 3D feature Z).  Two methods, user-selectable:
        //   IDW              — Shepard's method with configurable power p
        //                      (w = 1/d^p); exactly honors seeds.
        //   Natural neighbor — Sibson / Laplace; smoother, no bullseyes.
        //                      Defined only inside the seed convex hull, so it
        //                      falls back to IDW outside the hull / on failure.
        if (seedXY.isEmpty()) {
            fail(QObject::tr("No DTM and no junctions with rim elevations inside the "
                             "meshing domain — cannot interpolate vertex elevations.\n"
                             "Either add a DTM or include at least one junction in "
                             "the domain."));
            return;
        }

        const double pw = in.idwPower; // configurable Shepard exponent

        // Build the natural-neighbor interpolator once (fewer than 3 unique
        // seeds or collinear seeds → nnReady stays false → IDW for everything).
        mesh::NaturalNeighbourInterpolator nn;
        bool nnReady = false;
        if (in.elevInterpMethod == MeshGenerationDialog::ElevInterpMethod::NaturalNeighbour) {
            nn.setVariant(in.nnVariant == MeshGenerationDialog::NNVariant::Sibson
                              ? mesh::NaturalNeighbourInterpolator::Variant::Sibson
                              : mesh::NaturalNeighbourInterpolator::Variant::Laplace);
            QString nnErr;
            nnReady = nn.build(seedXY, seedZ, &nnErr);
            if (!nnReady)
                qCDebug(lcMeshPerf) << "[Mesh] natural neighbor unavailable, using IDW:" << nnErr;
        }

        const int nv = result.vertices.size();
        const int ns = seedXY.size();
        for (int i = 0; i < nv; ++i) {
            const double vx = result.vertices[i].xy.x();
            const double vy = result.vertices[i].xy.y();

            const auto key = keyOf(vx, vy);
            const auto it = elevCache.constFind(key);
            if (it != elevCache.constEnd()) {
                result.vertices[i].z = it.value();
                zInModelUnits[i] = modelUnitKeys.contains(key);
                continue;
            }

            double zval = 0.0;
            bool haveZ = false;

            // Natural neighbor (inside hull); NaN → fall through to IDW.
            if (nnReady) {
                const double zn = nn.interpolate(vx, vy);
                if (std::isfinite(zn)) {
                    zval = zn;
                    haveZ = true;
                }
            }

            if (!haveZ) {
                double wsum = 0.0, zsum = 0.0;
                bool exact = false;
                for (int s = 0; s < ns; ++s) {
                    const double dx = seedXY[s].x() - vx;
                    const double dy = seedXY[s].y() - vy;
                    const double d2 = dx * dx + dy * dy;
                    if (d2 < 1e-18) {
                        zval = seedZ[s];
                        exact = true;
                        break;
                    }
                    // power-p IDW: w = 1/d^p = 1/(d2)^(p/2).
                    const double w = 1.0 / std::pow(d2, pw * 0.5);
                    wsum += w;
                    zsum += w * seedZ[s];
                }
                if (!exact)
                    zval = (wsum > 0.0) ? (zsum / wsum) : 0.0;
            }

            result.vertices[i].z = zval;
            // Seeds are rim / feature elevations — model units.
            zInModelUnits[i] = true;

            // The flatten radius lowers the interpolated surface to a nearby rim, never raises it
            // (as the DTM branches do).
            const double fz = flattenZ(vx, vy);
            if (std::isfinite(fz) && (!std::isfinite(zval) || zval > fz))
                result.vertices[i].z = fz;

            if ((i & 0x3FFF) == 0 && promise.isCanceled()) {
                fail(QObject::tr("Canceled."));
                return;
            }
        }
    }

    if (meshToDTM)
        OGRCoordinateTransformation::DestroyCT(meshToDTM);
    if (dtmToMesh)
        OGRCoordinateTransformation::DestroyCT(dtmToMesh);

    // ── Vertical unit conversion ─────────────────────────────────────
    // Convert DTM-sampled Z values from the raster's native vertical unit to
    // the requested output vertical unit.  Rim, feature-Z, flattened, and IDW
    // values are already in model units (zInModelUnits) and must NOT be scaled.
    if (in.zConversionFactor != 1.0) {
        const int nv = result.vertices.size();
        for (int i = 0; i < nv; ++i) {
            if (!zInModelUnits[i] && std::isfinite(result.vertices[i].z))
                result.vertices[i].z *= in.zConversionFactor;
        }
    }

    // ── Fill vertices with no DEM coverage ───────────────────────────────
    // Mesher-inserted refinement vertices are re-sampled from the raster in
    // Pass 2 above, and sampleMany() returns NaN by contract for NoData, for
    // points outside the DEM footprint, and on a RasterIO failure. That NaN
    // used to be written straight into MeshVertex::z, from where it reached
    // the INP writer (a literal `nan` in [MESH_VERTICES]) and
    // swmm_2d_set_vertex_z(). A NaN bed elevation does not stay local: the
    // engine's h = eta - z turns every dependent cell NaN too.
    //
    // Fill from the vertices that DID resolve, propagating over the mesh's
    // own edges — each unresolved vertex takes the mean of its resolved
    // neighbors, sweeping until the front stops advancing. Same intent as
    // the no-DTM branch's interpolation, without its cost: seeding
    // NaturalNeighbourInterpolator with the covered set would trigger a
    // second Delaunay triangulation of up to millions of points, and IDW
    // would be O(uncovered x covered). The connectivity is already in hand,
    // so a sweep is O(triangles).
    //
    // Runs AFTER the vertical unit conversion so every z is in output units;
    // averaging earlier would mix raster-unit and model-unit values.
    {
        const int nv = result.vertices.size();
        QVector<int> pending;
        for (int i = 0; i < nv; ++i)
            if (!std::isfinite(result.vertices[i].z))
                pending.append(i);

        if (!pending.isEmpty()) {
            const qsizetype nUncovered = pending.size();
            progress(80, QObject::tr("Filling vertices with no DEM coverage…"));

            // CSR adjacency from the triangle list. Duplicates are left in
            // (a vertex shared by k triangles appears k times), which weights
            // each neighbor by the number of triangles it shares with the
            // center — an umbrella weighting, and cheaper than deduping.
            // Offsets are qsizetype: 6 x nTriangles overflows int at ~358 M
            // triangles. Vertex indices come pre-validated by MeshGenerator
            // (checked against the generated vertex count at copy-out), but
            // this is a heap WRITE on the nodata-only path, so guard anyway.
            // A quad (patch cell) contributes its four ring edges, not a
            // diagonal — the same neighborhood the engine's median dual uses.
            /**
             * @brief Check cell ring vertex indices before constructing adjacency. Argument `t`:
             * borrowed triangle/quad. Returns: true only when each declared ring index is in
             * [0,nv); no geometric validity/orientation test.
             */
            auto cellOk = [nv](const mesh::MeshTriangle &t) {
                const int n = t.vertexCount();
                for (int k = 0; k < n; ++k)
                    if (t.vertex(k) < 0 || t.vertex(k) >= nv)
                        return false;
                return true;
            };
            QVector<qsizetype> off(nv + 1, 0);
            for (const mesh::MeshTriangle &t : result.triangles) {
                if (!cellOk(t))
                    continue;
                const int n = t.vertexCount();
                for (int k = 0; k < n; ++k)
                    off[t.vertex(k) + 1] += 2;
            }
            for (int i = 0; i < nv; ++i)
                off[i + 1] += off[i];
            QVector<int> adj(off[nv]);
            QVector<qsizetype> cur = off;
            for (const mesh::MeshTriangle &t : result.triangles) {
                if (!cellOk(t))
                    continue;
                const int n = t.vertexCount();
                for (int k = 0; k < n; ++k) {
                    const int a = t.vertex(k), b = t.vertex((k + 1) % n);
                    adj[cur[a]++] = b;
                    adj[cur[b]++] = a;
                }
            }

            // Pass A — seed. Jacobi sweeps: collect every fill first, then
            // apply, so the result does not depend on vertex order. One sweep
            // advances the front by one edge, so the sweep count is the hole
            // radius in edges.
            QVector<int> allFilled;
            allFilled.reserve(pending.size());
            int sweeps = 0;
            while (!pending.isEmpty()) {
                if (promise.isCanceled()) {
                    fail(QObject::tr("Canceled."));
                    return;
                }
                QVector<int> filledIdx, stillPending;
                QVector<double> filledZ;
                filledIdx.reserve(pending.size());
                filledZ.reserve(pending.size());
                for (const int i : pending) {
                    double sum = 0.0;
                    int n = 0;
                    for (qsizetype k = off[i]; k < off[i + 1]; ++k) {
                        const double zn = result.vertices[adj[k]].z;
                        if (std::isfinite(zn)) {
                            sum += zn;
                            ++n;
                        }
                    }
                    if (n > 0) {
                        filledIdx.append(i);
                        filledZ.append(sum / n);
                    } else
                        stillPending.append(i);
                }
                if (filledIdx.isEmpty())
                    break; // front cannot advance
                for (int k = 0; k < filledIdx.size(); ++k)
                    result.vertices[filledIdx[k]].z = filledZ[k];
                allFilled += filledIdx;
                pending = stillPending;
                ++sweeps;
            }

            // Pass B — relax. Pass A propagates inward from the hole boundary
            // and writes each vertex once, so a wide hole comes out flattened
            // toward its center (measured on a synthetic plane: 5.70 elevation
            // units of error across a 13x13 hole). Relaxing the filled set
            // with the covered vertices held fixed converges to the discrete
            // harmonic interpolant, which carries a linear terrain gradient
            // across the hole instead of collapsing it to the boundary mean
            // (same case: 0.0013). Cost is bounded by the hole size, not the
            // mesh — only previously-unresolved vertices are touched.
            constexpr int kMaxRelax = 512;
            constexpr double kRelaxTol = 1e-4; // elevation units
            int relax = 0;
            if (!allFilled.isEmpty()) {
                QVector<double> next(allFilled.size());
                for (; relax < kMaxRelax; ++relax) {
                    if ((relax & 0x3F) == 0 && promise.isCanceled()) {
                        fail(QObject::tr("Canceled."));
                        return;
                    }
                    for (int k = 0; k < allFilled.size(); ++k) {
                        const int i = allFilled[k];
                        double sum = 0.0;
                        int n = 0;
                        for (qsizetype e = off[i]; e < off[i + 1]; ++e) {
                            const double zn = result.vertices[adj[e]].z;
                            if (std::isfinite(zn)) {
                                sum += zn;
                                ++n;
                            }
                        }
                        next[k] = (n > 0) ? sum / n : result.vertices[i].z;
                    }
                    double maxDelta = 0.0;
                    for (int k = 0; k < allFilled.size(); ++k) {
                        double &zi = result.vertices[allFilled[k]].z;
                        maxDelta = std::max(maxDelta, std::fabs(next[k] - zi));
                        zi = next[k];
                    }
                    if (maxDelta < kRelaxTol)
                        break;
                }
            }

            if (!pending.isEmpty()) {
                // A whole connected component sampled no finite elevation —
                // there is nothing to interpolate from, so fabricating a
                // value here would be inventing terrain.
                fail(QObject::tr("%1 mesh vertices lie outside the DEM footprint (or on "
                                 "NoData) with no elevation-bearing neighbor to "
                                 "interpolate from — an entire region of the mesh has no "
                                 "terrain coverage.\n"
                                 "Extend the DEM to cover the meshing domain, or shrink "
                                 "the domain to the DEM extent.")
                         .arg(pending.size()));
                return;
            }

            reporter.line(meshkit::Severity::Info)
                << "[Mesh] DEM coverage fill:" << nUncovered
                << "vertices with no DEM sample interpolated"
                << "from neighbors —" << sweeps << "seed sweep(s)," << relax
                << "relaxation iteration(s)";
        }
    }

    // Note: XY are written in project-CRS units (no GUI-side conversion).
    // The engine multiplies by 0.3048 in SurfaceRouter2D::initialize when
    // SWMM FLOW_UNITS is US.  When the engine has been updated to honor
    // `;; UNITS: SI (m)`, a future producer could opt into SI on disk.

    // ── Hierarchical refinement (2D AMR release 1, plan §5) ──────────
    // The base mesh above is the tree's level 0. Leaves whose terrain residual
    // exceeds the tolerance are split red, with the engine's 2:1 balance and
    // green closure, level by level; every new midpoint takes the composite
    // terrain elevation; the closure replaces the mesh and the tree rides with
    // it as [2D_REFINEMENT]. Runs before anything indexed by cell (node
    // mapping, hydraulic attributes) and after the vertex elevations are final.
    mesh::HierarchicalRefinementReport hierarchy;
    if (useHierarchy) {
        stageClock.restart();
        progress(80, QObject::tr("Refining the mesh hierarchically against the terrain…"));
        if (result.hasQuads()) {
            fail(QObject::tr("Hierarchical refinement needs an all-triangle base mesh, but %1 "
                             "quads were generated.")
                     .arg(result.quadCount()));
            return;
        }
        mesh::HierarchicalRefinementInputs hin;
        hin.levels = in.hierarchyLevels;
        hin.tolerance = in.hierarchyTolerance;
        hin.residualOf = [&](const QPointF *xy, const double *zc) {
            for (int k = 0; k < 3; ++k)
                if (missingTerrainVertices.contains(keyOf(xy[k].x(), xy[k].y())))
                    return std::numeric_limits<double>::quiet_NaN();
            const auto q = terrainReference.queryTriangle(xy, zc, in.hierarchyTolerance);
            return q.valid && q.noDataSamples == 0 ? q.maxError
                                                   : std::numeric_limits<double>::quiet_NaN();
        };
        hin.elevationAt = terrainElevationAt;
        hin.cancelled = [&] { return promise.isCanceled(); };
        hin.diagnostic = [&](const QString &line) {
            reporter.line(meshkit::Severity::Info) << line;
        };
        hierarchy = mesh::refineHierarchically(result, hin);
        if (!hierarchy.ok) {
            fail(hierarchy.error);
            return;
        }
        stageMark("hierarchical refinement");
        reporter.line(meshkit::Severity::Info)
            << "[Mesh][hierarchy]" << hierarchy.baseCells << "base cells ->" << hierarchy.cells
            << "cells;" << hierarchy.verticesAdded << "midpoints (" << hierarchy.midpointsFromTerrain
            << "from the terrain);" << hierarchy.aboveTolerance << "cells still above"
            << in.hierarchyTolerance << "at level" << in.hierarchyLevels << "; finest edge"
            << hierarchy.finestEdge;
    }

    // ── CouplingMap ──────────────────────────────────────────────────
    // Marker lookup covers the junctions-as-Steiner path (exact coincidence
    // by construction). The decoupled path (Plan Part B) runs the node
    // mapper below instead/in addition.
    mesh::CouplingMap coupling;
    for (int i = 0; i < result.vertices.size(); ++i) {
        const QString tag = in.nodeMarkerToTag.value(result.vertices[i].marker);
        if (!tag.isEmpty()) {
            coupling.vertexToNode.insert(i, tag);
            // Mirror onto the vertex now so the mapper's preserve-existing
            // check sees marker-coupled vertices.
            result.vertices[i].coupledNode = tag;
            // CD and AREA as the mapper authors them: omitted when the coupling law computes them.
            result.vertices[i].couplingCdSet = in.authorCouplingCdArea;
            result.vertices[i].couplingAreaSet = in.authorCouplingCdArea;
        }
    }
    // subcatch_<ID> cell tags stay region tags: a subcatchment is not a node, and a
    // [2D_TRIANGLE_NODE_MAP] row naming it stops the engine ("coupled to unknown node").

    // ── Node→mesh mapping (Plan Part B/C) ────────────────────────────
    // Coincident nodes → vertex coupling; interior nodes → containing cell
    // (several nodes may share one cell); outside nodes are skipped here —
    // the toolbar's Remap action reports them interactively.
    if (in.mapNodesAfterGen && !in.couplingNodes.isEmpty()) {
        progress(82, QObject::tr("Mapping 1D nodes to the mesh…"));
        const mesh::NodeMapResult nm = mesh::mapNodesToMesh(
            result, in.couplingNodes, -1.0, /*preserveExisting=*/true, in.authorCouplingCdArea);
        for (auto it = nm.vertexMatches.cbegin(); it != nm.vertexMatches.cend(); ++it) {
            coupling.vertexToNode.insert(it.key(), it.value());
            result.vertices[it.key()].coupledNode = it.value();
            result.vertices[it.key()].couplingCdSet = nm.authorCdArea;
            result.vertices[it.key()].couplingAreaSet = nm.authorCdArea;
        }
        result.cellCouplings += nm.cellMatches;
        reporter.line(meshkit::Severity::Info)
            << "[Mesh] node mapping:" << nm.vertexMatches.size() << "vertex-coupled,"
            << nm.cellMatches.size() << "cell-coupled," << nm.skippedExisting.size()
            << "already coupled," << nm.unmatched.size() << "outside mesh," << nm.sharedCells
            << "shared cell(s)";
    }

    // ── Seed per-cell hydraulic attributes ───────────────────────────
    // Author the dialog's constant values onto the triangles themselves, not
    // just into the written file: the layer built from this MeshResult is what
    // the toolbar / properties panel read and what a later save patches, so
    // leaving them unset (NaN) makes a generated mesh report defaults it never
    // agreed to and drops the file's values on the next attribute rewrite.
    // GG0d — a region row that was given its own roughness / depth overrides
    // the '*' values on that region's cells. regionHydraulics is empty unless
    // the user edited one, in which case this loop is exactly the loop it has
    // always been.
    // The initial condition is either a depth or, when in.initIsHgl, a
    // water-surface elevation: the cell then carries initHgl and a zero depth,
    // and the engine clamps the resulting depth at the cell invert.
    const auto stampInitial = [&in](mesh::MeshTriangle &t, double value) {
        t.initDepth = in.initIsHgl ? 0.0 : value;
        t.initHgl = in.initIsHgl ? value : std::numeric_limits<double>::quiet_NaN();
    };
    for (mesh::MeshTriangle &t : result.triangles) {
        t.mannings = in.manningsN;
        stampInitial(t, in.initDepth);

        if (in.regionHydraulics.isEmpty() || t.tag.isEmpty())
            continue;
        const auto rh = in.regionHydraulics.constFind(t.tag);
        if (rh == in.regionHydraulics.constEnd())
            continue;
        t.mannings = rh->manningsN;
        stampInitial(t, rh->initDepth);
    }

    // ── Region infiltration defaults (GG0d, GUI plan §3.3) ───────────
    // Copied across as ROWS, not stamped per cell: engine decision D-I3 has
    // the engine resolve `override > tag row > '*' row > none` itself, and
    // materializing a per-cell row for every triangle here would flatten that
    // inheritance and freeze the assignment. result.infilOverrides stays
    // untouched — mesh generation authors no per-cell infiltration at all.
    result.infilDefaults = in.infilDefaults;
    // The model's infiltration step (collectInputs), so a save keeps it.
    result.infilOptions.infilStep = in.infilStep;

    // One bit per output cell avoids a multi-million-entry hash table. Keep
    // total counts exact while bounding the eventual GUI selection payload.
    QBitArray exceptionCells(result.triangles.size());
    qint64 exceptionCount = 0;
    auto markException = [&](int cell) {
        if (!exceptionCells.testBit(cell)) {
            exceptionCells.setBit(cell);
            ++exceptionCount;
        }
    };
    int elevationOffsetOnly = 0;
    double smallestTerrainTolerance=std::numeric_limits<double>::infinity(),largestTerrainTolerance=0,largestTerrainRatio=0;

    if (useAdaptiveTerrain) {
        stageClock.restart();
        generationStats.terrainUnresolved = 0;
        generationStats.terrainUnknown = 0;
        generationStats.maxTerrainError = 0;
        QStringList exceptions;
        // Cells are in Hilbert order: read each chunk's DEM tiles in parallel
        // first, so the exact checks below hit the cache instead of reading
        // the raster tile by tile (USB-attached DEMs were I/O bound).
        constexpr int kVerifyChunk = 8192;
        for (int i = 0; i < result.triangles.size(); ++i) {
            if ((i % kVerifyChunk) == 0) {
                if (promise.isCanceled()) {
                    fail(QObject::tr("Canceled."));
                    return;
                }
                progress(85, QObject::tr("Checking final terrain accuracy…"));
                QVector<QRectF> boxes;
                boxes.reserve(kVerifyChunk);
                for (int j = i; j < std::min<qsizetype>(i + kVerifyChunk, result.triangles.size());
                     ++j) {
                    const auto &c = result.triangles[j];
                    QRectF b(result.vertices[c.v0].xy, QSizeF(0, 0));
                    for (int k = 1; k < c.vertexCount(); ++k) {
                        const QPointF &q = result.vertices[c.vertex(k)].xy;
                        b.setLeft(std::min(b.left(), q.x()));
                        b.setRight(std::max(b.right(), q.x()));
                        b.setTop(std::min(b.top(), q.y()));
                        b.setBottom(std::max(b.bottom(), q.y()));
                    }
                    boxes.append(b);
                }
                terrainReference.prefetch(boxes);
            }
            const auto &cell = result.triangles[i];
            QPointF fullFootprint[4];
            for(int k=0;k<cell.vertexCount();++k)fullFootprint[k]=result.vertices[cell.vertex(k)].xy;
            const double cellTolerance=toleranceForBox(footprintBox(fullFootprint,cell.vertexCount()));
            if(!(cellTolerance>0) || !std::isfinite(cellTolerance)){fail(QObject::tr("The delivered terrain tolerance is invalid."));return;}
            smallestTerrainTolerance=std::min(smallestTerrainTolerance,cellTolerance);largestTerrainTolerance=std::max(largestTerrainTolerance,cellTolerance);
            // Same 0-2 diagonal used by mesh profile interpolation for quads.
            bool bad = false, unknown = false;
            bool referenceFails = false;
            double cellError = 0;
            QPointF worstXY;
            for (int half = 0; half < (cell.isQuad() ? 2 : 1); ++half) {
                const int ids[3] = {cell.v0, half ? cell.v2 : cell.v1, half ? cell.v3 : cell.v2};
                QPointF xy[3];
                double z[3];
                for (int k = 0; k < 3; ++k) {
                    xy[k] = result.vertices[ids[k]].xy;
                    z[k] = result.vertices[ids[k]].z;
                    if (!missingTerrainVertices.isEmpty() &&
                        missingTerrainVertices.contains(keyOf(xy[k].x(), xy[k].y())))
                        unknown = true;
                }
                const auto q = terrainReference.queryTriangle(xy, z, cellTolerance);
                unknown = unknown || !q.valid || q.noDataSamples > 0;
                bad = bad || q.maxError > cellTolerance;
                if (q.maxError > cellError) {
                    cellError = q.maxError;
                    worstXY = q.point;
                }
                if (q.maxError > cellTolerance) {
                    double sourceZ[3];
                    for (int k = 0; k < 3; ++k)
                        sourceZ[k] = terrainReference.sampleAt(xy[k].x(), xy[k].y());
                    const auto source =
                        terrainReference.queryTriangle(xy, sourceZ, cellTolerance);
                    referenceFails =
                        referenceFails || !source.valid || source.maxError > cellTolerance;
                }
                largestTerrainRatio=std::max(largestTerrainRatio,q.upperBound/cellTolerance);
                generationStats.maxTerrainError =
                    std::max(generationStats.maxTerrainError, q.upperBound);
            }
            if (bad || unknown)
                markException(i);
            if (bad)
                ++generationStats.terrainUnresolved;
            if (bad && !referenceFails && !unknown)
                ++elevationOffsetOnly;
            if (unknown)
                ++generationStats.terrainUnknown;
            if ((bad || unknown) && exceptions.size() < 20) {
                if (!bad)
                    worstXY = (result.vertices[cell.v0].xy + result.vertices[cell.v1].xy +
                               result.vertices[cell.v2].xy) /
                              3;
                exceptions
                    << QObject::tr("Cell %1 near (%2, %3): %4; measured error %5, allowed %6.")
                           .arg(i + 1)
                           .arg(worstXY.x(), 0, 'g', 12)
                           .arg(worstXY.y(), 0, 'g', 12)
                           .arg(unknown ? QObject::tr("missing terrain coverage")
                                : !referenceFails
                                    ? QObject::tr(
                                          "model elevation offset; source-only triangle passes")
                                    : QObject::tr("terrain resolution conflict"))
                           .arg(cellError, 0, 'g', 6).arg(cellTolerance,0,'g',6);
            }
        }
        if (!terrainReference.errorMsg().isEmpty()) {
            fail(terrainReference.errorMsg());
            return;
        }
        if (generationStats.terrainUnresolved || generationStats.terrainUnknown)
            alignmentWarnings
                << QObject::tr(
                       "Terrain tolerance %1: %2 cells exceed their allowed value and %3 could not be verified. "
                       "Prescribed elevations, fixed strips or minimum spacing can prevent further refinement. "
                       "%5 exceedances disappear when model elevation overrides are removed from the check. "
                       "The maximum checked error bound is %4. This mesh does not certify the requested terrain tolerance.")
                       .arg(scaledTerrainTolerance?QObject::tr("%1–%2 by prescribed target size").arg(smallestTerrainTolerance).arg(largestTerrainTolerance):QString::number(in.terrainTolerance))
                       .arg(generationStats.terrainUnresolved)
                       .arg(generationStats.terrainUnknown)
                       .arg(generationStats.maxTerrainError)
                       .arg(elevationOffsetOnly);
        if (!exceptions.isEmpty())
            alignmentWarnings << QObject::tr("First terrain exceptions (mesh coordinates):\n%1")
                                     .arg(exceptions.join('\n'));
        reporter.line(meshkit::Severity::Info)
            << "[Mesh][terrain] final tolerance" << in.terrainTolerance << "| error upper bound"
            << generationStats.maxTerrainError << "| unresolved cells"
            << generationStats.terrainUnresolved << "| unknown cells"
            << generationStats.terrainUnknown<<"| allowed tolerance range"<<smallestTerrainTolerance<<largestTerrainTolerance<<"| largest error/tolerance"<<largestTerrainRatio;
        stageMark("final terrain verification");
    }
    if (generationStats.refineCapped)
        alignmentWarnings << QObject::tr(
            "Refinement reached its resource limit. The mesh may not meet the requested size, angle or terrain tolerance. Increase the cell budget or relax the resolution.");

    reporter.line(meshkit::Severity::Info).nospace()
        << "[Mesh] cells: " << (result.triangles.size() - result.quadCount()) << " triangles + "
        << result.quadCount() << " quads";

    // Keep generation in memory. Project Save owns all final INP/2DM writes;
    // closing or discarding the project must leave its saved files unchanged.
    progress(85, QObject::tr("Preparing generated mesh for review…"));
    if (promise.isCanceled()) {
        fail(QObject::tr("Canceled."));
        return;
    }
    if (in.geometryMode != 0) {
        mesh::ConstraintAuditOptions options;
        options.cancelled = [&promise] { return promise.isCanceled(); };
        const auto audit = mesh::auditMeshConstraints(acceptedConstraints, result, options);
        geometryMetrics["deliveredAuditPassed"] = audit.ok;
        geometryMetrics["deliveredSegmentsChecked"] = qint64(audit.segmentsChecked);
        geometryMetrics["deliveredCellsChecked"] = qint64(audit.cellsChecked);
        geometryMetrics["coordinateRoundoff"] = audit.coordinateRoundoff;
        if (!audit.ok) {
            for (const auto &example : audit.examples)
                reporter.line(meshkit::Severity::Error)
                    << "[Mesh][constraint audit]" << example.featureId << "segment"
                    << example.segment << example.message;
            fail(QObject::tr("The delivered mesh failed its independent constraint audit: %1").arg(audit.error));
            return;
        }
        reporter.line(meshkit::Severity::Info)
            << "[Mesh][constraints] delivered constraint audit passed; segments" << audit.segmentsChecked
            << "; cells" << audit.cellsChecked << "; coordinate roundoff bound" << audit.coordinateRoundoff;
    }

    // Transient writer coupling maps must live on the pending layer too.
    // The mapper may already have produced the same cell/node row.
    QSet<QPair<int, QString>> cellNodes;
    for (const auto &row : std::as_const(result.cellCouplings))
        cellNodes.insert({row.tri, row.nodeId});
    for (auto it = coupling.triangleToNode.cbegin(); it != coupling.triangleToNode.cend(); ++it) {
        if (it.key() < 0 || it.key() >= result.triangles.size() || it.value().isEmpty())
            continue;
        const auto key = qMakePair(it.key(), it.value());
        if (cellNodes.contains(key))
            continue;
        result.cellCouplings.append({it.key(), it.value()});
        cellNodes.insert(key);
    }
    coupling.triangleToNode.clear();
    for (int i = 0; i < result.triangles.size(); ++i) {
        auto &cell = result.triangles[i];
        if (!std::isfinite(cell.mannings))
            cell.mannings = coupling.triangleMannings.value(i, in.manningsN);
        if (!std::isfinite(cell.initDepth))
            cell.initDepth = in.initIsHgl ? 0.0 : in.initDepth;
        if (in.initIsHgl && !std::isfinite(cell.initHgl))
            cell.initHgl = in.initDepth;
    }

    QString intendedMeshPath;
    if (in.outputMode == mesh::MeshOutputMode::External) {
        const QFileInfo model(in.inpPath);
        intendedMeshPath =
            in.meshOutputPath.isEmpty()
                ? model.absoluteDir().filePath(model.completeBaseName() + QStringLiteral(".2dm"))
                : QFileInfo(in.meshOutputPath).absoluteFilePath();
    }

    if (promise.isCanceled()) {
        fail(QObject::tr("Canceled."));
        return;
    }
    QString corridorError;
    if (!mesh::corridorSourceFilesUnchanged(corridors.sourceStamps, &corridorError)) {
        fail(corridorError);
        return;
    }
    progress(95, QObject::tr("Measuring final cell quality…"));
    mesh::SizingAuditReport sizingAudit, baseSizingAudit;
    // A hierarchy's red-green levels can step the nominal size by 2 across a level boundary,
    // whatever the base grading: the green half of a coarser cell beside the green half of the
    // next finer one is 4:1 in area, and the tree's 2:1 balance bounds it there. So the base
    // mesh (the tree's level 0) is held to the transition and the delivered mesh to twice it.
    const bool treeLevelSteps = useHierarchy && result.hasRefinement();
    const double allowedAdjacentRatio = treeLevelSteps ? 2.0 * in.sizeRatio : in.sizeRatio;
    if(in.genOpts.verifiedSizing) {
        mesh::SizingAuditOptions options;
        options.minimumTarget=in.minCellSize;
        options.maximumSize=in.maximumCellSize;
        options.minimumEdge=in.resolution->minimumEdgeM.value_or(0)/in.meshLinearUnitToSI;
        options.adjacentRatio = allowedAdjacentRatio;
        options.cancelled=[&]{return promise.isCanceled();};
        if(useGrading) options.footprintMaximum=[&](const QRectF &box){return sizeField.minimumSizeInBox(box);};
        sizingAudit=mesh::auditMeshSizing(result,options);
        if(!sizingAudit.complete || !sizingAudit.valid) {
            fail(QObject::tr("Delivered sizing audit failed: %1").arg(sizingAudit.error)); return;
        }
        if (treeLevelSteps) {
            mesh::MeshResult base;
            base.ok = true;
            base.vertices = result.vertices.mid(0, hierarchy.baseVertices);
            base.triangles.reserve(result.refineBase.size());
            for (const auto &row : std::as_const(result.refineBase)) {
                mesh::MeshTriangle cell;
                cell.v0 = row.v1;
                cell.v1 = row.v2;
                cell.v2 = row.v3;
                base.triangles.append(cell);
            }
            mesh::SizingAuditOptions baseOptions;
            baseOptions.adjacentRatio = in.sizeRatio;
            baseOptions.cancelled = options.cancelled;
            baseSizingAudit = mesh::auditMeshSizing(base, baseOptions);
            if (!baseSizingAudit.complete || !baseSizingAudit.valid) {
                fail(QObject::tr("Base mesh sizing audit failed: %1").arg(baseSizingAudit.error));
                return;
            }
        }
        for(int i=0;i<sizingAudit.cellFlags.size();++i)
            if(sizingAudit.cellFlags[i] & ~mesh::TouchesConstraint) markException(i);
        reporter.line(meshkit::Severity::Info)
            << "[Mesh][sizing] nominal triangle/square size; checked" << sizingAudit.cellsChecked
            << "cells and" << sizingAudit.facesChecked << "shared faces; global/local maximum exceedances"
            << sizingAudit.aboveMaximum << sizingAudit.aboveLocalMaximum << "; edge-floor conflicts"
            << sizingAudit.belowEdgeFloor << "; transition faces" << sizingAudit.transitionFaces
            << "; largest adjacent ratio" << sizingAudit.largestAdjacentRatio;
        for(const auto &example:sizingAudit.examples)
            reporter.line(meshkit::Severity::Warning)
                << "[Mesh][sizing] cell" << example.cell+1 << "near" << example.location
                << example.message << "measured/requested" << example.measured << example.requested;
        reporter.line(meshkit::Severity::Info)
            << "[Mesh][sizing] local repair inserted" << generationStats.sizingRepairInserted
            << "vertices in" << generationStats.sizingRepairPasses << "passes; repair limit reached"
            << generationStats.sizingRepairLimited;
        QString treeNote;
        if (treeLevelSteps) {
            reporter.line(meshkit::Severity::Info)
                << "[Mesh][sizing] hierarchy: a level boundary may step by" << allowedAdjacentRatio
                << "(twice the transition); base mesh transition faces"
                << baseSizingAudit.transitionFaces << "; largest base ratio"
                << baseSizingAudit.largestAdjacentRatio;
            for (const auto &example : baseSizingAudit.examples)
                reporter.line(meshkit::Severity::Warning)
                    << "[Mesh][sizing] base cell" << example.cell + 1 << "near" << example.location
                    << example.message << "measured/requested" << example.measured
                    << example.requested;
            treeNote = QObject::tr(" In a hierarchical mesh a face across a level boundary may "
                                   "step by up to %1 (twice the transition); %2 faces of the base "
                                   "mesh exceed the transition itself.")
                           .arg(allowedAdjacentRatio, 0, 'g', 3)
                           .arg(baseSizingAudit.transitionFaces);
        }
        if (!sizingAudit.limitsSatisfied() || baseSizingAudit.transitionFaces > 0) {
            const QString conflicts=QObject::tr("%1 global maximum, %2 footprint maximum, %3 minimum-edge cells; %4 transition faces. Fixed quads and constraint/terrain/shape gates can prevent repair. Review cell examples in the run log.")
                .arg(sizingAudit.aboveMaximum).arg(sizingAudit.aboveLocalMaximum)
                .arg(sizingAudit.belowEdgeFloor).arg(sizingAudit.transitionFaces);
            if(in.resolution->sizing==mesh::ResolutionSettings::Sizing::Strict) {
                fail(QObject::tr("Strict sizing refused the candidate: %1")
                         .arg(conflicts + treeNote));
                return;
            }
            alignmentWarnings << QObject::tr("Verified sizing completed with unresolved limits: %1")
                                     .arg(conflicts + treeNote);
        }
    }

    // Bounded deterministic samples for distributions; extrema and exception
    // counts cover every cell. No multi-million-edge sorting on the worker.
    QVector<double> sampledEdges, sampledAngles;
    const int stride = std::max(1, int(result.triangles.size() / 25000));
    double smallest = std::numeric_limits<double>::infinity(), largest = 0, minAngle = 180;
    int belowMinimum = 0;
    for (int i = 0; i < result.triangles.size(); ++i) {
        if ((i & 8191) == 0 && promise.isCanceled()) {
            fail(QObject::tr("Canceled."));
            return;
        }
        const auto &cell = result.triangles[i];
        bool hasUndersizedEdge = false;
        double angle = 180;
        for (int k = 0; k < cell.vertexCount(); ++k) {
            const auto &a = result.vertices[cell.vertex(k)].xy;
            const auto &b = result.vertices[cell.vertex((k + 1) % cell.vertexCount())].xy;
            const auto &c =
                result.vertices[cell.vertex((k + cell.vertexCount() - 1) % cell.vertexCount())].xy;
            const double edge = std::hypot(a.x() - b.x(), a.y() - b.y());
            smallest = std::min(smallest, edge);
            largest = std::max(largest, edge);
            hasUndersizedEdge = hasUndersizedEdge || edge < in.minCellSize * (1 - 1e-9);
            if (i % stride == 0)
                sampledEdges.append(edge);
            const QPointF u = b - a, v = c - a;
            const double denom = std::hypot(u.x(), u.y()) * std::hypot(v.x(), v.y());
            if (denom > 0)
                angle = std::min(
                    angle, std::acos(std::clamp(QPointF::dotProduct(u, v) / denom, -1.0, 1.0)) *
                               180 / M_PI);
        }
        minAngle = std::min(minAngle, angle);
        if (i % stride == 0)
            sampledAngles.append(angle);
        if (hasUndersizedEdge) {
            ++belowMinimum;
            markException(i);
        }
        if (angle < in.genOpts.minAngleDeg - 1e-6)
            markException(i);
    }
    /**
     * @brief Select a bounded deterministic sample order statistic in place. Argument `values`:
     * mutable sample array permuted by nth_element. Argument `q`: fraction in [0,1], required by
     * unchecked index calculation. Returns: element at int(q*(n-1)), or zero for empty; no
     * interpolation.
     */
    auto quantile = [](QVector<double> &values, double q) {
        if (values.isEmpty())
            return 0.0;
        const int k = int(q * (values.size() - 1));
        std::nth_element(values.begin(), values.begin() + k, values.end());
        return values[k];
    };
    const double edgeP5 = quantile(sampledEdges, .05), edgeP50 = quantile(sampledEdges, .5),
                 edgeP95 = quantile(sampledEdges, .95);
    const double angleP5 = quantile(sampledAngles, .05), angleP50 = quantile(sampledAngles, .5);
    if (!std::isfinite(smallest))
        smallest = 0;
    const QString horizontalUnit =
        in.meshLinearUnitName.isEmpty() ? QStringLiteral("map units") : in.meshLinearUnitName;
    const QString verticalUnit =
        in.verticalUnitToSI == 1 ? QStringLiteral("m") : QStringLiteral("ft");
    QString summary =
        QObject::tr(
            "Requested and achieved\n%1 cells in %2 s.\nTarget size: minimum %3 %4; maximum %5.\nActual cell edges: %6 to %7 %4; sampled P5 / median / P95: %8 / %9 / %10.\n%11 cells have an edge below the minimum target (constraints, local targets or shape repair).\nMinimum angle: %12°; sampled P5 / median: %13° / %14°.")
            .arg(result.triangles.size())
            .arg(totalClock.elapsed() / 1000.0, 0, 'f', 1)
            .arg(in.minCellSize)
            .arg(horizontalUnit)
            .arg(in.maximumCellSize > 0 ? QString::number(in.maximumCellSize) + " " + horizontalUnit
                                        : QObject::tr("No limit"))
            .arg(smallest)
            .arg(largest)
            .arg(edgeP5)
            .arg(edgeP50)
            .arg(edgeP95)
            .arg(belowMinimum)
            .arg(minAngle)
            .arg(angleP5)
            .arg(angleP50);
    if (useDTM) {
        summary +=
            QObject::tr(
                "\nTerrain reference: %1; %2 × %2 source pixels per reference pixel (approximate horizontal spacing %3 %4).")
                .arg(in.terrainReference == 0 ? QObject::tr("Averaged DEM")
                                              : QObject::tr("Full DEM"))
                .arg(terrainDecimation)
                .arg(actualTerrainPixelSize)
                .arg(horizontalUnit);
        summary += in.terrainBreaklines
                       ? QObject::tr("\nBreakline detection tolerance: %1 %2; %3 retained lines.")
                             .arg(in.breaklineTolerance)
                             .arg(verticalUnit)
                             .arg(g.acceptedTerrainBreaklines().size())
                       : QObject::tr("\nAutomatic terrain alignment was off.");
    }
    if (useAdaptiveTerrain)
        summary +=
            QObject::tr(
                "\nElevation tolerance: %1 %2; maximum checked error bound: %3 %2.\n%4 cells exceed the tolerance; %5 have unknown coverage; %6 exceedances are elevation overrides. Checks apply to samples of the selected reference.")
                .arg(in.terrainTolerance)
                .arg(verticalUnit)
                .arg(generationStats.maxTerrainError)
                .arg(generationStats.terrainUnresolved)
                .arg(generationStats.terrainUnknown)
                .arg(elevationOffsetOnly);
    else if (useHierarchy)
        summary +=
            QObject::tr(
                "\nHierarchical refinement: %1 base cells to %2 cells over %3 level(s) (largest allowed %4). Elevation tolerance %5 %6; finest cell edge %7 %8. %9 cells still exceed the tolerance; %10 have unknown coverage; largest measured error %11 %6. The mesh carries its refinement tree ([2D_REFINEMENT]).")
                .arg(hierarchy.baseCells)
                .arg(hierarchy.cells)
                .arg(hierarchy.finestLevel)
                .arg(in.hierarchyLevels)
                .arg(in.hierarchyTolerance)
                .arg(verticalUnit)
                .arg(hierarchy.finestEdge)
                .arg(horizontalUnit)
                .arg(hierarchy.aboveTolerance)
                .arg(hierarchy.unknownCoverage)
                .arg(hierarchy.maxResidual);
    else
        summary += QObject::tr("\nAdaptive terrain accuracy checking was off.");
    summary +=
        QObject::tr(
            "\nInserted for size / shape / terrain: %1 / %2 / %3; constraint splits: %4.\nRefinement limit reached: %5.")
            .arg(generationStats.sizeInserted)
            .arg(generationStats.qualityInserted)
            .arg(generationStats.terrainInserted)
            .arg(generationStats.segmentSplits)
            .arg(generationStats.refineCapped ? QObject::tr("Yes") : QObject::tr("No"));

    if(useAdaptiveTerrain && scaledTerrainTolerance)
        summary+=QObject::tr("\nSize-weighted terrain tolerance: %1–%2 %3 over full cell footprints; reference target size %4 %5. Largest error/tolerance ratio: %6.")
            .arg(smallestTerrainTolerance).arg(largestTerrainTolerance).arg(verticalUnit).arg(in.terrainTolerancePolicy.referenceSize).arg(horizontalUnit).arg(largestTerrainRatio);
    if (in.genOpts.coarsenPasses > 0) {
        summary += QObject::tr("\nCoarsening enabled: up to %1 attempts per free vertex; %2 removal attempts made.")
                       .arg(in.genOpts.coarsenPasses)
                       .arg(generationStats.coarsenAttempts);
        summary +=
            QObject::tr(
                "\nRemoved by coarsening: %1 vertices (%2 triangles); rejection attempts for angle / size / terrain / short edge: %3 / %4 / %5 / %6. Coarsening time: %7 s.")
                .arg(generationStats.coarsenRemoved)
                .arg(2 * generationStats.coarsenRemoved)
                .arg(generationStats.coarsenRejectedAngle)
                .arg(generationStats.coarsenRejectedSize)
                .arg(generationStats.coarsenRejectedTerrain)
                .arg(generationStats.coarsenRejectedEdge)
                .arg(generationStats.coarsenSeconds, 0, 'f', 2);
        if(in.genOpts.coarseningOrder==mesh::CoarseningOrder::ResolutionAware)
            summary+=QObject::tr("\nResolution/flatness removal order; peak queued vertices %1; prescribed-size priority queries %2.")
                .arg(generationStats.coarsenQueuePeak).arg(generationStats.coarsenPriorityQueries);
        if (generationStats.coarsenSkippedTerrain)
            summary +=
                QObject::tr("\nCoarsening skipped: certified terrain coverage was unavailable.");
        else if (generationStats.coarsenAttempts == 0)
            summary += QObject::tr(
                "\nNo eligible free vertices were found. Authored points, constrained edges and fixed quad patches are retained.");
        else if (generationStats.coarsenRemoved == 0)
            summary += QObject::tr(
                "\nCoarsening ran, but topology, shape, size or terrain checks rejected every attempted removal.");
        if (in.genOpts.slopeMatchDegrees > 0)
            summary += QObject::tr("\nSlope match %1°: %2 removals refused.")
                           .arg(in.genOpts.slopeMatchDegrees)
                           .arg(generationStats.coarsenRejectedSlope);
    }
    if (in.genOpts.shapePasses > 0)
        summary += QObject::tr("\nShape pass: %1 vertex moves kept in up to %2 passes.")
                       .arg(generationStats.shapeMoves)
                       .arg(in.genOpts.shapePasses);
    if(in.genOpts.verifiedSizing)
        summary+=QObject::tr("\nVerified nominal sizes: %1 to %2 %3. Below minimum target: %4 cells (advisory). Global / footprint maximum exceedances: %5 / %6 cells. Minimum-edge conflicts: %7 cells. Transition failures: %8 shared faces; largest adjacent size ratio %9. Local repair inserted %10 vertices in %11 passes; repair budget reached: %12.")
            .arg(sizingAudit.smallestNominal).arg(sizingAudit.largestNominal).arg(horizontalUnit)
            .arg(sizingAudit.belowTarget).arg(sizingAudit.aboveMaximum).arg(sizingAudit.aboveLocalMaximum)
            .arg(sizingAudit.belowEdgeFloor).arg(sizingAudit.transitionFaces).arg(sizingAudit.largestAdjacentRatio)
            .arg(generationStats.sizingRepairInserted).arg(generationStats.sizingRepairPasses)
            .arg(generationStats.sizingRepairLimited ? QObject::tr("Yes") : QObject::tr("No"));
    const auto outputQuads = result.quadCount();
    PResult out;
    out.ok = true;
    out.status = generationStats.refineCapped ? meshkit::RunStatus::ResourceLimit
                 : exceptionCount > 0 || !alignmentWarnings.isEmpty() || reporter.hasWarnings()
                     ? meshkit::RunStatus::CompleteWithExceptions
                     : meshkit::RunStatus::Complete;
    const QString outcome =
        out.status == meshkit::RunStatus::ResourceLimit
            ? QObject::tr(
                  "Resource limit reached — the candidate mesh is incomplete and will not be applied.")
        : out.status == meshkit::RunStatus::CompleteWithExceptions
            ? QObject::tr("Completed with exceptions. Review the diagnostics below.")
            : QObject::tr("Completed.");
    summary.prepend(outcome + QStringLiteral("\n\n"));
    out.summary = summary;
    QByteArray breaklineGeometry;
    {
        QDataStream stream(&breaklineGeometry, QIODevice::WriteOnly);
        stream.setVersion(QDataStream::Qt_6_0);
        stream << g.acceptedTerrainBreaklines();
    }
    constexpr int maxHighlightedExceptions = 10000;
    out.exceptionCells.reserve(int(std::min<qint64>(exceptionCount, maxHighlightedExceptions)));
    for (int i = 0;
         i < exceptionCells.size() && out.exceptionCells.size() < maxHighlightedExceptions; ++i)
        if (exceptionCells.testBit(i))
            out.exceptionCells.append(i);
    if (exceptionCount > maxHighlightedExceptions) {
        summary += QObject::tr("\nException highlighting shows the first %1 of %2 affected cells.")
                       .arg(maxHighlightedExceptions)
                       .arg(exceptionCount);
        out.summary = summary;
    }
    out.metrics = {
        {"summary", summary},
        {"minTargetM", in.minCellSize * in.meshLinearUnitToSI},
        {"maxTargetM", in.maximumCellSize > 0
                           ? QJsonValue(in.maximumCellSize * in.meshLinearUnitToSI)
                           : QJsonValue(QJsonValue::Null)},
        {"edgeMinM", smallest * in.meshLinearUnitToSI},
        {"edgeMaxM", largest * in.meshLinearUnitToSI},
        {"cellsBelowMinimum", belowMinimum},
        {"angleMin", minAngle},
        {"angleP5", angleP5},
        {"angleMedian", angleP50},
        {"breaklineToleranceM", in.breaklineTolerance * in.verticalUnitToSI},
        {"breaklineCount", g.acceptedTerrainBreaklines().size()},
        {"breaklineSignature",
         QString::fromLatin1(
             QCryptographicHash::hash(breaklineGeometry, QCryptographicHash::Sha256).toHex())},
        {"terrainDecimation", terrainDecimation},
        {"referencePixelSpacingM", actualTerrainPixelSize * in.meshLinearUnitToSI},
        {"elapsedSeconds", totalClock.elapsed() / 1000.0},
        {"refinementCapped", generationStats.refineCapped}};
    double totalArea=0,quadArea=0;quint64 deliveredQuads=0;
    for(const auto &cell:result.triangles) {
        const auto origin=result.vertices[cell.v0].xy;long double twice=0;
        for(int k=0;k<cell.vertexCount();++k){auto a=result.vertices[cell.vertex(k)].xy-origin,b=result.vertices[cell.vertex((k+1)%cell.vertexCount())].xy-origin;
            twice+=static_cast<long double>(a.x())*b.y()-static_cast<long double>(a.y())*b.x();}
        const double area=double(std::abs(twice)*.5);totalArea+=area;
        if(cell.isQuad()){quadArea+=area;++deliveredQuads;}
    }
    const double quadCountFraction=result.triangles.isEmpty()?0:double(deliveredQuads)/result.triangles.size();
    const double quadAreaFraction=totalArea>0?quadArea/totalArea:0;
    out.summary+=QObject::tr("\nQuads: %1% of cells, %2% of area.").arg(100*quadCountFraction,0,'f',1).arg(100*quadAreaFraction,0,'f',1);
    // Cell shape as MeshKit's shape report counts it: triangles with every angle within 60 +- 15
    // degrees, quads with every corner within 90 +- 10.
    {
        std::vector<double> smallest;
        smallest.reserve(size_t(result.triangles.size()));
        qint64 nearEquilateral = 0, quads = 0, nearRectangular = 0;
        double worstCorner = 0;
        for (const auto &cell : std::as_const(result.triangles)) {
            const int n = cell.isQuad() ? 4 : 3;
            const int v[4] = {cell.v0, cell.v1, cell.v2, cell.v3};
            double low = 180, high = 0;
            for (int k = 0; k < n; ++k) {
                const QPointF o = result.vertices[v[k]].xy;
                const QPointF a = result.vertices[v[(k + n - 1) % n]].xy - o;
                const QPointF b = result.vertices[v[(k + 1) % n]].xy - o;
                const double angle = std::abs(std::atan2(a.x() * b.y() - a.y() * b.x(),
                                                         a.x() * b.x() + a.y() * b.y())) *
                                     57.29577951308232;
                low = std::min(low, angle);
                high = std::max(high, angle);
            }
            if (n == 3) {
                smallest.push_back(low);
                nearEquilateral += low >= 45 && high <= 75;
            } else {
                ++quads;
                nearRectangular += low >= 80 && high <= 100;
                worstCorner = std::max({worstCorner, 90 - low, high - 90});
            }
        }
        double median = 0;
        if (!smallest.empty()) {
            auto mid = smallest.begin() + smallest.size() / 2;
            std::nth_element(smallest.begin(), mid, smallest.end());
            median = *mid;
        }
        const double equilateralShare = smallest.empty() ? 0 : double(nearEquilateral) / smallest.size();
        const double rectangularShare = quads ? double(nearRectangular) / quads : 0;
        out.summary += QObject::tr("\nCell shape: %1% of triangles near equilateral (angles "
                                   "45° to 75°), median smallest angle %2°.")
                           .arg(100 * equilateralShare, 0, 'f', 1)
                           .arg(median, 0, 'f', 1);
        if (quads)
            out.summary += QObject::tr(" %1% of quads near rectangular (corners 80° to 100°), "
                                       "largest corner departure %2°.")
                               .arg(100 * rectangularShare, 0, 'f', 1)
                               .arg(worstCorner, 0, 'f', 1);
        out.metrics["cellShape"] = QJsonObject{
            {"nearEquilateralShare", equilateralShare}, {"medianSmallestAngleDeg", median},
            {"nearRectangularShare", rectangularShare}, {"largestCornerDeviationDeg", worstCorner},
            {"shapePasses", in.genOpts.shapePasses}, {"shapeMoves", generationStats.shapeMoves},
            {"slopeMatchDeg", in.genOpts.slopeMatchDegrees},
            {"slopeRefusals", generationStats.coarsenRejectedSlope}};
    }
    out.metrics["summary"]=out.summary;
    out.metrics["coarsenRequestedPasses"] = in.genOpts.coarsenPasses;
    out.metrics["coarseningPolicy"]=QJsonObject{{"version",1},{"order",int(in.genOpts.coarseningOrder)},
        {"queuePeak",qint64(generationStats.coarsenQueuePeak)},{"priorityQueries",qint64(generationStats.coarsenPriorityQueries)}};
    out.metrics["terrainTolerancePolicy"]=QJsonObject{{"version",1},{"mode",int(in.terrainTolerancePolicy.mode)},
        {"referenceSizeM",in.terrainTolerancePolicy.referenceSize*in.meshLinearUnitToSI},
        {"referenceToleranceM",in.terrainTolerance*in.verticalUnitToSI},
        {"floorM",in.terrainTolerancePolicy.minimumTolerance*in.verticalUnitToSI},
        {"capM",(in.terrainTolerancePolicy.maximumTolerance>0?in.terrainTolerancePolicy.maximumTolerance:in.terrainTolerance)*in.verticalUnitToSI},
        {"minimumAppliedM",useAdaptiveTerrain?QJsonValue(smallestTerrainTolerance*in.verticalUnitToSI):QJsonValue()},
        {"maximumAppliedM",useAdaptiveTerrain?QJsonValue(largestTerrainTolerance*in.verticalUnitToSI):QJsonValue()},
        {"largestErrorRatio",largestTerrainRatio}};

    out.metrics["cellPlanning"]=QJsonObject{{"unified",in.genOpts.unifiedCellPlanning},{"triangulationPasses",generationStats.triangulationPasses},
        {"quadCountFraction",quadCountFraction},{"quadAreaFraction",quadAreaFraction},{"automaticCandidates",plannedOpenCandidates},{"automaticAccepted",openBlocks},{"plannedPatches",generationStats.plannedPatches},
        {"repairedPatches",generationStats.repairedPatches},{"triangleFallbacks",generationStats.triangleFallbacks}};
    if(in.genOpts.verifiedSizing) out.metrics["sizingAudit"] = QJsonObject{
        {"version",1},{"mode",in.resolution?int(in.resolution->sizing):int(mesh::ResolutionSettings::Sizing::Verified)},{"complete",sizingAudit.complete},
        {"limitsSatisfied",sizingAudit.limitsSatisfied()},{"cellsChecked",qint64(sizingAudit.cellsChecked)},
        {"sharedFacesChecked",qint64(sizingAudit.facesChecked)},{"belowTarget",qint64(sizingAudit.belowTarget)},
        {"belowEdgeFloor",qint64(sizingAudit.belowEdgeFloor)},{"aboveMaximum",qint64(sizingAudit.aboveMaximum)},
        {"aboveFootprintMaximum",qint64(sizingAudit.aboveLocalMaximum)},{"transitionFaces",qint64(sizingAudit.transitionFaces)},
        {"largestAdjacentRatio",sizingAudit.largestAdjacentRatio},{"smallestNominalM",sizingAudit.smallestNominal*in.meshLinearUnitToSI},
        {"largestNominalM",sizingAudit.largestNominal*in.meshLinearUnitToSI},
        {"repairInserted",generationStats.sizingRepairInserted},{"repairPasses",generationStats.sizingRepairPasses},
        {"repairLimited",generationStats.sizingRepairLimited}};
    if (in.genOpts.verifiedSizing) {
        QJsonObject audit = out.metrics["sizingAudit"].toObject();
        audit.insert("allowedAdjacentRatio", allowedAdjacentRatio);
        if (treeLevelSteps) {
            audit.insert("baseTransitionFaces", qint64(baseSizingAudit.transitionFaces));
            audit.insert("baseLargestAdjacentRatio", baseSizingAudit.largestAdjacentRatio);
        }
        out.metrics["sizingAudit"] = audit;
    }
    out.metrics["coarsenRemoved"] = generationStats.coarsenRemoved;
    out.metrics["coarsenRejectedAngle"] = generationStats.coarsenRejectedAngle;
    out.metrics["coarsenRejectedSize"] = generationStats.coarsenRejectedSize;
    out.metrics["coarsenRejectedTerrain"] = generationStats.coarsenRejectedTerrain;
    out.metrics["coarsenRejectedEdge"] = generationStats.coarsenRejectedEdge;
    out.metrics["coarsenAttempts"] = generationStats.coarsenAttempts;
    out.metrics["coarsenHeightRejects"] = generationStats.coarsenHeightRejects;
    out.metrics["coarsenBoundAccepts"] = generationStats.coarsenBoundAccepts;
    out.metrics["coarsenExactQueries"] = generationStats.coarsenExactQueries;
    out.metrics["coarsenSkippedTerrain"] = generationStats.coarsenSkippedTerrain;
    out.metrics["coarsenSeconds"] = generationStats.coarsenSeconds;
    out.metrics["constraintSimplification"] = geometryMetrics;
    out.constraintPreview = std::move(constraintPreview);
    out.metrics["cells"] = result.triangles.size();
    out.metrics["status"] = QString::fromLatin1(meshkit::statusName(out.status));
    out.metrics["exceptionCellCount"] = exceptionCount;
    out.metrics["highlightedExceptionCells"] = out.exceptionCells.size();
    out.metrics["vertices"] = result.vertices.size();
    out.metrics["quads"] = outputQuads;
    out.metrics["triangles"] = result.triangles.size() - outputQuads;
    if (!generationStats.provenance.isEmpty())
        out.metrics["provenance"] = generationStats.provenance;
    if (useHierarchy)
        out.metrics["hierarchy"] = QJsonObject{
            {"levelsRequested", in.hierarchyLevels},
            {"levelsRun", hierarchy.levelsRun},
            {"finestLevel", hierarchy.finestLevel},
            {"toleranceM", in.hierarchyTolerance * in.verticalUnitToSI},
            {"baseCells", hierarchy.baseCells},
            {"baseVertices", hierarchy.baseVertices},
            {"cells", hierarchy.cells},
            {"verticesAdded", hierarchy.verticesAdded},
            {"midpointsFromTerrain", hierarchy.midpointsFromTerrain},
            {"redSplits", hierarchy.redSplits},
            {"aboveTolerance", hierarchy.aboveTolerance},
            {"unknownCoverage", hierarchy.unknownCoverage},
            {"maxResidual", hierarchy.maxResidual},
            {"finestEdge", std::isfinite(hierarchy.finestEdge) ? hierarchy.finestEdge : 0.0}};
    out.meshResult = std::move(result);
    out.generationStats = generationStats;
    out.terrainToleranceUsed = useAdaptiveTerrain ? in.terrainTolerance
                               : useHierarchy     ? in.hierarchyTolerance
                                                  : 0.0;
    out.verticalUnitToSI = in.verticalUnitToSI;
    out.coupling = std::move(coupling);
    out.meshPath = intendedMeshPath;
    out.outputMode = in.outputMode;
    out.corridorSources = std::move(corridors.resolvedSources);
    out.corridorSourceStamps = std::move(corridors.sourceStamps);
    out.meshUnitsSI = mesh::unitsHeaderIsSI(in.meshLinearUnitName);
    out.alignmentWarnings = std::move(alignmentWarnings);
    meshkit::Counts finalCounts;
    finalCounts.vertices = out.meshResult.vertices.size();
    finalCounts.quads = outputQuads;
    finalCounts.triangles = out.meshResult.triangles.size() - finalCounts.quads;
    finalCounts.inserted = generationStats.refineInserted;
    finalCounts.removed = generationStats.coarsenRemoved;
    reporter.complete(out.status, summary, finalCounts);
    promise.addResult(std::move(out));
}

// QtConcurrent stores an exception thrown by the worker into the future and
// rethrows it on the GUI thread at result() — uncaught, that terminates the
// application with no message. On Windows a large DEM can drive an allocation
// past the COMMIT limit (physical memory still ~50%), so std::bad_alloc here
// was killing the app "without warning" mid-thinning. Convert every exception
// into an ordinary failed PipelineResult; the dialog's progress label still
// names the stage that was running.
void MeshGenerationDialog::runMeshPipeline(QPromise<MeshGenerationDialog::PipelineResult> &promise,
                                           MeshGenerationDialog::PipelineInputs in)
{
    using PResult = MeshGenerationDialog::PipelineResult;
    mesh::PipelineReporter reporter(in.events);
    /**
     * @brief Append a failed PipelineResult after a caught worker exception. Argument `msg`: copied
     * diagnostic. Returns: no value; framework manages promise completion and adding the result can
     * itself allocate.
     */
    auto failWith = [&](const QString &msg) {
        PResult r;
        r.ok = false;
        r.errorMsg = msg;
        r.status =
            promise.isCanceled() ? meshkit::RunStatus::Cancelled : meshkit::RunStatus::Failed;
        reporter.complete(r.status, msg);
        promise.addResult(r);
    };
    try {
        runMeshPipelineImpl(promise, std::move(in));
    } catch (const std::bad_alloc &) {
        failWith(QObject::tr("Out of memory: the mesh pipeline exceeded available memory "
                             "(on Windows this is the commit limit, which can trip while "
                             "physical memory still shows headroom). Increase the grid "
                             "spacing, increase the terrain tolerance, or reduce the domain "
                             "extent, then try again."));
    } catch (const std::exception &e) {
        failWith(QObject::tr("Mesh pipeline failed: %1").arg(QString::fromUtf8(e.what())));
    } catch (...) {
        failWith(QObject::tr("Mesh pipeline failed with an unknown error."));
    }
}

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

void MeshGenerationDialog::updateCoupleableReadout()
{
    if (!m_coupleableReadout)
        return;
    SWMMModelLayer *layer = m_pw ? m_pw->modelLayer() : nullptr;
    if (!layer || !layer->engine()) {
        m_coupleableReadout->clear();
        return;
    }
    int total = 0, coupleable = 0;
    for (int c = SWMMModelLayer::CatJunctions; c <= SWMMModelLayer::CatDividers; ++c) {
        const auto cat = static_cast<SWMMModelLayer::Category>(c);
        for (int row = 0; row < layer->categoryCount(cat); ++row) {
            nodecoupling2d::State s;
            if (!layer->nodeCoupling2D(layer->objectNameAt(cat, row), &s))
                continue;
            ++total;
            coupleable += s.type != nodecoupling2d::None;
        }
    }
    m_coupleableReadout->setText(tr("%1 of %2 nodes coupleable").arg(coupleable).arg(total));
}

void MeshGenerationDialog::SizeOverlay::paintOverlay(QPainter &p, const SceneToPixel &toPixel) const
{
    // An image counts device pixels where a widget counts logical ones.
    const bool image = p.device()->devType() == QInternal::Image;
    const double scale = image ? p.device()->devicePixelRatioF() : 1;
    const QRectF view(0, 0, p.device()->width() / scale, p.device()->height() / scale);
    static constexpr QPointF behind(-100000, -100000); // GlobeView::toPixelCoords
    p.save();
    p.setRenderHint(QPainter::Antialiasing, false);
    QPolygonF pixels(4);
    for (qsizetype k = 0; k < squares.size(); ++k) {
        bool hidden = false;
        for (int c = 0; c < 4; ++c) {
            pixels[c] = toPixel(squares[k][c]);
            hidden = hidden || pixels[c] == behind;
        }
        if (hidden || !pixels.boundingRect().intersects(view))
            continue;
        QColor fill = colors[k];
        fill.setAlpha(70);
        p.setBrush(fill);
        p.setPen(QPen(colors[k], 1));
        p.drawPolygon(pixels);
    }
    p.restore();
}

/** @brief Repaint the overlays of the map and of the 3D view on it. */
static void invalidateMapOverlays(MapCanvas *canvas)
{
    canvas->invalidate(IMapSurface::Overlay, QStringLiteral("mesh-size-preview"));
    for (QObject *child : canvas->children())
        if (auto *view = dynamic_cast<IMapSurface *>(child))
            view->invalidate(IMapSurface::Overlay, QStringLiteral("mesh-size-preview"));
}

MeshGenerationDialog::MeshGenerationDialog(SWMMVisProjectWindow *pw, QWidget *parent)
    : QDialog(parent), m_pw(pw)
{
    setWindowTitle(tr("Generate 2D Mesh"));
    // Iteration 2 (D3) — naming wires the app-wide layout persistence.
    setObjectName(QStringLiteral("MeshGenerationDialog"));
    // Compact default — the tab pages scroll (see buildUi), so the window no
    // longer has to be tall enough to show the tallest page in full.
    resize(940, 700);
    setMinimumHeight(420);
    buildUi();
    m_dtmCombo->setObjectName(QStringLiteral("meshDtmCombo"));
    m_meshVertCRSCombo->setObjectName(QStringLiteral("meshVerticalUnitsCombo"));
    m_zFactorSpin->setObjectName(QStringLiteral("meshZFactorSpin"));
    m_includeConduits->setObjectName(QStringLiteral("meshConduitsBox"));
    m_includeSubcatch->setObjectName(QStringLiteral("meshSubcatchBox"));
    m_mapNodesAfterGen->setObjectName(QStringLiteral("meshMapNodesBox"));
    m_nodeFlattenSpin->setObjectName(QStringLiteral("meshFlattenSpin"));
    m_elevMethodCombo->setObjectName(QStringLiteral("meshElevationMethodCombo"));
    m_nnVariantCombo->setObjectName(QStringLiteral("meshNNVariantCombo"));
    m_idwPowerSpin->setObjectName(QStringLiteral("meshIdwPowerSpin"));
    m_minCellSizeSpin->setObjectName(QStringLiteral("meshMinCellSizeSpin"));
    m_quadRegionSubcatchEdit->setObjectName(QStringLiteral("meshRegionNamesEdit"));
    m_trimTurnSpin->setObjectName(QStringLiteral("meshTrimTurnSpin"));
    m_trimDeviationSpin->setObjectName(QStringLiteral("meshTrimDeviationSpin"));
    m_manningsValueSpin->setObjectName(QStringLiteral("meshManningsSpin"));
    m_initDepthSpin->setObjectName(QStringLiteral("meshInitialDepthSpin"));
    m_outputExternal->setObjectName(QStringLiteral("meshExternalBox"));
    m_outputInline->setObjectName(QStringLiteral("meshInlineBox"));
    m_meshPathEdit->setObjectName(QStringLiteral("meshOutputPathEdit"));
    m_cellSizeSpin->setProperty("meshDistance", true);
    m_minCellSizeSpin->setProperty("meshDistance", true);
    m_terrainTolSpin->setProperty("meshDistance", true);
    m_conduitStripSpin->setProperty("meshDistance", true);
    m_nodeFlattenSpin->setProperty("meshDistance", true);
    m_nodeMinSepSpin->setProperty("meshDistance", true);
    m_trimDeviationSpin->setProperty("meshDistance", true);
    m_initDepthSpin->setProperty("meshDistance", true);
    m_drawZoneSizeSpin->setProperty("meshDistance", true);
    m_dtmCombo->setProperty("meshLayerPicker", true);
    seedDefaults();
    restoreOptions();
    m_resolutionWidget->setTerrainAvailable(m_dtmCombo->currentData().value<void *>() != nullptr);

    // Keep suffix labels and defaults in sync if the user somehow changes
    // flow units while the dialog is open.
    connect(UnitSystem::instance(), &UnitSystem::unitsChanged, this,
            [this]() { updateUnitDisplay(); });
    if (m_pw) {
        // The project file always holds the current settings, also while the panel stays open.
        connect(m_pw.data(), &SWMMVisProjectWindow::aboutToSave, this,
                &MeshGenerationDialog::saveOptions);
        // Layers added or removed while the panel is open (a size zone just created, a
        // raster loaded): reread them once the canvas has settled.
        if (auto *canvas = m_pw->canvas()) {
            const auto later = [this] {
                if (!m_refreshQueued) {
                    m_refreshQueued = true;
                    QTimer::singleShot(0, this, [this] {
                        m_refreshQueued = false;
                        refreshLayers();
                    });
                }
            };
            connect(canvas, &MapCanvas::layerAdded, this, later);
            connect(canvas, &MapCanvas::layerRemoved, this, later);
        }
    }
    const auto stale = [this] {
        m_constraintPreview->markStale();
        if (m_sizePreviewBtn->isChecked())
            m_sizeTimer->start();
    };
    connect(m_constraintSources, &MeshConstraintSourcesWidget::policiesChanged, this, stale);
    // The layers table: a row's use or size.
    const auto sizesChanged = [this] {
        if (m_sizePreviewBtn->isChecked())
            m_sizeTimer->start();
    };
    connect(m_recipe, &QAbstractItemModel::dataChanged, this, sizesChanged);
    connect(m_recipe, &QAbstractItemModel::modelReset, this, sizesChanged);
    for (QWidget *widget : findChildren<QWidget *>()) {
        if (m_constraintSources->isAncestorOf(widget) || m_constraintPreview->isAncestorOf(widget) ||
            m_runLog->isAncestorOf(widget) || widget == m_sizePreviewBtn) continue;
        if (auto *spin = qobject_cast<QDoubleSpinBox *>(widget))
            connect(spin, &QDoubleSpinBox::valueChanged, this, stale);
        else if (auto *spin = qobject_cast<QSpinBox *>(widget))
            connect(spin, &QSpinBox::valueChanged, this, stale);
        else if (auto *combo = qobject_cast<QComboBox *>(widget))
            connect(combo, &QComboBox::currentIndexChanged, this, stale);
        else if (auto *button = qobject_cast<QAbstractButton *>(widget); button && button->isCheckable())
            connect(button, &QAbstractButton::toggled, this, stale);
        else if (auto *edit = qobject_cast<QLineEdit *>(widget))
            connect(edit, &QLineEdit::textChanged, this, stale);
    }
}

MeshGenerationDialog::~MeshGenerationDialog()
{
    if (m_watcher && m_watcher->isRunning())
        m_watcher->cancel();
    if (m_sizeWatcher)
        m_sizeWatcher->cancel();
    if (m_sizeOverlay && m_pw && m_pw->canvas()) {
        m_pw->canvas()->removeOverlay(m_sizeOverlay.get());
        invalidateMapOverlays(m_pw->canvas());
    }
    clearGenerationGuard();
}

void MeshGenerationDialog::clearGenerationGuard()
{
    for (const auto &connection : std::as_const(m_generationConnections))
        disconnect(connection);
    m_generationConnections.clear();
    m_generationModel.clear();
    m_generationEngine = nullptr;
    m_generationModelPath.clear();
}

void MeshGenerationDialog::beginGenerationGuard()
{
    clearGenerationGuard();
    m_generationInvalidated = false;
    if (!m_pw || !m_pw->modelLayer())
        return;
    m_generationModel = m_pw->modelLayer();
    m_generationEngine = m_generationModel->engine();
    m_generationModelPath = m_generationModel->modelFilePath();
    m_generationRevision = m_generationModel->editRevision();
    /**
     * @brief Mark the pending result stale after any observed input mutation. Takes no arguments
     * and returns no value; worker computation is not automatically canceled by this flag alone.
     */
    const auto invalidate = [this]() { m_generationInvalidated = true; };
    m_generationConnections << connect(m_pw.data(), &SWMMVisProjectWindow::aboutToClose, this,
                                       [this]() {
                                           m_generationInvalidated = true;
                                           if (m_watcher)
                                               m_watcher->cancel();
                                       });
    auto *model = m_generationModel.data();
    m_generationConnections << connect(model, &SWMMModelLayer::modelEdited, this, invalidate)
                            << connect(model, &SWMMModelLayer::attributeChanged, this, invalidate)
                            << connect(model, &SWMMModelLayer::geometryChanged, this, invalidate)
                            << connect(model, &SWMMModelLayer::optionsChanged, this, invalidate)
                            << connect(model, &SWMMModelLayer::dataObjectsChanged, this, invalidate)
                            << connect(model, &SWMMModelLayer::hydrographChanged, this, invalidate)
                            << connect(model, &SWMMModelLayer::controlRulesChanged, this,
                                       invalidate)
                            << connect(model, &SWMMModelLayer::transectChanged, this, invalidate)
                            << connect(model, &SWMMModelLayer::modelFilePathChanged, this,
                                       invalidate);
    if (auto *canvas = m_pw->canvas()) {
        m_generationConnections << connect(canvas, &MapCanvas::layerAdded, this, invalidate)
                                << connect(canvas, &MapCanvas::layerRemoved, this, invalidate);
        for (auto *layer : canvas->layers()) {
            m_generationConnections
                << connect(layer, &OpenSWMMVisLayer::srsChanged, this, invalidate)
                << connect(layer, &OpenSWMMVisLayer::extentChanged, this, invalidate);
            if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer))
                m_generationConnections
                    << connect(mesh, &SWMM2DMeshLayer::attributeChanged, this, invalidate)
                    << connect(mesh, &SWMM2DMeshLayer::meshEditsChanged, this, invalidate)
                    << connect(mesh, &SWMM2DMeshLayer::activeMeshChanged, this, invalidate);
            if (auto *features = qobject_cast<FeatureLayer *>(layer))
                m_generationConnections
                    << connect(features, &FeatureLayer::featuresChanged, this, invalidate)
                    << connect(features, &FeatureLayer::schemaChanged, this, invalidate);
            if (auto *vector = qobject_cast<GISVectorLayer *>(layer))
                m_generationConnections
                    << connect(vector, &GISVectorLayer::filePathChanged, this, invalidate)
                    << connect(vector, &GISVectorLayer::layerNameChanged, this, invalidate);
        }
    }
}

bool MeshGenerationDialog::generationOwnerIsCurrent() const
{
    return !m_generationInvalidated && m_pw && !m_pw->isClosing() && m_generationModel &&
           m_pw->modelLayer() == m_generationModel &&
           m_generationModel->engine() == m_generationEngine && m_generationEngine &&
           m_generationModel->modelFilePath() == m_generationModelPath &&
           m_generationModel->editRevision() == m_generationRevision;
}

void MeshGenerationDialog::reject()
{
    saveOptions();
    m_generationInvalidated = true;
    if (m_watcher)
        m_watcher->cancel();
    QDialog::done(m_meshApplied ? QDialog::Accepted : QDialog::Rejected);
}

void MeshGenerationDialog::keyPressEvent(QKeyEvent *event)
{
    const int key = event->key();
    if (!isWindow() &&
        (key == Qt::Key_Escape || key == Qt::Key_Return || key == Qt::Key_Enter)) {
        QWidget::keyPressEvent(event);
        return;
    }
    QDialog::keyPressEvent(event);
}

void MeshGenerationDialog::closeEvent(QCloseEvent *event)
{
    saveOptions();
    m_generationInvalidated = true;
    if (m_watcher)
        m_watcher->cancel();
    QDialog::closeEvent(event);
}

// ---------------------------------------------------------------------------
// UI build
// ---------------------------------------------------------------------------

/**
 * @brief Move a form row (label and field) and the @p notes full-width rows under it to @p to,
 * inserted from row @p at (appended when negative). The widgets move; none is deleted.
 * @param[in] field The row's field widget (a row's wrapper widget when it has one).
 */
static void moveFormRow(QWidget *field, QFormLayout *to, int notes = 0, int at = -1)
{
    auto *from = field && field->parentWidget()
                     ? qobject_cast<QFormLayout *>(field->parentWidget()->layout())
                     : nullptr;
    int row = -1;
    QFormLayout::ItemRole role;
    if (from)
        from->getWidgetPosition(field, &row, &role);
    if (row < 0)
        return;
    for (int i = 0; i <= notes && row < from->rowCount(); ++i) {
        const QFormLayout::TakeRowResult taken = from->takeRow(row);
        QWidget *label = taken.labelItem ? taken.labelItem->widget() : nullptr;
        QWidget *widget = taken.fieldItem ? taken.fieldItem->widget() : nullptr;
        delete taken.labelItem;
        delete taken.fieldItem;
        const int target = at < 0 ? to->rowCount() : at + i;
        if (label)
            to->insertRow(target, label, widget);
        else if (widget)
            to->insertRow(target, widget);
    }
}

void MeshGenerationDialog::buildUi()
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(8, 8, 8, 8);
    outer->setSpacing(6);

    // ── Pages (MESH_SIZE_ZONES_RIVER_QUADS_AND_DIALOG_REDESIGN_PLAN section E) ──
    // The shared settings page list, one page per step of meshing. Each page has its everyday
    // settings and an Advanced section. Preferences keeps the shared widget's own pages; this
    // copy moves their groups onto these pages and removes them.
    m_resolutionWidget = new MeshResolutionWidget(this);
    outer->addWidget(m_resolutionWidget, 1);
    struct Page {
        QWidget *widget = nullptr;
        QVBoxLayout *everyday = nullptr, *advanced = nullptr;
        QToolButton *toggle = nullptr;
        QWidget *advancedBody = nullptr;
    };
    const auto makePage = [this](const QString &name) {
        Page p;
        p.widget = new QWidget(this);
        p.widget->setObjectName(QStringLiteral("meshPage") + name);
        auto *v = new QVBoxLayout(p.widget);
        v->setContentsMargins(0, 0, 0, 0);
        p.everyday = new QVBoxLayout;
        v->addLayout(p.everyday, 1);
        p.toggle = new QToolButton(p.widget);
        p.toggle->setObjectName(QStringLiteral("meshAdvanced") + name);
        p.toggle->setText(tr("Advanced"));
        p.toggle->setCheckable(true);
        p.toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        p.toggle->setArrowType(Qt::RightArrow);
        v->addWidget(p.toggle);
        p.advancedBody = new QWidget(p.widget);
        p.advancedBody->setProperty("meshSectionToggle", QVariant::fromValue<QObject *>(p.toggle));
        p.advanced = new QVBoxLayout(p.advancedBody);
        p.advanced->setContentsMargins(0, 0, 0, 0);
        v->addWidget(p.advancedBody);
        p.advancedBody->hide();
        connect(p.toggle, &QToolButton::toggled, p.advancedBody,
                [toggle = p.toggle, body = p.advancedBody](bool on) {
                    body->setVisible(on);
                    toggle->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
                });
        return p;
    };
    const Page area = makePage(QStringLiteral("Area")), sizes = makePage(QStringLiteral("Sizes")),
               rivers = makePage(QStringLiteral("Rivers")),
               terrain = makePage(QStringLiteral("Terrain")),
               pipes = makePage(QStringLiteral("Pipes")),
               values = makePage(QStringLiteral("Values")), log = makePage(QStringLiteral("Log"));

    // Sources group
    {
        auto *g = new QGroupBox(tr("Terrain and mesh area"), this);
        auto *f = new QFormLayout(g);
        f->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
        // Vertical units and the Z conversion: Area and terrain → Advanced.
        auto *units = new QGroupBox(tr("Vertical units"), this);
        auto *fu = new QFormLayout(units);
        fu->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

        m_dtmCombo = new QComboBox(g);
        m_dtmCombo->setToolTip(tr("DTM raster used to sample vertex elevations and drive\n"
                                  "terrain-adaptive thinning. Optional — when set to (none)\n"
                                  "the mesh is generated without terrain Steiner points and\n"
                                  "vertex z is interpolated (IDW) from SWMM junction rim\n"
                                  "elevations (invert + maxDepth)."));
        f->addRow(tr("&DTM raster:"), m_dtmCombo);

        // Auto-detected DTM vertical unit (informational)
        m_dtmVertUnitLabel = new QLabel(tr("—"), g);
        m_dtmVertUnitLabel->setStyleSheet(openswmmvis::ui::theme::hintStyle());
        m_dtmVertUnitLabel->setToolTip(
            tr("Vertical unit detected from the DTM raster's embedded CRS metadata."));
        fu->addRow(tr("DTM vertical unit:"), m_dtmVertUnitLabel);

        // Output mesh vertical CRS
        m_meshVertCRSCombo = new QComboBox(g);
        m_meshVertCRSCombo->setToolTip(
            tr("Vertical unit for Z values written to the output mesh.\n"
               "It must be the unit the engine reads the mesh in: meters when the\n"
               "model's coordinate system is in meters (the mesh is written as SI),\n"
               "else the model's length unit (feet for US flow units).\n"
               "'Automatic' picks that unit and converts the DTM to it."));
        m_meshVertCRSCombo->addItem(tr("Automatic (as the engine reads the mesh)"),
                                    QStringLiteral("auto"));
        m_meshVertCRSCombo->addItem(tr("Meters (m)"), QStringLiteral("m"));
        m_meshVertCRSCombo->addItem(tr("Feet (ft)"), QStringLiteral("ft"));
        fu->addRow(tr("Mesh vertical unit:"), m_meshVertCRSCombo);

        // Z conversion factor — auto-populated, user-editable override.
        m_zFactorSpin = new QDoubleSpinBox(g);
        m_zFactorSpin->setRange(0.0001, 10000.0);
        m_zFactorSpin->setDecimals(6);
        m_zFactorSpin->setSingleStep(0.001);
        m_zFactorSpin->setValue(1.0);
        m_zFactorSpin->setToolTip(
            tr("Multiplication factor applied to every raw DTM Z value before\n"
               "it is written to the mesh.\n"
               "Auto-computed from the DTM vertical unit and the chosen mesh\n"
               "vertical unit; override here when the auto-detected value is wrong.\n"
               "MeshZ = DTM_Z \xc3\x97 factor"));
        fu->addRow(tr("Z conversion (\xc3\x97):"), m_zFactorSpin);

        // Update detected label, auto-select mesh unit, and recompute factor when DTM changes.
        connect(m_dtmCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
            auto *raster = qobject_cast<GISRasterLayer *>(
                static_cast<QObject *>(m_dtmCombo->currentData().value<void *>()));
            if (raster) {
                const QString unit = raster->detectVerticalUnit();
                m_dtmVertUnitLabel->setText(unit == QLatin1String("ft") ? tr("ft (feet)")
                                                                        : tr("m (meters)"));
            } else {
                m_dtmVertUnitLabel->setText(tr("—"));
            }
            // Elevation-interpolation options only apply with no DTM.
            if (m_elevInterpGroup)
                m_elevInterpGroup->setEnabled(raster == nullptr);
            if (m_resolutionWidget)
                m_resolutionWidget->setTerrainAvailable(raster != nullptr);
            updateZFactor();
        });

        connect(m_meshVertCRSCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this](int) { updateZFactor(); });

        m_domainLabel = new QLabel(g);
        m_domainLabel->setStyleSheet(openswmmvis::ui::theme::hintStyle());
        f->addRow(tr("Domain:"), m_domainLabel);

        area.everyday->addWidget(g);
        area.advanced->addWidget(units);
    }

    // Layers that shape the mesh (MESH_SIZE_ZONES_RIVER_QUADS_AND_DIALOG_REDESIGN_PLAN
    // section E): one row per layer, each with what it is used as.
    {
        auto *g = new QGroupBox(tr("Layers that shape the mesh"), this);
        auto *lay = new QVBoxLayout(g);

        m_recipe = new MeshRecipeModel(this);
        m_recipeTable = new QTableView(g);
        m_recipeTable->setObjectName(QStringLiteral("meshLayersTable"));
        m_recipeTable->setModel(m_recipe);
        m_recipeTable->setItemDelegate(new MeshRecipeDelegate(m_recipeTable));
        m_recipeTable->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_recipeTable->setSelectionMode(QAbstractItemView::SingleSelection);
        m_recipeTable->setEditTriggers(QAbstractItemView::AllEditTriggers);
        m_recipeTable->verticalHeader()->hide();
        m_recipeTable->horizontalHeader()->setSectionResizeMode(MeshRecipeModel::LayerColumn,
                                                                 QHeaderView::Stretch);
        for (int column : {int(MeshRecipeModel::UseColumn), int(MeshRecipeModel::SizeColumn),
                           int(MeshRecipeModel::ZColumn)})
            m_recipeTable->horizontalHeader()->setSectionResizeMode(
                column, QHeaderView::ResizeToContents);
        m_recipeTable->setMinimumHeight(150);
        m_recipeTable->setToolTip(
            tr("What each layer does to the mesh. Mesh area: the mesh covers these polygons "
               "(none: the model's bounding rectangle + 5%). Size zone: no cell touching a "
               "polygon is larger than the size. Region: outlines become cell edges and tag "
               "the cells; four-sided ones get quads. Break line and fixed point: cell edges "
               "and vertices. River or channel: rows of quads along selected lines."));
        lay->addWidget(m_recipeTable);
        connect(m_recipe, &QAbstractItemModel::dataChanged, this,
                [this] { syncCorridorEditor(); });
        connect(m_recipe, &QAbstractItemModel::modelReset, this,
                [this] { syncCorridorEditor(); });

        auto *drawRow = new QHBoxLayout;
        auto *drawZone = new QPushButton(tr("&Draw size zone on map"), g);
        drawZone->setObjectName(QStringLiteral("meshDrawZoneButton"));
        drawZone->setToolTip(
            tr("Draw a polygon on the map in the \"Mesh size zones\" layer. No cell touching it "
               "is larger than the size beside this button. The layer is created the first time."));
        m_drawZoneSizeSpin = new QDoubleSpinBox(g);
        m_drawZoneSizeSpin->setObjectName(QStringLiteral("meshDrawZoneSizeSpin"));
        m_drawZoneSizeSpin->setRange(0.001, 1e6);
        m_drawZoneSizeSpin->setDecimals(3);
        m_drawZoneSizeSpin->setToolTip(tr("Largest cell size in the next zone drawn."));
        drawRow->addWidget(drawZone);
        drawRow->addWidget(new QLabel(tr("Largest cell:"), g));
        drawRow->addWidget(m_drawZoneSizeSpin);
        drawRow->addStretch(1);
        lay->addLayout(drawRow);
        connect(drawZone, &QPushButton::clicked, this, [this] {
            if (m_watcher && m_watcher->isRunning())
                return;
            emit drawZoneRequested(drawZoneSizeM());
        });
        m_conditionBoundaryBox =
            new QCheckBox(tr("Simplify footprints to the minimum cell size"), g);
        m_conditionBoundaryBox->setObjectName(QStringLiteral("meshConditionBoundaryBox"));
        m_conditionBoundaryBox->setChecked(true);
        m_conditionBoundaryBox->setToolTip(tr(
            "Before meshing, fill holes narrower than the minimum cell size, cut back building "
            "detail thinner than it, close gaps narrower than it between buildings or the boundary, "
            "and drop vertices that add no shape. Corners stay square. Prevents tiny cells that "
            "slow the simulation; the log reports what changed."));
        lay->addWidget(m_conditionBoundaryBox);

        sizes.everyday->addWidget(g);

        // Corridor recipes (formerly the Corridors settings page): shown while a row is a
        // river or channel.
        m_corridorGroup = new QGroupBox(tr("Rivers and channels"), this);
        auto *corridorLayout = new QVBoxLayout(m_corridorGroup);
        if (m_pw && !m_pw->corridorRecipeLoadError().isEmpty()) {
            auto *warning = new QLabel(
                tr("The saved corridor recipe could not be loaded: %1\n"
                   "Review the source settings. Generating a new mesh can replace this recipe; canceling preserves it.")
                    .arg(m_pw->corridorRecipeLoadError()),
                m_corridorGroup);
            warning->setWordWrap(true);
            warning->setAccessibleName(tr("Saved corridor recipe needs review"));
            corridorLayout->addWidget(warning);
        }
        m_corridorSources = new CorridorSourcesWidget(m_corridorGroup);
        corridorLayout->addWidget(m_corridorSources);
        m_corridorGroup->setVisible(false);
        m_noRiversHint = new QLabel(
            tr("No layer is used as a river or channel. On Cell sizes, set a line layer's "
               "\"Use as\" to River or channel to fill it with rows of quads."),
            this);
        m_noRiversHint->setObjectName(QStringLiteral("meshNoRiversHint"));
        m_noRiversHint->setWordWrap(true);
        rivers.everyday->addWidget(m_noRiversHint);
        rivers.everyday->addWidget(m_corridorGroup);
    }

    // 1D geometry-influence group (Plan Part B — decoupled from coupling:
    // these checkboxes only shape the PSLG; the 1D↔2D coupling itself is
    // authored by the post-generation mapper / the toolbar's Remap action).
    {
        auto *g = new QGroupBox(tr("1D geometry influence (optional)"), this);
        auto *lay = new QVBoxLayout(g);
        // Rim, flatten radius and node separation: Pipes and nodes → Advanced.
        auto *nodeOptions = new QGroupBox(tr("Node vertices"), this);
        auto *nodeLay = new QVBoxLayout(nodeOptions);

        m_includeJunctions = new QCheckBox(
            tr("Nodes (junctions, inlets, outfalls, storage, dividers)  →  Steiner vertices  (tag = node id)"),
            g);
        m_includeJunctions->setObjectName(QStringLiteral("meshNodesAsVerticesBox"));
        m_includeJunctions->setToolTip(
            tr("Checked (default): force a mesh vertex at every node location —\n"
               "every node type except virtual junctions, which are split points\n"
               "on a conduit with no rim of their own. Node clusters that are\n"
               "close only for non-physical reasons (weir / orifice / pump\n"
               "endpoints) would force very small cells around them; the\n"
               "minimum node separation below demotes those to cell coupling.\n\n"
               "Uncheck to let mesh quality drive the cell sizes; nodes are\n"
               "coupled to the mesh afterwards (coincident → vertex, otherwise →\n"
               "containing cell)."));
        m_includeConduits =
            new QCheckBox(tr("Conduits  →  constraint segments  (marker = conduit id)"), g);
        m_includeSubcatch =
            new QCheckBox(tr("Subcatchments  →  triangle regions  (tag = subcatchment id)"), g);

        lay->addWidget(m_includeJunctions);

        // Node elevation source: interpolate to terrain (default) vs rim.
        m_nodesUseRim =
            new QCheckBox(tr("Use node rim elevation (invert + max depth) instead of terrain"), g);
        m_nodesUseRim->setObjectName(QStringLiteral("meshNodesUseRimBox"));
        m_nodesUseRim->setToolTip(
            tr("Checked (default): where the terrain is higher than a node's rim\n"
               "(invert + maximum depth from the SWMM model), the node vertex is\n"
               "lowered to the rim; where the terrain is at or below the rim, the\n"
               "terrain is kept. The rim never raises the ground.\n"
               "Unchecked: node vertices are interpolated from the DTM, like\n"
               "every other vertex.\n\n"
               "When no DTM is selected, nodes always use rim elevation and\n"
               "the rest of the mesh is interpolated (IDW) from those rims."));
        auto *rimRow = new QHBoxLayout;
        rimRow->setContentsMargins(20, 0, 0, 0); // indent under junctions row
        rimRow->addWidget(m_nodesUseRim);
        nodeLay->addLayout(rimRow);

        // Flatten radius: terrain within this distance of a rim node is forced
        // to the node's rim elevation, removing slivers from terrain/rim
        // misalignment.  Only meaningful when nodes use rim elevation.
        auto *flatRow = new QHBoxLayout;
        flatRow->setContentsMargins(20, 0, 0, 0);
        flatRow->addWidget(new QLabel(tr("Flatten terrain within radius:"), g));
        m_nodeFlattenSpin = new QDoubleSpinBox(g);
        m_nodeFlattenSpin->setRange(0.0, 1e9);
        m_nodeFlattenSpin->setDecimals(3);
        m_nodeFlattenSpin->setSingleStep(1.0);
        m_nodeFlattenSpin->setSpecialValueText(tr("(off)"));
        // suffix set by updateUnitDisplay()
        m_nodeFlattenSpin->setToolTip(
            tr("Radius around each rim node within which terrain higher than the\n"
               "node's rim is lowered to the rim (lower terrain is kept).  Prevents\n"
               "unnecessarily small triangles where the terrain and rim elevations\n"
               "disagree.  0 = off.  Applies only when nodes use rim elevation."));
        flatRow->addWidget(m_nodeFlattenSpin);
        flatRow->addStretch();
        nodeLay->addLayout(flatRow);

        // Minimum node separation: nodes closer than this to an already-kept
        // node are not pinned as mesh vertices — close pinned vertices force
        // tiny triangles in the initial constrained triangulation, before any
        // quality option can act.  Demoted nodes stay coupled via their
        // containing cell (post-generation mapper).
        auto *sepRow = new QHBoxLayout;
        sepRow->setContentsMargins(20, 0, 0, 0);
        m_nodeMinSepBox = new QCheckBox(tr("Enforce minimum node separation:"), g);
        m_nodeMinSepBox->setObjectName(QStringLiteral("meshMinNodeSepBox"));
        m_nodeMinSepBox->setToolTip(
            tr("When two nodes are closer than this distance, only the first\n"
               "(junctions → outfalls → storage → dividers, model order) keeps a\n"
               "pinned mesh vertex; the others are coupled to their containing\n"
               "CELL instead ([2D_TRIANGLE_NODE_MAP]).  Prevents clusters of tiny\n"
               "triangles where manholes sit centimeters apart.\n\n"
               "Requires \"Map model nodes to the mesh after generation\" so the\n"
               "demoted nodes still get coupled.  Note: if conduits are included\n"
               "as constraints, their endpoints can still pin vertices at node\n"
               "locations regardless of this setting."));
        m_nodeMinSepSpin = new QDoubleSpinBox(g);
        m_nodeMinSepSpin->setObjectName(QStringLiteral("meshMinNodeSepSpin"));
        m_nodeMinSepSpin->setRange(0.0, 1e9);
        m_nodeMinSepSpin->setDecimals(3);
        m_nodeMinSepSpin->setSingleStep(1.0);
        // suffix set by updateUnitDisplay()
        sepRow->addWidget(m_nodeMinSepBox);
        sepRow->addWidget(m_nodeMinSepSpin);
        sepRow->addStretch();
        nodeLay->addLayout(sepRow);

        lay->addWidget(m_includeConduits);
        lay->addWidget(m_includeSubcatch);

        /**
         * @brief Gate rim/flatten/minimum-separation controls from the node-influence draft
         * checkboxes. Takes no arguments and returns no value; disabled values are retained, no
         * engine coupling writes occur.
         */
        auto syncCoupling = [this] {
            const bool jc = m_includeJunctions->isChecked();
            m_nodesUseRim->setEnabled(jc);
            m_nodeFlattenSpin->setEnabled(jc && m_nodesUseRim->isChecked());
            m_nodeMinSepBox->setEnabled(jc);
            m_nodeMinSepSpin->setEnabled(jc && m_nodeMinSepBox->isChecked());
        };
        connect(m_includeJunctions, &QCheckBox::toggled, this, syncCoupling);
        connect(m_nodesUseRim, &QCheckBox::toggled, this, syncCoupling);
        connect(m_nodeMinSepBox, &QCheckBox::toggled, this, syncCoupling);
        syncCoupling();

        pipes.everyday->addWidget(g);
        pipes.advanced->addWidget(nodeOptions);
    }

    // 1D↔2D coupling group (Plan Part B) — the mapping itself, decoupled
    // from generation. Re-runnable anytime via the mesh toolbar.
    {
        auto *g = new QGroupBox(tr("1D ↔ 2D coupling"), this);
        auto *lay = new QVBoxLayout(g);
        // Which nodes couple: Pipes and nodes → Advanced.
        auto *which = new QGroupBox(tr("Nodes that couple"), this);
        auto *whichLay = new QVBoxLayout(which);
        m_mapNodesAfterGen = new QCheckBox(tr("Map model nodes to the mesh after generation "
                                              "(re-runnable from the Mesh toolbar)"),
                                           g);
        m_mapNodesAfterGen->setToolTip(
            tr("After the mesh is built, couple every SWMM node to it:\n"
               "nodes coincident with a mesh vertex use vertex coupling;\n"
               "other nodes inside the mesh couple to their containing cell\n"
               "(several nodes may share one cell — e.g. weir endpoints).\n"
               "Nodes outside the mesh are reported."));
        lay->addWidget(m_mapNodesAfterGen);

        m_mapOnlyCoupleable = new QCheckBox(tr("Map only coupleable nodes"), g);
        m_mapOnlyCoupleable->setChecked(true);
        m_mapOnlyCoupleable->setToolTip(
            tr("Skip nodes whose 2D coupling is \"Not coupleable\" (set per node, or the\n"
               "default for inlet and virtual junctions). Off maps every node."));
        auto *row = new QHBoxLayout;
        row->addWidget(m_mapOnlyCoupleable);
        auto *setBtn = new QPushButton(tr("Set coupleable…"), g);
        setBtn->setToolTip(tr("Choose which nodes may couple to the 2D surface, and "
                              "through what structure."));
        row->addWidget(setBtn);
        row->addStretch();
        whichLay->addLayout(row);
        m_coupleableReadout = new QLabel(g);
        whichLay->addWidget(m_coupleableReadout);
        connect(m_mapNodesAfterGen, &QCheckBox::toggled, m_mapOnlyCoupleable, &QWidget::setEnabled);
        connect(setBtn, &QPushButton::clicked, this, [this] {
            SWMMModelLayer *layer = m_pw ? m_pw->modelLayer() : nullptr;
            if (!layer)
                return;
            QStringList selected;
            if (m_pw->selectionManager())
                for (const SWMMObjectRef &r : m_pw->selectionManager()->selection())
                    if (r.objectType == SWMMObjectRef::Node)
                        selected.append(r.name);
            NodeCouplingSelectorDialog dlg(layer, selected, this);
            dlg.exec();
            updateCoupleableReadout();
        });
        updateCoupleableReadout();
        pipes.everyday->addWidget(g);
        pipes.advanced->addWidget(which);
    }

    // Elevation interpolation (no-DTM fallback) group
    {
        m_elevInterpGroup = new QGroupBox(tr("Elevation interpolation (no DTM)"), this);
        m_elevInterpGroup->setToolTip(
            tr("How mesh-vertex elevations are interpolated from the seed points\n"
               "(junction rims and 3D feature Z) when no DTM raster is selected.\n"
               "Ignored when a DTM is set."));
        auto *f = new QFormLayout(m_elevInterpGroup);

        m_elevMethodCombo = new QComboBox(m_elevInterpGroup);
        m_elevMethodCombo->addItem(tr("Inverse distance weighting (IDW)"),
                                   int(ElevInterpMethod::IDW));
        m_elevMethodCombo->addItem(tr("Natural neighbor"),
                                   int(ElevInterpMethod::NaturalNeighbour));
        f->addRow(tr("Method:"), m_elevMethodCombo);

        m_nnVariantCombo = new QComboBox(m_elevInterpGroup);
        m_nnVariantCombo->addItem(tr("Sibson (area-stealing)"), int(NNVariant::Sibson));
        m_nnVariantCombo->addItem(tr("Laplace (edge-ratio)"), int(NNVariant::Laplace));
        m_nnVariantCombo->setToolTip(tr("Sibson: smooth area-based natural-neighbor coordinates.\n"
                                        "Laplace: faster non-Sibsonian edge/distance ratio.\n"
                                        "Both fall back to IDW outside the seed convex hull."));
        f->addRow(tr("NN variant:"), m_nnVariantCombo);

        m_idwPowerSpin = new QDoubleSpinBox(m_elevInterpGroup);
        m_idwPowerSpin->setRange(0.1, 10.0);
        m_idwPowerSpin->setDecimals(2);
        m_idwPowerSpin->setSingleStep(0.5);
        m_idwPowerSpin->setToolTip(
            tr("Shepard exponent p for IDW: weight = 1 / distance^p.\n"
               "Higher p → sharper, more local influence. Default 2.\n"
               "Also used as the natural-neighbor fallback outside the hull."));
        f->addRow(tr("IDW power:"), m_idwPowerSpin);

        /**
         * @brief Show the NN weighting choice only as enabled for natural-neighbor mode. Takes no
         * arguments and returns no value; IDW exponent remains available for fallback.
         */
        auto syncElevInterp = [this] {
            const bool nn =
                m_elevMethodCombo->currentData().toInt() == int(ElevInterpMethod::NaturalNeighbour);
            m_nnVariantCombo->setEnabled(nn);
        };
        connect(m_elevMethodCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [syncElevInterp](int) { syncElevInterp(); });
        syncElevInterp();

        area.advanced->addWidget(m_elevInterpGroup);
    }

    // The shared widget's controls, as the dialog names them.
    m_cellSizeSpin = m_resolutionWidget->feature;
    m_sizeRatioSpin = m_resolutionWidget->transition;
    m_minCellSizeSpin = m_resolutionWidget->minimum;
    m_terrainTolSpin = m_resolutionWidget->tolerance;
    m_terrainModeCombo = m_resolutionWidget->terrainMode;
    m_terrainReferenceCombo = m_resolutionWidget->reference;
    m_terrainBreaklinesBox = m_resolutionWidget->alignTerrain;
    m_refineFeaturesBox = m_resolutionWidget->refineFeatures;
    m_maxBreaklinesSpin = m_resolutionWidget->maxBreaklines;
    m_terrainReportLabel = m_resolutionWidget->report;
    auto *localTargets = m_resolutionWidget->findChild<QLabel *>("meshLocalTargetsLink");
    localTargets->setText(tr(
        "Local targets: size zones, regions and rivers in the <a href=\"layers\">layers table</a>."));
    localTargets->show();
    connect(localTargets, &QLabel::linkActivated, this, [this] { showControl(m_recipeTable); });
    connect(m_terrainReportLabel, &QLabel::linkActivated, this, [this] {
        if (!m_pw)
            return;
        const auto last = m_pw->meshGenerationOptions().value("lastRun").toObject();
        auto *box = new QMessageBox(QMessageBox::Information, tr("Previous mesh results"),
                                    last.value("summary").toString(), QMessageBox::Ok, this);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->show();
    });

    // Shape
    {
        auto *g = new QGroupBox(tr("Cell shape"), this);
        auto *f = new QFormLayout(g);
        f->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);

        // Triangles everywhere, quads only in aligned strips
        // (MESH_TRIANGLE_ENGINE_PLAN_2026-09-30.md D10–D12).
        m_minAngleSpin = new QDoubleSpinBox(g);
        m_minAngleSpin->setObjectName(QStringLiteral("meshMinAngleSpin"));
        m_minAngleSpin->setRange(20.0, 33.0);
        m_minAngleSpin->setDecimals(1);
        m_minAngleSpin->setSuffix(QStringLiteral("°"));
        m_minAngleSpin->setToolTip(tr(
            "Requested minimum triangle angle. Above 30 degrees with near-equilateral seeding, "
            "and near 33 degrees in any case, refinement can multiply the cell count and spend "
            "the budget before terrain refinement. Small input angles, fixed strip edges, the "
            "cascade floor and the cell budget can prevent the target from being reached."));
        f->addRow(tr("Minimum &angle:"), m_minAngleSpin);
        m_qualityOrderBox = new QCheckBox(tr("Prioritize worst triangle angles"), g);
        m_qualityOrderBox->setObjectName(QStringLiteral("meshQualityOrderBox"));
        m_qualityOrderBox->setChecked(true);
        m_qualityOrderBox->setToolTip(tr(
            "Process poor angles first to reduce unnecessary refinement. Uncheck to compare the previous insertion order."));
        f->addRow(m_qualityOrderBox);
        m_latticeSeedingBox =
            new QCheckBox(tr("Seed near-equilateral points before refinement"), g);
        m_latticeSeedingBox->setObjectName(QStringLiteral("meshLatticeSeedingBox"));
        m_latticeSeedingBox->setChecked(true);
        m_latticeSeedingBox->setToolTip(tr(
            "Fill open areas with hexagonal point lattices graded by the size field, so triangles "
            "start near equilateral instead of being shaped only by refinement."));
        f->addRow(m_latticeSeedingBox);
        m_smoothingSpin = new QSpinBox(g);
        m_smoothingSpin->setObjectName(QStringLiteral("meshSmoothingSpin"));
        m_smoothingSpin->setRange(0, 10);
        m_smoothingSpin->setValue(4);
        m_smoothingSpin->setSpecialValueText(tr("off"));
        m_smoothingSpin->setToolTip(
            tr("Passes that move free vertices toward the center of their neighbors when that "
               "improves the worst angle around them. Vertices on constraints never move."));
        f->addRow(tr("&Smoothing passes:"), m_smoothingSpin);
        m_shapePassesSpin = new QSpinBox(g);
        m_shapePassesSpin->setObjectName(QStringLiteral("meshShapePassesSpin"));
        m_shapePassesSpin->setRange(0, 10);
        m_shapePassesSpin->setValue(3); // D8: on for new recipes
        m_shapePassesSpin->setSpecialValueText(tr("off"));
        m_shapePassesSpin->setToolTip(
            tr("After thinning, passes that move free vertices toward equilateral triangles, "
               "kept only where the cell sizes, the terrain tolerance and the slope match still "
               "hold. Vertices on constraints and channel quads never move."));
        f->addRow(tr("Shape &passes:"), m_shapePassesSpin);

        sizes.advanced->addWidget(g);
    }

    {
        auto *g = new QGroupBox(tr("Quad regions and strips"), this);
        auto *f = new QFormLayout(g);
        f->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);

        m_quadModeCombo = new QComboBox(g);
        m_quadModeCombo->setObjectName(QStringLiteral("meshQuadModeCombo"));
        m_quadModeCombo->addItems({tr("Off (triangles only)"), tr("Corridors and strips"),
                                   tr("Corridors, strips and open blocks")});
        m_quadModeCombo->setCurrentIndex(2);
        m_quadModeCombo->setToolTip(tr(
            "Where the mesh uses quads; triangles fill everywhere else and every join is exact. "
            "Corridors and strips: selected corridors and streets or ditches between facing break "
            "lines (each with its own option). Unified planning places open blocks from the size field "
            "before triangulating the remaining area. Legacy routing uses a triangle pilot pass. "
            "Preferred blocks fall back to triangles when they conflict with constraints or limits. "
            "Off disables every generated quad source; region outlines, tags and local sizes "
            "still apply. A prebuilt quad patch must be removed or quads enabled. "
            "No mode promises a fixed percentage of quads."));
        f->addRow(tr("&Quads:"), m_quadModeCombo);
        m_requireMappedRegions=new QCheckBox(tr("Require mapped quads in selected regions"),g);
        m_requireMappedRegions->setObjectName("meshRequireMappedRegions");
        m_requireMappedRegions->setToolTip(tr("Requires unified planning. Every selected region must produce a conforming mapped patch within the requested size, shape and terrain limits. A feature with cells=triangles overrides this default; cells=required_quads sets an individual hard requirement. Global triangles-only conflicts with required mapped quads."));
        connect(m_requireMappedRegions,&QCheckBox::toggled,this,[this](bool required){
            if(required)m_resolutionWidget->cellPlanning->setCurrentIndex(int(mesh::ResolutionSettings::CellPlanning::Unified));
        });
        f->addRow(m_requireMappedRegions);

        m_streetQuadsBox =
            new QCheckBox(tr("Quads between facing break lines (streets, ditches)"), g);
        m_streetQuadsBox->setObjectName(QStringLiteral("meshStreetQuadsBox"));
        m_streetQuadsBox->setToolTip(
            tr("Where two terrain break lines run side by side with lower ground "
               "between them — the curbs of a street, the banks of a ditch — the "
               "cells between them are rows of quads along the feature. Needs a "
               "DTM and a terrain tolerance; everywhere else the mesh is "
               "triangles."));
        f->addRow(m_streetQuadsBox);

        m_conduitStripSpin = new QDoubleSpinBox(g);
        m_conduitStripSpin->setObjectName(QStringLiteral("meshConduitStripSpin"));
        m_conduitStripSpin->setRange(0.0, 1e6);
        m_conduitStripSpin->setDecimals(3);
        m_conduitStripSpin->setSpecialValueText(tr("(off)"));
        m_conduitStripSpin->setToolTip(
            tr("Width of a strip of quads laid along every conduit, the conduit "
               "on its middle row. Each strip stops one to four widths short of "
               "the conduit's ends so strips never meet at a junction; a strip "
               "that would cross or crowd another feature is left out and the "
               "conduit stays a line of triangle edges. Narrow strips force small cells even "
               "when the minimum target is larger. Set the width to off to retain plain "
               "constrained edges without strip rows."));
        f->addRow(tr("Conduit &quad strip width:"), m_conduitStripSpin);

        m_conduitStripShapeSpin = new QDoubleSpinBox(g);
        m_conduitStripShapeSpin->setObjectName(QStringLiteral("meshConduitStripShapeSpin"));
        m_conduitStripShapeSpin->setRange(1.0, 5.0);
        m_conduitStripShapeSpin->setDecimals(1);
        m_conduitStripShapeSpin->setSingleStep(0.5);
        m_conduitStripShapeSpin->setValue(2.0);
        m_conduitStripShapeSpin->setToolTip(
            tr("Largest length over width of a conduit strip's cells: 2 makes them at most twice "
               "as long as wide, 3 three times. The cell size along the conduit still caps the "
               "length."));
        f->addRow(tr("Conduit strip cell &shape:"), m_conduitStripShapeSpin);

        m_quadRegionSubcatchEdit = new QLineEdit(g);
        m_quadRegionSubcatchEdit->setPlaceholderText(tr("comma-separated subcatchment IDs"));
        m_quadRegionSubcatchEdit->setToolTip(
            tr("Subcatchment polygons whose rings become cell boundaries, tagged "
               "subcatch_<ID>; four-sided ones are filled with aligned quads. An "
               "unknown ID stops generation with an error."));
        // Subcatchment regions: Pipes and nodes → Advanced.
        auto *regions = new QGroupBox(tr("Subcatchment regions"), this);
        auto *fr = new QFormLayout(regions);
        fr->addRow(tr("Subcatchments:"), m_quadRegionSubcatchEdit);
        pipes.advanced->addWidget(regions);
        // Patch planning comes from the shared widget's Quads and regions page.
        moveFormRow(m_resolutionWidget->cellPlanning, f, 1);
        rivers.advanced->addWidget(g);
    }

    // Boundaries
    {
        auto *g = new QGroupBox(tr("Boundaries"), this);
        auto *f = new QFormLayout(g);
        f->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);

        m_geometryModeCombo = new QComboBox(g);
        m_geometryModeCombo->setObjectName("meshGeometryPolicy");
        m_geometryModeCombo->addItems({tr("Use existing trimming settings"),
                                       tr("Preserve authored geometry"),
                                       tr("Bounded simplification")});
        m_geometryModeCombo->setToolTip(tr(
            "This is the default for sources without overrides. Preserve keeps authored vertices and holes; bounded simplification removes redundant vertices within the limits below. Source settings and feature attributes can override the default. Legacy retains saved trimming and footprint generalization."));
        f->addRow(tr("Default geometry policy:"), m_geometryModeCombo);
        m_geometryZSpin = new QDoubleSpinBox(g);
        m_geometryZSpin->setObjectName("meshGeometryZTolerance");
        m_geometryZSpin->setProperty("meshDistance", true);
        m_geometryZSpin->setRange(0, 1e9);
        m_geometryZSpin->setDecimals(6);
        m_geometryZSpin->setToolTip(tr(
            "Maximum change from authored line elevations; zero preserves exact elevations. Uses the displayed model length unit."));
        f->addRow(tr("Maximum elevation deviation:"), m_geometryZSpin);
        m_geometryAreaSpin = new QDoubleSpinBox(g);
        m_geometryAreaSpin->setObjectName("meshGeometryAreaPercent");
        m_geometryAreaSpin->setRange(0, 100);
        m_geometryAreaSpin->setDecimals(4);
        m_geometryAreaSpin->setValue(.1);
        m_geometryAreaSpin->setSuffix(" %");
        f->addRow(tr("Maximum ring area change:"), m_geometryAreaSpin);
        auto syncGeometry = [this] {
            const bool legacy = m_geometryModeCombo->currentIndex() == 0;
            const bool bounded = m_geometryModeCombo->currentIndex() == 2;
            m_conditionBoundaryBox->setEnabled(legacy);
            m_geometryZSpin->setEnabled(bounded);
            m_geometryAreaSpin->setEnabled(bounded);
            if (m_trimTurnSpin) {
                m_trimTurnSpin->setEnabled(legacy || bounded);
                m_trimTurnSpin->setSpecialValueText(legacy ? tr("(off)") : tr("(collinear only)"));
            }
            if (m_trimDeviationSpin)
                m_trimDeviationSpin->setEnabled(legacy || bounded);
            if (m_constraintSources) {
                m_constraintSources->setEnabled(!legacy);
                mesh::ConstraintSimplificationPolicy defaults;
                defaults.mode = bounded ? mesh::ConstraintSimplificationPolicy::Mode::Simplify
                                         : mesh::ConstraintSimplificationPolicy::Mode::Preserve;
                const double toSI = UnitSystem::instance()->isSI() ? 1. : .3048;
                defaults.maxDeviation = (m_trimDeviationSpin && m_trimDeviationSpin->value() > 0
                    ? m_trimDeviationSpin->value() : .1 * m_minCellSizeSpin->value()) * toSI;
                defaults.maxZDeviation = m_geometryZSpin->value() * toSI;
                defaults.maxTurnDegrees = m_trimTurnSpin ? m_trimTurnSpin->value() : 0;
                defaults.maxAreaChangeFraction = m_geometryAreaSpin->value() / 100;
                m_constraintSources->setDefaults(defaults);
            }
            if (m_previewBtn) m_previewBtn->setEnabled(!legacy && !m_watcher);
        };
        connect(m_geometryModeCombo, &QComboBox::currentIndexChanged, this,
                [syncGeometry] { syncGeometry(); });
        syncGeometry();
        m_trimTurnSpin = new QDoubleSpinBox(g);
        m_trimTurnSpin->setRange(0.0, 45.0);
        m_trimTurnSpin->setDecimals(1);
        m_trimTurnSpin->setSuffix(QStringLiteral("°"));
        m_trimTurnSpin->setSpecialValueText(tr("(off)"));
        m_trimTurnSpin->setToolTip(
            tr("Drop a boundary, hole or auxiliary-line vertex where the line "
               "turns by less than this. Conduit alignments and junctions are "
               "never trimmed."));
        f->addRow(tr("Trim boundary &vertices: max turn:"), m_trimTurnSpin);

        m_trimDeviationSpin = new QDoubleSpinBox(g);
        m_trimDeviationSpin->setRange(0.0, 1e9);
        m_trimDeviationSpin->setDecimals(3);
        m_trimDeviationSpin->setSpecialValueText(tr("(cell size / 10)"));
        m_trimDeviationSpin->setToolTip(
            tr("Trimming may never move a line further than this from its "
               "original vertices."));
        f->addRow(tr("Trim boundary vertices: max &deviation:"), m_trimDeviationSpin);

        // Its own page: together with the defaults above it does not fit one
        // page without scrolling.
        auto *sources = new QGroupBox(tr("Source-specific limits"), this);
        auto *sourceLayout = new QVBoxLayout(sources);
        // The policy that disables these limits is on another page, so say
        // which one and link to it.
        auto *policyHint = new QLabel(
            tr("Source limits are not used with \"Use existing trimming settings\". Choose "
               "another default geometry policy on <a href=\"boundaries\">Boundaries</a> to "
               "edit them."),
            sources);
        policyHint->setObjectName("meshSourceLimitsPolicyHint");
        policyHint->setTextFormat(Qt::RichText);
        policyHint->setWordWrap(true);
        connect(policyHint, &QLabel::linkActivated, this,
                [this] { showControl(m_geometryModeCombo); });
        sourceLayout->addWidget(policyHint);
        m_constraintSources = new MeshConstraintSourcesWidget(sources);
        m_constraintSources->setObjectName("meshConstraintSources");
        sourceLayout->addWidget(m_constraintSources);
        const auto syncPolicyHint = [this, policyHint] {
            policyHint->setHidden(m_geometryModeCombo->currentIndex() != 0);
        };
        connect(m_geometryModeCombo, &QComboBox::currentIndexChanged, policyHint, syncPolicyHint);
        syncPolicyHint();
        for (auto *spin : {m_trimTurnSpin, m_trimDeviationSpin, m_geometryZSpin,
                           m_geometryAreaSpin, m_minCellSizeSpin})
            connect(spin, &QDoubleSpinBox::valueChanged, this, [syncGeometry] { syncGeometry(); });
        syncGeometry();

        area.advanced->addWidget(g);
        area.advanced->addWidget(sources);
    }
    {
        auto *g = new QGroupBox(tr("Large meshes"), this);
        auto *f = new QFormLayout(g);
        m_maxCellsSpin = new QSpinBox(g);
        m_maxCellsSpin->setObjectName(QStringLiteral("meshMaxCellsSpin"));
        m_maxCellsSpin->setRange(1000, 100'000'000);
        m_maxCellsSpin->setSingleStep(1'000'000);
        m_maxCellsSpin->setValue(20'000'000);
        m_maxCellsSpin->setGroupSeparatorShown(true);
        m_maxCellsSpin->setToolTip(tr(
            "Stop with a reported limit if refinement reaches this cell budget. A capped mesh may not meet terrain or quality requirements."));
        f->addRow(tr("Cell budget:"), m_maxCellsSpin);
        m_terrainCacheSpin = new QSpinBox(g);
        m_terrainCacheSpin->setObjectName(QStringLiteral("meshTerrainCacheSpin"));
        m_terrainCacheSpin->setRange(0, 65536);
        m_terrainCacheSpin->setValue(0);
        m_terrainCacheSpin->setSpecialValueText(tr("Automatic"));
        m_terrainCacheSpin->setSuffix(tr(" MiB"));
        m_terrainCacheSpin->setToolTip(tr(
            "Memory per terrain cache (DEM tiles and feature mask). Automatic uses one eighth of physical memory, from 256 MiB to 8 GiB. A larger cache is faster on large DEMs and does not change the mesh. Large feature masks spill to disk. The mesh, feature chains and terrain summaries use additional memory."));
        f->addRow(tr("Terrain cache:"), m_terrainCacheSpin);
        log.advanced->addWidget(g);
    }

    // The shared widget's own groups, moved onto the pages (plan section 12.2).
    {
        MeshResolutionWidget *r = m_resolutionWidget;
        // Its two collapsible parts (advanced terrain and coarsening settings) open for
        // showControl() as the pages' Advanced sections do.
        for (auto *tool : r->findChildren<QToolButton *>()) {
            auto *form = tool->isCheckable() && tool->parentWidget()
                             ? qobject_cast<QFormLayout *>(tool->parentWidget()->layout())
                             : nullptr;
            int row = -1;
            QFormLayout::ItemRole role;
            if (form)
                form->getWidgetPosition(tool, &row, &role);
            if (QLayoutItem *body = row >= 0 ? form->itemAt(row + 1, QFormLayout::SpanningRole)
                                             : nullptr;
                body && body->widget())
                body->widget()->setProperty("meshSectionToggle", QVariant::fromValue<QObject *>(tool));
        }
        // Cell sizes: smallest, largest and transition stay; the sizing rules go to Advanced.
        auto *rules = new QGroupBox(tr("Sizing rules"), this);
        auto *rulesForm = new QFormLayout(rules);
        rulesForm->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
        rulesForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
        moveFormRow(r->sizingMode, rulesForm, 1);
        moveFormRow(r->minimumEdgeMode->parentWidget(), rulesForm, 1);
        sizes.everyday->insertWidget(0, r->minimum->parentWidget());
        sizes.advanced->insertWidget(0, rules);
        sizes.advanced->addWidget(r->refineFeatures->parentWidget());
        // Terrain fit: the tolerance rule, reference and averaging join the advanced terrain
        // settings; break-line detection goes to Advanced; coarsening is "thin flat ground".
        auto *details = qobject_cast<QFormLayout *>(r->terrainReferenceSize->parentWidget()->layout());
        moveFormRow(r->terrainToleranceScaling, details, 0, 0);
        moveFormRow(r->reference, details, 1, 1);
        moveFormRow(r->averagingMode->parentWidget(), details, 0, 3);
        auto *detection = new QGroupBox(tr("Break-line detection"), this);
        auto *detectionForm = new QFormLayout(detection);
        detectionForm->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
        moveFormRow(r->breaklineMode->parentWidget(), detectionForm);
        moveFormRow(r->minimumBreaklineMode->parentWidget(), detectionForm);
        moveFormRow(r->maxBreaklines, detectionForm);
        auto *thinning = qobject_cast<QGroupBox *>(r->coarsenEnabled->parentWidget());
        thinning->setTitle(tr("Thin flat ground"));
        m_slopeMatchSpin = new QDoubleSpinBox(thinning);
        m_slopeMatchSpin->setObjectName(QStringLiteral("meshSlopeMatchSpin"));
        m_slopeMatchSpin->setRange(0, 45);
        m_slopeMatchSpin->setDecimals(1);
        m_slopeMatchSpin->setSingleStep(0.5);
        m_slopeMatchSpin->setSuffix(QStringLiteral("°"));
        m_slopeMatchSpin->setSpecialValueText(tr("off"));
        m_slopeMatchSpin->setValue(0);
        m_slopeMatchSpin->setToolTip(
            tr("Thinning keeps a vertex when removing it would tilt a cell more than this angle "
               "away from the terrain's slope under it, so gentle swales and road crowns stay "
               "even where they are within the elevation tolerance. Needs adaptive terrain "
               "fitting on a terrain raster."));
        if (auto *form = qobject_cast<QFormLayout *>(thinning->layout()))
            form->addRow(tr("Slope &match:"), m_slopeMatchSpin);
        else
            thinning->layout()->addWidget(m_slopeMatchSpin);
        terrain.everyday->addWidget(r->reference->parentWidget()->parentWidget());
        terrain.everyday->addWidget(r->alignTerrain->parentWidget());
        terrain.everyday->addWidget(thinning);
        terrain.advanced->addWidget(detection);
        for (const QString &old : {tr("Cell size"), tr("Local refinement"), tr("Terrain accuracy"),
                                   tr("Terrain features"), tr("Cell shape"), tr("Quads and regions")})
            r->removeSettingsPage(old);
        if (auto *dock = r->findChild<QDockWidget *>(QStringLiteral("meshSettingsNavigationDock")))
            dock->setWindowTitle(tr("Steps"));
    }

    // ================================================================
    // Tab 3 — Hydraulics
    // Uniform per-cell seeds only. Spatially varying values are assigned
    // after generation from the Mesh 2D ribbon, against real cells the user
    // can see and select.
    // ================================================================

    {
        auto *g = new QGroupBox(tr("Initial cell values"), this);
        auto *groupVBox = new QVBoxLayout(g);
        auto *form = new QFormLayout;
        groupVBox->addLayout(form);

        m_manningsValueSpin = new QDoubleSpinBox(g);
        m_manningsValueSpin->setRange(0.001, 1.0);
        m_manningsValueSpin->setDecimals(4);
        m_manningsValueSpin->setSingleStep(0.005);
        m_manningsValueSpin->setToolTip(tr("Manning's roughness written to every generated cell "
                                           "([2D_TRIANGLES] MANNINGS_N)."));
        form->addRow(tr("Roughness (Manning's n):"), m_manningsValueSpin);

        const QString dLbl =
            m_pw && m_pw->unitSystem() ? m_pw->unitSystem()->depthLabel() : QStringLiteral("m");
        m_initModeCombo = new QComboBox(g);
        m_initModeCombo->setObjectName(QStringLiteral("meshInitialConditionCombo"));
        m_initModeCombo->addItem(tr("Depth"));
        m_initModeCombo->addItem(tr("Water surface elevation (HGL)"));
        m_initModeCombo->setToolTip(
            tr("How the initial water on the mesh is specified: as a depth above each cell's "
               "bed, or as a water surface elevation. With an elevation, cells whose bed is "
               "above it start dry."));

        m_initDepthSpin = new QDoubleSpinBox(g);
        m_initDepthSpin->setRange(0.0, 1000.0);
        m_initDepthSpin->setDecimals(4);
        m_initDepthSpin->setSingleStep(0.05);
        m_initDepthSpin->setSuffix(QStringLiteral(" ") + dLbl);
        m_initDepthSpin->setToolTip(tr("Standing water depth written to every generated cell "
                                       "([2D_TRIANGLES] INIT_DEPTH). 0 starts the surface dry."));
        // Mode and value share one row so the tab keeps its height.
        auto *initRow = new QHBoxLayout;
        initRow->setContentsMargins(0, 0, 0, 0);
        initRow->addWidget(m_initModeCombo);
        initRow->addWidget(m_initDepthSpin, 1);
        form->addRow(tr("Initial condition:"), initRow);
        connect(m_initModeCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
            const bool hgl = index == 1;
            // Elevations may be negative; depths may not.
            m_initDepthSpin->setRange(hgl ? -100000.0 : 0.0, hgl ? 100000.0 : 1000.0);
            m_initDepthSpin->setToolTip(
                hgl ? tr("Water surface elevation written to every generated cell "
                         "([2D_INITIAL_HGL]), on the same datum as the mesh elevations. A cell "
                         "whose bed is above it starts dry.")
                    : tr("Standing water depth written to every generated cell "
                         "([2D_TRIANGLES] INIT_DEPTH). 0 starts the surface dry."));
            if (m_regionDefaults)
                m_regionDefaults->setInitialConditionIsHgl(hgl);
        });

        // ── Region defaults (GG0d, GUI plan §3.3) ────────────────────
        // The two spin boxes above remain the '*' row's editors — the table
        // mirrors them read-only — so a user who never touches the table
        // produces exactly the mesh and the file this dialog produced before
        // the table existed.
        m_regionDefaults = new MeshRegionDefaultsWidget(g);
        m_regionDefaults->setDepthUnit(dLbl);
        m_regionDefaults->setStarHydraulics(m_manningsValueSpin->value(), m_initDepthSpin->value());
        connect(m_manningsValueSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
            m_regionDefaults->setStarHydraulics(v, m_initDepthSpin->value());
        });
        connect(m_initDepthSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
            m_regionDefaults->setStarHydraulics(m_manningsValueSpin->value(), v);
        });
        // Subcatchments are the only source of mesh::RegionMarker today, so
        // that one checkbox decides whether the table has region rows at all.
        connect(m_includeSubcatch, &QCheckBox::toggled, this,
                &MeshGenerationDialog::refreshRegionRows);
        groupVBox->addWidget(m_regionDefaults, 1);

        auto *hint = new QLabel(tr("Assign spatially varying values after generation from the "
                                   "Mesh 2D tab: select cells and edit them directly, or use "
                                   "Cell Data to sample a raster or shapefile field."),
                                g);
        hint->setWordWrap(true);
        hint->setEnabled(false);
        groupVBox->addWidget(hint);

        values.everyday->addWidget(g, 1);
    }

    m_runLog = new MeshRunLogWidget(this);
    log.everyday->addWidget(m_runLog, 1);
    m_constraintPreview = new MeshConstraintPreviewWidget(this);
    m_constraintPreview->setObjectName("meshConstraintPreview");

    const auto addPage = [this](const QString &title, const Page &p, bool scrolls) {
        p.toggle->setVisible(!p.advanced->isEmpty());
        m_resolutionWidget->addSettingsPage(title, p.widget, scrolls);
    };
    addPage(tr("Area and terrain"), area, true);
    addPage(tr("Cell sizes"), sizes, true);
    addPage(tr("Rivers and channels"), rivers, true);
    addPage(tr("Terrain fit"), terrain, true);
    addPage(tr("Pipes and nodes"), pipes, true);
    addPage(tr("Cell values"), values, true);
    addPage(tr("Run log"), log, false);
    m_resolutionWidget->addSettingsPage(tr("Constraint preview"), m_constraintPreview, false);
    m_inputPages = {area.widget,    sizes.widget,  rivers.widget,     terrain.widget,
                    pipes.widget,   values.widget, log.advancedBody};

    // ================================================================
    // Footer — Output destination (always visible, outside tabs)
    // ================================================================
    auto *sep = new QFrame(this);
    sep->setFrameShape(QFrame::HLine);
    sep->setFrameShadow(QFrame::Sunken);
    outer->addWidget(sep);

    auto *outputForm = new QFormLayout;
    outputForm->setContentsMargins(0, 4, 0, 4);
    outputForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    auto *modeRow = new QHBoxLayout;
    auto *outGroup = new QButtonGroup(this);
    m_outputExternal = new QRadioButton(tr("External .2dm"), this);
    m_outputExternal->setToolTip(
        tr("Write a standalone .2dm file referenced via [2D_MESH_FILE] in the .inp."));
    m_outputInline = new QRadioButton(tr("Inline in .inp"), this);
    m_outputInline->setToolTip(tr("Embed the mesh directly inside the SWMM .inp file."));
    outGroup->addButton(m_outputExternal);
    outGroup->addButton(m_outputInline);
    modeRow->addWidget(m_outputExternal);
    modeRow->addWidget(m_outputInline);
    modeRow->addStretch();
    outputForm->addRow(tr("Output:"), modeRow);

    auto *pathRow = new QHBoxLayout;
    m_meshPathEdit = new QLineEdit(this);
    m_meshPathEdit->setPlaceholderText(tr("(default: <project>.2dm)"));
    m_browseMeshBtn = new QPushButton(tr("Browse…"), this);
    pathRow->addWidget(m_meshPathEdit, 1);
    pathRow->addWidget(m_browseMeshBtn);
    outputForm->addRow(tr("Mesh file:"), pathRow);

    outer->addLayout(outputForm);

    // ── Embedded progress (hidden until generation starts) ──────────
    m_progressLabel = new QLabel(this);
    m_progressLabel->setAlignment(Qt::AlignCenter);
    m_progressLabel->setVisible(false);
    outer->addWidget(m_progressLabel);

    m_progressBar = new QProgressBar(this);
    m_progressBar->setRange(0, 100);
    m_progressBar->setTextVisible(true);
    m_progressBar->setVisible(false);
    outer->addWidget(m_progressBar);

    // ── Buttons ─────────────────────────────────────────────────────
    // Keep the requested action order independent of platform button-box rules.
    auto *buttons = new QHBoxLayout;
    m_previewBtn = new QPushButton(tr("Preview constraints…"), this);
    m_previewBtn->setObjectName("meshPreviewConstraintsButton");
    m_previewBtn->setEnabled(m_geometryModeCombo->currentIndex() != 0);
    m_previewBtn->setToolTip(tr("Compare prepared source geometry before and after simplification without generating a mesh. Choose a preserve or bounded default policy under Area and terrain → Advanced → Boundaries."));
    m_sizePreviewBtn = new QPushButton(tr("Preview sizes"), this);
    m_sizePreviewBtn->setObjectName(QStringLiteral("meshPreviewSizesButton"));
    m_sizePreviewBtn->setCheckable(true);
    m_sizePreviewBtn->setToolTip(tr("Draw the cell sizes on the map and estimate the cell count, without building the mesh. While on, changes redraw it after a short pause. Terrain fitting can add cells."));
    m_generateBtn = new QPushButton(tr("Generate"), this);
    m_generateBtn->setDefault(true);
    m_cancelBtn = new QPushButton(tr("Close"), this);
    buttons->addWidget(m_previewBtn);
    buttons->addStretch();
    buttons->addWidget(m_sizePreviewBtn);
    buttons->addWidget(m_generateBtn);
    buttons->addWidget(m_cancelBtn);
    m_estimateLabel = new QLabel(this);
    m_estimateLabel->setObjectName(QStringLiteral("meshCellEstimateLabel"));
    m_estimateLabel->setWordWrap(true);
    m_estimateLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_estimateLabel->setToolTip(tr("Within about %1% of the generated count on the test models with a minimum angle up to %2°. Quads count as triangles, and terrain fitting can add cells.").arg(kEstimateBandPercent).arg(kEstimateMinAngleDeg));
    m_estimateLabel->hide();
    outer->addWidget(m_estimateLabel);
    outer->addLayout(buttons);
    m_sizeTimer = new QTimer(this);
    m_sizeTimer->setSingleShot(true);
    m_sizeTimer->setInterval(600);
    connect(m_sizeTimer, &QTimer::timeout, this, &MeshGenerationDialog::startSizePreview);
    connect(m_sizePreviewBtn, &QPushButton::toggled, this, [this](bool on) {
        if (on)
            startSizePreview();
        else
            clearSizePreview();
    });

    connect(m_browseMeshBtn, &QPushButton::clicked, this, &MeshGenerationDialog::onBrowseMeshPath);
    connect(m_generateBtn, &QPushButton::clicked, this, &MeshGenerationDialog::onAccept);
    connect(m_previewBtn, &QPushButton::clicked, this, &MeshGenerationDialog::onPreviewConstraints);
    connect(m_cancelBtn, &QPushButton::clicked, this, &MeshGenerationDialog::onCancelOrReject);

    /**
     * @brief Enable output path/browse only for external output. Takes no arguments and returns no
     * value; intended path remains stored while inline mode disables it.
     */
    auto refreshPath = [this]() {
        const bool ext = m_outputExternal->isChecked();
        m_meshPathEdit->setEnabled(ext);
        m_browseMeshBtn->setEnabled(ext);
    };
    connect(m_outputExternal, &QRadioButton::toggled, this, refreshPath);
    connect(m_outputInline, &QRadioButton::toggled, this, refreshPath);
    refreshPath();
}

// ---------------------------------------------------------------------------
// Defaults + layer combo population
// ---------------------------------------------------------------------------

void MeshGenerationDialog::updateZFactor()
{
    if (!m_zFactorSpin)
        return;

    // Determine DTM vertical unit from the selected raster.
    auto *raster = qobject_cast<GISRasterLayer *>(
        static_cast<QObject *>(m_dtmCombo ? m_dtmCombo->currentData().value<void *>() : nullptr));
    const QString dtmUnit = raster ? raster->detectVerticalUnit() : QStringLiteral("m");
    const double dtmToSI = (dtmUnit == QLatin1String("ft")) ? swmmunits::kFtToM : 1.0;

    // Determine desired output vertical unit.
    const QString outSel =
        m_meshVertCRSCombo ? m_meshVertCRSCombo->currentData().toString() : QStringLiteral("auto");
    double outToSI = 1.0;
    if (outSel == QLatin1String("auto")) {
        // As the engine reads the mesh: meters under the SI header a meter CRS gets, else the
        // project's length unit.
        const auto *srs = m_pw && m_pw->modelLayer() ? m_pw->modelLayer()->srs() : nullptr;
        outToSI =
            engineVerticalUnitToSI(srs ? srs->planarLinearUnit().name : QString(),
                                   !(m_pw && m_pw->unitSystem() && !m_pw->unitSystem()->isSI()));
    } else if (outSel == QLatin1String("ft")) {
        outToSI = swmmunits::kFtToM;
    }

    QSignalBlocker b(m_zFactorSpin);
    m_zFactorSpin->setValue(dtmToSI / outToSI);
}

void MeshGenerationDialog::updateUnitDisplay()
{
    const UnitSystem *us = UnitSystem::instance();
    const QString len = us->lengthLabel(); // "ft" or "m"
    const QString suf = QStringLiteral(" ") + len;

    if (m_nodeFlattenSpin)
        m_nodeFlattenSpin->setSuffix(suf);
    if (m_nodeMinSepSpin)
        m_nodeMinSepSpin->setSuffix(suf);
    if (m_resolutionWidget)
        m_resolutionWidget->setUnits(us->isSI() ? 1.0 : .3048, len);
    if (m_conduitStripSpin)
        m_conduitStripSpin->setSuffix(suf);
    if (m_trimDeviationSpin)
        m_trimDeviationSpin->setSuffix(suf);
    if (m_geometryZSpin)
        m_geometryZSpin->setSuffix(suf);
    if (m_constraintSources)
        m_constraintSources->setUnits(us->isSI() ? 1. : .3048, len);
    if (m_recipe)
        m_recipe->setDisplayUnit(us->isSI() ? 1. : 1. / .3048, len);
    if (m_drawZoneSizeSpin)
        m_drawZoneSizeSpin->setSuffix(suf);
}

void MeshGenerationDialog::seedDefaults()
{
    // Iteration 4 — seed values come from the user-editable 2D Defaults
    // preference page (Preferences → 2D Defaults). The compiled-in struct
    // defaults carry the seeds (33° min angle per the 2026-07-31 decision,
    // SI-canonical distances, thinning on 0.75/1, …).
    const auto t = PreferencesManager::instance()->twoDDefaults();
    // Nodes as Steiner vertices default ON (2026-09-11, reversing the
    // 2026-07-28 Plan Part B decision): with rim elevations and the minimum
    // node separation on as well, close clusters (weir / orifice endpoints)
    // are demoted to cell coupling instead of forcing tiny cells. Virtual
    // junctions are never pinned (collectInputs).
    m_includeJunctions->setChecked(t.meshNodesAsVertices);
    m_includeConduits->setChecked(true);
    m_includeSubcatch->setChecked(true);
    m_mapNodesAfterGen->setChecked(true);
    m_nodesUseRim->setChecked(t.meshNodesUseRim);
    m_elevMethodCombo->setCurrentIndex(0); // IDW
    m_nnVariantCombo->setCurrentIndex(0);  // Sibson
    m_idwPowerSpin->setValue(t.meshIdwPower);

    // Scale distance defaults (stored SI-canonical) to the project's
    // length unit.
    const double toUnit = UnitSystem::instance()->isSI() ? 1.0 : swmmunits::kMToFt;
    m_nodeFlattenSpin->setValue(t.meshNodeFlattenRadM * toUnit);
    m_nodeMinSepBox->setChecked(t.meshMinNodeSepOn);
    m_nodeMinSepSpin->setValue(t.meshMinNodeSepM * toUnit);
    // Resolution / shape / boundaries (MESH_OVERHAUL_PLAN_2026-09-29.md §3),
    // seeded from the 2D Defaults preference page (SI-canonical lengths).
    m_resolutionWidget->setSettings(t.resolutionSettings());
    m_minAngleSpin->setValue(t.meshMinAngleDeg);
    m_streetQuadsBox->setChecked(t.meshQuadsBetweenBreaklines);
    m_conduitStripSpin->setValue(3.048 * toUnit); // 10 ft
    m_trimTurnSpin->setValue(t.meshTrimTurnDeg);
    m_trimDeviationSpin->setValue(t.meshTrimDeviationM * toUnit);
    if (m_corridorSources && m_pw)
        m_corridorSources->setSources(m_pw->corridorSources());
    if(m_requireMappedRegions)m_requireMappedRegions->setChecked(false);
    if (m_quadRegionSubcatchEdit)
        m_quadRegionSubcatchEdit->clear();
    m_manningsValueSpin->setValue(t.meshManningsN);
    if (m_initModeCombo)
        m_initModeCombo->setCurrentIndex(0); // the stored default is a depth
    m_initDepthSpin->setValue(t.meshInitDepth);
    m_outputExternal->setChecked(t.meshOutputExternal);
    updateUnitDisplay(); // set suffixes and tooltip after values are seeded
    m_holdCorridorSync = true;
    populateLayerCombos();
    // A new recipe: each layer's feature role chooses what it is used as, and the project's
    // corridor layers are rivers. Saved options replace this in restoreOptions().
    m_recipe->applyRoleDefaults();
    if (m_pw)
        for (const auto &corridor : m_pw->corridorSources())
            m_recipe->setUse(corridorRow(corridor), MeshRecipeModel::Use::River);
    m_holdCorridorSync = false;
    syncCorridorEditor();
    m_drawZoneSizeSpin->setValue(m_cellSizeSpin->value());
    if (m_pw && m_pw->activeTerrain()) {
        for (int i = 0; i < m_dtmCombo->count(); ++i)
            if (m_dtmCombo->itemData(i).value<void *>() == m_pw->activeTerrain())
                m_dtmCombo->setCurrentIndex(i);
    }
    updateZFactor();     // seed factor from current DTM + mesh vertical unit
    refreshRegionRows(); // GG0d — region rows follow m_includeSubcatch

    if (m_pw && m_pw->modelLayer()) {
        const MapExtent ext = m_pw->modelLayer()->extent();
        m_domainLabel->setText(ext.isValid() ? tr("model extent [%1, %2 → %3, %4]")
                                                   .arg(ext.xMin(), 0, 'f', 2)
                                                   .arg(ext.yMin(), 0, 'f', 2)
                                                   .arg(ext.xMax(), 0, 'f', 2)
                                                   .arg(ext.yMax(), 0, 'f', 2)
                                             : tr("(model extent not available)"));

        const QString inp = m_pw->modelLayer()->modelFilePath();
        if (!inp.isEmpty()) {
            const QFileInfo fi(inp);
            m_meshPathEdit->setText(
                fi.absoluteDir().filePath(fi.completeBaseName() + QStringLiteral(".2dm")));
        }
    }
}

namespace
{
/**
 * @brief Read a stable saved identity from the dialog layer-picker payload convention.
 * @param[in] combo Required borrowed initialized combo.
 * @param[in] index Row whose void-pointer data is null, sentinel 0x1 or a live OpenSWMMVisLayer.
 * @return none, subcatchments or borrowed layerId copied into a string; no pointer ownership
 * transfer.
 */
QString meshPickerIdentity(QComboBox *combo, int index)
{
    void *p = combo->itemData(index).value<void *>();
    if (!p)
        return QStringLiteral("none");
    if (p == reinterpret_cast<void *>(0x1))
        return QStringLiteral("subcatchments");
    return static_cast<OpenSWMMVisLayer *>(p)->layerId();
}
}

void MeshGenerationDialog::saveOptions()
{
    if (!m_pw || m_pw->isClosing())
        return;
    QJsonObject controls;
    const double toSI = UnitSystem::instance()->isSI() ? 1.0 : .3048;
    for (QWidget *w : findChildren<QWidget *>()) {
        const QString key = w->objectName();
        if (!key.startsWith(QStringLiteral("mesh")))
            continue;
        if (auto *spin = qobject_cast<QDoubleSpinBox *>(w))
            controls[key] = spin->value() * (w->property("meshDistance").toBool() ? toSI : 1.0);
        else if (auto *spin = qobject_cast<QSpinBox *>(w))
            controls[key] = spin->value();
        else if (auto *combo = qobject_cast<QComboBox *>(w))
            controls[key] = w->property("meshLayerPicker").toBool()
                                ? QJsonValue(meshPickerIdentity(combo, combo->currentIndex()))
                                : QJsonValue(combo->currentIndex());
        else if (auto *button = qobject_cast<QAbstractButton *>(w); button && button->isCheckable())
            controls[key] = button->isChecked();
        else if (auto *edit = qobject_cast<QLineEdit *>(w))
            controls[key] = edit->text();
    }
    QJsonObject options = m_pw->meshGenerationOptions();
    if (options.value("version").toInt() == 1) {
        const auto previous = options.value("controls").toObject();
        options["migration"] =
            QJsonObject{{"fromVersion", 1},
                        {"featureFromExtent", previous.value("meshCellSizeSpin").toDouble() <= 0},
                        {"previousControls", previous}};
    }
    options[QStringLiteral("version")] = 2;
    options[QStringLiteral("resolution")] = m_resolutionWidget->settings().toJson();
    options[QStringLiteral("controls")] = controls;
    // The layers table replaces the earlier "sources" list and layer pickers.
    options.remove(QStringLiteral("sources"));
    options[QStringLiteral("layers")] = m_recipe->toJson();
    if (m_constraintSources)
        options[QStringLiteral("constraintSourcePolicies")] = m_constraintSources->toJson();
    QJsonArray regions;
    /**
     * @brief Encode a numeric optional value. Argument `v`: input double. Returns: JSON number for
     * finite input or null for NaN/infinity, preserving inheritance/missing-value representation.
     */
    const auto finiteJson = [](double v) {
        return std::isfinite(v) ? QJsonValue(v) : QJsonValue(QJsonValue::Null);
    };
    if (m_regionDefaults)
        for (const auto &row : m_regionDefaults->rows()) {
            QJsonArray params;
            for (double p : row.infil.p)
                params.append(finiteJson(p));
            regions.append(QJsonObject{{QStringLiteral("tag"), row.tag},
                                       {QStringLiteral("manningsN"), finiteJson(row.manningsN)},
                                       {QStringLiteral("depthM"), finiteJson(row.initDepth * toSI)},
                                       {QStringLiteral("method"), int(row.infil.method)},
                                       {QStringLiteral("params"), params},
                                       {QStringLiteral("destination"), int(row.infil.dest)}});
        }
    options[QStringLiteral("regions")] = regions;
    // Region "depthM" values are elevations when this is set. The mesh-wide
    // elevation is kept with it: unlike a depth it has no preference default
    // to fall back to when the dialog reopens.
    const bool initIsHgl = m_initModeCombo && m_initModeCombo->currentIndex() == 1;
    options[QStringLiteral("initIsHgl")] = initIsHgl;
    if (initIsHgl)
        options[QStringLiteral("initHglM")] = m_initDepthSpin->value() * toSI;
    if (m_corridorSources && m_pw->modelLayer()) {
        QVector<mesh::CorridorSource> corridors;
        QJsonObject recipe;
        const QString sidecar =
            ProjectSerializer::sidecarPathFor(m_pw->modelLayer()->modelFilePath());
        if (m_corridorSources->sources(&corridors, nullptr) &&
            MeshCorridorRecipe::encode(corridors, sidecar, &recipe, nullptr))
            options[QStringLiteral("corridorDraft")] = recipe;
    }
    if (options != m_pw->meshGenerationOptions()) {
        m_pw->setMeshGenerationOptions(options);
        m_pw->setHasChanges(true);
    }
}

void MeshGenerationDialog::restoreOptions()
{
    if (!m_pw)
        return;
    const auto options = m_pw->meshGenerationOptions();
    const int version = options.value(QStringLiteral("version")).toInt();
    if (version != 1 && version != 2)
        return;
    const auto controls = options.value(QStringLiteral("controls")).toObject();
    const double fromSI = UnitSystem::instance()->isSI() ? 1.0 : 1.0 / .3048;
    m_holdCorridorSync = true;
    const auto syncCorridors = qScopeGuard([this] {
        m_holdCorridorSync = false;
        syncCorridorEditor();
    });
    // Source/unit combos emit dependent updates. Restore those first, then
    // exact saved scalar values such as a manually overridden Z conversion.
    for (QComboBox *combo : findChildren<QComboBox *>()) {
        const auto it = controls.constFind(combo->objectName());
        if (it == controls.constEnd())
            continue;
        if (combo->property("meshLayerPicker").toBool()) {
            for (int i = 0; i < combo->count(); ++i)
                if (meshPickerIdentity(combo, i) == it->toString()) {
                    combo->setCurrentIndex(i);
                    break;
                }
        } else if (it->isDouble() && it->toInt() >= 0 && it->toInt() < combo->count())
            combo->setCurrentIndex(it->toInt());
    }
    for (QWidget *w : findChildren<QWidget *>()) {
        const auto it = controls.constFind(w->objectName());
        if (it == controls.constEnd())
            continue;
        if (auto *spin = qobject_cast<QDoubleSpinBox *>(w); spin && it->isDouble())
            spin->setValue(it->toDouble() * (w->property("meshDistance").toBool() ? fromSI : 1.0));
        else if (auto *spin = qobject_cast<QSpinBox *>(w); spin && it->isDouble())
            spin->setValue(it->toInt());
        else if (auto *button = qobject_cast<QAbstractButton *>(w);
                 button && button->isCheckable() && it->isBool())
            button->setChecked(it->toBool());
        else if (auto *edit = qobject_cast<QLineEdit *>(w); edit && it->isString())
            edit->setText(it->toString());
    }
    // Settings saved before shape passes existed keep their recipe: no shape pass (D8).
    if (!controls.contains(m_shapePassesSpin->objectName()))
        m_shapePassesSpin->setValue(0);
    double extentM = 0;
    if (m_pw->modelLayer()) {
        const auto e = m_pw->modelLayer()->extent();
        const auto *crs = m_pw->modelLayer()->srs();
        extentM =
            std::max(e.width(), e.height()) * (crs ? crs->planarLinearUnit().metresPerUnit : 1.0);
    }
    const auto resolution =
        version == 2
            ? mesh::ResolutionSettings::fromJson(options.value("resolution").toObject())
            : mesh::ResolutionSettings::migrate(
                  controls, PreferencesManager::instance()->twoDDefaults().resolutionSettings(),
                  extentM);
    m_resolutionWidget->setSettings(resolution);
    const QString migration =
        version == 1
            ? tr("Previous sizes were migrated: feature target %1 %3; maximum target %2 %3. Terrain refinement now respects the minimum target; regenerated meshes may differ.")
                  .arg(resolution.featureM.value_or(resolution.minimumM) * fromSI)
                  .arg(resolution.maximumM.value_or(0) * fromSI)
                  .arg(UnitSystem::instance()->lengthLabel())
            : QString();
    if (m_constraintSources)
        m_constraintSources->fromJson(options.value(QStringLiteral("constraintSourcePolicies")).toArray());
    QVector<mesh::CorridorSource> corridors = m_pw->corridorSources(); // seedDefaults' choice
    if (m_corridorSources && m_pw->modelLayer() &&
        options.contains(QStringLiteral("corridorDraft"))) {
        QVector<mesh::CorridorSource> draft;
        const QString sidecar =
            ProjectSerializer::sidecarPathFor(m_pw->modelLayer()->modelFilePath());
        if (MeshCorridorRecipe::decode(options.value(QStringLiteral("corridorDraft")), sidecar,
                                       &draft, nullptr)) {
            m_corridorSources->setSources(draft);
            corridors = draft;
        }
    }
    if (options.contains(QStringLiteral("layers"))) {
        m_recipe->applyJson(options.value(QStringLiteral("layers")).toArray());
    } else {
        // Saved before the layers table: the layers were named in a boundary picker, a
        // region picker, point and line include lists and the corridor recipes.
        using Use = MeshRecipeModel::Use;
        m_recipe->clearUses();
        m_recipe->setUse(
            m_recipe->rowOf(controls.value(QStringLiteral("meshBoundaryLayerCombo")).toString()),
            Use::MeshArea);
        m_recipe->setUse(
            m_recipe->rowOf(controls.value(QStringLiteral("meshQuadRegionLayerCombo")).toString()),
            Use::Region);
        for (const auto &value : options.value(QStringLiteral("sources")).toArray()) {
            const auto entry = value.toObject();
            const int row = m_recipe->rowOf(entry.value(QStringLiteral("id")).toString());
            if (row < 0)
                continue;
            if (entry.value(QStringLiteral("include")).toBool())
                m_recipe->setUse(row, m_recipe->rows()[row].geometry ==
                                              MeshRecipeModel::Geometry::Point
                                          ? Use::FixedPoint
                                          : Use::BreakLine);
            m_recipe->setUseZ(row, entry.value(QStringLiteral("useZ")).toBool());
        }
        // A layer with corridor recipes is a river, even if it was also an included line layer.
        for (const auto &corridor : std::as_const(corridors))
            m_recipe->setUse(corridorRow(corridor), Use::River);
    }
    const auto last = options.value(QStringLiteral("lastRun")).toObject();
    if (!last.isEmpty() && last.value(QStringLiteral("toleranceM")).toDouble() > 0)
        m_terrainReportLabel->setText(
            tr("Last run: %1 cells; terrain tolerance %2 %4; %3 cells exceeded it, %5 could not be verified.")
                .arg(last.value(QStringLiteral("cells")).toInt())
                .arg(last.value(QStringLiteral("toleranceM")).toDouble() * fromSI)
                .arg(last.value(QStringLiteral("unresolved")).toInt())
                .arg(UnitSystem::instance()->lengthLabel())
                .arg(last.value(QStringLiteral("unknown")).toInt()));
    else if (!last.isEmpty())
        m_terrainReportLabel->setText(tr("Last run: %1 cells; adaptive terrain checking was off.")
                                          .arg(last.value(QStringLiteral("cells")).toInt()));
    if (last.value("summary").isString())
        m_terrainReportLabel->setText(m_terrainReportLabel->text().toHtmlEscaped() +
                                      tr(" <a href=\"results\">View full report</a>"));
    if (!migration.isEmpty())
        m_terrainReportLabel->setText(migration.toHtmlEscaped() + "<br>" +
                                      m_terrainReportLabel->text());
    refreshRegionRows();
    if (m_initModeCombo && options.value(QStringLiteral("initIsHgl")).toBool()) {
        m_initModeCombo->setCurrentIndex(1);
        m_initDepthSpin->setValue(options.value(QStringLiteral("initHglM")).toDouble() * fromSI);
    }
    if (m_regionDefaults) {
        QVector<MeshRegionDefaultsWidget::RegionRow> rows;
        for (const auto &value : options.value(QStringLiteral("regions")).toArray()) {
            const auto obj = value.toObject();
            MeshRegionDefaultsWidget::RegionRow row;
            row.tag = obj.value(QStringLiteral("tag")).toString();
            row.manningsN = obj.value(QStringLiteral("manningsN")).toDouble(qQNaN());
            row.initDepth = obj.value(QStringLiteral("depthM")).toDouble(qQNaN()) * fromSI;
            row.infil.method =
                mesh::InfilMethod(qBound(-1, obj.value(QStringLiteral("method")).toInt(-1), 5));
            row.infil.dest =
                mesh::InfilDest(qBound(0, obj.value(QStringLiteral("destination")).toInt(), 2));
            const auto params = obj.value(QStringLiteral("params")).toArray();
            for (int i = 0; i < std::min(int(params.size()), mesh::kInfilMaxParams); ++i)
                row.infil.p[i] = params[i].toDouble(qQNaN());
            rows.append(row);
        }
        m_regionDefaults->restoreRows(rows);
    }
}

// ---------------------------------------------------------------------------
// GG0d — region tags for the region-defaults table (GUI plan §3.3)
// ---------------------------------------------------------------------------

/*! Same enumeration collectInputs() runs for PipelineInputs::subcatchSeeds,
 *  carrying the "subcatch_%1" spelling the worker gives mesh::RegionMarker::tag
 *  (and therefore MeshTriangle::tag). The table has to key on the FINAL tag or
 *  its rows would never match a triangle. */
QStringList MeshGenerationDialog::regionTags() const
{
    QStringList tags;
    if (!m_includeSubcatch || !m_includeSubcatch->isChecked())
        return tags;
    if (!m_pw || !m_pw->modelLayer())
        return tags;

    SWMMModelLayer *layer = m_pw->modelLayer();
    const auto cat = SWMMModelLayer::CatSubcatchments;
    for (int row = 0; row < layer->categoryCount(cat); ++row) {
        const QString name = layer->objectNameAt(cat, row);
        if (name.isEmpty())
            continue;
        // A subcatchment with no extent gets no region marker, so it would
        // never tag a triangle — leaving it out keeps the table honest.
        if (!layer->objectExtent(name).isValid())
            continue;
        tags << QStringLiteral("subcatch_%1").arg(name);
    }
    return tags;
}

void MeshGenerationDialog::refreshRegionRows()
{
    if (m_regionDefaults)
        m_regionDefaults->setRegionTags(regionTags());
}

void MeshGenerationDialog::populateLayerCombos()
{
    if (!m_pw || !m_pw->canvas())
        return;
    const auto &layers = m_pw->canvas()->layers();

    // FEATURE_LAYER_ROLES_AND_FIELDS_PLAN §6 (P6, F4): each picker offers only
    // the layers whose geometry it can read, lists the layers of the matching
    // role first, and labels a feature layer with its role. A layer whose
    // geometry type is not declared (a mixed GeoJSON, a layer still opening)
    // is offered everywhere, as before.
    enum class GeomClass { Unknown, Point, Line, Polygon };
    /**
     * @brief Classify declared OGR layer geometry for source pickers. Argument `v`: nullable
     * borrowed vector layer. Returns: Point, Line, Polygon or Unknown for absent/unsupported
     * declarations; does not scan features.
     */
    const auto geomClass = [](GISVectorLayer *v) {
        OGRLayer *ol = v ? v->ogrLayer() : nullptr;
        if (!ol)
            return GeomClass::Unknown;
        switch (wkbFlatten(ol->GetGeomType())) {
        case wkbPoint:
        case wkbMultiPoint:
            return GeomClass::Point;
        case wkbLineString:
        case wkbMultiLineString:
            return GeomClass::Line;
        case wkbPolygon:
        case wkbMultiPolygon:
            return GeomClass::Polygon;
        default:
            return GeomClass::Unknown;
        }
    };
    /**
     * @brief Collect compatible vector layers with preferred roles first. Argument `want`: required
     * geometry class. Argument `preferred`: feature role priority. Returns: borrowed layer pointer
     * list preserving canvas order inside groups; Unknown declarations remain eligible.
     */
    const auto pickable = [&](GeomClass want, FeatureLayerRole preferred) {
        QList<GISVectorLayer *> first, rest;
        for (auto *L : layers)
            if (auto *v = qobject_cast<GISVectorLayer *>(L)) {
                const GeomClass g = geomClass(v);
                if (g != GeomClass::Unknown && g != want)
                    continue;
                auto *fl = qobject_cast<FeatureLayer *>(v);
                (fl && fl->role() == preferred ? first : rest).append(v);
            }
        return first + rest;
    };
    /**
     * @brief Format a picker caption from a live vector layer. Argument `v`: required borrowed
     * layer. Returns: feature role-marked caption or ordinary name; no persistence/ownership
     * change.
     */
    const auto labelFor = [](GISVectorLayer *v) {
        if (auto *fl = qobject_cast<FeatureLayer *>(v))
            return QStringLiteral("◆ %1  —  %2").arg(fl->name(), featureLayerRoleLabel(fl->role()));
        return v->name();
    };

    m_dtmCombo->clear();
    // Allow generation without a DTM — elevations fall back to IDW from
    // junction rim elevations (invert + maxDepth on each SWMM node).
    m_dtmCombo->addItem(tr("(none — use junction rim elevations)"),
                        QVariant::fromValue<void *>(nullptr));
    for (auto *L : layers)
        if (auto *r = qobject_cast<GISRasterLayer *>(L))
            m_dtmCombo->addItem(r->name(), QVariant::fromValue<void *>(r));

    // Trigger the DTM-changed connection to update the detected vertical unit label.
    emit m_dtmCombo->currentIndexChanged(m_dtmCombo->currentIndex());

    // Decide whether a vector layer carries 3D geometry — uses the declared
    // layer type when known, otherwise probes the first feature.
    /**
     * @brief Probe whether a vector layer supports feature Z. Argument `v`: nullable borrowed
     * vector layer. Returns: declared geometry Z flag or first-feature probe for unknown type,
     * false without OGR layer. Resets its feature cursor before/after probing.
     */
    auto detect3D = [](GISVectorLayer *v) -> bool {
        OGRLayer *ol = v ? v->ogrLayer() : nullptr;
        if (!ol)
            return false;
        const OGRwkbGeometryType gt = ol->GetGeomType();
        if (gt != wkbUnknown && gt != wkbNone)
            return OGR_GT_HasZ(gt);
        ol->ResetReading();
        bool is3d = false;
        if (OGRFeature *f = ol->GetNextFeature()) {
            if (auto *geom = f->GetGeometryRef())
                is3d = geom->Is3D();
            OGRFeature::DestroyFeature(f);
        }
        ol->ResetReading();
        return is3d;
    };

    // The layers table: the SWMM subcatchments, then every vector layer in canvas order.
    QVector<MeshRecipeModel::Row> rows;
    MeshRecipeModel::Row subcatchments;
    subcatchments.sourceId = MeshRecipeModel::kSubcatchments;
    subcatchments.label = tr("SWMM subcatchments");
    subcatchments.geometry = MeshRecipeModel::Geometry::Polygon;
    rows.append(subcatchments);
    for (auto *L : layers)
        if (auto *v = qobject_cast<GISVectorLayer *>(L)) {
            MeshRecipeModel::Row row;
            row.sourceId = v->layerId();
            row.label = labelFor(v);
            row.geometry = MeshRecipeModel::Geometry(int(geomClass(v)));
            row.is3D = row.geometry != MeshRecipeModel::Geometry::Polygon && detect3D(v);
            if (auto *fl = qobject_cast<FeatureLayer *>(v))
                row.role = fl->role();
            rows.append(row);
        }
    m_recipe->setRows(rows);

    if (m_constraintSources) {
        // Same sources, in the same order, as the earlier boundary picker and line list.
        QVector<MeshConstraintSourcesWidget::Source> sources;
        sources.append({QStringLiteral("boundary:none"), tr("Boundary — %1").arg(tr("(none)")),
                        false, false});
        sources.append({QStringLiteral("boundary:subcatchments"),
                        tr("Boundary — %1").arg(tr("Use SWMM subcatchment polygons")), false,
                        false});
        for (auto *v : pickable(GeomClass::Polygon, FeatureLayerRole::DomainBoundary))
            sources.append({"boundary:" + v->layerId(), tr("Boundary — %1").arg(labelFor(v)),
                            false, false});
        sources.append({"model:conduits", tr("Model conduit alignments"), false, true});
        for (auto *v : pickable(GeomClass::Line, FeatureLayerRole::Breakline))
            sources.append({"line:" + v->layerId(), tr("Line layer — %1").arg(v->name()),
                            detect3D(v), false});
        m_constraintSources->setSources(sources);
    }
}

GISVectorLayer *MeshGenerationDialog::recipeLayer(const QString &sourceId) const
{
    if (!m_pw || !m_pw->canvas())
        return nullptr;
    for (auto *L : m_pw->canvas()->layers())
        if (auto *v = qobject_cast<GISVectorLayer *>(L); v && v->layerId() == sourceId)
            return v;
    return nullptr;
}

int MeshGenerationDialog::corridorRow(const mesh::CorridorSource &source) const
{
    if (!m_pw || !m_pw->canvas())
        return -1;
    // The corridor editor's match: same file and OGR layer.
    for (auto *L : m_pw->canvas()->layers())
        if (auto *v = qobject_cast<GISVectorLayer *>(L);
            v && v->filePath() == source.path && v->ogrLayerName() == source.layerName)
            return m_recipe->rowOf(v->layerId());
    return -1;
}

void MeshGenerationDialog::syncCorridorEditor()
{
    if (!m_corridorSources || !m_recipe || m_holdCorridorSync)
        return;
    QList<GISVectorLayer *> rivers;
    for (const auto &row : m_recipe->rows())
        if (row.use == MeshRecipeModel::Use::River)
            if (auto *v = recipeLayer(row.sourceId))
                rivers.append(v);
    m_corridorSources->setLayers(rivers);
    // Recipes of a layer that stopped being a river leave the editor. Unreadable edits are kept
    // for collectInputs() to report.
    QVector<mesh::CorridorSource> recipes, kept;
    if (m_corridorSources->sources(&recipes, nullptr)) {
        for (const auto &recipe : std::as_const(recipes)) {
            const int row = corridorRow(recipe);
            if (row < 0 || m_recipe->rows()[row].use == MeshRecipeModel::Use::River)
                kept.append(recipe);
        }
        if (kept.size() != recipes.size())
            m_corridorSources->setSources(kept);
    }
    const bool anyRiver = !rivers.isEmpty() || !kept.isEmpty();
    if (m_corridorGroup)
        m_corridorGroup->setVisible(anyRiver);
    if (m_noRiversHint)
        m_noRiversHint->setVisible(!anyRiver);
}

void MeshGenerationDialog::showControl(QWidget *control)
{
    for (QWidget *w = control; w && w != this; w = w->parentWidget())
        if (auto *toggle = qobject_cast<QToolButton *>(w->property("meshSectionToggle").value<QObject *>()))
            toggle->setChecked(true);
    m_resolutionWidget->showSettingsPage(control);
}

void MeshGenerationDialog::refreshLayers()
{
    if (!m_pw || m_pw->isClosing())
        return;
    const QPointer<QObject> raster =
        static_cast<QObject *>(m_dtmCombo->currentData().value<void *>());
    const QJsonArray uses = m_recipe->toJson();
    {
        // Rows are replaced and their uses restored in two steps; the corridor editor waits.
        m_holdCorridorSync = true;
        const auto release = qScopeGuard([this] {
            m_holdCorridorSync = false;
            syncCorridorEditor();
        });
        QSignalBlocker block(m_dtmCombo);
        populateLayerCombos();
        m_recipe->applyJson(uses);
        int index = 0;
        for (int i = 1; raster && i < m_dtmCombo->count(); ++i)
            if (static_cast<QObject *>(m_dtmCombo->itemData(i).value<void *>()) == raster.data())
                index = i;
        m_dtmCombo->setCurrentIndex(index);
    }
    // The raster's unit label, terrain availability and Z factor follow the choice.
    emit m_dtmCombo->currentIndexChanged(m_dtmCombo->currentIndex());
}

void MeshGenerationDialog::useAsSizeZone(const QString &layerId)
{
    if (m_recipe->rowOf(layerId) < 0)
        refreshLayers();
    const int row = m_recipe->rowOf(layerId);
    if (row < 0)
        return;
    m_recipe->setUse(row, MeshRecipeModel::Use::SizeZone);
    m_recipe->setSizeM(row, 0); // each polygon's max_size
    showControl(m_recipeTable);
    m_recipeTable->selectRow(row);
}

double MeshGenerationDialog::drawZoneSizeM() const
{
    return m_drawZoneSizeSpin->value() * (UnitSystem::instance()->isSI() ? 1.0 : .3048);
}

// ---------------------------------------------------------------------------
// Input collection (main thread — reads widgets + SWMMModelLayer)
// ---------------------------------------------------------------------------

bool MeshGenerationDialog::collectInputs(PipelineInputs *out, QString *errOut, bool previewOnly) const
{
    /**
     * @brief Record a collection validation diagnostic. Argument `m`: copied error text when
     * optional errOut exists. Returns: false for direct early-return use; leaves already populated
     * out fields intact.
     */
    auto fail = [&](const QString &m) {
        if (errOut)
            *errOut = m;
        return false;
    };

    if (!m_pw || !m_pw->modelLayer() || !m_pw->modelLayer()->engine())
        return fail(tr("No active SWMM project."));

    SWMMModelLayer *layer = m_pw->modelLayer();
    out->constraintPreviewOnly = previewOnly;
    out->inpPath = layer->modelFilePath();
    if (out->inpPath.isEmpty())
        return fail(tr("Save the project to a .inp file first (File → Save As)."));

    const MapExtent modelExt = layer->extent();
    if (!modelExt.isValid())
        return fail(tr("Model has no spatial extent — add at least one node first."));

    // ── DTM path (optional) ──────────────────────────────────────────
    // When no DTM is selected, vertex elevations are filled by IDW
    // interpolation from SWMM junction rim elevations (invert + maxDepth).
    auto *dtmLayer = static_cast<GISRasterLayer *>(m_dtmCombo->currentData().value<void *>());
    out->dtmPath = dtmLayer ? dtmLayer->filePath() : QString();
    const bool haveDTM = previewOnly || !out->dtmPath.isEmpty();

    // Aux point/line layers that can supply no elevation (no DTM and no usable
    // feature Z) are collected here and reported as a hard-block error below.
    QStringList blockedLayers;

    // Aux geometry PROJ could not reproject into the mesh CRS. Dropped rather
    // than carried as OGR's HUGE_VAL; counted so the user is told instead of
    // silently getting fewer constraints than the layer contains.
    qsizetype nAuxPointsUnprojectable = 0;
    qsizetype nAuxLineVertsUnprojectable = 0;

    // ── Resolution / shape / boundaries (MESH_OVERHAUL_PLAN_2026-09-29.md §3) ──
    // Capture display values before collecting geometry. Shared resolution
    // and the remaining lengths are converted once the CRS units are known.
    out->cellSize = m_cellSizeSpin->value();
    out->resolution = m_resolutionWidget->settings();
    if (const QString error = out->resolution->validate(); !error.isEmpty())
        return fail(error);
    out->sizeRatio = m_sizeRatioSpin->value();
    out->minCellSize = m_minCellSizeSpin->value();
    out->conditionBoundary = m_conditionBoundaryBox && m_conditionBoundaryBox->isChecked();
    // Major features only (D-R4): about one break line per 200 budgeted cells.
    out->maxTerrainBreaklines = m_maxBreaklinesSpin && m_maxBreaklinesSpin->value() > 0
                                    ? m_maxBreaklinesSpin->value()
                                    : std::max(1, m_maxCellsSpin->value() / 200);
    if (out->cellSize <= 0.0) {
        // Derive from the model extent: about 100 cells across the longer side.
        const MapExtent ext = layer->extent();
        const double span =
            ext.isValid() ? std::max(ext.xMax() - ext.xMin(), ext.yMax() - ext.yMin()) : 0.0;
        out->cellSize = span > 0.0 ? span / 100.0 : 1.0;
    }
    if (out->minCellSize <= 0.0)
        out->minCellSize = 0.25 * out->cellSize;
    out->terrainTolerance = m_terrainTolSpin->value();
    out->terrainAdaptive = m_terrainModeCombo->currentIndex() == 0;
    out->terrainAutoTolerance = out->terrainAdaptive && out->terrainTolerance == 0;
    if (m_terrainModeCombo->currentIndex() == 2)
        out->terrainTolerance = 0;
    out->terrainBreaklines = m_terrainBreaklinesBox->isChecked();
    out->refineAtFeatures = m_refineFeaturesBox->isChecked();
    out->terrainCacheMiB = resolvedTerrainCacheMiB(m_terrainCacheSpin->value());
    out->geometryMode = m_geometryModeCombo->currentIndex();
    // The layers table's mesh area: none, the SWMM subcatchments or a polygon layer.
    const MeshRecipeModel::Row *area = nullptr;
    for (const auto &row : m_recipe->rows())
        if (row.use == MeshRecipeModel::Use::MeshArea)
            area = &row;
    const bool areaIsSubcatch = area && area->sourceId == MeshRecipeModel::kSubcatchments;
    GISVectorLayer *const areaLayer =
        area && !areaIsSubcatch ? recipeLayer(area->sourceId) : nullptr;
    out->boundarySourceId = QStringLiteral("boundary:") +
                            (areaIsSubcatch ? QStringLiteral("subcatchments")
                             : areaLayer    ? areaLayer->layerId()
                                            : QStringLiteral("none"));
    out->boundarySourceLabel = areaIsSubcatch ? tr("Use SWMM subcatchment polygons")
                               : areaLayer    ? area->label
                                              : tr("(none)");
    /**
     * @brief Table rows used as @p use, Breakline-role layers first as the earlier point and
     * line lists ordered them, otherwise in canvas order.
     */
    const auto rowsUsedAs = [&](MeshRecipeModel::Use use) {
        QVector<MeshRecipeModel::Row> first, rest;
        for (const auto &row : m_recipe->rows())
            if (row.use == use)
                (row.role == FeatureLayerRole::Breakline ? first : rest).append(row);
        return first + rest;
    };
    if (m_constraintSources) {
        out->boundaryPolicy = m_constraintSources->policy(out->boundarySourceId);
        out->conduitPolicy = m_constraintSources->policy("model:conduits");
    }
    out->geometryPolicy.maxAreaChangeFraction = m_geometryAreaSpin->value() / 100;
    out->geometryPolicy.maxZDeviation = m_geometryZSpin->value();
    out->trimTurnDeg = m_trimTurnSpin->value();
    out->trimDeviation =
        m_trimDeviationSpin->value() > 0.0 ? m_trimDeviationSpin->value() : 0.1 * out->minCellSize;
    out->genOpts.maxArea = 0.4330127018922193 * out->cellSize * out->cellSize;
    out->genOpts.minCellSize = out->minCellSize;
    // Near-equilateral triangles (MESH_REGIONAL_TRIQUAD_PLAN D-R6): graded
    // lattice seeding plus non-degrading smoothing.
    out->genOpts.latticeSeeding = m_latticeSeedingBox ? m_latticeSeedingBox->isChecked() : true;
    out->genOpts.smoothingPasses = m_smoothingSpin ? m_smoothingSpin->value() : 4;
    out->genOpts.shapePasses = m_shapePassesSpin->value();
    out->genOpts.slopeMatchDegrees = m_slopeMatchSpin->value();
    out->terrainReference = m_terrainReferenceCombo ? m_terrainReferenceCombo->currentIndex() : 0;
    out->quadMode = m_quadModeCombo ? m_quadModeCombo->currentIndex() : 2;
    out->requireMappedRegions=m_requireMappedRegions->isChecked();
    out->genOpts.minAngleDeg = m_minAngleSpin->value();
    out->genOpts.prioritizeQuality = m_qualityOrderBox->isChecked();
    out->genOpts.maxCells = m_maxCellsSpin->value();
    out->genOpts.quadsBetweenBreaklines = m_streetQuadsBox->isChecked() && out->quadMode != 0;
    out->conduitStripWidth = m_conduitStripSpin->value();
    out->genOpts.conduitStripAspect = m_conduitStripShapeSpin->value();

    // ── Mesh CRS — initialized first so every source can reproject to it ──
    // All PSLG inputs (domain polygons, hole rings, constraint segments,
    // Steiner points) must be in the same CRS before triangulation runs.
    // The SWMM model's native CRS is the authoritative mesh CRS; everything
    // else is transformed to it.  The WKT is also forwarded to the worker
    // so it can reproject mesh vertices to the DTM's CRS before sampling.
    OGRSpatialReference meshOGRSRS;
    meshOGRSRS.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    bool meshHasSRS = false;
    if (auto *srs = layer->srs())
        if (auto *ogrSRS = srs->ogrSpatialReference()) {
            char *wkt = nullptr;
            if (ogrSRS->exportToWkt(&wkt) == OGRERR_NONE) {
                out->meshCRSWkt = QString::fromUtf8(wkt);
                meshHasSRS = (meshOGRSRS.importFromWkt(wkt) == OGRERR_NONE);
                if (meshHasSRS)
                    meshOGRSRS.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            }
            CPLFree(wkt);
        }

    // ── Frame validity: mesh CRS must be planar with a known linear unit ──
    // Engine consumes vertex XY as SI meters. Capture the conversion factor
    // here and refuse to mesh when the project CRS cannot be expressed in
    // meters (geographic CRS, undefined units, non-finite scale).
    if (auto *srs = layer->srs()) {
        const auto lui = srs->planarLinearUnit();
        if (!lui.usable) {
            return fail(
                tr("The project CRS (%1) has no usable planar linear unit.\n"
                   "2D mesh generation requires a projected or local CRS in "
                   "meters or feet. Geographic (lat/lon) CRSes are not "
                   "supported.\n\n"
                   "Fix: open Project → Change CRS… and pick a projected CRS, "
                   "or use the 'Local projected' option when the source units "
                   "are unknown.")
                    .arg(srs->description().isEmpty() ? srs->toAuthority() : srs->description()));
        }
        out->meshCRSTag = srs->toAuthority(); // "EPSG:32634" or "Local"
        if (out->meshCRSTag.isEmpty())
            out->meshCRSTag = srs->description();
        out->meshLinearUnitName = lui.name;
        out->meshLinearUnitToSI = lui.metresPerUnit;
    } else {
        return fail(tr("No CRS is set for the model."));
    }

    // Build an OGRCoordinateTransformation from layerSRS → meshSRS.
    // Returns nullptr when no transform is needed (same CRS or one unknown).
    // Caller owns the returned object and must call DestroyCT().
    /**
     * @brief Create a source-layer-to-mesh OGR transform. Argument `srcLayer`: nullable borrowed
     * layer/SRS; sets its OGR axis mapping to traditional GIS order. Returns: caller-owned
     * transform requiring DestroyCT, or null for same/missing CRS or creation failure (null does
     * not distinguish these cases).
     */
    auto makeTransform = [&](const OpenSWMMVisLayer *srcLayer) -> OGRCoordinateTransformation * {
        if (!meshHasSRS || !srcLayer || !srcLayer->srs())
            return nullptr;
        OGRSpatialReference *layerOGRSRS = srcLayer->srs()->ogrSpatialReference();
        if (!layerOGRSRS)
            return nullptr;
        layerOGRSRS->SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        if (meshOGRSRS.IsSame(layerOGRSRS))
            return nullptr;
        return OGRCreateCoordinateTransformation(layerOGRSRS, &meshOGRSRS);
    };

    // Transform a mutable (x,y) pair using ct (if non-null). Returns false and
    // leaves x/y NaN when PROJ could not convert the point, so callers can
    // drop it instead of forwarding OGR's HUGE_VAL as a real coordinate.
    /**
     * @brief Transform one auxiliary coordinate through checked point logic. Argument `ct`:
     * nullable borrowed transform. Arguments `x`, `y`: input/output coordinates, NaN on reported
     * failure. Returns: true for success or null transform; no ownership transfer.
     */
    auto xformPt = [](OGRCoordinateTransformation *ct, double &x, double &y) {
        return transformCheckedPt(ct, x, y);
    };

    // ── Boundary source identity ─────────────────────────────────────
    // Only the identity of the boundary source is recorded here.  Feature
    // reading, the UnaryUnion dissolve, ring preparation, the in-domain
    // filter, and marker assignment all run on the worker (prologue of
    // runMeshPipeline) — a boundary carrying tens of thousands of
    // building-footprint holes must never freeze the GUI thread.
    out->modelExtent = modelExt;


    // Conservative aux-layer prefilter rect (mesh CRS).  The exact in-domain
    // test moved to the worker, so this rect only bounds how much the aux
    // OGR reads below scan — too large reads more, it is never wrong.
    QRectF auxBBox;

    if (areaIsSubcatch) {
        // Subcatchment polygons are in the model's native CRS (= mesh CRS).
        out->boundaryKind = PipelineInputs::BoundaryKind::Subcatchments;
        for (int i = 0; i < layer->cachedSubcatchCount(); ++i) {
            auto verts = layer->cachedSubcatchVertices(i);
            if (verts.size() < 3)
                continue;
            for (const QPointF &p : verts) {
                if (auxBBox.isNull())
                    auxBBox = QRectF(p, QSizeF(0, 0));
                else
                    auxBBox = auxBBox.united(QRectF(p, QSizeF(0, 0)));
            }
            out->subcatchPolys.append(std::move(verts));
        }
        if (out->subcatchPolys.isEmpty())
            return fail(tr("No subcatchment polygons found in the model."));
    } else if (auto *bLayer = areaLayer) {
        out->boundaryKind = PipelineInputs::BoundaryKind::VectorFile;
        out->boundaryPath = bLayer->filePath();
        out->boundaryLayerName = bLayer->ogrLayerName();
        // Snapshot the layer's SRS as WKT: the user may have overridden the
        // file's self-declared CRS on the layer, so the layer object — not
        // the file — is authoritative.  The worker rebuilds the transform
        // from this WKT (OGR SRS/CT objects must not cross threads).
        if (bLayer->srs())
            if (auto *bSRS = bLayer->srs()->ogrSpatialReference()) {
                char *wkt = nullptr;
                if (bSRS->exportToWkt(&wkt) == OGRERR_NONE)
                    out->boundaryCRSWkt = QString::fromUtf8(wkt);
                CPLFree(wkt);
            }
        // Prefilter rect from the layer extent (its own CRS → mesh CRS).
        const MapExtent be = bLayer->extent();
        if (be.isValid()) {
            double xs[4] = {be.xMin(), be.xMax(), be.xMin(), be.xMax()};
            double ys[4] = {be.yMin(), be.yMin(), be.yMax(), be.yMax()};
            bool bboxOk = true;
            if (OGRCoordinateTransformation *ct = makeTransform(bLayer)) {
                bboxOk = (transformChecked(ct, 4, xs, ys) == 0);
                OGRCoordinateTransformation::DestroyCT(ct);
            }
            // This rect is only a read prefilter. A corner OGR left at
            // HUGE_VAL used to widen it to the whole planet; a NaN corner
            // would collapse it via min/max and quietly exclude every
            // feature. Leaving it unset reads the layer unfiltered, which is
            // slower but cannot lose data.
            if (bboxOk)
                auxBBox =
                    QRectF(QPointF(*std::min_element(xs, xs + 4), *std::min_element(ys, ys + 4)),
                           QPointF(*std::max_element(xs, xs + 4), *std::max_element(ys, ys + 4)));
        }
    }
    // else: AutoBBox (default) — the worker builds the 5 %-margin box.

    if (auxBBox.isNull()) {
        const double m = 0.05;
        const double dx = modelExt.width() * m, dy = modelExt.height() * m;
        auxBBox = QRectF(QPointF(modelExt.xMin() - dx, modelExt.yMin() - dy),
                         QPointF(modelExt.xMax() + dx, modelExt.yMax() + dy));
    }

    // ── Node candidates (SWMM nodes — already in mesh CRS) ───────────
    // Engine rim reads (invert + maxDepth) happen here — engine access is a
    // GUI-thread concern — but the in-domain filter and marker assignment
    // happen on the worker once the domains exist.
    SWMM_Engine engineForRim = layer->engine();
    const bool useRim = m_nodesUseRim->isChecked();
    out->includeJunctions = m_includeJunctions->isChecked();
    if (out->includeJunctions) {
        for (int c = SWMMModelLayer::CatJunctions; c <= SWMMModelLayer::CatDividers; ++c) {
            const auto cat = static_cast<SWMMModelLayer::Category>(c);
            for (int row = 0; row < layer->categoryCount(cat); ++row) {
                const QString name = layer->objectNameAt(cat, row);
                if (name.isEmpty())
                    continue;
                const int idx = layer->nodeIndex(name);
                if (idx < 0)
                    continue;
                // Every node type is a candidate (junctions, inlet junctions,
                // outfalls, storage, dividers) EXCEPT virtual junctions: they
                // are zero-storage split points on a conduit with no rim of
                // their own. They stay in couplingNodes below.
                if (layer->nodeIsVirtual(idx))
                    continue;
                double x = 0, y = 0;
                if (!layer->cachedNodeCoord(idx, &x, &y))
                    continue;

                PipelineInputs::CandidateNode cand;
                cand.name = name;
                cand.xy = QPointF(x, y);

                // Read the rim elevation (invert + maxDepth) once.  The
                // worker decides how it is used (rim pin vs DTM sample vs
                // IDW seed) based on nodesUseRim + DTM availability.
                double invert = 0.0, maxDepth = 0.0;
                cand.hasRim = engineForRim &&
                              swmm_node_get_invert_elev(engineForRim, idx, &invert) == SWMM_OK &&
                              swmm_node_get_max_depth(engineForRim, idx, &maxDepth) == SWMM_OK;
                cand.rimZ = invert + maxDepth;

                out->candidateNodes.append(cand);
            }
        }
    }
    out->nodesUseRim = useRim;
    out->nodeFlattenRadius = useRim ? m_nodeFlattenSpin->value() : 0.0;
    out->nodeMinSeparation = (m_nodeMinSepBox->isChecked() && m_nodeMinSepSpin->value() > 0.0)
                                 ? m_nodeMinSepSpin->value()
                                 : 0.0;

    // ── Coupling node list (Plan Part B) ─────────────────────────────
    // Every node with coordinates, independent of the junctions-as-Steiner
    // checkbox — the post-generation mapper decides vertex vs cell coupling.
    // No inDomain filter: the mapper classifies outside nodes itself.
    out->mapNodesAfterGen = m_mapNodesAfterGen->isChecked();
    if (out->mapNodesAfterGen) {
        for (int c = SWMMModelLayer::CatJunctions; c <= SWMMModelLayer::CatDividers; ++c) {
            const auto cat = static_cast<SWMMModelLayer::Category>(c);
            for (int row = 0; row < layer->categoryCount(cat); ++row) {
                const QString name = layer->objectNameAt(cat, row);
                if (name.isEmpty())
                    continue;
                const int idx = layer->nodeIndex(name);
                if (idx < 0)
                    continue;
                double x = 0, y = 0;
                if (!layer->cachedNodeCoord(idx, &x, &y))
                    continue;
                out->couplingNodes.append({name, QPointF(x, y)});
            }
        }
        if (m_mapOnlyCoupleable && m_mapOnlyCoupleable->isChecked())
            out->couplingNodes = mesh::coupleableNodes(layer->engine(), out->couplingNodes);
        out->authorCouplingCdArea = mesh::couplingAuthorsCdArea(layer->engine());
    }

    // ── Link candidates (SWMM links — already in mesh CRS) ───────────
    // Raw polylines only; dedupe → clip → simplify → endpoint filter and
    // marker assignment run on the worker.
    out->includeConduits = m_includeConduits->isChecked();
    if (out->includeConduits) {
        for (int c = SWMMModelLayer::CatConduits; c <= SWMMModelLayer::CatOutlets; ++c) {
            const auto cat = static_cast<SWMMModelLayer::Category>(c);
            for (int row = 0; row < layer->categoryCount(cat); ++row) {
                const QString name = layer->objectNameAt(cat, row);
                if (name.isEmpty())
                    continue;
                const int idx = layer->linkIndex(name);
                if (idx < 0)
                    continue;
                out->candidateLinks.append({name, layer->cachedLinkPolyline(idx)});
            }
        }
    }

    // ── Aux point layers (may be in a different CRS) ─────────────────
    // Apply a spatial filter to the OGR layer so only features within the
    // domain bbox are returned — avoids full-file scans of large shapefiles.
    // Reproject coordinates to mesh CRS when the layer CRS differs.
    for (const auto &rowP : rowsUsedAs(MeshRecipeModel::Use::FixedPoint)) {
        auto *vp = recipeLayer(rowP.sourceId);
        if (!vp || !vp->ogrLayer())
            continue;

        // useFZ: read feature Z as elevation (only honored for 3D layers).
        // When no DTM is selected and the layer cannot supply Z, the points
        // have no elevation source → hard-block.
        const bool useFZ = rowP.useZ && rowP.is3D;
        if (!haveDTM && !useFZ) {
            blockedLayers.append(vp->name());
            continue;
        }

        OGRLayer *ol = vp->ogrLayer();

        ol->SetSpatialFilterRect(auxBBox.left(), std::min(auxBBox.top(), auxBBox.bottom()),
                                 auxBBox.right(), std::max(auxBBox.top(), auxBBox.bottom()));
        ol->ResetReading();

        OGRCoordinateTransformation *ct = makeTransform(vp);

        // Record one candidate point: carry its Z when 3D + requested, else
        // fall back to the DTM (hasZ=false).  The exact in-domain filter is
        // applied by the worker once the domains exist.
        /**
         * @brief Append one usable transformed auxiliary point. Argument `p`: nullable borrowed OGR
         * point; failed XY transformation is counted/skipped. Returns: no value; uses finite
         * feature Z only when requested, otherwise needs DTM; records missing elevation source as a
         * collection error.
         */
        auto pushPoint = [&](const OGRPoint *p) {
            if (!p)
                return;
            double x = p->getX(), y = p->getY();
            // Z is vertical — not reprojected by a 2D transform.
            // Drop the point outright if PROJ could not place it: an aux point
            // is an optional refinement seed, and forwarding a non-finite one
            // would abort the whole run at the generator's finiteness screen.
            if (!xformPt(ct, x, y)) {
                ++nAuxPointsUnprojectable;
                return;
            }
            double z = 0.0;
            const bool fz = useFZ && p->Is3D() && std::isfinite(z = p->getZ());
            if (fz) {
                out->auxPoints.append({QPointF(x, y), z, true});
            } else if (haveDTM) {
                out->auxPoints.append({QPointF(x, y), 0.0, false});
            } else {
                // 2D feature inside a 3D layer with no DTM — no elevation source.
                if (!blockedLayers.contains(vp->name()))
                    blockedLayers.append(vp->name());
            }
        };

        OGRFeature *f = nullptr;
        while ((f = ol->GetNextFeature()) != nullptr) {
            if (auto *geom = f->GetGeometryRef()) {
                const auto gt = wkbFlatten(geom->getGeometryType());
                if (gt == wkbPoint) {
                    pushPoint(geom->toPoint());
                } else if (gt == wkbMultiPoint) {
                    const auto *mp = geom->toMultiPoint();
                    for (int j = 0; j < mp->getNumGeometries(); ++j)
                        pushPoint(mp->getGeometryRef(j)->toPoint());
                }
            }
            OGRFeature::DestroyFeature(f);
        }
        if (ct)
            OGRCoordinateTransformation::DestroyCT(ct);
        ol->SetSpatialFilter(nullptr); // clear filter for other callers
    }

    // ── Aux line layers (may be in a different CRS) ───────────────────
    for (const auto &rowL : rowsUsedAs(MeshRecipeModel::Use::BreakLine)) {
        auto *vl = recipeLayer(rowL.sourceId);
        if (!vl || !vl->ogrLayer())
            continue;

        const bool useFZ = rowL.useZ && rowL.is3D;
        if (!haveDTM && !useFZ) {
            blockedLayers.append(vl->name());
            continue;
        }

        OGRLayer *ol = vl->ogrLayer();

        ol->SetSpatialFilterRect(auxBBox.left(), std::min(auxBBox.top(), auxBBox.bottom()),
                                 auxBBox.right(), std::max(auxBBox.top(), auxBBox.bottom()));
        ol->ResetReading();

        OGRCoordinateTransformation *ct = makeTransform(vl);
        OGRFeature *f = nullptr;
        while ((f = ol->GetNextFeature()) != nullptr) {
            /**
             * @brief Append one transformed auxiliary line candidate. Argument `ls`: nullable
             * borrowed OGR line with at least two points. Returns: no value; absent elevation
             * source blocks collection, failed XY vertices are counted/dropped (bridging their
             * span), and fewer than two survivors are skipped. Requested feature Z is copied
             * without vertical reprojection.
             */
            auto pushLS = [&](const OGRLineString *ls) {
                if (!ls || ls->getNumPoints() < 2)
                    return;
                // A 2D feature with no DTM has no elevation source for its
                // vertices — block rather than silently IDW from distant seeds.
                const bool fz = useFZ && ls->Is3D();
                if (!haveDTM && !fz) {
                    if (!blockedLayers.contains(vl->name()))
                        blockedLayers.append(vl->name());
                    return;
                }
                // Raw transformed vertices (+ per-vertex Z for 3D lines);
                // featureZ seeding, dedupe/clip/simplify, and the endpoint
                // domain rule are applied by the worker.
                PipelineInputs::AuxLine al;
                al.hasZ = fz;
                al.sourceId = vl->layerId() + ":" + QString::number(f->GetFID());
                al.sourceLabel = tr("%1 — feature %2").arg(vl->name()).arg(f->GetFID());
                if (m_constraintSources)
                    al.sourcePolicy = m_constraintSources->policy("line:" + vl->layerId());
                const int simplifyField = f->GetFieldIndex("mesh_simplify");
                if (simplifyField >= 0 && f->IsFieldSetAndNotNull(simplifyField)) {
                    const auto value =
                        QString::fromUtf8(f->GetFieldAsString(simplifyField)).trimmed().toLower();
                    if (value == "preserve")
                        al.simplificationMode = 0;
                    else if (value == "simplify")
                        al.simplificationMode = 1;
                    else if (value != "inherit" && !value.isEmpty())
                        al.simplificationMode = 2;
                }
                for (auto field : {std::pair<const char *, std::optional<double> *>(
                                       "mesh_xy_tol", &al.xyTolerance),
                                   {"mesh_z_tol", &al.zTolerance}}) {
                    const int index = f->GetFieldIndex(field.first);
                    if (index >= 0 && f->IsFieldSetAndNotNull(index)) {
                        bool numeric = false;
                        const double value = QString::fromUtf8(f->GetFieldAsString(index)).toDouble(&numeric);
                        *field.second = numeric ? value : std::numeric_limits<double>::quiet_NaN();
                    }
                }
                al.path.reserve(ls->getNumPoints());
                if (fz)
                    al.z.reserve(ls->getNumPoints());
                for (int j = 0; j < ls->getNumPoints(); ++j) {
                    double x = ls->getX(j), y = ls->getY(j);
                    // Z vertical — not reprojected. A vertex PROJ cannot place
                    // is dropped rather than carried as HUGE_VAL; the path is
                    // a constraint polyline, so a missing interior vertex just
                    // straightens that span.
                    if (!xformPt(ct, x, y)) {
                        ++nAuxLineVertsUnprojectable;
                        continue;
                    }
                    al.path.append(QPointF(x, y));
                    if (fz)
                        al.z.append(ls->getZ(j));
                }
                if (al.path.size() < 2)
                    return; // nothing usable survived
                out->auxLines.append(std::move(al));
            };
            if (auto *gg = f->GetGeometryRef()) {
                const auto gt = wkbFlatten(gg->getGeometryType());
                if (gt == wkbLineString)
                    pushLS(gg->toLineString());
                else if (gt == wkbMultiLineString) {
                    const auto *ml = gg->toMultiLineString();
                    for (int j = 0; j < ml->getNumGeometries(); ++j)
                        pushLS(ml->getGeometryRef(j)->toLineString());
                }
            }
            OGRFeature::DestroyFeature(f);
        }
        if (ct)
            OGRCoordinateTransformation::DestroyCT(ct);
        ol->SetSpatialFilter(nullptr);
    }

    // ── Hard-block: aux features with no elevation source ────────────
    // A constraining point/line layer that is included with neither a DTM nor
    // a usable feature Z has no way to be elevated — refuse to generate.
    if (!blockedLayers.isEmpty()) {
        blockedLayers.removeDuplicates();
        return fail(tr("These constraining layers have no elevation source — they carry "
                       "no Z coordinate and no DTM raster is selected:\n\n  • %1\n\n"
                       "Select a DTM raster, enable \"use Z\" on a 3D layer, or uncheck "
                       "the layer.")
                        .arg(blockedLayers.join(QStringLiteral("\n  • "))));
    }

    if (nAuxPointsUnprojectable > 0 || nAuxLineVertsUnprojectable > 0) {
        if (out->geometryMode != 0)
            return fail(tr("Included constraint coordinates could not be transformed to the mesh CRS (%1 points, %2 line vertices). Repair their CRS or geometry before using preserve/bounded policies.")
                .arg(nAuxPointsUnprojectable).arg(nAuxLineVertsUnprojectable));
        // Not fatal — these are optional constraints, and the mesh is valid
        // without them. But dropping input silently is not acceptable either:
        // the note reaches the run log, not only the developer log.
        qCWarning(lcMeshPerf) << "[Mesh] aux geometry dropped, could not reproject to the mesh"
                              << "CRS:" << nAuxPointsUnprojectable << "point(s),"
                              << nAuxLineVertsUnprojectable << "line vertex/vertices";
        out->inputNotes << tr("Constraint geometry could not be transformed to the mesh CRS and "
                              "was left out: %1 point(s), %2 line vertex/vertices. Repair the "
                              "layer's CRS or geometry to include it.")
                               .arg(nAuxPointsUnprojectable)
                               .arg(nAuxLineVertsUnprojectable);
    }

    // ── Region marker seeds (subcatchments) ──────────────────────────
    // Use name-based objectExtent() for the seed point — this is safe,
    // consistent, and avoids any index-mapping assumption between
    // categoryCount(CatSubcatchments) and cachedSubcatchVertices(i).
    // The bounding-box centroid is a reliable interior point for all
    // but highly concave subcatchments; the mesher propagates the region
    // attribute by flood fill from the seed, bounded by constraints. The region
    // attribute (marker) is assigned by the worker, after node/link
    // markers, preserving the original numbering.
    out->includeSubcatch = m_includeSubcatch->isChecked();
    if (out->includeSubcatch) {
        const auto cat = SWMMModelLayer::CatSubcatchments;
        for (int row = 0; row < layer->categoryCount(cat); ++row) {
            const QString name = layer->objectNameAt(cat, row);
            if (name.isEmpty())
                continue;
            const MapExtent ce = layer->objectExtent(name);
            if (!ce.isValid())
                continue;
            out->subcatchSeeds.append(
                {name, QPointF((ce.xMin() + ce.xMax()) * 0.5, (ce.yMin() + ce.yMax()) * 0.5)});
        }
    }

    // Steiner snap-and-dedupe runs on the worker, after it has assembled
    // steinerPoints from the filtered candidates.

    // ── Quad regions: layer identity (read on the worker) and named
    // subcatchments (rings already cached in the mesh CRS) ─────────────
    /**
     * @brief The layer's CRS as WKT. The layer object, not the file, is authoritative for the
     * CRS (the user may have overridden it) — same as boundaryCRSWkt above.
     */
    const auto layerWkt = [](GISVectorLayer *v) {
        QString text;
        if (v->srs())
            if (auto *srs = v->srs()->ogrSpatialReference()) {
                char *wkt = nullptr;
                if (srs->exportToWkt(&wkt) == OGRERR_NONE)
                    text = QString::fromUtf8(wkt);
                CPLFree(wkt);
            }
        return text;
    };
    for (const auto &regionRow : rowsUsedAs(MeshRecipeModel::Use::Region))
        if (auto *qLayer = recipeLayer(regionRow.sourceId)) {
            PipelineInputs::QuadRegionLayerSpec spec;
            spec.path = qLayer->filePath();
            spec.layerName = qLayer->ogrLayerName();
            spec.crsWkt = layerWkt(qLayer);
            out->quadRegionLayers.append(std::move(spec));
        }
    for (const auto &buildingRow : rowsUsedAs(MeshRecipeModel::Use::Building))
        if (auto *bLayer = recipeLayer(buildingRow.sourceId))
            out->buildingLayers.append(
                {bLayer->filePath(), bLayer->ogrLayerName(), layerWkt(bLayer)});
    // ── Size zones: layer identity and size (polygons read on the worker) ──
    for (const auto &zoneRow : rowsUsedAs(MeshRecipeModel::Use::SizeZone))
        if (auto *zLayer = recipeLayer(zoneRow.sourceId)) {
            PipelineInputs::SizeZoneLayerSpec spec;
            spec.path = zLayer->filePath();
            spec.layerName = zLayer->ogrLayerName();
            spec.crsWkt = layerWkt(zLayer);
            spec.maximumSize = zoneRow.sizeM / out->meshLinearUnitToSI;
            out->sizeZoneLayers.append(std::move(spec));
        }
    if (m_quadRegionSubcatchEdit) {
        const QStringList ids =
            m_quadRegionSubcatchEdit->text().split(QLatin1Char(','), Qt::SkipEmptyParts);
        const auto cat = SWMMModelLayer::CatSubcatchments;
        for (const QString &rawId : ids) {
            const QString id = rawId.trimmed();
            if (id.isEmpty())
                continue;
            // objectNameAt(CatSubcatchments, row) and cachedSubcatchVertices(row)
            // index the same cache, so the row found by name is the ring's.
            QVector<QPointF> ring;
            bool found = false;
            for (int row = 0; row < layer->categoryCount(cat); ++row) {
                if (layer->objectNameAt(cat, row) != id)
                    continue;
                found = true;
                ring = layer->cachedSubcatchVertices(row);
                break;
            }
            if (!found)
                return fail(tr("Quad region: subcatchment '%1' not found").arg(id));
            if (ring.size() < 3)
                return fail(tr("Quad region: subcatchment '%1' has no polygon").arg(id));
            mesh::QuadRegion r;
            r.ring = QPolygonF(ring);
            // Same spelling the worker gives RegionMarker tags, so the cells
            // inside match the region-defaults table rows.
            r.tag = QStringLiteral("subcatch_%1").arg(id);
            out->quadRegions.append(std::move(r));
        }
    }
    // Patch boundary vertices are matched to the generator output by a
    // hundredth of the floor size.
    out->genOpts.patchSnapEps = 0.01 * out->minCellSize;

    if (m_corridorSources) {
        QString error;
        if (!m_corridorSources->sources(&out->corridorSources, &error))
            return fail(error);
        for (auto &source : out->corridorSources)
            if (source.meshCRSWkt.isEmpty())
                source.meshCRSWkt = out->meshCRSWkt;
        // Only river rows' recipes mesh (syncCorridorEditor() normally drops the others).
        out->corridorSources.removeIf([this](const mesh::CorridorSource &source) {
            const int row = corridorRow(source);
            return row >= 0 && m_recipe->rows()[row].use != MeshRecipeModel::Use::River;
        });
    }

    // ── Output ───────────────────────────────────────────────────────
    out->outputMode = m_outputExternal->isChecked() ? mesh::MeshOutputMode::External
                                                    : mesh::MeshOutputMode::Inline;
    out->meshOutputPath = m_meshPathEdit->text().trimmed();
    out->manningsN = m_manningsValueSpin->value();
    out->initDepth = m_initDepthSpin->value();
    out->initIsHgl = m_initModeCombo && m_initModeCombo->currentIndex() == 1;

    // ── Region defaults (GG0d, GUI plan §3.3) ────────────────────────
    // Read on the GUI thread and copied BY VALUE — the worker never touches
    // the widget. Both containers stay empty for a dialog whose table was
    // never edited, so the pipeline below behaves exactly as it did before
    // the table existed.
    if (m_regionDefaults) {
        QString regionErr;
        if (!m_regionDefaults->validate(&regionErr))
            return fail(regionErr);

        out->infilDefaults = m_regionDefaults->infilDefaults();

        const auto rows = m_regionDefaults->rows();
        for (const auto &r : rows) {
            // Row 0 is '*', whose values are already in manningsN/initDepth
            // above; a region row with both cells blank is still inheriting
            // and must not be materialized.
            if (r.tag == QLatin1String("*"))
                continue;
            const bool hasN = !std::isnan(r.manningsN);
            const bool hasD = !std::isnan(r.initDepth);
            if (!hasN && !hasD)
                continue;

            PipelineInputs::RegionHydraulics rh;
            rh.manningsN = hasN ? r.manningsN : out->manningsN;
            rh.initDepth = hasD ? r.initDepth : out->initDepth;
            out->regionHydraulics.insert(r.tag, rh);
        }
    }

    // ── Infiltration step ────────────────────────────────────────────
    // [2D_INFILTRATION_OPTIONS] belongs to the mesh a generated one replaces, so the generated mesh
    // carries the model's current step and a save writes it back.
    SWMM_Infil2DOptions infilOptions{};
    if (swmm_infil2d_get_options(layer->engine(), &infilOptions) == SWMM_OK)
        out->infilStep = infilOptions.infil_step;

    // ── Vertical Z conversion factor ─────────────────────────────────
    // Elevations are written in the unit the engine reads the mesh in: under the SI header a meter
    // CRS gets it scales nothing, else it scales the mesh by FLOW_UNITS. Another unit would put the
    // surface at the wrong height (feet read as meters).
    out->zConversionFactor = m_zFactorSpin ? m_zFactorSpin->value() : 1.0;
    const QString verticalUnit = m_meshVertCRSCombo->currentData().toString();
    const bool projectSI = UnitSystem::instance()->isSI();
    // A mesh written in project units is read in the project's length unit, coordinates included:
    // a coordinate system in another unit would be misread (feet read as meters).
    if (!mesh::unitsHeaderIsSI(out->meshLinearUnitName) &&
        std::abs(out->meshLinearUnitToSI / (projectSI ? 1.0 : swmmunits::kFtToM) - 1.0) > 1e-5)
        return fail(
            tr("The coordinate system is in %1, but the engine reads a mesh in project units "
               "as %2. Choose a coordinate system in %3.")
                .arg(out->meshLinearUnitName,
                     projectSI ? tr("meters (SI flow units)") : tr("feet (US flow units)"),
                     projectSI ? tr("meters") : tr("meters or feet")));
    out->verticalUnitToSI = engineVerticalUnitToSI(out->meshLinearUnitName, projectSI);
    if (verticalUnit != QLatin1String("auto") &&
        (verticalUnit == QLatin1String("ft") ? swmmunits::kFtToM : 1.0) != out->verticalUnitToSI)
        return fail(tr("The engine reads this mesh's elevations in %1 (%2), so the mesh vertical "
                       "unit must be %1 or Automatic.")
                        .arg(out->verticalUnitToSI == 1.0 ? tr("meters") : tr("feet"),
                             mesh::unitsHeaderIsSI(out->meshLinearUnitName)
                                 ? tr("the coordinate system is in meters")
                                 : tr("the project's length unit")));
    // Heights authored in the project's length unit (node rims, feature Z, the initial depth or
    // water surface, region depths) are written in that unit too.
    const double projectToMesh = (projectSI ? 1.0 : swmmunits::kFtToM) / out->verticalUnitToSI;
    if (projectToMesh != 1.0) {
        for (auto &node : out->candidateNodes)
            node.rimZ *= projectToMesh;
        for (auto &point : out->auxPoints)
            point.z *= projectToMesh;
        for (auto &line : out->auxLines)
            for (double &z : line.z)
                z *= projectToMesh;
        out->initDepth *= projectToMesh;
        for (auto &region : out->regionHydraulics)
            region.initDepth *= projectToMesh;
    }
    // The tolerance control is labeled in the model's length unit. Compare
    // it in the same output vertical unit as the generated vertex heights.
    out->terrainTolerance *= (UnitSystem::instance()->isSI() ? 1.0 : .3048) / out->verticalUnitToSI;

    applyResolution(*out);
    const double horizontalFactor =
        (UnitSystem::instance()->isSI() ? 1.0 : .3048) / out->meshLinearUnitToSI;
    out->geometryPolicy.maxZDeviation *=
        (UnitSystem::instance()->isSI() ? 1. : .3048) / out->verticalUnitToSI;
    auto sourceUnits = [&](mesh::ConstraintPolicyOverride &policy) {
        if (policy.maxDeviation) *policy.maxDeviation /= out->meshLinearUnitToSI;
        if (policy.minimumClearance) *policy.minimumClearance /= out->meshLinearUnitToSI;
        if (policy.maxZDeviation) *policy.maxZDeviation /= out->verticalUnitToSI;
    };
    sourceUnits(out->boundaryPolicy);
    sourceUnits(out->conduitPolicy);
    for (auto &line : out->auxLines) sourceUnits(line.sourcePolicy);
    out->trimDeviation *= horizontalFactor;
    out->conduitStripWidth *= horizontalFactor;
    out->nodeMinSeparation *= horizontalFactor;
    out->nodeFlattenRadius *= horizontalFactor;
    out->genOpts.patchSnapEps = .01 * out->minCellSize;

    // ── Elevation interpolation (no-DTM fallback) ────────────────────
    out->elevInterpMethod = ElevInterpMethod(m_elevMethodCombo->currentData().toInt());
    out->nnVariant = NNVariant(m_nnVariantCombo->currentData().toInt());
    out->idwPower = m_idwPowerSpin->value();

    return true;
}

// ---------------------------------------------------------------------------
// Accept → launch threaded pipeline
// ---------------------------------------------------------------------------

void MeshGenerationDialog::onAccept()
{
    startPipeline(false);
}

void MeshGenerationDialog::startSizePreview()
{
    m_sizeTimer->stop();
    if (!m_sizePreviewBtn->isChecked() || m_watcher)
        return;
    if (m_sizeWatcher) {
        m_sizeRerun = true;
        m_sizeWatcher->cancel();
        return;
    }
    PipelineInputs inputs;
    QString error;
    if (!collectInputs(&inputs, &error, true)) {
        clearSizePreview();
        m_estimateLabel->setText(error);
        m_estimateLabel->show();
        return;
    }
    inputs.constraintPreviewOnly = false;
    inputs.sizePreviewOnly = true;
    inputs.dtmPath.clear(); // sizes before terrain fitting
    m_sizePreviewCrs = inputs.meshCRSWkt;
    m_sizePreviewUnit = inputs.meshLinearUnitToSI < 0.5 ? QStringLiteral("ft") : QStringLiteral("m");
    m_estimateLabel->setText(tr("Measuring cell sizes…"));
    m_estimateLabel->show();
    m_sizeWatcher = new QFutureWatcher<PipelineResult>(this);
    connect(m_sizeWatcher, &QFutureWatcher<PipelineResult>::finished, this,
            &MeshGenerationDialog::onSizePreviewFinished);
    m_sizeWatcher->setFuture(QtConcurrent::run(runMeshPipeline, std::move(inputs)));
}

void MeshGenerationDialog::onSizePreviewFinished()
{
    QFutureWatcher<PipelineResult> *watcher = std::exchange(m_sizeWatcher, nullptr);
    watcher->deleteLater();
    if (std::exchange(m_sizeRerun, false)) {
        startSizePreview();
        return;
    }
    MapCanvas *canvas = m_pw ? m_pw->canvas() : nullptr;
    if (!m_sizePreviewBtn->isChecked() || !canvas)
        return;
    const QFuture<PipelineResult> future = watcher->future();
    if (future.resultCount() == 0) {
        clearSizePreview();
        return;
    }
    const PipelineResult result = future.result();
    if (!result.ok || result.sizeSquares.isEmpty()) {
        clearSizePreview();
        m_estimateLabel->setText(
            result.ok ? tr("No cell size applies inside the mesh area (no largest cell and no "
                           "refined features), so the cells follow the boundary and the terrain.")
                      : result.errorMsg);
        m_estimateLabel->show();
        return;
    }
    // Squares into the map's CRS, y flipped for the scene.
    OGRCoordinateTransformation *toMap = nullptr;
    OGRSpatialReference meshSrs;
    meshSrs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    SpatialReferenceSystem *mapSrs = canvas->canvasSRS();
    if (!m_sizePreviewCrs.isEmpty() && mapSrs && mapSrs->ogrSpatialReference() &&
        meshSrs.importFromWkt(m_sizePreviewCrs.toUtf8().constData()) == OGRERR_NONE &&
        !meshSrs.IsSame(mapSrs->ogrSpatialReference()))
        toMap = OGRCreateCoordinateTransformation(&meshSrs, mapSrs->ogrSpatialReference());
    const auto destroy = qScopeGuard([toMap] {
        if (toMap)
            OGRCoordinateTransformation::DestroyCT(toMap);
    });
    const qsizetype n = result.sizeSquares.size();
    std::vector<double> xs(size_t(4 * n)), ys(size_t(4 * n));
    for (qsizetype k = 0; k < n; ++k) {
        const QRectF &r = result.sizeSquares[k];
        const QPointF corners[4] = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
        for (int c = 0; c < 4; ++c) {
            xs[size_t(4 * k + c)] = corners[c].x();
            ys[size_t(4 * k + c)] = corners[c].y();
        }
    }
    CRSReproject::transformPointsInPlace(toMap, xs.data(), ys.data(), int(xs.size()));
    const auto [lo, hi] = std::minmax_element(result.sizeSquareSizes.cbegin(),
                                              result.sizeSquareSizes.cend());
    const double smallest = *lo, largest = *hi;
    // Finest red, coarsest blue, on a log scale.
    static const QColor stops[] = {QColor(0xd7, 0x30, 0x27), QColor(0xfc, 0x8d, 0x59),
                                   QColor(0xfe, 0xe0, 0x90), QColor(0x91, 0xbf, 0xdb),
                                   QColor(0x45, 0x75, 0xb4)};
    const auto colorOf = [&](double h) {
        const double t =
            largest > smallest ? std::log(h / smallest) / std::log(largest / smallest) : 0;
        const double u = std::clamp(t, 0.0, 1.0) * 4;
        const int i = std::min(int(u), 3);
        const double f = u - i;
        const QColor &a = stops[i], &b = stops[i + 1];
        return QColor::fromRgbF(float(a.redF() + f * (b.redF() - a.redF())),
                                float(a.greenF() + f * (b.greenF() - a.greenF())),
                                float(a.blueF() + f * (b.blueF() - a.blueF())));
    };
    if (!m_sizeOverlay)
        m_sizeOverlay = std::make_unique<SizeOverlay>();
    m_sizeOverlay->squares.resize(n);
    m_sizeOverlay->colors.resize(n);
    for (qsizetype k = 0; k < n; ++k) {
        QPolygonF square(4);
        for (int c = 0; c < 4; ++c)
            square[c] = QPointF(xs[size_t(4 * k + c)], -ys[size_t(4 * k + c)]);
        m_sizeOverlay->squares[k] = square;
        m_sizeOverlay->colors[k] = colorOf(result.sizeSquareSizes[k]);
    }
    canvas->addOverlay(m_sizeOverlay.get());
    invalidateMapOverlays(canvas);
    // Three significant figures.
    const double cells = result.estimatedCells;
    const double step = cells >= 1000 ? std::pow(10.0, std::floor(std::log10(cells)) - 2) : 1;
    m_estimateLabel->setText(
        tr("About %1 cells (±%2%), before terrain fitting. Squares show the largest cell allowed: "
           "%3 %5 (red) to %4 %5 (blue).")
            .arg(QLocale().toString(qint64(std::round(cells / step) * step)))
            .arg(kEstimateBandPercent)
            .arg(QLocale().toString(smallest, 'g', 3))
            .arg(QLocale().toString(largest, 'g', 3))
            .arg(m_sizePreviewUnit));
    if (m_minAngleSpin->value() > kEstimateMinAngleDeg)
        m_estimateLabel->setText(
            m_estimateLabel->text() +
            tr(" Above a %1° minimum angle (Cell sizes → Advanced → Cell shape), shape refinement "
               "can add several times more cells.")
                .arg(kEstimateMinAngleDeg));
    m_estimateLabel->show();
}

void MeshGenerationDialog::clearSizePreview()
{
    m_sizeTimer->stop();
    m_sizeRerun = false;
    if (m_sizeWatcher)
        m_sizeWatcher->cancel();
    m_estimateLabel->clear();
    m_estimateLabel->hide();
    if (m_sizeOverlay && m_pw && m_pw->canvas()) {
        m_pw->canvas()->removeOverlay(m_sizeOverlay.get());
        invalidateMapOverlays(m_pw->canvas());
    }
    m_sizeOverlay.reset();
}

void MeshGenerationDialog::onPreviewConstraints()
{
    startPipeline(true);
}

void MeshGenerationDialog::startPipeline(bool previewOnly)
{
    if (m_watcher)
        return;
    if (previewOnly && m_geometryModeCombo->currentIndex() == 0)
        return;
    if (!previewOnly)
        saveOptions();
    PipelineInputs inputs;
    QString err;
    if (!collectInputs(&inputs, &err, previewOnly)) {
        QMessageBox::critical(this, previewOnly ? tr("Cannot preview constraints") : tr("Cannot generate mesh"), err);
        return;
    }
    beginGenerationGuard();

    if (!previewOnly && !m_pw->corridorRecipeLoadError().isEmpty()) {
        const auto choice = QMessageBox::warning(
            this, tr("Replace unreadable corridor recipe?"),
            tr("The saved corridor recipe could not be loaded:\n\n%1\n\n"
               "Successful generation will replace it with the corridor settings in this dialog. "
               "The saved project changes only on Save. Continue?")
                .arg(m_pw->corridorRecipeLoadError()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (choice != QMessageBox::Yes) {
            clearGenerationGuard();
            return;
        }
    }

    // Confirm replacement of the working copy at an existing mesh path.
    // Publication of its saved file remains deferred until project Save.
    if (!previewOnly && inputs.outputMode == mesh::MeshOutputMode::External && !inputs.meshOutputPath.isEmpty() &&
        QFileInfo::exists(inputs.meshOutputPath)) {
        const auto ovBtn =
            QMessageBox::warning(this, tr("Replace mesh in this project?"),
                                 tr("A mesh file already exists at:\n\n%1\n\nGenerating will "
                                    "replace the working mesh in this project. The saved file "
                                    "will change only when you save the project. Continue?")
                                     .arg(QDir::toNativeSeparators(inputs.meshOutputPath)),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (ovBtn != QMessageBox::Yes) {
            clearGenerationGuard();
            return;
        }
    }
    if (!generationOwnerIsCurrent()) {
        clearGenerationGuard();
        QMessageBox::warning(
            this, tr("Project changed"),
            tr("The project changed while generation was being prepared. Review the inputs and generate again."));
        return;
    }

    // Show embedded progress bar and switch Generate→disabled, Cancel→"Stop".
    inputs.events = std::make_shared<meshkit::EventChannel>();
    m_runLog->beginRun(inputs.events);
    for (const QString &note : std::as_const(inputs.inputNotes))
        m_runLog->addNote(meshkit::Severity::Warning, note);
    m_resolutionWidget->showSettingsPage(m_runLog);
    m_progressBar->setValue(0);
    m_progressLabel->setText(tr("Starting…"));
    m_progressBar->setVisible(true);
    m_progressLabel->setVisible(true);
    m_generateBtn->setEnabled(false);
    m_previewBtn->setEnabled(false);
    m_runningPreview = previewOnly;
    m_cancelBtn->setText(previewOnly ? tr("Stop preview") : tr("Cancel Generation"));
    for (QWidget *page : std::as_const(m_inputPages))
        page->setEnabled(false);

    // Watcher forwards progress + completion to the main thread.
    m_watcher = new QFutureWatcher<PipelineResult>(this);
    connect(m_watcher, &QFutureWatcher<PipelineResult>::progressValueChanged, m_progressBar,
            &QProgressBar::setValue);
    connect(m_watcher, &QFutureWatcher<PipelineResult>::progressTextChanged, m_progressLabel,
            &QLabel::setText);
    connect(m_watcher, &QFutureWatcher<PipelineResult>::finished, this,
            &MeshGenerationDialog::onMeshFinished);

    m_watcher->setFuture(QtConcurrent::run(runMeshPipeline, std::move(inputs)));
}

void MeshGenerationDialog::onMeshFinished()
{
    const bool wasPreview = m_runningPreview;
    m_runningPreview = false;
    m_runLog->finish();
    // Restore UI state regardless of outcome.
    m_progressBar->setVisible(false);
    m_progressLabel->setVisible(true);
    m_generateBtn->setEnabled(true);
    m_previewBtn->setEnabled(m_geometryModeCombo->currentIndex() != 0);
    for (QWidget *page : std::as_const(m_inputPages)) page->setEnabled(true);
    m_cancelBtn->setText(tr("Close"));

    m_cancelBtn->setEnabled(true); // re-enable in all paths

    if (m_watcher->isCanceled()) {
        m_progressLabel->setText(wasPreview ? tr("Constraint preview canceled.") : tr("Generation canceled."));
        m_runLog->addNote(meshkit::Severity::Warning,
                          wasPreview ? tr("Constraint preview canceled.") :
                                       tr("Generation canceled; the previous mesh is unchanged."));
        m_watcher->deleteLater();
        m_watcher = nullptr;
        clearGenerationGuard();
        return;
    }

    // result() rethrows any exception captured from the worker thread.
    // The worker wrapper already converts exceptions into failed results,
    // but keep a belt-and-braces catch so a throw from the future machinery
    // itself can never terminate the app.
    PipelineResult result;
    try {
        result = m_watcher->result();
    } catch (const std::exception &e) {
        result.ok = false;
        result.errorMsg = tr("Mesh pipeline failed: %1").arg(QString::fromUtf8(e.what()));
    } catch (...) {
        result.ok = false;
        result.errorMsg = tr("Mesh pipeline failed with an unknown error.");
    }
    m_watcher->deleteLater();
    m_watcher = nullptr;

    if (!result.ok) {
        m_progressLabel->setText(wasPreview ? tr("Constraint preview failed.") : tr("Generation failed."));
        m_runLog->addNote(meshkit::Severity::Error, result.errorMsg);
        clearGenerationGuard();
        QMessageBox::critical(this, wasPreview ? tr("Constraint preview failed") : tr("Mesh generation failed"),
                              result.errorMsg.isEmpty() ? tr("Unknown error.") : result.errorMsg);
        return;
    }

    if (result.constraintPreviewOnly) {
        if (!generationOwnerIsCurrent()) {
            clearGenerationGuard();
            m_progressLabel->setText(tr("Project inputs changed; run the constraint preview again."));
            return;
        }
        clearGenerationGuard();
        m_constraintPreview->setPreview(std::move(result.constraintPreview), tr("Independent preparation audit passed."));
        m_resolutionWidget->showSettingsPage(m_constraintPreview);
        m_progressLabel->setText(tr("Constraint preview ready. No mesh was generated or replaced."));
        return;
    }

    if (result.status == meshkit::RunStatus::ResourceLimit || result.generationStats.refineCapped) {
        clearGenerationGuard();
        m_progressLabel->setText(tr("Resource limit reached — mesh not applied."));
        m_runLog->addNote(meshkit::Severity::Warning, result.summary);
        QMessageBox::warning(this, tr("Meshing resource limit reached"), result.summary);
        return;
    }

    // Compare ownership before any layer removal or engine mutation.
    if (!generationOwnerIsCurrent() || !m_pw->canvas()) {
        m_runLog->addNote(meshkit::Severity::Warning,
                          tr("Project inputs changed; generated mesh was not applied."));
        m_progressLabel->setText(tr("Generated mesh was not applied."));
        clearGenerationGuard();
        QMessageBox::warning(
            this, tr("Generated mesh was not applied"),
            tr("The project or its inputs changed while generation was running. "
               "The saved model and mesh were not changed. Review the inputs and generate again."));
        return;
    }
    const QString generatedModelPath = m_generationModelPath;
    if (result.constraintPreview.featuresTotal)
        m_constraintPreview->setPreview(std::move(result.constraintPreview), tr("Independent constraint audits passed."));
    QPointer<SWMM2DMeshLayer> generatedLayer;
    const int generatedCellCount = result.meshResult.triangles.size();
    clearGenerationGuard();
    QString corridorError;
    if (!mesh::corridorSourceFilesUnchanged(result.corridorSourceStamps, &corridorError)) {
        m_runLog->addNote(meshkit::Severity::Error, corridorError);
        m_progressLabel->setText(tr("Generated mesh was not applied."));
        QMessageBox::warning(this, tr("Generated mesh was not applied"), corridorError);
        return;
    }

    // Add the generated mesh layer to the canvas (main thread — safe).
    if (auto *canvas = m_pw->canvas()) {
        // Carry the generated 1D<->2D coupling onto the mesh vertices'
        // coupledNode field so the layer (and any later engine-sync save)
        // reflects it without a reload. The descriptive tag stays separate.
        for (auto it = result.coupling.vertexToNode.cbegin();
             it != result.coupling.vertexToNode.cend(); ++it) {
            const int vi = it.key();
            if (vi >= 0 && vi < result.meshResult.vertices.size())
                result.meshResult.vertices[vi].coupledNode = it.value();
        }

        const bool isExt = (result.outputMode == mesh::MeshOutputMode::External);
        // deferHeavyGeometry: build only the light scene geometry here on the
        // GUI thread; wireframe edges / spatial grids / vertex adjacency / BC
        // slots arrive via finishSceneGeometryAsync() below — same
        // progressive-load path as the file-open flow (swmmvis.cpp). The
        // synchronous build both froze the UI on a large generated mesh and
        // could throw bad_alloc inside a slot (std::terminate).
        std::unique_ptr<SWMM2DMeshLayer> pendingLayer;
        try {
            pendingLayer = std::make_unique<SWMM2DMeshLayer>(
                std::move(result.meshResult), isExt ? result.meshPath : generatedModelPath,
                /*parent=*/nullptr,
                /*deferHeavyGeometry=*/true);
            auto *meshLayer = pendingLayer.get();
            meshLayer->setExternalMesh(isExt);
            meshLayer->setOwnsGeneratedTopology(true);
            meshLayer->setMeshUnitsSI(result.meshUnitsSI);
            meshLayer->setActiveMesh(true);
            meshLayer->setName(result.meshPath.isEmpty() ? QStringLiteral("Mesh (inline)")
                                                         : QFileInfo(result.meshPath).fileName());

            // Propagate the SWMM model's CRS to the mesh layer so
            // rebuildSceneGeometry() can reproject from model CRS → canvas CRS.
            // Without this the mesh renders at raw local coordinates and never
            // appears on the map.
            if (m_pw->modelLayer() && m_pw->modelLayer()->srs())
                meshLayer->setSRS(new SpatialReferenceSystem(*m_pw->modelLayer()->srs(), meshLayer),
                                  /*ownsSRS=*/true);

        } catch (const std::exception &e) {
            m_progressLabel->setText(tr("Generated mesh was not applied."));
            m_runLog->addNote(meshkit::Severity::Error, QString::fromUtf8(e.what()));
            QMessageBox::critical(
                this, tr("Generated mesh was not applied"),
                tr("Could not prepare the generated layer: %1. The previous mesh remains available.")
                    .arg(QString::fromUtf8(e.what())));
            return;
        } catch (...) {
            m_progressLabel->setText(tr("Generated mesh was not applied."));
            m_runLog->addNote(meshkit::Severity::Error,
                              tr("Could not prepare the generated layer."));
            QMessageBox::critical(
                this, tr("Generated mesh was not applied"),
                tr("Could not prepare the generated layer. The previous mesh remains available."));
            return;
        }
        auto *meshLayer = pendingLayer.get();

        QString adoptionError;
        std::unique_ptr<ChannelMeshAdoptionCommand> adoption;
        bool prepared = false;
        try {
            adoption = std::make_unique<ChannelMeshAdoptionCommand>(m_pw, meshLayer,
                                                                    result.corridorSources);
            adoption->setText(tr("Generate mesh"));
            prepared = adoption->prepare({}, &adoptionError);
        } catch (const std::exception &e) {
            adoptionError =
                tr("Could not adopt the generated mesh: %1").arg(QString::fromUtf8(e.what()));
        } catch (...) {
            adoptionError = tr("Could not adopt the generated mesh.");
        }
        if (!prepared) {
            m_progressLabel->setText(tr("Generated mesh was not applied."));
            m_runLog->addNote(meshkit::Severity::Error, adoptionError);
            // Once constructed, the command owns detached mesh layers.
            if (adoption)
                pendingLayer.release();
            QMessageBox::critical(this, tr("Generated mesh was not applied"), adoptionError);
            return;
        }
        pendingLayer.release();
        canvas->undoStack()->push(adoption.release());
        m_pw->attachMeshLayer(meshLayer);
        generatedLayer = meshLayer;
        // Kick the deferred heavy build now that the layer is adopted —
        // mirrors the file-open path (swmmvis.cpp attachMesh2DLayersAsync).
        meshLayer->finishSceneGeometryAsync();
    }

    // Keep the completed report in the dialog, with the same map action.
    for (const auto &warning : result.alignmentWarnings)
        m_runLog->addNote(meshkit::Severity::Warning, warning);
    if (!result.exceptionCells.isEmpty()) {
        const QSet<int> indices(result.exceptionCells.begin(), result.exceptionCells.end());
        const QPointer<SWMM2DMeshLayer> layer = generatedLayer;
        m_runLog->setHighlightAction([layer, indices] {
            if (layer)
                layer->setHighlightedTriangles(indices);
        });
    }

    m_pw->setCorridorSources(result.corridorSources);
    m_pw->setCorridorRecipeLoadError({});
    m_pw->setHasChanges(true);
    auto options = m_pw->meshGenerationOptions();
    const double toSI = result.verticalUnitToSI;
    QJsonObject lastRun = result.metrics;
    const QJsonObject terrainStats{
        {QStringLiteral("cells"), generatedCellCount},
        {QStringLiteral("toleranceM"), result.terrainToleranceUsed * toSI},
        {QStringLiteral("unresolved"), result.generationStats.terrainUnresolved},
        {QStringLiteral("unknown"), result.generationStats.terrainUnknown},
        {QStringLiteral("maxErrorBoundM"), result.generationStats.maxTerrainError * toSI}};
    for (auto it = terrainStats.begin(); it != terrainStats.end(); ++it)
        lastRun.insert(it.key(), it.value());
    options[QStringLiteral("lastRun")] = lastRun;
    m_pw->setMeshGenerationOptions(options);
    m_meshApplied = true;
    emit meshApplied();
    m_progressLabel->setText(result.status == meshkit::RunStatus::CompleteWithExceptions
                                 ? tr("Mesh applied with exceptions. Review the run log.")
                                 : tr("Mesh applied."));
    m_runLog->addNote(meshkit::Severity::Info,
                      tr("Mesh applied to the project. Files will be written on Save."));
    m_generateBtn->setText(tr("Generate again"));
}

// ---------------------------------------------------------------------------
// Cancel / close
// ---------------------------------------------------------------------------

void MeshGenerationDialog::onCancelOrReject()
{
    if (m_watcher && m_watcher->isRunning()) {
        // Worker is active — request cancellation; onMeshFinished will
        // restore the UI and clean up the watcher.
        m_watcher->cancel();
        m_cancelBtn->setEnabled(false); // prevent double-cancel
        m_progressLabel->setText(tr("Canceling…"));
    } else {
        reject();
    }
}

// ---------------------------------------------------------------------------
// Browse
// ---------------------------------------------------------------------------

void MeshGenerationDialog::onBrowseMeshPath()
{
    const QString picked =
        QFileDialog::getSaveFileName(this, tr("Choose Mesh File"), m_meshPathEdit->text(),
                                     tr("SWMMVis 2D Mesh (*.2dm);;All files (*)"));
    if (!picked.isEmpty())
        m_meshPathEdit->setText(picked);
}
