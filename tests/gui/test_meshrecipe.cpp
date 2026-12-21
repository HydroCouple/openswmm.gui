/**
 * @file test_meshrecipe.cpp
 * @brief The mesh layers table, and what the dialog hands the pipeline from saved projects.
 *
 * Phase 4 of MESH_SIZE_ZONES_RIVER_QUADS_AND_DIALOG_REDESIGN_PLAN_2026-12-20 replaces the
 * dialog's layer pickers with one layers table. A project saved before that change must give
 * the same pipeline inputs after it. Each case loads a project whose mesh options were written
 * the old way, records the table-relevant PipelineInputs fields as JSON, then checks that
 * closing and reopening the dialog (and the project file) gives the same record.
 *
 * Files go to SWMMVIS_MESH_RECIPE_OUTPUT (tests/output/mesh_zones_2026-12/phase4 by default):
 * fixtures/<case>/ holds the generated project, <tag>/<case>.json the record, where <tag> is
 * SWMMVIS_MESH_RECIPE_TAG ("current" by default; "before"/"after" for the phase comparison).
 */
#include "ui/dialogs/meshgenerationdialog.h"
#include "core/unitsystem.h"
#include "layers/gisrasterlayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/channelmeshadoptioncommand.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "map/spatialreferencesystem.h"
#include "mesh/corridorsource.h"
#include "project/meshcorridorrecipe.h"
#include "project/openswmmvisworkspace.h"
#include "project/projectserializer.h"
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "layers/featurelayer.h"
#include "ui/models/meshrecipemodel.h"
#include "ui/widgets/corridorsourceswidget.h"
#include "ui/widgets/meshresolutionwidget.h"

#include <QDockWidget>
#include <QSettings>
#include <QSignalSpy>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGroupBox>
#include <QPromise>
#include <QPushButton>
#include <QLabel>
#include <QTableView>
#include <QtTest>

#include <cmath>
#include <memory>

#include <ogr_spatialref.h>
#include <openswmm/engine/openswmm_engine.h>

namespace {

using Inputs = MeshGenerationDialog::PipelineInputs;

// Fixed layer ids, so the old-style options in the fixture can name the layers.
const QString kTerrainId = QStringLiteral("49fd3d94-cb48-4416-96a8-6c1f7a5721fe"); // Bellinge's DTM id
const QString kDomainId = QStringLiteral("a0000000-0000-4000-8000-000000000001");
const QString kPointsId = QStringLiteral("a0000000-0000-4000-8000-000000000002");
const QString kLinesId = QStringLiteral("a0000000-0000-4000-8000-000000000003");
const QString kUnusedId = QStringLiteral("a0000000-0000-4000-8000-000000000004");
const QString kZonesId = QStringLiteral("a0000000-0000-4000-8000-000000000005");
const QString kRiverId = QStringLiteral("a0000000-0000-4000-8000-000000000006");

/** @brief Root of every file this test writes. */
QDir outputRoot()
{
    const QString root = qEnvironmentVariable(
        "SWMMVIS_MESH_RECIPE_OUTPUT",
        QDir::current().filePath(QStringLiteral("mesh_recipe_snapshot_output")));
    QDir().mkpath(root);
    return QDir(root);
}

/** @brief Folder name for this run's records. */
QString snapshotTag()
{
    const QString tag = qEnvironmentVariable("SWMMVIS_MESH_RECIPE_TAG");
    return tag.isEmpty() ? QStringLiteral("current") : tag;
}

bool writeBytes(const QString &path, const QByteArray &bytes)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(bytes) == bytes.size();
}

bool writeJson(const QString &path, const QJsonObject &object)
{
    return writeBytes(path, QJsonDocument(object).toJson(QJsonDocument::Indented));
}

