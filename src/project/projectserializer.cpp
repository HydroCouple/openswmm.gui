#include "output/outputstatsregistry.h"
#include "output/traceanalysisstore.h"
#include "output/tracecontroller.h"
#include "layers/traceanalysislayer.h"
#include "ui/dialogs/traceanalysisdialog.h"
/**
 * @file      projectserializer.cpp
 * @brief     `.oswp` sidecar serializer.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "project/projectserializer.h"
#include "plugins/extensionstateregistry.h"
#include "core/enginestring.h"
#include "core/preferencesmanager.h"
#include <QSettings>
#include "project/profilesectionstore.h"
#include "project/groundwaterrecipestore.h"
#include "project/meshcorridorrecipe.h"

#include "connections/basemapconnection.h"
#include "layers/annotationlayer.h"
#include "layers/modelbackdroplayer.h"
#include "layers/modellabelslayer.h"
#include "layers/featurelayer.h"
#include "layers/gisrasterlayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/timeserieslayer.h"
#include "layers/unavailablelayer.h"
#include "layers/openswmmvislayer.h"
#include "layers/particletracelayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "layers/wmslayer.h"
#include "layers/wmtslayer.h"
#include "layers/xyztilelayer.h"
#include "map/legendstyleundorecorder.h"
#include "map/mapcanvas.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"

#include <openswmm/engine/openswmm_model.h> // swmm_get_crs
#include "project/swmmvisproject.h"
#include "swmmvisprojectwindow.h"

// Slice S6.1 — round-trip per-layer sublayer state.
#include "render/isublayerhost.h"

// Slice BI-MK.3 — per-layer IFeatureRenderer round-trip needs the concrete
// renderer types so the factory in `makeRendererFromJson` can dispatch on
// the "id" discriminator. MultiKindRenderer included so MultiKind ↔ Multi
// layer renderers (BI-MK.1.41 once it ships) round-trip too.
#include "render/ifeaturerenderer.h"
#include "render/labelconfig.h"
#include "render/multikindrenderer.h"
// Slice Z.13-attach — per-layer TemporalSpec persistence.
#include "render/temporalspec.h"
// Slice Z.14-attach — per-layer MaskSpec persistence.
#include "render/maskspec.h"
// Slice Z.15-attach — per-layer AuxiliaryStorageSpec persistence.
#include "render/auxiliarystoragespec.h"
// Slice Z.16-attach — per-layer external-table joins persistence.
#include "render/joinspec.h"
// Slice Z.12-attach — per-layer DiagramSpec persistence.
#include "render/diagramspec.h"
#include "render/renderers/categorizedrenderer.h"
#include "render/renderers/graduatedrenderer.h"
#include "render/renderers/rulebasedrenderer.h"
#include "render/renderers/singlesymbolrenderer.h"
#include "render/legendoverlaystyle.h"
#include "render/stylefileio.h"
// Slice B.7 — Rule-level metadata persistence.
#include "render/rule.h"
#include "render/rulelist.h"
#include "ui/widgets/legendoverlay.h"
#include "ui/widgets/timeoverlay.h"
#include "render/timeoverlaystyle.h"
#include "scene/globeview.h"
#include "scene/scenecameramodel.h"
#include "scene/terraindisplaymodel.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QPointer>
#include <QUuid>
#include <memory>
#include <QScopeGuard>
#include <cmath>
#include <optional>
#include <utility>

namespace
{

// Keys — centralized so the schema is easy to audit in one place
// and the same strings aren't repeated across serialize/parse paths.
// QString-typed so QJsonObject::operator[] / .value() accept them
// across Qt versions without overload ambiguity.
const QString kSchemaVersion = QStringLiteral("schemaVersion");
const QString kInpPath = QStringLiteral("inpPath");
const QString kEngineVersion = QStringLiteral("engineVersion");
const QString kLayer = QStringLiteral("layer");
const QString kCrsAuthority = QStringLiteral("crsAuthority");
const QString kCrsCode = QStringLiteral("crsCode");
const QString kCategoryOrder = QStringLiteral("categoryOrder");
const QString kObjectOrder = QStringLiteral("objectOrder");
const QString kHiddenObjects = QStringLiteral("hiddenObjects");
const QString kCanvas = QStringLiteral("canvas");
const QString kExtent = QStringLiteral("extent");
// Slice LTR-2026-09-19 — layer-tree ordering, both inside the canvas block
// and purely additive (older readers ignore them; files without them load
// with the default group order and the section-by-section stack order).
//   layerGroupOrder : CategoryId ints, top of tree first
//                     (MapCanvas::layerGroupOrder).
//   layerOrder      : MapCanvas::layerOrderKey() per layer, bottom → top
//                     (applied incrementally by addLayer() as layers
//                     arrive — see MapCanvas::setPendingLayerOrder).
const QString kLayerGroupOrder = QStringLiteral("layerGroupOrder");
const QString kLayerOrder = QStringLiteral("layerOrder");
// 3D globe viewer (plan R6), inside the canvas block and purely additive: the document's map
// renderer ("2d" or "3d") and the 3D camera once the user has moved it. Files without them open
// in 3D, in plan view on their extent.
const QString kMapRenderer = QStringLiteral("renderer");
const QString kCamera = QStringLiteral("camera");
// 3D globe viewer (P3, R9): the terrain display (exaggeration, opacity, hillshade, elevationTint;
// P4.7 R23: worldBasemap, surfaceColor; R17: networkPlacement; heightSource when forced) when it
// is not the default; inside the canvas block and purely additive.
const QString kTerrainDisplay = QStringLiteral("terrainDisplay");
const QString kResultLayers = QStringLiteral("resultLayers");
// Slice S6.1 (RENDERING_OUTPUT_SUBLAYERS_PLAN.md) — companion to kResultLayers.
// Object keyed by the same relative path as each entry in kResultLayers;
// value is `ISublayerHost::saveSublayersToJson(*host)`. Purely additive —
// older readers ignore this key; legacy `.oswp` files without it pick up
// sublayer defaults on load.
const QString kResultLayerSublayers = QStringLiteral("resultLayerSublayers");

// Slice X.14 — companion map for SWMMResultsLayer per-kind renderers.
// Keyed by the same relative results-file path used in kResultLayers;
// value is a map of `kindKey` → renderer JSON for any kind that has a
// non-default renderer installed.  Schema additive; older readers
// ignore it and the layer's compiled defaults are used.
const QString kResultLayerKindRenderers = QStringLiteral("resultLayerKindRenderers");

// Companion map for per-run report files. Keyed by the same relative
// results-file path used in kResultLayers; value is the run's `.rpt`
// path relative to the .oswp. Schema additive — older readers ignore
// it; loads without it leave the layer's report path empty.
const QString kResultLayerReports = QStringLiteral("resultLayerReports");

// Schema v4 — multi-instance project (Slice AA-3.2)
const QString kSessions = QStringLiteral("sessions");
const QString kSessionId = QStringLiteral("id");
const QString kSessionTitle = QStringLiteral("title");
const QString kNotesHtml = QStringLiteral("notesHtml");

// Terrain editing state (schema v5+)
const QString kTerrain = QStringLiteral("terrain");
const QString kTerrainLayer = QStringLiteral("activeLayerPath");
const QString kTerrainNodeOffset = QStringLiteral("nodeOffsetM");
const QString kTerrainLinkOffset = QStringLiteral("linkOffsetM");
const QString kTerrainVertUnit = QStringLiteral("verticalUnit");

// 2D mesh layer display state — Slice AZ.3.7 (schema v5+, additive).
// Mesh layers are auto-loaded by openSingleINP from the [2D_MESH_FILE]
// referenced in the .inp; this block carries only display state and is
// matched back to the live layer by resolved sourcePath.
const QString kMeshLayers = QStringLiteral("meshLayers");
const QString kChannelBurn = QStringLiteral("channelBurn");
const QString kMeshCorridors = QStringLiteral("meshCorridors");
const QString kMeshSourcePath = QStringLiteral("sourcePath");
const QString kMeshVisible = QStringLiteral("visible");
const QString kMeshActive = QStringLiteral("active");
const QString kMeshShowNodes = QStringLiteral("showMeshNodes");
const QString kMeshShowEdges = QStringLiteral("showEdges");
const QString kMeshHillshade = QStringLiteral("hillshade");
const QString kMeshHsAzimuth = QStringLiteral("azimuth");
const QString kMeshHsAltitude = QStringLiteral("altitude");
const QString kMeshHsZExag = QStringLiteral("zExag");
const QString kMeshHsMinLit = QStringLiteral("minLit");
const QString kMeshContours = QStringLiteral("contours");
const QString kMeshContShow = QStringLiteral("show");
const QString kMeshContIntervals = QStringLiteral("intervals");
const QString kMeshContColor = QStringLiteral("color");
const QString kMeshContWidth = QStringLiteral("width");
const QString kMeshContFilled = QStringLiteral("filled");             // BJ.2-filled
const QString kMeshContFilledAlpha = QStringLiteral("filledOpacity"); // BJ.2-filled

// Full sublayer state (visibility, opacity, and each SublayerStyle's toJson)
// for the mesh layer's fill / edge / node / band / isoline sublayers — the
// same payload SWMMResultsLayer already round-trips under
// kResultLayerSublayers. Purely additive: the hand-rolled fields above stay
// authoritative for anything they cover, and this is applied after them so
// the richer sublayer state wins where the two overlap.
//
// Without this, style bag settings that have no hand-rolled field — the
// fill ClassificationScheme, colorByAttribute, and the edge BC colors —
// are lost on project reopen.
const QString kMeshSublayers = QStringLiteral("sublayers");

// Per-layer IFeatureRenderer JSON (BI-MK.3, schema v5+, additive).
// Holds whatever rendererId the layer's renderer() returns — typically
// "single", "graduated", "categorized", "rule" or "multikind". Empty /
// missing → keep the layer's compiled default renderer.
const QString kRenderer = QStringLiteral("renderer");

// 2D results layers (schema additive). Each entry reopens a previous
// run's HDF5 2D output on project load with its saved styling. The
// layer itself is created by the async 2D auto-load in SWMMVis
// (maybeLoad2DResults) — applySession only stashes these entries on the
// project window; the auto-load consumes them once the .h5 is open.
const QString kResults2D = QStringLiteral("results2DLayers");
const QString kResults2DPath = QStringLiteral("path");
const QString kResults2DName = QStringLiteral("name");
const QString kResults2DVisible = QStringLiteral("visible");
const QString kResults2DOpacity = QStringLiteral("opacity");
const QString kResults2DDryDepth = QStringLiteral("dryDepth");
const QString kResults2DMaxDepth = QStringLiteral("maxDepth");
const QString kResults2DMaxVel = QStringLiteral("maxVelocity");
const QString kResults2DSublayers = QStringLiteral("sublayers");
// Particle trace layers (PARTICLE_TRACER_PLAN_2026-12-09.md phase 5). Each entry reopens a
// `.ptrace-<n>.h5` sidecar as a ParticleTraceLayer. The sidecar is self-describing, so the
// layer is created in applySession itself; it binds to its 2D results layer's frame cursor
// when that layer appears (SWMMVisProjectWindow's layerAdded hook).
const QString kParticleTraceLayers = QStringLiteral("particleTraceLayers");

// Slice X.14 — per-kind IFeatureRenderer JSON for SWMMModelLayer /
// SWMMResultsLayer.  Mapped object keyed by the kind name returned by
// `SWMMModelLayer::kindKey` (e.g. "junctions", "conduits").  Each value
// is the renderer's `toJson()` payload.  Schema purely additive —
// older readers ignore this key, and a saved project without it falls
// back to the layer's compiled default renderers.
const QString kKindRenderers = QStringLiteral("kindRenderers");
// Slice B.7 — Rule-level metadata (name/filter/blend/rebinPerFrame/
// symbolLevelsEnabled) that the existing kindRenderers block doesn't
// cover. Keyed by the Rule's name in the layer's RuleList.
const QString kRuleMetadata = QStringLiteral("ruleMetadata");

// Slice X.18 — full label config JSON.  Schema additive; older readers
// ignore it and the legacy `showLabels` bool elsewhere keeps working.
const QString kLabelConfig = QStringLiteral("labelConfig");

// Slice Z.13-attach — per-layer TemporalSpec. Default-constructed
// TemporalSpec (enabled=false) elides to keep JSON minimal for projects
// that never touched the Temporal tab.
const QString kTemporalSpec = QStringLiteral("temporal");

// Slice Z.14-attach — per-layer MaskSpec. Same elide-on-default behavior.
const QString kMaskSpec = QStringLiteral("mask");

// Slice Z.15-attach — per-layer AuxiliaryStorageSpec.
const QString kAuxStorageSpec = QStringLiteral("auxStorage");

// Slice Z.16-attach — per-layer external-table joins (array).
const QString kJoins = QStringLiteral("joins");

// Slice Z.12-attach — per-layer embedded chart diagram.
const QString kDiagramSpec = QStringLiteral("diagram");

// Slice BB Phase 8.6.16 — on-canvas legend overlay chrome (font / frame /
// background / anchor / opacity). Per-session; missing key ⇒ defaults.
const QString kLegendOverlay = QStringLiteral("legendOverlay");

// The map's animation date/time box: its style and whether it is shown. Missing key ⇒ hidden
// with the default style.
const QString kTimeOverlay = QStringLiteral("timeOverlay");

// Text annotation layer — array of styled text items placed on the map.
// Schema additive; missing key ⇒ no annotations were saved.
const QString kAnnotations = QStringLiteral("annotations");

// Factory: construct a concrete IFeatureRenderer from a JSON object whose
// "id" field discriminates the renderer kind. Mirrors the local factory
// in multikindrenderer.cpp; kept duplicate here so projectserializer
// doesn't need a header-promoted version. Returns nullptr on missing or
// unknown id so callers can keep the layer's compiled default.
/**
 * @brief Construct and hydrate a renderer selected by its persisted id discriminator.
 * @param[in] j Renderer JSON for single, graduated, categorized, rule or multikind.
 * @return Unique renderer ownership, or null for a missing/unknown id. The concrete fromJson() routine controls field defaults.
 */
std::unique_ptr<OpenSWMM::Render::IFeatureRenderer> makeRendererFromJson(const QJsonObject &j)
{
    using namespace OpenSWMM::Render;
    const QString id = j.value(QStringLiteral("id")).toString();
    std::unique_ptr<IFeatureRenderer> r;
    if (id == QLatin1String("single"))
        r = std::make_unique<SingleSymbolRenderer>();
    else if (id == QLatin1String("graduated"))
        r = std::make_unique<GraduatedRenderer>();
    else if (id == QLatin1String("categorized"))
        r = std::make_unique<CategorizedRenderer>();
    else if (id == QLatin1String("rule"))
        r = std::make_unique<RuleBasedRenderer>();
    else if (id == QLatin1String("multikind"))
        r = std::make_unique<MultiKindRenderer>();
    if (r)
        r->fromJson(j);
    return r;
}

// Basemap keys (schema v3+)
const QString kBasemaps = QStringLiteral("basemaps");
const QString kBmType = QStringLiteral("type");
const QString kBmName = QStringLiteral("name");
const QString kBmUrl = QStringLiteral("url");
const QString kBmHeaders = QStringLiteral("headers");
const QString kBmTilePixRatio = QStringLiteral("tilePixelRatio");
const QString kBmAxisOrder = QStringLiteral("axisOrder");
// WMS/WMTS
const QString kBmLayer = QStringLiteral("layerName");
const QString kBmStyle = QStringLiteral("style");
const QString kBmFormat = QStringLiteral("imageFormat");
const QString kBmCrs = QStringLiteral("crs");
const QString kBmTms = QStringLiteral("tileMatrixSet");
const QString kBmSceneSurface = QStringLiteral("sceneSurface"); // I2: the layer's 3D surface
const QString kBmDpiMode = QStringLiteral("dpiMode");
// Local raster basemaps ("localraster")
const QString kBmPath = QStringLiteral("path"); // relative to the .oswp

