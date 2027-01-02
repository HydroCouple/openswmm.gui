/**
 * @file      test_savewarnings.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Save-time engine warnings reach the GUI (embedded-section loss).
 *
 * Engine 7d43a1ff routes the writer's "embedded [REACTION_*] sections are
 * lost from this save" notice into ctx.warnings — but until this round the
 * GUI never read the list after a save, so the loss stayed invisible exactly
 * one repo short of the user. These gates drive SWMMVisProjectWindow::saveAs
 * — the funnel every GUI save path goes through — and assert the delta is
 * captured and the signal fires. They deliberately do NOT call any engine
 * write function themselves: the engine round's lesson is that a gate which
 * bypasses the production caller certifies a behavior users never get.
 *
 * Output lands in ./test_savewarnings_output/ (CLAUDE.md §4.1).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "project/openswmmvisworkspace.h"
#include "project/projectserializer.h"
#include "project/projectsaveoutputs.h"
#include "project/generatedmeshartifacts.h"
#include "project/meshcorridorrecipe.h"
#include "projectsaveoutputstestaccess.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "map/mapcanvas.h"
#include "mesh/inpmeshreader.h"
#include "mesh/inpmeshwriter.h"
#include "mesh/meshcellgeom.h"
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_process_components.h>
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_2d.h>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#ifdef Q_OS_UNIX
#include <sys/resource.h>
#include <csignal>
#endif
#include "swmmvisprojectwindow.h"
#include "swmmvis.h"
#include <QMdiArea>
#include <QMessageBox>
#include <QTimer>

#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QString>
#include <QTest>
#include <QMap>
#include <filesystem>

namespace
{

/** @brief Create the retained save-test evidence directory.
 * @return SWMMVIS_SAVE_TEST_OUTPUT, or test_savewarnings_output when unset, made absolute: the
 * window reports its model path absolute (SWMMModelLayer::modelFilePath()), and a relative
 * symlink target would resolve from the link's own folder. Directory creation is attempted
 * without checking its result. */
QString outDir()
{
    const QString path = QDir(qEnvironmentVariable("SWMMVIS_SAVE_TEST_OUTPUT",
                                                   QStringLiteral("test_savewarnings_output")))
                             .absolutePath();
    QDir().mkpath(path);
    return path;
}

/*! Minimal valid deck with an EMBEDDED reaction system (no external .rxn):
 *  the configuration the engine writer drops on save. A reactions config is
 *  rejected without at least one species, so the block carries one — species
 *  `A`, chosen not to collide with the TSS pollutant (its own open error). */
/** @brief Truncate a fixture file and emit a small CFS dynamic-wave network.
 * @param[in] path Output deck path; its parent directory must already exist.
 * @param[in] withEmbedded Append embedded RK5 reaction options and one bulk species when true.
 * @return False when opening the file fails; true after streaming the deck. Stream and flush errors are not checked. */
bool writeDeck(const QString &path, bool withEmbedded)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return false;
    QTextStream ts(&f);
    ts << "[TITLE]\nsave-warning gate deck\n\n"
       << "[OPTIONS]\n"
       << "FLOW_UNITS           CFS\nFLOW_ROUTING         DYNWAVE\n"
       << "START_DATE           01/01/2026\nSTART_TIME           00:00:00\n"
       << "END_DATE             01/01/2026\nEND_TIME             00:30:00\n"
       << "ROUTING_STEP         5\nREPORT_STEP          00:05:00\n\n"
       << "[JUNCTIONS]\nJ0     10.0 10 0.5 0 0\n\n"
       << "[OUTFALLS]\nOUT 7.0 FREE  NO\n\n"
       << "[CONDUITS]\nC1 J0 OUT 400 0.013 0 0 0\n\n"
       << "[XSECTIONS]\nC1 CIRCULAR 1.5 0 0 0\n\n"
       << "[POLLUTANTS]\nTSS MG/L 0.0 0.0 0.0 0.0 NO * 0.0 0.0 0.0\n\n";
    if (withEmbedded)
        ts << "[REACTION_OPTIONS]\nSOLVER RK5\n\n"
           << "[REACTION_SPECIES]\nBULK A MG\n\n";
    ts << "[REPORT]\nINPUT NO\n";
    return true;
}

/*! Window on \p deckPath, model loaded; nullptr + \p why on failure. */
/** @brief Allocate a workspace and synchronously load a project window for save tests.
 * @param[in] deckPath Input deck to load; associated production loading may open sidecar resources.
 * @param[out] why Required writable error string, assigned on workspace or load failure; unchanged on success.
 * @return Newly allocated, parentless window on success, or nullptr on failure. The caller must arrange window deletion; this helper does not explicitly destroy a workspace or a window whose load failed. */
SWMMVisProjectWindow *openWindow(const QString &deckPath, QString *why)
{
    auto *workspace = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
    if (!workspace) {
        *why = QStringLiteral("workspace null");
        return nullptr;
    }
    auto *window = new SWMMVisProjectWindow(workspace, deckPath, nullptr);
    QList<QString> warnings, errors;
    if (!window->loadModel(warnings, errors)) {
        *why = QStringLiteral("loadModel failed: %1").arg(errors.join(QLatin1String("; ")));
        return nullptr;
    }
    return window;
}

} // namespace

class TestSaveWarnings : public QObject
{
    Q_OBJECT
private slots:
    /** @brief Empty the default output folder; fixtures and save targets refuse a previous run's files.
     * Child runs (the *_CHILD switches) share the parent's folder, and a folder named by
     * SWMMVIS_SAVE_TEST_OUTPUT belongs to the caller; both are kept. */
    void initTestCase()
    {
        for (const char *child :
             {"SWMMVIS_ENGINE_SHORT_WRITE_CHILD", "SWMMVIS_MESH_SHORT_WRITE_CHILD",
              "SWMMVIS_MESH_BOUNDARY_FAILURE_CHILD", "SWMMVIS_SHORT_WRITE_CHILD"})
            if (qEnvironmentVariableIsSet(child))
                return;
        if (!qEnvironmentVariableIsSet("SWMMVIS_SAVE_TEST_OUTPUT"))
            QVERIFY(QDir(outDir()).removeRecursively());
    }