QJsonObject readJson(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

QString epsg3857Wkt()
{
    OGRSpatialReference srs;
    srs.importFromEPSG(3857);
    char *wkt = nullptr;
    srs.exportToWkt(&wkt);
    const QString text = QString::fromUtf8(wkt);
    CPLFree(wkt);
    return text;
}

/** @brief A GeoJSON FeatureCollection in EPSG:3857 from a features array text. */
QByteArray geojson(const char *name, const char *features)
{
    return QByteArrayLiteral("{\"type\":\"FeatureCollection\",\"name\":\"") + name +
           QByteArrayLiteral("\",\"crs\":{\"type\":\"name\",\"properties\":{\"name\":\"EPSG:3857\"}},"
                             "\"features\":[") +
           features + QByteArrayLiteral("]}");
}

double rounded(double v)
{
    return std::isfinite(v) ? std::round(v * 1e6) / 1e6 : v;
}

QJsonArray xy(const QPointF &p)
{
    return {rounded(p.x()), rounded(p.y())};
}

/**
 * @brief Record the pipeline inputs the layers table must keep, with paths relative to
 * @p root and fixture layer ids replaced by their names.
 */
QJsonObject snapshot(const Inputs &in, const QDir &root)
{
    const QHash<QString, QString> names{{kTerrainId, "terrain"}, {kDomainId, "study_domain"},
                                        {kPointsId, "fixed_points"}, {kLinesId, "break_lines"},
                                        {kUnusedId, "unused_lines"}, {kZonesId, "size_zones"},
                                        {kRiverId, "river_line"}};
    const auto id = [&](QString text) {
        for (auto it = names.cbegin(); it != names.cend(); ++it)
            text.replace(it.key(), it.value());
        return text;
    };
    const auto path = [&](const QString &p) {
        return p.isEmpty() ? QString() : root.relativeFilePath(p);
    };
    QJsonObject s;
    s["dtmPath"] = path(in.dtmPath);
    s["boundaryKind"] = int(in.boundaryKind);
    s["boundaryPath"] = path(in.boundaryPath);
    s["boundaryLayerName"] = in.boundaryLayerName;
    s["boundaryHasCRS"] = !in.boundaryCRSWkt.isEmpty();
    s["boundarySourceId"] = id(in.boundarySourceId);
    s["boundarySourceLabel"] = in.boundarySourceLabel;
    QJsonArray subcatch;
    for (const auto &ring : in.subcatchPolys)
        subcatch.append(int(ring.size()));
    s["subcatchPolys"] = subcatch;
    QJsonArray points;
    for (const auto &p : in.auxPoints)
        points.append(QJsonArray{rounded(p.xy.x()), rounded(p.xy.y()), rounded(p.z), p.hasZ});
    s["auxPoints"] = points;
    QJsonArray lines;
    for (const auto &l : in.auxLines) {
        QJsonObject o{{"vertices", int(l.path.size())},
                      {"hasZ", l.hasZ},
                      {"sourceId", id(l.sourceId)},
                      {"sourceLabel", l.sourceLabel},
                      {"simplificationMode", l.simplificationMode}};
        if (!l.path.isEmpty()) {
            o["first"] = xy(l.path.first());
            o["last"] = xy(l.path.last());
        }
        lines.append(o);
    }
    s["auxLines"] = lines;
    s["includeJunctions"] = in.includeJunctions;
    s["includeConduits"] = in.includeConduits;
    s["includeSubcatch"] = in.includeSubcatch;
    s["candidateNodes"] = int(in.candidateNodes.size());
    s["candidateLinks"] = int(in.candidateLinks.size());
    QJsonArray seeds;
    for (const auto &seed : in.subcatchSeeds)
        seeds.append(seed.first);
    s["subcatchSeeds"] = seeds;
    s["cellSize"] = rounded(in.cellSize);
    s["minCellSize"] = rounded(in.minCellSize);
    s["maximumCellSize"] = rounded(in.maximumCellSize);
    s["sizeRatio"] = rounded(in.sizeRatio);
    s["coarsenFactor"] = rounded(in.coarsenFactor);
    s["terrainTolerance"] = rounded(in.terrainTolerance);
    s["terrainAdaptive"] = in.terrainAdaptive;
    s["terrainAutoTolerance"] = in.terrainAutoTolerance;
    s["terrainBreaklines"] = in.terrainBreaklines;
    s["refineAtFeatures"] = in.refineAtFeatures;
    s["terrainCacheMiB"] = in.terrainCacheMiB;
    s["geometryMode"] = in.geometryMode;
    s["quadMode"] = in.quadMode;
    s["requireMappedRegions"] = in.requireMappedRegions;
    s["conduitStripWidth"] = rounded(in.conduitStripWidth);
    s["hierarchyLevels"] = in.hierarchyLevels;
    s["conditionBoundary"] = in.conditionBoundary;
    s["maxTerrainBreaklines"] = in.maxTerrainBreaklines;
    s["terrainReference"] = in.terrainReference;
    s["trimTurnDeg"] = rounded(in.trimTurnDeg);
    s["trimDeviation"] = rounded(in.trimDeviation);
    if (in.resolution)
        s["resolution"] = in.resolution->toJson();
    s["genOpts"] = QJsonObject{{"minAngleDeg", rounded(in.genOpts.minAngleDeg)},
                               {"maxCells", in.genOpts.maxCells},
                               {"latticeSeeding", in.genOpts.latticeSeeding},
                               {"smoothingPasses", in.genOpts.smoothingPasses},
                               {"coarsenPasses", in.genOpts.coarsenPasses},
                               {"slopeMatchDegrees", rounded(in.genOpts.slopeMatchDegrees)},
                               {"shapePasses", in.genOpts.shapePasses},
                               {"quadsBetweenBreaklines", in.genOpts.quadsBetweenBreaklines},
                               {"verifiedSizing", in.genOpts.verifiedSizing},
                               {"unifiedCellPlanning", in.genOpts.unifiedCellPlanning},
                               {"patchSnapEps", rounded(in.genOpts.patchSnapEps)}};
    if (in.genOpts.conduitStripAspect != 2.0) { // recorded only when set, as records before it
        QJsonObject genOpts = s["genOpts"].toObject();
        genOpts["conduitStripAspect"] = rounded(in.genOpts.conduitStripAspect);
        s["genOpts"] = genOpts;
    }
    QJsonArray corridors;
    for (const auto &c : in.corridorSources) {
        QJsonArray ids;
        for (qint64 fid : c.featureIds)
            ids.append(QString::number(fid));
        QJsonObject corridor{{"path", path(c.path)},
                             {"layerName", c.layerName},
                             {"featureIds", ids},
                             {"bankPair", c.bankPair},
                             {"widthField", c.widthField},
                             {"width", rounded(c.width)},
                             {"along", rounded(c.along)},
                             {"across", c.across},
                             {"tag", c.tag},
                             {"hasSourceCRS", !c.sourceCRSWkt.isEmpty()},
                             {"hasMeshCRS", !c.meshCRSWkt.isEmpty()}};
        // Cell shape, n and terrain fit are recorded only when set, as in records before them.
        if (c.shape != 0 || c.manningsN != 0 || !c.fitTerrain) {
            corridor["shape"] = rounded(c.shape);
            corridor["manningsN"] = rounded(c.manningsN);
            corridor["fitTerrain"] = c.fitTerrain;
        }
        corridors.append(corridor);
    }
    s["corridorSources"] = corridors;
    QJsonArray regions;
    for (const auto &r : in.quadRegions)
        regions.append(QJsonObject{
            {"tag", r.tag}, {"vertices", int(r.ring.size())}, {"spacing", rounded(r.spacing)}});
    s["quadRegions"] = regions;
    QJsonArray regionLayers;
    for (const auto &r : in.quadRegionLayers)
        regionLayers.append(QJsonObject{
            {"path", path(r.path)}, {"layerName", r.layerName}, {"hasCRS", !r.crsWkt.isEmpty()}});
    s["quadRegionLayers"] = regionLayers;
    s["outputMode"] = int(in.outputMode);
    s["meshOutputPath"] = path(in.meshOutputPath);
    s["manningsN"] = rounded(in.manningsN);
    s["initDepth"] = rounded(in.initDepth);
    s["initIsHgl"] = in.initIsHgl;
    s["zConversionFactor"] = rounded(in.zConversionFactor);
    s["verticalUnitToSI"] = rounded(in.verticalUnitToSI);
    s["meshCRSTag"] = in.meshCRSTag;
    s["meshLinearUnitName"] = in.meshLinearUnitName;
    return s;
}

} // namespace

class TestMeshRecipe : public QObject
{
    Q_OBJECT

private:
    /**
     * @brief Copy the bundled channel example to fixtures/<name>, add the extra layers, and
     * write a project file whose session carries @p options.
     * @return The fixture folder; empty on failure (reported through QVERIFY by the caller).
     */
    QString makeChannelFixture(const QString &name, const QJsonObject &options)
    {
        const QDir source(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                              .absoluteFilePath("../../../examples/channel_burn_boundary"));
        const QDir dir(outputRoot().filePath("fixtures/" + name));
        QDir().mkpath(dir.path());
        for (const auto *file : {"channel_burn_boundary.inp", "terrain.asc", "terrain.prj",
                                 "study_domain.geojson"}) {
            QFile f(source.filePath(file));
            if (!f.open(QIODevice::ReadOnly) || !writeBytes(dir.filePath(file), f.readAll()))
                return {};
        }
        // Inside the 32 m study domain; the model's nodes run along y = 16.
        const bool ok =
            writeBytes(dir.filePath("fixed_points.geojson"),
                       geojson("fixed_points",
                               "{\"type\":\"Feature\",\"properties\":{\"name\":\"p1\"},"
                               "\"geometry\":{\"type\":\"Point\",\"coordinates\":[8,8,9.5]}},"
                               "{\"type\":\"Feature\",\"properties\":{\"name\":\"p2\"},"
                               "\"geometry\":{\"type\":\"Point\",\"coordinates\":[24,8,9.0]}}")) &&
            writeBytes(dir.filePath("break_lines.geojson"),
                       geojson("break_lines",
                               "{\"type\":\"Feature\",\"properties\":{\"name\":\"wall\"},"
                               "\"geometry\":{\"type\":\"LineString\",\"coordinates\":"
                               "[[4,28],[16,27],[28,28]]}}")) &&
            writeBytes(dir.filePath("unused_lines.geojson"),
                       geojson("unused_lines",
                               "{\"type\":\"Feature\",\"properties\":{\"name\":\"ignored\"},"
                               "\"geometry\":{\"type\":\"LineString\",\"coordinates\":"
                               "[[4,4],[28,4]]}}")) &&
            writeBytes(dir.filePath("size_zones.geojson"),
                       geojson("size_zones",
                               "{\"type\":\"Feature\",\"properties\":{\"h\":2,\"cells\":"
                               "\"triangles\",\"tag\":\"fine\"},\"geometry\":{\"type\":"
                               "\"Polygon\",\"coordinates\":[[[2,18],[14,18],[14,30],[2,30],"
                               "[2,18]]]}}")) &&
            writeBytes(dir.filePath("river_line.geojson"),
                       geojson("river_line",
                               "{\"type\":\"Feature\",\"id\":0,\"properties\":{\"name\":"
                               "\"creek\"},\"geometry\":{\"type\":\"LineString\","
                               "\"coordinates\":[[2,12],[30,12]]}}"));
        if (!ok)
            return {};
        QJsonObject project = readJson(source.filePath("channel_burn_boundary.oswp"));
        QJsonArray layers;
        const auto vector = [&](const QString &file, const QString &label, const QString &id) {
            layers.append(QJsonObject{{"type", "vector"},
                                      {"path", file + ".geojson"},
                                      {"layerName", file},
                                      {"name", label},
                                      {"id", id}});
        };
        layers.append(QJsonObject{{"type", "raster"},
                                  {"path", "terrain.asc"},
                                  {"name", "Flat terrain (10 m)"},
                                  {"id", kTerrainId}});
        vector("study_domain", "Study domain", kDomainId);
        vector("fixed_points", "Fixed points", kPointsId);
        vector("break_lines", "Break lines", kLinesId);
        vector("unused_lines", "Unused lines", kUnusedId);
        vector("size_zones", "Size zones", kZonesId);
        vector("river_line", "River line", kRiverId);
        project["gisLayers"] = layers;
        QJsonArray sessions = project.value("sessions").toArray();
        QJsonObject session = sessions.at(0).toObject();
        session["meshGenerationOptions"] = options;
        sessions[0] = session;
        project["sessions"] = sessions;
        if (!writeJson(dir.filePath("channel_burn_boundary.oswp"), project))
            return {};
        return dir.path();
    }