// GIS data-layer keys (schema v4+) — loaded raster (GDAL) and vector (OGR)
// layers persisted by source path so they reopen on project load.
const QString kGisLayers = QStringLiteral("gisLayers");
const QString kGisType = QStringLiteral("type"); // "raster" | "vector"
const QString kGisPath = QStringLiteral("path"); // relative to the .oswp
const QString kGisName = QStringLiteral("name");
const QString kGisVisible = QStringLiteral("visible");
const QString kGisOpacity = QStringLiteral("opacity");
// Raster symbology (renderBand / hillshade / rasterRenderer) — the same
// block StyleFileIO::rasterStyleToJson emits, nested under one key on both
// the GIS-layer record and the "localraster" basemap record. Additive; a
// record without it restores the open-time default renderer.
const QString kRasterStyle = QStringLiteral("rasterStyle");
const QString kGisLayerName = QStringLiteral("layerName"); // vector sublayer (OGR layer)

/**
 * @brief Preserve integer order in a JSON array.
 * @param[in] v Ordered integer values.
 * @return Value array with one numeric entry per input.
 */
QJsonArray toJsonInts(const QVector<int> &v)
{
    QJsonArray a;
    for (int x : v)
        a.append(x);
    return a;
}

/**
 * @brief Convert JSON entries to integer ordering metadata.
 * @param[in] a Ordered JSON array; entries unsupported by QJsonValue::toInt() become zero.
 * @return Integer vector of the same length; category/permutation validation is the caller's responsibility.
 */
QVector<int> fromJsonInts(const QJsonArray &a)
{
    QVector<int> v;
    v.reserve(a.size());
    for (const QJsonValue &x : a)
        v.append(x.toInt());
    return v;
}

/**
 * @brief The 3D camera as the canvas block stores it (plan R6).
 * @param[in] s Target, range, heading, tilt, mode and plan lock, as SceneCameraModel::state().
 * @return Object with targetX, targetY, targetHeight, range, heading, tilt, mode
 *         ("perspective", "ortho" or "plan") and planLocked.
 */
QJsonObject cameraToJson(const openswmmvis::scene::SceneCameraModel::State &s)
{
    using Mode = openswmmvis::scene::SceneCameraModel::Mode;
    QJsonObject o;
    o["targetX"] = s.targetX;
    o["targetY"] = s.targetY;
    o["targetHeight"] = s.targetHeight;
    o["range"] = s.range;
    o["heading"] = s.heading;
    o["tilt"] = s.tilt;
    o["mode"] = s.mode == Mode::Perspective ? QStringLiteral("perspective")
                : s.mode == Mode::Ortho     ? QStringLiteral("ortho")
                                            : QStringLiteral("plan");
    o["planLocked"] = s.planLocked;
    return o;
}

/**
 * @brief Reads cameraToJson()'s object.
 * @param[in] o The stored object.
 * @return The state, or nothing when a number is missing or not finite, or the range is not
 *         positive.
 */
std::optional<openswmmvis::scene::SceneCameraModel::State> cameraFromJson(const QJsonObject &o)
{
    using Mode = openswmmvis::scene::SceneCameraModel::Mode;
    openswmmvis::scene::SceneCameraModel::State s;
    for (const char *key : {"targetX", "targetY", "targetHeight", "range", "heading", "tilt"})
        if (!o.value(QLatin1String(key)).isDouble() ||
            !std::isfinite(o.value(QLatin1String(key)).toDouble()))
            return std::nullopt;
    s.targetX = o.value("targetX").toDouble();
    s.targetY = o.value("targetY").toDouble();
    s.targetHeight = o.value("targetHeight").toDouble();
    s.range = o.value("range").toDouble();
    s.heading = o.value("heading").toDouble();
    s.tilt = o.value("tilt").toDouble();
    if (!(s.range > 0.0))
        return std::nullopt;
    const QString mode = o.value("mode").toString();
    s.mode = mode == QLatin1String("perspective") ? Mode::Perspective
             : mode == QLatin1String("ortho")     ? Mode::Ortho
                                                  : Mode::Plan;
    s.planLocked = o.value("planLocked").toBool();
    return s;
}

} // anonymous

// ---------------------------------------------------------------------------

// (toRelativePath / resolveStoredPath / sidecarPathFor now inline in
// the header so unit tests can exercise them without linking the full
// GUI graph. Slice AA-3.2 + Slice RB.5.)

// ---------------------------------------------------------------------------
// Session helpers — one entry per SWMM model instance.  Holds the
// per-instance state that travels with that .inp:  inpPath (relative),
// engineVersion, layer CRS, category/object order, hidden objects.
// ---------------------------------------------------------------------------