    /** @brief Register centerline and bank-pair recipes with direct, dependency, settings, and symbolic-link destination collisions. */
    void corridorRecipeProtectsSources_data()
    {
        QTest::addColumn<QString>("scenario");
        QTest::addColumn<bool>("bankPair");
        for (bool banks : {false, true})
            for (const char *name : {"datasource", "dependency", "settings", "symlink"})
                QTest::newRow(qPrintable(QString(banks ? "banks-" : "centerline-") + name))
                    << QString::fromLatin1(name) << banks;
    }
    /** @brief Verify recipe source protection rejects Save As without changing any captured input or destination bytes.
     * Uses the current scenario and bankPair rows, checks a diagnostic and retained dirty state, and keeps the recipe's referenced source/dependency files as evidence. */
    void corridorRecipeProtectsSources()
    {
        QFETCH(QString, scenario);
        QFETCH(bool, bankPair);
        const QString dir = QDir(outDir()).absoluteFilePath(QString("corridor-protection-") +
                                                            QTest::currentDataTag());
        QVERIFY(QDir().mkpath(dir));
        const QString model = dir + "/source.inp", target = dir + "/saved.inp";
        const QString dependency =
            scenario == "settings" ? dir + "/saved.oswp" : dir + "/roads.gpkg";
        auto write = [](const QString &path, const QByteArray &bytes) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        auto bytes = [](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        QFile::remove(target);
        QVERIFY(writeDeck(model, false));
        QVERIFY(write(dependency, "corridor source sentinel"));
        if (scenario == "symlink")
            QVERIFY(QFile::link(dependency, target));
        else
            QVERIFY(write(target, "destination sentinel"));
        mesh::CorridorSource recipe;
        recipe.path = scenario == "datasource" ? target : dependency;
        recipe.layerName = "centerlines";
        recipe.featureIds = {7};
        recipe.bankPair = bankPair;
        if (bankPair)
            recipe.featureIds.append(8);
        if (scenario == "dependency")
            recipe.sourceFiles = {target};
        QString error;
        std::unique_ptr<SWMMVisProjectWindow> window(openWindow(model, &error));
        QVERIFY2(window, qPrintable(error));
        window->setCorridorSources({recipe});
        const QByteArray modelBefore = bytes(model), targetBefore = bytes(target),
                         sourceBefore = bytes(dependency);
        QVERIFY2(!window->saveAs(target, &error),
                 "Save must never replace a corridor datasource or dependency");
        QVERIFY(!error.isEmpty());
        QCOMPARE(bytes(model), modelBefore);
        QCOMPARE(bytes(target), targetBefore);
        QCOMPARE(bytes(dependency), sourceBefore);
        QVERIFY(window->hasChanges());
    }

    /** @brief Register single-centerline and paired-bank corridor recipe round trips. */
    void corridorRecipeSaveRoundTripAndMalformedLoad_data()
    {
        QTest::addColumn<bool>("bankPair");
        QTest::newRow("centerline") << false;
        QTest::newRow("bank-pair") << true;
    }

    /** @brief Verify recipe persistence preserves 64-bit feature IDs and original source paths across Save As.
     * Also checks malformed sidecars fail without applying notes, a load error blocks saving until a valid sidecar is applied, and an invalid draft recipe leaves saved model bytes unchanged. */
    void corridorRecipeSaveRoundTripAndMalformedLoad()
    {
        QFETCH(bool, bankPair);
        const QString dir = QDir(outDir()).absoluteFilePath(QString("corridor-roundtrip-") +
                                                            QTest::currentDataTag());
        QVERIFY(QDir().mkpath(dir + "/moved"));
        const QString model = dir + "/source.inp", target = dir + "/saved.inp";
        const QString settings = ProjectSerializer::sidecarPathFor(target);
        QVERIFY(writeDeck(model, false));
        QString error;
        std::unique_ptr<SWMMVisProjectWindow> window(openWindow(model, &error));
        QVERIFY2(window, qPrintable(error));
        mesh::CorridorSource source;
        source.path = dir + "/roads.gpkg"; // unavailable sources remain part of the saved recipe
        source.layerName = "centerlines";
        source.featureIds = {9007199254740993LL};
        source.bankPair = bankPair;
        if (bankPair)
            source.featureIds.append(9007199254740995LL);
        source.sourceFiles = {dir + "/roads.prj"};
        source.meshCRSWkt = "mesh CRS";
        window->setCorridorSources({source});
        QVERIFY2(window->saveAs(target, &error), qPrintable(error));
        std::unique_ptr<SWMMVisProjectWindow> restored(openWindow(target, &error));
        QVERIFY2(restored, qPrintable(error));
        QVERIFY2(ProjectSerializer::applyFromFile(settings, restored.get(), &error),
                 qPrintable(error));
        QCOMPARE(restored->corridorSources().size(), 1);
        QCOMPARE(restored->corridorSources().first().featureIds, source.featureIds);
        QCOMPARE(restored->corridorSources().first().bankPair, bankPair);
        QCOMPARE(restored->corridorSources().first().path, source.path);
        QCOMPARE(restored->corridorSources().first().sourceFiles, source.sourceFiles);
        const QString moved = dir + "/moved/saved.inp";
        QVERIFY2(restored->saveAs(moved, &error), qPrintable(error));
        QVERIFY2(ProjectSerializer::applyFromFile(ProjectSerializer::sidecarPathFor(moved),
                                                  restored.get(), &error),
                 qPrintable(error));
        QCOMPARE(restored->corridorSources().first().path, source.path);
        QCOMPARE(restored->corridorSources().first().sourceFiles, source.sourceFiles);

        restored->setNotesHtml("keep working notes");
        QJsonObject invalid;
        QVERIFY(MeshCorridorRecipe::encode({source}, settings, &invalid, &error));
        invalid["version"] = 3;
        const QJsonObject root{
            {"schemaVersion", 5},
            {"sessions",
             QJsonArray{QJsonObject{{"meshCorridors", invalid}, {"notesHtml", "must not apply"}}}}};
        QFile file(dir + "/invalid.oswp");
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray payload = QJsonDocument(root).toJson();
        QCOMPARE(file.write(payload), qint64(payload.size()));
        file.close();
        QVERIFY(!ProjectSerializer::applyFromFile(file.fileName(), restored.get(), &error));
        QVERIFY(error.contains("corridor"));
        QCOMPARE(restored->notesHtml(), QString("keep working notes"));
        QCOMPARE(restored->corridorSources().first().featureIds, source.featureIds);
        QVERIFY(!restored->corridorRecipeLoadError().isEmpty());
        restored->setCorridorSources({source});
        QVERIFY(!restored->corridorRecipeLoadError()
                     .isEmpty()); // a draft assignment cannot erase the load failure
        QVERIFY(!restored->saveAs(moved, &error));
        QVERIFY(error.contains("corridor"));
        QVERIFY(!ProjectSerializer::saveToFile(ProjectSerializer::sidecarPathFor(moved),
                                               restored.get(), &error));
        QVERIFY2(ProjectSerializer::applyFromFile(ProjectSerializer::sidecarPathFor(moved),
                                                  restored.get(), &error),
                 qPrintable(error));
        QVERIFY(restored->corridorRecipeLoadError().isEmpty());
        QVERIFY2(restored->saveAs(moved, &error), qPrintable(error));

        auto bad = source;
        bad.featureIds.clear();
        restored->setCorridorSources({bad});
        QFile before(moved);
        QVERIFY(before.open(QIODevice::ReadOnly));
        const auto modelBefore = before.readAll();
        before.close();
        QVERIFY(!restored->saveAs(moved, &error));
        QVERIFY(error.contains("corridor"));
        QVERIFY(before.open(QIODevice::ReadOnly));
        QCOMPARE(before.readAll(), modelBefore);
    }

    /** @brief Register eight generated-artifact publication, external-edit, protected-input, discard, and ownership scenarios. */
    void generatedArtifactsSave_data()
    {
        QTest::addColumn<int>("scenario");
        QTest::newRow("new-destinations") << 0;
        QTest::newRow("existing-destinations") << 1;
        QTest::newRow("outside-edit") << 2;
        QTest::newRow("payload-edit") << 3;
        QTest::newRow("source-alias") << 4;
        QTest::newRow("discard") << 5;
        QTest::newRow("save-inside-owned-directory") << 6;
        QTest::newRow("companion-appeared") << 7;
    }

    /** @brief Verify generated DEM/report jobs publish only with a successful project save and are discarded with their owning layer.
     * Exercises existing destinations, changed final or staged bytes, unexpected companions, protected inputs and job-directory destinations. Failed staging retains edits and the job for retry; successful save clears the job and dirty flags while preserving source inputs. */
    void generatedArtifactsSave()
    {
        QFETCH(int, scenario);
        const QString dir = QDir(outDir()).absoluteFilePath(
            QString("generated-artifacts-%1").arg(QTest::currentDataTag()));
        QVERIFY(QDir().mkpath(dir));
        const QString source = dir + "/source.inp";
        QString target = dir + "/saved.inp";
        const QString dem = dir + "/terrain/burned.tif";
        const QString report = dir + "/terrain/burned.csv";
        const QString sourceDem = dir + "/original.tif";
        auto write = [](const QString &path, const QByteArray &data) {
            QDir().mkpath(QFileInfo(path).absolutePath());
            QFile f(path);
            return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
        };
        auto bytes = [](const QString &path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        QFile::remove(dem);
        QFile::remove(report);
        QFile::remove(target);
        QVERIFY(writeDeck(source, false));
        QVERIFY(write(sourceDem, "original source raster"));
        if (scenario == 1 || scenario == 2) {
            QVERIFY(write(dem, "previous burned raster"));
            QVERIFY(write(report, "previous report"));
        }
        const auto sourceBefore = bytes(source), demBefore = bytes(dem),
                   reportBefore = bytes(report);
        QString err;
        auto pending = GeneratedMeshArtifacts::create(source, &err);
        QVERIFY2(pending, qPrintable(err));
        pending->protectInput(sourceDem);
        QFile::remove(dem + ".aux.xml");
        QVERIFY(pending->requireAbsent(dem + ".aux.xml", &err));
        const QString stagedDem =
            pending->reserve(scenario == 4 ? sourceDem : dem, "burned.tif", &err);
        const QString stagedReport = pending->reserve(report, "report.csv", &err);
        QVERIFY2(!stagedDem.isEmpty() && !stagedReport.isEmpty(), qPrintable(err));
        QVERIFY(write(stagedDem, "new burned raster"));
        QVERIFY(write(stagedReport, "new report"));
        QVERIFY2(pending->seal(&err), qPrintable(err));
        const QString jobDir = pending->directoryPath();
        if (scenario == 6)
            target = jobDir + "/saved.inp";
        auto *w = openWindow(source, &err);
        QVERIFY2(w, qPrintable(err));
        mesh::MeshResult mesh;
        mesh.ok = true;
        mesh.vertices = {{QPointF(0, 0), 10}, {QPointF(10, 0), 10}, {QPointF(0, 10), 10}};
        mesh.triangles = {{0, 1, 2}};
        auto *layer = new SWMM2DMeshLayer(mesh, source);
        layer->setExternalMesh(false);
        layer->setActiveMesh(true);
        layer->setOwnsGeneratedTopology(true);
        layer->setGeneratedArtifacts(pending);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer);
        w->setHasChanges(true);
        pending.reset();
        QVERIFY(QFileInfo::exists(jobDir));
        if (scenario == 5) {
            delete w;
            QVERIFY(!QFileInfo::exists(jobDir));
            QCOMPARE(bytes(source), sourceBefore);
            QCOMPARE(bytes(dem), demBefore);
            QCOMPARE(bytes(report), reportBefore);
            return;
        }
        if (scenario == 2)
            QVERIFY(write(dem, "outside edit"));
        if (scenario == 3)
            QVERIFY(write(stagedDem, "changed pending raster"));
        if (scenario == 7)
            QVERIFY(write(dem + ".aux.xml", "outside metadata"));
        if (scenario >= 2) {
            QVERIFY2(!w->saveAs(target, &err),
                     "Changed or aliased generated artifacts must stop Save");
            QVERIFY2(err.contains(scenario == 2   ? "since generation"
                                  : scenario == 3 ? "Pending generated"
                                  : scenario == 7 ? "companion appeared"
                                                  : "protected"),
                     qPrintable(err));
            QVERIFY(w->hasChanges());
            QVERIFY(layer->hasUnsavedMeshEdits());
            QVERIFY(layer->generatedArtifacts());
            QVERIFY(QFileInfo::exists(jobDir));
            QVERIFY(!QFileInfo::exists(target));
            QCOMPARE(bytes(source), sourceBefore);
            QCOMPARE(bytes(sourceDem), QByteArray("original source raster"));
            QCOMPARE(bytes(dem), scenario == 2 ? QByteArray("outside edit") : demBefore);
            QCOMPARE(bytes(report), reportBefore);
            delete w;
            QVERIFY(!QFileInfo::exists(jobDir));
            return;
        }
        // Fail after pending artifacts exist, retain them, then retry Save.
        const QString blocked = dir + "/blocked.inp";
        QVERIFY(QDir().mkpath(blocked));
        QVERIFY(!w->saveAs(blocked, &err));
        QVERIFY(layer->generatedArtifacts());
        QVERIFY(QFileInfo::exists(jobDir));
        QCOMPARE(bytes(dem), demBefore);
        QCOMPARE(bytes(report), reportBefore);
        QVERIFY2(w->saveAs(target, &err), qPrintable(err));
        QCOMPARE(bytes(dem), QByteArray("new burned raster"));
        QCOMPARE(bytes(report), QByteArray("new report"));
        QVERIFY(!layer->generatedArtifacts());
        QVERIFY(!QFileInfo::exists(jobDir));
        QVERIFY(!w->hasChanges());
        QVERIFY(!layer->hasUnsavedMeshEdits());
        QCOMPARE(bytes(source), sourceBefore);
        QCOMPARE(bytes(sourceDem), QByteArray("original source raster"));
        QVERIFY2(w->saveAs(target, &err), qPrintable(err));
        QCOMPARE(bytes(dem), QByteArray("new burned raster"));
        auto *reopened = openWindow(target, &err);
        QVERIFY2(reopened, qPrintable(err));
        delete reopened;
        delete w;
    }

    /** @brief Register inline/external generated meshes replacing absent, equal-count, or changed-count topology. */
    void generatedTopologySave_data()
    {
        QTest::addColumn<bool>("external");
        QTest::addColumn<int>("scenario");
        for (bool external : {false, true})
            for (int scenario : {0, 1, 2})
                QTest::newRow(qPrintable(
                    QString("%1-%2").arg(external ? "external" : "inline").arg(scenario)))
                    << external << scenario;
    }

    /** @brief Verify generated topology survives failed staging and two successful saves without mutating the old live engine topology.
     * Reads back coordinates, elevations, roughness and vertex/cell coupling, reopens each saved project, preserves the source model, and retains generated-topology ownership after saving because the live engine is not reloaded. */
    void generatedTopologySave()
    {
        QFETCH(bool, external);
        QFETCH(int, scenario);
        const QString dir =
            QDir(outDir()).absoluteFilePath(QString("generated-%1").arg(QTest::currentDataTag()));
        QVERIFY(QDir().mkpath(dir));
        const QString source = dir + "/source.inp";
        const QString target = dir + "/saved.inp";
        const QString meshPath = dir + "/generated.2dm";
        QFile::remove(meshPath);
        QFile::remove(target);
        QFile::remove(ProjectSerializer::sidecarPathFor(target));
        QVERIFY(writeDeck(source, false));
        mesh::MeshResult oldMesh;
        oldMesh.ok = true;
        oldMesh.vertices = {{QPointF(0, 0), 10}, {QPointF(10, 0), 10}, {QPointF(0, 10), 10}};
        oldMesh.triangles = {{0, 1, 2}};
        QString err;
        if (scenario != 0) {
            if (external)
                QVERIFY(
                    mesh::InpMeshWriter::writeExternal(source, meshPath, oldMesh, {}, .035, &err));
            else
                QVERIFY(mesh::InpMeshWriter::writeInline(source, oldMesh, {}, .035, &err));
        }
        auto bytes = [](const QString &path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        const auto originalSource = bytes(source);
        const auto originalMesh = bytes(meshPath);
        auto *w = openWindow(source, &err);
        QVERIFY2(w, qPrintable(err));
        double engineZBefore = 0;
        if (scenario != 0) {
            double x, y;
            QCOMPARE(swmm_2d_vertex_get_xyz(w->modelLayer()->engine(), 0, &x, &y, &engineZBefore),
                     0);
        }
        auto generated = oldMesh;
        for (auto &v : generated.vertices) {
            v.xy += QPointF(100, 200);
            v.z = 25;
        }
        if (scenario != 1) {
            generated.vertices.append({QPointF(110, 210), 25});
            generated.triangles = {{0, 1, 3}, {0, 3, 2}};
        }
        generated.vertices[0].coupledNode = "J0";
        generated.cellCouplings.append({0, "J0", .7, 3.0});
        generated.triangles[0].mannings = .067;
        auto *layer = new SWMM2DMeshLayer(generated, external ? meshPath : source);
        layer->setExternalMesh(external);
        layer->setMeshUnitsSI(true);
        layer->setActiveMesh(true);
        layer->setOwnsGeneratedTopology(true);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer);
        w->setHasChanges(true);
        QCOMPARE(bytes(source), originalSource);
        QCOMPARE(bytes(meshPath), originalMesh);
        // Force a preparation failure. The pending geometry remains available
        // for an ordinary retry and no current saved resource is published.
        const QString blocked = dir + "/blocked.inp";
        QVERIFY(QDir().mkpath(blocked));
        QVERIFY(!w->saveAs(blocked, &err));
        QVERIFY(w->hasChanges());
        QVERIFY(layer->hasUnsavedMeshEdits());
        QVERIFY(layer->ownsGeneratedTopology());
        QCOMPARE(bytes(source), originalSource);
        QCOMPARE(bytes(meshPath), originalMesh);
        for (int repeat = 0; repeat < 2; ++repeat) {
            QVERIFY2(w->saveAs(target, &err), qPrintable(err));
            QVERIFY(!w->hasChanges());
            QVERIFY(!layer->hasUnsavedMeshEdits());
            QVERIFY(layer->ownsGeneratedTopology()); // live engine has not been reloaded
            if (!external)
                QCOMPARE(layer->sourcePath(), target);
            const auto back = mesh::InpMeshReader::read(external ? meshPath : target);
            QVERIFY2(back.hasMesh, qPrintable(back.errorMsg));
            QCOMPARE(back.mesh.vertices.size(), generated.vertices.size());
            QCOMPARE(back.mesh.triangles.size(), generated.triangles.size());
            QCOMPARE(back.mesh.vertices[0].xy, generated.vertices[0].xy);
            QCOMPARE(back.mesh.vertices[0].z, 25.0);
            QCOMPARE(back.mesh.triangles[0].mannings, .067);
            QCOMPARE(back.mesh.vertices[0].coupledNode, QString("J0"));
            QCOMPARE(back.mesh.cellCouplings.size(), 1);
            QCOMPARE(back.mesh.cellCouplings[0].cd, .7);
            auto *reopened = openWindow(target, &err);
            QVERIFY2(reopened, qPrintable(err));
            reopened->deleteLater();
        }
        QCOMPARE(bytes(source), originalSource);
        if (scenario != 0) {
            double x, y, z;
            QCOMPARE(swmm_2d_vertex_get_xyz(w->modelLayer()->engine(), 0, &x, &y, &z), 0);
            // Old live engine values must not be overwritten by unrelated
            // generated vertex indices, including the equal-count case.
            QCOMPARE(z, engineZBefore);
        }
        w->deleteLater();
    }
    /** @brief Register inline and external generated meshes with existing cell-indexed initial quality. */
    void generatedTopologyRejectsIndexedQuality_data()
    {
        QTest::addColumn<bool>("external");
        QTest::newRow("inline") << false;
        QTest::newRow("external") << true;
    }

    /** @brief Verify unrelated generated cells cannot inherit existing cell-indexed quality during Save.
     * Checks the named quality-section error, unchanged source/mesh bytes and pending edits, then destroys the preview and confirms discard did not modify either file. */
    void generatedTopologyRejectsIndexedQuality()
    {
        QFETCH(bool, external);
        const QString dir = QDir(outDir()).absoluteFilePath(
            QString("generated-quality-%1").arg(QTest::currentDataTag()));
        QVERIFY(QDir().mkpath(dir));
        const QString source = dir + "/source.inp";
        const QString meshPath = dir + "/mesh.2dm";
        QVERIFY(writeDeck(source, false));
        mesh::MeshResult mesh;
        mesh.ok = true;
        mesh.vertices = {{QPointF(0, 0), 10}, {QPointF(10, 0), 10}, {QPointF(0, 10), 10}};
        mesh.triangles = {{0, 1, 2}};
        QString err;
        if (external)
            QVERIFY(mesh::InpMeshWriter::writeExternal(source, meshPath, mesh, {}, .035, &err));
        else
            QVERIFY(mesh::InpMeshWriter::writeInline(source, mesh, {}, .035, &err));
        QFile f(source);
        QVERIFY(f.open(QIODevice::Append));
        f.write("\n[2D_INITIAL_QUALITY]\nCELL 1 TSS 2.0\n");
        f.close();
        auto bytes = [](const QString &path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        const auto sourceBefore = bytes(source), meshBefore = bytes(meshPath);
        auto *w = openWindow(source, &err);
        QVERIFY2(w, qPrintable(err));
        for (auto &v : mesh.vertices)
            v.xy += QPointF(200, 200);
        auto *layer = new SWMM2DMeshLayer(mesh, external ? meshPath : source);
        layer->setExternalMesh(external);
        layer->setActiveMesh(true);
        layer->setOwnsGeneratedTopology(true);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer);
        w->setHasChanges(true);
        QVERIFY2(!w->saveAs(source, &err),
                 "Old cell quality must not transfer to unrelated generated cells");
        QVERIFY2(err.contains("2D_INITIAL_QUALITY"), qPrintable(err));
        QCOMPARE(bytes(source), sourceBefore);
        QCOMPARE(bytes(meshPath), meshBefore);
        QVERIFY(w->hasChanges());
        QVERIFY(layer->hasUnsavedMeshEdits());
        // Discard the working preview without an explicit save.
        delete w;
        QCOMPARE(bytes(source), sourceBefore);
        QCOMPARE(bytes(meshPath), meshBefore);
    }

    /** @brief Register inline/external precision fixtures for metric projects, US feet meshes and SI meshes in US projects. */
    void meshSave_preservesNumericPrecision_data()
    {
        QTest::addColumn<bool>("external");
        QTest::addColumn<bool>("usProject");
        QTest::addColumn<bool>("siMesh");
        for (bool external : {false, true}) {
            const QString prefix = external ? "external-" : "inline-";
            QTest::newRow(qPrintable(prefix + "metric")) << external << false << true;
            QTest::newRow(qPrintable(prefix + "feet")) << external << true << false;
            QTest::newRow(qPrintable(prefix + "si-mesh-us-project")) << external << true << true;
        }
    }

    /** @brief Verify two saves exactly round-trip narrow-cell coordinates and small mesh/coupling/boundary attributes.
     * Uses mesh-declared meters or feet and checks engine initialization converts US feet to meters with 0.3048. The engine is opened and initialized to distinguish nearby vertices; this deliberately extreme geometry is not hydraulically simulated. */
    void meshSave_preservesNumericPrecision()
    {
        QFETCH(bool, external);
        QFETCH(bool, usProject);
        QFETCH(bool, siMesh);
        const QString dir = outDir() + QStringLiteral("/precision_%1").arg(QTest::currentDataTag());
        QVERIFY(QDir().mkpath(dir));
        const QString source = dir + "/source.inp";
        const QString target = dir + "/saved.inp";
        const QString meshPath = external ? dir + "/mesh.2dm" : source;
        QVERIFY(writeDeck(source, false));
        if (!usProject) {
            QFile file(source);
            QVERIFY(file.open(QIODevice::ReadOnly));
            auto bytes = file.readAll();
            file.close();
            bytes.replace("FLOW_UNITS           CFS", "FLOW_UNITS           CMS");
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(bytes);
        }
        mesh::MeshResult initial;
        initial.ok = true;
        initial.vertices = {{QPointF(0, 0), 10},  {QPointF(10, 0), 10},  {QPointF(20, 0), 10},
                            {QPointF(0, 10), 10}, {QPointF(10, 10), 10}, {QPointF(20, 10), 10}};
        initial.triangles = {{0, 1, 4}, {0, 4, 3}, {1, 2, 5, 4}};
        mesh::InpMeshWriter::UnitInfo units;
        units.linearUnitName = siMesh ? "SI (m)" : "feet";
        QString err;
        if (external)
            QVERIFY(mesh::InpMeshWriter::writeExternal(source, meshPath, initial, {}, 0.035, &err,
                                                       units));
        else
            QVERIFY(mesh::InpMeshWriter::writeInline(source, initial, {}, 0.035, &err, units));
        auto *w = openWindow(source, &err);
        QVERIFY2(w, qPrintable(err));
        auto edited = initial;
        for (auto &v : edited.vertices)
            v.xy += QPointF(1000000.123456789, 4500000.123456789);
        const double rightX = edited.vertices[1].xy.x() + 0.0000001;
        edited.vertices[2].xy.setX(rightX);
        edited.vertices[5].xy.setX(rightX);
        edited.vertices[0].z = 10.123456789012345;
        edited.triangles[2].mannings = 0.000012345678901234567;
        edited.triangles[2].initDepth = 0.000012345678901234567;
        edited.vertices[0].coupledNode = "J0";
        edited.vertices[0].couplingCd = 0.6543210987654321;
        edited.vertices[0].couplingArea = 2.123456789012345;
        edited.cellCouplings.append({2, "J0", 0.6123456789012345, 1.123456789012345});
        auto *layer = new SWMM2DMeshLayer(edited, meshPath);
        layer->setExternalMesh(external);
        layer->setMeshUnitsSI(siMesh);
        layer->setActiveMesh(true);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer);
        auto &bc = layer->edgeBCsMutable()[mesh::edgeSlot(2, 3)];
        bc.type = mesh::MeshBCTypes::Type::SpecifiedFlowConst;
        bc.flow = -0.12345678901234567;
        bc.conveyance = std::nextafter(1.0, 0.0);
        w->setHasChanges(true);
        for (int repeat = 0; repeat < 2; ++repeat) {
            QVERIFY2(w->saveAs(target, &err), qPrintable(err));
            QVERIFY(!w->hasChanges());
            QVERIFY(!layer->hasUnsavedMeshEdits());
            const auto back = mesh::InpMeshReader::read(external ? meshPath : target);
            QVERIFY2(back.hasMesh, qPrintable(back.errorMsg));
            for (int i = 0; i < edited.vertices.size(); ++i) {
                QVERIFY(back.mesh.vertices[i].xy.x() == edited.vertices[i].xy.x());
                QVERIFY(back.mesh.vertices[i].xy.y() == edited.vertices[i].xy.y());
                QVERIFY(back.mesh.vertices[i].z == edited.vertices[i].z);
            }
            QVERIFY(back.mesh.vertices[2].xy.x() > back.mesh.vertices[1].xy.x());
            QVERIFY(back.mesh.triangles[2].mannings == edited.triangles[2].mannings);
            QVERIFY(back.mesh.triangles[2].initDepth == edited.triangles[2].initDepth);
            QVERIFY(back.mesh.vertices[0].couplingCd == edited.vertices[0].couplingCd);
            QVERIFY(back.mesh.vertices[0].couplingArea == edited.vertices[0].couplingArea);
            QCOMPARE(back.mesh.cellCouplings.size(), 1);
            QVERIFY(back.mesh.cellCouplings[0].cd == edited.cellCouplings[0].cd);
            QVERIFY(back.mesh.cellCouplings[0].area == edited.cellCouplings[0].area);
            QVERIFY(back.edgeBCs[mesh::edgeSlot(2, 3)].flow == bc.flow);
            QVERIFY(back.edgeBCs[mesh::edgeSlot(2, 3)].conveyance == bc.conveyance);
            QCOMPARE(mesh::unitsHeaderIsSI(back.unitsHeader), siMesh);
        }
        // Verify the real engine reads distinct vertices from the saved model.
        // This checks parse/unit initialization, not a hydraulic run on this
        // deliberately extreme narrow-cell serialization fixture.
        SWMM_Engine check = swmm_engine_create();
        QVERIFY(check);
        QCOMPARE(swmm_engine_open(check, target.toUtf8().constData(),
                                  (dir + "/reopen.rpt").toUtf8().constData(),
                                  (dir + "/reopen.out").toUtf8().constData(), nullptr),
                 0);
        QCOMPARE(swmm_engine_initialize(check), 0);
        double x1, x2, y, z;
        QCOMPARE(swmm_2d_vertex_get_xyz(check, 1, &x1, &y, &z), 0);
        QCOMPARE(swmm_2d_vertex_get_xyz(check, 2, &x2, &y, &z), 0);
        QVERIFY(x2 > x1);
        QCOMPARE(x2, rightX * ((usProject && !siMesh) ? 0.3048 : 1.0));
        swmm_engine_destroy(check);
        w->deleteLater();
    }

