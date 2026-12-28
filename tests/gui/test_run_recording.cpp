/**
 * @file      test_run_recording.cpp
 * @brief     SimulationRunner keeps a run in its project's history (scenario management, G11):
 *            with setRunRecording(), a native run of a GeoPackage project names who started it
 *            and writes its results and report into the project, linked to the revision it
 *            ran, without changing the model; without it, the run is not kept.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The projects are built with the engine from site_drainage_model.inp; they, the .out, .rpt and
 * run logs stay in tests/output/run_recording for review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "scenario_fixture.h"
#include "simulation/simulationrunner.h"

#include <QFileInfo>
#include <QSignalSpy>
#include <QTest>

#include <openswmm/engine/openswmm_geopackage.h>
#include <openswmm/engine/openswmm_output.h>

using openswmmvis::history::State;

namespace
{

const QString kOutput = QStringLiteral(RUN_RECORDING_OUTPUT);

struct Outcome {
    bool success = false;
    QString message;
    QStringList warnings;
    QStringList surfaceFiles; ///< What twoDInitialized, then twoDResultsFileReady, named.
};

/// Run @p project through a SimulationRunner, recording it into the project when @p record.
Outcome runThrough(const QString &dir, const QString &project, bool record, bool hdf5 = false,
                   const QStringList &more = {})
{
    const QString rpt = QDir(dir).filePath(QStringLiteral("project.rpt"));
    const QString out = QDir(dir).filePath(QStringLiteral("project.out"));
    SimulationRunner runner(1, QStringLiteral("project.gpkg"), project, rpt, out);
    runner.setMoreResults(more);
    if (record)
        runner.setRunRecording(project, QStringLiteral("Ada Modeler"), QString(),
                               QStringLiteral("test_run_recording"), hdf5);
    Outcome o;
    QObject::connect(&runner, &SimulationRunner::twoDInitialized, &runner,
                     [&o](int, const QString &file) { o.surfaceFiles << file; });
    QObject::connect(&runner, &SimulationRunner::twoDResultsFileReady, &runner,
                     [&o](int, const QString &file) { o.surfaceFiles << file; });
    QSignalSpy finished(&runner, &SimulationRunner::finished);
    QSignalSpy warnings(&runner, &SimulationRunner::warningReceived);
    runner.start();
    if (!finished.wait(60000) && finished.isEmpty()) {
        o.message = QStringLiteral("no finished signal within 60 s");
        return o;
    }
    QCoreApplication::processEvents(); // the queued warnings
    o.success = finished.first().at(1).toBool();
    o.message = finished.first().at(3).toString();
    for (const QList<QVariant> &w : warnings)
        o.warnings << w.at(2).toString();
    return o;
}

} // namespace

class TestRunRecording : public QObject
{
    Q_OBJECT

private slots:
    void aRecordedRunIsKeptAtItsRevision();
    void anUnrecordedRunIsNotKept();
    void aRunHoldsRdiiAndLandUseSeries();
    void aRunKeepsTheChosenGroups();
    void aRunKeepsItsResultsInHdf5Files();
};

void TestRunRecording::aRecordedRunIsKeptAtItsRevision()
{
    const QString dir = kOutput + QStringLiteral("/recorded");
    scenario_fixture::Builder b(dir, QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(b.save(), qPrintable(b.error()));
    const QString base = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    QVERIFY2(!base.isEmpty(), qPrintable(b.error()));
    const State before = openswmmvis::history::engine::readState(b.project());
    QVERIFY2(before.ok(), qPrintable(before.error));

    const Outcome o = runThrough(dir, b.project(), true);
    QVERIFY2(o.success, qPrintable(o.message));
    for (const QString &w : o.warnings)
        QVERIFY2(!w.contains(QStringLiteral("not kept")), qPrintable(w));

    const State after = openswmmvis::history::engine::readState(b.project());
    QVERIFY2(after.ok(), qPrintable(after.error));
    QCOMPARE(after.runs.size(), 1);
    QCOMPARE(after.runs[0].revisionId, base);
    QVERIFY(after.runs[0].finishedAt.isValid()); // The engine stamps a run that finished.
    // The model is as it was: no writer stored, nothing to commit.
    QCOMPARE(after.status.baseRevisionId, base);
    QCOMPARE(after.status.modelHash, before.status.modelHash);
    QCOMPARE(after.revisions.size(), before.revisions.size());
    // The run's own files are written as well.
    QVERIFY(QFileInfo(QDir(dir).filePath(QStringLiteral("project.out"))).size() > 0);
    QVERIFY(QFileInfo(QDir(dir).filePath(QStringLiteral("project.rpt"))).size() > 0);
}

void TestRunRecording::anUnrecordedRunIsNotKept()
{
    const QString dir = kOutput + QStringLiteral("/unrecorded");
    scenario_fixture::Builder b(dir, QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(b.save(), qPrintable(b.error()));
    QVERIFY2(!b.commit(QStringLiteral("Imported site_drainage_model.inp")).isEmpty(),
             qPrintable(b.error()));

    const Outcome o = runThrough(dir, b.project(), false);
    QVERIFY2(o.success, qPrintable(o.message));
    const State after = openswmmvis::history::engine::readState(b.project());
    QVERIFY2(after.ok(), qPrintable(after.error));
    QCOMPARE(after.runs.size(), 0);
}

// The runner asks for the RDII and land use series itself: the files hold them, and the run still
// belongs to the user's commit.
void TestRunRecording::aRunHoldsRdiiAndLandUseSeries()
{
    const QString dir = kOutput + QStringLiteral("/series");
    scenario_fixture::Builder b(dir, QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(b.save({{QStringLiteral("^\\[REPORT\\]\\n"),
                      QStringLiteral("[HYDROGRAPHS]\nUH1 RainGage\nUH1 ALL SHORT 0.05 0.5 2\n\n"
                                     "[RDII]\nJ1 UH1 10\n\n[REPORT]\n")}}),
             qPrintable(b.error()));
    const QString base = b.commit(QStringLiteral("Imported"));
    QVERIFY2(!base.isEmpty(), qPrintable(b.error()));

    const Outcome o = runThrough(dir, b.project(), true);
    QVERIFY2(o.success, qPrintable(o.message));
    const State after = openswmmvis::history::engine::readState(b.project());
    QVERIFY2(after.ok(), qPrintable(after.error));
    QCOMPARE(after.runs.size(), 1);
    QCOMPARE(after.runs[0].revisionId, base);
    QCOMPARE(after.revisions.size(), 1);

    const SWMM_Output out =
        swmm_output_open((dir + QStringLiteral("/project.out")).toUtf8().constData());
    QVERIFY(out);
    const int columns = swmm_output_column_count(out);
    swmm_output_close(out);
    QVERIFY(columns > 0);

    const SWMM_Gpkg gpkg = swmm_gpkg_open(b.project().toUtf8().constData());
    QVERIFY(gpkg);
    for (const char *type : {"RDII", "COVERAGE"}) {
        SWMM_GpkgResultObjects objects = nullptr;
        swmm_gpkg_result_objects(gpkg, after.runs[0].id.toUtf8().constData(), type, &objects);
        const int count = objects ? swmm_gpkg_result_object_count(objects) : 0;
        swmm_gpkg_result_objects_free(objects);
        QVERIFY2(count > 0, type);
    }
    swmm_gpkg_close(gpkg);
}

// The groups chosen for the project are in the .out; the model, and so its revision, stay as they are.
void TestRunRecording::aRunKeepsTheChosenGroups()
{
    const QString dir = kOutput + QStringLiteral("/more_results");
    scenario_fixture::Builder b(dir, QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(b.save(), qPrintable(b.error()));
    const QString base = b.commit(QStringLiteral("Imported"));
    QVERIFY2(!base.isEmpty(), qPrintable(b.error()));
    const auto variables = [&dir] {
        QStringList names;
        const SWMM_Output out =
            swmm_output_open((dir + QStringLiteral("/project.out")).toUtf8().constData());
        for (int i = 0; i < swmm_output_column_count(out); ++i) {
            SWMM_OutputColumn c{};
            if (swmm_output_get_column(out, i, &c) == 0)
                names << QString::fromUtf8(c.variable);
        }
        swmm_output_close(out);
        return names;
    };
    Outcome o = runThrough(dir, b.project(), true);
    QVERIFY2(o.success, qPrintable(o.message));
    QVERIFY(!variables().contains(QStringLiteral("inflow_runoff")));
    o = runThrough(dir, b.project(), true, false,
                   {QStringLiteral("INFLOWS"), QStringLiteral("REGIME")});
    QVERIFY2(o.success, qPrintable(o.message));
    QVERIFY(variables().contains(QStringLiteral("inflow_runoff")));
    QVERIFY(variables().contains(QStringLiteral("froude")));
    QVERIFY(!variables().contains(QStringLiteral("ponded_depth")));
    const State after = openswmmvis::history::engine::readState(b.project());
    QCOMPARE(after.runs.size(), 2);
    for (const auto &run : after.runs)
        QCOMPARE(run.revisionId, base);
}

// The same model, each store in turn: the HDF5 run has its own time series and 2D files, the runner
// names that 2D file, and the project reads both runs alike.
void TestRunRecording::aRunKeepsItsResultsInHdf5Files()
{
    const QString dir = kOutput + QStringLiteral("/hdf5");
    QDir(dir).removeRecursively();
    scenario_fixture::Builder b(dir, QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(
        b.save({{QStringLiteral("^\\[REPORT\\]\n"),
                 QStringLiteral("[2D_OPTIONS]\nINTEGRATOR EXPLICIT\nREPORT_2D YES\n"
                                "OUTPUT_FILE model.2d.h5\n\n[2D_VERTICES]\n0 0 4900\n10 0 4900\n"
                                "10 10 4900\n0 10 4900\n\n[2D_TRIANGLES]\n0 1 2 0.03 0.5\n"
                                "0 2 3 0.03 0.5\n\n[REPORT]\n")}}),
        qPrintable(b.error()));
    const QString base = b.commit(QStringLiteral("With a mesh"));
    QVERIFY2(!base.isEmpty(), qPrintable(b.error()));
    const QString named = QDir(dir).filePath(QStringLiteral("model.2d.h5"));

    const Outcome hdf5 = runThrough(dir, b.project(), true, true);
    QVERIFY2(hdf5.success, qPrintable(hdf5.message));
    for (const QString &w : hdf5.warnings)
        QVERIFY2(!w.contains(QStringLiteral("not kept")), qPrintable(w));
    QVERIFY(!QFileInfo::exists(named)); // the model's own file is left alone
    QCOMPARE(hdf5.surfaceFiles.size(), 2);
    QVERIFY(hdf5.surfaceFiles[0].isEmpty());
    const QString own = hdf5.surfaceFiles[1];
    QVERIFY2(QFileInfo(own).size() > 0, qPrintable(own));

    State state = openswmmvis::history::engine::readState(b.project());
    QCOMPARE(state.runs.size(), 1);
    const QString first = state.runs[0].id;
    QCOMPARE(state.runs[0].revisionId, base); // a 2D model that was not edited
    QCOMPARE(QFileInfo(openswmmvis::history::engine::runSurfaceFile(b.project(), first)),
             QFileInfo(own));

    const Outcome gpkg = runThrough(dir, b.project(), true);
    QVERIFY2(gpkg.success, qPrintable(gpkg.message));
    QCOMPARE(gpkg.surfaceFiles.size(), 1);
    QCOMPARE(QFileInfo(gpkg.surfaceFiles[0]), QFileInfo(named));
    state = openswmmvis::history::engine::readState(b.project());
    QCOMPARE(state.runs.size(), 2);
    const auto &other = state.runs[state.runs[0].id == first ? 1 : 0];
    const QString second = other.id;
    QCOMPARE(other.revisionId, base); // where the results go is no part of the model
    QVERIFY(openswmmvis::history::engine::runSurfaceFile(b.project(), second).isEmpty());

    // Clean up and export know what lies beside the project. Runs of a scenario's current revision
    // are kept, so there is a later one.
    QVERIFY2(b.save({{QStringLiteral("0 2 3 0\\.03 0\\.5"), QStringLiteral("0 2 3 0.04 0.5")}}),
             qPrintable(b.error()));
    QVERIFY2(!b.commit(QStringLiteral("Rougher")).isEmpty(), qPrintable(b.error()));
    openswmmvis::history::PruneReport report;
    openswmmvis::history::PruneOptions options;
    options.runsOlderThanDays = 0;
    QVERIFY(openswmmvis::history::engine::checkPrune(b.project(), options, &report).ok());
    QCOMPARE(report.runs.size(), 2);
    for (const auto &run : report.runs) {
        QCOMPARE(run.fileBytes > 0, run.id == first);
        QVERIFY(run.bytes >= run.fileBytes);
    }
    openswmmvis::history::ExportReport exported;
    QVERIFY(openswmmvis::history::engine::checkExport(b.project(), &exported).ok());
    QVERIFY(exported.resultFileBytes > 0);
}

QTEST_MAIN(TestRunRecording)
#include "test_run_recording.moc"
