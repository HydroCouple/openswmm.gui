/**
 * @file      test_patch_apply_model.cpp
 * @brief     A patch checked against a scenario, in each conflict mode (screen 04, G10).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The project and the patch come from patch_fixture.h: the patch is Baseline to Alt A, checked
 * against Alt B, which holds J7's move already and gives J4 another invert. Each mode applies to
 * its own copy of the project; everything stays in tests/output/patch_apply_model for review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "patch_fixture.h"

#include "history/engineobjectdescriber.h"
#include "history/patchapplymodel.h"
#include "history/scenariohistory.h"

#include <QFile>
#include <QSignalSpy>
#include <QtTest>

using namespace openswmmvis::history;
using patch_fixture::tester;

namespace
{

const QString kOutput = QStringLiteral(SCENARIO_TEST_OUTPUT);

} // namespace

class TestPatchApplyModel : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void readsTheObjectsOfThePatch();
    void conflictCardValues();
    void strictStopsAtTheConflict();
    void interactiveAppliesTheAnswers();
    void keepingTheTargetSkipsTheObject();
    void forceTakesThePatch();
    void threeWayIsRefused();
    void answeringSwitchesToInteractive();
    void reportAsMarkdown();

private:
    /// A copy of the project for one test, so each mode applies to the same state.
    QString copyOfProject(const QString &name);
    /// The patch checked against @p project (strictly, as the dialog first checks it).
    bool check(const QString &project, PatchApplyModel *model);

    QString mProject;
    QString mPatch;
    QString mR[4]; ///< Revision IDs; R1 is mR[1].
    SWMM_Engine mEngine = nullptr;
};

void TestPatchApplyModel::initTestCase()
{
    const patch_fixture::Fixture f = patch_fixture::build(kOutput + QStringLiteral("/project"),
                                                          QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(f.ok(), qPrintable(f.error));
    mProject = f.project;
    mPatch = f.patch;
    for (int i = 1; i <= 3; ++i)
        mR[i] = f.revisions[i];

    // The describer reads Alt B as the dialog's open model would.
    const QString open = copyOfProject(QStringLiteral("describer"));
    mEngine = swmm_engine_create();
    const QByteArray rpt = (kOutput + QStringLiteral("/describer/describer.rpt")).toUtf8();
    QCOMPARE(swmm_engine_open(mEngine, open.toUtf8().constData(), rpt.constData(), nullptr,
                              scenario_fixture::kGeoPackagePlugin),
             int(SWMM_OK));
}

void TestPatchApplyModel::cleanupTestCase()
{
    if (mEngine) {
        swmm_engine_close(mEngine);
        swmm_engine_destroy(mEngine);
    }
}

QString TestPatchApplyModel::copyOfProject(const QString &name)
{
    const QString dir = kOutput + QLatin1Char('/') + name;
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);
    const QString project = dir + QStringLiteral("/project.gpkg");
    return QFile::copy(mProject, project) ? project : QString();
}

bool TestPatchApplyModel::check(const QString &project, PatchApplyModel *model)
{
    PatchInfo info;
    if (!engine::inspectPatch(mPatch, &info).ok())
        return false;
    PatchReport report;
    if (!engine::checkPatch(project, mPatch, SWMM_SCN_APPLY_STRICT, {}, &report).ok())
        return false;
    SWMM_Engine e = mEngine;
    model->setPatch(info, report, scenario_fixture::readText(mPatch), QStringLiteral("Alt B"),
                    engineObjectDescriber([e] { return e; }), engineFlowUnits(e),
                    engineMapUnits(e));
    return true;
}

void TestPatchApplyModel::readsTheObjectsOfThePatch()
{
    PatchApplyModel model;
    QVERIFY(check(mProject, &model));
    QCOMPARE(model.info().title, QStringLiteral("Reroute J3 into J5 and upsize C7"));
    QCOMPARE(model.info().blocks, 7);

    QStringList rows;
    for (int row = 0; row < model.rowCount(); ++row) {
        const QModelIndex i = model.index(row);
        rows << QStringLiteral("%1|%2|%3")
                    .arg(i.data(PatchApplyModel::ObjectIdRole).toString(),
                         i.data(PatchApplyModel::SummaryRole).toString(),
                         i.data(PatchApplyModel::StatusTextRole).toString());
    }
    rows.sort();
    const QStringList expected = {
        QStringLiteral("C12|Add conduit J3 to J5, 1.5 ft|Clean"),
        QStringLiteral("C3|Remove conduit J3 to J4|Clean"),
        // C6 follows J7, and the TAGS section loses C3's tag.
        QStringLiteral("C6|Change geometry; Alt B already has this geometry|Skip"),
        QStringLiteral("C7|Diameter 3.5 to 4.0 ft; roughness 0.016 to 0.013|Clean"),
        QStringLiteral("J4|Invert elevation 4971.0 to 4970.5 ft|Conflict"),
        QStringLiteral("J7|Move 26 ft; Alt B already has this position|Skip"),
        QStringLiteral("TAGS|Section text|Clean"),
    };
    QCOMPARE(rows, expected);

    // The chips count objects; the dialog opens in Interactive because J4 conflicts.
    QCOMPARE(model.count(PatchApplyModel::Status::Clean), 4);
    QCOMPARE(model.count(PatchApplyModel::Status::Already), 2);
    QCOMPARE(model.count(PatchApplyModel::Status::Conflict), 1);
    QCOMPARE(model.mode(), PatchApplyModel::Mode::Interactive);
    QVERIFY(!model.canApply());
    QCOMPARE(model.footnote(), QStringLiteral("Resolve 1 conflict to continue."));
    QVERIFY(!model.warns());

    // The preview's shapes: the added conduit from the patch, the removed one from Alt B, J7's
    // move from the patch's two positions.
    const auto block = [&](const QString &id) {
        return model.blocks()[model.rowOf(
            id.startsWith('J') ? QStringLiteral("node") : QStringLiteral("link"), id)];
    };
    QCOMPARE(block(QStringLiteral("C12")).now.size(), 2);
    QCOMPARE(block(QStringLiteral("C3")).old.size(), 2);
    QVERIFY(block(QStringLiteral("C3")).now.isEmpty());
    QCOMPARE(block(QStringLiteral("J7")).old.size(), 1);
    QCOMPARE(block(QStringLiteral("J7")).now.size(), 1);
    QVERIFY(qAbs(block(QStringLiteral("J7")).now.front().x() - 853.598) < 1e-6);
}

void TestPatchApplyModel::conflictCardValues()
{
    PatchApplyModel model;
    QVERIFY(check(mProject, &model));
    const QVector<int> conflicts = model.conflicts();
    QCOMPARE(conflicts.size(), 1);
    const int j4 = conflicts.front();
    QCOMPARE(model.blocks()[model.rowOfChange(j4)].objectId, QStringLiteral("J4"));
    QCOMPARE(model.fieldOf(j4), QStringLiteral("Invert elevation"));
    QCOMPARE(model.expectedText(j4), QStringLiteral("4971.0"));
    QCOMPARE(model.targetText(j4), QStringLiteral("4970.0"));
    QCOMPARE(model.patchText(j4), QStringLiteral("4970.5"));
    QCOMPARE(model.unitsOf(j4), QStringLiteral("ft"));
    QVERIFY(model.canTake(j4));
    QVERIFY(model.canValue(j4));
}

void TestPatchApplyModel::strictStopsAtTheConflict()
{
    const QString project = copyOfProject(QStringLiteral("strict"));
    PatchApplyModel model;
    QVERIFY(check(project, &model));
    model.setMode(PatchApplyModel::Mode::Strict);
    QCOMPARE(model.mode(), PatchApplyModel::Mode::Strict);
    QCOMPARE(model.status(model.rowOf(QStringLiteral("node"), QStringLiteral("J4"))),
             PatchApplyModel::Status::Conflict);
    QVERIFY(!model.canApply());
    QVERIFY(model.warns());
    QCOMPARE(model.footnote(),
             QStringLiteral("Strict mode: J4 conflicts, so nothing would be written."));
    QVERIFY(model.resolutions().isEmpty());

    // The engine agrees: a strict apply writes nothing and keeps no revision.
    PatchReport report;
    const Result r =
        engine::applyPatch(project, mPatch, SWMM_SCN_APPLY_STRICT, {}, {}, tester(), &report);
    QVERIFY(!r.ok());
    QCOMPARE(report.refused, QStringLiteral("conflict"));
    QCOMPARE(report.written, 0);
    QCOMPARE(engine::readState(project).revisions.size(), 3);
}

void TestPatchApplyModel::interactiveAppliesTheAnswers()
{
    const QString project = copyOfProject(QStringLiteral("interactive"));
    PatchApplyModel model;
    QVERIFY(check(project, &model));
    QSignalSpy answers(&model, &PatchApplyModel::answersChanged);
    const int j4 = model.conflicts().front();

    // An empty value is no answer yet.
    model.setResolution(j4, SWMM_SCN_USE_VALUE, QString());
    QVERIFY(!model.isResolved(j4));
    QVERIFY(!model.canApply());
    model.setResolution(j4, SWMM_SCN_USE_VALUE, QStringLiteral("4970.2"));
    QCOMPARE(answers.count(), 2);
    QVERIFY(model.isResolved(j4));
    QCOMPARE(model.status(model.rowOfChange(j4)), PatchApplyModel::Status::Resolved);
    QCOMPARE(model.count(PatchApplyModel::Status::Resolved), 1);
    QCOMPARE(model.count(PatchApplyModel::Status::Conflict), 0);
    QVERIFY(model.canApply());
    QCOMPARE(model.footnote(),
             QStringLiteral("All conflicts resolved. 5 changes will be applied, 2 skipped."));
    const QVector<PatchResolution> answered = model.resolutions();
    QCOMPARE(answered.size(), 1);
    QCOMPARE(answered.front().change, j4);
    QCOMPARE(answered.front().choice, int(SWMM_SCN_USE_VALUE));
    QCOMPARE(answered.front().value, QStringLiteral("4970.2"));

    PatchReport report;
    const Result r = engine::applyPatch(project, mPatch, SWMM_SCN_APPLY_INTERACTIVE, answered, {},
                                        tester(), &report);
    QVERIFY2(r.ok(), qPrintable(r.error));
    QVERIFY(report.applied);
    QVERIFY(!report.revisionId.isEmpty());
    const State state = engine::readState(project);
    QCOMPARE(state.revisions.size(), 4);
    QCOMPARE(state.status.baseRevisionId, report.revisionId);
    QCOMPARE(state.status.scenario, QStringLiteral("Alt B"));

    // J4 holds the typed value.
    QVector<Change> changes;
    QVERIFY(engine::compare(project, mR[3], report.revisionId, &changes).ok());
    bool found = false;
    for (const Change &c : changes)
        if (c.objectId == QLatin1String("J4") && c.column == QLatin1String("invert_elev")) {
            QCOMPARE(c.oldValue.toDouble(), 4970.0);
            QCOMPARE(c.newValue.toDouble(), 4970.2);
            found = true;
        }
    QVERIFY(found);
}

void TestPatchApplyModel::keepingTheTargetSkipsTheObject()
{
    PatchApplyModel model;
    QVERIFY(check(mProject, &model));
    const int j4 = model.conflicts().front();
    model.setResolution(j4, SWMM_SCN_KEEP_TARGET);
    QVERIFY(model.isResolved(j4));
    QVERIFY(model.canApply());
    QCOMPARE(model.toApply(), 4);
    QCOMPARE(model.footnote(),
             QStringLiteral("All conflicts resolved. 4 changes will be applied, 3 skipped."));
}

void TestPatchApplyModel::forceTakesThePatch()
{
    const QString project = copyOfProject(QStringLiteral("force"));
    PatchApplyModel model;
    QVERIFY(check(project, &model));
    model.setMode(PatchApplyModel::Mode::Force);
    QCOMPARE(model.status(model.rowOf(QStringLiteral("node"), QStringLiteral("J4"))),
             PatchApplyModel::Status::Resolved);
    QVERIFY(model.canApply());
    QCOMPARE(model.footnote(), QStringLiteral("J4 will take the patch value (4970.5 ft); the "
                                              "report lists the overwrite."));
    QVERIFY(model.resolutions().isEmpty());

    PatchReport report;
    const Result r =
        engine::applyPatch(project, mPatch, SWMM_SCN_APPLY_FORCE, {}, {}, tester(), &report);
    QVERIFY2(r.ok(), qPrintable(r.error));
    QVERIFY(report.applied);
    QCOMPARE(report.overwritten, 1);
    QVector<Change> changes;
    QVERIFY(engine::compare(project, mR[3], report.revisionId, &changes).ok());
    bool found = false;
    for (const Change &c : changes)
        if (c.objectId == QLatin1String("J4") && c.column == QLatin1String("invert_elev")) {
            QCOMPARE(c.newValue.toDouble(), 4970.5);
            found = true;
        }
    QVERIFY(found);
}

void TestPatchApplyModel::threeWayIsRefused()
{
    PatchApplyModel model;
    QVERIFY(check(mProject, &model));
    model.setMode(PatchApplyModel::Mode::ThreeWay);
    QCOMPARE(model.mode(), PatchApplyModel::Mode::Interactive);
}

void TestPatchApplyModel::answeringSwitchesToInteractive()
{
    PatchApplyModel model;
    QVERIFY(check(mProject, &model));
    model.setMode(PatchApplyModel::Mode::Strict);
    model.setResolution(model.conflicts().front(), SWMM_SCN_TAKE_PATCH);
    QCOMPARE(model.mode(), PatchApplyModel::Mode::Interactive);
    QVERIFY(model.canApply());
    // Answers outside Interactive are kept but not sent.
    model.setMode(PatchApplyModel::Mode::Force);
    QVERIFY(model.resolutions().isEmpty());
    model.setMode(PatchApplyModel::Mode::Interactive);
    QCOMPARE(model.resolutions().size(), 1);
}

void TestPatchApplyModel::reportAsMarkdown()
{
    PatchApplyModel model;
    QVERIFY(check(mProject, &model));
    model.setResolution(model.conflicts().front(), SWMM_SCN_KEEP_TARGET);
    const QString md = model.toMarkdown();
    QVERIFY(scenario_fixture::writeText(kOutput + QStringLiteral("/check_report.md"), md));
    QVERIFY(md.startsWith(QStringLiteral("# Patch check: Reroute J3 into J5 and upsize C7\n")));
    QVERIFY(md.contains(QStringLiteral("- Mode: Interactive\n")));
    QVERIFY(md.contains(QStringLiteral("| J7 | node | Move 26 ft; Alt B already has this position "
                                       "| Skip |")));
    QVERIFY(
        md.contains(QStringLiteral("| J4 | Invert elevation | 4971.0 ft | 4970.0 ft | 4970.5 ft | "
                                   "Keep Alt B's value |")));
}

QTEST_GUILESS_MAIN(TestPatchApplyModel)
#include "test_patch_apply_model.moc"
