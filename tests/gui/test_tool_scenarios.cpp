/**
 * @file      test_tool_scenarios.cpp
 * @brief     A tool's edit in a scenario of its own (HydroCouple/openswmm.gui#20, G12).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * A GeoPackage project with one revision opens in SWMMVis. Through the calls behind the SDK's
 * IScenarioService, a tool starts "Design storm, 100-year, 24 h" where the working copy is,
 * edits the model in the same window (no reload: the session and its generation stay) and
 * commits the edit as one revision on that scenario; Baseline stays where it was. Use in model…
 * does the same with "Apply in a new scenario", and edits the working copy without it. A model
 * with uncommitted changes is refused, and so is a taken name.
 * Work files and the app's settings go to tests/output/tool_scenarios.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/scenariohistory.h"
#include "history/scenarioservice.h"
#include "plugins/extensionmodelaccess.h"
#include "plugins/extensionstateregistry.h"
#include "scenario_fixture.h"
#include "sdk/IEditScope.hpp"
#include "sdk/IScenarioService.hpp"
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "timeseries/timeseriesstore.h"
#include "ui/dialogs/timeseriesassignmentdialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QTimeZone>
#include <QtTest>

using openswmmvis::history::Change;
using openswmmvis::history::ScenarioService;
using openswmmvis::history::State;
using OpenSWMM::Sdk::ScenarioResult;
using OpenSWMM::TimeSeries::TimeSeriesDataset;

namespace
{

const QString kOutput = QStringLiteral(TOOL_SCENARIOS_OUTPUT);
const QString kStorm = QStringLiteral("Design storm, 100-year, 24 h");

/// Two hourly flow observations, imported into a series package in the output folder.
std::shared_ptr<const TimeSeriesDataset> makeDataset()
{
    using OpenSWMM::TimeSeries::TimeSeriesStore;
    const QString root = kOutput + QStringLiteral("/observations");
    QDir(root).removeRecursively();
    QDir().mkpath(root);
    QFile csv(root + QStringLiteral("/samples.csv"));
    if (!csv.open(QIODevice::WriteOnly))
        return {};
    csv.write("time,value,approval,qualifier\n"
              "2024-12-01T00:00:00Z,0,Approved,\n"
              "2024-12-01T01:00:00Z,100,Approved,\n");
    csv.close();
    const QJsonObject defaults{{"provider", "fixture"},  {"collection", "observations"},
                               {"siteId", "00123"},      {"sourceSeriesId", "series-01"},
                               {"parameter", "00060"},   {"statistic", "instantaneous"},
                               {"timeBasis", "instant"}, {"unit", "ft^3/s"}};
    const QJsonObject descriptor{
        {"schema", "openswmm.timeseries-import/1"},
        {"datasetId", "5d1f6c2a-8a43-4c7e-9b1e-2f0c4a7d9e31"},
        {"title", "Tool scenario observations"},
        {"sources", QJsonArray{QJsonObject{{"path", "samples.csv"},
                                           {"defaults", defaults},
                                           {"columns", QJsonObject{{"time", "time"},
                                                                   {"value", "value"},
                                                                   {"approval", "approval"},
                                                                   {"qualifier", "qualifier"}}}}}}};
    QFile json(root + QStringLiteral("/import.json"));
    if (!json.open(QIODevice::WriteOnly))
        return {};
    json.write(QJsonDocument(descriptor).toJson());
    json.close();
    QString error;
    if (!TimeSeriesStore::importDescriptor(root + QStringLiteral("/import.json"),
                                           root + QStringLiteral("/series.gpkg"), &error)) {
        qWarning().noquote() << error;
        return {};
    }
    return TimeSeriesStore::open(root + QStringLiteral("/series.gpkg"), &error);
}

/// Every label's text, for a failure message.
QString statusOf(QWidget *dialog)
{
    QStringList texts;
    for (auto *label : dialog->findChildren<QLabel *>())
        texts << label->text();
    return texts.join(QStringLiteral(" | "));
}

QPushButton *button(QWidget *parent, const QString &text)
{
    for (auto *b : parent->findChildren<QPushButton *>())
        if (b->text() == text)
            return b;
    return nullptr;
}

} // namespace

class TestToolScenarios : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void aProjectWithHistoryOffersScenarios();
    void anEmptyOrTakenNameIsRefused();
    void aToolEditGoesIntoAScenarioOfItsOwn();
    void useInModelAppliesInANewScenario();
    void useInModelCanStillEditTheWorkingCopy();
    void uncommittedChangesAreRefused();
    void cleanupTestCase();

private:
    QUuid session() const;
    quint64 generation() const;
    /// Wait until history has read the file and is idle.
    bool idle() const;
    /// The scenario's head revision, or empty.
    QString head(const QString &scenario) const;
    /// Prepare a Use in model… copy named @p series; the dialog, ready to apply.
    openswmmvis::ui::TimeSeriesAssignmentDialog *prepareCopy(const QString &series);

    SWMMVis *mWin = nullptr;
    QPointer<SWMMVisProjectWindow> mPw;
    QString mProject;
    QString mR1;
    QString mStormRevision;
    std::shared_ptr<const TimeSeriesDataset> mDataset;
};

void TestToolScenarios::initTestCase()
{
    scenario_fixture::Builder b(kOutput + QStringLiteral("/project"),
                                QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(b.ok(), qPrintable(b.error()));
    QVERIFY2(b.save(), qPrintable(b.error()));
    mR1 = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    QVERIFY2(!mR1.isEmpty(), qPrintable(b.error()));
    mProject = QFileInfo(b.project()).absoluteFilePath();
    mDataset = makeDataset();
    QVERIFY(mDataset);

    // The app's settings go to the output folder, not the user's.
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       kOutput + QStringLiteral("/settings"));
    QSettings().clear();

    mWin = new SWMMVis(nullptr);
    mWin->resize(1400, 900);
    mWin->show();
    QVERIFY(QTest::qWaitForWindowExposed(mWin));
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, mProject)));
    const auto ready = [this] {
        mPw = mWin->findChild<SWMMVisProjectWindow *>();
        return mPw && !mPw->isClosing() && mPw->modelLayer() && idle() &&
               mPw->scenarioService()->state().revisions.size() == 1 && !session().isNull();
    };
    QVERIFY(QTest::qWaitFor(ready, 60000));
}

QUuid TestToolScenarios::session() const
{
    auto *registry = openswmmvis::ExtensionStateRegistry::instance();
    return registry && mPw ? registry->sessionForOwner(mPw) : QUuid{};
}

quint64 TestToolScenarios::generation() const
{
    return openswmmvis::ExtensionStateRegistry::instance()->session(session()).loadGeneration;
}

bool TestToolScenarios::idle() const
{
    const ScenarioService *service = mPw ? mPw->scenarioService() : nullptr;
    return service && service->isAvailable() && !service->isBusy();
}

QString TestToolScenarios::head(const QString &scenario) const
{
    for (const auto &ref : mPw->scenarioService()->state().refs)
        if (ref.name == scenario)
            return ref.revisionId;
    return {};
}

void TestToolScenarios::aProjectWithHistoryOffersScenarios()
{
    const OpenSWMM::Sdk::ScenarioState state = mWin->scenarioStateForSession(session());
    QVERIFY2(state.available, qPrintable(state.reason));
    QCOMPARE(state.scenario, QStringLiteral("Baseline"));
    QCOMPARE(state.baseRevision, mR1);
    QCOMPARE(state.scenarios, QStringList{QStringLiteral("Baseline")});

    const OpenSWMM::Sdk::ScenarioState unknown = mWin->scenarioStateForSession(QUuid::createUuid());
    QVERIFY(!unknown.available);
    QVERIFY(!unknown.reason.isEmpty());
}

void TestToolScenarios::anEmptyOrTakenNameIsRefused()
{
    QString error;
    int calls = 0;
    const auto done = [&calls](const ScenarioResult &) { ++calls; };
    QVERIFY(
        !mWin->createScenarioForSession(session(), QStringLiteral("Baseline"), {}, done, &error));
    QVERIFY2(error.contains(QStringLiteral("exists")), qPrintable(error));
    QVERIFY(!mWin->createScenarioForSession(session(), QStringLiteral("  "), {}, done, &error));
    QVERIFY(!error.isEmpty());
    QTest::qWait(100);
    QCOMPARE(calls, 0);
}

void TestToolScenarios::aToolEditGoesIntoAScenarioOfItsOwn()
{
    const QUuid id = session();
    const quint64 loaded = generation();
    const quint64 edits =
        openswmmvis::ExtensionStateRegistry::instance()->session(id).modelRevision;
    bool finished = false;
    ScenarioResult result;
    QString error;
    QVERIFY2(mWin->createScenarioForSession(
                 id, kStorm, QStringLiteral("The 100-year, 24-hour storm from NOAA Atlas 14."),
                 [&](const ScenarioResult &r) {
                     result = r;
                     finished = true;
                 },
                 &error),
             qPrintable(error));
    QVERIFY(QTest::qWaitFor([&] { return finished; }, 30000));
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.scenario, kStorm);
    QCOMPARE(result.revision, mR1);
    QVERIFY(QTest::qWaitFor([this] { return idle(); }, 30000));
    QCOMPARE(mPw->scenarioService()->state().status.scenario, kStorm);
    // The same window, session and generation: nothing was reloaded.
    QCOMPARE(mWin->projectWindowForSession(id), mPw.data());
    QCOMPARE(session(), id);
    QCOMPARE(generation(), loaded);
    // A tool checks the model revision it reviewed before it edits.
    QCOMPARE(openswmmvis::ExtensionStateRegistry::instance()->session(id).modelRevision, edits);

    // The tool's edit, as an extension makes it, then its commit.
    {
        auto scope = openswmmvis::beginTimeSeriesModelEdit(
            mPw, QStringLiteral("Apply design storm DS100"), &error);
        QVERIFY2(scope, qPrintable(error));
        const QDateTime start(QDate(1998, 1, 1), QTime(0, 0), QTimeZone::UTC);
        QVERIFY(scope->addTimeSeries(QStringLiteral("DS100"),
                                     {start, start.addSecs(3600), start.addSecs(7200)},
                                     {0.5, 1.2, 0.0}, false));
        QVERIFY2(scope->commit(&error), qPrintable(error));
    }
    finished = false;
    const QString message = QStringLiteral("Apply design storm DS100\n\nMade with Design storm "
                                           "builder (org.hydrocouple.swmmvis.data.noaa).");
    QVERIFY2(mWin->commitScenarioForSession(
                 id, message,
                 [&](const ScenarioResult &r) {
                     result = r;
                     finished = true;
                 },
                 &error),
             qPrintable(error));
    QVERIFY(QTest::qWaitFor([&] { return finished; }, 30000));
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.scenario, kStorm);
    QVERIFY(!result.revision.isEmpty());
    mStormRevision = result.revision;
    QVERIFY(QTest::qWaitFor([this] { return idle(); }, 30000));

    // One revision on the scenario, after R1; Baseline stays at R1.
    const State &state = mPw->scenarioService()->state();
    QCOMPARE(head(kStorm), mStormRevision);
    QCOMPARE(head(QStringLiteral("Baseline")), mR1);
    const openswmmvis::history::Revision *revision = state.revision(mStormRevision);
    QVERIFY(revision);
    QCOMPARE(revision->parents, QStringList{mR1});
    QCOMPARE(revision->message, message);
    QVERIFY(!state.status.dirty);
    QVector<Change> changes;
    QVERIFY(openswmmvis::history::engine::compare(mProject, mR1, mStormRevision, &changes).ok());
    bool series = false;
    for (const Change &c : changes)
        series = series || c.objectId == QLatin1String("DS100");
    QVERIFY(series);
}

openswmmvis::ui::TimeSeriesAssignmentDialog *TestToolScenarios::prepareCopy(const QString &series)
{
    using openswmmvis::ui::TimeSeriesAssignmentDialog;
    auto *dialog = new TimeSeriesAssignmentDialog(mPw, mDataset, mDataset->series.first().id, mWin);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
    dialog->findChild<QLineEdit *>(QStringLiteral("modelSeriesName"))->setText(series);
    // Choosing the clock clears the units confirmation, so confirm last.
    dialog->findChild<QComboBox *>(QStringLiteral("modelClock"))->setCurrentIndex(1); // UTC
    dialog->findChild<QCheckBox *>(QStringLiteral("confirmUnits"))->setChecked(true);
    button(dialog, QStringLiteral("Prepare preview"))->click();
    QPushButton *apply = button(dialog, QStringLiteral("Create and apply"));
    QTest::qWaitFor([apply] { return apply->isEnabled(); }, 10000);
    return dialog;
}

void TestToolScenarios::useInModelAppliesInANewScenario()
{
    using openswmmvis::ui::TimeSeriesAssignmentDialog;
    const QPointer<TimeSeriesAssignmentDialog> dialog(prepareCopy(QStringLiteral("OBS_FLOW")));
    auto *box = dialog->findChild<QCheckBox *>(QStringLiteral("useNewScenario"));
    QVERIFY(box);
    QVERIFY(box->isChecked());
    auto *name = dialog->findChild<QLineEdit *>(QStringLiteral("newScenarioName"));
    QVERIFY(name);
    QVERIFY2(name->text().startsWith(QStringLiteral("Observed ")), qPrintable(name->text()));
    name->setText(QStringLiteral("Observed inflow"));
    QPushButton *apply = button(dialog, QStringLiteral("Create and apply"));
    QVERIFY2(apply->isEnabled(), qPrintable(statusOf(dialog)));
    apply->click();

    // The dialog closes once the copy is committed on the new scenario.
    QVERIFY(QTest::qWaitFor([&dialog] { return !dialog || !dialog->isVisible(); }, 30000));
    QVERIFY(QTest::qWaitFor([this] { return idle(); }, 30000));
    const State &state = mPw->scenarioService()->state();
    QCOMPARE(state.status.scenario, QStringLiteral("Observed inflow"));
    QVERIFY(!state.status.dirty);
    const openswmmvis::history::Revision *revision =
        state.revision(head(QStringLiteral("Observed inflow")));
    QVERIFY(revision);
    QCOMPARE(revision->parents, QStringList{mStormRevision});
    QVERIFY2(revision->message.startsWith(QStringLiteral("Use OBS_FLOW in the model")),
             qPrintable(revision->message));
    QVERIFY2(revision->message.endsWith(QStringLiteral("Made with Use in model.")),
             qPrintable(revision->message));
    QCOMPARE(head(kStorm), mStormRevision); // the scenario it started from is unchanged
}

void TestToolScenarios::useInModelCanStillEditTheWorkingCopy()
{
    using openswmmvis::ui::TimeSeriesAssignmentDialog;
    const int revisions = mPw->scenarioService()->state().revisions.size();
    const QPointer<TimeSeriesAssignmentDialog> dialog(prepareCopy(QStringLiteral("OBS_FLOW2")));
    dialog->findChild<QCheckBox *>(QStringLiteral("useNewScenario"))->setChecked(false);
    button(dialog, QStringLiteral("Create and apply"))->click();
    QVERIFY(QTest::qWaitFor([&dialog] { return !dialog || !dialog->isVisible(); }, 30000));
    // An edit of the working copy: unsaved, no new scenario or revision.
    QVERIFY(mPw->hasChanges());
    QVERIFY(QTest::qWaitFor([this] { return idle(); }, 30000));
    QCOMPARE(mPw->scenarioService()->state().status.scenario, QStringLiteral("Observed inflow"));
    QCOMPARE(mPw->scenarioService()->state().revisions.size(), revisions);
}

void TestToolScenarios::uncommittedChangesAreRefused()
{
    // The working copy holds OBS_FLOW2 (the case before): saved, then refused.
    bool finished = false;
    ScenarioResult result;
    QString error;
    QVERIFY2(mWin->createScenarioForSession(
                 session(), QStringLiteral("Another storm"), {},
                 [&](const ScenarioResult &r) {
                     result = r;
                     finished = true;
                 },
                 &error),
             qPrintable(error));
    QVERIFY(QTest::qWaitFor([&] { return finished; }, 30000));
    QVERIFY(!result.ok);
    QVERIFY2(result.error.contains(QStringLiteral("uncommitted")), qPrintable(result.error));
    QVERIFY(!mPw->hasChanges()); // saved first
    QVERIFY(QTest::qWaitFor([this] { return idle(); }, 30000));
    QVERIFY(head(QStringLiteral("Another storm")).isEmpty());
    QCOMPARE(mPw->scenarioService()->state().status.scenario, QStringLiteral("Observed inflow"));
}

void TestToolScenarios::cleanupTestCase()
{
    // Deleting SWMMVis directly crashes in a status-bar units slot during teardown (see
    // test_link_click_selection); hide it and let the process reclaim it.
    if (mWin)
        mWin->hide();
}

QTEST_MAIN(TestToolScenarios)
#include "test_tool_scenarios.moc"