    /** @brief Register eighteen model/settings/active-or-inactive mesh ownership collisions, including hard links and directory aliases. */
    void savePathCollision_preservesFiles_data()
    {
        QTest::addColumn<int>("collision");
        const char *names[] = {"model-is-mesh",
                               "settings-is-mesh",
                               "model-symlink-mesh",
                               "model-hardlink-mesh",
                               "settings-symlink-mesh",
                               "settings-hardlink-mesh",
                               "settings-symlink-model",
                               "settings-hardlink-model",
                               "model-is-inactive-mesh",
                               "model-symlink-inactive-mesh",
                               "model-hardlink-inactive-mesh",
                               "settings-is-inactive-mesh",
                               "mesh-hardlink-source-model",
                               "settings-symlink-source-model",
                               "model-symlink-source-settings",
                               "mesh-hardlink-source-settings",
                               "model-through-directory-symlink",
                               "model-is-own-settings"};
        for (int i = 0; i < int(std::size(names)); ++i)
            QTest::newRow(names[i]) << i;
    }

    /** @brief Verify conflicting save roles fail before file bytes, engine elevation, model path or completion signals change.
     * Retains dirty mesh edits, then repairs ownership with independent mesh and model paths and confirms the pending elevation saves. Link creation is required by the selected filesystem scenario. */
    void savePathCollision_preservesFiles()
    {
        QFETCH(int, collision);
        const QString dir = outDir() + QStringLiteral("/collision_%1").arg(QTest::currentDataTag());
        QVERIFY(QDir().mkpath(dir));
        const QString source = dir + "/source.inp";
        QString target = dir + "/saved.inp";
        QString meshPath = dir + "/active.2dm";
        QString inactivePath;
        const QString sourceSettings = ProjectSerializer::sidecarPathFor(source);
        QString targetSettings = ProjectSerializer::sidecarPathFor(target);
        // Re-running keeps evidence directories but recreates this test's
        // owned links before writing fixtures, never following stale aliases.
        for (const auto &name : {"source.inp", "source.oswp", "saved.inp", "saved.oswp",
                                 "active.2dm", "inactive.2dm", "alias"})
            QFile::remove(dir + "/" + name);
        QVERIFY(writeDeck(source, false));
        mesh::MeshResult mesh;
        mesh.ok = true;
        mesh.vertices = {{QPointF(0, 0), 10}, {QPointF(20, 0), 10}, {QPointF(0, 20), 10}};
        mesh.triangles = {{0, 1, 2}};
        QString err;
        QVERIFY(mesh::InpMeshWriter::writeInline(source, mesh, {}, 0.035, &err));
        const auto write = [](const QString &path, const QByteArray &bytes) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        const auto read = [](const QString &path) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
                return QByteArray();
            return file.readAll();
        };
        const auto fsPath = [](const QString &p) {
            return std::filesystem::u8path(p.toUtf8().constData());
        };
        const auto link = [&](const QString &from, const QString &to, bool hard = false) {
            QFile::remove(to);
            std::error_code ec;
            if (hard)
                std::filesystem::create_hard_link(fsPath(from), fsPath(to), ec);
            else
                std::filesystem::create_symlink(fsPath(from), fsPath(to), ec);
            return !ec;
        };
        const QByteArray meshBytes = mesh::InpMeshWriter::buildSectionText(mesh, {}).toUtf8();
        QVERIFY(write(meshPath, meshBytes));
        QVERIFY(write(sourceSettings, "{\"notesHtml\":\"original settings\"}\n"));
        QVERIFY(write(target, ";; original target\n"));
        QVERIFY(write(targetSettings, "{\"notesHtml\":\"previous target settings\"}\n"));
        if (collision == 0) {
            meshPath = target;
            QVERIFY(write(meshPath, meshBytes));
        }
        if (collision == 1) {
            meshPath = targetSettings;
            QVERIFY(write(meshPath, meshBytes));
        }
        if (collision == 2 || collision == 3)
            QVERIFY(link(meshPath, target, collision == 3));
        if (collision == 4 || collision == 5)
            QVERIFY(link(meshPath, targetSettings, collision == 5));
        if (collision == 6 || collision == 7)
            QVERIFY(link(target, targetSettings, collision == 7));
        if (collision >= 8 && collision <= 11) {
            inactivePath = dir + "/inactive.2dm";
            QVERIFY(write(inactivePath, meshBytes));
            if (collision == 8) {
                inactivePath = target;
                QVERIFY(write(inactivePath, meshBytes));
            }
            if (collision == 9)
                QVERIFY(link(inactivePath, target));
            if (collision == 10)
                QVERIFY(link(inactivePath, target, true));
            if (collision == 11) {
                inactivePath = targetSettings;
                QVERIFY(write(inactivePath, meshBytes));
            }
        }
        if (collision == 12)
            QVERIFY(link(source, meshPath, true));
        if (collision == 13)
            QVERIFY(link(source, targetSettings));
        if (collision == 14)
            QVERIFY(link(sourceSettings, target));
        if (collision == 15)
            QVERIFY(link(sourceSettings, meshPath, true));
        if (collision == 16) {
            std::error_code ec;
            std::filesystem::create_directory_symlink(fsPath(dir), fsPath(dir + "/alias"), ec);
            QVERIFY2(!ec, ec.message().c_str());
            QVERIFY(QFile::remove(meshPath));
            meshPath = target;
            QVERIFY(write(meshPath, meshBytes));
            target = dir + "/alias/saved.inp";
            targetSettings = ProjectSerializer::sidecarPathFor(target);
        }
        if (collision == 17) {
            target = targetSettings;
        }
        auto *w = openWindow(source, &err);
        QVERIFY2(w, qPrintable(err));
        auto *layer = new SWMM2DMeshLayer(mesh, meshPath);
        layer->setExternalMesh(true);
        layer->setActiveMesh(true);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer);
        QVERIFY(layer->applyMeshVertexZ(0, 25.0));
        if (!inactivePath.isEmpty()) {
            auto *inactive = new SWMM2DMeshLayer(mesh, inactivePath);
            inactive->setExternalMesh(true);
            w->canvas()->addLayer(inactive, false);
            w->attachMeshLayer(inactive, true);
        }
        w->setHasChanges(true);
        QMap<QString, QByteArray> before;
        for (const auto &path :
             {source, target, meshPath, sourceSettings, targetSettings, inactivePath})
            if (!path.isEmpty())
                before.insert(path, read(path));
        double x, y, zBefore;
        QCOMPARE(swmm_2d_vertex_get_xyz(w->modelLayer()->engine(), 0, &x, &y, &zBefore), 0);
        QSignalSpy completed(w, &SWMMVisProjectWindow::saveCompletedWithEngineWarnings);
        QVERIFY2(!w->saveAs(target, &err), "Conflicting file ownership must fail Save");
        QVERIFY2(err.contains("same file"), qPrintable(err));
        for (auto it = before.cbegin(); it != before.cend(); ++it)
            QCOMPARE(read(it.key()), it.value());
        double zAfter;
        QCOMPARE(swmm_2d_vertex_get_xyz(w->modelLayer()->engine(), 0, &x, &y, &zAfter), 0);
        QCOMPARE(zAfter, zBefore);
        QVERIFY(w->hasChanges());
        QVERIFY(layer->hasUnsavedMeshEdits());
        QCOMPARE(w->modelLayer()->modelFilePath(), source);
        QCOMPARE(completed.count(), 0);
        // Keep working edits; repair ownership with an independent mesh and
        // Save As name. No corrupt result from the failed attempt is needed.
        const QString repairedMesh = dir + "/repaired.2dm";
        QVERIFY(write(repairedMesh, meshBytes));
        layer->setSourcePath(repairedMesh);
        const QString repairedTarget = dir + "/repaired.inp";
        QVERIFY2(w->saveAs(repairedTarget, &err), qPrintable(err));
        QVERIFY(!w->hasChanges());
        QVERIFY(!layer->hasUnsavedMeshEdits());
        QCOMPARE(mesh::InpMeshReader::read(repairedMesh).mesh.vertices[0].z, 25.0);
        w->deleteLater();
    }

    /** @brief Register independent equal basenames and symbolic, hard-link or directory aliases of the model's own file. */
    void savePathOwnership_allowsIndependentAndOwnFiles_data()
    {
        QTest::addColumn<int>("alias");
        QTest::newRow("same-basename-different-directory") << 0;
        QTest::newRow("symlink-to-own-model") << 1;
        QTest::newRow("hardlink-to-own-model") << 2;
        QTest::newRow("directory-symlink-to-own-model") << 3;
    }

    /** @brief Verify valid own-file aliases and distinct same-basename resources allow two consecutive saves.
     * Checks the active inline elevation is persisted while the unrelated inactive external mesh remains byte-identical and dirty flags clear. */
    void savePathOwnership_allowsIndependentAndOwnFiles()
    {
        QFETCH(int, alias);
        const QString dir =
            outDir() + QStringLiteral("/valid_paths_%1").arg(QTest::currentDataTag());
        QVERIFY(QDir().mkpath(dir + "/comparison"));
        QVERIFY(QDir().mkpath(dir + "/destination"));
        const QString source = dir + "/saved.inp";
        QString target = dir + "/destination/saved.inp";
        const QString comparison = dir + "/comparison/saved.inp";
        QFile::remove(target);
        QFile::remove(dir + "/alias");
        QVERIFY(writeDeck(source, false));
        mesh::MeshResult mesh;
        mesh.ok = true;
        mesh.vertices = {{QPointF(0, 0), 10}, {QPointF(20, 0), 10}, {QPointF(0, 20), 10}};
        mesh.triangles = {{0, 1, 2}};
        QString err;
        QVERIFY(mesh::InpMeshWriter::writeInline(source, mesh, {}, 0.035, &err));
        const QByteArray comparisonBytes = mesh::InpMeshWriter::buildSectionText(mesh, {}).toUtf8();
        QFile comparisonFile(comparison);
        QVERIFY(comparisonFile.open(QIODevice::WriteOnly));
        QCOMPARE(comparisonFile.write(comparisonBytes), comparisonBytes.size());
        comparisonFile.close();
        std::error_code ec;
        const auto fsPath = [](const QString &p) {
            return std::filesystem::u8path(p.toUtf8().constData());
        };
        if (alias == 1)
            std::filesystem::create_symlink(fsPath(source), fsPath(target), ec);
        if (alias == 2)
            std::filesystem::create_hard_link(fsPath(source), fsPath(target), ec);
        if (alias == 3) {
            std::filesystem::create_directory_symlink(fsPath(dir), fsPath(dir + "/alias"), ec);
            target = dir + "/alias/saved.inp";
        }
        QVERIFY2(!ec, ec.message().c_str());
        auto *w = openWindow(source, &err);
        QVERIFY2(w, qPrintable(err));
        auto *active = new SWMM2DMeshLayer(mesh, source);
        active->setActiveMesh(true);
        w->canvas()->addLayer(active, false);
        w->attachMeshLayer(active);
        QVERIFY(active->applyMeshVertexZ(0, 25));
        auto *inactive = new SWMM2DMeshLayer(mesh, comparison);
        inactive->setExternalMesh(true);
        w->canvas()->addLayer(inactive, false);
        w->attachMeshLayer(inactive, true);
        w->setHasChanges(true);
        for (int repeat = 0; repeat < 2; ++repeat) {
            QVERIFY2(w->saveAs(target, &err), qPrintable(err));
            QVERIFY(!w->hasChanges());
            QVERIFY(!active->hasUnsavedMeshEdits());
            QCOMPARE(mesh::InpMeshReader::read(target).mesh.vertices[0].z, 25.0);
            QVERIFY(comparisonFile.open(QIODevice::ReadOnly));
            QCOMPARE(comparisonFile.readAll(), comparisonBytes);
            comparisonFile.close();
        }
        w->deleteLater();
    }

    /** @brief Register seventeen malformed geometry, numeric, boundary and coupling payloads for both inline and external meshes. */
    void invalidMesh_failsBeforeMutation_data()
    {
        QTest::addColumn<int>("failure");
        QTest::addColumn<QString>("detail");
        QTest::addColumn<bool>("external");
        const QStringList fields = {
            "elevation",     "coordinates",   "roughness",     "roughness",
            "initial depth", "initial depth", "geometry",      "vertex",
            "vertex",        "boundary head", "boundary flow", "boundary slope",
            "boundary type", "time series",   "rating curve",  "coupling coefficient",
            "conveyance"};
        const char *names[] = {"nan-z",          "infinite-x",       "negative-n",
                               "infinite-n",     "negative-depth",   "infinite-depth",
                               "collapsed-cell", "duplicate-vertex", "invalid-index",
                               "nan-head",       "infinite-flow",    "nan-slope",
                               "unknown-bc",     "empty-series",     "empty-curve",
                               "nan-coupling",   "nan-conveyance"};
        for (int i = 0; i < fields.size(); ++i) {
            QTest::newRow(names[i]) << i << fields[i] << false;
            QTest::newRow(qPrintable(QString::fromLatin1(names[i]) + "-external"))
                << i << fields[i] << true;
        }
    }

    /** @brief Verify save preflight rejects deliberately corrupted mesh state before engine or final-file mutation.
     * Checks field-specific diagnostics, unchanged model/mesh/destination/settings bytes, retained paths and edits, and absent completion signals; restores the valid cached payload and verifies retry persists elevation. */
    void invalidMesh_failsBeforeMutation()
    {
        QFETCH(int, failure);
        QFETCH(QString, detail);
        QFETCH(bool, external);
        const QString dir =
            outDir() + QStringLiteral("/validation_%1").arg(QTest::currentDataTag());
        QVERIFY(QDir().mkpath(dir));
        const QString source = dir + "/source.inp";
        const QString target = dir + "/saved.inp";
        QVERIFY(writeDeck(source, false));
        mesh::MeshResult initial;
        initial.ok = true;
        initial.vertices = {
            {QPointF(0, 0), 10}, {QPointF(20, 0), 10}, {QPointF(20, 20), 10}, {QPointF(0, 20), 10}};
        initial.triangles = {{0, 1, 2}, {0, 2, 3}};
        QString err;
        const QString meshPath = external ? dir + "/active.2dm" : source;
        if (external)
            QVERIFY(mesh::InpMeshWriter::writeExternal(source, meshPath, initial, {}, 0.035, &err));
        else
            QVERIFY(mesh::InpMeshWriter::writeInline(source, initial, {}, 0.035, &err));
        auto *w = openWindow(source, &err);
        QVERIFY2(w, qPrintable(err));
        auto *layer = new SWMM2DMeshLayer(initial, meshPath);
        layer->setExternalMesh(external);
        layer->setActiveMesh(true);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer);
        QVERIFY(layer->applyMeshVertexZ(0, 25.0));
        // Deliberately bypass editors: imports/worker payloads must receive
        // the same Save preflight. Construct valid caches before corruption.
        auto &state = const_cast<mesh::MeshResult &>(layer->mesh());
        const auto repaired = state;
        const auto repairedBCs = layer->edgeBCs();
        auto &bc = layer->edgeBCsMutable()[mesh::edgeSlot(0, 2)];
        using T = mesh::MeshBCTypes::Type;
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        switch (failure) {
        case 0:
            state.vertices[1].z = nan;
            break;
        case 1:
            state.vertices[1].xy.setX(inf);
            break;
        case 2:
            state.triangles[0].mannings = -1;
            break;
        case 3:
            state.triangles[0].mannings = inf;
            break;
        case 4:
            state.triangles[0].initDepth = -1;
            break;
        case 5:
            state.triangles[0].initDepth = inf;
            break;
        case 6:
            state.vertices[2].xy = QPointF(10, 0);
            break;
        case 7:
            state.triangles[0].v2 = 1;
            break;
        case 8:
            state.triangles[0].v2 = 100;
            break;
        case 9:
            bc.type = T::SpecifiedStageConst;
            bc.head = nan;
            break;
        case 10:
            bc.type = T::SpecifiedFlowConst;
            bc.flow = inf;
            break;
        case 11:
            bc.type = T::NormalFlow;
            bc.slope = nan;
            break;
        case 12:
            bc.type = static_cast<T>(100);
            break;
        case 13:
            bc.type = T::SpecifiedFlowTS;
            bc.tseries = "  ";
            break;
        case 14:
            bc.type = T::RatingCurve;
            bc.curve = "";
            break;
        case 15:
            state.vertices[1].coupledNode = "J0";
            state.vertices[1].couplingCd = nan;
            break;
        case 16:
            bc.conveyance = nan;
            break;
        }
        w->setHasChanges(true);
        const auto read = [](const QString &path) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
                return QByteArray();
            return file.readAll();
        };
        const QByteArray sourceBytes = read(source);
        const QByteArray meshBytes = read(meshPath);
        const QByteArray sentinel = ";; previous saved data\n";
        const QString sidecar = ProjectSerializer::sidecarPathFor(target);
        for (const auto &path : {target, sidecar}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(sentinel), sentinel.size());
        }
        double x, y, zBefore;
        QCOMPARE(swmm_2d_vertex_get_xyz(w->modelLayer()->engine(), 0, &x, &y, &zBefore), 0);
        QSignalSpy completed(w, &SWMMVisProjectWindow::saveCompletedWithEngineWarnings);
        QVERIFY2(!w->saveAs(target, &err),
                 "Invalid mesh must fail before changing engine or files");
        QVERIFY2(err.contains(detail), qPrintable(err));
        QCOMPARE(read(source), sourceBytes);
        QCOMPARE(read(meshPath), meshBytes);
        QCOMPARE(read(target), sentinel);
        QCOMPARE(read(sidecar), sentinel);
        double zAfter;
        QCOMPARE(swmm_2d_vertex_get_xyz(w->modelLayer()->engine(), 0, &x, &y, &zAfter), 0);
        QCOMPARE(zAfter, zBefore);
        QCOMPARE(completed.count(), 0);
        QVERIFY(w->hasChanges());
        QVERIFY(layer->hasUnsavedMeshEdits());
        QCOMPARE(w->modelLayer()->modelFilePath(), source);
        state = repaired;
        layer->edgeBCsMutable() = repairedBCs;
        QVERIFY2(w->saveAs(target, &err), qPrintable(err));
        QVERIFY(!w->hasChanges());
        QVERIFY(!layer->hasUnsavedMeshEdits());
        QCOMPARE(mesh::InpMeshReader::read(external ? meshPath : target).mesh.vertices[0].z, 25.0);
        w->deleteLater();
    }

    /** @brief Register inline geometry edits for metric, US feet and US SI-mesh projects plus a boundary-group-only edit. */
    void inlineMeshPayload_data()
    {
        QTest::addColumn<bool>("usProject");
        QTest::addColumn<bool>("siMesh");
        QTest::addColumn<bool>("changeGeometry");
        QTest::newRow("metric-geometry") << false << true << true;
        QTest::newRow("us-feet-geometry") << true << false << true;
        QTest::newRow("us-si-mesh-geometry") << true << true << true;
        QTest::newRow("boundary-group-only") << false << true << false;
    }

    /** @brief Verify two saves persist the complete inline geometry, attributes and boundary-group payload with mesh units intact.
     * Checks connectivity, coordinates, elevation, roughness, initial depth, flow and conveyance; opens and initializes a real engine to verify physical meter coordinates using 0.3048 for a feet mesh in a US project, without time stepping. */
    void inlineMeshPayload()
    {
        QFETCH(bool, usProject);
        QFETCH(bool, siMesh);
        QFETCH(bool, changeGeometry);
        const QString dir =
            outDir() + QStringLiteral("/inline_payload_%1").arg(QTest::currentDataTag());
        QVERIFY(QDir().mkpath(dir));
        const QString source = dir + QStringLiteral("/source.inp");
        const QString target = dir + QStringLiteral("/saved.inp");
        QVERIFY(writeDeck(source, false));
        if (!usProject) {
            QFile file(source);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QByteArray bytes = file.readAll();
            file.close();
            bytes.replace("FLOW_UNITS           CFS", "FLOW_UNITS           CMS");
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(bytes);
        }
        mesh::MeshResult initial;
        initial.ok = true;
        initial.vertices = {
            {QPointF(0, 0), 10}, {QPointF(20, 0), 10}, {QPointF(20, 20), 10}, {QPointF(0, 20), 10}};
        initial.triangles = {{0, 1, 2}, {0, 2, 3}};
        mesh::InpMeshWriter::UnitInfo units;
        units.linearUnitName = siMesh ? QStringLiteral("SI (m)") : QStringLiteral("feet");
        QString err;
        QVERIFY(mesh::InpMeshWriter::writeInline(source, initial, {}, 0.035, &err, units));
        auto *w = openWindow(source, &err);
        QVERIFY2(w, qPrintable(err));
        auto edited = mesh::InpMeshReader::read(source).mesh;
        if (changeGeometry) {
            for (auto &vertex : edited.vertices)
                vertex.xy += QPointF(100, 200);
            edited.triangles[0] = {0, 1, 3};
            edited.triangles[1] = {1, 2, 3};
        }
        edited.vertices[0].z = 23.25;
        edited.triangles[0].mannings = 0.081;
        edited.triangles[0].initDepth = 0.33;
        auto *layer = new SWMM2DMeshLayer(edited, source);
        layer->setMeshUnitsSI(siMesh);
        layer->setActiveMesh(true);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer);
        auto &bc = layer->edgeBCsMutable()[mesh::edgeSlot(0, 2)];
        bc.type = mesh::MeshBCTypes::Type::SpecifiedFlowConst;
        bc.flow = 0.125;
        bc.group = QStringLiteral("corridor_outlet");
        bc.conveyance = 0.42;
        w->setHasChanges(true);
        for (int attempt = 0; attempt < 2; ++attempt) {
            QVERIFY2(w->saveAs(target, &err), qPrintable(err));
            QVERIFY(!w->hasChanges());
            QVERIFY(!layer->hasUnsavedMeshEdits());
            const auto back = mesh::InpMeshReader::read(target);
            QVERIFY(back.hasMesh);
            QCOMPARE(back.mesh.vertices.size(), edited.vertices.size());
            QCOMPARE(back.mesh.triangles.size(), edited.triangles.size());
            for (int v = 0; v < edited.vertices.size(); ++v) {
                QCOMPARE(back.mesh.vertices[v].xy, edited.vertices[v].xy);
                QCOMPARE(back.mesh.vertices[v].z, edited.vertices[v].z);
            }
            for (int c = 0; c < edited.triangles.size(); ++c)
                for (int v = 0; v < 3; ++v)
                    QCOMPARE(back.mesh.triangles[c].vertex(v), edited.triangles[c].vertex(v));
            QCOMPARE(back.mesh.triangles[0].mannings, 0.081);
            QCOMPARE(back.mesh.triangles[0].initDepth, 0.33);
            QCOMPARE(back.edgeBCs[mesh::edgeSlot(0, 2)].group, QStringLiteral("corridor_outlet"));
            QCOMPARE(back.edgeBCs[mesh::edgeSlot(0, 2)].flow, 0.125);
            QCOMPARE(back.edgeBCs[mesh::edgeSlot(0, 2)].conveyance, 0.42);
            QCOMPARE(mesh::unitsHeaderIsSI(back.unitsHeader), siMesh);
        }
        // Reopen in the real engine and initialize: metadata must preserve
        // physical coordinates, not merely make the text reader agree.
        SWMM_Engine check = swmm_engine_create();
        QVERIFY(check);
        QCOMPARE(swmm_engine_open(check, target.toUtf8().constData(),
                                  (dir + "/reopen.rpt").toUtf8().constData(),
                                  (dir + "/reopen.out").toUtf8().constData(), nullptr),
                 0);
        QCOMPARE(swmm_engine_initialize(check), 0);
        double x = 0, y = 0, z = 0;
        QCOMPARE(swmm_2d_vertex_get_xyz(check, 0, &x, &y, &z), 0);
        const double factor = usProject && !siMesh ? 0.3048 : 1.0;
        QVERIFY(qAbs(x - edited.vertices[0].xy.x() * factor) < 1e-8);
        QVERIFY(qAbs(y - edited.vertices[0].xy.y() * factor) < 1e-8);
        QVERIFY(qAbs(z - 23.25 * factor) < 1e-8);
        swmm_engine_destroy(check);
        w->deleteLater();
    }

    /** @brief Verify a truncated boundary-condition vector fails save before overwriting an existing destination.
     * Loads the mesh fixture, removes its last boundary entry, checks pending state and source path, then restores the complete vector and confirms a successful retry clears both dirty flags. */
    void incompleteBoundaryState_failsBeforeWriting()
    {
        const QString dir = outDir() + QStringLiteral("/incomplete_boundary");
        QVERIFY(QDir().mkpath(dir));
        const QString source = dir + QStringLiteral("/source.inp");
        const QString target = dir + QStringLiteral("/saved.inp");
        QFile fixture(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                          .filePath(QStringLiteral("mesh_async_fixture.inp")));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        QFile file(source);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(fixture.readAll());
        file.close();
        const auto original = mesh::InpMeshReader::read(source);
        QVERIFY(original.hasMesh);
        QString err;
        auto *w = openWindow(source, &err);
        QVERIFY2(w, qPrintable(err));
        auto *layer = new SWMM2DMeshLayer(original.mesh, source);
        layer->setActiveMesh(true);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer);
        const auto complete = layer->edgeBCs();
        layer->edgeBCsMutable().removeLast();
        w->setHasChanges(true);
        QFile output(target);
        QVERIFY(output.open(QIODevice::WriteOnly));
        const QByteArray sentinel = ";; preserve previous target\n";
        output.write(sentinel);
        output.close();
        QVERIFY(!w->saveAs(target, &err));
        QVERIFY2(err.contains(QStringLiteral("boundary-condition data")), qPrintable(err));
        QVERIFY(output.open(QIODevice::ReadOnly));
        QCOMPARE(output.readAll(), sentinel);
        output.close();
        QVERIFY(w->hasChanges());
        QVERIFY(layer->hasUnsavedMeshEdits());
        QCOMPARE(w->modelLayer()->modelFilePath(), source);
        layer->edgeBCsMutable() = complete;
        QVERIFY2(w->saveAs(target, &err), qPrintable(err));
        QVERIFY(!w->hasChanges());
        QVERIFY(!layer->hasUnsavedMeshEdits());
        w->deleteLater();
    }

    /** @brief Register eight inactive-edit, active-selection, topology-count and external-reference ownership scenarios. */
    void meshOwnership_data()
    {
        QTest::addColumn<int>("scenario");
        QTest::newRow("dirty-inactive-inline") << 0;
        QTest::newRow("dirty-inactive-external") << 1;
        QTest::newRow("no-active-among-multiple") << 2;
        QTest::newRow("multiple-active") << 3;
        QTest::newRow("clean-inactive-different-counts") << 4;
        QTest::newRow("switch-to-clean-mesh") << 5;
        QTest::newRow("inline-does-not-overwrite-old-external") << 6;
        QTest::newRow("save-as-does-not-overwrite-unrelated-sidecar") << 7;
    }

    /** @brief Verify saving chooses one active mesh and refuses ambiguous ownership or dirty inactive meshes.
     * Checks rejected saves retain files, signals and edits; repairs ambiguous selection where possible. Accepted cases preserve unrelated external/decoy files, serialize the chosen elevation and correct MESH_FILE reference, and repeat the save to detect stale references. */
    void meshOwnership()
    {
        QFETCH(int, scenario);
        const QString dir = outDir() + QStringLiteral("/ownership_%1").arg(scenario);
        const QString destDir = dir + QStringLiteral("/destination");
        QVERIFY(QDir().mkpath(destDir));
        const QString deck = dir + QStringLiteral("/source.inp");
        const QString external = dir + QStringLiteral("/mesh.2dm");
        const QString target = destDir + QStringLiteral("/saved.inp");
        const QString decoy = destDir + QStringLiteral("/mesh.2dm");
        QFile fixture(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                          .filePath(QStringLiteral("mesh_async_fixture.inp")));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        QFile source(deck);
        QVERIFY(source.open(QIODevice::WriteOnly));
        const QByteArray inlineBytes = fixture.readAll();
        QCOMPARE(source.write(inlineBytes), inlineBytes.size());
        source.close();
        const auto original = mesh::InpMeshReader::read(deck);
        QVERIFY(original.hasMesh);
        QString err;
        if (scenario >= 6) {
            QVERIFY(
                mesh::InpMeshWriter::writeExternal(deck, external, original.mesh, {}, 0.035, &err));
        } else {
            QFile other(external);
            QVERIFY(other.open(QIODevice::WriteOnly));
            other.write(mesh::InpMeshWriter::buildSectionText(original.mesh, {}).toUtf8());
        }
        auto bytesAt = [](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QByteArray sourceBefore = bytesAt(deck);
        const QByteArray externalBefore = bytesAt(external);
        const QByteArray sentinel = ";; unrelated existing destination\n";
        for (const auto &path : {target, decoy, ProjectSerializer::sidecarPathFor(target)}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(sentinel), sentinel.size());
        }
        auto *w = openWindow(deck, &err);
        QVERIFY2(w, qPrintable(err));
        auto activeMesh = original.mesh;
        if (scenario == 5)
            activeMesh.vertices[0].z = 111.0;
        auto *active = new SWMM2DMeshLayer(activeMesh, scenario == 7 ? external : deck);
        active->setExternalMesh(scenario == 7);
        w->canvas()->addLayer(active, false);
        w->attachMeshLayer(active, true);
        active->setActiveMesh(scenario != 2);
        if (scenario != 5)
            QVERIFY(active->applyMeshVertexZ(0, 111.0));

        auto otherMesh = original.mesh;
        otherMesh.vertices[0].z = 222.0;
        if (scenario == 4)
            otherMesh.triangles.removeLast();
        auto *other = new SWMM2DMeshLayer(otherMesh, external);
        other->setExternalMesh(scenario == 1 || scenario >= 6);
        w->canvas()->addLayer(other, false);
        w->attachMeshLayer(other, scenario >= 2);
        other->setActiveMesh(scenario == 3);
        if (scenario == 5) {
            w->setHasChanges(false);
            active->setActiveMesh(false);
            QVERIFY(w->hasChanges());
            w->setHasChanges(false);
            active->setActiveMesh(true);
            QVERIFY(w->hasChanges());
            QVERIFY(!active->hasUnsavedMeshEdits());
        }
        w->setHasChanges(true);
        QSignalSpy pathChanged(w->modelLayer(), &SWMMModelLayer::modelFilePathChanged);
        QSignalSpy completed(w, &SWMMVisProjectWindow::saveCompletedWithEngineWarnings);
        if (scenario < 4) {
            QVERIFY2(!w->saveAs(target, &err),
                     "Ambiguous ownership or inactive edits must fail before writing");
            QVERIFY2(err.contains(scenario < 2 ? QStringLiteral("inactive mesh")
                                               : QStringLiteral("active mesh")),
                     qPrintable(err));
            QCOMPARE(bytesAt(deck), sourceBefore);
            QCOMPARE(bytesAt(external), externalBefore);
            QCOMPARE(bytesAt(target), sentinel);
            QCOMPARE(bytesAt(ProjectSerializer::sidecarPathFor(target)), sentinel);
            QCOMPARE(bytesAt(decoy), sentinel);
            QCOMPARE(w->modelLayer()->modelFilePath(), deck);
            QCOMPARE(pathChanged.count(), 0);
            QCOMPARE(completed.count(), 0);
            QVERIFY(w->hasChanges());
            QVERIFY(active->hasUnsavedMeshEdits());
            QCOMPARE(other->hasUnsavedMeshEdits(), scenario < 2);
            QCOMPARE(active->mesh().vertices[0].z, 111.0);
            QCOMPARE(other->mesh().vertices[0].z, 222.0);
            // Resolve ambiguous selection without changing the working edits.
            if (scenario >= 2) {
                other->setActiveMesh(false);
                active->setActiveMesh(true);
                QVERIFY2(w->saveAs(target, &err), qPrintable(err));
                QVERIFY(!w->hasChanges());
                const auto back = mesh::InpMeshReader::read(target);
                QVERIFY(back.hasMesh);
                QCOMPARE(back.mesh.vertices[0].z, 111.0);
            }
        } else {
            QVERIFY2(w->saveAs(target, &err), qPrintable(err));
            QVERIFY(!w->hasChanges());
            QVERIFY(!active->hasUnsavedMeshEdits());
            QVERIFY(!other->hasUnsavedMeshEdits());
            const auto back = mesh::InpMeshReader::read(target);
            QVERIFY(back.hasMesh);
            QCOMPARE(back.isExternal, scenario == 7);
            QCOMPARE(back.mesh.vertices[0].z, 111.0);
            QCOMPARE(back.mesh.triangles.size(), original.mesh.triangles.size());
            QCOMPARE(other->mesh().vertices[0].z, 222.0);
            if (scenario != 7)
                QCOMPARE(bytesAt(external), externalBefore);
            QCOMPARE(bytesAt(decoy), sentinel);
            char reference[4096] = {};
            QCOMPARE(swmm_options_get_ext(w->modelLayer()->engine(), "MESH_FILE", reference,
                                          sizeof reference),
                     0);
            QCOMPARE(QString::fromUtf8(reference),
                     scenario == 7 ? QFileInfo(external).absoluteFilePath() : QString());
            // Repeat Save after Save As to catch stale engine references.
            QVERIFY2(w->saveAs(target, &err), qPrintable(err));
            QCOMPARE(bytesAt(decoy), sentinel);
        }
        w->deleteLater();
    }

    /** @brief Verify a directory obstruction during model staging restores the external mesh reference and preserves mesh bytes.
     * Checks source path and dirty edits remain, then saves to an independent file and reads back the pending elevation. */
    void meshDestinationFailure_preservesEngineReference()
    {
        const QString dir = outDir() + QStringLiteral("/writer_reference_failure");
        QVERIFY(QDir().mkpath(dir));
        const QString deck = dir + QStringLiteral("/source.inp");
        const QString external = dir + QStringLiteral("/active.2dm");
        const QString blocked = dir + QStringLiteral("/blocked.inp");
        QVERIFY(QDir().mkpath(blocked));
        QVERIFY(writeDeck(deck, false));
        const auto original =
            mesh::InpMeshReader::read(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                                          .filePath(QStringLiteral("mesh_async_fixture.inp")));
        QVERIFY(original.hasMesh);
        QString err;
        QVERIFY(mesh::InpMeshWriter::writeExternal(deck, external, original.mesh, {}, 0.035, &err));
        QFile file(external);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray previous = file.readAll();
        file.close();
        auto *w = openWindow(deck, &err);
        QVERIFY2(w, qPrintable(err));
        auto *layer = new SWMM2DMeshLayer(original.mesh, external);
        layer->setExternalMesh(true);
        layer->setActiveMesh(true);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer, true);
        QVERIFY(layer->applyMeshVertexZ(0, 1234.5));
        char before[4096] = {}, after[4096] = {};
        QCOMPARE(
            swmm_options_get_ext(w->modelLayer()->engine(), "MESH_FILE", before, sizeof before), 0);
        QVERIFY(!w->saveAs(blocked, &err));
        QVERIFY2(err.contains(QStringLiteral("stage the model")), qPrintable(err));
        QCOMPARE(swmm_options_get_ext(w->modelLayer()->engine(), "MESH_FILE", after, sizeof after),
                 0);
        QCOMPARE(QByteArray(after), QByteArray(before));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), previous);
        file.close();
        QVERIFY(layer->hasUnsavedMeshEdits());
        QVERIFY(w->hasChanges());
        QCOMPARE(w->modelLayer()->modelFilePath(), deck);
        const QString target = dir + QStringLiteral("/saved.inp");
        QVERIFY2(w->saveAs(target, &err), qPrintable(err));
        const auto back = mesh::InpMeshReader::read(target);
        QVERIFY(back.hasMesh);
        QCOMPARE(back.mesh.vertices[0].z, 1234.5);
        w->deleteLater();
    }

    /** @brief Register six invalid vertex/cell coupling and out-of-range conveyance payloads with expected diagnostic fragments. */
    void meshRejection_keepsPendingState_data()
    {
        QTest::addColumn<int>("failure");
        QTest::addColumn<QString>("detail");
        QTest::newRow("vertex-cd") << 0 << QStringLiteral("coupling coefficient");
        QTest::newRow("vertex-area") << 1 << QStringLiteral("coupling area");
        QTest::newRow("cell-area") << 2 << QStringLiteral("cell coupling");
        QTest::newRow("cell-index") << 3 << QStringLiteral("cell coupling");
        QTest::newRow("cell-node") << 4 << QStringLiteral("cell coupling");
        QTest::newRow("edge-conveyance") << 5 << QStringLiteral("conveyance");
    }

    /** @brief Verify engine mesh validation failure preserves model/settings destinations, paths, signals and pending elevation.
     * Checks contextual diagnostics, removes or repairs the invalid coupling/conveyance field, and confirms retry adopts the target and clears edits. */
    void meshRejection_keepsPendingState()
    {
        QFETCH(int, failure);
        QFETCH(QString, detail);
        const QString dir = outDir() + QStringLiteral("/engine_rejection_%1").arg(failure);
        QVERIFY(QDir().mkpath(dir));
        const QString deck = dir + QStringLiteral("/source.inp");
        const QString target = dir + QStringLiteral("/saved.inp");
        QFile fixture(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                          .filePath(QStringLiteral("mesh_async_fixture.inp")));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const QByteArray sourceBytes = fixture.readAll();
        QFile source(deck);
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write(sourceBytes), sourceBytes.size());
        source.close();
        const auto original = mesh::InpMeshReader::read(deck);
        QVERIFY(original.hasMesh);
        QString err;
        auto *w = openWindow(deck, &err);
        QVERIFY2(w, qPrintable(err));
        // Model state can arrive from an import or another editor. Exercise
        // rejected engine values even if an individual widget validates them.
        auto edited = original.mesh;
        if (failure <= 1) {
            edited.vertices[0].coupledNode = QStringLiteral("J0");
            if (failure == 0)
                edited.vertices[0].couplingCd = -1.0;
            else
                edited.vertices[0].couplingArea = -1.0;
        } else if (failure <= 4) {
            mesh::CellCoupling row;
            row.tri = failure == 3 ? edited.triangles.size() : 0;
            row.nodeId = failure == 4 ? QString() : QStringLiteral("J0");
            row.cd = 0.65;
            row.area = failure == 2 ? -1.0 : 1.0;
            edited.cellCouplings.append(row);
        }
        auto *layer = new SWMM2DMeshLayer(edited, deck);
        layer->setActiveMesh(true);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer, true);
        QVERIFY(layer->applyMeshVertexZ(0, 1234.5));
        if (failure == 5)
            layer->edgeBCsMutable()[0].conveyance = 1.5;
        w->setHasChanges(true);
        const QByteArray sentinel = ";; previous target\n";
        QFile output(target);
        QVERIFY(output.open(QIODevice::WriteOnly));
        QCOMPARE(output.write(sentinel), sentinel.size());
        output.close();
        const QString sidecar = ProjectSerializer::sidecarPathFor(target);
        QFile settings(sidecar);
        QVERIFY(settings.open(QIODevice::WriteOnly));
        QCOMPARE(settings.write(sentinel), sentinel.size());
        settings.close();
        QSignalSpy pathChanged(w->modelLayer(), &SWMMModelLayer::modelFilePathChanged);
        QSignalSpy completed(w, &SWMMVisProjectWindow::saveCompletedWithEngineWarnings);
        QVERIFY2(!w->saveAs(target, &err), "Engine rejection must fail Save before file writes");
        QVERIFY2(err.contains(detail), qPrintable(err));
        QVERIFY(err.contains(deck));
        QVERIFY(err.contains(QStringLiteral("validate mesh data")));
        QVERIFY(w->hasChanges());
        QVERIFY(layer->hasUnsavedMeshEdits());
        QCOMPARE(layer->mesh().vertices[0].z, 1234.5);
        QCOMPARE(w->modelLayer()->modelFilePath(), deck);
        QCOMPARE(pathChanged.count(), 0);
        QCOMPARE(completed.count(), 0);
        QVERIFY(source.open(QIODevice::ReadOnly));
        QCOMPARE(source.readAll(), sourceBytes);
        source.close();
        QVERIFY(output.open(QIODevice::ReadOnly));
        QCOMPARE(output.readAll(), sentinel);
        output.close();
        QVERIFY(settings.open(QIODevice::ReadOnly));
        QCOMPARE(settings.readAll(), sentinel);
        settings.close();

        if (failure <= 1)
            QVERIFY(layer->applyMeshVertexCoupledNode(0, QString()));
        else if (failure <= 4)
            layer->applyCellCouplings({});
        else
            layer->edgeBCsMutable()[0].conveyance = 0.5;
        QVERIFY2(w->saveAs(target, &err), qPrintable(err));
        QVERIFY(err.isEmpty());
        QVERIFY(!w->hasChanges());
        QVERIFY(!layer->hasUnsavedMeshEdits());
        QCOMPARE(w->modelLayer()->modelFilePath(), target);
        const auto saved = mesh::InpMeshReader::read(target);
        QVERIFY(saved.hasMesh);
        QCOMPARE(saved.mesh.vertices[0].z, 1234.5);
        if (failure == 5)
            QCOMPARE(saved.edgeBCs[0].conveyance, 0.5);
        w->deleteLater();
    }

    /** @brief Verify saving the active inline mesh emits no external mesh reference and leaves an inactive external file unchanged. */
    void activeInlineMesh_isNotRetargetedToInactiveExternal()
    {
        const QString deck = outDir() + QStringLiteral("/active_inline.inp");
        const QString target = outDir() + QStringLiteral("/active_inline_saved.inp");
        const QString external = outDir() + QStringLiteral("/inactive_external.2dm");
        QFile fixture(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                          .filePath(QStringLiteral("mesh_async_fixture.inp")));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const QByteArray bytes = fixture.readAll();
        QFile copy(deck);
        QVERIFY(copy.open(QIODevice::WriteOnly));
        QCOMPARE(copy.write(bytes), bytes.size());
        copy.close();
        const auto original = mesh::InpMeshReader::read(deck);
        QVERIFY(original.hasMesh);
        const QByteArray externalBytes =
            mesh::InpMeshWriter::buildSectionText(original.mesh, {}).toUtf8();
        QFile other(external);
        QVERIFY(other.open(QIODevice::WriteOnly));
        QCOMPARE(other.write(externalBytes), externalBytes.size());
        other.close();
        QString err;
        auto *w = openWindow(deck, &err);
        QVERIFY2(w, qPrintable(err));
        auto *inactive = new SWMM2DMeshLayer(original.mesh, external);
        inactive->setExternalMesh(true);
        w->canvas()->addLayer(inactive, false);
        w->attachMeshLayer(inactive, true);
        auto *active = new SWMM2DMeshLayer(original.mesh, deck);
        active->setActiveMesh(true);
        w->canvas()->addLayer(active, false);
        w->attachMeshLayer(active, true);
        w->setHasChanges(true);
        QVERIFY2(w->saveAs(target, &err), qPrintable(err));
        QFile saved(target);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QVERIFY(!saved.readAll().contains("[2D_MESH_FILE]"));
        QVERIFY(other.open(QIODevice::ReadOnly));
        QCOMPARE(other.readAll(), externalBytes);
        QVERIFY(!w->hasChanges());
        w->deleteLater();
    }

    /** @brief Verify an unresolved authored component config blocks staged-model validation without publishing the model or settings.
     * Removes the unresolved registration and checks retry adopts the target and clears dirty state. */
    void stagedReferenceFailure_preservesFilesAndPendingState()
    {
        const QString dir = outDir() + QStringLiteral("/staged_reference_validation");
        QVERIFY(QDir().mkpath(dir));
        const QString source = dir + "/source.inp";
        const QString target = dir + "/target.inp";
        const QString missing = dir + "/missing-config.rxn";
        QFile::remove(ProjectSerializer::sidecarPathFor(target));
        QVERIFY(writeDeck(source, false));
        QVERIFY(writeDeck(target, false));
        QFile old(target);
        QVERIFY(old.open(QIODevice::ReadOnly));
        const QByteArray previous = old.readAll();
        old.close();
        QString error;
        auto *window = openWindow(source, &error);
        QVERIFY2(window, qPrintable(error));
        // The engine permits authored component registrations whose config
        // has not been created yet. Its writer can retain that unresolved
        // reference without creating a component output.
        QCOMPARE(swmm_process_component_register(window->modelLayer()->engine(),
                                                 "org.example.save-validation-test",
                                                 missing.toUtf8().constData()),
                 0);
        window->setHasChanges(true);
        QVERIFY(!window->saveAs(target, &error));
        QVERIFY2(error.contains("validate") && error.contains("missing-config.rxn"),
                 qPrintable(error));
        QVERIFY(window->hasChanges());
        QCOMPARE(window->modelLayer()->modelFilePath(), source);
        QVERIFY(old.open(QIODevice::ReadOnly));
        QCOMPARE(old.readAll(), previous);
        old.close();
        QVERIFY(!QFileInfo::exists(ProjectSerializer::sidecarPathFor(target)));
        QCOMPARE(swmm_process_component_remove(window->modelLayer()->engine(), 0), 0);
        QVERIFY2(window->saveAs(target, &error), qPrintable(error));
        QVERIFY(!window->hasChanges());
        QCOMPARE(window->modelLayer()->modelFilePath(), target);
        window->deleteLater();
    }

    /** @brief Register synchronous and asynchronous project opens after interrupted publication. */
    void interruptedSave_recoversBeforeOpen_data()
    {
        QTest::addColumn<bool>("async");
        QTest::newRow("synchronous") << false;
        QTest::newRow("asynchronous") << true;
    }
    /** @brief Verify opening recovers an interrupted save journal before parsing the model.
     * Injects an exception at the first publication checkpoint, expects a recovery warning and original model bytes, and checks a clean subsequent save. The asynchronous branch waits up to ten seconds for modelLoadFinished. */
    void interruptedSave_recoversBeforeOpen()
    {
        QFETCH(bool, async);
        const QString dir = outDir() + QStringLiteral("/recovery_%1").arg(QTest::currentDataTag());
        QVERIFY(QDir().mkpath(dir));
        const QString model = dir + "/model.inp";
        QVERIFY(writeDeck(model, false));
        QFile original(model);
        QVERIFY(original.open(QIODevice::ReadOnly));
        const QByteArray oldBytes = original.readAll();
        original.close();
        {
            ProjectSaveOutputs outputs;
            const QString staged = outputs.stage(model, ProjectSaveOutputs::Model);
            QVERIFY(!staged.isEmpty());
            QFile file(staged);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("invalid interrupted model");
            file.close();
            ProjectSaveOutputsTestAccess::checkpoint(outputs, [](int n) {
                if (n == 1)
                    throw 86; // leave the journal exactly as an interrupted process does
                return true;
            });
            bool interrupted = false;
            try {
                outputs.publish();
            } catch (int) {
                interrupted = true;
            }
            QVERIFY(interrupted);
        }
        auto *workspace = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        QVERIFY(workspace);
        auto *window = new SWMMVisProjectWindow(workspace, model, nullptr);
        QList<QString> warnings, errors;
        if (async) {
            QSignalSpy finished(window, &SWMMVisProjectWindow::modelLoadFinished);
            window->loadModelAsync(nullptr);
            QVERIFY(finished.wait(10000));
            const auto args = finished.takeFirst();
            errors = qvariant_cast<QList<QString>>(args[2]);
            QVERIFY2(args[0].toBool(), qPrintable(errors.join("; ")));
            warnings = qvariant_cast<QList<QString>>(args[1]);
        } else {
            QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join("; ")));
        }
        QVERIFY(warnings.join("; ").contains("Recovered an interrupted save"));
        QVERIFY(original.open(QIODevice::ReadOnly));
        QCOMPARE(original.readAll(), oldBytes);
        QVERIFY(!window->hasChanges());
        QString error;
        QVERIFY2(window->save(&error), qPrintable(error));
        window->deleteLater();
    }

    /** @brief Verify staging leaves final model/settings files and new component directories untouched until publication.
     * Checks repeated model staging reuses its path, publication installs all three payloads, and manifest destruction removes staged files. */
    void outputManifest_stagesPublishesAndCleansUp()
    {
        const QString dir = outDir() + QStringLiteral("/manifest_publish");
        QVERIFY(QDir().mkpath(dir));
        auto put = [](const QString &path, const QByteArray &data) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
        };
        auto read = [](const QString &path) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
                return QByteArray();
            return file.readAll();
        };
        const QString model = dir + QStringLiteral("/model.inp");
        const QString settings = dir + QStringLiteral("/model.oswp");
        // A unique nested directory lets repeat runs assert no creation during staging.
        const QString component =
            dir +
            QStringLiteral("/new_%1/nested/config.rxn").arg(QDateTime::currentMSecsSinceEpoch());
        QVERIFY(put(model, "old model"));
        QVERIFY(put(settings, "old settings"));
        QStringList staged;
        {
            ProjectSaveOutputs outputs;
            for (auto pair : {qMakePair(model, ProjectSaveOutputs::Model),
                              qMakePair(settings, ProjectSaveOutputs::Settings),
                              qMakePair(component, ProjectSaveOutputs::Component)}) {
                const QString path = outputs.stage(pair.first, pair.second);
                QVERIFY2(!path.isEmpty(), qPrintable(outputs.error()));
                staged.append(path);
                QVERIFY(put(path, pair.first.toUtf8()));
            }
            QCOMPARE(outputs.stage(model, ProjectSaveOutputs::Model, true), staged[0]);
            QCOMPARE(read(model), QByteArray("old model"));
            QCOMPARE(read(settings), QByteArray("old settings"));
            QVERIFY(!QFileInfo::exists(QFileInfo(component).absolutePath()));
            QVERIFY2(outputs.publish(), qPrintable(outputs.error()));
            QCOMPARE(read(model), model.toUtf8());
            QCOMPARE(read(settings), settings.toUtf8());
            QCOMPARE(read(component), component.toUtf8());
        }
        for (const auto &path : staged)
            QVERIFY(!QFileInfo::exists(path));
    }

    /** @brief Register duplicate paths, hard links, symbolic links, protected sources and duplicate component roles. */
    void outputManifest_refusesAliases_data()
    {
        QTest::addColumn<int>("kind");
        QTest::newRow("same-path") << 0;
        QTest::newRow("hard-link") << 1;
        QTest::newRow("symbolic-link") << 2;
        QTest::newRow("protected-source") << 3;
        QTest::newRow("duplicate-component") << 4;
    }
    /** @brief Verify conflicting output roles fail before publication and cleanup removes any staged path.
     * Checks original model bytes survive; skips link-specific rows when the filesystem cannot create the required link. */
    void outputManifest_refusesAliases()
    {
        QFETCH(int, kind);
        const QString dir = outDir() + QStringLiteral("/manifest_alias_%1").arg(kind);
        QVERIFY(QDir().mkpath(dir));
        const QString model = dir + QStringLiteral("/model.inp");
        QString alias = dir + QStringLiteral("/alias.inp");
        QFile file(model);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("old model");
        file.close();
        if (kind == 1 || kind == 2) {
            QFile::remove(alias);
            std::error_code ec;
            if (kind == 1)
                std::filesystem::create_hard_link(model.toStdString(), alias.toStdString(), ec);
            else
                std::filesystem::create_symlink(model.toStdString(), alias.toStdString(), ec);
            if (ec)
                QSKIP("Filesystem does not support this link test");
        } else
            alias = model;
        QString staged;
        {
            ProjectSaveOutputs outputs;
            if (kind == 3)
                outputs.protect(model, ProjectSaveOutputs::Model);
            else {
                staged = outputs.stage(model, kind == 4 ? ProjectSaveOutputs::Component
                                                        : ProjectSaveOutputs::Model);
                QVERIFY(!staged.isEmpty());
            }
            QVERIFY(outputs.stage(alias, ProjectSaveOutputs::Component).isEmpty());
            QVERIFY(!outputs.error().isEmpty());
            QVERIFY(!outputs.publicationStarted());
        }
        if (!staged.isEmpty())
            QVERIFY(!QFileInfo::exists(staged));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("old model"));
    }

    /** @brief Verify a hard-link collision introduced after staging is rejected before publication starts.
     * Checks the original model remains unchanged and skips when hard links are unsupported. */
    void outputManifest_rechecksBeforePublication()
    {
        const QString dir = outDir() + QStringLiteral("/manifest_recheck");
        QVERIFY(QDir().mkpath(dir));
        const QString model = dir + QStringLiteral("/model.inp");
        const QString component = dir + QStringLiteral("/config.rxn");
        QFile file(model);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("old model");
        file.close();
        QFile::remove(component);
        ProjectSaveOutputs outputs;
        QVERIFY(!outputs.stage(model, ProjectSaveOutputs::Model).isEmpty());
        QVERIFY(!outputs.stage(component, ProjectSaveOutputs::Component).isEmpty());
        std::error_code ec;
        std::filesystem::create_hard_link(model.toStdString(), component.toStdString(), ec);
        if (ec)
            QSKIP("Filesystem does not support hard links");
        QVERIFY(!outputs.publish());
        QVERIFY(!outputs.publicationStarted());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("old model"));
    }

    /** @brief Verify an obstructed reaction-config destination rolls back detached mesh references without publishing model, settings or mesh.
     * Retains mesh edits and source identity, removes the directory obstruction, then checks successful component publication, saved elevation and project reopen. */
    void componentFailure_keepsPendingStateAndAllowsRetry()
    {
        const QString dir = outDir() + QStringLiteral("/component_failure");
        QVERIFY(QDir().mkpath(dir + QStringLiteral("/source")));
        QVERIFY(QDir().mkpath(dir + QStringLiteral("/saved")));
        const QString source = dir + QStringLiteral("/source/model.inp");
        const QString target = dir + QStringLiteral("/saved/model.inp");
        const QString config = dir + QStringLiteral("/saved/model.rxn");
        const QString sourceConfig = dir + QStringLiteral("/source/model.rxn");
        QVERIFY(writeDeck(source, false));
        QFile input(source);
        QVERIFY(input.open(QIODevice::Append));
        input.write(
            "\n[PROCESS_COMPONENTS]\norg.hydrocouple.openswmm.reactions config=\"model.rxn\"\n");
        input.close();
        QFile reaction(sourceConfig);
        QVERIFY(reaction.open(QIODevice::WriteOnly));
        reaction.write("[REACTION_OPTIONS]\nSOLVER RK5\n\n[REACTION_SPECIES]\nBULK A MG\n");
        reaction.close();
        const auto meshData =
            mesh::InpMeshReader::read(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                                          .filePath(QStringLiteral("mesh_async_fixture.inp")));
        QVERIFY(meshData.hasMesh);
        const QString external = dir + QStringLiteral("/source/mesh.2dm");
        QString meshError;
        QVERIFY2(mesh::InpMeshWriter::writeExternal(source, external, meshData.mesh, {}, 0.035,
                                                    &meshError),
                 qPrintable(meshError));
        QFile meshFile(external);
        QVERIFY(meshFile.open(QIODevice::ReadOnly));
        const QByteArray meshBefore = meshFile.readAll();
        meshFile.close();
        QFile output(target);
        QVERIFY(output.open(QIODevice::WriteOnly));
        output.write("old destination model\n");
        output.close();
        const QString settings = ProjectSerializer::sidecarPathFor(target);
        QFile sidecar(settings);
        QVERIFY(sidecar.open(QIODevice::WriteOnly));
        sidecar.write("old destination settings\n");
        sidecar.close();
        if (QFileInfo(config).isFile())
            QVERIFY(QFile::remove(config));
        QVERIFY(QDir().mkpath(config));
        QString err;
        auto *w = openWindow(source, &err);
        QVERIFY2(w, qPrintable(err));
        auto *layer = new SWMM2DMeshLayer(meshData.mesh, external);
        layer->setExternalMesh(true);
        layer->setActiveMesh(true);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer, true);
        QVERIFY(layer->applyMeshVertexZ(0, 1234.5));
        char referenceBefore[4096] = {}, referenceAfter[4096] = {};
        QCOMPARE(swmm_options_get_ext(w->modelLayer()->engine(), "MESH_FILE", referenceBefore,
                                      sizeof referenceBefore),
                 0);
        w->setHasChanges(true);
        QVERIFY2(!w->saveAs(target, &err), "Component failure must not report Save success");
        QVERIFY2(err.contains(QStringLiteral("model.rxn")), qPrintable(err));
        QVERIFY(w->hasChanges());
        QVERIFY(layer->hasUnsavedMeshEdits());
        // The config is discovered after the engine reference was detached.
        // Failure must restore that reference as well as retaining final bytes.
        QCOMPARE(swmm_options_get_ext(w->modelLayer()->engine(), "MESH_FILE", referenceAfter,
                                      sizeof referenceAfter),
                 0);
        QCOMPARE(QByteArray(referenceAfter), QByteArray(referenceBefore));
        QVERIFY(meshFile.open(QIODevice::ReadOnly));
        QCOMPARE(meshFile.readAll(), meshBefore);
        meshFile.close();
        QCOMPARE(w->modelLayer()->modelFilePath(), source);
        QVERIFY(output.open(QIODevice::ReadOnly));
        QCOMPARE(output.readAll(), QByteArray("old destination model\n"));
        output.close();
        QVERIFY(sidecar.open(QIODevice::ReadOnly));
        QCOMPARE(sidecar.readAll(), QByteArray("old destination settings\n"));
        sidecar.close();
        QVERIFY(QDir().rmdir(config));
        QVERIFY2(w->saveAs(target, &err), qPrintable(err));
        QVERIFY(!w->hasChanges());
        QCOMPARE(w->modelLayer()->modelFilePath(), target);
        QVERIFY(QFileInfo(config).isFile());
        const auto savedMesh = mesh::InpMeshReader::read(target);
        QVERIFY(savedMesh.hasMesh);
        QCOMPARE(savedMesh.mesh.vertices[0].z, 1234.5);
        auto *reopened = openWindow(target, &err);
        QVERIFY2(reopened, qPrintable(err));
        reopened->deleteLater();
        w->deleteLater();
    }

    /** @brief Verify engine model short writes preserve existing Save and Save As destinations and allow retry.
     * On POSIX runs an isolated child with a 20-second parent timeout, caps file size at 32768 bytes while ignoring SIGXFSZ, restores the previous limit/handler, checks contextual errors and dirty state, then retries and reopens. Other platforms skip; the child report is retained. */
    void engineShortWrite_preservesModelAndPendingState()
    {
#ifndef Q_OS_UNIX
        QSKIP("Short-write injection uses POSIX per-process file-size limits");
#else
        if (!qEnvironmentVariableIsSet("SWMMVIS_ENGINE_SHORT_WRITE_CHILD")) {
            QProcess child;
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("SWMMVIS_ENGINE_SHORT_WRITE_CHILD"), QStringLiteral("1"));
            child.setProcessEnvironment(env);
            child.setProcessChannelMode(QProcess::MergedChannels);
            child.start(QCoreApplication::applicationFilePath(),
                        {QStringLiteral("engineShortWrite_preservesModelAndPendingState")});
            QVERIFY(child.waitForFinished(20000));
            const QByteArray report = child.readAll();
            QFile log(outDir() + QStringLiteral("/engine_short_write_child.log"));
            QVERIFY(log.open(QIODevice::WriteOnly));
            log.write(report);
            QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
                     report.constData());
            return;
        }
        for (bool saveAs : {false, true}) {
            const QString dir = outDir() + QStringLiteral("/engine_short_write_%1").arg(saveAs);
            QVERIFY(QDir().mkpath(dir));
            const QString source = dir + QStringLiteral("/source.inp");
            const QString target = saveAs ? dir + QStringLiteral("/target.inp") : source;
            QVERIFY(writeDeck(source, false));
            QFile input(source);
            QVERIFY(input.open(QIODevice::Append));
            input.write("\n[TITLE]\n");
            for (int i = 0; i < 800; ++i)
                input.write(QByteArray(120, 'x') + "\n");
            input.close();
            if (saveAs) {
                QFile::remove(target);
                QVERIFY(QFile::copy(source, target));
            }
            QFile output(target);
            QVERIFY(output.open(QIODevice::ReadOnly));
            const auto original = output.readAll();
            output.close();
            QString err;
            auto *w = openWindow(source, &err);
            QVERIFY2(w, qPrintable(err));
            w->setHasChanges(true);
            struct rlimit oldLimit;
            QVERIFY(getrlimit(RLIMIT_FSIZE, &oldLimit) == 0);
            auto limited = oldLimit;
            limited.rlim_cur = 32768;
            const auto oldHandler = std::signal(SIGXFSZ, SIG_IGN);
            QVERIFY(setrlimit(RLIMIT_FSIZE, &limited) == 0);
            const bool saved = w->saveAs(target, &err);
            const int restored = setrlimit(RLIMIT_FSIZE, &oldLimit);
            std::signal(SIGXFSZ, oldHandler);
            QVERIFY(restored == 0);
            QVERIFY2(!saved, "Engine short write must not report Save success");
            QVERIFY2(err.contains(QStringLiteral("write the model")), qPrintable(err));
            QVERIFY2(err.contains(QStringLiteral("Cannot ")), qPrintable(err)); // engine reason
            QVERIFY(w->hasChanges());
            QCOMPARE(w->modelLayer()->modelFilePath(), source);
            QVERIFY(output.open(QIODevice::ReadOnly));
            QCOMPARE(output.readAll(), original);
            output.close();
            QVERIFY2(w->saveAs(target, &err), qPrintable(err));
            QVERIFY(!w->hasChanges());
            QCOMPARE(w->modelLayer()->modelFilePath(), target);
            auto *reopened = openWindow(target, &err);
            QVERIFY2(reopened, qPrintable(err));
            reopened->deleteLater();
            w->deleteLater();
        }