    /**
     * @brief Old-style options that use every earlier picker: the study domain as boundary, the
     * size zones layer as the region layer, the 3D points (with Z) and break lines included,
     * the unused lines not, and a corridor on the river line. Empty if the corridor recipe
     * cannot be encoded.
     */
    QJsonObject everyPickerOptions(const QString &dir)
    {
        QJsonObject options = bellingeOptions();
        QJsonObject controls = options.value("controls").toObject();
        controls["meshDtmCombo"] = kTerrainId;
        controls["meshBoundaryLayerCombo"] = kDomainId;
        controls["meshQuadRegionLayerCombo"] = kZonesId;
        options["controls"] = controls;
        options["sources"] = QJsonArray{
            QJsonObject{{"id", kPointsId}, {"include", true}, {"useZ", true}},
            QJsonObject{{"id", kLinesId}, {"include", true}, {"useZ", false}},
            QJsonObject{{"id", kUnusedId}, {"include", false}, {"useZ", false}}};
        mesh::CorridorSource river;
        river.path = QDir(dir).filePath("river_line.geojson");
        river.layerName = "river_line";
        river.sourceCRSWkt = river.meshCRSWkt = epsg3857Wkt();
        river.featureIds = {0};
        river.width = 4;
        river.across = 2;
        river.tag = "creek";
        river.sourceFiles = {river.path};
        QJsonObject recipe;
        QString error;
        if (!MeshCorridorRecipe::encode(
                {river},
                ProjectSerializer::sidecarPathFor(QDir(dir).filePath("channel_burn_boundary.inp")),
                &recipe, &error)) {
            qWarning() << error;
            return {};
        }
        options["corridorDraft"] = recipe;
        return options;
    }

    /** @brief The bundled channel example's own saved options (version 1). */
    QJsonObject channelExampleOptions()
    {
        const QDir examples(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                                .absoluteFilePath("../../../examples"));
        return readJson(examples.filePath("channel_burn_boundary/channel_burn_boundary.oswp"))
            .value("sessions")
            .toArray()
            .at(0)
            .toObject()
            .value("meshGenerationOptions")
            .toObject();
    }

    /** @brief Bellinge's saved mesh options (version 2), without its last-run report. */
    QJsonObject bellingeOptions()
    {
        const QDir examples(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                                .absoluteFilePath("../../../examples"));
        QJsonObject options =
            readJson(examples.filePath("bellinge_2d/BellingeSWMM_v021_nopervious.oswp"))
                .value("sessions")
                .toArray()
                .at(0)
                .toObject()
                .value("meshGenerationOptions")
                .toObject();
        options.remove("lastRun");
        return options;
    }

    /**
     * @brief Record the inputs from a fresh dialog, then check that closing it (which saves the
     * options) and the project file both give the same record.
     */
    void recordAndRoundTrip(SWMMVisProjectWindow *window, const QString &name, const QDir &root)
    {
        const QDir out(outputRoot().filePath(snapshotTag()));
        QDir().mkpath(out.path());
        writeJson(out.filePath(name + ".loaded-options.json"), window->meshGenerationOptions());
        QJsonObject first;
        {
            MeshGenerationDialog dialog(window, nullptr);
            Inputs in;
            QString error;
            QVERIFY2(dialog.collectInputs(&in, &error), qPrintable(error));
            first = snapshot(in, root);
            QVERIFY(writeJson(out.filePath(name + ".json"), first));
            dialog.reject();
        }
        const QJsonObject saved = window->meshGenerationOptions();
        QVERIFY(writeJson(out.filePath(name + ".saved-options.json"), saved));
        {
            MeshGenerationDialog dialog(window, nullptr);
            Inputs in;
            QString error;
            QVERIFY2(dialog.collectInputs(&in, &error), qPrintable(error));
            const QJsonObject second = snapshot(in, root);
            if (second != first)
                writeJson(out.filePath(name + ".reopened.json"), second);
            QCOMPARE(second, first);
        }
        // The project file keeps the saved options as they are.
        const QString projectPath = root.filePath("roundtrip.oswp");
        QString error;
        QVERIFY2(ProjectSerializer::saveToFile(projectPath, window, &error), qPrintable(error));
        const QJsonObject stored = readJson(projectPath)
                                       .value("sessions")
                                       .toArray()
                                       .at(0)
                                       .toObject()
                                       .value("meshGenerationOptions")
                                       .toObject();
        QCOMPARE(stored, saved);
    }

    /** @brief Open a fixture's model and project file; wait for its layers to load. */
    std::unique_ptr<SWMMVisProjectWindow> openChannelFixture(const QString &dir,
                                                             OpenSWMMVisWorkspace *workspace)
    {
        auto window = std::make_unique<SWMMVisProjectWindow>(
            workspace, QDir(dir).filePath("channel_burn_boundary.inp"), nullptr);
        QList<QString> warnings, errors;
        if (!window->loadModel(warnings, errors)) {
            qWarning() << errors;
            return {};
        }
        QString error;
        if (!ProjectSerializer::applyFromFile(QDir(dir).filePath("channel_burn_boundary.oswp"),
                                              window.get(), &error, &warnings)) {
            qWarning() << error;
            return {};
        }
        const auto loaded = [&] {
            int found = 0;
            for (auto *layer : window->canvas()->layers())
                for (const QString &id : {kTerrainId, kDomainId, kPointsId, kLinesId, kUnusedId,
                                          kZonesId, kRiverId})
                    found += layer->layerId() == id;
            return found == 7;
        };
        if (!QTest::qWaitFor(loaded, 10000)) {
            qWarning() << "fixture layers did not load";
            return {};
        }
        // The project's saved terrain becomes active just after its raster loads; a dialog
        // opened before then picks no terrain. Wait so records do not depend on timing.
        if (!QTest::qWaitFor([&] { return window->activeTerrain() != nullptr; }, 5000)) {
            qWarning() << "fixture terrain did not become active";
            return {};
        }
        return window;
    }

private slots:
    void initTestCase() { QVERIFY(outputRoot().exists()); }

