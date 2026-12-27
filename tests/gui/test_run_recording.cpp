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
};

/// Run @p project through a SimulationRunner, recording it into the project when @p record.
Outcome runThrough(const QString &dir, const QString &project, bool record)
{
    const QString rpt = QDir(dir).filePath(QStringLiteral("project.rpt"));
    const QString out = QDir(dir).filePath(QStringLiteral("project.out"));
    SimulationRunner runner(1, QStringLiteral("project.gpkg"), project, rpt, out);
    if (record)
        runner.setRunRecording(project, QStringLiteral("Ada Modeler"), QString(),
                               QStringLiteral("test_run_recording"));
    QSignalSpy finished(&runner, &SimulationRunner::finished);
    QSignalSpy warnings(&runner, &SimulationRunner::warningReceived);
    runner.start();
    Outcome o;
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

QTEST_MAIN(TestRunRecording)
#include "test_run_recording.moc"
