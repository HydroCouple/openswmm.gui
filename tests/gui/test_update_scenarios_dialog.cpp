/**
 * @file      test_update_scenarios_dialog.cpp
 * @brief     History › Update from Baseline… (screen 05, G14), on real dry runs and updates.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The project comes from update_fixture.h: clean scenarios, two with the same conflict, one up to
 * date, a child and the open one with uncommitted edits. The test checks the plan the model makes
 * of the engine's dry runs (outcomes, inclusion, answers across methods), updates and undoes a
 * copy of the project through the engine and the service, and drives the dialog as a person
 * would. Light and dark captures go to tests/output/scenario_dialogs for the conformance review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "update_fixture.h"

#include "dialog_a11y_checks.h"
#include "history/engineobjectdescriber.h"
#include "history/scenarioservice.h"
#include "history/updateplanmodel.h"
#include "ui/dialogs/updatescenariosdialog.h"
#include "ui/theme/thememanager.h"

#include <QCheckBox>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalSpy>
#include <QTableView>
#include <QTest>

using namespace openswmmvis::history;
using openswmmvis::ui::ThemeManager;
using openswmmvis::ui::UpdateScenariosDialog;
using Outcome = UpdatePlanModel::Outcome;

namespace
{

const QString kOutput = QStringLiteral(SCENARIO_TEST_OUTPUT);
const QString kDialogs = QStringLiteral(SCENARIO_DIALOG_OUTPUT);
const QString kBaseline = QStringLiteral("Baseline");

template <typename T> T *child(QWidget &parent, const char *name)
{
    T *w = parent.findChild<T *>(QLatin1String(name));
    if (!w)
        qFatal("no child %s", name);
    return w;
}

QString headOf(const State &state, const QString &scenario)
{
    for (const ScenarioRef &ref : state.refs)
        if (ref.isScenario() && ref.name == scenario)
            return ref.revisionId;
    return {};
}

/// A copy of the fixture's project in @p name under the test's output, for a test that writes.
QString copyOf(const QString &project, const QString &name)
{
    const QString dir = kOutput + QLatin1Char('/') + name;
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);
    const QString copy = dir + QStringLiteral("/project.gpkg");
    return QFile::copy(project, copy) ? copy : QString();
}

} // namespace

class TestUpdateScenariosDialog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void dryRunFindsEveryOutcome();
    void anAnswerCarriesToTheSameConflictAndAcrossMethods();
    void leavingOutAScenarioLeavesOutItsChildren();
    void childrenAndOnlyTheHead();
    void updateWritesTheAnswersAndUndoPutsHeadsBack();
    void serviceKeepsConflictsWithoutFailing();
    void dialogShowsThePlanAndTakesAnswers();
    void aDeletedObjectUsesTheDesignWords();
    void accessibilityAndCapture();

private:
    /// A model of the first dry run, owned by @p parent.
    UpdatePlanModel *plannedModel(QObject *parent);
    /// Run the dry run @p model asks for and give it the report.
    void dryRun(UpdatePlanModel *model);

    QString mProject;
    QString mRevisions[9];
    State mState;
    UpdateReport mReport;
    SWMM_Engine mEngine = nullptr;
};

void TestUpdateScenariosDialog::initTestCase()
{
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
    const update_fixture::Fixture f = update_fixture::build(kOutput + QStringLiteral("/project"),
                                                            QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(f.ok(), qPrintable(f.error));
    mProject = f.project;
    for (int i = 0; i < 9; ++i)
        mRevisions[i] = f.revisions[i];
    mState = engine::readState(mProject);
    QVERIFY(mState.ok());
    QCOMPARE(mState.revisionLabel(mRevisions[8]), QStringLiteral("R8"));
    UpdateOptions first;
    first.includeChildren = true;
    first.dryRun = true;
    const Result r =
        engine::updateFrom(mProject, kBaseline, {}, first, patch_fixture::tester(), &mReport);
    QCOMPARE(r.code, int(SWMM_SCN_ERR_CONFLICT)); // Alt C and Alt G, and Alt J commits first

    // The open model the dialog's describer reads: a copy of Alt J's working copy.
    const QString open = copyOf(mProject, QStringLiteral("open"));
    QVERIFY(!open.isEmpty());
    mEngine = swmm_engine_create();
    QCOMPARE(
        swmm_engine_open(
            mEngine, open.toUtf8().constData(),
            (QFileInfo(open).absolutePath() + QStringLiteral("/open.rpt")).toUtf8().constData(),
            nullptr, scenario_fixture::kGeoPackagePlugin),
        int(SWMM_OK));
}

void TestUpdateScenariosDialog::cleanupTestCase()
{
    if (mEngine) {
        swmm_engine_close(mEngine);
        swmm_engine_destroy(mEngine);
    }
}

UpdatePlanModel *TestUpdateScenariosDialog::plannedModel(QObject *parent)
{
    auto *model = new UpdatePlanModel(parent);
    SWMM_Engine e = mEngine;
    model->setSource(mState, kBaseline, engineObjectDescriber([e] { return e; }),
                     engineFlowUnits(e));
    model->setReport(mReport);
    return model;
}

void TestUpdateScenariosDialog::dryRun(UpdatePlanModel *model)
{
    UpdateReport report;
    const Result r = engine::updateFrom(mProject, kBaseline, {}, model->dryRunOptions(),
                                        patch_fixture::tester(), &report);
    QVERIFY2(r.ok() || r.code == SWMM_SCN_ERR_CONFLICT, qPrintable(r.error));
    model->setReport(report);
}

void TestUpdateScenariosDialog::dryRunFindsEveryOutcome()
{
    QObject owner;
    UpdatePlanModel *model = plannedModel(&owner);
    QStringList names;
    for (int row = 0; row < model->rowCount(); ++row)
        names << model->scenario(row).name;
    // Parents first: Alt H after Alt A.
    QCOMPARE(names, (QStringList{"Alt A", "Alt B", "Alt C", "Alt F", "Alt G", "Alt J", "Alt H"}));
    const auto row = [model](const char *name) { return model->rowOf(QLatin1String(name)); };
    QCOMPARE(model->outcome(row("Alt A")), Outcome::Clean);
    QCOMPARE(model->outcome(row("Alt B")), Outcome::Clean);
    QCOMPARE(model->outcome(row("Alt C")), Outcome::Conflict);
    QCOMPARE(model->outcome(row("Alt F")), Outcome::UpToDate);
    QCOMPARE(model->outcome(row("Alt G")), Outcome::Conflict);
    QCOMPARE(model->outcome(row("Alt H")), Outcome::Clean);
    QCOMPARE(model->outcome(row("Alt J")), Outcome::CommitFirst);
    QCOMPARE(model->parentRow(row("Alt H")), row("Alt A"));

    const auto text = [model](int r, int column) {
        return model->index(r, column).data().toString();
    };
    QCOMPARE(text(row("Alt A"), UpdatePlanModel::ScenarioColumn),
             QStringLiteral("Alt A: upsized trunk"));
    QCOMPARE(text(row("Alt A"), UpdatePlanModel::BuiltOnColumn), QStringLiteral("R1"));
    QCOMPARE(text(row("Alt A"), UpdatePlanModel::BringsColumn), QStringLiteral("R8"));
    QCOMPARE(text(row("Alt A"), UpdatePlanModel::RunColumn), QStringLiteral("Run A · out of date"));
    QCOMPARE(text(row("Alt B"), UpdatePlanModel::RunColumn), QStringLiteral("Not run"));
    QCOMPARE(text(row("Alt C"), UpdatePlanModel::ResultColumn), QStringLiteral("1 conflict"));
    QCOMPARE(text(row("Alt F"), UpdatePlanModel::BringsColumn), QStringLiteral("Has R8 already"));
    QCOMPARE(text(row("Alt F"), UpdatePlanModel::ResultColumn), QStringLiteral("Up to date"));
    QCOMPARE(text(row("Alt H"), UpdatePlanModel::BuiltOnColumn), QStringLiteral("Alt A"));
    QCOMPARE(text(row("Alt H"), UpdatePlanModel::BringsColumn), QStringLiteral("Alt A’s new head"));
    QCOMPARE(text(row("Alt J"), UpdatePlanModel::ResultColumn), QStringLiteral("Commit first"));

    // Up to date and Commit first cannot be included (C3-37).
    QVERIFY(!model->canInclude(row("Alt F")));
    QVERIFY(!model->canInclude(row("Alt J")));
    QVERIFY(!(model->flags(model->index(row("Alt J"), 0)) & Qt::ItemIsEnabled));
    QCOMPARE(model->index(row("Alt A"), 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
    QCOMPARE(model->index(row("Alt F"), 0).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));

    QCOMPARE(model->count(Outcome::Clean), 3); // ready: Alt A, Alt B and Alt H
    QCOMPARE(model->count(Outcome::Conflict), 2);
    QCOMPARE(model->count(Outcome::UpToDate), 1);
    QCOMPARE(model->count(Outcome::CommitFirst), 1);
    QCOMPARE(model->targets(), (QStringList{"Alt A", "Alt B", "Alt H"}));
    QCOMPARE(model->actionText(), QStringLiteral("Update 3 scenarios"));
    QCOMPARE(model->footnote(), QStringLiteral("3 scenarios will update now. 2 with conflicts stay "
                                               "as they are until you decide."));

    QCOMPARE(model->summaryOf(row("Alt F")),
             QStringLiteral("Alt F already has R8. Nothing to do."));
    QCOMPARE(model->summaryOf(row("Alt J")),
             QStringLiteral("Alt J is the open working copy and has 1 uncommitted edit. Commit "
                            "or park them, then it joins this update."));
    QCOMPARE(model->summaryOf(row("Alt H")),
             QStringLiteral("Alt H is built on Alt A, so it is updated after Alt A, onto Alt A’s "
                            "new head. No conflicts."));
    QCOMPARE(model->summaryOf(row("Alt A")),
             QStringLiteral("Brings in R8. None of the changed fields overlap this scenario’s own "
                            "edits."));
    QCOMPARE(model->childExample(), QStringLiteral("Alt H after Alt A"));

    // Alt C's conflict, with its three values.
    const QVector<int> conflicts = model->conflictsOf(row("Alt C"));
    QCOMPARE(conflicts.size(), 1);
    const int c = conflicts.front();
    QCOMPARE(model->objectTypeOf(row("Alt C"), c), QStringLiteral("Outfall"));
    QCOMPARE(model->fieldOf(row("Alt C"), c), QStringLiteral("Invert elevation"));
    QCOMPARE(model->ancestorText(row("Alt C"), c), QStringLiteral("4962"));
    QCOMPARE(model->sourceText(row("Alt C"), c), QStringLiteral("4961"));
    QCOMPARE(model->scenarioText(row("Alt C"), c), QStringLiteral("4962.5"));
    QCOMPARE(model->unitsOf(row("Alt C"), c), QStringLiteral("ft"));
    // The same conflict: same object, field, ancestor and Baseline value (C3-36).
    QCOMPARE(model->sameConflictRows(row("Alt C"), c), QVector<int>{row("Alt G")});
}

void TestUpdateScenariosDialog::anAnswerCarriesToTheSameConflictAndAcrossMethods()
{
    QObject owner;
    UpdatePlanModel *model = plannedModel(&owner);
    const int c = model->rowOf(QStringLiteral("Alt C"));
    const int g = model->rowOf(QStringLiteral("Alt G"));
    const int change = model->conflictsOf(c).front();
    QSignalSpy plan(model, &UpdatePlanModel::planChanged);
    model->setAnswer(c, change, SWMM_SCN_TAKE_SOURCE, {}, true);
    QVERIFY(plan.count() >= 1);
    QCOMPARE(model->outcome(c), Outcome::Resolved);
    QCOMPARE(model->outcome(g), Outcome::Resolved);
    QCOMPARE(model->index(c, UpdatePlanModel::ResultColumn).data().toString(),
             QStringLiteral("Resolved"));
    QCOMPARE(model->count(Outcome::Clean), 5);
    QCOMPARE(model->count(Outcome::Conflict), 0);
    QCOMPARE(model->footnote(), QStringLiteral("5 scenarios will update. Each is one new revision; "
                                               "Undo update restores all of them at once."));
    QCOMPARE(model->summaryOf(c), QStringLiteral("Brings in R8. Every conflict has an answer."));
    UpdateOptions o = model->options();
    QCOMPARE(o.includeChildren, false);
    QCOMPARE(o.resolutions.size(), 2);
    QCOMPARE(o.resolutions[0].scenario, QStringLiteral("Alt C"));
    QCOMPARE(o.resolutions[1].scenario, QStringLiteral("Alt G"));
    QCOMPARE(o.resolutions[1].choice, int(SWMM_SCN_TAKE_SOURCE));

    // Alt G's own answer, then without the same-conflict box: Alt C keeps its own.
    model->setAnswer(g, model->conflictsOf(g).front(), SWMM_SCN_KEEP_SCENARIO, {}, false);
    QCOMPARE(model->answer(c, change)->choice, int(SWMM_SCN_TAKE_SOURCE));
    QCOMPARE(model->answer(g, model->conflictsOf(g).front())->choice, int(SWMM_SCN_KEEP_SCENARIO));

    // Merge lists Baseline's changes, not each scenario's: a new dry run, and the answers follow
    // their conflicts.
    QSignalSpy check(model, &UpdatePlanModel::checkNeeded);
    model->setMethod(SWMM_SCN_UPDATE_MERGE);
    QCOMPARE(check.count(), 1);
    QCOMPARE(model->dryRunOptions().method, int(SWMM_SCN_UPDATE_MERGE));
    dryRun(model);
    const int c2 = model->rowOf(QStringLiteral("Alt C"));
    QCOMPARE(model->outcome(c2), Outcome::Resolved);
    QCOMPARE(model->answer(c2, model->conflictsOf(c2).front())->choice, int(SWMM_SCN_TAKE_SOURCE));
    QCOMPARE(model->methodTitle(), QStringLiteral("Merge"));
    QCOMPARE(model->afterText(c2), QStringLiteral("New head: a merge revision with two parents, "
                                                  "this scenario’s head and R8."));
    // The answers name the merge's own changes: an update with them is accepted.
    UpdateReport checked;
    UpdateOptions merge = model->options();
    merge.dryRun = true;
    const Result r = engine::updateFrom(mProject, kBaseline, model->targets(), merge,
                                        patch_fixture::tester(), &checked);
    QVERIFY2(r.ok(), qPrintable(r.error));
}

void TestUpdateScenariosDialog::leavingOutAScenarioLeavesOutItsChildren()
{
    QObject owner;
    UpdatePlanModel *model = plannedModel(&owner);
    const int a = model->rowOf(QStringLiteral("Alt A"));
    const int h = model->rowOf(QStringLiteral("Alt H"));
    QVERIFY(model->setData(model->index(a, 0), Qt::Unchecked, Qt::CheckStateRole));
    QVERIFY(!model->isIncluded(a));
    QVERIFY(!model->canInclude(h));
    QVERIFY(!model->isIncluded(h));
    QCOMPARE(model->index(h, 0).data(Qt::ToolTipRole).toString(),
             QStringLiteral("Built on Alt A, which is left out."));
    QCOMPARE(model->targets(), QStringList{"Alt B"});
    QCOMPARE(model->actionText(), QStringLiteral("Update 1 scenario"));
    // Alt H's choice is kept for when Alt A comes back.
    model->setIncluded(a, true);
    QVERIFY(model->isIncluded(h));
    QCOMPARE(model->targets(), (QStringList{"Alt A", "Alt B", "Alt H"}));
    // Up to date is refused, whatever is asked.
    QVERIFY(!model->setData(model->index(model->rowOf(QStringLiteral("Alt F")), 0), Qt::Checked,
                            Qt::CheckStateRole));
}

void TestUpdateScenariosDialog::childrenAndOnlyTheHead()
{
    QObject owner;
    UpdatePlanModel *model = plannedModel(&owner);
    QSignalSpy check(model, &UpdatePlanModel::checkNeeded);
    model->setIncludeChildren(false);
    QCOMPARE(check.count(), 1);
    dryRun(model);
    QCOMPARE(model->rowOf(QStringLiteral("Alt H")), -1);
    QCOMPARE(model->childExample(), QString());

    QVERIFY(model->canSendOnlyHead());
    model->setSendOnlyHead(true);
    QCOMPARE(check.count(), 2);
    QCOMPARE(model->dryRunOptions().revisions, QStringList{mRevisions[8]});
    dryRun(model);
    const int a = model->rowOf(QStringLiteral("Alt A"));
    QCOMPARE(model->outcome(a), Outcome::Clean);
    QCOMPARE(model->index(a, UpdatePlanModel::BringsColumn).data().toString(),
             QStringLiteral("R8"));
    QCOMPARE(
        model->afterText(a),
        QStringLiteral("New head: one revision on this scenario’s head holding R8’s changes."));
}

void TestUpdateScenariosDialog::updateWritesTheAnswersAndUndoPutsHeadsBack()
{
    const QString copy = copyOf(mProject, QStringLiteral("update"));
    QVERIFY(!copy.isEmpty());
    QObject owner;
    UpdatePlanModel *model = plannedModel(&owner);
    const int c = model->rowOf(QStringLiteral("Alt C"));
    const int g = model->rowOf(QStringLiteral("Alt G"));
    model->setAnswer(c, model->conflictsOf(c).front(), SWMM_SCN_USE_VALUE, QStringLiteral("4961.5"),
                     false);
    model->setAnswer(g, model->conflictsOf(g).front(), SWMM_SCN_TAKE_SOURCE, {}, false);
    QCOMPARE(model->targets(), (QStringList{"Alt A", "Alt B", "Alt C", "Alt G", "Alt H"}));

    UpdateReport done;
    const Result r = engine::updateFrom(copy, kBaseline, model->targets(), model->options(),
                                        patch_fixture::tester(), &done);
    QVERIFY2(r.ok(), qPrintable(r.error));
    QCOMPARE(done.batch, QStringLiteral("update:1"));
    QCOMPARE(r.value, done.batch);
    QCOMPARE(done.scenarios.size(), 5);
    for (const UpdateScenario &s : done.scenarios)
        QVERIFY2(!s.revisionId.isEmpty(), qPrintable(s.name + QStringLiteral(" did not move")));

    // Alt C holds the typed invert, Alt G Baseline's.
    const State after = engine::readState(copy);
    QVERIFY(after.ok());
    const auto invertOf = [&copy](const QString &head) {
        QVector<Change> changes;
        engine::compare(copy, QStringLiteral("Baseline"), head, &changes);
        for (const Change &ch : changes)
            if (ch.objectId == QLatin1String("O1"))
                return ch.newValue;
        return QStringLiteral("as Baseline");
    };
    QCOMPARE(invertOf(headOf(after, QStringLiteral("Alt C"))).toDouble(), 4961.5);
    QCOMPARE(invertOf(headOf(after, QStringLiteral("Alt G"))), QStringLiteral("as Baseline"));
    QCOMPARE(headOf(after, QStringLiteral("Alt J")), mRevisions[7]); // not a target
    QVERIFY(after.status.dirty);                                     // Alt J's edit is still there

    QVERIFY(engine::undoUpdate(copy, done.batch).ok());
    const State back = engine::readState(copy);
    for (const QString &name :
         {QStringLiteral("Alt A"), QStringLiteral("Alt C"), QStringLiteral("Alt H")})
        QCOMPARE(headOf(back, name), headOf(mState, name));
    const Result again = engine::undoUpdate(copy, done.batch);
    QCOMPARE(again.code, int(SWMM_SCN_ERR_INVALID));
}

void TestUpdateScenariosDialog::serviceKeepsConflictsWithoutFailing()
{
    const QString copy = copyOf(mProject, QStringLiteral("service"));
    QVERIFY(!copy.isEmpty());
    ScenarioService service;
    service.setActor(patch_fixture::tester());
    QSignalSpy changed(&service, &ScenarioService::stateChanged);
    service.setProjectPath(copy);
    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 1, 30000);
    QSignalSpy failed(&service, &ScenarioService::operationFailed);
    QSignalSpy replaced(&service, &ScenarioService::workingCopyReplaced);

    // A dry run with a conflict is an answer, not a failure.
    bool checked = false;
    UpdateReport plan;
    service.checkUpdate(kBaseline, {}, UpdateOptions{},
                        [&](const Result &r, const UpdateReport &u) {
                            QCOMPARE(r.code, int(SWMM_SCN_ERR_CONFLICT));
                            plan = u;
                            checked = true;
                        });
    QTRY_VERIFY_WITH_TIMEOUT(checked, 30000);
    QCOMPARE(failed.count(), 0);
    QVERIFY(!plan.scenarios.isEmpty());

    // Alt C keeps its conflict; Alt B moves, under one batch.
    bool updated = false;
    UpdateReport done;
    Result result;
    service.updateFrom(kBaseline, {QStringLiteral("Alt B"), QStringLiteral("Alt C")},
                       UpdateOptions{}, [&](const Result &r, const UpdateReport &u) {
                           result = r;
                           done = u;
                           updated = true;
                       });
    QTRY_VERIFY_WITH_TIMEOUT(updated, 30000);
    QCOMPARE(result.code, int(SWMM_SCN_ERR_CONFLICT));
    QCOMPARE(result.value, QStringLiteral("update:1"));
    QCOMPARE(failed.count(), 0);
    QCOMPARE(replaced.count(), 0); // Alt J, the open scenario, did not move
    QTRY_COMPARE_WITH_TIMEOUT(headOf(service.state(), QStringLiteral("Alt C")),
                              headOf(mState, QStringLiteral("Alt C")), 30000);
    QTRY_VERIFY_WITH_TIMEOUT(headOf(service.state(), QStringLiteral("Alt B")) !=
                                 headOf(mState, QStringLiteral("Alt B")),
                             30000);

    bool undone = false;
    service.undoUpdate(result.value, false, [&](const Result &r) {
        QVERIFY2(r.ok(), qPrintable(r.error));
        undone = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(undone, 30000);
    QTRY_COMPARE_WITH_TIMEOUT(headOf(service.state(), QStringLiteral("Alt B")),
                              headOf(mState, QStringLiteral("Alt B")), 30000);
    QCOMPARE(failed.count(), 0);
}

void TestUpdateScenariosDialog::dialogShowsThePlanAndTakesAnswers()
{
    QObject owner;
    UpdatePlanModel *model = plannedModel(&owner);
    UpdateScenariosDialog dialog(model);
    QCOMPARE(child<QLabel>(dialog, "updateScenariosTitle")->text(),
             QStringLiteral("Update scenarios from Baseline"));
    QCOMPARE(child<QLabel>(dialog, "updateReadyChip")->text(), QStringLiteral("3 ready"));
    QCOMPARE(child<QLabel>(dialog, "updateDecisionChip")->text(),
             QStringLiteral("2 need a decision"));
    QCOMPARE(child<QLabel>(dialog, "updateUpToDateChip")->text(), QStringLiteral("1 up to date"));
    QCOMPARE(child<QLabel>(dialog, "updateCommitFirstChip")->text(),
             QStringLiteral("1 commit first"));
    QCOMPARE(child<QRadioButton>(dialog, "updateSendOnly")->text(), QStringLiteral("&Only R8"));
    QCOMPARE(child<QCheckBox>(dialog, "updateIncludeChildren")->text(),
             QStringLiteral("Update scenarios &built on these too (Alt H after Alt A)"));
    QVERIFY(child<QCheckBox>(dialog, "updateMarkRuns")->isChecked());
    QVERIFY(!child<QCheckBox>(dialog, "updateMarkRuns")->isEnabled());
    QVERIFY(!child<QCheckBox>(dialog, "updateRunAfterwards")->isEnabled());
    auto *update = dialog.updateButton();
    QCOMPARE(update->text(), QStringLiteral("Update 3 scenarios"));
    QVERIFY(update->isEnabled());

    // The first scenario that needs a decision is shown, with its conflict.
    QCOMPARE(dialog.selectedScenario(), QStringLiteral("Alt C"));
    auto &card = *dialog.findChild<QFrame *>(QStringLiteral("updateConflict"));
    QCOMPARE(child<QLabel>(card, "updateAncestorValue")->text(), QStringLiteral("4962 ft"));
    QCOMPARE(child<QLabel>(card, "updateSourceValue")->text(), QStringLiteral("4961 ft"));
    QCOMPARE(child<QLabel>(card, "updateScenarioValue")->text(), QStringLiteral("4962.5 ft"));
    QCOMPARE(child<QRadioButton>(card, "updateKeep")->text(),
             QStringLiteral("&Keep this scenario’s 4962.5 ft"));
    QCOMPARE(child<QRadioButton>(card, "updateTake")->text(),
             QStringLiteral("&Take Baseline’s 4961 ft"));
    auto *same = child<QCheckBox>(card, "updateSameConflict");
    QCOMPARE(same->text(),
             QStringLiteral("Use this choice for Alt C and Alt G,\nwhich have the same conflict"));
    QVERIFY(same->isChecked());
    dialog.setOrigin(QStringLiteral("Alt C"), QStringLiteral("node"), QStringLiteral("O1"),
                     QStringLiteral("Alt C changed it in R4."));
    QCOMPARE(child<QLabel>(card, "updateOrigin")->text(),
             QStringLiteral("Alt C changed it in R4."));

    // Typing a value answers it, for Alt G too.
    QTest::keyClicks(child<QLineEdit>(card, "updateValue"), QStringLiteral("4961.5"));
    QVERIFY(child<QRadioButton>(card, "updateUseValue")->isChecked());
    QCOMPARE(model
                 ->answer(model->rowOf(QStringLiteral("Alt G")),
                          model->conflictsOf(model->rowOf(QStringLiteral("Alt G"))).front())
                 ->value,
             QStringLiteral("4961.5"));
    QCOMPARE(child<QLabel>(dialog, "updateReadyChip")->text(), QStringLiteral("5 ready"));
    QVERIFY(child<QLabel>(dialog, "updateDecisionChip")->isHidden());
    QCOMPARE(update->text(), QStringLiteral("Update 5 scenarios"));
    QCOMPARE(child<QLabel>(card, "updateConflictStatus")->text(), QStringLiteral("Resolved"));

    // Another row shows its own summary; Alt G's card shows the shared answer.
    dialog.selectScenario(QStringLiteral("Alt G"));
    QCOMPARE(dialog.selectedScenario(), QStringLiteral("Alt G"));
    auto &gCard = *dialog.findChild<QFrame *>(QStringLiteral("updateConflict"));
    QVERIFY(child<QRadioButton>(gCard, "updateUseValue")->isChecked());
    QCOMPARE(child<QLineEdit>(gCard, "updateValue")->text(), QStringLiteral("4961.5"));
    dialog.selectScenario(QStringLiteral("Alt F"));
    QVERIFY(!dialog.findChild<QFrame *>(QStringLiteral("updateConflict")));
    QCOMPARE(child<QLabel>(dialog, "updateDetailSummary")->text(),
             QStringLiteral("Alt F already has R8. Nothing to do."));

    // Another method needs a dry run; Update waits for it.
    QSignalSpy check(model, &UpdatePlanModel::checkNeeded);
    child<QPushButton>(dialog, "updateMethodMerge")->click();
    QCOMPARE(check.count(), 1);
    dialog.setChecking(true);
    QVERIFY(!update->isEnabled());
    QCOMPARE(child<QLabel>(dialog, "updateScenariosNote")->text(),
             QStringLiteral("Checking what each scenario would get…"));
    dryRun(model);
    dialog.setChecking(false);
    QVERIFY(update->isEnabled());
    QCOMPARE(dialog.selectedScenario(), QStringLiteral("Alt F")); // kept across the dry run
    QCOMPARE(child<QLabel>(dialog, "updateMethodTitle")->text(), QStringLiteral("Merge"));
}

// A conflict on a whole object, deleted on one side and changed on the other, in the design's
// words (screen 05; the owner, 2026-12-22). The dry run's Alt C conflict is made one, both ways.
void TestUpdateScenariosDialog::aDeletedObjectUsesTheDesignWords()
{
    for (const bool deletedHere : {true, false}) {
        UpdateReport report = mReport;
        UpdateChange *c = nullptr;
        for (UpdateScenario &s : report.scenarios)
            if (s.name == QLatin1String("Alt C"))
                for (UpdateChange &change : s.changes)
                    if (change.isConflict() && !c)
                        c = &change;
        QVERIFY(c);
        c->table.clear();
        c->column.clear();
        c->key.clear();
        c->hasAncestor = true;
        c->hasScenario = !deletedHere;
        c->hasSource = deletedHere;
        c->canKeep = c->canTake = true;
        c->canValue = false;
        const QString id = c->objectId;

        QObject owner;
        auto *model = new UpdatePlanModel(&owner);
        SWMM_Engine e = mEngine;
        model->setSource(mState, kBaseline, engineObjectDescriber([e] { return e; }),
                         engineFlowUnits(e));
        model->setReport(report);
        UpdateScenariosDialog dialog(model);
        dialog.selectScenario(QStringLiteral("Alt C"));
        auto *card = dialog.findChild<QFrame *>(QStringLiteral("updateConflict"));
        QVERIFY(card);
        auto *field = child<QLabel>(*card, "updateConflictField");
        auto *keep = child<QRadioButton>(*card, "updateKeep");
        auto *take = child<QRadioButton>(*card, "updateTake");
        if (deletedHere) {
            QCOMPARE(field->text(), QStringLiteral("Deleted here, changed in Baseline"));
            QCOMPARE(keep->text(),
                     QStringLiteral("&Keep it deleted; Baseline’s change does not apply to Alt C"));
            QCOMPARE(take->text(), QStringLiteral("Res&tore %1 with Baseline’s change").arg(id));
        } else {
            QCOMPARE(field->text(), QStringLiteral("Changed here, deleted in Baseline"));
            QCOMPARE(keep->text(), QStringLiteral("&Keep %1 with this scenario’s changes").arg(id));
            QCOMPARE(take->text(), QStringLiteral("Delete i&t, as Baseline did"));
        }
        QVERIFY(!card->findChild<QLineEdit *>(QStringLiteral("updateValue")));
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QVERIFY(QDir().mkpath(kDialogs));
        QVERIFY(dialog.grab().save(
            kDialogs + (deletedHere
                            ? QStringLiteral("/update-scenarios-deleted-here-built.png")
                            : QStringLiteral("/update-scenarios-deleted-there-built.png"))));
        take->click();
        QCOMPARE(model
                     ->answer(model->rowOf(QStringLiteral("Alt C")),
                              model->conflictsOf(model->rowOf(QStringLiteral("Alt C"))).front())
                     ->choice,
                 int(SWMM_SCN_TAKE_SOURCE));
    }
}

void TestUpdateScenariosDialog::accessibilityAndCapture()
{
    QVector<Change> fix;
    QVERIFY(engine::compare(mProject, mRevisions[1], mRevisions[8], &fix).ok());
    const Revision *head = mState.revision(mRevisions[8]);
    QVERIFY(head);
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        QObject owner;
        UpdatePlanModel *model = plannedModel(&owner);
        model->setSourceChanges(fix);
        QCOMPARE(model->sourceSummary(),
                 QStringLiteral("Outfall O1 invert elevation 4962 to 4961 ft"));
        UpdateScenariosDialog dialog(model);
        dialog.setSourceRevision(head->message, head->author, head->createdAt);
        QVERIFY(child<QLabel>(dialog, "updateScenariosSubtitle")
                    ->text()
                    .startsWith(QStringLiteral("Baseline is now at <b>R8</b> “Fix outfall invert” "
                                               "(Outfall O1 invert elevation 4962 to 4961 ft) · "
                                               "Ada Modeler · ")));
        dialog.setOrigin(QStringLiteral("Alt C"), QStringLiteral("node"), QStringLiteral("O1"),
                         QStringLiteral("Alt C changed it in R4 (Ada Modeler: Raise the outfall "
                                        "to hold tailwater)."));
        swmmvis_test::assertDialogA11y(&dialog);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        // The design size, unless a wider font (Linux) needs more.
        QCOMPARE(dialog.size(), QSize(1200, 840).expandedTo(dialog.minimumSizeHint()));
        QVERIFY(QDir().mkpath(kDialogs));
        const bool light = mode == ThemeManager::Mode::Light;
        QVERIFY(dialog.grab().save(kDialogs +
                                   (light ? QStringLiteral("/update-scenarios-built.png")
                                          : QStringLiteral("/update-scenarios-built-dark.png"))));
        // Resolved, as the dialog looks once every conflict has an answer.
        auto &card = *dialog.findChild<QFrame *>(QStringLiteral("updateConflict"));
        child<QRadioButton>(card, "updateTake")->click();
        QCoreApplication::processEvents(); // the chips and the status take their new widths
        QCOMPARE(dialog.updateButton()->text(), QStringLiteral("Update 5 scenarios"));
        QVERIFY(dialog.grab().save(
            kDialogs + (light ? QStringLiteral("/update-scenarios-resolved-built.png")
                              : QStringLiteral("/update-scenarios-resolved-built-dark.png"))));
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

QTEST_MAIN(TestUpdateScenariosDialog)
#include "test_update_scenarios_dialog.moc"