    /** The bundled example as saved: version 1 options, no layer pickers set. */
    void channelExampleAsSaved()
    {
        const QJsonObject options = channelExampleOptions();
        QCOMPARE(options.value("version").toInt(), 1);
        const QString dir = makeChannelFixture("channel_example", options);
        QVERIFY(!dir.isEmpty());
        auto workspace = std::unique_ptr<OpenSWMMVisWorkspace>(
            OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
        auto window = openChannelFixture(dir, workspace.get());
        QVERIFY(window);
        UnitSystem::setActiveProject(window->unitSystem());
        const auto inactive = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        recordAndRoundTrip(window.get(), "channel_example", QDir(dir));
    }

    /** Bellinge's version 2 options; its DTM picker names the fixture's terrain layer. */
    void bellingeOptionsOnChannel()
    {
        const QJsonObject options = bellingeOptions();
        QCOMPARE(options.value("version").toInt(), 2);
        const QString dir = makeChannelFixture("bellinge_options", options);
        QVERIFY(!dir.isEmpty());
        auto workspace = std::unique_ptr<OpenSWMMVisWorkspace>(
            OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
        auto window = openChannelFixture(dir, workspace.get());
        QVERIFY(window);
        UnitSystem::setActiveProject(window->unitSystem());
        const auto inactive = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        recordAndRoundTrip(window.get(), "bellinge_options", QDir(dir));
    }

    /**
     * Every old picker in use: a boundary layer, a 3D point layer read with its Z, an included
     * and an unused line layer, a region layer and a corridor.
     */
    void everyLegacyPicker()
    {
        const QString dir = makeChannelFixture("every_legacy_picker", QJsonObject{});
        QVERIFY(!dir.isEmpty());
        const QJsonObject options = everyPickerOptions(dir);
        QVERIFY(options.contains("corridorDraft"));
        QVERIFY(!makeChannelFixture("every_legacy_picker", options).isEmpty());
        auto workspace = std::unique_ptr<OpenSWMMVisWorkspace>(
            OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
        auto window = openChannelFixture(dir, workspace.get());
        QVERIFY(window);
        UnitSystem::setActiveProject(window->unitSystem());
        const auto inactive = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        recordAndRoundTrip(window.get(), "every_legacy_picker", QDir(dir));
        // What each old picker meant, stated once so a wrong record cannot pass as "same".
        const QJsonObject s =
            readJson(outputRoot().filePath(snapshotTag() + "/every_legacy_picker.json"));
        QCOMPARE(s.value("boundaryKind").toInt(), int(Inputs::BoundaryKind::VectorFile));
        QCOMPARE(s.value("boundaryPath").toString(), QStringLiteral("study_domain.geojson"));
        QCOMPARE(s.value("dtmPath").toString(), QStringLiteral("terrain.asc"));
        const QJsonArray points = s.value("auxPoints").toArray();
        QCOMPARE(points.size(), 2);
        QCOMPARE(points.at(0).toArray().at(2).toDouble(), 9.5);
        QVERIFY(points.at(0).toArray().at(3).toBool());
        const QJsonArray lines = s.value("auxLines").toArray();
        QCOMPARE(lines.size(), 1);
        QCOMPARE(lines.at(0).toObject().value("sourceId").toString(),
                 QStringLiteral("break_lines:0"));
        const QJsonArray regionLayers = s.value("quadRegionLayers").toArray();
        QCOMPARE(regionLayers.size(), 1);
        QCOMPARE(regionLayers.at(0).toObject().value("path").toString(),
                 QStringLiteral("size_zones.geojson"));
        const QJsonArray corridors = s.value("corridorSources").toArray();
        QCOMPARE(corridors.size(), 1);
        QCOMPARE(corridors.at(0).toObject().value("width").toDouble(), 4.0);
    }

    /** SWMM subcatchments as the mesh area, and a subcatchment named as a quad region. */
    void subcatchmentBoundary()
    {
        const QDir dir(outputRoot().filePath("fixtures/subcatchment_boundary"));
        QVERIFY(QDir().mkpath(dir.path()));
        const QString path = dir.filePath("model.inp");
        QVERIFY(writeBytes(path, QByteArrayLiteral(
                                     "[TITLE]\nSubcatchment boundary\n[OPTIONS]\nFLOW_UNITS CMS\n"
                                     "CRS EPSG:3857\n"
                                     "[RAINGAGES]\nG1 INTENSITY 1:00 1.0 TIMESERIES TS1\n"
                                     "[SUBCATCHMENTS]\nS1 G1 J1 1 50 100 1 0\n"
                                     "S2 G1 J2 1 50 100 1 0\n"
                                     "[SUBAREAS]\nS1 .015 .24 .06 .3 25 OUTLET\n"
                                     "S2 .015 .24 .06 .3 25 OUTLET\n"
                                     "[INFILTRATION]\nS1 3 .5 4 7 0\nS2 3 .5 4 7 0\n"
                                     "[JUNCTIONS]\nJ1 10 5 0 0 0\nJ2 9 5 0 0 0\n"
                                     "[OUTFALLS]\nO1 8 FREE NO\n"
                                     "[CONDUITS]\nC1 J1 J2 50 .013 0 0 0 0\n"
                                     "C2 J2 O1 50 .013 0 0 0 0\n"
                                     "[XSECTIONS]\nC1 CIRCULAR 1 0 0 0 1\n"
                                     "C2 CIRCULAR 1 0 0 0 1\n"
                                     "[TIMESERIES]\nTS1 0:00 0\n"
                                     "[COORDINATES]\nJ1 25 50\nJ2 75 50\nO1 125 50\n"
                                     "[Polygons]\nS1 0 0\nS1 50 0\nS1 50 100\nS1 0 100\n"
                                     "S2 50 0\nS2 100 0\nS2 100 100\nS2 50 100\n")));
        auto workspace = std::unique_ptr<OpenSWMMVisWorkspace>(
            OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
        auto window = std::make_unique<SWMMVisProjectWindow>(workspace.get(), path, nullptr);
        QList<QString> warnings, errors;
        QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join('\n')));
        UnitSystem::setActiveProject(window->unitSystem());
        const auto inactive = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        QJsonObject options = bellingeOptions();
        QJsonObject controls = options.value("controls").toObject();
        controls["meshDtmCombo"] = "none";
        controls["meshBoundaryLayerCombo"] = "subcatchments";
        controls["meshRegionNamesEdit"] = "S2";
        options["controls"] = controls;
        window->setMeshGenerationOptions(options);
        recordAndRoundTrip(window.get(), "subcatchment_boundary", dir);
        const QJsonObject s =
            readJson(outputRoot().filePath(snapshotTag() + "/subcatchment_boundary.json"));
        QCOMPARE(s.value("boundaryKind").toInt(), int(Inputs::BoundaryKind::Subcatchments));
        QCOMPARE(s.value("subcatchPolys").toArray().size(), 2);
        QCOMPARE(s.value("quadRegions").toArray().size(), 1);
        QCOMPARE(s.value("quadRegions").toArray().at(0).toObject().value("tag").toString(),
                 QStringLiteral("subcatch_S2"));
    }

    /** The model alone: uses by geometry, one mesh area, role defaults, saved form, editing. */
    void modelRowsAndUses()
    {
        using Use = MeshRecipeModel::Use;
        using Geometry = MeshRecipeModel::Geometry;
        const auto rows = [] {
            const auto row = [](const QString &id, Geometry g,
                                FeatureLayerRole role = FeatureLayerRole::General,
                                bool is3D = false) {
                MeshRecipeModel::Row r;
                r.sourceId = id;
                r.label = id;
                r.geometry = g;
                r.role = role;
                r.is3D = is3D;
                return r;
            };
            return QVector<MeshRecipeModel::Row>{
                row(MeshRecipeModel::kSubcatchments, Geometry::Polygon),
                row("domain", Geometry::Polygon, FeatureLayerRole::DomainBoundary),
                row("domain2", Geometry::Polygon, FeatureLayerRole::DomainBoundary),
                row("zones", Geometry::Polygon, FeatureLayerRole::SizeZone),
                row("regions", Geometry::Polygon, FeatureLayerRole::Region),
                row("walls", Geometry::Line, FeatureLayerRole::Breakline, true),
                row("river", Geometry::Line, FeatureLayerRole::Corridor),
                row("spots", Geometry::Point, FeatureLayerRole::Breakline, true),
                row("mixed", Geometry::Unknown)};
        };
        MeshRecipeModel model;
        model.setRows(rows());
        QCOMPARE(model.rowCount(), 9);
        QCOMPARE(MeshRecipeModel::choices(model.rows()[0]), (QVector<Use>{Use::NotUsed, Use::MeshArea}));
        QCOMPARE(MeshRecipeModel::choices(model.rows()[8]).size(), 7);
        // A new recipe: roles choose; only the first domain layer is the mesh area.
        model.applyRoleDefaults();
        const QVector<Use> defaults{Use::NotUsed, Use::MeshArea, Use::NotUsed,
                                    Use::SizeZone, Use::Region, Use::BreakLine,
                                    Use::River, Use::FixedPoint, Use::NotUsed};
        for (int i = 0; i < defaults.size(); ++i)
            QCOMPARE(model.rows()[i].use, defaults[i]);
        // One mesh area; a use the geometry does not allow is refused.
        QVERIFY(model.setUse(0, Use::MeshArea));
        QCOMPARE(model.rows()[1].use, Use::NotUsed);
        QVERIFY(!model.setUse(6, Use::FixedPoint));
        QCOMPARE(model.rows()[6].use, Use::River);
        // Sizes for zones; Z for 3D layers only, editable for break lines and fixed points.
        QVERIFY(model.setSizeM(3, 2.5));
        QVERIFY(!model.setUseZ(6, true));
        QVERIFY(model.setUseZ(5, true));
        QVERIFY(model.flags(model.index(3, MeshRecipeModel::SizeColumn)) & Qt::ItemIsEditable);
        QVERIFY(!(model.flags(model.index(4, MeshRecipeModel::SizeColumn)) & Qt::ItemIsEditable));
        QVERIFY(model.flags(model.index(5, MeshRecipeModel::ZColumn)) & Qt::ItemIsUserCheckable);
        QVERIFY(model.flags(model.index(5, MeshRecipeModel::ZColumn)) & Qt::ItemIsEnabled);
        QVERIFY(!(model.flags(model.index(6, MeshRecipeModel::ZColumn)) & Qt::ItemIsUserCheckable));
        QCOMPARE(model.index(4, MeshRecipeModel::SizeColumn).data().toString(),
                 QStringLiteral("from h"));
        // The saved form restores the same rows; a source no longer in the project is skipped.
        QJsonArray saved = model.toJson();
        saved.append(QJsonObject{{"source", "gone"}, {"use", "mesh_area"}});
        MeshRecipeModel copy;
        copy.setRows(rows());
        copy.applyJson(saved);
        for (int i = 0; i < model.rowCount(); ++i) {
            QCOMPARE(copy.rows()[i].use, model.rows()[i].use);
            QCOMPARE(copy.rows()[i].sizeM, model.rows()[i].sizeM);
            QCOMPARE(copy.rows()[i].useZ, model.rows()[i].useZ);
        }
        QCOMPARE(copy.toJson(), model.toJson());
        // Editing through the table's delegate, with sizes shown in feet.
        model.setDisplayUnit(1 / .3048, QStringLiteral("ft"));
        MeshRecipeDelegate delegate;
        QWidget parent;
        const QModelIndex use = model.index(2, MeshRecipeModel::UseColumn);
        std::unique_ptr<QWidget> useEditor(delegate.createEditor(&parent, {}, use));
        auto *combo = qobject_cast<QComboBox *>(useEditor.get());
        QVERIFY(combo);
        QCOMPARE(combo->count(), 4);
        delegate.setEditorData(combo, use);
        QCOMPARE(combo->currentData().toInt(), int(Use::NotUsed));
        combo->setCurrentIndex(combo->findData(int(Use::SizeZone)));
        delegate.setModelData(combo, &model, use);
        QCOMPARE(model.rows()[2].use, Use::SizeZone);
        const QModelIndex size = model.index(2, MeshRecipeModel::SizeColumn);
        QCOMPARE(size.data().toString(), QStringLiteral("from max_size"));
        std::unique_ptr<QWidget> sizeEditor(delegate.createEditor(&parent, {}, size));
        auto *spin = qobject_cast<QDoubleSpinBox *>(sizeEditor.get());
        QVERIFY(spin);
        QCOMPARE(spin->suffix(), QStringLiteral(" ft"));
        spin->setValue(10);
        delegate.setModelData(spin, &model, size);
        QVERIFY(std::abs(model.rows()[2].sizeM - 3.048) < 1e-9);
        QCOMPARE(size.data().toString(), QStringLiteral("10 ft"));
    }

    /**
     * Phase 6 check (MESH_SIZE_ZONES plan, section 13 6c): a river at cell shape 3 with its own
     * Manning's n on the channel example generates quads about three times as long as wide that
     * carry that n, its recipe saves and reloads with the same inputs, and the model with the
     * mesh runs in the engine. Model, mesh, report and records go to fixtures/river_shape3.
     */
    void riverAtCellShapeThree()
    {
        const QString dir = makeChannelFixture("river_shape3", channelExampleOptions());
        QVERIFY(!dir.isEmpty());
        auto workspace = std::unique_ptr<OpenSWMMVisWorkspace>(
            OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
        auto window = openChannelFixture(dir, workspace.get());
        QVERIFY(window);
        UnitSystem::setActiveProject(window->unitSystem());
        const auto inactive = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        using Use = MeshRecipeModel::Use;
        mesh::CorridorSource river;
        river.path = QDir(dir).filePath("river_line.geojson");
        river.layerName = "river_line";
        river.sourceCRSWkt = river.meshCRSWkt = epsg3857Wkt();
        river.featureIds = {0};
        river.width = 4;
        river.across = 2;
        river.along = 0;
        river.shape = 3;
        river.manningsN = 0.05;
        river.tag = "creek";
        river.sourceFiles = {river.path};
        MeshGenerationDialog::PipelineResult result;
        {
            MeshGenerationDialog dialog(window.get(), nullptr);
            MeshRecipeModel *model = dialog.m_recipe;
            QVERIFY(model->setUse(model->rowOf(kDomainId), Use::MeshArea));
            QVERIFY(model->setUse(model->rowOf(kRiverId), Use::River));
            dialog.m_corridorSources->setSources({river});
            Inputs in;
            QString error;
            QVERIFY2(dialog.collectInputs(&in, &error), qPrintable(error));
            QCOMPARE(in.corridorSources.size(), 1);
            QCOMPARE(in.corridorSources[0].shape, 3.0);
            QCOMPARE(in.corridorSources[0].manningsN, 0.05);
            QPromise<MeshGenerationDialog::PipelineResult> promise;
            auto future = promise.future();
            promise.start();
            MeshGenerationDialog::runMeshPipeline(promise, in);
            promise.finish();
            QVERIFY(future.resultCount() > 0);
            result = future.result();
            QVERIFY2(result.ok, qPrintable(result.errorMsg));
            // The 28 m river, 4 m wide, 2 cells across: stations at most 6 m apart, so five
            // of 5.6 m, ten cells of 5.6 by 2 m.
            int creek = 0;
            double ratio = 0;
            QString csv = QStringLiteral("tag,corners,length_over_width,mannings\n");
            for (const auto &t : result.meshResult.triangles) {
                const auto &v = result.meshResult.vertices;
                if (t.tag == QStringLiteral("creek")) {
                    QCOMPARE(t.v3 >= 0, true);
                    QCOMPARE(t.mannings, 0.05);
                    const double a = QLineF(v[t.v0].xy, v[t.v1].xy).length();
                    const double b = QLineF(v[t.v1].xy, v[t.v2].xy).length();
                    ratio += std::max(a, b) / std::min(a, b);
                    ++creek;
                    csv += QStringLiteral("creek,4,%1,%2\n")
                               .arg(std::max(a, b) / std::min(a, b))
                               .arg(t.mannings);
                } else {
                    QCOMPARE(t.mannings, in.manningsN);
                }
            }
            QVERIFY(writeBytes(QDir(dir).filePath("river_cells.csv"), csv.toUtf8()));
            QCOMPARE(creek, 10);
            QVERIFY2(std::abs(ratio / creek - 2.8) < 1e-6, qPrintable(QString::number(ratio / creek)));
            dialog.reject(); // saves the options
        }
        recordAndRoundTrip(window.get(), "river_shape3", QDir(dir));
        const QJsonObject recipe = window->meshGenerationOptions().value("corridorDraft").toObject();
        QCOMPARE(recipe.value("version").toInt(), 3);

        // Adopt the mesh as the panel does, save the model with it, and run the engine.
        const bool external = result.outputMode == mesh::MeshOutputMode::External;
        const QString model = QDir(dir).filePath("river_shape3.inp");
        auto *layer = new SWMM2DMeshLayer(result.meshResult, external ? result.meshPath : model);
        layer->setExternalMesh(external);
        layer->setOwnsGeneratedTopology(true);
        layer->setMeshUnitsSI(result.meshUnitsSI);
        layer->setActiveMesh(true);
        if (window->modelLayer()->srs())
            layer->setSRS(new SpatialReferenceSystem(*window->modelLayer()->srs(), layer), true);
        auto adoption =
            std::make_unique<ChannelMeshAdoptionCommand>(window.get(), layer, result.corridorSources);
        QString error;
        QVERIFY2(adoption->prepare({}, &error), qPrintable(error));
        window->canvas()->undoStack()->push(adoption.release());
        window->attachMeshLayer(layer);
        window->setCorridorSources(result.corridorSources);
        QVERIFY2(window->saveAs(model, &error), qPrintable(error));
        const QString stem = QDir(dir).filePath("river_shape3");
        QCOMPARE(swmm_engine_run(model.toUtf8().constData(), (stem + ".rpt").toUtf8().constData(),
                                 (stem + ".out").toUtf8().constData(), nullptr),
                 0);
        QFile report(stem + ".rpt");
        QVERIFY(report.open(QIODevice::ReadOnly));
        QVERIFY(!report.readAll().contains("ERROR"));
    }

    /**
     * A size zone chosen in the table reaches the pipeline, is saved with the project, and caps
     * the generated cells under Verified sizes: every cell centred in the zone is no larger than
     * the zone's h (2 m) while the cells around it are larger. Under Legacy targets (the
     * channel example's rule) the zone is a target like every other size; that run is recorded
     * for comparison, not checked. Cell CSVs go to tests/output for review.
     */
    void sizeZoneFromTheTableCapsCells()
    {
        const QString dir = makeChannelFixture("size_zone", channelExampleOptions());
        QVERIFY(!dir.isEmpty());
        auto workspace = std::unique_ptr<OpenSWMMVisWorkspace>(
            OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
        auto window = openChannelFixture(dir, workspace.get());
        QVERIFY(window);
        UnitSystem::setActiveProject(window->unitSystem());
        const auto inactive = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        using Use = MeshRecipeModel::Use;
        {
            MeshGenerationDialog dialog(window.get(), nullptr);
            MeshRecipeModel *model = dialog.m_recipe;
            QVERIFY(model->setUse(model->rowOf(kZonesId), Use::SizeZone)); // each feature's h
            QVERIFY(model->setUse(model->rowOf(kDomainId), Use::MeshArea));
            Inputs in;
            QString error;
            QVERIFY2(dialog.collectInputs(&in, &error), qPrintable(error));
            QCOMPARE(in.sizeZoneLayers.size(), 1);
            QCOMPARE(in.sizeZoneLayers[0].maximumSize, 0.0);
            QVERIFY(in.sizeZoneLayers[0].path.endsWith("size_zones.geojson"));
            QVERIFY(in.quadRegionLayers.isEmpty());
            dialog.reject();
        }
        QVERIFY(window->meshGenerationOptions().value("layers").toArray().contains(
            QJsonObject{{"source", kZonesId}, {"use", "size_zone"}}));
        MeshGenerationDialog dialog(window.get(), nullptr);
        QCOMPARE(dialog.m_recipe->rows()[dialog.m_recipe->rowOf(kZonesId)].use, Use::SizeZone);
        const QRectF zone(QPointF(2, 18), QPointF(14, 30));
        struct Sizes {
            double largestIn = 0, largestOut = 0;
            int cellsIn = 0;
        };
        /** @brief Generate under @p sizing and measure cells by where their centre falls. */
        const auto generate = [&](mesh::ResolutionSettings::Sizing sizing, const char *name,
                                  Sizes *out) {
            auto settings = dialog.m_resolutionWidget->settings();
            settings.sizing = sizing;
            dialog.m_resolutionWidget->setSettings(settings);
            Inputs in;
            QString error;
            QVERIFY2(dialog.collectInputs(&in, &error), qPrintable(error));
            QPromise<MeshGenerationDialog::PipelineResult> promise;
            auto future = promise.future();
            promise.start();
            MeshGenerationDialog::runMeshPipeline(promise, in);
            promise.finish();
            QVERIFY(future.resultCount() > 0);
            const auto result = future.result();
            QVERIFY2(result.ok, qPrintable(result.errorMsg));
            const auto &mesh = result.meshResult;
            QString csv = QStringLiteral("cx,cy,corners,nominal_m,in_zone\n");
            for (const auto &t : mesh.triangles) {
                QVector<QPointF> p{mesh.vertices[t.v0].xy, mesh.vertices[t.v1].xy,
                                   mesh.vertices[t.v2].xy};
                if (t.v3 >= 0)
                    p.append(mesh.vertices[t.v3].xy);
                double area = 0;
                QPointF c;
                for (int k = 0; k < p.size(); ++k) {
                    const QPointF &a = p[k], &b = p[(k + 1) % p.size()];
                    area += a.x() * b.y() - b.x() * a.y();
                    c += a;
                }
                area = std::abs(area) / 2;
                c /= p.size();
                // A triangle's size is the side of the equilateral triangle of its area, as
                // MeshKit caps it; a quad's is the side of the square.
                const double nominal = p.size() == 3 ? std::sqrt(4 * area / std::sqrt(3.0))
                                                     : std::sqrt(area);
                const bool inside = zone.contains(c);
                double &largest = inside ? out->largestIn : out->largestOut;
                largest = std::max(largest, nominal);
                out->cellsIn += inside;
                csv += QStringLiteral("%1,%2,%3,%4,%5\n")
                           .arg(c.x())
                           .arg(c.y())
                           .arg(p.size())
                           .arg(nominal)
                           .arg(int(inside));
            }
            QVERIFY(writeBytes(outputRoot().filePath(QStringLiteral("size_zone_cells_%1.csv")
                                                         .arg(QLatin1String(name))),
                               csv.toUtf8()));
            qInfo("size zone, %s sizes: %lld cells, %d inside, largest %.3f m inside, %.3f m "
                  "outside",
                  name, qlonglong(mesh.triangles.size()), out->cellsIn, out->largestIn,
                  out->largestOut);
        };
        Sizes legacy, verified;
        generate(mesh::ResolutionSettings::Sizing::Legacy, "legacy", &legacy);
        if (QTest::currentTestFailed())
            return;
        generate(mesh::ResolutionSettings::Sizing::Verified, "verified", &verified);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(verified.cellsIn > 10);
        QVERIFY2(verified.largestIn <= 2.0 * (1 + 1e-6), qPrintable(QString::number(verified.largestIn)));
        QVERIFY2(verified.largestOut > 2.5, qPrintable(QString::number(verified.largestOut)));
    }

    /** A river row shows the corridor editor; making it something else drops its recipes. */
    void riverRowsOwnTheCorridorRecipes()
    {
        const QString dir = makeChannelFixture("river_rows", QJsonObject{});
        QVERIFY(!dir.isEmpty());
        const QJsonObject options = everyPickerOptions(dir);
        QVERIFY(!makeChannelFixture("river_rows", options).isEmpty());
        auto workspace = std::unique_ptr<OpenSWMMVisWorkspace>(
            OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
        auto window = openChannelFixture(dir, workspace.get());
        QVERIFY(window);
        UnitSystem::setActiveProject(window->unitSystem());
        const auto inactive = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        using Use = MeshRecipeModel::Use;
        MeshGenerationDialog dialog(window.get(), nullptr);
        MeshRecipeModel *model = dialog.m_recipe;
        const int river = model->rowOf(kRiverId);
        // Migrated: the corridor's layer is a river, the included lines are break lines.
        QCOMPARE(model->rows()[river].use, Use::River);
        QCOMPARE(model->rows()[model->rowOf(kLinesId)].use, Use::BreakLine);
        QCOMPARE(model->rows()[model->rowOf(kPointsId)].use, Use::FixedPoint);
        QVERIFY(model->rows()[model->rowOf(kPointsId)].useZ);
        QCOMPARE(model->rows()[model->rowOf(kUnusedId)].use, Use::NotUsed);
        QCOMPARE(model->rows()[model->rowOf(kDomainId)].use, Use::MeshArea);
        QCOMPARE(model->rows()[model->rowOf(kZonesId)].use, Use::Region);
        QVERIFY(!dialog.m_corridorGroup->isHidden());
        QVERIFY(dialog.m_noRiversHint->isHidden());
        // A picture of the table as migrated, for review.
        dialog.resize(1000, 820);
        dialog.show();
        dialog.showControl(dialog.m_recipeTable);
        QTest::qWait(50);
        QVERIFY(dialog.grab().save(outputRoot().filePath("layers_table_migrated.png")));
        QVector<mesh::CorridorSource> recipes;
        QVERIFY(dialog.m_corridorSources->sources(&recipes, nullptr));
        QCOMPARE(recipes.size(), 1);
        QVERIFY(model->setUse(river, Use::NotUsed));
        QVERIFY(dialog.m_corridorSources->sources(&recipes, nullptr));
        QVERIFY(recipes.isEmpty());
        QVERIFY(dialog.m_corridorGroup->isHidden());
        QVERIFY(!dialog.m_noRiversHint->isHidden());
        Inputs in;
        QString error;
        QVERIFY2(dialog.collectInputs(&in, &error), qPrintable(error));
        QVERIFY(in.corridorSources.isEmpty());
        // A second mesh area replaces the first.
        QVERIFY(model->setUse(model->rowOf(MeshRecipeModel::kSubcatchments), Use::MeshArea));
        QCOMPARE(model->rows()[model->rowOf(kDomainId)].use, Use::NotUsed);
    }

    /** "Draw size zone on map" asks for a zone of the given size and leaves the panel open. */
    void drawZoneButtonAsksForTheZoneAndStaysOpen()
    {
        const QString dir = makeChannelFixture("draw_zone", channelExampleOptions());
        QVERIFY(!dir.isEmpty());
        auto workspace = std::unique_ptr<OpenSWMMVisWorkspace>(
            OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
        auto window = openChannelFixture(dir, workspace.get());
        QVERIFY(window);
        UnitSystem::setActiveProject(window->unitSystem());
        const auto inactive = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        MeshGenerationDialog dialog(window.get(), nullptr);
        QVERIFY(dialog.m_recipe->setUse(dialog.m_recipe->rowOf(kDomainId),
                                        MeshRecipeModel::Use::MeshArea));
        dialog.m_drawZoneSizeSpin->setValue(1.5);
        dialog.show();
        auto *button = dialog.findChild<QPushButton *>("meshDrawZoneButton");
        QVERIFY(button);
        QSignalSpy asked(&dialog, &MeshGenerationDialog::drawZoneRequested);
        button->click();
        QCOMPARE(asked.size(), 1);
        QCOMPARE(asked.first().first().toDouble(), 1.5); // a metric project
        QVERIFY(dialog.isVisible());
        QCOMPARE(dialog.result(), 0);
        dialog.reject();
    }

    /**
     * The main window's draw-zone step: it creates the "Mesh size zones" layer (size zone role,
     * new polygons sized as asked) and makes it a size zone in the mesh options; a drawn polygon
     * then carries the size, and the dialog reads the layer as a size zone.
     */
    void drawZoneCreatesTheSizeZoneLayer()
    {
        using namespace openswmmvis::feature;
        using Use = MeshRecipeModel::Use;
        const QString dir = makeChannelFixture("draw_zone_layer", channelExampleOptions());
        QVERIFY(!dir.isEmpty());
        QFile::remove(QDir(dir).filePath("channel_burn_boundary.features.gpkg"));
        auto workspace = std::unique_ptr<OpenSWMMVisWorkspace>(
            OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
        auto window = openChannelFixture(dir, workspace.get());
        QVERIFY(window);
        UnitSystem::setActiveProject(window->unitSystem());
        const auto inactive = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        auto main = std::make_unique<SWMMVis>(nullptr);
        // A panel open before the layer exists gets its row, as a size zone.
        MeshGenerationDialog open(window.get(), nullptr);
        const Use domainUse = open.m_recipe->rows()[open.m_recipe->rowOf(kDomainId)].use;
        FeatureLayer *layer = main->beginMeshSizeZoneDrawing(window.get(), 1.5);
        QVERIFY(layer);
        open.useAsSizeZone(layer->layerId());
        QCoreApplication::processEvents(); // the queued refresh after layerAdded
        QCOMPARE(open.m_recipe->rows()[open.m_recipe->rowOf(layer->layerId())].use, Use::SizeZone);
        QCOMPARE(open.m_recipe->rows()[open.m_recipe->rowOf(kDomainId)].use, domainUse);
        open.reject();
        QVERIFY(window->meshGenerationOptions().value("layers").toArray().contains(
            QJsonObject{{"source", layer->layerId()}, {"use", "size_zone"}}));
        int found = 0;
        for (auto *L : window->canvas()->layers())
            if (auto *fl = qobject_cast<FeatureLayer *>(L);
                fl && fl->role() == FeatureLayerRole::SizeZone)
                found += fl == layer;
        QCOMPARE(found, 1);
        QCOMPARE(layer->name(), QStringLiteral("Mesh size zones"));
        QVERIFY(layer->isEditing());
        QCOMPARE(layer->schema().field("max_size")->defaultValue.toDouble(), 1.5);
        QVERIFY(window->meshGenerationOptions().value("layers").toArray().contains(
            QJsonObject{{"source", layer->layerId()}, {"use", "size_zone"}}));
        // A drawn polygon gets the size.
        Ring ring;
        ring.pts << QPointF(20, 20) << QPointF(28, 20) << QPointF(28, 28) << QPointF(20, 28);
        Part part;
        part.exterior = ring;
        FeatureGeometry square(GeometryType::Polygon);
        square.addPart(part);
        const FeatureId id = layer->addFeature(Feature{kInvalidFeatureId, square, {}});
        QVERIFY(id != kInvalidFeatureId);
        Feature back;
        QVERIFY(layer->feature(id, back));
        QCOMPARE(back.attributes.value("max_size").toDouble(), 1.5);
        // A second request reuses the layer.
        main->beginMeshSizeZoneDrawing(window.get(), 0.75);
        int zoneLayers = 0;
        for (auto *L : window->canvas()->layers())
            if (auto *fl = qobject_cast<FeatureLayer *>(L);
                fl && fl->role() == FeatureLayerRole::SizeZone)
                ++zoneLayers;
        QCOMPARE(zoneLayers, 1);
        QCOMPARE(layer->schema().field("max_size")->defaultValue.toDouble(), 0.75);
        // The dialog reads the layer as a size zone of each polygon's own size.
        MeshGenerationDialog dialog(window.get(), nullptr);
        const auto &row = dialog.m_recipe->rows()[dialog.m_recipe->rowOf(layer->layerId())];
        QCOMPARE(row.use, MeshRecipeModel::Use::SizeZone);
        QCOMPARE(row.sizeM, 0.0);
        Inputs in;
        QString error;
        QVERIFY2(dialog.collectInputs(&in, &error), qPrintable(error));
        QCOMPARE(in.sizeZoneLayers.size(), 1);
        QVERIFY(in.sizeZoneLayers[0].path.endsWith(".features.gpkg"));
        dialog.reject();
        main.reset();
    }

    /**
     * The panel docks beside the map: Generate Mesh opens it in the main window's dock, not as a
     * window; Esc and Enter leave it open; a project save stores its settings while it stays
     * open; an applied mesh turns the 2D module on; Close saves and hides the dock.
     */
    void panelDocksBesideTheMap()
    {
        const QString dir = makeChannelFixture("docked_panel", channelExampleOptions());
        QVERIFY(!dir.isEmpty());
        auto workspace = std::unique_ptr<OpenSWMMVisWorkspace>(
            OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
        auto window = openChannelFixture(dir, workspace.get());
        QVERIFY(window);
        UnitSystem::setActiveProject(window->unitSystem());
        const auto inactive = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        auto main = std::make_unique<SWMMVis>(nullptr);
        main->show();
        main->openMeshPanel(window.get());
        auto *dock = main->findChild<QDockWidget *>(QStringLiteral("meshGenerationDock"));
        QVERIFY(dock);
        auto *panel = qobject_cast<MeshGenerationDialog *>(dock->widget());
        QVERIFY(panel);
        QVERIFY(!panel->isWindow());
        QTRY_VERIFY(panel->isVisible());
        // Opening again shows the same panel.
        main->openMeshPanel(window.get());
        QCOMPARE(dock->widget(), panel);
        QTest::keyClick(panel, Qt::Key_Escape);
        QTest::keyClick(panel, Qt::Key_Return);
        QVERIFY(panel->isVisible());
        QVERIFY(!panel->m_watcher);
        // A save takes the panel's current settings (distances are saved in metres).
        panel->m_drawZoneSizeSpin->setValue(2.25);
        emit window->aboutToSave();
        QCOMPARE(window->meshGenerationOptions()
                     .value("controls").toObject().value("meshDrawZoneSizeSpin").toDouble(),
                 panel->drawZoneSizeM());
        // An applied mesh turns the 2D module on.
        const QString key = QStringLiteral("SWMMVis/Project/%1/Module2DEnabled")
                                .arg(window->modelLayer()->modelFilePath());
        QSettings().remove(key);
        emit panel->meshApplied();
        QVERIFY(QSettings().value(key).toBool());
        QSettings().remove(key);
        QVERIFY(dock->grab().save(outputRoot().filePath("docked_panel.png")));
        // Close saves and hides the dock; the panel goes.
        const QPointer<MeshGenerationDialog> gone(panel);
        panel->m_drawZoneSizeSpin->setValue(3.5);
        const double savedM = panel->drawZoneSizeM();
        QVERIFY(QMetaObject::invokeMethod(panel, "onCancelOrReject", Qt::DirectConnection));
        QTRY_VERIFY(!gone);
        QVERIFY(!dock->isVisible());
        QCOMPARE(window->meshGenerationOptions()
                     .value("controls").toObject().value("meshDrawZoneSizeSpin").toDouble(),
                 savedM);
        main.reset();
    }
};

QTEST_MAIN(TestMeshRecipe)
#include "test_meshrecipe.moc"