#endif
    }

    /** @brief Verify an oversized external-mesh snapshot cannot partially publish under a POSIX file-size limit.
     * Runs in an isolated child with a 20-second parent timeout, limits writes to 32768 bytes, restores the limit and SIGXFSZ handler, and checks original mesh bytes, source identity and pending elevation survive. Other platforms skip and the child log is retained. */
    void externalMesh_shortWriteFailsSave()
    {
#ifndef Q_OS_UNIX
        QSKIP("Short-write injection uses POSIX per-process file-size limits");
#else
        if (!qEnvironmentVariableIsSet("SWMMVIS_MESH_SHORT_WRITE_CHILD")) {
            QProcess child;
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("SWMMVIS_MESH_SHORT_WRITE_CHILD"), QStringLiteral("1"));
            child.setProcessEnvironment(env);
            child.setProcessChannelMode(QProcess::MergedChannels);
            child.start(QCoreApplication::applicationFilePath(),
                        {QStringLiteral("externalMesh_shortWriteFailsSave")});
            QVERIFY(child.waitForFinished(20000));
            const QByteArray report = child.readAll();
            QFile log(outDir() + QStringLiteral("/mesh_short_write_child.log"));
            QVERIFY(log.open(QIODevice::WriteOnly));
            log.write(report);
            QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
                     report.constData());
            return;
        }
        const auto original =
            mesh::InpMeshReader::read(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                                          .filePath(QStringLiteral("mesh_async_fixture.inp")));
        QVERIFY(original.hasMesh);
        const QString deck = outDir() + QStringLiteral("/mesh_short_write.inp");
        const QString external = outDir() + QStringLiteral("/mesh_short_write.2dm");
        const QString target = outDir() + QStringLiteral("/mesh_short_write_saved.inp");
        QVERIFY(writeDeck(deck, false));
        QString err;
        QVERIFY(mesh::InpMeshWriter::writeExternal(deck, external, original.mesh, {}, 0.035, &err));
        auto *w = openWindow(deck, &err);
        QVERIFY2(w, qPrintable(err));
        auto *layer = new SWMM2DMeshLayer(original.mesh, external);
        layer->setExternalMesh(true);
        layer->setActiveMesh(true);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer, true);
        QVERIFY(layer->applyMeshVertexZ(0, 1234.5));
        w->setHasChanges(true);
        // The external snapshot exceeds the per-process limit. Staging it
        // must fail before the engine or final project files are published.
        QFile padded(external);
        QVERIFY(padded.open(QIODevice::Append));
        const QByteArray padding = "\n[UNOWNED_SECTION]\n;; " + QByteArray(131072, 'x') + "\n";
        QCOMPARE(padded.write(padding), padding.size());
        padded.close();
        QVERIFY(padded.open(QIODevice::ReadOnly));
        const QByteArray originalBytes = padded.readAll();
        padded.close();
        struct rlimit oldLimit;
        QVERIFY(getrlimit(RLIMIT_FSIZE, &oldLimit) == 0);
        auto limited = oldLimit;
        limited.rlim_cur = 32768;
        const auto oldHandler = std::signal(SIGXFSZ, SIG_IGN);
        QVERIFY(setrlimit(RLIMIT_FSIZE, &limited) == 0);
        const bool saved = w->saveAs(target, &err);
        const int restored = setrlimit(RLIMIT_FSIZE, &oldLimit);
        std::signal(SIGXFSZ, oldHandler);
        QVERIFY(restored == 0);
        QVERIFY(!saved);
        QVERIFY2(err.contains(QStringLiteral("stage the external mesh")), qPrintable(err));
        QVERIFY(err.contains(external));
        QVERIFY(w->hasChanges());
        QVERIFY(layer->hasUnsavedMeshEdits());
        QCOMPARE(w->modelLayer()->modelFilePath(), deck);
        QCOMPARE(layer->mesh().vertices[0].z, 1234.5);
        QVERIFY(padded.open(QIODevice::ReadOnly));
        QCOMPARE(padded.readAll(), originalBytes);
        w->deleteLater();
