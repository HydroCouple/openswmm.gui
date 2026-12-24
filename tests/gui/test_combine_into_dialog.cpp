/**
 * @file      test_combine_into_dialog.cpp
 * @brief     History › Combine into… (screen 13, G13), on real merges.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The project comes from combine_fixture.h: Alt A and Baseline each changed the model twice since
 * R1, with a conflict, a field each, a rule merged by line and an adjacent edit. The test checks
 * the merge the engine makes of them, the plan the model makes of the merge, a combine that is
 * answered and committed, one that is given up and one that parks uncommitted changes first,
 * through the engine and the service, and drives the dialog as a person would. Light and dark
 * captures go to tests/output/scenario_dialogs for the conformance review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "combine_fixture.h"

#include "dialog_a11y_checks.h"
#include "history/combineplanmodel.h"
#include "history/engineobjectdescriber.h"
#include "history/scenarioservice.h"
#include "ui/dialogs/combineintodialog.h"
#include "ui/theme/thememanager.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalSpy>
#include <QTableView>
#include <QTest>

using namespace openswmmvis::history;
using openswmmvis::ui::CombineIntoDialog;
using openswmmvis::ui::ThemeManager;
using Outcome = CombinePlanModel::Outcome;

namespace
{

const QString kOutput = QStringLiteral(SCENARIO_TEST_OUTPUT);
const QString kDialogs = QStringLiteral(SCENARIO_DIALOG_OUTPUT);
const QString kAltA = QStringLiteral("Alt A");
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

const MergeConflict *conflictOf(const MergeState &m, const QString &id, const QString &column)
{
    for (const MergeConflict &c : m.conflicts)
        if (c.objectId == id && c.column == column)
            return &c;
    return nullptr;
}

/// Alt A combined into Baseline in @p copy, as ScenarioService::startCombine does it.
CombinePlan combinedIn(const QString &copy, Result *result)
{
    CombinePlan plan;
    *result = engine::switchTo(copy, kBaseline, SWMM_SCN_REFUSE, patch_fixture::tester());
    if (!result->ok())
        return plan;
    plan.switched = true;
    *result = engine::merge(copy, kAltA, &plan.merge);
    engine::compare(copy, plan.merge.ancestor, plan.merge.theirs, &plan.theirs);
    engine::compare(copy, plan.merge.ancestor, plan.merge.ours, &plan.ours);
    plan.state = engine::readState(copy);
    return plan;
}

/// The service of @p path, once its first read landed.
void open(ScenarioService &service, const QString &path)
{
    service.setActor(patch_fixture::tester());
    QSignalSpy changed(&service, &ScenarioService::stateChanged);
    service.setProjectPath(path);
    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 1, 30000);
}

} // namespace

class TestCombineIntoDialog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void theMergeFindsEveryCase();
    void theModelMakesOneRowPerObject();
    void serviceCombinesAndCommitsAMergeRevision();
    void givingUpSwitchesBack();
    void uncommittedChangesComeFirst();
    void dialogShowsThePlanAndTakesAnswers();
    void theBannerAsksAboutUncommittedChanges();
    void accessibilityAndCapture();

private:
    /// A copy named @p name whose Alt A working copy has C10 rougher, saved and not committed.
    QString dirtyCopy(const QString &name);
    /// A model of Alt A combined into Baseline (a copy named @p name), owned by @p parent.
    CombinePlanModel *plannedModel(QObject *parent, const QString &name);

    QString mProject;
    QString mRevisions[6];
    QString mTextAltA;
    State mState;
    SWMM_Engine mEngine = nullptr;
};

void TestCombineIntoDialog::initTestCase()
{
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
    const combine_fixture::Fixture f = combine_fixture::build(kOutput + QStringLiteral("/project"),
                                                              QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(f.ok(), qPrintable(f.error));
    mProject = f.project;
    for (int i = 0; i < 6; ++i)
        mRevisions[i] = f.revisions[i];
    mTextAltA = f.textAltA;
    mState = engine::readState(mProject);
    QVERIFY(mState.ok());
    QCOMPARE(mState.status.scenario, kAltA);
    QVERIFY(!mState.status.dirty);
    QCOMPARE(mState.revisionLabel(mRevisions[5]), QStringLiteral("R5"));

    // The open model the describer reads: a copy of Alt A's working copy.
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

void TestCombineIntoDialog::cleanupTestCase()
{
    if (mEngine) {
        swmm_engine_close(mEngine);
        swmm_engine_destroy(mEngine);
    }
}

QString TestCombineIntoDialog::dirtyCopy(const QString &name)
{
    scenario_fixture::Builder b(kOutput + QLatin1Char('/') + name,
                                QStringLiteral(SCENARIO_TEST_MODEL));
    if (!QFile::copy(mProject, b.project()))
        return {};
    b.setText(mTextAltA);
    if (!b.save({combine_fixture::roughness("C10\\s+J10\\s+J11\\s+145\\.00", "0\\.05", "0.06")}))
        return {};
    return engine::readState(b.project()).status.dirty ? b.project() : QString();
}

CombinePlanModel *TestCombineIntoDialog::plannedModel(QObject *parent, const QString &name)
{
    auto *model = new CombinePlanModel(parent);
    SWMM_Engine engine = mEngine;
    model->setProject(mState, engineObjectDescriber([engine] { return engine; }),
                      engineFlowUnits(mEngine));
    model->setPair(kAltA, kBaseline);
    const QString copy = copyOf(mProject, name);
    Result r;
    const CombinePlan plan = combinedIn(copy, &r);
    model->setPlan(r, plan);
    return model;
}

void TestCombineIntoDialog::theMergeFindsEveryCase()
{
    // On Baseline, combining Alt A: one conflict, the rule merged by line, an adjacent edit.
    const QString copy = copyOf(mProject, QStringLiteral("merge"));
    QVERIFY(!copy.isEmpty());
    Result r;
    const CombinePlan plan = combinedIn(copy, &r);
    const MergeState &m = plan.merge;
    QCOMPARE(r.code, int(SWMM_SCN_ERR_CONFLICT));
    QCOMPARE(m.ours, mRevisions[4]);
    QCOMPARE(m.theirs, mRevisions[5]);
    QCOMPARE(m.ancestor, mRevisions[1]);
    QCOMPARE(m.open, 1);
    QCOMPARE(m.conflicts.size(), 1);
    const MergeConflict *c = conflictOf(m, QStringLiteral("C4"), QStringLiteral("roughness"));
    QVERIFY(c);
    QCOMPARE(c->ancestor, QStringLiteral("0.05"));
    QCOMPARE(c->ours, QStringLiteral("0.045"));
    QCOMPARE(c->theirs, QStringLiteral("0.04"));
    QVERIFY(c->canTake && c->canValue);
    QVERIFY(m.report.warnings.contains(
        QStringLiteral("Edited one link apart: node O1 here and link C11 in Alt A.")));
    QVERIFY(
        std::any_of(m.report.changes.cbegin(), m.report.changes.cend(), [](const PatchChange &pc) {
            return pc.objectId == QLatin1String("OUTLET_OPEN") &&
                   pc.reason == QLatin1String("merged by line");
        }));
    QCOMPARE(plan.theirs.size(), 7);
    QCOMPARE(plan.ours.size(), 6);

    // Answered, the combined model is written and loads.
    QCOMPARE(engine::resolve(copy, c->seq, SWMM_SCN_TAKE_PATCH, {}).code, int(SWMM_SCN_OK));
    MergeState done;
    QCOMPARE(engine::merge(copy, {}, &done).code, int(SWMM_SCN_OK));
    QVERIFY(done.written);
}

void TestCombineIntoDialog::theModelMakesOneRowPerObject()
{
    QObject owner;
    CombinePlanModel *model = plannedModel(&owner, QStringLiteral("model"));
    QCOMPARE(model->rowCount(), 9);
    // Conflicts first, then Alt A's changes and Baseline's alone, in compare order.
    QStringList ids;
    for (int row = 0; row < model->rowCount(); ++row)
        ids << model->objectId(row);
    QCOMPARE(ids, (QStringList{"C4", "C11", "C9", "J1", "J12", "OUTLET_OPEN", "C6", "C7", "O1"}));
    const auto outcomeOf = [model](const char *kind, const char *id) {
        return model->outcome(model->rowOf(QLatin1String(kind), QLatin1String(id)));
    };
    QCOMPARE(outcomeOf("link", "C4"), Outcome::Conflict);
    QCOMPARE(outcomeOf("link", "C11"), Outcome::AdjacentEdit);
    QCOMPARE(outcomeOf("link", "C9"), Outcome::BothKept);
    QCOMPARE(outcomeOf("node", "J12"), Outcome::Clean);
    QCOMPARE(outcomeOf("rule", "OUTLET_OPEN"), Outcome::MergedByLine);
    QCOMPARE(outcomeOf("node", "O1"), Outcome::Clean);
    QCOMPARE(model->count(Outcome::Clean), 6);
    QCOMPARE(model->count(Outcome::AdjacentEdit), 1);
    QCOMPARE(model->count(Outcome::MergedByLine), 1);

    // What each side changed.
    const auto cell = [model](const char *kind, const char *id, int column) {
        return model->index(model->rowOf(QLatin1String(kind), QLatin1String(id)), column)
            .data()
            .toString();
    };
    QCOMPARE(cell("link", "C4", CombinePlanModel::TheirsColumn),
             QStringLiteral("Roughness 0.05 to 0.04; depth 3 to 3.5 ft"));
    QCOMPARE(cell("link", "C4", CombinePlanModel::OursColumn),
             QStringLiteral("Roughness 0.05 to 0.045"));
    QCOMPARE(cell("link", "C4", CombinePlanModel::ResultColumn), QStringLiteral("1 conflict"));
    QCOMPARE(cell("node", "J12", CombinePlanModel::TheirsColumn), QStringLiteral("Added"));
    QCOMPARE(cell("node", "J12", CombinePlanModel::OursColumn), QStringLiteral("—"));
    QCOMPARE(cell("rule", "OUTLET_OPEN", CombinePlanModel::TheirsColumn),
             QStringLiteral("Line 4: PRIORITY 1 to 2"));
    QCOMPARE(cell("rule", "OUTLET_OPEN", CombinePlanModel::OursColumn),
             QStringLiteral("Line 2: DEPTH > 4 to 4.5"));
    QCOMPARE(cell("link", "C9", CombinePlanModel::ResultColumn),
             QStringLiteral("Clean, both kept"));
    QCOMPARE(model->headerData(CombinePlanModel::TheirsColumn, Qt::Horizontal).toString(),
             QStringLiteral("Alt A changed"));
    QCOMPARE(model->index(0, CombinePlanModel::ObjectColumn).data(CombinePlanModel::TypeRole),
             QVariant(QStringLiteral("Conduit")));
    QCOMPARE(model->typeOf(model->rowOf(QStringLiteral("rule"), QStringLiteral("OUTLET_OPEN"))),
             QStringLiteral("Control rule"));

    // The texts around the table.
    QCOMPARE(model->titleText(), QStringLiteral("Combine Alt A into Baseline"));
    QCOMPARE(model->subtitleText(),
             QStringLiteral("Alt A and Baseline last shared <b>R1</b> “Imported "
                            "site_drainage_model.inp”. Alt A’s changes since then (R3, R5) and "
                            "Baseline’s (R2, R4) are combined on top of Baseline’s head R4."));
    QCOMPARE(model->commonText(), QStringLiteral("Common revision R1"));
    QCOMPARE(model->adjacentEdits(),
             QStringList{QStringLiteral(
                 "Baseline changed outfall O1 and Alt A changed conduit C11, one link apart. "
                 "Both are kept; check the profile after combining.")});
    QVERIFY(model->methodText().endsWith(
        QStringLiteral("Baseline gains one revision with two parents, R4 and Alt A’s R5. Alt A "
                       "is not changed.")));
    QCOMPARE(model->note(),
             QStringLiteral("8 of 9 changed objects combine as they are. Choose the roughness of "
                            "C4 to continue; the model is checked before the commit."));
    QVERIFY(!model->canCombine());

    // An answer resolves the row; a value is sent in stored units.
    QSignalSpy changed(model, &CombinePlanModel::planChanged);
    model->setAnswer(0, SWMM_SCN_USE_VALUE, QStringLiteral(" 0.042 "));
    QCOMPARE(changed.count(), 1);
    QCOMPARE(outcomeOf("link", "C4"), Outcome::Resolved);
    QVERIFY(model->canCombine());
    QCOMPARE(model->note(),
             QStringLiteral("Every conflict has an answer. The model is checked before the "
                            "commit."));
    const QVector<MergeAnswer> answers = model->answers();
    QCOMPARE(answers.size(), 1);
    QCOMPARE(answers.front().seq, model->plan().merge.conflicts.front().seq);
    QCOMPARE(answers.front().value, QStringLiteral("0.042"));

    // A new pair needs a new combine, and forgets the plan and the answers.
    QSignalSpy check(model, &CombinePlanModel::checkNeeded);
    model->setPair(kBaseline, kAltA);
    QCOMPARE(check.count(), 1);
    QVERIFY(!model->hasPlan());
    QCOMPARE(model->rowCount(), 0);
    QCOMPARE(model->titleText(), QStringLiteral("Combine Baseline into Alt A"));
}

void TestCombineIntoDialog::serviceCombinesAndCommitsAMergeRevision()
{
    const QString copy = copyOf(mProject, QStringLiteral("service"));
    QVERIFY(!copy.isEmpty());
    ScenarioService service;
    open(service, copy);
    QSignalSpy failed(&service, &ScenarioService::operationFailed);
    QSignalSpy replaced(&service, &ScenarioService::workingCopyReplaced);

    // Started: the working copy is on Baseline, with the merge waiting for an answer.
    bool started = false;
    Result result;
    CombinePlan plan;
    service.startCombine(kAltA, kBaseline, SWMM_SCN_REFUSE,
                         [&](const Result &r, const CombinePlan &p) {
                             result = r;
                             plan = p;
                             started = true;
                         });
    QTRY_VERIFY_WITH_TIMEOUT(started, 30000);
    QCOMPARE(result.code, int(SWMM_SCN_ERR_CONFLICT));
    QVERIFY(plan.switched);
    QCOMPARE(plan.state.status.scenario, kBaseline);
    QCOMPARE(plan.theirs.size(), 7);
    QCOMPARE(failed.count(), 0);
    QCOMPARE(replaced.count(), 0); // nothing reloads until the combine ends

    // Answered with another value and committed: one revision with two parents.
    const MergeConflict *c =
        conflictOf(plan.merge, QStringLiteral("C4"), QStringLiteral("roughness"));
    QVERIFY(c);
    bool finished = false;
    CombinePlan done;
    service.finishCombine({{c->seq, SWMM_SCN_USE_VALUE, QStringLiteral("0.042")}},
                          [&](const Result &r, const CombinePlan &p) {
                              result = r;
                              done = p;
                              finished = true;
                          });
    QTRY_VERIFY_WITH_TIMEOUT(finished, 30000);
    QVERIFY2(result.ok(), qPrintable(result.error));
    QVERIFY(!done.revisionId.isEmpty());
    QCOMPARE(replaced.count(), 1);
    QCOMPARE(failed.count(), 0);
    QTRY_COMPARE_WITH_TIMEOUT(headOf(service.state(), kBaseline), done.revisionId, 30000);
    const State after = service.state();
    QCOMPARE(after.status.scenario, kBaseline);
    QVERIFY(!after.status.dirty);
    const Revision *merge = after.revision(done.revisionId);
    QVERIFY(merge);
    QCOMPARE(merge->kind, QStringLiteral("merge"));
    QCOMPARE(merge->parents, (QStringList{mRevisions[4], mRevisions[5]}));
    QCOMPARE(merge->message, QStringLiteral("Combine Alt A into Baseline"));
    QCOMPARE(headOf(after, kAltA), mRevisions[5]); // Alt A is not changed

    // The combined model: the answer, both sides' fields and both rule lines.
    QVector<Change> changes;
    QVERIFY(engine::compare(copy, mRevisions[4], done.revisionId, &changes).ok());
    QStringList seen;
    for (const Change &ch : changes)
        seen << QStringLiteral("%1 %2 %3").arg(ch.objectId, ch.column, ch.newValue);
    QVERIFY2(seen.contains(QStringLiteral("C4 roughness 0.042")), qPrintable(seen.join(" | ")));
    QVERIFY2(seen.contains(QStringLiteral("C9 xsect_geom1 3.5")), qPrintable(seen.join(" | ")));
    QVERIFY2(seen.contains(QStringLiteral("C11 xsect_geom1 5")), qPrintable(seen.join(" | ")));
    for (const Change &ch : changes)
        QVERIFY2(ch.objectId != QLatin1String("O1") && ch.objectId != QLatin1String("C6"),
                 qPrintable(ch.objectId + QStringLiteral(": Baseline's own change moved")));
}

void TestCombineIntoDialog::givingUpSwitchesBack()
{
    const QString copy = copyOf(mProject, QStringLiteral("give_up"));
    QVERIFY(!copy.isEmpty());
    ScenarioService service;
    open(service, copy);
    bool started = false;
    service.startCombine(kAltA, kBaseline, SWMM_SCN_REFUSE,
                         [&](const Result &, const CombinePlan &) { started = true; });
    QTRY_VERIFY_WITH_TIMEOUT(started, 30000);

    // Cancel switches back to the scenario that was open, discarding the merge.
    bool back = false;
    service.switchTo(kAltA, SWMM_SCN_DISCARD, [&](const Result &r) {
        QVERIFY2(r.ok(), qPrintable(r.error));
        back = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(back, 30000);
    const State after = engine::readState(copy);
    QCOMPARE(after.status.scenario, kAltA);
    QCOMPARE(after.status.baseRevisionId, mRevisions[5]);
    QVERIFY(!after.status.dirty);
    QCOMPARE(headOf(after, kBaseline), mRevisions[4]);
    QCOMPARE(after.revisions.size(), mState.revisions.size());
    QCOMPARE(engine::merge(copy, {}, nullptr).code, int(SWMM_SCN_ERR_NOT_FOUND));
}

void TestCombineIntoDialog::uncommittedChangesComeFirst()
{
    // Parked, the change is set aside on no scenario's line: the combine takes Alt A's head.
    {
        const QString copy = dirtyCopy(QStringLiteral("park"));
        QVERIFY(!copy.isEmpty());
        ScenarioService service;
        open(service, copy);
        bool started = false;
        Result result;
        CombinePlan plan;
        service.startCombine(kAltA, kBaseline, SWMM_SCN_PARK,
                             [&](const Result &r, const CombinePlan &p) {
                                 result = r;
                                 plan = p;
                                 started = true;
                             });
        QTRY_VERIFY_WITH_TIMEOUT(started, 30000);
        QCOMPARE(result.code, int(SWMM_SCN_ERR_CONFLICT));
        QCOMPARE(plan.merge.theirs, mRevisions[5]);
        QVERIFY(std::none_of(plan.theirs.cbegin(), plan.theirs.cend(),
                             [](const Change &c) { return c.objectId == QLatin1String("C10"); }));
    }
    // Committed first (as the dialog does before the switch), the change is Alt A's head, R6.
    {
        const QString copy = dirtyCopy(QStringLiteral("commit_first"));
        QVERIFY(!copy.isEmpty());
        ScenarioService service;
        open(service, copy);
        bool started = false;
        Result result;
        CombinePlan plan;
        service.commit(QStringLiteral("Roughen C10"), [&](const Result &c) {
            QVERIFY2(c.ok(), qPrintable(c.error));
            service.startCombine(kAltA, kBaseline, SWMM_SCN_REFUSE,
                                 [&](const Result &r, const CombinePlan &p) {
                                     result = r;
                                     plan = p;
                                     started = true;
                                 });
        });
        QTRY_VERIFY_WITH_TIMEOUT(started, 30000);
        QCOMPARE(result.code, int(SWMM_SCN_ERR_CONFLICT));
        QCOMPARE(plan.state.revisionLabel(plan.merge.theirs), QStringLiteral("R6"));
        QVERIFY(std::any_of(plan.theirs.cbegin(), plan.theirs.cend(),
                            [](const Change &c) { return c.objectId == QLatin1String("C10"); }));
        CombinePlanModel model;
        model.setProject(mState, {}, 0);
        model.setPair(kAltA, kBaseline);
        model.setPlan(result, plan); // the plan's history names R6, which mState lacks
        QVERIFY2(model.subtitleText().contains(QStringLiteral("(R3, R5, R6)")),
                 qPrintable(model.subtitleText()));
    }
}

void TestCombineIntoDialog::dialogShowsThePlanAndTakesAnswers()
{
    QObject owner;
    CombinePlanModel *model = plannedModel(&owner, QStringLiteral("dialog"));
    CombineIntoDialog dialog(model);
    dialog.setWorkingCopy(kAltA, 0, {});
    QVERIFY(dialog.isStarted());
    QCOMPARE(child<QLabel>(dialog, "combineTitle")->text(),
             QStringLiteral("Combine Alt A into Baseline"));
    QCOMPARE(child<QComboBox>(dialog, "combineSource")->currentData().toString(), kAltA);
    QCOMPARE(child<QComboBox>(dialog, "combineSource")->currentText(),
             QStringLiteral("Alt A: upsized trunk"));
    QCOMPARE(child<QComboBox>(dialog, "combineTarget")->currentData().toString(), kBaseline);
    QCOMPARE(child<QLabel>(dialog, "combineCommon")->text(), QStringLiteral("Common revision R1"));
    QCOMPARE(child<QLabel>(dialog, "combineCleanChip")->text(), QStringLiteral("6 clean"));
    QCOMPARE(child<QLabel>(dialog, "combineDecisionChip")->text(),
             QStringLiteral("1 needs a decision"));
    QVERIFY(child<QLabel>(dialog, "combineResolvedChip")->isHidden());
    QCOMPARE(child<QLabel>(dialog, "combineAdjacentChip")->text(),
             QStringLiteral("1 adjacent edit"));
    QCOMPARE(child<QLabel>(dialog, "combineByLineChip")->text(),
             QStringLiteral("1 merged by line"));
    QCOMPARE(child<QLabel>(dialog, "combineBannerText")->text(),
             QStringLiteral("The working copy switches to Baseline to combine, and back to Alt A "
                            "if you cancel. Alt A has no uncommitted changes, so nothing needs to "
                            "be committed first."));
    QVERIFY(child<QWidget>(dialog, "combineBannerChoices")->isHidden());
    QVERIFY(!child<QCheckBox>(dialog, "combineRunAfter")->isEnabled());
    QCOMPARE(child<QCheckBox>(dialog, "combineRunAfter")->text(),
             QStringLiteral("Run Baseline after combining"));
    auto *combine = dialog.combineButton();
    QVERIFY(!combine->isEnabled());
    QCOMPARE(child<QLabel>(dialog, "combineNote")->text(), model->note());

    // The first row, a conflict, is shown with its card.
    QCOMPARE(dialog.selectedObject(), QStringLiteral("C4"));
    auto &card = *dialog.findChild<QFrame *>(QStringLiteral("combineConflict"));
    QCOMPARE(child<QLabel>(card, "combineAncestorValue")->text(), QStringLiteral("0.05"));
    QCOMPARE(child<QLabel>(card, "combineOursValue")->text(), QStringLiteral("0.045"));
    QCOMPARE(child<QLabel>(card, "combineTheirsValue")->text(), QStringLiteral("0.04"));
    QCOMPARE(child<QRadioButton>(card, "combineKeep")->text(),
             QStringLiteral("&Keep Baseline’s 0.045"));
    QCOMPARE(child<QRadioButton>(card, "combineTake")->text(),
             QStringLiteral("&Take Alt A’s 0.04"));
    dialog.setOrigin(QStringLiteral("link"), QStringLiteral("C4"),
                     QStringLiteral("Baseline changed it in R2. Alt A changed it in R3."));
    QCOMPARE(child<QLabel>(card, "combineOrigin")->text(),
             QStringLiteral("Baseline changed it in R2. Alt A changed it in R3."));
    QVERIFY(child<QLabel>(dialog, "combineWarningsText")
                ->text()
                .contains(QStringLiteral("Baseline changed outfall O1 and Alt A changed conduit "
                                         "C11, one link apart.")));

    // Taking Alt A's value resolves it, and Combine and commit can go.
    QSignalSpy requested(&dialog, &CombineIntoDialog::combineRequested);
    child<QRadioButton>(card, "combineTake")->click();
    QCOMPARE(model->answer(0)->choice, int(SWMM_SCN_TAKE_PATCH));
    QCOMPARE(child<QLabel>(card, "combineConflictStatus")->text(), QStringLiteral("Resolved"));
    QVERIFY(child<QLabel>(dialog, "combineDecisionChip")->isHidden());
    QCOMPARE(child<QLabel>(dialog, "combineResolvedChip")->text(), QStringLiteral("1 resolved"));
    QVERIFY(combine->isEnabled());
    combine->click();
    QCOMPARE(requested.count(), 1);
    dialog.setBusy(true, QStringLiteral("Combining Alt A into Baseline…"));
    QVERIFY(!combine->isEnabled());
    QCOMPARE(child<QLabel>(dialog, "combineNote")->text(),
             QStringLiteral("Combining Alt A into Baseline…"));
    dialog.setBusy(false);

    // Another row shows its summary, with no card.
    dialog.selectObject(QStringLiteral("link"), QStringLiteral("C11"));
    QCOMPARE(dialog.selectedObject(), QStringLiteral("C11"));
    QVERIFY(!dialog.findChild<QFrame *>(QStringLiteral("combineConflict")));
    QCOMPARE(child<QLabel>(dialog, "combineDetailChip")->text(), QStringLiteral("Adjacent edit"));
    QVERIFY(child<QLabel>(dialog, "combineDetailSummary")
                ->text()
                .startsWith(QStringLiteral("Only Alt A changed it, and Baseline edited an object "
                                           "one link away")));

    // Another pair: the pickers set the model's, and one scenario on both sides swaps them.
    QSignalSpy check(model, &CombinePlanModel::checkNeeded);
    auto *source = child<QComboBox>(dialog, "combineSource");
    source->setCurrentIndex(source->findData(kBaseline));
    emit source->activated(source->currentIndex());
    QCOMPARE(check.count(), 1);
    QCOMPARE(model->source(), kBaseline);
    QCOMPARE(model->target(), kAltA);
    QCOMPARE(child<QComboBox>(dialog, "combineTarget")->currentData().toString(), kAltA);
    QVERIFY(!combine->isEnabled());
}

void TestCombineIntoDialog::theBannerAsksAboutUncommittedChanges()
{
    QObject owner;
    auto *model = new CombinePlanModel(&owner);
    model->setProject(mState, {}, 0);
    model->setPair(kAltA, kBaseline);
    CombineIntoDialog dialog(model);
    dialog.setWorkingCopy(kAltA, 3, QStringLiteral("Roughen C10"));
    QVERIFY(!dialog.isStarted());
    QCOMPARE(child<QLabel>(dialog, "combineBannerText")->text(),
             QStringLiteral("Alt A has 3 uncommitted changes. The working copy switches to "
                            "Baseline to combine, so first:"));
    QCOMPARE(child<QRadioButton>(dialog, "combineCommitFirst")->text(),
             QStringLiteral("&Commit them to Alt A first"));
    QVERIFY(!child<QWidget>(dialog, "combineBannerChoices")->isHidden());
    QCOMPARE(child<QLineEdit>(dialog, "combineCommitMessage")->text(),
             QStringLiteral("Roughen C10"));
    QCOMPARE(child<QRadioButton>(dialog, "combinePark")->text(),
             QStringLiteral("&Park them as an unnamed revision"));
    QVERIFY(!child<QRadioButton>(dialog, "combinePark")->isHidden());
    QCOMPARE(dialog.uncommitted(), CombineIntoDialog::Uncommitted::Commit);
    QCOMPARE(child<QLabel>(dialog, "combineNote")->text(),
             QStringLiteral("Choose what happens to the uncommitted changes, then Continue."));
    QVERIFY(!dialog.combineButton()->isEnabled());
    child<QRadioButton>(dialog, "combinePark")->click();
    QCOMPARE(dialog.uncommitted(), CombineIntoDialog::Uncommitted::Park);
    QVERIFY(!child<QLineEdit>(dialog, "combineCommitMessage")->isEnabled());
    QSignalSpy go(&dialog, &CombineIntoDialog::continueRequested);
    child<QPushButton>(dialog, "combineContinue")->click();
    QCOMPARE(go.count(), 1);
    dialog.setStarted();
    QVERIFY(child<QWidget>(dialog, "combineBannerChoices")->isHidden());

    // Combining into the open scenario: nothing switches, so nothing can be parked.
    CombineIntoDialog here(model);
    here.setWorkingCopy(kBaseline, 1, {});
    QCOMPARE(child<QLabel>(here, "combineBannerText")->text(),
             QStringLiteral("Baseline has 1 uncommitted change. Combining happens in its "
                            "working copy, so first:"));
    QVERIFY(child<QRadioButton>(here, "combinePark")->isHidden());
}

void TestCombineIntoDialog::accessibilityAndCapture()
{
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        QObject owner;
        const bool light = mode == ThemeManager::Mode::Light;
        CombinePlanModel *model = plannedModel(&owner, light ? QStringLiteral("capture")
                                                             : QStringLiteral("capture_dark"));
        CombineIntoDialog dialog(model);
        dialog.setWorkingCopy(kAltA, 0, {});
        dialog.setOrigin(QStringLiteral("link"), QStringLiteral("C4"),
                         QStringLiteral("Baseline changed it in R2 (Ada Modeler: Calibrate "
                                        "roughness). Alt A changed it in R3 (Ada Modeler: Upsize "
                                        "C4 and C9)."));
        swmmvis_test::assertDialogA11y(&dialog);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QCOMPARE(dialog.size(), QSize(1200, 840));
        QVERIFY(QDir().mkpath(kDialogs));
        QVERIFY(dialog.grab().save(kDialogs +
                                   (light ? QStringLiteral("/combine-into-built.png")
                                          : QStringLiteral("/combine-into-built-dark.png"))));
        // Resolved, as the dialog looks once every conflict has an answer.
        auto &card = *dialog.findChild<QFrame *>(QStringLiteral("combineConflict"));
        child<QRadioButton>(card, "combineTake")->click();
        QCoreApplication::processEvents(); // the chips take their new widths
        QVERIFY(dialog.combineButton()->isEnabled());
        QVERIFY(dialog.grab().save(
            kDialogs + (light ? QStringLiteral("/combine-into-resolved-built.png")
                              : QStringLiteral("/combine-into-resolved-built-dark.png"))));
        // The banner's question, as the dialog opens on uncommitted changes: nothing is combined
        // until Continue.
        auto *waiting = new CombinePlanModel(&owner);
        waiting->setProject(mState, {}, 0);
        waiting->setPair(kAltA, kBaseline);
        CombineIntoDialog asking(waiting);
        asking.setWorkingCopy(kAltA, 3, QStringLiteral("Roughen C10"));
        swmmvis_test::assertDialogA11y(&asking);
        asking.show();
        QVERIFY(QTest::qWaitForWindowExposed(&asking));
        QVERIFY(asking.grab().save(
            kDialogs + (light ? QStringLiteral("/combine-into-uncommitted-built.png")
                              : QStringLiteral("/combine-into-uncommitted-built-dark.png"))));
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

QTEST_MAIN(TestCombineIntoDialog)
#include "test_combine_into_dialog.moc"
