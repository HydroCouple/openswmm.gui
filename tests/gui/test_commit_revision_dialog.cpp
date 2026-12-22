/**
 * @file      test_commit_revision_dialog.cpp
 * @brief     Commit revision (screen 03): strings, draft, options, model check and accessibility.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The dialog is filled with the design's own state (Alt A, R7 on R5, five objects), so its
 * captures in tests/output/scenario_dialogs compare with screen 03 side by side.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/commitrevisiondialog.h"

#include "dialog_a11y_checks.h"
#include "ui/theme/thememanager.h"

#include <QAbstractItemModel>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTest>

using openswmmvis::history::Actor;
using openswmmvis::history::ChangeKind;
using openswmmvis::history::ObjectChange;
using openswmmvis::ui::CommitRevisionDialog;
using openswmmvis::ui::ThemeManager;

namespace
{

const QString kOutput = QStringLiteral(SCENARIO_DIALOG_OUTPUT);

QVector<ObjectChange> designChanges()
{
    return {
        {ChangeKind::Added, QStringLiteral("link"), QStringLiteral("C12"),
         QStringLiteral("Conduit, J9 to J4")},
        {ChangeKind::Removed, QStringLiteral("link"), QStringLiteral("C3"),
         QStringLiteral("Conduit, J9 to J3")},
        {ChangeKind::Modified, QStringLiteral("link"), QStringLiteral("C6"),
         QStringLiteral("Diameter, roughness")},
        {ChangeKind::Modified, QStringLiteral("node"), QStringLiteral("J4"),
         QStringLiteral("Invert elevation")},
        {ChangeKind::Moved, QStringLiteral("node"), QStringLiteral("J7"),
         QStringLiteral("26 ft east-northeast")},
    };
}

/// The design's state: screen 03 as mocked.
void fill(CommitRevisionDialog &dialog)
{
    dialog.setTarget(QStringLiteral("Alt A"), QStringLiteral("R7"), QStringLiteral("R5"));
    dialog.setChanges(designChanges());
    dialog.setActor({QStringLiteral("Caleb Buahin"), {}, QStringLiteral("SWMMVis 6.0.0-alpha.4")});
    dialog.setDraft({QStringLiteral("Reroute J9 into J4 and upsize C6")});
    dialog.findChild<QPlainTextEdit *>(QStringLiteral("commitDetails"))
        ->setPlainText(QStringLiteral("- Drew C12 (J9 to J4, 1.5 ft) and deleted C3\n"
                                      "- Upsized C6 to 36 in and relined it (n 0.013 to 0.012)\n"
                                      "- Lowered the J4 invert by 0.5 ft\n"
                                      "- Moved J7 to the surveyed manhole position"));
    dialog.setModelCheck(0, 1,
                         QStringLiteral("The J4 invert is now 0.2 ft below the C12 outlet offset"));
}

template <typename T> T *child(QWidget &parent, const char *name)
{
    return parent.findChild<T *>(QLatin1String(name));
}

QString text(QWidget &parent, const char *name)
{
    return child<QLabel>(parent, name)->text();
}

/// Widgets Tab reaches, in order, from @p first.
QStringList tabOrder(QWidget *first)
{
    QStringList names;
    QWidget *w = first;
    do {
        if ((w->focusPolicy() & Qt::TabFocus) && w->isVisibleTo(w->window()) && w->isEnabled())
            names << w->objectName();
        w = w->nextInFocusChain();
    } while (w && w != first);
    return names;
}

} // namespace

class TestCommitRevisionDialog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void headerNamesTheRevision();
    void draftFillsSummaryAndDetails();
    void primaryButtonFollowsRunAfter();
    void milestoneNeedsAName();
    void modelCheckBanner();
    void authorAndTool();
    void changesList();
    void undoMode();
    void savesTheView();
    void accessibility();
    void captures();
};

void TestCommitRevisionDialog::initTestCase()
{
    QVERIFY(QDir().mkpath(kOutput));
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

void TestCommitRevisionDialog::headerNamesTheRevision()
{
    CommitRevisionDialog dialog;
    fill(dialog);
    QCOMPARE(dialog.windowTitle(), QStringLiteral("Commit revision"));
    QCOMPARE(text(dialog, "commitTitle"), QStringLiteral("Commit to Alt A"));
    QCOMPARE(text(dialog, "commitSubtitle"),
             QStringLiteral("New revision R7 on top of R5 · 5 changed objects"));

    dialog.setTarget({}, QStringLiteral("R1"), {});
    dialog.setChanges({designChanges().first()});
    QCOMPARE(text(dialog, "commitTitle"), QStringLiteral("Commit the first revision"));
    QCOMPARE(text(dialog, "commitSubtitle"), QStringLiteral("New revision R1 · 1 changed object"));
}

void TestCommitRevisionDialog::draftFillsSummaryAndDetails()
{
    CommitRevisionDialog dialog;
    dialog.setActor({QStringLiteral("Ada Modeler"), {}, QStringLiteral("SWMMVis")});
    auto *summary = child<QLineEdit>(dialog, "commitSummary");
    auto *details = child<QPlainTextEdit>(dialog, "commitDetails");
    auto *hint = child<QLabel>(dialog, "commitDraftHint");

    dialog.setDraft({QStringLiteral("Move J7"), QStringLiteral("Change C7's diameter")});
    QCOMPARE(summary->text(), QStringLiteral("Move J7; Change C7's diameter"));
    QCOMPARE(details->toPlainText(), QStringLiteral("- Move J7\n- Change C7's diameter"));
    QVERIFY(hint->isVisibleTo(&dialog));
    QCOMPARE(hint->text(),
             QStringLiteral("Drafted from 2 edits in this session’s journal. Edit freely."));
    QCOMPARE(dialog.message(),
             QStringLiteral("Move J7; Change C7's diameter\n\n- Move J7\n- Change C7's diameter"));

    // An edit whose text holds "; " is still one edit.
    dialog.setDraft({QStringLiteral("Delete C3; reroute J3 into J5")});
    QCOMPARE(details->toPlainText(), QString());
    QCOMPARE(hint->text(),
             QStringLiteral("Drafted from 1 edit in this session’s journal. Edit freely."));

    dialog.setDraft({QStringLiteral("Move J7")});
    QCOMPARE(details->toPlainText(), QString());
    QCOMPARE(hint->text(),
             QStringLiteral("Drafted from 1 edit in this session’s journal. Edit freely."));
    QCOMPARE(dialog.message(), QStringLiteral("Move J7"));

    // Nothing journaled: the summary is the user's to write, and Commit waits for it.
    dialog.setDraft({});
    QVERIFY(!hint->isVisibleTo(&dialog));
    QVERIFY(!dialog.commitButton()->isEnabled());
    summary->setText(QStringLiteral("Calibrated roughness"));
    QVERIFY(dialog.commitButton()->isEnabled());
}

void TestCommitRevisionDialog::primaryButtonFollowsRunAfter()
{
    CommitRevisionDialog dialog;
    fill(dialog);
    auto *runAfter = child<QCheckBox>(dialog, "commitRunAfter");
    QVERIFY(runAfter->isChecked());
    QVERIFY(dialog.runAfterCommit());
    QCOMPARE(dialog.commitButton()->text(), QStringLiteral("&Commit and run"));
    QVERIFY(dialog.commitButton()->isDefault());
    runAfter->setChecked(false);
    QVERIFY(!dialog.runAfterCommit());
    QCOMPARE(dialog.commitButton()->text(), QStringLiteral("&Commit"));
}

void TestCommitRevisionDialog::milestoneNeedsAName()
{
    CommitRevisionDialog dialog;
    fill(dialog);
    auto *milestone = child<QCheckBox>(dialog, "commitMilestone");
    auto *name = child<QLineEdit>(dialog, "commitMilestoneName");
    QVERIFY(!milestone->isChecked());
    QVERIFY(!name->isVisibleTo(&dialog));
    QCOMPARE(dialog.milestoneName(), QString());

    milestone->setChecked(true);
    QVERIFY(name->isVisibleTo(&dialog));
    QVERIFY(!dialog.commitButton()->isEnabled());
    name->setText(QStringLiteral("Design review 1"));
    QVERIFY(dialog.commitButton()->isEnabled());
    QCOMPARE(dialog.milestoneName(), QStringLiteral("Design review 1"));

    milestone->setChecked(false);
    QCOMPARE(dialog.milestoneName(), QString());
}

void TestCommitRevisionDialog::modelCheckBanner()
{
    CommitRevisionDialog dialog;
    auto *banner = child<QFrame>(dialog, "modelCheckBanner");
    QVERIFY(!banner->isVisibleTo(&dialog));
    fill(dialog);
    QVERIFY(banner->isVisibleTo(&dialog));
    QCOMPARE(text(dialog, "modelCheckText"),
             QStringLiteral("<b>Model check: 0 errors, 1 warning.</b> The J4 invert is now 0.2 ft "
                            "below the C12 outlet offset. You can commit and fix it in a later "
                            "revision."));
    dialog.setModelCheck(2, 3, QStringLiteral("Node J4 & J5 have no outlet."));
    QVERIFY(text(dialog, "modelCheckText")
                .startsWith(QStringLiteral("<b>Model check: 2 errors, 3 warnings.</b> Node J4 "
                                           "&amp; J5 have no outlet. You can")));
    // A clean check needs no banner, and a check never blocks the commit.
    dialog.setModelCheck(0, 0, {});
    QVERIFY(!banner->isVisibleTo(&dialog));
    QVERIFY(dialog.commitButton()->isEnabled());
}

void TestCommitRevisionDialog::authorAndTool()
{
    CommitRevisionDialog dialog;
    fill(dialog);
    QCOMPARE(text(dialog, "commitAuthor"), QStringLiteral("Caleb Buahin"));
    QCOMPARE(text(dialog, "commitMadeWith"), QStringLiteral("SWMMVis 6.0.0-alpha.4 · no agent"));
    dialog.setActor({QStringLiteral("Ada Modeler"), QStringLiteral("openswmm.mcp"),
                     QStringLiteral("SWMMVis 6.0.0")});
    QCOMPARE(text(dialog, "commitMadeWith"), QStringLiteral("SWMMVis 6.0.0 · openswmm.mcp"));
    // History needs an author.
    dialog.setActor({});
    QVERIFY(!dialog.commitButton()->isEnabled());
}

void TestCommitRevisionDialog::changesList()
{
    CommitRevisionDialog dialog;
    fill(dialog);
    QAbstractItemModel *rows = child<QListView>(dialog, "commitChanges")->model();
    QCOMPARE(rows->rowCount(), 5);
    // What a screen reader announces for each row.
    QCOMPARE(rows->index(0, 0).data().toString(), QStringLiteral("Added C12: Conduit, J9 to J4"));
    QCOMPARE(rows->index(4, 0).data().toString(), QStringLiteral("Moved J7: 26 ft east-northeast"));
}

void TestCommitRevisionDialog::undoMode()
{
    // Undo revision: R7 takes back R5 "Ponding area at J8" on Alt A, which is at R6.
    CommitRevisionDialog dialog;
    dialog.setTarget(QStringLiteral("Alt A: upsized trunk"), QStringLiteral("R7"),
                     QStringLiteral("R6"));
    dialog.setChanges({{ChangeKind::Modified, QStringLiteral("node"), QStringLiteral("J8"),
                        QStringLiteral("Ponded area")}});
    dialog.setActor({QStringLiteral("Caleb Buahin"), {}, QStringLiteral("SWMMVis 6.0.0-alpha.4")});
    dialog.setUndo(QStringLiteral("R5"), QStringLiteral("Ponding area at J8"));
    QCOMPARE(dialog.windowTitle(), QStringLiteral("Undo revision"));
    QCOMPARE(text(dialog, "commitTitle"), QStringLiteral("Undo R5 “Ponding area at J8”"));
    QCOMPARE(text(dialog, "commitSubtitle"),
             QStringLiteral("New revision R7 on top of R6 · 1 changed object"));
    QCOMPARE(dialog.message(), QStringLiteral("Revert \"Ponding area at J8\""));
    QVERIFY(!child<QLabel>(dialog, "commitDraftHint")->isVisibleTo(&dialog));
    QVERIFY(!child<QCheckBox>(dialog, "commitRunAfter")->isVisibleTo(&dialog));
    QVERIFY(!dialog.runAfterCommit());
    QVERIFY(dialog.milestoneName().isEmpty());
    QCOMPARE(dialog.commitButton()->text(), QStringLiteral("&Undo revision"));
    QVERIFY(dialog.commitButton()->isEnabled());
    child<QLineEdit>(dialog, "commitSummary")->clear();
    QVERIFY(!dialog.commitButton()->isEnabled());

    // A revision without a message is named by its number.
    dialog.setUndo(QStringLiteral("R2"), {});
    QCOMPARE(text(dialog, "commitTitle"), QStringLiteral("Undo R2"));
    QCOMPARE(dialog.message(), QStringLiteral("Revert R2"));

    dialog.setUndo(QStringLiteral("R5"), QStringLiteral("Ponding area at J8"));
    swmmvis_test::assertDialogA11y(&dialog);
    dialog.resize(820, dialog.sizeHint().height());
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QVERIFY(dialog.grab().save(kOutput + QStringLiteral("/undo-revision-built.png")));
}

void TestCommitRevisionDialog::savesTheView()
{
    // G16: the view is offered only when the caller describes it.
    const QString summary =
        QStringLiteral("6 layers with their styles and labels, and the map extent");
    CommitRevisionDialog dialog;
    fill(dialog);
    auto *box = child<QFrame>(dialog, "commitViewBox");
    auto *save = child<QCheckBox>(dialog, "commitSaveView");
    QVERIFY(!box->isVisibleTo(&dialog));
    QVERIFY(!dialog.saveView());

    dialog.setViewSummary(summary);
    QVERIFY(box->isVisibleTo(&dialog));
    QCOMPARE(save->text(), QStringLiteral("Save the current &view with this revision"));
    QCOMPARE(text(dialog, "commitViewHint"),
             QStringLiteral("6 layers with their styles and labels, and the map extent. "
                            "Switching to this revision later offers to restore them."));
    QVERIFY2(!save->isChecked(), "unchecked unless the last commit saved one");
    QVERIFY(!dialog.saveView());
    dialog.setSaveView(true);
    QVERIFY(dialog.saveView());

    // Tab reaches it after the changes list.
    const QStringList order{QStringLiteral("commitSummary"),  QStringLiteral("commitDetails"),
                            QStringLiteral("commitChanges"),  QStringLiteral("commitSaveView"),
                            QStringLiteral("commitRunAfter"), QStringLiteral("commitMilestone"),
                            QStringLiteral("commitCancel"),   QStringLiteral("commitAccept")};
    QCOMPARE(tabOrder(child<QLineEdit>(dialog, "commitSummary")), order);

    // Nothing to describe, nothing offered: the choice is kept but not taken.
    dialog.setViewSummary({});
    QVERIFY(!box->isVisibleTo(&dialog));
    QVERIFY(save->isChecked());
    QVERIFY(!dialog.saveView());

    // An undo keeps no view.
    dialog.setViewSummary(summary);
    dialog.setUndo(QStringLiteral("R5"), QStringLiteral("Ponding area at J8"));
    QVERIFY(!box->isVisibleTo(&dialog));
    QVERIFY(!dialog.saveView());
    dialog.setViewSummary(summary);
    QVERIFY(!box->isVisibleTo(&dialog));
}

void TestCommitRevisionDialog::accessibility()
{
    CommitRevisionDialog dialog;
    fill(dialog);
    swmmvis_test::assertDialogA11y(&dialog);
    QCOMPARE(child<QListView>(dialog, "commitChanges")->accessibleName(),
             QStringLiteral("Changes in this revision"));
    QCOMPARE(child<QLineEdit>(dialog, "commitMilestoneName")->accessibleName(),
             QStringLiteral("Milestone name"));
    // Keyboard order follows the reading order; the milestone name joins it when shown.
    auto *summary = child<QLineEdit>(dialog, "commitSummary");
    const QStringList order{QStringLiteral("commitSummary"),   QStringLiteral("commitDetails"),
                            QStringLiteral("commitChanges"),   QStringLiteral("commitRunAfter"),
                            QStringLiteral("commitMilestone"), QStringLiteral("commitCancel"),
                            QStringLiteral("commitAccept")};
    QCOMPARE(tabOrder(summary), order);
    child<QCheckBox>(dialog, "commitMilestone")->setChecked(true);
    child<QLineEdit>(dialog, "commitMilestoneName")->setText(QStringLiteral("Design review 1"));
    QStringList withName = order;
    withName.insert(5, QStringLiteral("commitMilestoneName"));
    QCOMPARE(tabOrder(summary), withName);
}

void TestCommitRevisionDialog::captures()
{
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        CommitRevisionDialog dialog;
        fill(dialog);
        dialog.resize(820, dialog.sizeHint().height());
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        const QString name = mode == ThemeManager::Mode::Light
                                 ? QStringLiteral("03-commit-revision-built.png")
                                 : QStringLiteral("03-commit-revision-built-dark.png");
        QVERIFY(dialog.grab().save(kOutput + QLatin1Char('/') + name));

        // Screen 16a: the same commit, keeping the view.
        CommitRevisionDialog withView;
        fill(withView);
        withView.setViewSummary(
            QStringLiteral("6 layers with their styles and labels, and the map extent"));
        withView.setSaveView(true);
        swmmvis_test::assertDialogA11y(&withView);
        withView.resize(820, withView.sizeHint().height());
        withView.show();
        QVERIFY(QTest::qWaitForWindowExposed(&withView));
        const QString viewName = mode == ThemeManager::Mode::Light
                                     ? QStringLiteral("16a-commit-with-view-built.png")
                                     : QStringLiteral("16a-commit-with-view-built-dark.png");
        QVERIFY(withView.grab().save(kOutput + QLatin1Char('/') + viewName));
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

QTEST_MAIN(TestCommitRevisionDialog)
#include "test_commit_revision_dialog.moc"