QJsonObject ProjectSerializer::serializeSession(SWMMVisProjectWindow *pw, const QString &oswpFile)
{
    QJsonObject obj;
    if (!pw)
        return obj;

    const QPointer<SWMMVisProjectWindow> owner(pw);
    emit pw->extensionStateSaving();
    if (!owner || owner->isClosing())
        return {};
    obj["extensions"] = pw->property("extensionData").toJsonObject();
    obj["views"] = pw->property("extensionViews").toJsonArray();
    // The observation provenance log, plus one binding per observation-copy
    // series, rebuilt from the series at each save so renames and detaches follow.
    {
        QJsonArray assignments;
        for (const auto &entry : pw->property("timeSeriesAssignments").toJsonArray())
            if (!entry.toObject().value("binding").toBool())
                assignments.append(entry);
        if (auto *layer = pw->modelLayer()) // never creates the registry
            for (const auto &value : layer->timeseriesObservationBindings()) {
                auto binding = value.toObject();
                binding["sourcePath"] =
                    toRelativePath(binding.value("sourcePath").toString(), oswpFile);
                assignments.append(binding);
            }
        obj["timeSeriesAssignments"] = assignments;
    }
    obj["instanceId"] = pw->property("extensionInstanceId").toUuid().toString();

    QJsonArray calibration;
    for (const auto &value : pw->calibrationEntries()) {
        auto entry = value.toObject();
        entry["path"] = toRelativePath(entry.value("path").toString(), oswpFile);
        calibration.append(entry);
    }
    obj["calibrationData"] = calibration;

    auto *layer = pw->modelLayer();
    if (!layer)
        return obj;

    QJsonObject outputConfiguration;
    QSettings ioSettings;
    const auto sourcePath = pw->property("ioSaveSourcePath").toString();
    const QString ioBase = QStringLiteral("SWMMVis/Project/%1/")
        .arg(sourcePath.isEmpty() ? layer->modelFilePath() : sourcePath);
    for (const auto *key : {"IO_INPUT_WRITER", "IO_OUTPUT_WRITER", "IO_REPORT_WRITER",
                            "IO_SINGLE_CONTAINER", "IO_OUTPUT_PATH", "IO_REPORT_PATH"}) {
        QString value = openswmmvis::readEngineString([&](char *b, int n) {
            return swmm_options_get_ext(layer->engine(), key, b, n);
        });
        const bool path = QByteArray(key).endsWith("_PATH");
        if (path && value.isEmpty())
            value = ioSettings.value(ioBase + (QByteArray(key) == "IO_OUTPUT_PATH" ? "OutputFilePath" : "ReportFilePath")).toString();
        if (path && !value.isEmpty()) {
            const QString anchor = sourcePath.isEmpty() ? layer->modelFilePath() : sourcePath;
            if (QDir::isRelativePath(value)) value = QFileInfo(anchor).absoluteDir().filePath(value);
            value = toRelativePath(value, oswpFile);
        }
        outputConfiguration[key] = value;
    }
    obj["outputConfiguration"] = outputConfiguration;

    if (auto *store = ProfileSectionStore::forOwner(pw, false)) {
        QJsonArray sections;
        // writeRootJson validates before writing any session.
        store->serialize(QFileInfo(oswpFile).absolutePath(), sections);
        if (!sections.isEmpty())
            obj[QStringLiteral("profileSections")] = sections;
    }

    if (auto *store = GroundwaterRecipeStore::forOwner(pw, false)) {
        QJsonArray history;
        store->serialize(QFileInfo(oswpFile).absolutePath(), history);
        if (!history.isEmpty())
            obj[QStringLiteral("groundwaterAssignmentHistory")] = history;
    }

    QJsonArray traceRuns = pw->statsRegistry()->saveRuns(QFileInfo(oswpFile).absolutePath());
    QHash<QString, QString> tracePaths;
    for (int i = 0; i < traceRuns.size(); ++i) {
        auto run = traceRuns[i].toObject();
        const auto original = pw->statsRegistry()->run(run.value("id").toString());
        QString package = original.packagePath;
        if (package.contains("/analysis/" + original.id + "/")) {
            package =
                QDir(QFileInfo(oswpFile).absolutePath())
                    .filePath("analysis/" + original.id + "/" + QFileInfo(package).fileName());
            run["package"] = toRelativePath(package, oswpFile);
            if (!original.retainedPath.isEmpty())
                run["retained"] =
                    toRelativePath(QDir(QFileInfo(package).absolutePath())
                                       .filePath(QFileInfo(original.retainedPath).fileName()),
                                   oswpFile);
            traceRuns[i] = run;
        }
        tracePaths.insert(original.id, package);
    }
    if (!traceRuns.isEmpty())
        obj["analysisRuns"] = traceRuns;
    if (auto *dialog = pw->findChild<openswmmvis::trace::TraceAnalysisDialog *>())
        obj["tracePanel"] = dialog->state();
    else
        obj["tracePanel"] = pw->property("tracePanelState").toJsonObject();
    obj["traceKeepPreviousRaw"] = !pw->property("traceKeepPreviousRaw").isValid() ||
                                  pw->property("traceKeepPreviousRaw").toBool();
    // The saved profiles open in the profile docks, reopened with the project unless turned off.
    // Neither key is written while unused, so other projects save as before.
    const QStringList openProfiles = pw->property("openProfiles").toStringList();
    if (!openProfiles.isEmpty())
        obj["openProfiles"] = QJsonArray::fromStringList(openProfiles);
    if (pw->property("reopenProfiles").isValid() && !pw->property("reopenProfiles").toBool())
        obj["reopenProfiles"] = false;
    if (pw->property("hdf5RunResults").toBool())
        obj["hdf5RunResults"] = true;
    const QStringList moreRunResults = pw->property("moreRunResults").toStringList();
    if (!moreRunResults.isEmpty())
        obj["moreRunResults"] = QJsonArray::fromStringList(moreRunResults);
    QJsonArray traces;
    if (pw->canvas())
        for (auto *mapLayer : pw->canvas()->layers()) {
            if (mapLayer->isTemporary())
                continue;
            auto *output = qobject_cast<SWMMResultsLayer *>(mapLayer);
            if (!output)
                continue;
            for (auto *sub : output->sublayers()) {
                auto *part = dynamic_cast<openswmmvis::trace::TraceSublayer *>(sub);
                if (!part || !part->layer()->result()->saved)
                    continue;
                auto *trace = part->layer();
                const auto result = trace->result();
                traces.append(QJsonObject{
                    {"id", result->id},
                    {"runId", result->dataset->runId},
                    {"package", toRelativePath(tracePaths.value(result->dataset->runId,
                                                                result->dataset->packagePath),
                                               oswpFile)},
                    {"name", part->displayName()},
                    {"visible", part->isVisible()},
                    {"opacity", part->opacity()},
                    {"travel", part->travel()},
                    {"outputVisible", output->isVisible()},
                    {"outputOpacity", output->opacity()},
                    {"style", trace->savedStyle()}});
            }
        }
    if (!traces.isEmpty())
        obj["traceLayers"] = traces;

    obj[kInpPath] = toRelativePath(layer->modelFilePath(), oswpFile);
    obj[kEngineVersion] = pw->engineVersion();
    if (!pw->meshGenerationOptions().isEmpty())
        obj[QStringLiteral("meshGenerationOptions")] = pw->meshGenerationOptions();

    const QString notesHtml = pw->notesHtml();
    if (!notesHtml.isEmpty())
        obj[kNotesHtml] = notesHtml;

    // Preserve configured burn options even when the feature is switched off.
    obj[kChannelBurn] = ProjectSerializer::channelBurnToJson(pw->channelBurnSettings());
    if (!pw->corridorSources().isEmpty()) {
        QJsonObject recipe;
        // writeRootJson validates all recipes before serializing any session.
        MeshCorridorRecipe::encode(pw->corridorSources(), oswpFile, &recipe, nullptr);
        obj[kMeshCorridors] = recipe;
    }

    QJsonObject layerObj;

    // Only a CRS the user assigned is project state. A default derived on
    // open (preferences / [MAP] UNITS) written here came back as an
    // assignment on reopen, so a model nobody gave a CRS stopped counting as
    // provisional after one save.
    if (auto *srs = layer->crsAssigned() ? layer->srs() : nullptr) {
        const QString auth = srs->authName();
        const int code = srs->code();
        if (!auth.isEmpty() && code > 0) {
            layerObj[kCrsAuthority] = auth;
            layerObj[kCrsCode] = code;
        }
    }

    // Category order (Slice T.2). Only emitted when non-default so
    // first-time saves from a default-ordered project stay tidy.
    const auto order = layer->categoryOrder();
    bool catOrderIsDefault = true;
    for (int i = 0; i < order.size(); ++i) {
        if (int(order[i]) != i) {
            catOrderIsDefault = false;
            break;
        }
    }
    if (!catOrderIsDefault) {
        QJsonArray a;
        for (auto c : order)
            a.append(int(c));
        layerObj[kCategoryOrder] = a;
    }

    // Per-category object order overrides (Slice T.3).
    QJsonObject objOrderObj;
    for (int i = 0; i < int(SWMMModelLayer::NumCategories); ++i) {
        const auto cat = static_cast<SWMMModelLayer::Category>(i);
        const QVector<int> ov = layer->objectOrder(cat);
        if (!ov.isEmpty())
            objOrderObj[QString::number(i)] = toJsonInts(ov);
    }
    if (!objOrderObj.isEmpty())
        layerObj[kObjectOrder] = objOrderObj;

    // Hidden object set (Object Browser leaf checkboxes).
    const QSet<QString> hidden = layer->hiddenObjects();
    if (!hidden.isEmpty()) {
        QJsonArray a;
        for (const QString &n : hidden)
            a.append(n);
        layerObj[kHiddenObjects] = a;
    }

    // Per-layer IFeatureRenderer JSON — Slice BI-MK.3.
    // Carries whatever renderer the layer currently holds (typically
    // SingleSymbolRenderer or MultiKindRenderer once BI-MK.1.41 lands).
    // Schema is additive; older readers ignore the "renderer" key.
    if (const auto *r = layer->renderer())
        layerObj[kRenderer] = r->toJson();

    // Slice X.14 — per-kind renderers for the model layer.  layer->renderer()
    // only sees the layer-level slot; the 11 per-Category renderers live
    // in m_kindRenderers and otherwise wouldn't round-trip.  Only emit a
    // kind entry when it differs from the default SingleSymbolRenderer (any
    // graduated / categorized / rule-based / customized single is worth
    // saving).  Older readers ignore this key.
    {
        QJsonObject kindObj;
        for (int i = 0; i < int(SWMMModelLayer::NumCategories); ++i) {
            const auto cat = static_cast<SWMMModelLayer::Category>(i);
            const auto *kr = layer->kindRenderer(cat);
            if (!kr)
                continue;
            // Skip vanilla SingleSymbolRenderer slots that carry no edits —
            // keeps the JSON compact and means the .oswp diff stays minimal
            // for users who never touch the symbology.
            if (kr->rendererId() == QStringLiteral("single")) {
                const QJsonObject j = kr->toJson();
                const QJsonObject sym = j.value(QStringLiteral("symbol")).toObject();
                if (sym.isEmpty())
                    continue;
            }
            kindObj[SWMMModelLayer::kindKey(cat)] = kr->toJson();
        }
        if (!kindObj.isEmpty())
            layerObj[kKindRenderers] = kindObj;
    }

    // Slice B.7 — Rule-level metadata for the model layer's RuleList.
    // Keyed by Rule name (= kindKey). Only emit fields that differ from
    // their compile-time defaults so .oswp diffs stay minimal for users
    // who never touch Rule metadata.
    if (auto *rl = layer->ruleList()) {
        QJsonObject ruleObj;
        for (int i = 0; i < rl->count(); ++i) {
            const OpenSWMM::Render::Rule *r = rl->at(i);
            if (!r)
                continue;
            QJsonObject meta;
            if (!r->isVisible())
                meta[QStringLiteral("isVisible")] = false;
            if (!r->filterExpression().isEmpty())
                meta[QStringLiteral("filterExpression")] = r->filterExpression();
            if (r->minScale() != 0.0)
                meta[QStringLiteral("minScale")] = r->minScale();
            if (r->maxScale() != 0.0)
                meta[QStringLiteral("maxScale")] = r->maxScale();
            if (r->blendMode() != QStringLiteral("Normal"))
                meta[QStringLiteral("blendMode")] = r->blendMode();
            if (r->rebinPerFrame())
                meta[QStringLiteral("rebinPerFrame")] = true;
            if (r->symbolLevelsEnabled())
                meta[QStringLiteral("symbolLevelsEnabled")] = true;
            if (!meta.isEmpty())
                ruleObj[r->name()] = meta;
        }
        if (!ruleObj.isEmpty())
            layerObj[kRuleMetadata] = ruleObj;
    }

    // Slice X.18 — model-layer label config.  Default-constructed
    // (enabled=false, default font, no halo) elides to keep JSON
    // compact for users who never touched the Labels tab.
    {
        const auto &lc = layer->labelConfig();
        const OpenSWMM::Render::LabelConfig defaultLc;
        if (lc != defaultLc)
            layerObj[kLabelConfig] = lc.toJson();
    }

    // Slice Z.13-attach — per-layer TemporalSpec. Elide when default.
    {
        const auto &ts = layer->temporalSpec();
        const OpenSWMM::Render::TemporalSpec defaultTs;
        if (ts != defaultTs)
            layerObj[kTemporalSpec] = ts.toJson();
    }

    // Slice Z.14-attach — per-layer MaskSpec. Same elide-on-default rule.
    {
        const auto &ms = layer->maskSpec();
        const OpenSWMM::Render::MaskSpec defaultMs;
        if (ms != defaultMs)
            layerObj[kMaskSpec] = ms.toJson();
    }

    // Slice Z.15-attach — per-layer AuxiliaryStorageSpec.
    {
        const auto &as = layer->auxStorageSpec();
        const OpenSWMM::Render::AuxiliaryStorageSpec defaultAs;
        if (as != defaultAs)
            layerObj[kAuxStorageSpec] = as.toJson();
    }

    // Slice Z.16-attach — per-layer joins list. Empty list elides.
    {
        const auto &js = layer->joins();
        if (!js.isEmpty()) {
            QJsonArray arr;
            for (const auto &j : js)
                arr.append(j.toJson());
            layerObj[kJoins] = arr;
        }
    }

    // Slice Z.12-attach — per-layer DiagramSpec. Elide when default.
    {
        const auto &ds = layer->diagramSpec();
        const OpenSWMM::Render::DiagramSpec defaultDs;
        if (ds != defaultDs)
            layerObj[kDiagramSpec] = ds.toJson();
    }

    obj[kLayer] = layerObj;

    // Result layers — paths stored relative to the .oswp so the project
    // is relocatable.
    if (auto *canvas = pw->canvas()) {
        QJsonArray resultArr;
        // Slice S6.1 — companion map (path → sublayer state) populated in
        // the same loop. Schema additive; only emitted when at least one
        // result layer is a sublayer host with state to save.
        QJsonObject sublayerMap;
        // Slice X.14 — companion map (path → kindKey → renderer JSON).
        QJsonObject kindRendererMap;
        // Companion map (path → relative .rpt path) for the Report Viewer.
        QJsonObject reportMap;
        for (OpenSWMMVisLayer *l : canvas->layers()) {
            if (l->isTemporary())
                continue;
            if (auto *rl = qobject_cast<SWMMResultsLayer *>(l)) {
                if (!rl->property("traceStoredRunId").toString().isEmpty())
                    continue;
                const QString rel = toRelativePath(rl->resultsFilePath(), oswpFile);
                if (!rel.isEmpty()) {
                    resultArr.append(rel);
                    QJsonObject displays = obj.value("resultLayerDisplay").toObject();
                    displays[rel] = QJsonObject{{"name", rl->name()}, {"visible", rl->isVisible()},
                                               {"opacity", rl->opacity()}};
                    obj["resultLayerDisplay"] = displays;
                    if (!rl->reportFilePath().isEmpty())
                        reportMap.insert(rel, toRelativePath(rl->reportFilePath(), oswpFile));
                    // S2.4 adopted ISublayerHost on SWMMResultsLayer. The
                    // dynamic_cast tolerates layers that haven't adopted
                    // yet (or future variants); they simply skip the
                    // sublayer map entry.
                    if (auto *host = dynamic_cast<OpenSWMM::Render::ISublayerHost *>(rl))
                        sublayerMap.insert(
                            rel, OpenSWMM::Render::ISublayerHost::saveSublayersToJson(*host));

                    // Per-kind renderers — every non-default slot survives
                    // a save/reload.  Default detection mirrors the model
                    // layer's elision rule: drop vanilla SingleSymbolRenderer
                    // slots with empty symbol payload so the .oswp stays
                    // minimal for users who never touched the styling.
                    // Gap A2.1 — openResults() now installs Graduated
                    // defaults eagerly on every result-bearing kind;
                    // kindRendererIsDefault() elides those untouched slots.
                    QJsonObject kindObj;
                    for (int i = 0; i < int(SWMMModelLayer::NumCategories); ++i) {
                        const auto cat = static_cast<SWMMModelLayer::Category>(i);
                        const auto *kr = rl->kindRenderer(cat);
                        if (!kr)
                            continue;
                        if (rl->kindRendererIsDefault(cat))
                            continue;
                        const QJsonObject j = kr->toJson();
                        if (kr->rendererId() == QStringLiteral("single")) {
                            const QJsonObject sym = j.value(QStringLiteral("symbol")).toObject();
                            if (sym.isEmpty())
                                continue;
                        }
                        kindObj[SWMMModelLayer::kindKey(cat)] = j;
                    }
                    if (!kindObj.isEmpty())
                        kindRendererMap.insert(rel, kindObj);
                }
            }
        }
        if (!resultArr.isEmpty())
            obj[kResultLayers] = resultArr;
        if (!sublayerMap.isEmpty())
            obj[kResultLayerSublayers] = sublayerMap;
        if (!kindRendererMap.isEmpty())
            obj[kResultLayerKindRenderers] = kindRendererMap;
        if (!reportMap.isEmpty())
            obj[kResultLayerReports] = reportMap;
    }

    // Terrain editing state — active raster path + invert offsets.
    {
        QJsonObject terrainObj;
        const QString layerPath = pw->activeTerrainLayerPath();
        if (!layerPath.isEmpty())
            terrainObj[kTerrainLayer] = toRelativePath(layerPath, oswpFile);
        const double nodeOff = pw->terrainNodeOffset();
        const double linkOff = pw->terrainLinkOffset();
        if (nodeOff != 0.0)
            terrainObj[kTerrainNodeOffset] = nodeOff;
        if (linkOff != 0.0)
            terrainObj[kTerrainLinkOffset] = linkOff;
        const QString vertUnit = pw->terrainVerticalUnit();
        if (!vertUnit.isEmpty())
            terrainObj[kTerrainVertUnit] = vertUnit;
        if (!terrainObj.isEmpty())
            obj[kTerrain] = terrainObj;
    }

    // 2D mesh-layer display state — Slice AZ.3.7.
    // Walk canvas layers; each SWMM2DMeshLayer becomes one entry keyed by
    // its sourcePath (relative to the .oswp). On restore we match the
    // sourcePath against whatever mesh layers openSingleINP already
    // auto-loaded from the .inp's [2D_MESH_FILE] reference.
    if (auto *canvas = pw->canvas()) {
        QJsonArray meshArr;
        for (OpenSWMMVisLayer *l : canvas->layers()) {
            if (l->isTemporary())
                continue;
            auto *ml = qobject_cast<SWMM2DMeshLayer *>(l);
            if (!ml)
                continue;
            QJsonObject m;
            const QString rel = toRelativePath(ml->sourcePath(), oswpFile);
            if (!rel.isEmpty())
                m[kMeshSourcePath] = rel;
            m[kMeshVisible] = ml->isVisible();
            m[kMeshActive] = ml->isActiveMesh();
            m[kMeshShowNodes] = ml->showMeshNodes();
            m[kMeshShowEdges] = ml->showEdges();

            QJsonObject hs;
            hs[kMeshHsAzimuth] = ml->hillshadeAzimuth();
            hs[kMeshHsAltitude] = ml->hillshadeAltitude();
            hs[kMeshHsZExag] = ml->hillshadeZExag();
            hs[kMeshHsMinLit] = ml->hillshadeMinLit();
            m[kMeshHillshade] = hs;

            QJsonObject c;
            c[kMeshContShow] = ml->showContours();
            c[kMeshContIntervals] = ml->contourIntervalCount();
            // QColor::name(HexArgb) preserves alpha; setNamedColor parses it.
            c[kMeshContColor] = ml->contourColor().name(QColor::HexArgb);
            c[kMeshContWidth] = ml->contourLineWidth();
            c[kMeshContFilled] = ml->filledContours();
            c[kMeshContFilledAlpha] = ml->filledContoursOpacity();
            m[kMeshContours] = c;

            m[kMeshSublayers] = OpenSWMM::Render::ISublayerHost::saveSublayersToJson(*ml);

            meshArr.append(m);
        }
        if (!meshArr.isEmpty())
            obj[kMeshLayers] = meshArr;
    }

    // 2D results layers — persist the backing .h5 (relative), the layer's
    // display settings, and the full sublayer styling so a previous run's
    // 2D results reopen on project load looking exactly as they were left.
    if (auto *canvas = pw->canvas()) {
        QJsonArray r2dArr;
        for (OpenSWMMVisLayer *l : canvas->layers()) {
            if (l->isTemporary())
                continue;
            auto *rl = qobject_cast<SWMM2DResultsLayer *>(l);
            if (!rl)
                continue;
            // Both creation paths (post-run swap and model-open auto-load)
            // tag the layer with its backing .h5; a layer without the tag
            // has nothing on disk to reopen.
            const QString h5Abs = rl->property("snoopy_h5_path").toString();
            if (h5Abs.isEmpty() || !QFileInfo::exists(h5Abs))
                continue;
            const QString rel = toRelativePath(h5Abs, oswpFile);
            if (rel.isEmpty())
                continue;

            QJsonObject r;
            r[kResults2DPath] = rel;
            r[kResults2DName] = rl->name();
            r[kResults2DVisible] = rl->isVisible();
            r[kResults2DOpacity] = rl->opacity();
            r[kResults2DDryDepth] = rl->dryDepth();
            r[QStringLiteral("waterDisplayPolicy")] = rl->waterDisplayPolicyToJson();
            r[kResults2DMaxDepth] = rl->maxDepth();
            r[kResults2DMaxVel] = rl->maxVelocity();
            if (auto *host = dynamic_cast<OpenSWMM::Render::ISublayerHost *>(rl))
                r[kResults2DSublayers] =
                    OpenSWMM::Render::ISublayerHost::saveSublayersToJson(*host);
            r2dArr.append(r);
        }
        if (!r2dArr.isEmpty())
            obj[kResults2D] = r2dArr;

        QJsonArray particleTraces;
        for (OpenSWMMVisLayer *l : canvas->layers()) {
            auto *trace = qobject_cast<openswmmvis::particles::ParticleTraceLayer *>(l);
            if (!trace || trace->isTemporary() || !QFileInfo::exists(trace->tracePath()))
                continue;
            particleTraces.append(
                QJsonObject{{"path", toRelativePath(trace->tracePath(), oswpFile)},
                            {"id", trace->layerId()},
                            {"name", trace->name()},
                            {"visible", trace->isVisible()},
                            {"opacity", trace->opacity()},
                            {"style", trace->savedStyle()}});
        }
        if (!particleTraces.isEmpty())
            obj[kParticleTraceLayers] = particleTraces;
    }

    // Slice BB Phase 8.6.16 — on-canvas legend overlay chrome. Persisted
    // per-session so each project window restores its own legend look.
    // Read off the canvas's currently-installed overlay (lazily created
    // when the user toggles actionShowLegend); when no overlay exists
    // yet the session's defaults flow back into one when actionShowLegend
    // first fires.
    if (auto *canvas = pw->canvas()) {
        if (auto *overlay = canvas->findChild<openswmmvis::ui::LegendOverlay *>(
                QString(), Qt::FindDirectChildrenOnly)) {
            if (auto *style = overlay->style())
                obj[kLegendOverlay] = style->toJson();
        }
        // Saved only when it differs from a hidden default box.
        if (auto *box = canvas->findChild<openswmmvis::ui::TimeOverlay *>(
                QString(), Qt::FindDirectChildrenOnly)) {
            const QJsonObject j = box->style()->toJson();
            if (j != OpenSWMM::Render::TimeOverlayStyle().toJson())
                obj[kTimeOverlay] = j;
        }
    }

    if (auto *canvas = pw->canvas()) {
        QJsonArray textLayers;
        for (auto *layer : canvas->layers())
            if (!layer->isTemporary())
                if (auto *text = qobject_cast<OpenSWMMVisAnnotationLayer *>(layer))
                    textLayers.append(text->layerJson());
        obj["textLayers"] = textLayers; // Includes empty layers and their settings.
    }
    if (pw->modelLayer())
        obj["modelLayerId"] = pw->modelLayer()->layerId();

    return obj;
}

void ProjectSerializer::applyMeshLayerState(const QJsonObject &m, SWMM2DMeshLayer *ml)
{
    if (m.contains(kMeshVisible))
        ml->setVisible(m.value(kMeshVisible).toBool());
    if (m.contains(kMeshActive))
        ml->setActiveMesh(m.value(kMeshActive).toBool());
    if (m.contains(kMeshShowNodes))
        ml->setShowMeshNodes(m.value(kMeshShowNodes).toBool());
    if (m.contains(kMeshShowEdges))
        ml->setShowEdges(m.value(kMeshShowEdges).toBool());

    const QJsonObject hs = m.value(kMeshHillshade).toObject();
    if (hs.contains(kMeshHsAzimuth))
        ml->setHillshadeAzimuth(hs.value(kMeshHsAzimuth).toDouble());
    if (hs.contains(kMeshHsAltitude))
        ml->setHillshadeAltitude(hs.value(kMeshHsAltitude).toDouble());
    if (hs.contains(kMeshHsZExag))
        ml->setHillshadeZExag(hs.value(kMeshHsZExag).toDouble());
    if (hs.contains(kMeshHsMinLit))
        ml->setHillshadeMinLit(hs.value(kMeshHsMinLit).toDouble());

    const QJsonObject c = m.value(kMeshContours).toObject();
    if (c.contains(kMeshContShow))
        ml->setShowContours(c.value(kMeshContShow).toBool());
    if (c.contains(kMeshContIntervals))
        ml->setContourIntervalCount(c.value(kMeshContIntervals).toInt());
    if (c.contains(kMeshContColor)) {
        const QColor col = QColor::fromString(c.value(kMeshContColor).toString());
        if (col.isValid())
            ml->setContourColor(col);
    }
    if (c.contains(kMeshContWidth))
        ml->setContourLineWidth(c.value(kMeshContWidth).toDouble());
    if (c.contains(kMeshContFilled))
        ml->setFilledContours(c.value(kMeshContFilled).toBool());
    if (c.contains(kMeshContFilledAlpha))
        ml->setFilledContoursOpacity(c.value(kMeshContFilledAlpha).toDouble());

    // Applied last: the hand-rolled fields above and the sublayer
    // payload both carry visibility, and the sublayer state is the
    // richer of the two. Absent in pre-schema projects → sublayers
    // keep their compiled defaults.
    if (m.contains(kMeshSublayers))
        OpenSWMM::Render::ISublayerHost::loadSublayersFromJson(
            *ml, m.value(kMeshSublayers).toObject());
}

