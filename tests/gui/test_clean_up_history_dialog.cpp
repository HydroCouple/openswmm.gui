/**
 * @file      test_clean_up_history_dialog.cpp
 * @brief     Scenario Manager › Clean up… (screen 20, G22), on real dry runs and clean ups.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The project has four revisions of Baseline: R1 with run A, R2 without a run, R3 with runs B and
 * C, and R4, the head, with run D. The test checks the numbers of each part and rule, cleans up a
 * copy through the service, and drives the dialog as a person would. Light and dark captures go
 * to tests/output/scenario_dialogs for the conformance review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "scenario_fixture.h"

#include "dialog_a11y_checks.h"
#include "history/cleanupmodel.h"
#include "history/scenarioservice.h"
#include "ui/dialogs/cleanuphistorydialog.h"
#include "ui/theme/thememanager.h"

#include <QCheckBox>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTableView>
#include <QTest>

using namespace openswmmvis::history;
using openswmmvis::ui::CleanUpHistoryDialog;
using openswmmvis::ui::ThemeManager;

namespace
{

const QString kOutput = QStringLiteral(SCENARIO_TEST_OUTPUT);
const QString kDialogs = QStringLiteral(SCENARIO_DIALOG_OUTPUT);
constexpr qint64 kRoom = qint64(68) * 1000 * 1000 * 1000;

template <typename T> T *child(QWidget &parent, const char *name)
{
    T *w = parent.findChild<T *>(QLatin1String(name));
    if (!w)
        qFatal("no child %s", name);
    return w;
}

} // namespace

class TestCleanUpHistoryDialog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void partsAndRulesDecideWhatGoes();
    void resultFilesAreOutsideTheProject();
    void compactingNeedsRoom();
    void theServiceFreesWhatTheDryRunSaid();
    void dialogDrivesTheModel();
    void accessibilityAndCapture();

private:
    /// Put the dry runs the model asks for into it.
    void check(CleanUpModel *model, const QString &project);
    void compareRows(const CleanUpModel &model, const QStringList &runs);

    QString mProject;
    QStringList mRevisions; ///< R1 to R4.
    State mState;
};

void TestCleanUpHistoryDialog::initTestCase()
{
    scenario_fixture::Builder b(kOutput + QStringLiteral("/project"),
                                QStringLiteral(SCENARIO_TEST_MODEL),
                                QStringLiteral("site_drainage_model.gpkg"));
    const auto c7 = [](const char *n) {
        return QVector<scenario_fixture::Edit>{{QStringLiteral("^(C7\\s+J6\\s+J8\\s+)\\S+"),
                                                QStringLiteral("\\1%1").arg(QLatin1String(n))}};
    };
    QVERIFY2(b.save(b.outputToProject()), qPrintable(b.error()));
    mRevisions << b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    QVERIFY2(b.run(), qPrintable(b.error()));
    QVERIFY2(b.save(c7("96.00")), qPrintable(b.error()));
    mRevisions << b.commit(QStringLiteral("Lengthen C7"));
    QVERIFY2(b.save(c7("97.00")), qPrintable(b.error()));
    mRevisions << b.commit(QStringLiteral("Lengthen C7 again"));
    QVERIFY2(b.run() && b.run(), qPrintable(b.error()));
    QVERIFY2(b.save(c7("98.00")), qPrintable(b.error()));
    mRevisions << b.commit(QStringLiteral("Lengthen C7 once more"));
    QVERIFY2(b.run(), qPrintable(b.error()));
    QVERIFY(!mRevisions.contains(QString()));
    mProject = b.project();
    mState = engine::readState(mProject);
    QVERIFY2(mState.ok(), qPrintable(mState.error));
    QCOMPARE(mState.runs.size(), 4);
}

void TestCleanUpHistoryDialog::check(CleanUpModel *model, const QString &project)
{
    PruneReport all, runsKept;
    const Result r = engine::checkPrune(project, model->checkOptions(), &all);
    QVERIFY2(r.ok(), qPrintable(r.error));
    QVERIFY(engine::checkPrune(project, {}, &runsKept).ok());
    model->setReports(all, runsKept);
}

void TestCleanUpHistoryDialog::compareRows(const CleanUpModel &model, const QStringList &runs)
{
    QStringList names;
    for (int row = 0; row < model.rowCount(); ++row)
        names << model.index(row, CleanUpModel::RunName).data().toString();
    names.sort();
    QCOMPARE(names, runs);
}

void TestCleanUpHistoryDialog::partsAndRulesDecideWhatGoes()
{
    CleanUpModel model;
    model.setSource(mState);
    model.setDiskFree(kRoom);
    QVERIFY(model.freesModels() && model.deletesRuns() && model.compacts()); // all three (owner)
    check(&model, mProject);

    // No run is 30 days old: only R2 goes, the one revision with neither a run nor the head.
    compareRows(model, {});
    QCOMPARE(model.revisionCount(), 4);
    QCOMPARE(model.prunedRevisions(), 1);
    QCOMPARE(model.keptRevisions(), 3);
    QCOMPARE(model.freedWithRuns(), 0);
    auto kept = model.kept();
    QCOMPARE(kept.size(), 2);
    QCOMPARE(kept[0].count, 1); // the head
    QCOMPARE(kept[1].reason, QStringLiteral("Kept runs' revisions"));
    QCOMPARE(kept[1].count, 2);
    QVERIFY(model.canFree());

    // Runs of any age, the newest of each revision staying: the older run of R3.
    QSignalSpy needed(&model, &CleanUpModel::checkNeeded);
    model.setRunRules(-1, true);
    QCOMPARE(needed.count(), 1);
    check(&model, mProject);
    compareRows(model, {QStringLiteral("Run B")});
    QCOMPARE(model.index(0, CleanUpModel::RevisionName).data().toString(),
             QStringLiteral("R3 · Baseline"));
    QCOMPARE(model.prunedRevisions(), 1);

    // Every run off the head: R1 and R3 lose their last run, so their model data goes too.
    model.setRunRules(-1, false);
    check(&model, mProject);
    compareRows(model, {QStringLiteral("Run A"), QStringLiteral("Run B"), QStringLiteral("Run C")});
    QCOMPARE(model.prunedRevisions(), 3);
    QCOMPARE(model.freedWithRuns(), 2);
    QVERIFY(model.runBytes() > 0 && model.modelBytes() > 0);
    QCOMPARE(model.freedBytes(), model.runBytes() + model.modelBytes());
    QVERIFY(model.fileBytesAfter() < model.fileBytes());
    QCOMPARE(model.gain(), model.fileBytes() - model.fileBytesAfter());

    // Leaving the runs out needs no new dry run.
    needed.clear();
    model.setDeletesRuns(false);
    QCOMPARE(needed.count(), 0);
    QCOMPARE(model.prunedRevisions(), 1);
    QCOMPARE(model.freedBytes(), model.modelBytes());
    QVERIFY(model.options().runsOlderThanDays < 0.0);
    model.setDeletesRuns(true);
    model.setFreesModels(false);
    QVERIFY(model.options().keepModels);
    QCOMPARE(model.freedBytes(), model.runBytes());
    model.setDeletesRuns(false);
    model.setCompacts(false);
    QVERIFY(!model.canFree());
}

// A run's HDF5 files lie beside the project: deleting them frees disk space, not room in the file.
void TestCleanUpHistoryDialog::resultFilesAreOutsideTheProject()
{
    CleanUpModel model;
    model.setSource(mState);
    model.setDiskFree(kRoom);
    model.setFreesModels(false);
    PruneReport report;
    report.fileBytes = 1000;
    report.runs = {{mState.runs[0].id, {}, {}, true, 700, 600},
                   {mState.runs[1].id, {}, {}, true, 50}};
    model.setReports(report, report);
    QCOMPARE(model.runBytes(), 750);
    QCOMPARE(model.resultFileBytes(), 600);
    QCOMPARE(model.fileBytesAfter(), 850);
    QCOMPARE(model.gain(), 750);
    openswmmvis::ui::CleanUpHistoryDialog dialog(&model, QStringLiteral("project.gpkg"), 2);
    const auto says = [&dialog](const QString &text) {
        const auto labels = dialog.findChildren<QLabel *>();
        return std::any_of(labels.cbegin(), labels.cend(),
                           [&](const QLabel *l) { return l->text().contains(text); });
    };
    QVERIFY(says(QStringLiteral("600 bytes of this is in HDF5 files beside the project.")));
    model.setCompacts(false);
    QCOMPARE(model.gain(), 750);
    QVERIFY(says(QStringLiteral("600 bytes in HDF5 files, the rest inside the project file")));
    model.setDeletesRuns(false);
    QCOMPARE(model.resultFileBytes(), 0);
}

void TestCleanUpHistoryDialog::compactingNeedsRoom()
{
    CleanUpModel model;
    model.setSource(mState);
    check(&model, mProject);
    model.setDiskFree(model.fileBytes() - 1);
    QVERIFY(!model.canCompact() && !model.compacts());
    QVERIFY(!model.options().compact);
    QCOMPARE(model.fileBytesAfter(), model.fileBytes());
    model.setDiskFree(model.fileBytes());
    QVERIFY(model.compacts());
}

void TestCleanUpHistoryDialog::theServiceFreesWhatTheDryRunSaid()
{
    const QString dir = kOutput + QStringLiteral("/service");
    QDir(dir).removeRecursively();
    QVERIFY(QDir().mkpath(dir));
    const QString copy = dir + QStringLiteral("/project.gpkg");
    QVERIFY(QFile::copy(mProject, copy));

    ScenarioService service;
    service.setProjectPath(copy);
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy() && service.state().runs.size() == 4, 30000);
    CleanUpModel model;
    model.setSource(service.state());
    model.setDiskFree(kRoom);
    model.setRunRules(-1, false);
    bool checked = false;
    service.checkPrune(model.checkOptions(),
                       [&](const Result &r, const PruneReport &all, const PruneReport &runsKept) {
                           QVERIFY2(r.ok(), qPrintable(r.error));
                           model.setReports(all, runsKept);
                           checked = true;
                       });
    QTRY_VERIFY_WITH_TIMEOUT(checked, 30000);
    const qint64 before = QFileInfo(copy).size();
    QCOMPARE(model.fileBytes(), before);

    PruneReport done;
    bool freed = false;
    service.prune(model.options(), [&](const Result &r, const PruneReport &report) {
        QVERIFY2(r.ok(), qPrintable(r.error));
        done = report;
        freed = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(freed && !service.isBusy(), 60000);
    QCOMPARE(done.revisions, 3);
    const qint64 after = QFileInfo(copy).size();
    QCOMPARE(done.compactedBytes, after);
    // "about": the estimate is within a quarter of what went.
    const double went = double(before - after);
    QVERIFY2(std::abs(double(model.gain()) - went) < 0.25 * went,
             qPrintable(QStringLiteral("said %1, went %2").arg(model.gain()).arg(went)));

    // The service read the history again: every revision is in the log, one run is left.
    QCOMPARE(service.state().revisions.size(), 4);
    QCOMPARE(service.state().runs.size(), 1);
    // Nothing is left to do.
    check(&model, copy);
    QCOMPARE(model.alreadyPruned(), 3);
    QCOMPARE(model.revisionCount(), 4);
    QVERIFY(!model.canFree());
    const Result old = engine::switchTo(copy, mRevisions[0], SWMM_SCN_DISCARD, {});
    QCOMPARE(old.code, int(SWMM_SCN_ERR_PRUNED));
    QVERIFY2(engine::switchTo(copy, mRevisions[3], SWMM_SCN_DISCARD, {}).ok(), "the head opens");
}

void TestCleanUpHistoryDialog::dialogDrivesTheModel()
{
    CleanUpModel model;
    model.setSource(mState);
    model.setDiskFree(kRoom);
    check(&model, mProject);
    connect(&model, &CleanUpModel::checkNeeded, &model, [&] { check(&model, mProject); });
    CleanUpHistoryDialog dialog(&model, QStringLiteral("site_drainage_model.gpkg"), 4);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    auto *subtitle = child<QLabel>(dialog, "cleanUpSubtitle");
    QCOMPARE(subtitle->text(),
             QStringLiteral("site_drainage_model.gpkg · %1 · 4 revisions · 4 runs")
                 .arg(CleanUpModel::sizeText(QFileInfo(mProject).size())));
    auto *table = child<QTableView>(dialog, "cleanUpTable");
    QVERIFY(!table->isVisible());
    QCOMPARE(child<QLabel>(dialog, "cleanUpRunsNote")->text(), QStringLiteral("No run matches."));
    child<QCheckBox>(dialog, "cleanUpOlder")->click();
    QVERIFY(!child<QSpinBox>(dialog, "cleanUpDays")->isEnabled());
    QVERIFY(table->isVisible());
    child<QCheckBox>(dialog, "cleanUpNewest")->click();
    QVERIFY(child<QLabel>(dialog, "cleanUpRunsTotal")->text().startsWith(QStringLiteral("3 runs")));
    QCOMPARE(child<QLabel>(dialog, "cleanUpRunsNote")->text(),
             QStringLiteral("Deleting these runs lets 2 more revisions' model data go; it is "
                            "counted above."));
    QVERIFY(child<QLabel>(dialog, "cleanUpModelsText")
                ->text()
                .contains(QStringLiteral("<b>3 of 4 revisions</b>")));

    auto *free = child<QPushButton>(dialog, "cleanUpFree");
    QVERIFY(!free->isDefault() && !free->autoDefault()); // Enter must not delete runs
    QCOMPARE(free->text(), QStringLiteral("&Free %1").arg(CleanUpModel::sizeText(model.gain())));
    QVERIFY(child<QLabel>(dialog, "cleanUpSummary")->text().contains(QStringLiteral("goes from")));
    child<QCheckBox>(dialog, "cleanUpCompact")->click();
    QVERIFY(child<QLabel>(dialog, "cleanUpSummary")->text().contains(QStringLiteral("inside the")));
    child<QCheckBox>(dialog, "cleanUpModels")->click();
    child<QCheckBox>(dialog, "cleanUpRuns")->click();
    QVERIFY(!free->isEnabled());
    child<QCheckBox>(dialog, "cleanUpModels")->click();
    QVERIFY(free->isEnabled());

    // While a dry run is under way the numbers are old: nothing can be freed on them.
    dialog.setChecking(true);
    QVERIFY(!free->isEnabled());
    dialog.setChecking(false);
    QSignalSpy asked(&dialog, &CleanUpHistoryDialog::freeRequested);
    free->click();
    QCOMPARE(asked.count(), 1);
    dialog.setFreeing(true);
    QVERIFY(!free->isEnabled() && !child<QPushButton>(dialog, "cleanUpCancel")->isEnabled());
    dialog.reject();
    QVERIFY(dialog.isVisible()); // it cannot be left half way
    dialog.setFreeing(false);
    dialog.setFailure(QStringLiteral("the disk is full"));
    QCOMPARE(child<QLabel>(dialog, "cleanUpBannerText")->text(),
             QStringLiteral("the disk is full"));
    dialog.reject();
    QVERIFY(!dialog.isVisible());
}

void TestCleanUpHistoryDialog::accessibilityAndCapture()
{
    QVERIFY(QDir().mkpath(kDialogs));
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        CleanUpModel model;
        model.setSource(mState);
        model.setDiskFree(kRoom);
        model.setRunRules(30, false);
        PruneReport all, runsKept;
        PruneOptions every;
        every.runsOlderThanDays = 0;
        QVERIFY(engine::checkPrune(mProject, every, &all).ok());
        QVERIFY(engine::checkPrune(mProject, {}, &runsKept).ok());
        model.setReports(all, runsKept);
        CleanUpHistoryDialog dialog(&model, QStringLiteral("site_drainage_model.gpkg"), 4);
        swmmvis_test::assertDialogA11y(&dialog);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QCOMPARE(dialog.width(), 780);
        QVERIFY(dialog.grab().save(kDialogs + (mode == ThemeManager::Mode::Light
                                                   ? QStringLiteral("/clean-up-built.png")
                                                   : QStringLiteral("/clean-up-built-dark.png"))));
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

QTEST_MAIN(TestCleanUpHistoryDialog)
#include "test_clean_up_history_dialog.moc"
