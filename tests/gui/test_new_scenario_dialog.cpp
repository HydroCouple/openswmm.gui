/**
 * @file      test_new_scenario_dialog.cpp
 * @brief     New scenario from this run… (screen 02): the run card, Start from, the
 *            uncommitted-changes question, the name check and accessibility.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/newscenariodialog.h"

#include "dialog_a11y_checks.h"
#include "history/scenariohistory.h"
#include "ui/theme/thememanager.h"

#include <QCheckBox>
#include <QDir>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QTest>
#include <QTextDocumentFragment>

using openswmmvis::history::Revision;
using openswmmvis::history::Run;
using openswmmvis::history::ScenarioRef;
using openswmmvis::history::State;
using openswmmvis::ui::NewScenarioDialog;
using openswmmvis::ui::ThemeManager;
using Uncommitted = NewScenarioDialog::Uncommitted;

namespace
{

/// Dec 10 of this year at @p hh:@p mm local time, in UTC as the history reports times.
QDateTime localDec10(int hh, int mm)
{
    return QDateTime(QDate(QDate::currentDate().year(), 12, 10), QTime(hh, mm)).toUTC();
}

/// The design's project: Baseline r1-r2-r3, Alt A off r2 at r5 (r4, r5) with five uncommitted
/// changes; Run A used r2 and Run B used r5.
State designState()
{
    State s;
    s.path = QStringLiteral("project.gpkg");
    const auto revision = [](const char *id, QStringList parents, const char *message) {
        Revision r;
        r.id = QLatin1String(id);
        r.kind = QStringLiteral("edit");
        r.parents = std::move(parents);
        r.message = QLatin1String(message);
        r.modelHash = QStringLiteral("51c0a2") + QLatin1String(id) + QStringLiteral("ffff");
        return r;
    };
    s.revisions = {revision("r5", {"r4"}, "Upsize the trunk"), revision("r4", {"r2"}, "Raise J4"),
                   revision("r3", {"r2"}, "Calibrated roughness"),
                   revision("r2", {"r1"}, "Fixed outfall invert\nThe survey moved it."),
                   revision("r1", {}, "Imported the model")};
    const auto ref = [](const char *name, const char *revisionId, int day) {
        ScenarioRef r;
        r.name = QLatin1String(name);
        r.kind = QStringLiteral("scenario");
        r.revisionId = QLatin1String(revisionId);
        r.createdAt = QDateTime(QDate(2026, 12, day), QTime(9, 0), QTimeZone::UTC);
        return r;
    };
    s.refs = {ref("Alt A", "r5", 5), ref("Baseline", "r3", 1)};
    Run a;
    a.id = QStringLiteral("run-a");
    a.label = QStringLiteral("Run A");
    a.revisionId = QStringLiteral("r2");
    a.createdAt = localDec10(14, 0);
    a.finishedAt = localDec10(14, 2);
    a.hasContinuity = true;
    a.runoffError = -0.12;
    a.flowError = 0.08;
    a.engineVersion = QStringLiteral("6.0.0-alpha.4");
    Run b;
    b.id = QStringLiteral("run-b");
    b.label = QStringLiteral("Run B");
    b.revisionId = QStringLiteral("r5");
    b.createdAt = localDec10(16, 30);
    s.runs = {a, b};
    s.status.scenario = QStringLiteral("Alt A");
    s.status.baseRevisionId = QStringLiteral("r5");
    s.status.hasWorkingCopy = true;
    s.status.dirty = true;
    s.status.modified = 5;
    return s;
}

template <typename T> T *child(QWidget &parent, const char *name)
{
    return parent.findChild<T *>(QLatin1String(name));
}

QString plain(const QLabel *label)
{
    return QTextDocumentFragment::fromHtml(label->text()).toPlainText();
}

} // namespace

class TestNewScenarioDialog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void showsTheRun();
    void startsFromTheRunsRevision();
    void asksAboutUncommittedChanges();
    void checksTheName();
    void startsFromTheWorkingCopy();
    void accessibilityAndCapture();
};

void TestNewScenarioDialog::initTestCase()
{
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

void TestNewScenarioDialog::showsTheRun()
{
    NewScenarioDialog dialog;
    QCOMPARE(dialog.windowTitle(), QStringLiteral("New scenario from a run"));
    dialog.setRun(designState(), QStringLiteral("run-a"));
    QCOMPARE(child<QLabel>(dialog, "newScenarioRunTitle")->text(),
             QStringLiteral("Run A · completed Dec 10, 14:02"));
    auto *detail = child<QLabel>(dialog, "newScenarioRunDetail");
    QVERIFY(detail->isVisibleTo(&dialog));
    QCOMPARE(detail->text(),
             QStringLiteral("Engine 6.0.0-alpha.4 · continuity error: runoff −0.12%, flow 0.08%"));
    // An error that rounds to zero has no sign.
    State tiny = designState();
    tiny.runs[0].runoffError = -0.001;
    dialog.setRun(tiny, QStringLiteral("run-a"));
    QCOMPARE(detail->text(),
             QStringLiteral("Engine 6.0.0-alpha.4 · continuity error: runoff 0.00%, flow 0.08%"));
    // Either part alone when the run recorded only one.
    State noEngine = designState();
    noEngine.runs[0].engineVersion.clear();
    dialog.setRun(noEngine, QStringLiteral("run-a"));
    QCOMPARE(detail->text(), QStringLiteral("Continuity error: runoff −0.12%, flow 0.08%"));
    State engineOnly = designState();
    engineOnly.runs[0].hasContinuity = false;
    dialog.setRun(engineOnly, QStringLiteral("run-a"));
    QVERIFY(detail->isVisibleTo(&dialog));
    QCOMPARE(detail->text(), QStringLiteral("Engine 6.0.0-alpha.4"));
    dialog.setRun(designState(), QStringLiteral("run-a"));
    // The revision's first line, the scenario whose line holds it, and the short model hash.
    QCOMPARE(plain(child<QLabel>(dialog, "newScenarioRunRevision")),
             QStringLiteral("Used revision R2 “Fixed outfall invert” on Baseline · model hash "
                            "51c0a2…"));

    // A run that did not finish says so, and one without continuity errors shows none.
    dialog.setRun(designState(), QStringLiteral("run-b"));
    QCOMPARE(child<QLabel>(dialog, "newScenarioRunTitle")->text(),
             QStringLiteral("Run B · not completed, started Dec 10, 16:30"));
    QVERIFY(!detail->isVisibleTo(&dialog));
    QCOMPARE(plain(child<QLabel>(dialog, "newScenarioRunRevision")),
             QStringLiteral("Used revision R5 “Upsize the trunk” on Alt A · model hash 51c0a2…"));
}

void TestNewScenarioDialog::startsFromTheRunsRevision()
{
    NewScenarioDialog dialog;
    dialog.setRun(designState(), QStringLiteral("run-a"));
    auto *fromRun = child<QRadioButton>(dialog, "newScenarioFromRun");
    auto *fromLatest = child<QRadioButton>(dialog, "newScenarioFromLatest");
    QCOMPARE(fromRun->text(),
             QStringLiteral("R2, the revision Run A used (results stay comparable)"));
    QVERIFY(fromLatest->isVisibleTo(&dialog));
    QCOMPARE(fromLatest->text(),
             QStringLiteral("R3, the latest Baseline (1 revision newer: Calibrated roughness)"));
    QVERIFY(fromRun->isChecked());
    QCOMPARE(dialog.startRevision(), QStringLiteral("r2"));
    fromLatest->setChecked(true);
    QCOMPARE(dialog.startRevision(), QStringLiteral("r3"));

    QCOMPARE(child<QCheckBox>(dialog, "newScenarioKeepBaseline")->text(),
             QStringLiteral("&Keep Run A as the baseline for result comparisons"));
    QVERIFY(dialog.keepRunAsBaseline());
    QVERIFY(dialog.switchNow());

    // Two revisions newer: the count and the newest one's message.
    State further = designState();
    Revision r6;
    r6.id = QStringLiteral("r6");
    r6.kind = QStringLiteral("edit");
    r6.parents = {QStringLiteral("r3")};
    r6.message = QStringLiteral("Lower C4");
    further.revisions.prepend(r6);
    further.refs[1].revisionId = QStringLiteral("r6");
    dialog.setRun(further, QStringLiteral("run-a"));
    QCOMPARE(fromLatest->text(),
             QStringLiteral("R6, the latest Baseline (2 revisions newer, the newest: Lower C4)"));
    QVERIFY2(fromRun->isChecked(), "a new run starts from its revision again");
    QCOMPARE(fromRun->text(),
             QStringLiteral("R2, the revision Run A used (results stay comparable)"));

    // Run B used Alt A's head: there is nothing newer to offer.
    dialog.setRun(designState(), QStringLiteral("run-b"));
    QVERIFY(!fromLatest->isVisibleTo(&dialog));
    QCOMPARE(dialog.startRevision(), QStringLiteral("r5"));
}

void TestNewScenarioDialog::asksAboutUncommittedChanges()
{
    NewScenarioDialog dialog;
    auto *box = child<QGroupBox>(dialog, "newScenarioUncommitted");
    auto *message = child<QLineEdit>(dialog, "newScenarioCommitMessage");
    auto *switchNow = child<QCheckBox>(dialog, "newScenarioSwitch");
    dialog.setRun(designState(), QStringLiteral("run-a"));
    dialog.setTakenNames({QStringLiteral("Alt A"), QStringLiteral("Baseline")});
    QVERIFY2(!box->isVisibleTo(&dialog), "a clean working copy is not asked about");
    QCOMPARE(dialog.uncommitted(), Uncommitted::None);

    dialog.setUncommitted(5, QStringLiteral("Alt A"), QStringLiteral("r5"),
                          QStringLiteral("Move J7; Raise the J4 invert"));
    child<QLineEdit>(dialog, "newScenarioName")->setText(QStringLiteral("Alt C"));
    QVERIFY(box->isVisibleTo(&dialog));
    QCOMPARE(box->title(), QStringLiteral("Alt A has 5 uncommitted changes"));
    QCOMPARE(child<QRadioButton>(dialog, "newScenarioCommit")->text(),
             QStringLiteral("&Commit them to Alt A first"));
    QCOMPARE(child<QRadioButton>(dialog, "newScenarioPark")->text(),
             QStringLiteral("&Park them as an unnamed revision"));
    QCOMPARE(dialog.uncommitted(), Uncommitted::Park);
    QVERIFY(dialog.createButton()->isEnabled());

    // Commit asks for a message, drafted from the journal.
    child<QRadioButton>(dialog, "newScenarioCommit")->setChecked(true);
    QCOMPARE(dialog.uncommitted(), Uncommitted::Commit);
    QVERIFY(message->isVisibleTo(&dialog));
    QCOMPARE(dialog.commitMessage(), QStringLiteral("Move J7; Raise the J4 invert"));
    message->clear();
    QVERIFY(!dialog.createButton()->isEnabled());
    child<QRadioButton>(dialog, "newScenarioDiscard")->setChecked(true);
    QCOMPARE(dialog.uncommitted(), Uncommitted::Discard);
    QVERIFY(dialog.createButton()->isEnabled());

    // Without the switch the working copy stays as it is.
    switchNow->setChecked(false);
    QVERIFY(!box->isVisibleTo(&dialog));
    QCOMPARE(dialog.uncommitted(), Uncommitted::None);
    switchNow->setChecked(true);
    QVERIFY(box->isVisibleTo(&dialog));

    // Run B used the working copy's base: the changes come along unasked.
    dialog.setRun(designState(), QStringLiteral("run-b"));
    QVERIFY(!box->isVisibleTo(&dialog));
    QCOMPARE(dialog.uncommitted(), Uncommitted::None);

    // On no scenario the question names the working copy.
    dialog.setRun(designState(), QStringLiteral("run-a"));
    dialog.setUncommitted(1, {}, QStringLiteral("r5"), {});
    QCOMPARE(box->title(), QStringLiteral("The working copy has 1 uncommitted change"));
    QCOMPARE(child<QRadioButton>(dialog, "newScenarioCommit")->text(),
             QStringLiteral("&Commit them first"));
}

void TestNewScenarioDialog::startsFromTheWorkingCopy()
{
    // History › New scenario… (HydroCouple/openswmm.gui#23): no run, the working copy's revision.
    NewScenarioDialog dialog;
    dialog.setSource(designState());
    dialog.setUncommitted(5, QStringLiteral("Alt A"), QStringLiteral("r5"), QString());
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QCOMPARE(dialog.windowTitle(), QStringLiteral("New scenario"));
    QCOMPARE(child<QLabel>(dialog, "newScenarioTitle")->text(), QStringLiteral("New scenario"));
    QVERIFY(!child<QFrame>(dialog, "newScenarioRun")->isVisible());
    QVERIFY(!child<QCheckBox>(dialog, "newScenarioKeepBaseline")->isVisible());
    QVERIFY(!dialog.keepRunAsBaseline());
    QVERIFY(!child<QRadioButton>(dialog, "newScenarioFromLatest")->isVisible());
    QCOMPARE(child<QRadioButton>(dialog, "newScenarioFromRun")->text(),
             QStringLiteral("R5 “Upsize the trunk”, the working copy's revision, with its "
                            "uncommitted changes"));
    QCOMPARE(dialog.startRevision(), QStringLiteral("r5"));
    // The scenario starts where the working copy does: its changes come along unasked.
    QVERIFY(!child<QGroupBox>(dialog, "newScenarioUncommitted")->isVisible());
    QCOMPARE(dialog.uncommitted(), NewScenarioDialog::Uncommitted::None);
    QVERIFY(!dialog.createButton()->isEnabled());
    child<QLineEdit>(dialog, "newScenarioName")->setText(QStringLiteral("Alt C"));
    QVERIFY(dialog.createButton()->isEnabled());
}

void TestNewScenarioDialog::checksTheName()
{
    NewScenarioDialog dialog;
    dialog.setRun(designState(), QStringLiteral("run-a"));
    dialog.setTakenNames({QStringLiteral("Alt A"), QStringLiteral("Baseline")});
    auto *name = child<QLineEdit>(dialog, "newScenarioName");
    auto *problem = child<QLabel>(dialog, "newScenarioNameProblem");
    QVERIFY(dialog.createButton()->isDefault());
    QVERIFY2(!dialog.createButton()->isEnabled(), "a scenario needs a name");

    name->setText(QStringLiteral("Baseline"));
    QVERIFY(!dialog.createButton()->isEnabled());
    QVERIFY(problem->isVisibleTo(&dialog));
    QCOMPARE(problem->text(), QStringLiteral("A scenario or milestone is already named Baseline."));

    name->setText(QStringLiteral("  Alt C: detention at J6 "));
    QVERIFY(!problem->isVisibleTo(&dialog));
    QVERIFY(dialog.createButton()->isEnabled());
    QCOMPARE(dialog.name(), QStringLiteral("Alt C: detention at J6"));
    child<QPlainTextEdit>(dialog, "newScenarioDescription")
        ->setPlainText(QStringLiteral("Test a 0.5 ac-ft detention basin upstream of J6.\n"));
    QCOMPARE(dialog.description(),
             QStringLiteral("Test a 0.5 ac-ft detention basin upstream of J6."));

    // A run older than the history has no revision to start from.
    State old = designState();
    old.runs[0].revisionId.clear();
    dialog.setRun(old, QStringLiteral("run-a"));
    QVERIFY(dialog.startRevision().isEmpty());
    QVERIFY(!dialog.createButton()->isEnabled());
}

void TestNewScenarioDialog::accessibilityAndCapture()
{
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        NewScenarioDialog dialog;
        dialog.setRun(designState(), QStringLiteral("run-a"));
        dialog.setTakenNames({QStringLiteral("Alt A"), QStringLiteral("Baseline")});
        dialog.setUncommitted(5, QStringLiteral("Alt A"), QStringLiteral("r5"),
                              QStringLiteral("Move J7"));
        child<QLineEdit>(dialog, "newScenarioName")
            ->setText(QStringLiteral("Alt C: detention at J6"));
        child<QPlainTextEdit>(dialog, "newScenarioDescription")
            ->setPlainText(QStringLiteral(
                "Test a 0.5 ac-ft detention basin upstream of J6 against the Run A conditions."));
        swmmvis_test::assertDialogA11y(&dialog);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        const QString dir = QStringLiteral(SCENARIO_DIALOG_OUTPUT);
        QVERIFY(QDir().mkpath(dir));
        QVERIFY(dialog.grab().save(dir + (mode == ThemeManager::Mode::Light
                                              ? QStringLiteral("/new-scenario-built.png")
                                              : QStringLiteral("/new-scenario-built-dark.png"))));
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

QTEST_MAIN(TestNewScenarioDialog)
#include "test_new_scenario_dialog.moc"