bool ProjectSerializer::applySession(const QJsonObject &sessionObj, SWMMVisProjectWindow *pw,
                                     const QString &oswpFile, QStringList *warningsOut)
{
    if (!pw)
        return false;

    pw->setExtensionProjectIdentity(QUuid(sessionObj.value("instanceId").toString()), oswpFile);
    pw->setProperty("extensionData", sessionObj.value("extensions").toObject());
    pw->setProperty("extensionViews", sessionObj.value("views").toArray());
    // Observation-copy bindings go back onto their series; the rest is the provenance log.
    {
        QJsonArray log, bindings;
        for (const auto &value : sessionObj.value("timeSeriesAssignments").toArray()) {
            auto entry = value.toObject();
            if (!entry.value("binding").toBool()) {
                log.append(value);
                continue;
            }
            entry["sourcePath"] = resolveStoredPath(entry.value("sourcePath").toString(), oswpFile);
            bindings.append(entry);
        }
        pw->setProperty("timeSeriesAssignments", log);
        if (pw->modelLayer()) // waits for the registry when it does not exist yet
            for (const QString &name :
                 pw->modelLayer()->restoreTimeseriesObservationBindings(bindings))
                if (warningsOut)
                    warningsOut->append(
                        QObject::tr("Time series '%1' is no longer in the model; its link to "
                                    "observations was dropped.")
                            .arg(name));
    }

    QJsonArray calibration;
    for (const auto &value : sessionObj.value("calibrationData").toArray()) {
        auto entry = value.toObject();
        entry["path"] = resolveStoredPath(entry.value("path").toString(), oswpFile);
        calibration.append(entry);
    }
    pw->setCalibrationEntries(calibration);

    pw->statsRegistry()->restoreRuns(sessionObj.value("analysisRuns").toArray(),
                                     QFileInfo(oswpFile).absolutePath());
    pw->setProperty("tracePanelState", sessionObj.value("tracePanel").toObject());
    pw->setProperty("traceKeepPreviousRaw", sessionObj.value("traceKeepPreviousRaw").toBool(true));
    pw->setProperty("openProfiles", sessionObj.value("openProfiles").toVariant().toStringList());
    pw->setProperty("reopenProfiles", sessionObj.value("reopenProfiles").toBool(true));
    pw->setProperty("hdf5RunResults", sessionObj.value("hdf5RunResults").toBool(false));
    pw->setProperty("moreRunResults",
                    sessionObj.value("moreRunResults").toVariant().toStringList());
    pw->setMeshGenerationOptions(
        sessionObj.value(QStringLiteral("meshGenerationOptions")).toObject());

    {
        QString error;
        if (!ProfileSectionStore::forOwner(pw)->restore(
                sessionObj.contains(QStringLiteral("profileSections"))
                    ? sessionObj.value(QStringLiteral("profileSections"))
                    : QJsonValue(QJsonArray{}),
                QFileInfo(oswpFile).absolutePath(), &error) &&
            warningsOut)
            warningsOut->append(error);
    }

    {
        QString error;
        if (!GroundwaterRecipeStore::forOwner(pw)->restore(
                sessionObj.contains(QStringLiteral("groundwaterAssignmentHistory"))
                    ? sessionObj.value(QStringLiteral("groundwaterAssignmentHistory"))
                    : QJsonValue(QJsonArray{}),
                QFileInfo(oswpFile).absolutePath(), &error) &&
            warningsOut)
            warningsOut->append(error);
    }

    if (sessionObj.contains(kEngineVersion))
        pw->setEngineVersion(sessionObj.value(kEngineVersion).toString("6.0.0"), false);

    if (sessionObj.contains(kNotesHtml))
        pw->setNotesHtml(sessionObj.value(kNotesHtml).toString());

    auto *layer = pw->modelLayer();
    if (!layer)
        return true;

    if (sessionObj.contains("outputConfiguration")) {
        const auto config = sessionObj.value("outputConfiguration").toObject();
        QSettings settings;
        const QString base = QStringLiteral("SWMMVis/Project/%1/").arg(layer->modelFilePath());
        for (auto it = config.begin(); it != config.end(); ++it) {
            QString value = it.value().toString();
            const auto key = it.key().toUtf8();
            if (key.endsWith("_PATH") && !value.isEmpty()) value = resolveStoredPath(value, oswpFile);
            // An empty path clears one the model holds. Set on a model with none, it would add
            // an empty option and so change the model (issue #24).
            const bool clearsPath =
                key.endsWith("_PATH") && value.isEmpty() &&
                !openswmmvis::readEngineString([&](char *b, int n) {
                     return swmm_options_get_ext(layer->engine(), key.constData(), b, n);
                 }).isEmpty();
            if (!value.isEmpty() || clearsPath)
                swmm_options_set_ext(layer->engine(), key.constData(), value.toUtf8().constData());
            if (key == "IO_OUTPUT_PATH") settings.setValue(base + "OutputFilePath", value);
            if (key == "IO_REPORT_PATH") settings.setValue(base + "ReportFilePath", value);
            if (key == "IO_OUTPUT_WRITER") settings.setValue(base + "OutputWriter", value == "BUILTIN" ? QString() : value);
            if (key == "IO_REPORT_WRITER") settings.setValue(base + "ReportWriter", value == "BUILTIN" ? QString() : value);
        }
    }

    const QJsonObject layerObj = sessionObj.value(kLayer).toObject();

    // Layer CRS. Applied before the canvas CRS so the on-the-fly
    // reprojection path in MapCanvas picks up the right transform.
    //
    // The .inp is authoritative: when its [OPTIONS] CRS is set, the model
    // layer already resolved its SRS from it on open, and the .oswp copy is
    // only the fallback for files that carry none. Applying the .oswp value
    // on top used to re-label a model whose .inp had since been re-assigned
    // (or reprojected) to a different CRS.
    const bool inpHasCrs = [&] {
        char buf[8] = {};
        return layer->engine() && swmm_get_crs(layer->engine(), buf, sizeof buf) == 0 &&
               buf[0] != '\0';
    }();
    if (!inpHasCrs && layerObj.contains(kCrsAuthority) && layerObj.contains(kCrsCode)) {
        const QString auth = layerObj.value(kCrsAuthority).toString();
        const int code = layerObj.value(kCrsCode).toInt();
        if (!auth.isEmpty() && code > 0) {
            if (auto *srs = SpatialReferenceSystem::fromAuthCode(auth, code, layer))
                layer->setSRS(srs, true);
        }
    }

    if (layerObj.contains(kCategoryOrder)) {
        QVector<SWMMModelLayer::Category> order;
        for (const QJsonValue &v : layerObj.value(kCategoryOrder).toArray()) {
            const int c = v.toInt(-1);
            if (c >= 0 && c < int(SWMMModelLayer::NumCategories))
                order.append(static_cast<SWMMModelLayer::Category>(c));
        }
        if (order.size() == int(SWMMModelLayer::NumCategories))
            layer->setCategoryOrder(order);
    }

    if (layerObj.contains(kObjectOrder)) {
        const QJsonObject obj = layerObj.value(kObjectOrder).toObject();
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            bool ok = false;
            const int c = it.key().toInt(&ok);
            if (!ok || c < 0 || c >= int(SWMMModelLayer::NumCategories))
                continue;
            const auto cat = static_cast<SWMMModelLayer::Category>(c);
            const QVector<int> v = fromJsonInts(it.value().toArray());
            if (!v.isEmpty())
                layer->setObjectOrder(cat, v);
        }
    }

    if (layerObj.contains(kHiddenObjects)) {
        QStringList names;
        for (const QJsonValue &v : layerObj.value(kHiddenObjects).toArray())
            names << v.toString();
        if (!names.isEmpty())
            layer->setObjectsVisible(names, /*visible=*/false);
    }

    // Per-layer IFeatureRenderer JSON — Slice BI-MK.3.
    // Factory the renderer type from the "id" discriminator and hand it
    // to layer->setRenderer(). Missing "renderer" key (legacy schema) →
    // keep the layer's compiled default. Unknown id → factory returns
    // null → setRenderer is silently no-op'd (its own contract).
    if (layerObj.contains(kRenderer)) {
        if (auto r = makeRendererFromJson(layerObj.value(kRenderer).toObject()))
            layer->setRenderer(std::move(r));
    }

    // Slice X.14 — per-kind renderers for the model layer.  Walk the
    // saved object keyed by kindKey and install each via setKindRenderer;
    // missing keys keep the compiled default for that slot.  Unknown
    // discriminator IDs are dropped (factory returns null).
    if (layerObj.contains(kKindRenderers)) {
        const QJsonObject kindObj = layerObj.value(kKindRenderers).toObject();
        for (int i = 0; i < int(SWMMModelLayer::NumCategories); ++i) {
            const auto cat = static_cast<SWMMModelLayer::Category>(i);
            const QString key = SWMMModelLayer::kindKey(cat);
            if (!kindObj.contains(key))
                continue;
            if (auto r = makeRendererFromJson(kindObj.value(key).toObject()))
                layer->setKindRenderer(cat, std::move(r));
        }
    }

    // Slice B.7 — Rule-level metadata. Looked up by Rule name (=
    // kindKey). Missing entries leave the Rule at its lazy-init
    // defaults. Setters fire ruleChanged but that's harmless on load.
    if (layerObj.contains(kRuleMetadata)) {
        const QJsonObject ruleObj = layerObj.value(kRuleMetadata).toObject();
        if (auto *rl = layer->ruleList()) {
            for (int i = 0; i < rl->count(); ++i) {
                OpenSWMM::Render::Rule *r = rl->at(i);
                if (!r)
                    continue;
                const QJsonObject meta = ruleObj.value(r->name()).toObject();
                if (meta.isEmpty())
                    continue;
                if (meta.contains(QStringLiteral("isVisible")))
                    r->setVisible(meta.value(QStringLiteral("isVisible")).toBool(true));
                if (meta.contains(QStringLiteral("filterExpression")))
                    r->setFilterExpression(
                        meta.value(QStringLiteral("filterExpression")).toString());
                if (meta.contains(QStringLiteral("minScale")))
                    r->setMinScale(meta.value(QStringLiteral("minScale")).toDouble(0.0));
                if (meta.contains(QStringLiteral("maxScale")))
                    r->setMaxScale(meta.value(QStringLiteral("maxScale")).toDouble(0.0));
                if (meta.contains(QStringLiteral("blendMode")))
                    r->setBlendMode(meta.value(QStringLiteral("blendMode")).toString());
                if (meta.contains(QStringLiteral("rebinPerFrame")))
                    r->setRebinPerFrame(meta.value(QStringLiteral("rebinPerFrame")).toBool(false));
                if (meta.contains(QStringLiteral("symbolLevelsEnabled")))
                    r->setSymbolLevelsEnabled(
                        meta.value(QStringLiteral("symbolLevelsEnabled")).toBool(false));
            }
        }
    }

    // Slice X.18 — restore label config if persisted.  Missing key falls
    // back to the layer's default-constructed config (legacy showLabels
    // path keeps working through SWMMModelLayer::setShowLabels).
    if (layerObj.contains(kLabelConfig)) {
        OpenSWMM::Render::LabelConfig lc;
        lc.fromJson(layerObj.value(kLabelConfig).toObject());
        layer->setLabelConfig(lc);
    }

    // Slice Z.13-attach — restore TemporalSpec if persisted. Missing key
    // leaves the layer's default-constructed spec (enabled=false), so
    // projects authored before this slice keep their existing animation
    // behavior driven by the legacy toolbar.
    if (layerObj.contains(kTemporalSpec)) {
        layer->setTemporalSpec(
            OpenSWMM::Render::TemporalSpec::fromJson(layerObj.value(kTemporalSpec).toObject()));
    }

    // Slice Z.14-attach — restore MaskSpec if persisted. Missing key
    // leaves the layer unmasked.
    if (layerObj.contains(kMaskSpec)) {
        layer->setMaskSpec(
            OpenSWMM::Render::MaskSpec::fromJson(layerObj.value(kMaskSpec).toObject()));
    }

    // Slice Z.15-attach — restore AuxiliaryStorageSpec if persisted.
    if (layerObj.contains(kAuxStorageSpec)) {
        layer->setAuxStorageSpec(OpenSWMM::Render::AuxiliaryStorageSpec::fromJson(
            layerObj.value(kAuxStorageSpec).toObject()));
    }

    // Slice Z.16-attach — restore joins list if persisted. We tolerate
    // malformed entries individually (skip rather than abort the layer
    // load) so a partially-corrupted project still opens.
    if (layerObj.contains(kJoins)) {
        const QJsonArray arr = layerObj.value(kJoins).toArray();
        QVector<OpenSWMM::Render::JoinSpec> js;
        js.reserve(arr.size());
        for (const auto &v : arr) {
            if (!v.isObject())
                continue;
            js.append(OpenSWMM::Render::JoinSpec::fromJson(v.toObject()));
        }
        if (!js.isEmpty())
            layer->setJoins(js);
    }

    // Slice Z.12-attach — restore DiagramSpec if persisted.
    if (layerObj.contains(kDiagramSpec)) {
        layer->setDiagramSpec(
            OpenSWMM::Render::DiagramSpec::fromJson(layerObj.value(kDiagramSpec).toObject()));
    }

    // Result layers — reopen each persisted output file.
    if (sessionObj.contains(kResultLayers) && pw->canvas() && pw->modelLayer()) {
        // Slice S6.1 — sublayer state map (path → host JSON). Looked up
        // by rel path right after each layer is constructed so the JSON
        // helpers can re-apply visibility / opacity / per-sublayer style.
        const QJsonObject sublayerMap = sessionObj.value(kResultLayerSublayers).toObject();
        const QJsonObject kindRendererMap = sessionObj.value(kResultLayerKindRenderers).toObject();
        const QJsonObject reportMap = sessionObj.value(kResultLayerReports).toObject();
        for (const QJsonValue &v : sessionObj.value(kResultLayers).toArray()) {
            const QString relPath = v.toString();
            if (relPath.isEmpty())
                continue;
            const QString absPath = resolveStoredPath(relPath, oswpFile);
            if (!QFile::exists(absPath)) {
                if (warningsOut)
                    *warningsOut
                        << QObject::tr("Results file not found — layer skipped: %1").arg(absPath);
                continue;
            }
            auto *rl = new SWMMResultsLayer(absPath, pw->modelLayer());
            const auto display = sessionObj.value("resultLayerDisplay").toObject().value(relPath).toObject();
            rl->setName(display.value("name").toString(QFileInfo(absPath).fileName()));
            rl->setVisible(display.value("visible").toBool(true));
            rl->setOpacity(display.value("opacity").toDouble(1.0));

            // Restore the run's .rpt association for the Report Viewer.
            const QString relRpt = reportMap.value(relPath).toString();
            if (!relRpt.isEmpty())
                rl->setReportFilePath(resolveStoredPath(relRpt, oswpFile));
            pw->canvas()->addLayer(rl, /*pushUndo=*/false);
            // Async: the blocking part of openResults() is swmm_output_open's
            // header/index parse, which scales with .out size (West Whiteland's
            // is 427 MB). Restoring a project ran that on the GUI thread inside
            // the sidecar-apply window, with the progress bar already hidden.
            // openResultsAsync() moves only that read to a worker; the renderer
            // install and period-0 fetch still land on the GUI thread in
            // finishOpen(), so the kind-renderer restore below is unaffected —
            // it operates on the layer, not on the results handle.
            rl->openResultsAsync();

            // Slice S6.1 — restore sublayer state, if persisted.
            // No-op for projects saved before S6.1 (the map is empty)
            // and for layers that don't have a matching entry.
            if (auto *host = dynamic_cast<OpenSWMM::Render::ISublayerHost *>(rl)) {
                const QJsonObject entry = sublayerMap.value(relPath).toObject();
                if (!entry.isEmpty())
                    OpenSWMM::Render::ISublayerHost::loadSublayersFromJson(*host, entry);
            }

            // Slice X.14 — restore per-kind renderers, if persisted.
            const QJsonObject kindObj = kindRendererMap.value(relPath).toObject();
            for (int i = 0; !kindObj.isEmpty() && i < int(SWMMModelLayer::NumCategories); ++i) {
                const auto cat = static_cast<SWMMModelLayer::Category>(i);
                const QString key = SWMMModelLayer::kindKey(cat);
                if (!kindObj.contains(key))
                    continue;
                if (auto r = makeRendererFromJson(kindObj.value(key).toObject()))
                    rl->setKindRenderer(cat, std::move(r));
            }
        }
    }

    for (auto value : sessionObj.value("traceLayers").toArray()) {
        const auto row = value.toObject();
        QString error;
        auto result = openswmmvis::trace::AnalysisStore::read(
            resolveStoredPath(row.value("package").toString(), oswpFile),
            row.value("id").toString(), &error);
        if (!result || result->dataset->runId != row.value("runId").toString()) {
            if (warningsOut)
                warningsOut->append(
                    QObject::tr("Cannot restore analysis %1: %2")
                        .arg(row.value("name").toString(),
                             error.isEmpty() ? QObject::tr("Run identity mismatch") : error));
            continue;
        }
        result->style = row.value("style").toObject();
        auto *controller = openswmmvis::trace::TraceController::forProject(pw);
        auto *trace = controller->attachResult(
            result,
            row.value("travel").toBool(
                result->style.value("linkColor").toObject().value("field").toString() == "time"));
        if (!trace)
            continue;
        trace->setVisible(row.value("visible").toBool(true));
        trace->setOpacity(row.value("opacity").toDouble(1));
        if (auto *output = qobject_cast<SWMMResultsLayer *>(trace->parent())) {
            output->setVisible(row.value("outputVisible").toBool(true));
            output->setOpacity(row.value("outputOpacity").toDouble(1));
        }
    }

    // Terrain editing state.
    if (sessionObj.contains(kTerrain)) {
        const QJsonObject t = sessionObj.value(kTerrain).toObject();
        const QString relLayer = t.value(kTerrainLayer).toString();
        const QString absLayer =
            relLayer.isEmpty() ? QString() : resolveStoredPath(relLayer, oswpFile);
        const double nodeOff = t.value(kTerrainNodeOffset).toDouble(0.0);
        const double linkOff = t.value(kTerrainLinkOffset).toDouble(0.0);
        const QString vertUnit = t.value(kTerrainVertUnit).toString();
        pw->restoreTerrainState(absLayer, nodeOff, linkOff, vertUnit);
    }

    // Channel burn-in settings (D-H). Absent for any project that never used
    // the burn, which then keeps the struct's defaults.
    if (sessionObj.contains(kChannelBurn))
        pw->setChannelBurnSettings(
            ProjectSerializer::channelBurnFromJson(sessionObj.value(kChannelBurn).toObject()));

    // 2D mesh-layer display state — Slice AZ.3.7.
    // Match each saved entry to a live layer by canonical sourcePath and
    // re-apply the display state. On project open the mesh is not there yet
    // (its auto-load is asynchronous and runs AFTER applySession), so stash
    // the other entries — with paths resolved absolute — on the project
    // window; SWMMVis applies them when that load adopts its layer.
    if (sessionObj.contains(kMeshLayers) && pw->canvas()) {
        // Build a lookup of live mesh layers keyed by canonical source path.
        // QFileInfo::canonicalFilePath is empty for non-existing paths, so
        // we fall back to absoluteFilePath for inline / generated meshes.
        QHash<QString, SWMM2DMeshLayer *> bySource;
        for (OpenSWMMVisLayer *l : pw->canvas()->layers()) {
            auto *ml = qobject_cast<SWMM2DMeshLayer *>(l);
            if (!ml)
                continue;
            QFileInfo fi(ml->sourcePath());
            const QString key =
                fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath();
            bySource.insert(key, ml);
        }

        QJsonArray stash;
        for (const QJsonValue &v : sessionObj.value(kMeshLayers).toArray()) {
            QJsonObject m = v.toObject();
            const QString rel = m.value(kMeshSourcePath).toString();
            if (rel.isEmpty())
                continue;
            const QString abs = resolveStoredPath(rel, oswpFile);
            QFileInfo fi(abs);
            const QString key =
                fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath();
            SWMM2DMeshLayer *ml = bySource.value(key, nullptr);
            if (!ml) {
                m[kMeshSourcePath] = abs;
                stash.append(m);
                continue;
            }
            applyMeshLayerState(m, ml);
        }
        pw->setPendingMeshLayersRestore(stash);
    }

    // 2D results layers — the .h5 open is asynchronous (it rides the same
    // watcher as the mesh auto-load, which runs AFTER applySession), so
    // creating/styling the layer here would race it. Stash the entries —
    // with paths resolved absolute — on the project window; SWMMVis's 2D
    // auto-load consumes them once the source is open.
    if (sessionObj.contains(kResults2D)) {
        QJsonArray stash;
        for (const QJsonValue &v : sessionObj.value(kResults2D).toArray()) {
            QJsonObject r = v.toObject();
            const QString rel = r.value(kResults2DPath).toString();
            if (rel.isEmpty())
                continue;
            r[kResults2DPath] = resolveStoredPath(rel, oswpFile);
            stash.append(r);
        }
        if (!stash.isEmpty())
            pw->setPending2DResultsRestore(stash);
    }

    for (const QJsonValue &value : sessionObj.value(kParticleTraceLayers).toArray()) {
        const QJsonObject row = value.toObject();
        const QString path = resolveStoredPath(row.value("path").toString(), oswpFile);
        auto *layer = new openswmmvis::particles::ParticleTraceLayer(path);
        if (!layer->isOpen()) {
            if (warningsOut)
                warningsOut->append(QObject::tr("Cannot restore particle trace %1: %2")
                                        .arg(row.value("name").toString(), layer->error()));
            delete layer;
            continue;
        }
        layer->restoreLayerId(row.value("id").toString());
        if (row.contains("name"))
            layer->setName(row.value("name").toString());
        layer->setVisible(row.value("visible").toBool(true));
        layer->setOpacity(row.value("opacity").toDouble(1));
        layer->restoreStyle(row.value("style").toObject());
        // Same CRS rule as the 2D auto-load: outputs inherit the model's.
        if (pw->modelLayer() && pw->modelLayer()->srs())
            layer->setSRS(new SpatialReferenceSystem(*pw->modelLayer()->srs(), layer), true);
        if (pw->canvas())
            pw->canvas()->addLayer(layer, false);
        else
            delete layer;
    }

    // Slice BB Phase 8.6.16 — restore on-canvas legend overlay chrome.
    // If no overlay exists yet (user hasn't toggled actionShowLegend in
    // this session), create one so the saved style takes effect the next
    // time the user shows the legend. The overlay stays hidden until the
    // toolbar toggle fires.
    if (sessionObj.contains(kLegendOverlay)) {
        if (auto *canvas = pw->canvas()) {
            auto *overlay = canvas->findChild<openswmmvis::ui::LegendOverlay *>(
                QString(), Qt::FindDirectChildrenOnly);
            if (!overlay)
                overlay = new openswmmvis::ui::LegendOverlay(canvas);
            if (auto *style = overlay->style()) {
                style->fromJson(sessionObj.value(kLegendOverlay).toObject());
                // Loading is not an undo step.
                if (auto *recorder = openswmmvis::map::LegendStyleUndoRecorder::forStyle(style))
                    recorder->resync();
            }
        }
    }
    if (sessionObj.contains(kTimeOverlay)) {
        if (auto *box = openswmmvis::ui::TimeOverlay::forCanvas(pw->canvas()))
            box->style()->fromJson(sessionObj.value(kTimeOverlay).toObject());
    }

    if (pw->modelLayer())
        pw->modelLayer()->restoreLayerId(sessionObj.value("modelLayerId").toString());
    if (sessionObj.contains("textLayers")) {
        for (const auto &value : sessionObj.value("textLayers").toArray()) {
            if (!value.isObject())
                continue;
            // Review G-01 — the model's [LABELS] decide what the model labels layer says; the
            // project keeps its display settings and, while they agree, its text styles.
            if (value.toObject().value("modelSection").toString() ==
                QLatin1String(openswmmvis::layers::kModelLabelsSection)) {
                if (!openswmmvis::layers::applySavedModelLabels(
                        openswmmvis::layers::findModelLabelsLayer(pw->canvas()->layers()),
                        value.toObject()) &&
                    warningsOut)
                    warningsOut->append(QObject::tr(
                        "The model's map labels differ from the copy saved in the project; the "
                        "model's labels are shown with the default text style."));
                continue;
            }
            auto *layer = new OpenSWMMVisAnnotationLayer;
            layer->setParent(pw->canvas());
            layer->restoreLayer(value.toObject());
            pw->canvas()->addLayer(layer, false);
        }
    } else if (sessionObj.contains(kAnnotations)) {
        const auto items = sessionObj.value(kAnnotations).toArray();
        if (!items.isEmpty())
            pw->ensureAnnotationLayer()->fromJson(items);
    }

    emit pw->extensionStateRestored();
    return true;
}

