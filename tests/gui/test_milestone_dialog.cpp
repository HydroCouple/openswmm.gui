/**
 * @file      test_milestone_dialog.cpp
 * @brief     History › Milestone…: name, revision, note, validation and accessibility.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/milestonedialog.h"

#include "dialog_a11y_checks.h"

#include <QComboBox>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTest>

using openswmmvis::ui::MilestoneDialog;

class TestMilestoneDialog : public QObject
{
    Q_OBJECT

private slots:
    void namesARevision();
    void nameMustBeNewAndNonEmpty();
    void accessibilityAndCapture();
};

namespace
{

void fill(MilestoneDialog &dialog)
{
    dialog.addRevision(QStringLiteral("r5"), QStringLiteral("R5 · Ponding area at J8"));
    dialog.addRevision(QStringLiteral("r3"), QStringLiteral("R3 · Calibrated roughness"));
    dialog.setTakenNames(
        {QStringLiteral("Baseline"), QStringLiteral("Alt A"), QStringLiteral("Permit submittal")});
}

} // namespace

void TestMilestoneDialog::namesARevision()
{
    MilestoneDialog dialog;
    fill(dialog);
    QCOMPARE(dialog.windowTitle(), QStringLiteral("Milestone"));
    QCOMPARE(dialog.findChild<QLabel *>(QStringLiteral("milestoneTitle"))->text(),
             QStringLiteral("New milestone"));
    QCOMPARE(dialog.revisionId(), QStringLiteral("r5")); // the first, newest
    dialog.setCurrentRevision(QStringLiteral("r3"));
    QCOMPARE(dialog.revisionId(), QStringLiteral("r3"));
    dialog.findChild<QLineEdit *>(QStringLiteral("milestoneName"))
        ->setText(QStringLiteral("  Design review 1 "));
    dialog.findChild<QPlainTextEdit *>(QStringLiteral("milestoneNote"))
        ->setPlainText(QStringLiteral("Sent to the county."));
    QCOMPARE(dialog.name(), QStringLiteral("Design review 1"));
    QCOMPARE(dialog.note(), QStringLiteral("Sent to the county."));
    QVERIFY(dialog.createButton()->isEnabled());
    QVERIFY(dialog.createButton()->isDefault());
}

void TestMilestoneDialog::nameMustBeNewAndNonEmpty()
{
    MilestoneDialog dialog;
    fill(dialog);
    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("milestoneName"));
    auto *problem = dialog.findChild<QLabel *>(QStringLiteral("milestoneNameProblem"));
    QVERIFY(!dialog.createButton()->isEnabled());
    name->setText(QStringLiteral("Permit submittal"));
    QVERIFY(!dialog.createButton()->isEnabled());
    QVERIFY(problem->isVisibleTo(&dialog));
    QCOMPARE(problem->text(),
             QStringLiteral("A scenario or milestone is already named Permit submittal."));
    name->setText(QStringLiteral("Permit resubmittal"));
    QVERIFY(dialog.createButton()->isEnabled());
    QVERIFY(!problem->isVisibleTo(&dialog));
}

void TestMilestoneDialog::accessibilityAndCapture()
{
    MilestoneDialog dialog;
    fill(dialog);
    swmmvis_test::assertDialogA11y(&dialog);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    const QString dir = QStringLiteral(SCENARIO_DIALOG_OUTPUT);
    QVERIFY(QDir().mkpath(dir));
    QVERIFY(dialog.grab().save(dir + QStringLiteral("/milestone-built.png")));
}

QTEST_MAIN(TestMilestoneDialog)
#include "test_milestone_dialog.moc"
