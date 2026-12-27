/**
 * @file      test_switch_scenario_dialog.cpp
 * @brief     History › Switch scenario…: the list, the uncommitted-changes question and
 *            accessibility.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/switchscenariodialog.h"

#include "dialog_a11y_checks.h"
#include "history/scenariolistmodel.h"
#include "ui/theme/thememanager.h"

#include <QCheckBox>
#include <QDir>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPushButton>
#include <QRadioButton>
#include <QTest>

using openswmmvis::history::Revision;
using openswmmvis::history::ScenarioListModel;
using openswmmvis::history::ScenarioRef;
using openswmmvis::history::State;
using openswmmvis::ui::SwitchScenarioDialog;
using openswmmvis::ui::ThemeManager;
using Uncommitted = SwitchScenarioDialog::Uncommitted;

namespace
{

/// The design's project: Baseline at r3, Alt A at r5 with five uncommitted changes, Alt B at
/// r6, and Alt C named at r5, where the working copy is.
State designState()
{
    State s;
    s.path = QStringLiteral("project.gpkg");
    const auto revision = [](const char *id, QStringList parents) {
        Revision r;
        r.id = QLatin1String(id);
        r.kind = QStringLiteral("edit");
        r.parents = std::move(parents);
        return r;
    };
    s.revisions = {revision("r6", {"r3"}), revision("r5", {"r4"}), revision("r4", {"r2"}),
                   revision("r3", {"r2"}), revision("r2", {"r1"}), revision("r1", {})};
    s.revisions[0].scenarios = {QStringLiteral("Alt B")};
    s.revisions[1].scenarios = {QStringLiteral("Alt A"), QStringLiteral("Alt C")};
    s.revisions[3].scenarios = {QStringLiteral("Baseline")};
    const auto ref = [](const char *name, const char *revisionId, const char *description) {
        ScenarioRef r;
        r.name = QLatin1String(name);
        r.kind = QStringLiteral("scenario");
        r.revisionId = QLatin1String(revisionId);
        r.description = QLatin1String(description);
        return r;
    };
    s.refs = {ref("Alt A", "r5", "upsized trunk"), ref("Alt B", "r6", "green infrastructure"),
              ref("Alt C", "r5", ""), ref("Baseline", "r3", "")};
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

/// G16: a view saved with Alt B's head, r6, and one with r5, the head of Alt A and Alt C.
QHash<QString, SwitchScenarioDialog::ViewOffer> designOffers()
{
    return {{QStringLiteral("r6"),
             {QStringLiteral("R6"),
              QStringLiteral("Saved by Ada Modeler, Dec 16: 6 layers with their styles and "
                             "labels, and the map extent.")}},
            {QStringLiteral("r5"),
             {QStringLiteral("R5"), QStringLiteral("Saved by Grace Hydro, Dec 15: 1 layer with "
                                                   "its style.")}}};
}

} // namespace

class TestSwitchScenarioDialog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void listsTheScenarios();
    void asksAboutUncommittedChanges();
    void offersTheSavedView();
    void keepsTheChoiceWhenTheHistoryRefreshes();
    void accessibilityAndCapture();

private:
    ScenarioListModel mModel;
};

void TestSwitchScenarioDialog::initTestCase()
{
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
    mModel.setState(designState());
    QCOMPARE(mModel.rowCount(), 4);
}

void TestSwitchScenarioDialog::listsTheScenarios()
{
    SwitchScenarioDialog dialog(&mModel);
    QCOMPARE(dialog.windowTitle(), QStringLiteral("Switch scenario"));
    QVERIFY(dialog.scenario().isEmpty());
    QVERIFY(!dialog.switchButton()->isEnabled());
    QVERIFY(dialog.switchButton()->isDefault());

    dialog.setScenario(QStringLiteral("Alt B"));
    QCOMPARE(dialog.scenario(), QStringLiteral("Alt B"));
    QVERIFY(dialog.switchButton()->isEnabled());
    // A clean working copy is not asked about.
    QCOMPARE(dialog.uncommitted(), Uncommitted::None);

    // The current scenario is no switch.
    dialog.setScenario(QStringLiteral("Alt A"));
    QVERIFY(dialog.scenario().isEmpty());
    QVERIFY(!dialog.switchButton()->isEnabled());
}

void TestSwitchScenarioDialog::asksAboutUncommittedChanges()
{
    SwitchScenarioDialog dialog(&mModel);
    auto *box = child<QGroupBox>(dialog, "switchUncommitted");
    auto *message = child<QLineEdit>(dialog, "switchCommitMessage");
    dialog.setUncommitted(5, QStringLiteral("Alt A: upsized trunk"), QStringLiteral("r5"),
                          QStringLiteral("Move J7; Raise the J4 invert"));
    QVERIFY2(!box->isVisibleTo(&dialog), "nothing is selected yet");

    dialog.setScenario(QStringLiteral("Alt B"));
    QVERIFY(box->isVisibleTo(&dialog));
    QCOMPARE(box->title(), QStringLiteral("Alt A: upsized trunk has 5 uncommitted changes"));
    QCOMPARE(child<QRadioButton>(dialog, "switchCommit")->text(),
             QStringLiteral("&Commit them to Alt A: upsized trunk first"));
    QCOMPARE(child<QRadioButton>(dialog, "switchPark")->text(),
             QStringLiteral("&Park them as an unnamed revision"));
    QCOMPARE(dialog.uncommitted(), Uncommitted::Park);
    QVERIFY(!message->isVisibleTo(&dialog));

    // Commit asks for a message, drafted from the journal.
    child<QRadioButton>(dialog, "switchCommit")->setChecked(true);
    QCOMPARE(dialog.uncommitted(), Uncommitted::Commit);
    QVERIFY(message->isVisibleTo(&dialog));
    QCOMPARE(dialog.commitMessage(), QStringLiteral("Move J7; Raise the J4 invert"));
    QVERIFY(dialog.switchButton()->isEnabled());
    message->clear();
    QVERIFY(!dialog.switchButton()->isEnabled());

    child<QRadioButton>(dialog, "switchDiscard")->setChecked(true);
    QCOMPARE(dialog.uncommitted(), Uncommitted::Discard);
    QVERIFY(dialog.switchButton()->isEnabled());

    // Alt C starts where the working copy does, so the changes come along unasked.
    dialog.setScenario(QStringLiteral("Alt C"));
    QVERIFY(!box->isVisibleTo(&dialog));
    QCOMPARE(dialog.uncommitted(), Uncommitted::None);
    QVERIFY(dialog.switchButton()->isEnabled());

    // On no scenario the question names the working copy.
    dialog.setUncommitted(1, {}, QStringLiteral("r5"), {});
    dialog.setScenario(QStringLiteral("Baseline"));
    QCOMPARE(box->title(), QStringLiteral("The working copy has 1 uncommitted change"));
    QCOMPARE(child<QRadioButton>(dialog, "switchCommit")->text(),
             QStringLiteral("&Commit them first"));
}

void TestSwitchScenarioDialog::offersTheSavedView()
{
    SwitchScenarioDialog dialog(&mModel);
    auto *box = child<QFrame>(dialog, "switchViewBox");
    auto *restore = child<QCheckBox>(dialog, "switchRestoreView");
    dialog.setViewOffers(designOffers());
    QVERIFY2(!box->isVisibleTo(&dialog), "nothing is selected yet");
    QVERIFY(!dialog.restoreView());

    dialog.setScenario(QStringLiteral("Alt B"));
    QVERIFY(box->isVisibleTo(&dialog));
    QCOMPARE(restore->text(), QStringLiteral("&Restore the view saved with R6"));
    QCOMPARE(child<QLabel>(dialog, "switchViewDetail")->text(),
             QStringLiteral("Saved by Ada Modeler, Dec 16: 6 layers with their styles and labels, "
                            "and the map extent. Unchecked, the current view stays."));
    QVERIFY2(restore->isChecked(), "checked when there is one");
    QVERIFY(dialog.restoreView());
    restore->setChecked(false);
    QVERIFY(!dialog.restoreView());

    // Baseline's head has none.
    dialog.setScenario(QStringLiteral("Baseline"));
    QVERIFY(!box->isVisibleTo(&dialog));
    QVERIFY(!dialog.restoreView());

    // Alt C's head has one; a scenario chosen again is offered checked again.
    dialog.setScenario(QStringLiteral("Alt C"));
    QCOMPARE(restore->text(), QStringLiteral("&Restore the view saved with R5"));
    QVERIFY(dialog.restoreView());
    dialog.setScenario(QStringLiteral("Alt B"));
    QVERIFY(dialog.restoreView());

    // The current scenario is no switch, so nothing is offered.
    dialog.setScenario(QStringLiteral("Alt A"));
    QVERIFY(!box->isVisibleTo(&dialog));
    QVERIFY(!dialog.restoreView());

    // Offers that arrive after the choice show at once.
    SwitchScenarioDialog late(&mModel);
    late.setScenario(QStringLiteral("Alt B"));
    QVERIFY(!late.restoreView());
    late.setViewOffers(designOffers());
    QVERIFY(late.restoreView());
}

void TestSwitchScenarioDialog::keepsTheChoiceWhenTheHistoryRefreshes()
{
    // A run that ends while the dialog is open reads the history again: the scenario chosen, its
    // offered view and the Switch button stay.
    SwitchScenarioDialog dialog(&mModel);
    dialog.setViewOffers(designOffers());
    dialog.setScenario(QStringLiteral("Alt B"));
    QVERIFY(dialog.restoreView());
    mModel.setState(designState());
    QCOMPARE(dialog.scenario(), QStringLiteral("Alt B"));
    QVERIFY(dialog.restoreView());
    QVERIFY(dialog.switchButton()->isEnabled());
}

void TestSwitchScenarioDialog::accessibilityAndCapture()
{
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        SwitchScenarioDialog dialog(&mModel);
        dialog.setUncommitted(5, QStringLiteral("Alt A: upsized trunk"), QStringLiteral("r5"),
                              QStringLiteral("Move J7"));
        dialog.setScenario(QStringLiteral("Alt B"));
        swmmvis_test::assertDialogA11y(&dialog);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        const QString dir = QStringLiteral(SCENARIO_DIALOG_OUTPUT);
        QVERIFY(QDir().mkpath(dir));
        QVERIFY(dialog.grab().save(dir + (mode == ThemeManager::Mode::Light
                                              ? QStringLiteral("/switch-built.png")
                                              : QStringLiteral("/switch-built-dark.png"))));

        // Screen 16b: the same switch, offering the view saved with Alt B's head.
        SwitchScenarioDialog withView(&mModel);
        withView.setUncommitted(5, QStringLiteral("Alt A: upsized trunk"), QStringLiteral("r5"),
                                QStringLiteral("Move J7"));
        withView.setViewOffers(designOffers());
        withView.setScenario(QStringLiteral("Alt B"));
        swmmvis_test::assertDialogA11y(&withView);
        withView.show();
        QVERIFY(QTest::qWaitForWindowExposed(&withView));
        QVERIFY(withView.grab().save(
            dir + (mode == ThemeManager::Mode::Light
                       ? QStringLiteral("/16b-switch-with-view-built.png")
                       : QStringLiteral("/16b-switch-with-view-built-dark.png"))));
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

QTEST_MAIN(TestSwitchScenarioDialog)
#include "test_switch_scenario_dialog.moc"