// ---------------------------------------------------------------------------
// Save — schema v4 builder over a list of windows.
// ---------------------------------------------------------------------------

bool ProjectSerializer::rootJsonOf(const QString &oswpPath,
                                   const QVector<SWMMVisProjectWindow *> &windows,
                                   QJsonObject *rootOut, QString *errorOut)
{
    auto setErr = [&](const QString &m) {
        if (errorOut)
            *errorOut = m;
    };
    if (windows.isEmpty()) {
        setErr(QObject::tr("No project windows to serialize"));
        return false;
    }
    QVector<QPointer<SWMMVisProjectWindow>> owners;
    owners.reserve(windows.size());
    for (auto *window : windows)
        owners.append(window);
    const auto ownersAvailable = [&]() {
        for (qsizetype index = 0; index < windows.size(); ++index) {
            if (windows.at(index) && (!owners.at(index) || owners.at(index)->isClosing())) {
                setErr(QObject::tr("A project closed while collecting its saved state."));
                return false;
            }
        }
        return true;
    };

    QJsonObject root;
    root[kSchemaVersion] = ProjectSerializer::kCurrentSchemaVersion;

    // Sessions[] — one entry per instance.
    QJsonArray sessionsArr;
    for (SWMMVisProjectWindow *pw : windows) {
        if (!pw)
            continue;
        const QJsonObject sessionObj = serializeSession(pw, oswpPath);
        if (!ownersAvailable())
            return false;
        if (!sessionObj.isEmpty())
            sessionsArr.append(sessionObj);
    }
    root[kSessions] = sessionsArr;

    // Project-level: canvas + basemaps come from the first window's canvas
    // today.  When Phase 13 lands and a project owns a single shared
    // canvas, switch to project->canvas() — for now the active window is
    // the canonical view.
    auto *canvas = owners.front() ? owners.front()->canvas() : nullptr;
    if (canvas) {
        QJsonObject canvasObj;
        if (auto *srs = canvas->canvasSRS()) {
            canvasObj["crsWkt"] = srs->toWkt();
            const QString auth = srs->authName();
            const int code = srs->code();
            if (!auth.isEmpty() && code > 0) {
                canvasObj[kCrsAuthority] = auth;
                canvasObj[kCrsCode] = code;
            }
        }
        const MapExtent e = canvas->extent();
        if (e.isValid()) {
            QJsonArray bbox;
            bbox.append(e.xMin());
            bbox.append(e.yMin());
            bbox.append(e.xMax());
            bbox.append(e.yMax());
            canvasObj[kExtent] = bbox;
        }
        {
            QJsonArray groupOrder;
            for (int id : canvas->layerGroupOrder())
                groupOrder.append(id);
            canvasObj[kLayerGroupOrder] = groupOrder;

            QJsonArray layerOrder;
            for (OpenSWMMVisLayer *l : canvas->layers())
                if (!l->isTemporary())
                    layerOrder.append(MapCanvas::layerOrderKey(l));
            canvasObj[kLayerOrder] = layerOrder;
        }
        // 3D globe viewer (R6): the renderer, and the camera once the user has moved it (until
        // then it follows the extent above).
        canvasObj[kMapRenderer] =
            owners.front()->mapRenderer() == SWMMVisProjectWindow::MapRenderer::Scene3D
                ? QStringLiteral("3d")
                : QStringLiteral("2d");
        if (auto *globe = owners.front()->globeView(); globe && globe->isCameraOwned())
            canvasObj[kCamera] = cameraToJson(globe->camera()->state());
        // 3D globe viewer (P3): the terrain display. Always written (owner 2026-12-10): the
        // Ground and the placements are explicit choices, a file without them is an older one.
        if (const auto *terrain = owners.front()->terrainDisplay()) {
            const auto &d = terrain->display();
            QJsonObject terrainObj;
            terrainObj[QStringLiteral("exaggeration")] = d.exaggeration;
            terrainObj[QStringLiteral("opacity")] = d.opacity;
            terrainObj[QStringLiteral("hillshade")] = d.hillshade;
            terrainObj[QStringLiteral("elevationTint")] = d.elevationTint;
            // P4.7 (R23): the world basemap; the surface color only once one is chosen.
            terrainObj[QStringLiteral("worldBasemap")] = d.worldBasemap;
            if (d.surfaceColor.isValid())
                terrainObj[QStringLiteral("surfaceColor")] = d.surfaceColor.name(QColor::HexRgb);
            // R17: where the network goes.
            using openswmmvis::scene::NetworkPlacement;
            terrainObj[QStringLiteral("networkPlacement")] =
                d.networkPlacement == NetworkPlacement::OnSurface   ? QStringLiteral("surface")
                : d.networkPlacement == NetworkPlacement::AtInverts ? QStringLiteral("inverts")
                                                                    : QStringLiteral("seeThrough");
            // The Ground.
            using openswmmvis::scene::HeightSource;
            terrainObj[QStringLiteral("heightSource")] =
                d.heightSource == HeightSource::Terrain   ? QStringLiteral("terrain")
                : d.heightSource == HeightSource::MeshBed ? QStringLiteral("mesh")
                : d.heightSource == HeightSource::Online  ? QStringLiteral("online")
                                                          : QStringLiteral("reference");
            // Mesh drape: where the 2D mesh goes.
            using openswmmvis::scene::MeshPlacement;
            terrainObj[QStringLiteral("meshPlacement")] = d.meshPlacement == MeshPlacement::Draped
                                                              ? QStringLiteral("draped")
                                                              : QStringLiteral("bed");
            // What was on offer when the choices were made: a raster or a mesh that loads after
            // this block must not be taken for the document's first.
            terrainObj[QStringLiteral("terrainSeen")] = d.terrainSeen;
            terrainObj[QStringLiteral("meshSeen")] = d.meshSeen;
            // A plane nobody chose may become online terrain when the project is opened again.
            terrainObj[QStringLiteral("groundChosen")] = d.groundChosen;
            terrainObj[QStringLiteral("onlineBeyond")] = d.onlineBeyond;
            canvasObj[kTerrainDisplay] = terrainObj;
        }
        if (!canvasObj.isEmpty())
            root[kCanvas] = canvasObj;

        QJsonArray basemapsArr;
        for (OpenSWMMVisLayer *l : canvas->layers()) {
            if (l->isTemporary() || !l->isBasemapLayer())
                continue;
            const QJsonObject bm = serializeBasemapLayer(l, oswpPath);
            if (!bm.isEmpty())
                basemapsArr.append(bm);
        }
        if (!basemapsArr.isEmpty())
            root[kBasemaps] = basemapsArr;

        // GIS data layers (schema v4+) — loaded rasters/shapefiles persisted
        // by source path so they reopen on project load. Basemaps are handled
        // above; these are the non-basemap GDAL/OGR data layers.
        QJsonArray gisArr;
        for (OpenSWMMVisLayer *l : canvas->layers()) {
            if (l->isTemporary() || l->isBasemapLayer())
                continue;
            const QJsonObject g = serializeGisLayer(l, oswpPath);
            if (!g.isEmpty())
                gisArr.append(g);
        }
        if (!gisArr.isEmpty())
            root[kGisLayers] = gisArr;
    }

    *rootOut = root;
    return true;
}