#endif
    }

    /** @brief Verify a boundary group too long to stage fails Save, names the model and preserves the original mesh.
     * An isolated POSIX child uses a large boundary group and a 32768-byte limit, restores process limits/signals, checks pending state, then shortens the group and verifies retry saves its boundary and elevation. Parent waits twenty seconds; other platforms skip. */
    void externalMesh_lateBoundaryFailurePreservesFile()
    {
#ifndef Q_OS_UNIX
        QSKIP("Short-write injection uses POSIX per-process file-size limits");
#else
        if (!qEnvironmentVariableIsSet("SWMMVIS_MESH_BOUNDARY_FAILURE_CHILD")) {
            QProcess child;
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("SWMMVIS_MESH_BOUNDARY_FAILURE_CHILD"), QStringLiteral("1"));
            child.setProcessEnvironment(env);
            child.setProcessChannelMode(QProcess::MergedChannels);
            child.start(QCoreApplication::applicationFilePath(),
                        {QStringLiteral("externalMesh_lateBoundaryFailurePreservesFile")});
            QVERIFY(child.waitForFinished(20000));
            const QByteArray report = child.readAll();
            QFile log(outDir() + QStringLiteral("/mesh_boundary_failure_child.log"));
            QVERIFY(log.open(QIODevice::WriteOnly));
            log.write(report);
            QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
                     report.constData());
            return;
        }
        const auto original =
            mesh::InpMeshReader::read(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                                          .filePath(QStringLiteral("mesh_async_fixture.inp")));
        QVERIFY(original.hasMesh);
        const QString deck = outDir() + QStringLiteral("/mesh_boundary_failure.inp");
        const QString external = outDir() + QStringLiteral("/mesh_boundary_failure.2dm");
        const QString target = outDir() + QStringLiteral("/mesh_boundary_failure_saved.inp");
        QVERIFY(writeDeck(deck, false));
        QString err;
        QVERIFY(mesh::InpMeshWriter::writeExternal(deck, external, original.mesh, {}, 0.035, &err));
        auto *w = openWindow(deck, &err);
        QVERIFY2(w, qPrintable(err));
        auto *layer = new SWMM2DMeshLayer(original.mesh, external);
        layer->setExternalMesh(true);
        layer->setActiveMesh(true);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer, true);
        QVERIFY(layer->applyMeshVertexZ(0, 1234.5));
        w->setHasChanges(true);
        // The engine first writes the mesh inline into the staged model, and
        // the GUI hands it boundary groups (81c9b492d), so the long group makes
        // the model write exceed the limit before the mesh patch runs. The
        // staged model holds the deck plus the mesh, so no limit fails only
        // the later mesh patch. A failed Save must retain the original mesh.
        auto &bc = layer->edgeBCsMutable()[mesh::edgeSlot(0, 2)];
        bc.type = mesh::MeshBCTypes::Type::SpecifiedFlowConst;
        bc.flow = 0.125;
        bc.group = QString(131072, QChar('x'));
        QFile originalFile(external);
        QVERIFY(originalFile.open(QIODevice::ReadOnly));
        const QByteArray originalBytes = originalFile.readAll();
        originalFile.close();
        QVERIFY(originalBytes.size() < 32768);
        struct rlimit oldLimit;
        QVERIFY(getrlimit(RLIMIT_FSIZE, &oldLimit) == 0);
        auto limited = oldLimit;
        limited.rlim_cur = 32768;
        const auto oldHandler = std::signal(SIGXFSZ, SIG_IGN);
        QVERIFY(setrlimit(RLIMIT_FSIZE, &limited) == 0);
        const bool saved = w->saveAs(target, &err);
        const int restored = setrlimit(RLIMIT_FSIZE, &oldLimit);
        std::signal(SIGXFSZ, oldHandler);
        QVERIFY(restored == 0);
        QVERIFY(!saved);
        QVERIFY2(err.contains(QStringLiteral("mesh")), qPrintable(err));
        QVERIFY2(err.contains(target), qPrintable(err));
        QVERIFY(w->hasChanges());
        QVERIFY(layer->hasUnsavedMeshEdits());
        QCOMPARE(w->modelLayer()->modelFilePath(), deck);
        QCOMPARE(layer->mesh().vertices[0].z, 1234.5);
        QVERIFY(originalFile.open(QIODevice::ReadOnly));
        QCOMPARE(originalFile.readAll(), originalBytes);
        originalFile.close();
        bc.group = QStringLiteral("corridor_outlet");
        QVERIFY2(w->saveAs(target, &err), qPrintable(err));
        QVERIFY(!w->hasChanges());
        QVERIFY(!layer->hasUnsavedMeshEdits());
        const auto back = mesh::InpMeshReader::read(target);
        QVERIFY(back.hasMesh);
        QCOMPARE(back.mesh.vertices[0].z, 1234.5);
        QCOMPARE(back.edgeBCs[mesh::edgeSlot(0, 2)].group, QStringLiteral("corridor_outlet"));
        w->deleteLater();
