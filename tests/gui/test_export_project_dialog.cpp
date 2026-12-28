/**
 * @file      test_export_project_dialog.cpp
 * @brief     File › Export project… (screen 23, G27), on a real project and real exports.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The project has three revisions of Baseline: R1 with runs A and B, R2 without one, and R3, the
 * head, with run C. The test checks the sizes and choices of the model, exports through the
 * service and reads each copy back, and drives the dialog as a person would. Light and dark
 * captures go to tests/output/scenario_dialogs for the conformance review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "scenario_fixture.h"

#include "dialog_a11y_checks.h"
#include "history/cleanupmodel.h"
#include "history/exportprojectmodel.h"
#include "history/scenarioservice.h"
#include "ui/dialogs/exportprojectdialog.h"
#include "ui/theme/thememanager.h"

#include <QCheckBox>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalSpy>
#include <QTableView>
#include <QTest>

using namespace openswmmvis::history;
using openswmmvis::ui::ExportProjectDialog;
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

class TestExportProjectDialog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void choicesDecideTheSize();
    void resultFilesCanStayBehind();
    void whereItCannotGo();
    void theServiceWritesWhatWasChosen();
    void dialogDrivesTheModel();
    void aProjectWithoutHistoryOrRuns();
    void accessibilityAndCapture();

private:
    QVector<OutsideFile> outside() const;

    QString mProject;
    ExportReport mReport;
};

void TestExportProjectDialog::initTestCase()
{
    scenario_fixture::Builder b(kOutput + QStringLiteral("/project"),
                                QStringLiteral(SCENARIO_TEST_MODEL),
                                QStringLiteral("site_drainage_model.gpkg"));
    const auto c7 = [](const char *n) {
        return QVector<scenario_fixture::Edit>{{QStringLiteral("^(C7\\s+J6\\s+J8\\s+)\\S+"),
                                                QStringLiteral("\\1%1").arg(QLatin1String(n))}};
    };
    QVERIFY2(b.save(b.outputToProject()), qPrintable(b.error()));
    QVERIFY(!b.commit(QStringLiteral("Imported site_drainage_model.inp")).isEmpty());
    QVERIFY2(b.run() && b.run(), qPrintable(b.error()));
    QVERIFY2(b.save(c7("96.00")), qPrintable(b.error()));
    QVERIFY(!b.commit(QStringLiteral("Lengthen C7")).isEmpty());
    QVERIFY2(b.save(c7("97.00")), qPrintable(b.error()));
    QVERIFY(!b.commit(QStringLiteral("Lengthen C7 again")).isEmpty());
    QVERIFY2(b.run(), qPrintable(b.error()));
    mProject = QFileInfo(b.project()).absoluteFilePath();
    const Result r = engine::checkExport(mProject, &mReport);
    QVERIFY2(r.ok(), qPrintable(r.error));
    QCOMPARE(mReport.scenarios, 1);
    QCOMPARE(mReport.revisions, 3);
    QCOMPARE(mReport.runs, 3);
    QCOMPARE(mReport.newestRuns, 1);
}

QVector<OutsideFile> TestExportProjectDialog::outside() const
{
    return {{QStringLiteral("/gis/terrain_1m.tif"), QStringLiteral("Raster layer"), 182000000},
            {QStringLiteral("/gis/parcels.shp"), QStringLiteral("Map layer"), 6000000}};
}

void TestExportProjectDialog::choicesDecideTheSize()
{
    ExportProjectModel model;
    ExportReport report = mReport;
    report.files = {{QStringLiteral("rain.dat"), true, 1000},
                    {QStringLiteral("later.dat"), false, 0}};
    model.setSource(mProject, report, outside());
    // Everything (owner), named after the project and beside it.
    QVERIFY(model.withHistory() && model.runs() == ExportRuns::All);
    QCOMPARE(QFileInfo(model.path()).fileName(), QStringLiteral("site_drainage_model_export.gpkg"));
    QCOMPARE(QFileInfo(model.path()).path(), QFileInfo(mProject).path());
    const qint64 all = report.modelBytes + report.historyBytes + report.runBytes;
    QCOMPARE(model.bytes(), all);
    model.setRuns(ExportRuns::Newest);
    QCOMPARE(model.bytes(), all - report.runBytes + report.newestRunBytes);
    model.setRuns(ExportRuns::None);
    QCOMPARE(model.bytes(), all - report.runBytes);
    model.setRuns(ExportRuns::All);
    model.setWithHistory(false);
    QCOMPARE(model.bytes(), report.modelBytes);
    QVERIFY(!model.options().history && model.options().runs == ExportRuns::None);

    // The input file the project has no copy of comes first, then what the map links to.
    QCOMPARE(model.storedFiles(), QStringList{QStringLiteral("rain.dat")});
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(model.index(0, ExportProjectModel::Name).data().toString(),
             QStringLiteral("later.dat"));
    QVERIFY(model.index(0, ExportProjectModel::Size).data().toString().isEmpty());
    QCOMPARE(model.index(1, ExportProjectModel::Size).data().toString(),
             QStringLiteral("182.0 MB"));
    QCOMPARE(model.listText().count(QLatin1Char('\n')), 2);
}

void TestExportProjectDialog::resultFilesCanStayBehind()
{
    ExportReport report = mReport;
    report.runBytes += 9000000;
    report.newestRunBytes += 4000000;
    report.resultFileBytes = 9000000;
    report.newestResultFileBytes = 4000000;
    ExportProjectModel model;
    model.setSource(mProject, report, {});
    model.setDiskFree(kRoom);
    ExportProjectDialog dialog(&model, false);
    dialog.show();
    auto *files = child<QCheckBox>(dialog, "exportProjectResultFiles");
    auto *banner = child<QLabel>(dialog, "exportProjectBannerText");
    QVERIFY(files->isVisible() && files->isChecked());
    QVERIFY2(files->text().contains(QStringLiteral("9.0 MB")), qPrintable(files->text()));
    QVERIFY(banner->text().contains(QStringLiteral(".results")));
    const qint64 all = model.bytes();
    files->setChecked(false);
    QVERIFY(!model.options().resultFiles);
    QCOMPARE(model.bytes(), all - 9000000);
    QVERIFY(!banner->text().contains(QStringLiteral(".results")));
    model.setDiskFree(all - 9000000); // room for the project file alone
    QVERIFY2(model.problem().isEmpty(), qPrintable(model.problem()));
    model.setWithResultFiles(true);
    QVERIFY(!model.problem().isEmpty());
    model.setRuns(ExportRuns::Newest);
    QCOMPARE(model.resultFileBytes(), 4000000);
    child<QCheckBox>(dialog, "exportProjectRuns")->setChecked(false);
    QVERIFY(files->isVisible() && !files->isEnabled());
    QCOMPARE(model.resultFileBytes(), 0);
    model.setSource(mProject, mReport, {});
    QVERIFY(!files->isVisible());
}

void TestExportProjectDialog::whereItCannotGo()
{
    ExportProjectModel model;
    model.setSource(mProject, mReport, {});
    model.setDiskFree(kRoom);
    QVERIFY(model.problem().isEmpty());
    model.setDiskFree(model.bytes() - 1);
    QVERIFY(!model.problem().isEmpty());
    // Leaving something out needs room for the whole copy and the smaller one.
    model.setDiskFree(model.bytes() + 1);
    QVERIFY(model.problem().isEmpty());
    model.setRuns(ExportRuns::None);
    QVERIFY(!model.problem().isEmpty());
    for (const QString &path :
         {QString(), mProject, QStringLiteral("export.gpkg"),
          QFileInfo(mProject).path() + QStringLiteral("/no_such_folder/export.gpkg")}) {
        model.setPath(path);
        model.setDiskFree(kRoom);
        QVERIFY2(!model.problem().isEmpty(), qPrintable(path));
    }
    model.setPath(QFileInfo(mProject).path() + QStringLiteral("/named"));
    QVERIFY(model.path().endsWith(QStringLiteral("/named.gpkg")));
}

void TestExportProjectDialog::theServiceWritesWhatWasChosen()
{
    const QString dir = kOutput + QStringLiteral("/exports");
    QDir(dir).removeRecursively();
    QVERIFY(QDir().mkpath(dir));
    ScenarioService service;
    service.setProjectPath(mProject);
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy() && service.state().runs.size() == 3, 30000);
    struct Case {
        const char *name;
        ExportOptions options;
        int revisions, runs;
    };
    for (const Case &c : {Case{"whole", {true, ExportRuns::All}, 3, 3},
                          Case{"newest", {true, ExportRuns::Newest}, 3, 1},
                          Case{"no_runs", {true, ExportRuns::None}, 3, 0},
                          Case{"model", {false, ExportRuns::All}, 0, 0}}) {
        ExportProjectModel model;
        model.setSource(mProject, mReport, {});
        model.setWithHistory(c.options.history);
        model.setRuns(c.options.runs);
        model.setPath(dir + QLatin1Char('/') + QLatin1String(c.name));
        bool written = false;
        service.exportProject(model.path(), model.options(), [&](const Result &r) {
            QVERIFY2(r.ok(), qPrintable(r.error));
            written = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(written, 60000);
        const State state = engine::readState(model.path());
        QVERIFY2(state.ok(), qPrintable(state.error));
        QCOMPARE(state.revisions.size(), c.revisions);
        QCOMPARE(state.runs.size(), c.runs);
        QVERIFY(!state.status.dirty || c.revisions == 0);
        // "about": within a quarter of the file.
        const double size = double(QFileInfo(model.path()).size());
        QVERIFY2(std::abs(double(model.bytes()) - size) < 0.25 * size,
                 qPrintable(QStringLiteral("%1: said %2, is %3")
                                .arg(QLatin1String(c.name))
                                .arg(model.bytes())
                                .arg(size)));
    }
}

void TestExportProjectDialog::dialogDrivesTheModel()
{
    ExportProjectModel model;
    model.setSource(mProject, mReport, outside());
    model.setDiskFree(kRoom);
    ExportProjectDialog dialog(&model, true);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto *history = child<QCheckBox>(dialog, "exportProjectHistory");
    auto *runs = child<QCheckBox>(dialog, "exportProjectRuns");
    auto *newest = child<QRadioButton>(dialog, "exportProjectNewestRuns");
    auto *go = child<QPushButton>(dialog, "exportProjectExport");
    auto *path = child<QLineEdit>(dialog, "exportProjectPath");
    QVERIFY(history->isChecked() && runs->isChecked() && go->isEnabled());
    QVERIFY(!child<QCheckBox>(dialog, "exportProjectModel")->isEnabled());
    QVERIFY(child<QLabel>(dialog, "exportProjectModelText")
                ->text()
                .contains(QStringLiteral("unsaved changes are not in it")));
    QVERIFY(child<QLabel>(dialog, "exportProjectHistoryText")
                ->text()
                .startsWith(QStringLiteral("1 scenario, 0 milestones and 3 revisions")));
    newest->click();
    QCOMPARE(int(model.runs()), int(ExportRuns::Newest));
    runs->click();
    QCOMPARE(int(model.runs()), int(ExportRuns::None));
    QVERIFY(!newest->isEnabled());
    runs->click();
    QCOMPARE(int(model.runs()), int(ExportRuns::Newest));
    history->click();
    QVERIFY(!runs->isEnabled() && !model.options().history);
    QVERIFY(child<QLabel>(dialog, "exportProjectSummary")
                ->text()
                .contains(CleanUpModel::sizeText(mReport.modelBytes)));
    history->click();
    QVERIFY(runs->isEnabled());

    child<QPushButton>(dialog, "exportProjectCopyList")->click();
    QCOMPARE(QGuiApplication::clipboard()->text(), model.listText());

    const QString good = path->text();
    path->setText(QDir::toNativeSeparators(mProject));
    QVERIFY(!go->isEnabled());
    QVERIFY(child<QLabel>(dialog, "exportProjectBannerText")
                ->text()
                .contains(QStringLiteral("the project itself")));
    path->setText(good);
    model.setDiskFree(kRoom);
    QVERIFY(go->isEnabled());

    QSignalSpy asked(&dialog, &ExportProjectDialog::exportRequested);
    go->click();
    QCOMPARE(asked.count(), 1);
    dialog.setExporting(true);
    QVERIFY(!go->isEnabled() && !path->isEnabled());
    dialog.reject();
    QVERIFY(dialog.isVisible()); // it cannot be left half way
    dialog.setExporting(false);
    dialog.setFailure(QStringLiteral("the disk is full"));
    QCOMPARE(child<QLabel>(dialog, "exportProjectBannerText")->text(),
             QStringLiteral("the disk is full"));
    dialog.reject();
    QVERIFY(!dialog.isVisible());
}

void TestExportProjectDialog::aProjectWithoutHistoryOrRuns()
{
    ExportProjectModel model;
    ExportReport report;
    report.modelBytes = 1000000;
    model.setSource(mProject, report, {});
    model.setDiskFree(kRoom);
    ExportProjectDialog dialog(&model, false);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QVERIFY(!child<QCheckBox>(dialog, "exportProjectHistory")->isEnabled());
    QVERIFY(!child<QCheckBox>(dialog, "exportProjectRuns")->isEnabled());
    QVERIFY(!child<QTableView>(dialog, "exportProjectFiles")->isVisible());
    QCOMPARE(child<QLabel>(dialog, "exportProjectRunsTotal")->text(), QStringLiteral("none"));
    QVERIFY(child<QPushButton>(dialog, "exportProjectExport")->isEnabled());
    QVERIFY(model.options().history);
}

void TestExportProjectDialog::accessibilityAndCapture()
{
    QVERIFY(QDir().mkpath(kDialogs));
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        ExportProjectModel model;
        ExportReport report = mReport;
        report.files = {{QStringLiteral("rain_2yr.dat"), true, 1000},
                        {QStringLiteral("temps_1998.dat"), true, 1000},
                        {QStringLiteral("start.hsf"), true, 1000}};
        model.setSource(mProject, report, outside());
        model.setPath(QStringLiteral("/tmp/site_drainage_model_export.gpkg"));
        model.setDiskFree(kRoom);
        ExportProjectDialog dialog(&model, false);
        swmmvis_test::assertDialogA11y(&dialog);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        // The design width, unless a wider font (Linux) needs more.
        QCOMPARE(dialog.width(), qMax(720, dialog.minimumSizeHint().width()));
        QVERIFY(dialog.grab().save(kDialogs +
                                   (mode == ThemeManager::Mode::Light
                                        ? QStringLiteral("/export-project-built.png")
                                        : QStringLiteral("/export-project-built-dark.png"))));
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

QTEST_MAIN(TestExportProjectDialog)
#include "test_export_project_dialog.moc"