bool ProjectSerializer::writeRootJson(const QString &oswpPath,
                                      const QVector<SWMMVisProjectWindow *> &windows,
                                      QString *errorOut)
{
    auto setErr = [&](const QString &m) {
        if (errorOut)
            *errorOut = m;
    };
    if (oswpPath.isEmpty()) {
        setErr(QObject::tr("Empty .oswp path"));
        return false;
    }
    if (windows.isEmpty()) {
        setErr(QObject::tr("No project windows to serialize"));
        return false;
    }
    for (auto *pw : windows) {
        if (!pw)
            continue;
        if (auto *controller = openswmmvis::trace::TraceController::forProject(pw, false)) {
            if (controller->busy()) {
                setErr(QObject::tr(
                    "Wait for the analysis write to finish, or cancel it before saving the project."));
                return false;
            }
        }
        for (auto *mapLayer : pw->canvas()->layers()) {
            auto *output = qobject_cast<SWMMResultsLayer *>(mapLayer);
            if (!output)
                continue;
            for (auto *sub : output->sublayers()) {
                auto *trace = dynamic_cast<openswmmvis::trace::TraceSublayer *>(sub);
                if (trace && !trace->layer()->result()->saved) {
                    setErr(QObject::tr(
                        "An analysis is not saved. Use its layer details to retry saving."));
                    return false;
                }
            }
        }
        // Managed analysis assets travel with Save As. Explicit external
        // destinations remain references; existing destinations are never overwritten.
        for (const auto &run : pw->statsRegistry()->runs()) {
            if (!run.packagePath.contains("/analysis/" + run.id + "/"))
                continue;
            QDir source(QFileInfo(run.packagePath).absolutePath());
            QDir destination(
                QDir(QFileInfo(oswpPath).absolutePath()).filePath("analysis/" + run.id));
            if (source.absolutePath() == destination.absolutePath())
                continue;
            if (!QDir().mkpath(destination.absolutePath())) {
                setErr(QObject::tr("Cannot create saved analysis folder %1")
                           .arg(destination.absolutePath()));
                return false;
            }
            for (const auto &name : source.entryList(QDir::Files)) {
                const QString target = destination.filePath(name);
                if (QFileInfo::exists(target)) {
                    bool matching = false;
                    if (name == QFileInfo(run.packagePath).fileName()) {
                        QString error;
                        const auto data =
                            openswmmvis::trace::AnalysisStore::readDataset(target, &error);
                        matching =
                            data && data->runId == run.id && data->fingerprint == run.fingerprint;
                    } else {
                        QFile left(source.filePath(name)), right(target);
                        if (left.open(QIODevice::ReadOnly) && right.open(QIODevice::ReadOnly)) {
                            matching = left.size() == right.size();
                            while (matching && !left.atEnd())
                                matching = left.read(1024 * 1024) == right.read(1024 * 1024);
                        }
                        if (matching)
                            continue;
                    }
                    if (!matching) {
                        setErr(
                            QObject::tr(
                                "Analysis asset already exists: %1. Choose a new project folder.")
                                .arg(target));
                        return false;
                    }
                }
                QFile input(source.filePath(name));
                QSaveFile copy(target);
                if (!input.open(QIODevice::ReadOnly) || !copy.open(QIODevice::WriteOnly)) {
                    setErr(QObject::tr("Cannot copy analysis asset to %1").arg(target));
                    return false;
                }
                while (!input.atEnd()) {
                    const auto bytes = input.read(1024 * 1024);
                    if (input.error() != QFile::NoError || copy.write(bytes) != bytes.size()) {
                        setErr(QObject::tr("Cannot copy analysis asset to %1").arg(target));
                        return false;
                    }
                }
                if (!copy.commit()) {
                    setErr(QObject::tr("Cannot finish analysis copy %1").arg(target));
                    return false;
                }
            }
        }
        if (auto *store = ProfileSectionStore::forOwner(pw, false)) {
            QJsonArray sections;
            QString error;
            if (!store->serialize(QFileInfo(oswpPath).absolutePath(), sections, &error)) {
                setErr(error);
                return false;
            }
        }
        if (auto *store = GroundwaterRecipeStore::forOwner(pw, false)) {
            QJsonArray history;
            QString error;
            if (!store->serialize(QFileInfo(oswpPath).absolutePath(), history, &error)) {
                setErr(error);
                return false;
            }
        }
        if (!pw->corridorRecipeLoadError().isEmpty()) {
            setErr(pw->corridorRecipeLoadError());
            return false;
        }
        QString recipeError;
        if (!MeshCorridorRecipe::encode(pw->corridorSources(), oswpPath, nullptr, &recipeError)) {
            setErr(recipeError);
            return false;
        }
    }

    QJsonObject root;
    if (!rootJsonOf(oswpPath, windows, &root, errorOut))
        return false;

    QSaveFile f(oswpPath);
    f.setDirectWriteFallback(false);
    if (!f.open(QIODevice::WriteOnly)) {
        setErr(QObject::tr("Cannot write %1: %2").arg(oswpPath, f.errorString()));
        return false;
    }
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (f.write(data) != data.size()) {
        setErr(QObject::tr("Cannot write %1: %2").arg(oswpPath, f.errorString()));
        f.cancelWriting();
        return false;
    }
    if (!f.commit()) {
        setErr(QObject::tr("Cannot replace %1: %2").arg(oswpPath, f.errorString()));
        return false;
    }
    return true;
}

// Public single-instance overload — for existing callers (Slice X / AA / AA-2).
bool ProjectSerializer::saveToFile(const QString &oswpPath, SWMMVisProjectWindow *pw,
                                   QString *errorOut)
{
    QString localError;
    if (!errorOut)
        errorOut = &localError;
    auto setErr = [&](const QString &m) {
        if (errorOut)
            *errorOut = m;
    };
    if (!pw) {
        setErr(QObject::tr("No project window"));
        return false;
    }
    if (!pw->modelLayer()) {
        setErr(QObject::tr("No SWMM layer to serialize"));
        return false;
    }

    const QPointer<SWMMVisProjectWindow> owner(pw);
    auto *registry = openswmmvis::ExtensionStateRegistry::instance();
    openswmmvis::ExtensionSaveOperation operation(
        registry, {registry ? registry->sessionForOwner(pw) : QUuid{}},
        OpenSWMM::Sdk::SaveKind::Sidecar, oswpPath, errorOut, true);
    if (!operation.valid() || !owner || owner->isClosing()) {
        if (errorOut->isEmpty())
            setErr(QObject::tr("The project became unavailable before saving settings."));
        return false;
    }

    QVector<SWMMVisProjectWindow *> windows{owner.data()};
    if (!writeRootJson(oswpPath, windows, errorOut))
        return false;
    if (!owner || owner->isClosing()) {
        setErr(QObject::tr("The project closed while its settings were being saved."));
        return false;
    }
    // A nested stage/recovery write joins its outer operation and must not publish
    // the temporary physical filename as the project's logical identity.
    if (operation.ownsOperation())
        owner->setExtensionProjectIdentity({}, oswpPath);
    operation.succeed();
    return true;
}

// Public multi-instance overload — Slice AA-3.4.
bool ProjectSerializer::saveToFile(const QString &oswpPath, SWMMVisProject *proj, QString *errorOut)
{
    QString localError;
    if (!errorOut)
        errorOut = &localError;
    auto setErr = [&](const QString &m) {
        if (errorOut)
            *errorOut = m;
    };
    if (!proj) {
        setErr(QObject::tr("No project"));
        return false;
    }

    QVector<SWMMVisProjectWindow *> windows = proj->instances();
    if (windows.isEmpty()) {
        setErr(QObject::tr("Project has no instances"));
        return false;
    }

    QList<QPointer<SWMMVisProjectWindow>> owners;
    QList<QUuid> sessions;
    auto *registry = openswmmvis::ExtensionStateRegistry::instance();
    for (auto *window : std::as_const(windows)) {
        if (!window)
            continue;
        owners.append(window);
        sessions.append(registry ? registry->sessionForOwner(window) : QUuid{});
    }
    openswmmvis::ExtensionSaveOperation operation(
        registry, sessions, OpenSWMM::Sdk::SaveKind::Sidecar, oswpPath, errorOut, true);
    if (!operation.valid())
        return false;
    for (const auto &owner : std::as_const(owners)) {
        if (!owner || owner->isClosing()) {
            setErr(QObject::tr("A project closed before its settings could be saved."));
            return false;
        }
    }
    if (!writeRootJson(oswpPath, windows, errorOut))
        return false;
    for (const auto &owner : std::as_const(owners)) {
        if (!owner || owner->isClosing()) {
            setErr(QObject::tr("A project closed while its settings were being saved."));
            return false;
        }
    }
    if (operation.ownsOperation())
        for (const auto &owner : std::as_const(owners))
            owner->setExtensionProjectIdentity({}, oswpPath);
    operation.succeed();
    return true;
}

// ---------------------------------------------------------------------------
// Apply
// ---------------------------------------------------------------------------

bool ProjectSerializer::applyFromFile(const QString &oswpPath, SWMMVisProjectWindow *pw,
                                      QString *errorOut, QStringList *warningsOut, int sessionIndex)
{
    auto setErr = [&](const QString &m) {
        if (errorOut)
            *errorOut = m;
    };
    if (oswpPath.isEmpty()) {
        setErr(QObject::tr("Empty .oswp path"));
        return false;
    }
    if (!pw) {
        setErr(QObject::tr("No project window"));
        return false;
    }

    if (sessionIndex < 0) {
        setErr(QObject::tr("Project session index %1 is unavailable in %2.")
                   .arg(sessionIndex)
                   .arg(oswpPath));
        return false;
    }

    QFile f(oswpPath);
    if (!f.open(QIODevice::ReadOnly)) {
        setErr(QObject::tr("Cannot open %1: %2").arg(oswpPath, f.errorString()));
        return false;
    }
    QJsonParseError jerr{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &jerr);
    if (doc.isNull() || !doc.isObject()) {
        const auto detail = doc.isNull() ? jerr.errorString()
                                         : QObject::tr("The project root must be a JSON object.");
        setErr(QObject::tr("Invalid JSON in %1: %2").arg(oswpPath, detail));
        return false;
    }

    return applyFromJson(doc.object(), oswpPath, pw, errorOut, warningsOut, sessionIndex);
}