#endif
    }

    /** @brief Register missing, directory, empty and mismatched-topology active meshes, including inline topology mismatch. */
    void meshFailure_keepsPendingState_data()
    {
        QTest::addColumn<int>("failure");
        QTest::newRow("missing-active-external") << 0;
        QTest::newRow("external-is-directory") << 1;
        QTest::newRow("empty-external") << 2;
        QTest::newRow("external-topology-mismatch") << 3;
        QTest::newRow("inline-topology-mismatch") << 4;
    }

    /** @brief Verify mesh preparation failure preserves destination bytes, project identity, pending edits and completion silence.
     * Checks a missing active mesh never falls back to an unrelated layer; repairs missing/directory/empty external files and verifies retry, while topology-mismatch rows remain rejected. */
    void meshFailure_keepsPendingState()
    {
        QFETCH(int, failure);
        const QString dir = outDir() + QStringLiteral("/mesh_failure_%1").arg(failure);
        QVERIFY(QDir().mkpath(dir));
        const QString deck = dir + QStringLiteral("/source.inp");
        const QString target = dir + QStringLiteral("/save_as.inp");
        const QString external = dir + QStringLiteral("/active.2dm");
        QFile fixture(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                          .filePath(QStringLiteral("mesh_async_fixture.inp")));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const QByteArray bytes = fixture.readAll();
        QFile copy(deck);
        QVERIFY(copy.open(QIODevice::WriteOnly));
        QCOMPARE(copy.write(bytes), bytes.size());
        copy.close();
        const auto original = mesh::InpMeshReader::read(deck);
        QVERIFY(original.hasMesh);
        QVERIFY(original.mesh.triangles.size() > 1);
        QString err;
        if (QFileInfo(external).isDir())
            QVERIFY(QDir().rmdir(external));
        if (failure != 4)
            QVERIFY2(
                mesh::InpMeshWriter::writeExternal(deck, external, original.mesh, {}, 0.035, &err),
                qPrintable(err));
        auto *w = openWindow(deck, &err);
        QVERIFY2(w, qPrintable(err));
        auto edited = original.mesh;
        if (failure >= 3)
            edited.triangles.removeLast();
        auto *layer = new SWMM2DMeshLayer(edited, failure == 4 ? deck : external);
        layer->setExternalMesh(failure != 4);
        layer->setActiveMesh(true);
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer, true);
        QVERIFY(layer->applyMeshVertexZ(0, 1234.5));
        w->setHasChanges(true);
        // A missing active mesh must never cause a switch to another valid
        // external layer. Its files are unrelated to this Save.
        if (failure == 0) {
            const QString fallback = dir + QStringLiteral("/other.2dm");
            QFile other(fallback);
            QVERIFY(other.open(QIODevice::WriteOnly));
            other.write(mesh::InpMeshWriter::buildSectionText(original.mesh, {}).toUtf8());
            other.close();
            auto *otherLayer = new SWMM2DMeshLayer(original.mesh, fallback);
            otherLayer->setExternalMesh(true);
            w->canvas()->addLayer(otherLayer, false);
            w->attachMeshLayer(otherLayer, true);
        }
        if (failure <= 1) {
            QVERIFY(QFile::remove(external));
            if (failure == 1)
                QVERIFY(QDir().mkpath(external));
        } else if (failure == 2) {
            QFile empty(external);
            QVERIFY(empty.open(QIODevice::WriteOnly));
            empty.close();
        }
        const QByteArray targetSentinel = ";; previous Save As target must survive preflight\n";
        QFile before(target);
        QVERIFY(before.open(QIODevice::WriteOnly));
        QCOMPARE(before.write(targetSentinel), targetSentinel.size());
        before.close();
        const QString originalPath = w->modelLayer()->modelFilePath();
        QSignalSpy pathChanged(w->modelLayer(), &SWMMModelLayer::modelFilePathChanged);
        QSignalSpy dirty(w, &SWMMVisProjectWindow::hasChangesChanged);
        QSignalSpy completed(w, &SWMMVisProjectWindow::saveCompletedWithEngineWarnings);
        QVERIFY2(!w->saveAs(target, &err), "A failed mesh stage must fail the whole Save");
        QVERIFY(err.contains(failure == 4 ? target : external));
        QVERIFY(w->hasChanges());
        QVERIFY(layer->hasUnsavedMeshEdits());
        QCOMPARE(layer->mesh().vertices[0].z, 1234.5);
        QCOMPARE(w->modelLayer()->modelFilePath(), originalPath);
        QCOMPARE(pathChanged.count(), 0);
        QCOMPARE(completed.count(), 0);
        for (const auto &change : dirty)
            QVERIFY(change[0].toBool());
        // Every preparation failure, including a late mesh-patch mismatch,
        // must leave the last saved model unchanged.
        {
            QFile untouched(target);
            QVERIFY(untouched.open(QIODevice::ReadOnly));
            QCOMPARE(untouched.readAll(), targetSentinel);
        }
        if (failure <= 2) {
            QFile after(target);
            QVERIFY(after.open(QIODevice::ReadOnly));
            QCOMPARE(after.readAll(), targetSentinel);
            after.close();
            if (failure == 1)
                QVERIFY(QDir().rmdir(external));
            QFile repaired(external);
            QVERIFY(repaired.open(QIODevice::WriteOnly));
            const QByteArray meshBytes =
                mesh::InpMeshWriter::buildSectionText(original.mesh, {}).toUtf8();
            QCOMPARE(repaired.write(meshBytes), meshBytes.size());
            repaired.close();
            err.clear();
            QVERIFY2(w->saveAs(target, &err), qPrintable(err));
            QVERIFY(!w->hasChanges());
            QVERIFY(!layer->hasUnsavedMeshEdits());
            QCOMPARE(w->modelLayer()->modelFilePath(), target);
            const auto saved = mesh::InpMeshReader::read(target);
            QVERIFY(saved.hasMesh);
            QCOMPARE(saved.mesh.vertices[0].z, 1234.5);
        }
        w->deleteLater();
    }

    /** @brief Register Save, Save As and untitled Save As with an obstructed settings destination. */
    void sidecarFailure_keepsPendingState_data()
    {
        QTest::addColumn<int>("kind");
        QTest::newRow("save") << 0;
        QTest::newRow("save-as") << 1;
        QTest::newRow("untitled-save-as") << 2;
    }

    /** @brief Verify settings staging failure preserves source bytes, project identity, untitled state and pending mesh/notes edits.
     * Removes the directory obstruction, retries, and checks adopted paths, cleared dirty state, serialized notes/session path and saved elevation. */
    void sidecarFailure_keepsPendingState()
    {
        QFETCH(int, kind);
        const QString dir = outDir() + QStringLiteral("/failure_%1").arg(kind);
        QVERIFY(QDir().mkpath(dir));
        const QString deck = dir + QStringLiteral("/source.inp");
        QFile fixture(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                          .filePath(QStringLiteral("mesh_async_fixture.inp")));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        QFile copy(deck);
        QVERIFY(copy.open(QIODevice::WriteOnly));
        const QByteArray bytes = fixture.readAll();
        QCOMPARE(copy.write(bytes), bytes.size());
        copy.close();
        QString why;
        auto *w = openWindow(deck, &why);
        QVERIFY2(w, qPrintable(why));
        const auto read = mesh::InpMeshReader::read(deck);
        QVERIFY(read.hasMesh);
        auto *layer = new SWMM2DMeshLayer(read.mesh, read.sourcePath);
        if (!read.edgeBCs.isEmpty())
            layer->edgeBCsMutable() = read.edgeBCs;
        w->canvas()->addLayer(layer, false);
        w->attachMeshLayer(layer, true);
        QVERIFY(layer->applyMeshVertexZ(0, 1234.5));
        w->setNotesHtml(QStringLiteral("<p>Unsaved styling and project notes</p>"));
        w->setHasChanges(true);
        if (kind == 2)
            w->markUntitled();
        const QString originalPath = w->modelLayer()->modelFilePath();
        const QString originalName = w->modelLayer()->name();
        const QString target = kind == 0 ? deck : dir + QStringLiteral("/saved.inp");
        const QString sidecar = ProjectSerializer::sidecarPathFor(target);
        if (QFileInfo(sidecar).isFile())
            QVERIFY(QFile::remove(sidecar));
        QVERIFY(QDir().mkpath(sidecar)); // deterministic write failure on all platforms
        QSignalSpy dirty(w, &SWMMVisProjectWindow::hasChangesChanged);
        QSignalSpy pathChanged(w->modelLayer(), &SWMMModelLayer::modelFilePathChanged);
        QString err;
        QVERIFY(!w->saveAs(target, &err));
        QVERIFY(err.contains(sidecar));
        QFile unchanged(deck);
        QVERIFY(unchanged.open(QIODevice::ReadOnly));
        QCOMPARE(unchanged.readAll(), bytes);
        if (kind != 0)
            QVERIFY(!QFileInfo::exists(target));
        QVERIFY(w->hasChanges());
        QVERIFY(layer->hasUnsavedMeshEdits());
        QCOMPARE(w->modelLayer()->modelFilePath(), originalPath);
        QCOMPARE(w->modelLayer()->name(), originalName);
        QCOMPARE(w->isUntitled(), kind == 2);
        QCOMPARE(pathChanged.count(), 0);
        for (const auto &change : dirty)
            QVERIFY(change[0].toBool());

        // Removing the obstruction allows a retry; only this successful save
        // adopts the target path and clears both project and mesh dirty flags.
        QVERIFY(QDir().rmdir(sidecar));
        err.clear();
        QVERIFY2(w->saveAs(target, &err), qPrintable(err));
        QVERIFY(!w->hasChanges());
        QVERIFY(!layer->hasUnsavedMeshEdits());
        QVERIFY(!w->isUntitled());
        QCOMPARE(w->modelLayer()->modelFilePath(), target);
        QCOMPARE(pathChanged.count(), kind == 0 ? 0 : 1);
        QFile saved(sidecar);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        const auto root = QJsonDocument::fromJson(saved.readAll()).object();
        const auto session = root[QStringLiteral("sessions")].toArray().first().toObject();
        QCOMPARE(QDir(QFileInfo(sidecar).absolutePath())
                     .absoluteFilePath(session[QStringLiteral("inpPath")].toString()),
                 QFileInfo(target).absoluteFilePath());
        QCOMPARE(session[QStringLiteral("notesHtml")].toString(), w->notesHtml());
        const auto meshBack = mesh::InpMeshReader::read(target);
        QVERIFY(meshBack.hasMesh);
        QCOMPARE(meshBack.mesh.vertices[0].z, 1234.5);
        w->deleteLater();
    }

    /** @brief Verify the production Save command presents a critical modal containing the settings failure path.
     * Hosts the project in the real MDI window, polls and dismisses the active modal every ten milliseconds, checks dirty state, then removes the obstruction and clears dirty state for teardown. */
    void saveCommand_showsFailure()
    {
        const QString deck = outDir() + QStringLiteral("/save_command.inp");
        QVERIFY(writeDeck(deck, false));
        QString why;
        auto *w = openWindow(deck, &why);
        QVERIFY2(w, qPrintable(why));
        const QString sidecar = ProjectSerializer::sidecarPathFor(deck);
        if (QFileInfo(sidecar).isFile())
            QVERIFY(QFile::remove(sidecar));
        QVERIFY(QDir().mkpath(sidecar));
        SWMMVis host;
        auto *mdi = host.findChild<QMdiArea *>();
        QVERIFY(mdi);
        mdi->addSubWindow(w);
        host.show();
        w->show();
        mdi->setActiveSubWindow(w);
        w->setHasChanges(true);
        QString message;
        bool sawCriticalMessage = false;
        // Inspect and dismiss the real modal opened by the production Save
        // command; an unexpected Save As dialog is dismissed but fails below.
        QTimer dismissDialog;
        connect(&dismissDialog, &QTimer::timeout, &host, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (auto *box = qobject_cast<QMessageBox *>(dialog)) {
                message = box->text();
                sawCriticalMessage = box->icon() == QMessageBox::Critical;
            }
            dialog->reject();
        });
        dismissDialog.start(10);
        QVERIFY(QMetaObject::invokeMethod(&host, "onSaveProject", Qt::DirectConnection));
        dismissDialog.stop();
        // macOS ignores QMessageBox window titles; assert the actual error
        // content and severity rather than a platform-specific decoration.
        QVERIFY(sawCriticalMessage);
        QVERIFY(message.contains(sidecar));
        QVERIFY(w->hasChanges());
        QVERIFY(QDir().rmdir(sidecar));
        w->setHasChanges(false);
    }

    /** @brief Verify atomic settings serialization preserves existing bytes on a POSIX short write.
     * Runs an isolated child with a 20-second parent timeout, limits writes to 512 bytes for oversized notes, restores the file-size limit and SIGXFSZ handler, and checks false/error plus original bytes. Other platforms skip; retains the child report. */
    void atomicSidecar_shortWritePreservesOriginal()
    {
#ifndef Q_OS_UNIX
        QSKIP("Short-write injection uses POSIX per-process file-size limits");
#else
        if (!qEnvironmentVariableIsSet("SWMMVIS_SHORT_WRITE_CHILD")) {
            QProcess child;
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("SWMMVIS_SHORT_WRITE_CHILD"), QStringLiteral("1"));
            child.setProcessEnvironment(env);
            child.setProcessChannelMode(QProcess::MergedChannels);
            child.start(QCoreApplication::applicationFilePath(),
                        {QStringLiteral("atomicSidecar_shortWritePreservesOriginal")});
            QVERIFY(child.waitForFinished(20000));
            const QByteArray report = child.readAll();
            QFile log(outDir() + QStringLiteral("/short_write_child.log"));
            QVERIFY(log.open(QIODevice::WriteOnly));
            log.write(report);
            QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
                     report.constData());
            return;
        }
        const QString deck = outDir() + QStringLiteral("/short_write.inp");
        QVERIFY(writeDeck(deck, false));
        QString why;
        auto *w = openWindow(deck, &why);
        QVERIFY2(w, qPrintable(why));
        w->setNotesHtml(QString(8192, QLatin1Char('x')));
        const QString sidecar = ProjectSerializer::sidecarPathFor(deck);
        const QByteArray original = "{\"previous\":\"project must survive\"}\n";
        QFile before(sidecar);
        QVERIFY(before.open(QIODevice::WriteOnly));
        QCOMPARE(before.write(original), original.size());
        before.close();
        struct rlimit oldLimit;
        QVERIFY(getrlimit(RLIMIT_FSIZE, &oldLimit) == 0);
        auto limited = oldLimit;
        limited.rlim_cur = 512;
        const auto oldHandler = std::signal(SIGXFSZ, SIG_IGN);
        QVERIFY(setrlimit(RLIMIT_FSIZE, &limited) == 0);
        QString err;
        const bool saved = ProjectSerializer::saveToFile(sidecar, w, &err);
        const int restored = setrlimit(RLIMIT_FSIZE, &oldLimit);
        std::signal(SIGXFSZ, oldHandler);
        QVERIFY(restored == 0);
        QFile after(sidecar);
        QVERIFY(after.open(QIODevice::ReadOnly));
        const auto actual = after.readAll();
        QVERIFY2(!saved, "A short write must not report success");
        QVERIFY(!err.isEmpty());
        QCOMPARE(actual, original);
        w->deleteLater();
#endif
    }

    /*! Embedded reaction sections used to be dropped on save, with a "lost from this save"
     *  warning on the window (2026-08-27). The engine now writes the reaction system back into
     *  the deck, so this gate became the round trip its predecessor asked for: the sections
     *  and their authored values come back, and the save warns about nothing. */
    /** @brief Verify saving embedded reaction sections keeps them, with the authored solver and
     * species, and reports no warning list or warning-completion signal. */
    void embeddedSections_roundTripOnSave()
    {
        const QString deck = outDir() + QStringLiteral("/sw_embed.inp");
        QVERIFY(writeDeck(deck, /*withEmbedded=*/true));
        QString why;
        SWMMVisProjectWindow *w = openWindow(deck, &why);
        QVERIFY2(w, qPrintable(why));

        QSignalSpy spy(w, &SWMMVisProjectWindow::saveCompletedWithEngineWarnings);
        QString err;
        const QString saved = outDir() + QStringLiteral("/sw_embed_saved.inp");
        QVERIFY2(w->saveAs(saved, &err), qPrintable(err));

        QVERIFY2(w->lastSaveWarnings().isEmpty(),
                 qPrintable(w->lastSaveWarnings().join(QStringLiteral("; "))));
        QCOMPARE(spy.count(), 0);

        QFile f(saved);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString text = QString::fromUtf8(f.readAll());
        QVERIFY(text.contains(QStringLiteral("[REACTION_OPTIONS]")));
        QVERIFY(text.contains(QStringLiteral("[REACTION_SPECIES]")));
        QVERIFY(text.contains(QRegularExpression(QStringLiteral("(?m)^SOLVER\\s+RK5\\s*$"))));
        QVERIFY(text.contains(QRegularExpression(QStringLiteral("(?m)^BULK\\s+A\\s+MG\\b"))));
    }

    /*! Lesson-148 guard: a clean save must warn about NOTHING — no signal,
     *  empty lastSaveWarnings(). A notice that fires on every save is one
     *  users learn to ignore, which re-creates the silence. */
    /** @brief Verify a deck without embedded reaction sections saves with an empty warning list and no warning-completion signal. */
    void cleanSave_staysSilent()
    {
        const QString deck = outDir() + QStringLiteral("/sw_clean.inp");
        QVERIFY(writeDeck(deck, /*withEmbedded=*/false));
        QString why;
        SWMMVisProjectWindow *w = openWindow(deck, &why);
        QVERIFY2(w, qPrintable(why));

        QSignalSpy spy(w, &SWMMVisProjectWindow::saveCompletedWithEngineWarnings);
        QString err;
        QVERIFY2(w->saveAs(outDir() + QStringLiteral("/sw_clean_saved.inp"), &err),
                 qPrintable(err));

        QVERIFY(w->lastSaveWarnings().isEmpty());
        QCOMPARE(spy.count(), 0);
    }

    /*! Two saves in a row: the second save's delta must not re-report the
     *  first save's warnings on top (the engine list is CUMULATIVE — the
     *  bracketing is what keeps the GUI honest about what THIS save did). */
    /** @brief Verify two saves that each warn report equal per-save warning counts.
     * The deck saves a hotstart beside itself and is saved twice into folders 18 levels deeper,
     * so each save warns that the hotstart path cannot be written relative (more than 16 '..');
     * the assertion detects cumulative warning growth rather than expecting silence. */
    void secondSave_reportsOnlyItsOwnDelta()
    {
        const QString deck = outDir() + QStringLiteral("/sw_twice.inp");
        QVERIFY(writeDeck(deck, /*withEmbedded=*/false));
        {
            QFile f(deck);
            QVERIFY(f.open(QIODevice::Append | QIODevice::Text));
            f.write("\n[FILES]\nSAVE HOTSTART \"sw_twice.hsf\"\n");
        }
        QString why;
        SWMMVisProjectWindow *w = openWindow(deck, &why);
        QVERIFY2(w, qPrintable(why));

        const auto deepFolder = [](const QString &name) {
            QString path = outDir() + QLatin1Char('/') + name;
            for (int level = 1; level <= 17; ++level)
                path += QStringLiteral("/d%1").arg(level);
            QDir().mkpath(path);
            return path;
        };
        QString err;
        QVERIFY2(w->saveAs(deepFolder(QStringLiteral("sw_twice_1")) + QStringLiteral("/saved.inp"),
                           &err),
                 qPrintable(err));
        const int firstCount = w->lastSaveWarnings().size();
        QVERIFY2(firstCount >= 1, "the first save did not warn about the hotstart path");

        QVERIFY2(w->saveAs(deepFolder(QStringLiteral("sw_twice_2")) + QStringLiteral("/saved.inp"),
                           &err),
                 qPrintable(err));
        // The hotstart is as far from the second folder, so the second save
        // legitimately warns again — but exactly as much, not cumulatively more.
        QCOMPARE(w->lastSaveWarnings().size(), firstCount);
    }
};

QTEST_MAIN(TestSaveWarnings)
#include "test_savewarnings.moc"