bool ProjectSerializer::applyFromJson(const QJsonObject &root, const QString &oswpPath,
                                      SWMMVisProjectWindow *pw, QString *errorOut,
                                      QStringList *warningsOut, int sessionIndex)
{
    auto setErr = [&](const QString &m) {
        if (errorOut)
            *errorOut = m;
    };
    if (!pw) {
        setErr(QObject::tr("No project window"));
        return false;
    }
    const int ver = root.value(kSchemaVersion).toInt(0);

    // v0 = pre-Slice-X format (just a `layers` array of inp paths) —
    // nothing we apply from here; the caller's .inp is already open.
    if (ver < 1) {
        if (sessionIndex != 0) {
            setErr(QObject::tr("Project session index %1 is unavailable in legacy project %2.")
                       .arg(sessionIndex)
                       .arg(oswpPath));
            return false;
        }
        return true;
    }

    // ── Resolve the per-instance state ───────────────────────────────
    // v1/v2/v3:  inpPath / engineVersion / layer at root
    // v4+    :   sessions[N] array, applied entry selected by the caller.
    QJsonObject sessionObj;
    if (root.contains(kSessions)) {
        const QJsonArray sessions = root.value(kSessions).toArray();
        if (sessionIndex < 0 || sessionIndex >= sessions.size() ||
            !sessions.at(sessionIndex).isObject()) {
            setErr(QObject::tr("Project session index %1 is unavailable in %2.")
                       .arg(sessionIndex)
                       .arg(oswpPath));
            return false;
        }
        sessionObj = sessions.at(sessionIndex).toObject();
    } else {
        if (sessionIndex != 0) {
            setErr(QObject::tr("Project session index %1 is unavailable in legacy project %2.")
                       .arg(sessionIndex)
                       .arg(oswpPath));
            return false;
        }
        // Legacy v1/v2/v3 — synthesize a session object from root keys.
        if (root.contains(kEngineVersion))
            sessionObj[kEngineVersion] = root.value(kEngineVersion);
        if (root.contains(kInpPath))
            sessionObj[kInpPath] = root.value(kInpPath);
        if (root.contains(kLayer))
            sessionObj[kLayer] = root.value(kLayer);
    }

    // Validate the recipe before changing any project/canvas state. Unknown
    // versions, roles or selections must never silently become fewer corridors.
    QVector<mesh::CorridorSource> corridorSources;
    if (sessionObj.contains(kMeshCorridors)) {
        QString recipeError;
        if (!MeshCorridorRecipe::decode(sessionObj.value(kMeshCorridors), oswpPath,
                                        &corridorSources, &recipeError)) {
            pw->setCorridorRecipeLoadError(recipeError);
            setErr(recipeError);
            return false;
        }
    }

    // Hydrating saved state is not an edit. Restoring annotation layers goes
    // through the same layerAdded / annotationsChanged handlers a user edit
    // uses, which left such projects opening as "modified". A window that was
    // clean before the sidecar is clean after it.
    const bool wasDirty = pw->hasChanges();
    const QPointer<SWMMVisProjectWindow> window(pw);
    const auto keepClean = qScopeGuard([wasDirty, window] {
        if (!wasDirty && window)
            window->setHasChanges(false);
    });

    auto *layer = pw->modelLayer();
    auto *canvas = pw->canvas();

    // Slice LTR-2026-09-19 — ordering preferences must be on the canvas
    // BEFORE any layer is added (applySession adds the results layers;
    // basemaps / GIS / 2D results follow, some asynchronously), because
    // MapCanvas::addLayer() consults them on every insert.
    if (canvas) {
        const QJsonObject canvasObj = root.value(kCanvas).toObject();
        if (canvasObj.contains(kLayerGroupOrder)) {
            QVector<int> order;
            for (const QJsonValue &v : canvasObj.value(kLayerGroupOrder).toArray())
                order.append(v.toInt(-1));
            canvas->setLayerGroupOrder(order); // validates the permutation
        }
        if (canvasObj.contains(kLayerOrder)) {
            QStringList keys;
            for (const QJsonValue &v : canvasObj.value(kLayerOrder).toArray())
                keys.append(v.toString());
            canvas->setPendingLayerOrder(keys);
        }
    }

    if (layer) {
        applySession(sessionObj, pw, oswpPath, warningsOut);
    } else if (sessionObj.contains(kEngineVersion)) {
        // No layer yet but engineVersion still useful.
        pw->setEngineVersion(sessionObj.value(kEngineVersion).toString("6.0.0"), false);
    }
    if (!window || window->isClosing()) {
        setErr(QObject::tr("The project closed while restoring its saved state."));
        return false;
    }
    pw->setCorridorSources(corridorSources);
    pw->setCorridorRecipeLoadError({});

    // --- Canvas block (project-scope, same shape v1→v4) -------------------
    if (canvas) {
        const QJsonObject canvasObj = root.value(kCanvas).toObject();
        SpatialReferenceSystem *savedSrs = nullptr;
        if (!canvasObj.value("crsWkt").toString().isEmpty()) {
            savedSrs = SpatialReferenceSystem::fromWktOrProj(canvasObj.value("crsWkt").toString(), canvas);
        } else if (canvasObj.contains(kCrsAuthority) && canvasObj.contains(kCrsCode)) {
            const QString auth = canvasObj.value(kCrsAuthority).toString();
            const int code = canvasObj.value(kCrsCode).toInt();
            if (!auth.isEmpty() && code > 0)
                savedSrs = SpatialReferenceSystem::fromAuthCode(auth, code, canvas);
        }
        // A project saved while a model in local coordinates was taken for a geographic one (a
        // deck with no [MAP] section, before 6.0.0-alpha.4) stored the canvas's own default,
        // Web Mercator, with a view in its numbers. For a model that now reads as local and
        // that nobody gave a system, keep the canvas on the model's system and leave that view
        // out. Any other saved system is one somebody chose, and it is restored.
        const bool savedSrsUnusable = savedSrs && layer && layer->srs() && layer->srs()->isLocal() &&
                                      !layer->crsAssigned() &&
                                      canvasObj.value(kCrsAuthority).toString() == QLatin1String("EPSG") &&
                                      canvasObj.value(kCrsCode).toInt() == 3857;
        if (savedSrsUnusable)
            delete savedSrs;
        else if (savedSrs)
            canvas->setCanvasSRS(savedSrs, true);
        const QJsonArray bbox = canvasObj.value(kExtent).toArray();
        if (bbox.size() == 4 && !savedSrsUnusable) {
            const MapExtent e(bbox[0].toDouble(), bbox[1].toDouble(), bbox[2].toDouble(),
                              bbox[3].toDouble());
            // Restoring the saved view is not a user navigation step.
            if (e.isValid())
                canvas->setExtent(e, /*pushUndo=*/false);
        }
        // 3D globe viewer (R6): a saved renderer wins over the default; a saved camera replaces
        // plan view on the extent. Both come after the CRS, which places the 3D frame.
        const QString renderer = canvasObj.value(kMapRenderer).toString();
        if (renderer == QLatin1String("2d"))
            pw->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
        else if (renderer == QLatin1String("3d"))
            pw->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        if (auto *globe = pw->globeView();
            globe && pw->mapRenderer() == SWMMVisProjectWindow::MapRenderer::Scene3D) {
            if (const auto state = cameraFromJson(canvasObj.value(kCamera).toObject());
                state && globe->camera()->setState(*state))
                globe->setCameraOwned();
        }
        // 3D globe viewer (P3): the saved terrain display; absent means the default.
        if (auto *terrain = pw->terrainDisplay(); terrain && canvasObj.contains(kTerrainDisplay)) {
            const QJsonObject terrainObj = canvasObj.value(kTerrainDisplay).toObject();
            openswmmvis::scene::TerrainDisplayModel::Display d;
            // The Ground the document has settled on so far (its mesh is loaded, its rasters are
            // not): what a file without the choices starts from.
            const auto &now = terrain->display();
            d.heightSource = now.heightSource;
            d.terrainSeen = now.terrainSeen;
            d.meshSeen = now.meshSeen;
            d.exaggeration =
                terrainObj.value(QStringLiteral("exaggeration")).toDouble(d.exaggeration);
            d.opacity = terrainObj.value(QStringLiteral("opacity")).toDouble(d.opacity);
            d.hillshade = terrainObj.value(QStringLiteral("hillshade")).toBool(d.hillshade);
            d.elevationTint =
                terrainObj.value(QStringLiteral("elevationTint")).toBool(d.elevationTint);
            d.worldBasemap =
                terrainObj.value(QStringLiteral("worldBasemap")).toBool(d.worldBasemap);
            if (const QColor surface(terrainObj.value(QStringLiteral("surfaceColor")).toString());
                surface.isValid())
                d.surfaceColor = surface;
            using openswmmvis::scene::HeightSource;
            const QString source = terrainObj.value(QStringLiteral("heightSource")).toString();
            if (terrainObj.contains(QStringLiteral("terrainSeen"))) {
                d.terrainSeen = terrainObj.value(QStringLiteral("terrainSeen")).toBool();
                d.meshSeen = terrainObj.value(QStringLiteral("meshSeen")).toBool();
            } else if (!source.isEmpty()) {
                // An older file that forced its ground: no raster or mesh loading later moves it.
                d.terrainSeen = d.meshSeen = true;
            } else if (!sessionObj.value(kTerrain)
                            .toObject()
                            .value(kTerrainLayer)
                            .toString()
                            .isEmpty()) {
                // An older file on Automatic with an active terrain: Automatic chose the terrain.
                d.heightSource = HeightSource::Terrain;
                d.terrainSeen = true;
            }
            if (source == QLatin1String("terrain"))
                d.heightSource = HeightSource::Terrain;
            else if (source == QLatin1String("mesh"))
                d.heightSource = HeightSource::MeshBed;
            else if (source == QLatin1String("reference"))
                d.heightSource = HeightSource::ReferencePlane;
            // An older file's ground stays as it is.
            d.groundChosen = terrainObj.value(QStringLiteral("groundChosen")).toBool(true);
            // Opening a project downloads terrain only for a user who agreed to that; for others
            // it is a project without a ground, and the 3D view asks (or does not).
            const bool agreed = PreferencesManager::instance()->onlineTerrain() ==
                                PreferencesManager::OnlineTerrain::Always;
            d.onlineBeyond =
                agreed && terrainObj.value(QStringLiteral("onlineBeyond")).toBool(false);
            const bool withheld = source == QLatin1String("online") && !agreed;
            if (source == QLatin1String("online"))
                d.heightSource = withheld ? HeightSource::ReferencePlane : HeightSource::Online;
            if (withheld)
                d.groundChosen = false;
            // A placement an older file left to Automatic is its Ground's default.
            using openswmmvis::scene::NetworkPlacement;
            d.networkPlacement = openswmmvis::scene::defaultNetworkPlacement(d.heightSource);
            const QString placement =
                withheld ? QString()
                         : terrainObj.value(QStringLiteral("networkPlacement")).toString();
            if (placement == QLatin1String("surface"))
                d.networkPlacement = NetworkPlacement::OnSurface;
            else if (placement == QLatin1String("inverts"))
                d.networkPlacement = NetworkPlacement::AtInverts;
            else if (placement == QLatin1String("seeThrough"))
                d.networkPlacement = NetworkPlacement::AtInvertsSeeThrough;
            using openswmmvis::scene::MeshPlacement;
            d.meshPlacement = openswmmvis::scene::defaultMeshPlacement(d.heightSource);
            const QString mesh =
                withheld ? QString() : terrainObj.value(QStringLiteral("meshPlacement")).toString();
            if (mesh == QLatin1String("draped"))
                d.meshPlacement = MeshPlacement::Draped;
            else if (mesh == QLatin1String("bed"))
                d.meshPlacement = MeshPlacement::AtBed;
            terrain->setDisplay(d);
        } else if (terrain) {
            auto d = terrain->display(); // An older file without the block: the same.
            d.groundChosen = true;
            terrain->setDisplay(d);
        }
    }

    if (canvas && !sessionObj.contains("textLayers") && sessionObj.contains(kAnnotations) &&
        canvas->canvasSRS())
        pw->ensureAnnotationLayer()->setSRS(new SpatialReferenceSystem(*canvas->canvasSRS()), true);

    // --- Basemap layers (schema v3+) ---------------------------------------
    if (ver >= 3 && canvas) {
        const QJsonArray basemapsArr = root.value(kBasemaps).toArray();
        for (const QJsonValue &v : basemapsArr) {
            OpenSWMMVisLayer *bm =
                deserializeBasemapLayer(v.toObject(), canvas, oswpPath, warningsOut);
            if (bm)
                canvas->addLayer(bm, /*pushUndo=*/false);
        }
    }

    // --- GIS data layers (schema v4+) --------------------------------------
    // Rasters/shapefiles open asynchronously (GDAL/OGR on a worker thread);
    // each layer adds itself to the canvas on openFinished — see
    // deserializeGisLayer. Read whenever present for forward compatibility.
    if (canvas) {
        const QJsonArray gisArr = root.value(kGisLayers).toArray();
        for (const QJsonValue &v : gisArr)
            deserializeGisLayer(v.toObject(), canvas, oswpPath, warningsOut);
    }

    return true;
}

// ---------------------------------------------------------------------------
// Basemap helpers
// ---------------------------------------------------------------------------

/**
 * @brief Encode HTTP request-header names and values as a JSON object.
 * @param[in] headers Header mapping; names and values are preserved verbatim.
 * @return Value object with one string field per header.
 */
static QJsonObject headersToJson(const BasemapHttpHeaders &headers)
{
    QJsonObject obj;
    for (auto it = headers.cbegin(); it != headers.cend(); ++it)
        obj[it.key()] = it.value();
    return obj;
}

/**
 * @brief Restore an HTTP header mapping from stored fields.
 * @param[in] obj Header object; non-string values become empty strings.
 * @return Header mapping without validating HTTP syntax or filtering credentials.
 */
static BasemapHttpHeaders headersFromJson(const QJsonObject &obj)
{
    BasemapHttpHeaders headers;
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
        headers.insert(it.key(), it.value().toString());
    return headers;
}

QJsonObject ProjectSerializer::serializeBasemapLayer(OpenSWMMVisLayer *layer,
                                                     const QString &oswpPath)
{
    QJsonObject obj;
    if (!layer || layer->isTemporary())
        return obj;
    // Local raster basemap — a GISRasterLayer flagged via setIsBasemap().
    // Checked first; GISRasterLayer is unrelated to the XYZ/WMTS/WMS service
    // types below so the qobject_casts can't collide. Georeferencing needs no
    // serialization — it lives in the .aux.xml PAM sidecar next to the image.
    if (auto *r = qobject_cast<GISRasterLayer *>(layer); r && r->isBasemapLayer()) {
        if (r->filePath().isEmpty())
            return obj; // nothing to reopen from
        obj[kBmType] = QStringLiteral("localraster");
        obj[kBmName] = r->name();
        obj[kBmPath] = toRelativePath(r->filePath(), oswpPath);
        obj[kRasterStyle] = OpenSWMM::Render::StyleFileIO::rasterStyleToJson(r);
        return obj;
    }
    if (auto *xyz = qobject_cast<XYZTileLayer *>(layer)) {
        obj[kBmType] = QStringLiteral("xyz");
        obj[kBmName] = xyz->name();
        obj[kBmUrl] = xyz->urlTemplate();
        obj[kBmTilePixRatio] = xyz->tilePixelRatio();
        obj[kBmAxisOrder] = static_cast<int>(xyz->axisOrder());
        const QJsonObject hdrs = headersToJson(xyz->httpHeaders());
        if (!hdrs.isEmpty())
            obj[kBmHeaders] = hdrs;
    } else if (auto *wmts = qobject_cast<WMTSLayer *>(layer)) {
        obj[kBmType] = QStringLiteral("wmts");
        obj[kBmName] = wmts->name();
        obj[kBmUrl] = wmts->serviceUrl().toString();
        obj[kBmLayer] = wmts->activeLayerId();
        obj[kBmStyle] = wmts->activeStyle();
        obj[kBmFormat] = wmts->imageFormat();
        obj[kBmTms] = wmts->activeTileMatrixSet();
        const QJsonObject hdrs = headersToJson(wmts->httpHeaders());
        if (!hdrs.isEmpty())
            obj[kBmHeaders] = hdrs;
    } else if (auto *wms = qobject_cast<WMSLayer *>(layer)) {
        obj[kBmType] = QStringLiteral("wms");
        obj[kBmName] = wms->name();
        obj[kBmUrl] = wms->serviceUrl().toString();
        obj[kBmLayer] = wms->activeLayerName();
        obj[kBmStyle] = wms->activeStyle();
        obj[kBmFormat] = wms->imageFormat();
        obj[kBmCrs] = wms->crs();
        obj[kBmDpiMode] = wms->dpiMode();
        const QJsonObject hdrs = headersToJson(wms->httpHeaders());
        if (!hdrs.isEmpty())
            obj[kBmHeaders] = hdrs;
    }
    // I2: where the imagery is draped in 3D, when not the Ground.
    if (!obj.isEmpty() && layer->sceneSurface().kind != SceneSurface::Kind::FollowGround)
        obj[kBmSceneSurface] = layer->sceneSurface().toJson();
    return obj;
}

OpenSWMMVisLayer *ProjectSerializer::deserializeBasemapLayer(const QJsonObject &obj,
                                                             QObject *parent,
                                                             const QString &oswpPath,
                                                             QStringList *warningsOut)
{
    const QString type = obj.value(kBmType).toString();
    const BasemapHttpHeaders headers = headersFromJson(obj.value(kBmHeaders).toObject());

    if (type == QStringLiteral("xyz")) {
        auto *layer = new XYZTileLayer(obj.value(kBmUrl).toString(), 256, parent);
        layer->setName(obj.value(kBmName).toString());
        layer->setTilePixelRatio(obj.value(kBmTilePixRatio).toInt(0));
        layer->setAxisOrder(static_cast<TileAxisOrder>(obj.value(kBmAxisOrder).toInt(0)));
        layer->setHttpHeaders(headers);
        layer->setSceneSurface(SceneSurface::fromJson(obj.value(kBmSceneSurface).toObject()));
        return layer;
    }
    if (type == QStringLiteral("wmts")) {
        auto *layer = new WMTSLayer(QUrl(obj.value(kBmUrl).toString()));
        layer->setName(obj.value(kBmName).toString());
        layer->setActiveLayerId(obj.value(kBmLayer).toString());
        layer->setActiveStyle(obj.value(kBmStyle).toString());
        layer->setImageFormat(obj.value(kBmFormat).toString());
        layer->setActiveTileMatrixSet(obj.value(kBmTms).toString());
        layer->setHttpHeaders(headers);
        layer->setSceneSurface(SceneSurface::fromJson(obj.value(kBmSceneSurface).toObject()));
        return layer;
    }
    if (type == QStringLiteral("wms")) {
        auto *layer = new WMSLayer(QUrl(obj.value(kBmUrl).toString()));
        layer->setName(obj.value(kBmName).toString());
        layer->setActiveLayerName(obj.value(kBmLayer).toString());
        layer->setActiveStyle(obj.value(kBmStyle).toString());
        layer->setImageFormat(obj.value(kBmFormat).toString());
        layer->setCrs(obj.value(kBmCrs).toString());
        layer->setDpiMode(obj.value(kBmDpiMode).toInt(7));
        layer->setHttpHeaders(headers);
        layer->setSceneSurface(SceneSurface::fromJson(obj.value(kBmSceneSurface).toObject()));
        return layer;
    }
    if (type == QStringLiteral("localraster")) {
        const QString rel = obj.value(kBmPath).toString();
        if (rel.isEmpty())
            return nullptr;
        const QString path = resolveStoredPath(rel, oswpPath);
        if (!QFile::exists(path)) {
            if (warningsOut)
                *warningsOut
                    << QObject::tr("Local basemap file not found — layer skipped: %1").arg(path);
            return nullptr;
        }
        // Async restore, mirroring deserializeGisLayer: the caller adds the
        // layer to the canvas immediately; tiles appear when the open completes.
        auto *layer = new GISRasterLayer(QString());
        layer->setIsBasemap(true);
        layer->setName(obj.value(kBmName).toString());
        // Symbology is applied once the dataset is open (the open installs
        // its own default renderer first; the persisted one must win).
        if (obj.contains(kRasterStyle)) {
            const QJsonObject style = obj.value(kRasterStyle).toObject();
            QObject::connect(
                layer, &GISRasterLayer::openFinished, layer,
                [layer, style](bool ok) {
                    if (ok)
                        OpenSWMM::Render::StyleFileIO::applyRasterStyleJson(layer, style);
                },
                static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));
        }
        layer->openAsync(path);
        return layer;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// GIS data-layer helpers (schema v4+) — reopen loaded rasters/shapefiles.
// Persist the source path (relative to the .oswp) plus name/visibility/
// opacity; reconstruct via the same async GDAL/OGR open the File ▸ Add
// Layer path uses. See workplans/GIS_LAYER_PERSISTENCE_HANDOFF_2026-07-24.md.
// ---------------------------------------------------------------------------

QJsonObject ProjectSerializer::serializeGisLayer(OpenSWMMVisLayer *layer, const QString &oswpPath)
{
    QJsonObject obj;
    if (!layer || layer->isTemporary())
        return obj;

    if (auto *missing = qobject_cast<UnavailableLayer *>(layer)) {
        // A layer that did not reopen keeps its saved entry, so the project
        // still lists it once the file is back.
        obj = missing->entry();
        obj[kGisPath] = toRelativePath(missing->sourcePath(), oswpPath);
        obj[kGisName] = missing->name();
        obj[kGisVisible] = missing->isVisible();
        obj[kGisOpacity] = missing->opacity();
        obj["id"] = missing->layerId();
        return obj;
    }
    if (auto *series = qobject_cast<TimeSeriesLayer *>(layer)) {
        if (series->sourcePath().isEmpty()) return obj;
        obj[kGisType] = QStringLiteral("timeseries");
        obj[kGisPath] = toRelativePath(series->sourcePath(), oswpPath);
        obj[kGisName] = series->name();
        obj[kGisVisible] = series->isVisible();
        obj[kGisOpacity] = series->opacity();
        obj["datasetId"] = series->datasetId();
        obj["importIdentity"] = series->property("timeSeriesImportIdentity").toString();
        obj["vectorStyle"] = OpenSWMM::Render::StyleFileIO::styleToJson(series);
        auto associations = series->associations();
        for (int i = 0; i < associations.size(); ++i) {
            auto link = associations[i].toObject();
            if (link.value("kind") == "gis") link["source"] = toRelativePath(link.value("source").toString(), oswpPath);
            associations[i] = link;
        }
        obj["associations"] = associations;
    } else if (auto *r = qobject_cast<GISRasterLayer *>(layer);
               r && r->property("modelSection").toString() ==
                        QLatin1String(openswmmvis::layers::kModelBackdropSection)) {
        // Review G-01 — the model holds the backdrop image and its extent; the project keeps
        // only how the model's backdrop layer is shown.
        obj[kGisType] = QStringLiteral("modelBackdrop");
        obj[kGisName] = r->name();
        obj[kGisVisible] = r->isVisible();
        obj[kGisOpacity] = r->opacity();
        obj[kRasterStyle] = OpenSWMM::Render::StyleFileIO::rasterStyleToJson(r);
    } else if (auto *r = qobject_cast<GISRasterLayer *>(layer)) {
        if (r->filePath().isEmpty())
            return obj; // nothing to reopen from
        obj[kGisType] = QStringLiteral("raster");
        obj[kGisPath] = toRelativePath(r->filePath(), oswpPath);
        obj[kGisName] = r->name();
        obj[kGisVisible] = r->isVisible();
        obj[kGisOpacity] = r->opacity();
        obj[kRasterStyle] = OpenSWMM::Render::StyleFileIO::rasterStyleToJson(r);
    } else if (auto *f = qobject_cast<FeatureLayer *>(layer)) {
        // Editable feature layer. Checked BEFORE the GISVectorLayer branch
        // because FeatureLayer derives from it — the base branch would
        // otherwise claim it and the role / Z policy would be lost.
        // Geometry itself lives in the project GeoPackage, so this record is
        // still path-shaped like the other two.
        if (f->gpkgPath().isEmpty())
            return obj;
        obj[kGisType] = QStringLiteral("feature");
        obj[kGisPath] = toRelativePath(f->gpkgPath(), oswpPath);
        obj[kGisName] = f->name();
        obj[kGisVisible] = f->isVisible();
        obj[kGisOpacity] = f->opacity();
        obj[kGisLayerName] = f->tableName();
        // role / zPolicy / symbol
        const QJsonObject extra = f->toJson();
        for (auto it = extra.constBegin(); it != extra.constEnd(); ++it)
            if (it.key() != QStringLiteral("layerName"))
                obj[it.key()] = it.value();
    } else if (auto *v = qobject_cast<GISVectorLayer *>(layer)) {
        if (v->filePath().isEmpty())
            return obj;
        obj[kGisType] = QStringLiteral("vector");
        obj[kGisPath] = toRelativePath(v->filePath(), oswpPath);
        obj[kGisName] = v->name();
        obj[kGisVisible] = v->isVisible();
        obj[kGisOpacity] = v->opacity();
        obj["vectorStyle"] = OpenSWMM::Render::StyleFileIO::styleToJson(v);
        obj["filterExpression"] = v->filterExpression();
        obj[kGisLayerName] = v->ogrLayerName(); // OGR sublayer (may be empty)
    }
    if (!obj.isEmpty())
        obj["id"] = layer->layerId();
    return obj;
}

void ProjectSerializer::relinkUnavailableLayer(
    UnavailableLayer *placeholder, const QString &newPath, MapCanvas *canvas,
    std::function<void(OpenSWMMVisLayer *, const QString &)> done)
{
    if (!placeholder || !canvas || !canvas->layers().contains(placeholder)) {
        done(nullptr, QObject::tr("The layer is no longer in the map."));
        return;
    }
    const QString type = placeholder->entry().value(kGisType).toString();
    if (type != QStringLiteral("raster") && type != QStringLiteral("vector") &&
        type != QStringLiteral("feature")) {
        done(nullptr, QObject::tr("This kind of layer cannot be reopened from another file."));
        return;
    }
    // The saved entry (type, style, filter, feature table, ...) with the new
    // file and the current display state. A temporary id tells the reopened
    // layer apart from the placeholder until the placeholder has gone.
    QJsonObject obj = placeholder->entry();
    obj[kGisPath] = QDir::cleanPath(QFileInfo(newPath).absoluteFilePath());
    obj[kGisName] = placeholder->name();
    obj[kGisVisible] = placeholder->isVisible();
    obj[kGisOpacity] = placeholder->opacity();
    const QString id = placeholder->layerId();
    const QString marker = QStringLiteral("relink-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    obj["id"] = marker;
    const QPointer<UnavailableLayer> old(placeholder);
    const QPointer<MapCanvas> target(canvas);
    auto connection = std::make_shared<QMetaObject::Connection>();
    *connection = QObject::connect(
        canvas, &MapCanvas::layerAdded, canvas,
        [connection, marker, id, old, target, done](OpenSWMMVisLayer *added) {
            if (!added || added->layerId() != marker || !target)
                return;
            QObject::disconnect(*connection);
            if (auto *failed = qobject_cast<UnavailableLayer *>(added)) {
                // Not readable either: drop the new placeholder, keep the old one.
                const QString reason = failed->reason();
                if (OpenSWMMVisLayer *taken = target->takeLayer(target->layers().indexOf(failed), false))
                    taken->deleteLater();
                done(nullptr, reason);
                return;
            }
            if (old) {
                if (OpenSWMMVisLayer *taken = target->takeLayer(target->layers().indexOf(old), false))
                    taken->deleteLater();
            }
            added->restoreLayerId(id); // references to the layer keep working
            done(added, QString());
        });
    deserializeGisLayer(obj, canvas, QString());
}

void ProjectSerializer::deserializeGisLayer(const QJsonObject &obj, MapCanvas *canvas,
                                            const QString &oswpPath, QStringList *warningsOut)
{
    if (!canvas)
        return;
    const QString type = obj.value(kGisType).toString();
    if (type == QStringLiteral("modelBackdrop")) {
        // Review G-01 — applied to the backdrop layer the model built; never a second copy.
        GISRasterLayer *backdrop = openswmmvis::layers::findModelBackdropLayer(canvas->layers());
        if (!backdrop)
            return;
        backdrop->restoreLayerId(obj.value("id").toString());
        backdrop->setVisible(obj.value(kGisVisible).toBool(true));
        backdrop->setOpacity(obj.value(kGisOpacity).toDouble(1.0));
        // The open renames the layer and installs its default renderer, so the saved name and
        // style apply now when it is open, else once it is.
        const QString name = obj.value(kGisName).toString();
        const QJsonObject style = obj.value(kRasterStyle).toObject();
        const bool hasStyle = obj.contains(kRasterStyle);
        const auto apply = [backdrop, name, style, hasStyle] {
            if (!name.isEmpty())
                backdrop->setName(name);
            if (hasStyle)
                OpenSWMM::Render::StyleFileIO::applyRasterStyleJson(backdrop, style);
        };
        if (!backdrop->filePath().isEmpty())
            apply();
        else
            QObject::connect(
                backdrop, &GISRasterLayer::openFinished, backdrop,
                [apply](bool ok) {
                    if (ok)
                        apply();
                },
                static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));
        return;
    }
    const QString rel = obj.value(kGisPath).toString();
    if (rel.isEmpty())
        return;
    const QString path = resolveStoredPath(rel, oswpPath);
    // Missing native observations keep their identity and links so Locate Source can recover them.
    if (type == QStringLiteral("timeseries")) {
        auto *layer = new TimeSeriesLayer();
        layer->restoreLayerId(obj.value("id").toString());
        layer->setProperty("timeSeriesImportIdentity", obj.value("importIdentity").toString());
        QString error;
        if (!layer->openTimeSeries(path, obj.value("datasetId").toString(), &error) && warningsOut)
            *warningsOut << QObject::tr("Time-series source unavailable: %1 — %2").arg(path, error);
        if (!obj.value(kGisName).toString().isEmpty()) layer->setName(obj.value(kGisName).toString());
        layer->setVisible(obj.value(kGisVisible).toBool(true));
        layer->setOpacity(obj.value(kGisOpacity).toDouble(1.0));
        if (obj.contains("vectorStyle")) OpenSWMM::Render::StyleFileIO::applyStyleJson(layer, obj.value("vectorStyle").toObject());
        auto associations = obj.value("associations").toArray();
        for (int i = 0; i < associations.size(); ++i) {
            auto link = associations[i].toObject();
            if (link.value("kind") == "gis") link["source"] = resolveStoredPath(link.value("source").toString(), oswpPath);
            associations[i] = link;
        }
        layer->restoreAssociations(associations);
        canvas->addLayer(layer, false);
        return;
    }
    // A layer that cannot be reopened stays in the tree as a placeholder that
    // shows why, and the next save writes its entry back unchanged.
    const auto keepUnavailable = [obj, path](MapCanvas *target, const QString &reason) {
        auto *placeholder = new UnavailableLayer(obj, path, reason);
        placeholder->restoreLayerId(obj.value("id").toString());
        target->addLayer(placeholder, /*pushUndo=*/false);
    };
    const bool knownType = type == QStringLiteral("raster") || type == QStringLiteral("vector") ||
                           type == QStringLiteral("feature");
    if (!QFile::exists(path)) {
        // The label used to read "Vector" for every non-raster type; with
        // a third type that would be actively wrong.
        const QString kindLabel = type == QStringLiteral("raster")    ? QObject::tr("Raster")
                                  : type == QStringLiteral("feature") ? QObject::tr("Feature")
                                                                      : QObject::tr("Vector");
        if (warningsOut)
            *warningsOut
                << QObject::tr("%1 layer file not found — layer not loaded: %2").arg(kindLabel, path);
        if (knownType)
            keepUnavailable(canvas, QObject::tr("Not loaded: file not found\n%1").arg(path));
        return;
    }

    const QString name = obj.value(kGisName).toString();
    const bool visible = obj.value(kGisVisible).toBool(true);
    const double opacity = obj.value(kGisOpacity).toDouble(1.0);

    // Restore name/visibility/opacity as soon as the async open finishes, then
    // add the layer to the canvas — mirroring the File ▸ Add Layer flow.
    auto applyCommon = [name, visible, opacity,
                        id = obj.value("id").toString()](OpenSWMMVisLayer *l) {
        l->restoreLayerId(id);
        if (!name.isEmpty())
            l->setName(name);
        l->setVisible(visible);
        l->setOpacity(opacity);
    };

    if (type == QStringLiteral("raster")) {
        auto *layer = new GISRasterLayer(QString());
        // Symbology block (may be absent on older projects). Applied after
        // the open installs its dataset default and before the layer joins
        // the canvas, so the first tiles are already styled.
        const QJsonObject style = obj.value(kRasterStyle).toObject();
        QObject::connect(
            layer, &GISRasterLayer::openFinished, canvas,
            [canvas, layer, applyCommon, style, keepUnavailable, path](bool ok) {
                if (ok) {
                    applyCommon(layer);
                    if (!style.isEmpty())
                        OpenSWMM::Render::StyleFileIO::applyRasterStyleJson(layer, style);
                    canvas->addLayer(layer, /*pushUndo=*/false);
                } else {
                    layer->deleteLater();
                    qWarning("Raster layer could not be opened: %s", qPrintable(path));
                    keepUnavailable(canvas, QObject::tr("Not loaded: the raster could not be "
                                                        "opened\n%1")
                                                .arg(path));
                }
            },
            static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));
        layer->openAsync(path);
    } else if (type == QStringLiteral("vector")) {
        const QString layerName = obj.value(kGisLayerName).toString();
        auto *layer = new GISVectorLayer(QString());
        const auto style = obj.value("vectorStyle").toObject();
        const auto filter = obj.value("filterExpression").toString();
        QObject::connect(
            layer, &GISVectorLayer::openFinished, canvas,
            [canvas, layer, applyCommon, style, filter, keepUnavailable, path](bool ok) {
                if (ok) {
                    applyCommon(layer);
                    if (!style.isEmpty()) OpenSWMM::Render::StyleFileIO::applyStyleJson(layer, style);
                    layer->setFilterExpression(filter);
                    canvas->addLayer(layer, /*pushUndo=*/false);
                } else {
                    layer->deleteLater();
                    qWarning("Vector layer could not be opened: %s", qPrintable(path));
                    keepUnavailable(canvas, QObject::tr("Not loaded: the vector data could not "
                                                        "be opened\n%1")
                                                .arg(path));
                }
            },
            static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));
        layer->openAsync(path, layerName);
    } else if (type == QStringLiteral("feature")) {
        // Editable feature layer. Opened SYNCHRONOUSLY, unlike the other two:
        // FeatureLayer::openTable must run with the GDAL_OF_UPDATE flag its
        // ctor sets, and the async path would hand the dataset to the base
        // before the store can attach to it. A project GeoPackage is local and
        // small (it holds only what the user drew), so the synchronous open
        // costs nothing comparable to a raster pyramid scan.
        const QString table = obj.value(kGisLayerName).toString();
        auto *layer = new FeatureLayer();
        QString err;
        if (!layer->openTable(path, table, &err)) {
            if (warningsOut)
                *warningsOut << QObject::tr(
                                    "Feature layer \"%1\" could not be opened — layer not loaded: %2")
                                    .arg(table, err);
            layer->deleteLater();
            keepUnavailable(canvas, QObject::tr("Not loaded: feature layer \"%1\" could not be "
                                                "opened: %2\n%3")
                                        .arg(table, err, path));
            return;
        }
        layer->applyJson(obj); // role, zPolicy, symbol
        applyCommon(layer);
        canvas->addLayer(layer, /*pushUndo=*/false);
    }
}
