/**
 * @file test_extensionrunparticipants.cpp
 * @brief Native acceptance of run participants (IRunParticipants): forcing, failure, overhead.
 * @details Drives the real main-window run controller on the extension fixture (J1 -> C1 -> O1,
 * one hour, no inflow of its own). Participants are registered through the main window's seam,
 * as GuiExtensionHost does, and runs are started non-interactively (IModelRuns). Each case keeps
 * its inputs, outputs, Qt settings and a summary.json beneath the configured verification
 * directory.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "plugins/extensionstateregistry.h"
#include "sdk/IModelRuns.hpp"
#include "sdk/IRunParticipants.hpp"
#include "map/swmmlayerqsgrenderer.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "map/swmm2dresultsqsgrenderer.h"
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_forcing.h>
#include <openswmm/engine/openswmm_massbalance.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMdiArea>
#include <QQmlEngine>
#include <QSettings>
#include <QStandardPaths>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <stdexcept>

using namespace OpenSWMM::Sdk;
using namespace openswmmvis;

namespace
{
constexpr double kCubicFeetToCubicMeters = 0.028316846592;
constexpr char kPlugin[] = "org.openswmm.run-participants-test";

/** @brief Counts its calls and records when and how it was called. */
class CountingParticipant : public IRunParticipant
{
public:
    std::atomic<int> prepares{0}, befores{0}, afters{0}, finishes{0};
    std::atomic<int> outcome{0};
    QList<double> beforeTimes; ///< Run thread only, read after the run.
    bool prepare(const RunStep &step, QString *) override
    {
        ++prepares;
        return step.engine != nullptr;
    }
    void beforeStep(const RunStep &step) override
    {
        beforeTimes.append(step.simSeconds);
        ++befores;
    }
    void afterStep(const RunStep &) override { ++afters; }
    void finish(const RunStep &, ProcessPhase phase) override
    {
        outcome = int(phase);
        ++finishes;
    }
};

/** @brief Adds a lateral inflow at J1 before every step and reads the ledger at the end. */
class ForcingParticipant final : public CountingParticipant
{
public:
    double flowM3s = 0.1;
    int junction = -1, outfall = -1;
    double forcedFt3 = 0., exportedM3 = 0., seconds = 0.;
    bool prepare(const RunStep &step, QString *error) override
    {
        CountingParticipant::prepare(step, error);
        junction = swmm_node_index(step.engine, "J1");
        outfall = swmm_node_index(step.engine, "O1");
        if (junction < 0 || outfall < 0)
            *error = QStringLiteral("J1 or O1 is missing");
        return junction >= 0 && outfall >= 0;
    }
    void beforeStep(const RunStep &step) override
    {
        CountingParticipant::beforeStep(step);
        if (flowM3s > 0.)
            swmm_forcing_node_lat_inflow(step.engine, junction, flowM3s / kCubicFeetToCubicMeters,
                                         2 /* ADD */, 0 /* RESET: this step only */);
    }
    void finish(const RunStep &step, ProcessPhase phase) override
    {
        CountingParticipant::finish(step, phase);
        swmm_get_routing_total(step.engine, SWMM_ROUTING_FORCING_INFLOW, &forcedFt3);
        SWMM_OutfallExportReceipt receipt{};
        if (swmm_node_get_export_receipt(step.engine, outfall, &receipt, nullptr, 0) == SWMM_OK)
            exportedM3 = receipt.exported_m3 - receipt.reversed_m3;
        seconds = step.simSeconds;
    }
};

/** @brief Throws from afterStep on its third call. */
class ThrowingParticipant final : public CountingParticipant
{
public:
    void afterStep(const RunStep &step) override
    {
        CountingParticipant::afterStep(step);
        if (afters == 3)
            throw std::runtime_error("participant failed on purpose");
    }
};

/** @brief Slows each step slightly so the run lasts long enough to unregister mid-run. */
class SlowParticipant final : public CountingParticipant
{
public:
    void beforeStep(const RunStep &step) override
    {
        CountingParticipant::beforeStep(step);
        QThread::usleep(500);
    }
};
}

/** @brief Exercise IRunParticipants through the native controller's private seam. */
class TestExtensionRunParticipants final : public QObject
{
    Q_OBJECT
    std::unique_ptr<SWMMVis> mApp;
    QPointer<SWMMVisProjectWindow> mProject;
    ExtensionStateRegistry *mRegistry = nullptr;
    QString mDirectory;

    QString path(const QString &name) const
    {
        const auto result = QDir(mDirectory).filePath(name);
        if (!QDir().mkpath(QFileInfo(result).absolutePath()))
            qFatal("Cannot create run-participants evidence directory");
        return result;
    }
    bool openModel()
    {
        QFile fixture(QStringLiteral(SDK_RUN_PARTICIPANTS_FIXTURE_PATH));
        const auto input = path("model.inp");
        QFile out(input);
        if (!fixture.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly))
            return false;
        auto text = fixture.readAll();
        // The overhead case needs enough steps (21600) for the step loop to be measurable.
        if (qstrcmp(QTest::currentTestFunction(), "idleOverheadIsRecorded") == 0)
            text.replace("END_TIME 01:00:00", "END_TIME 06:00:00\nROUTING_STEP 0:00:01");
        if (out.write(text) < 0)
            return false;
        out.close();
        mApp = std::make_unique<SWMMVis>();
        mProject = mApp->createProjectWindow(input);
        QList<QString> warnings, errors;
        if (!mProject || !mProject->loadModel(warnings, errors))
            return false;
        mProject->setHasChanges(false);
        auto *mdi = mApp->findChild<QMdiArea *>("mdiAreaCentral");
        if (!mdi)
            return false;
        mProject->show();
        mdi->setActiveSubWindow(mProject);
        QCoreApplication::processEvents();
        return mRegistry->session(session()).status == SessionStatus::Ready;
    }
    QUuid session() const { return mProject->extensionSessionId(); }
    /** @brief Run the model non-interactively and wait for it to settle. */
    ProcessState run(const QString &label)
    {
        RunRequest request;
        request.sessionId = session();
        request.loadGeneration = mRegistry->session(request.sessionId).loadGeneration;
        request.outputDirectory = path("out/" + label);
        request.label = label;
        request.overwriteOutputs = true;
        QString error;
        const auto id = mApp->startModelRun(request, &error);
        if (id.isNull()) {
            qWarning().noquote() << "Run refused:" << error;
            return {};
        }
        if (!QTest::qWaitFor([&] { return mRegistry->operation(id).isTerminal(); }, 120000))
            return {};
        const auto state = mRegistry->operation(id);
        if (!QTest::qWaitFor([&] { return mApp->mActiveRunners.isEmpty(); }, 20000))
            return {};
        return state;
    }
    bool join(IRunParticipant *participant, QObject *context, double interval,
              QString *error = nullptr)
    {
        QString why;
        const bool ok = mApp->registerRunParticipant(QString::fromLatin1(kPlugin), session(),
                                                     participant, context, interval, &why);
        if (error)
            *error = why;
        return ok;
    }
    void writeSummary(const QJsonObject &summary) const
    {
        QFile file(path("summary.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(summary).toJson());
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        qputenv("QT_QUICK_BACKEND", "software");
        qunsetenv("SWMMVIS_OPEN_ON_STARTUP");
        qunsetenv("SWMMVIS_GUI_EXTENSION_PATH");
        QCoreApplication::setOrganizationName("OpenSWMMRunParticipantsTest");
        QCoreApplication::setApplicationName("RunParticipants");
        const QString directory = QStringLiteral(SDK_RUN_PARTICIPANTS_VERIFICATION_DIRECTORY);
        QVERIFY(QDir().mkpath(directory));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory + "/qt-settings");
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope,
                           directory + "/qt-settings");
        qmlRegisterType<SWMMLayerQSGRenderer>("OpenSWMM", 1, 0, "SWMMLayerQSGRenderer");
        qmlRegisterType<SWMM2DMeshQSGRenderer>("OpenSWMM", 1, 0, "SWMM2DMeshQSGRenderer");
        qmlRegisterType<SWMM2DResultsQSGRenderer>("OpenSWMM", 1, 0, "SWMM2DResultsQSGRenderer");
        mRegistry = ExtensionStateRegistry::instance();
        QVERIFY(mRegistry);
    }
    void init()
    {
        mDirectory = QDir(QStringLiteral(SDK_RUN_PARTICIPANTS_VERIFICATION_DIRECTORY))
                         .filePath(QString::fromLatin1(QTest::currentTestFunction()) + '/' +
                                   QUuid::createUuid().toString(QUuid::WithoutBraces));
        QVERIFY(QDir().mkpath(mDirectory));
        QVERIFY(openModel());
    }
    void cleanup()
    {
        if (mProject)
            mProject->setHasChanges(false);
        mApp.reset();
    }

    /** @brief Gate: one inflow set through the forcing API each step changes the result as
     * predicted. Prediction: the routing ledger's forced inflow is Q x duration (1e-6 relative),
     * and the outfall exports that much more than the baseline run, less what the pipe and
     * junction still hold at the end (at most 2 % of it here). The baseline's participant only
     * reads (no inflow). */
    void forcingChangesTheResultAsPredicted()
    {
        QObject context;
        ForcingParticipant reader;
        reader.flowM3s = 0.;
        QString error;
        QVERIFY2(join(&reader, &context, 0., &error), qPrintable(error));
        const auto baseline = run("baseline");
        QCOMPARE(baseline.phase, ProcessPhase::Succeeded);
        mApp->unregisterRunParticipant(session(), &reader);
        ForcingParticipant forcing;
        QVERIFY2(join(&forcing, &context, 0., &error), qPrintable(error));
        const auto forced = run("forced");
        QCOMPARE(forced.phase, ProcessPhase::Succeeded);
        QCOMPARE(forcing.prepares.load(), 1);
        QCOMPARE(forcing.finishes.load(), 1);
        QCOMPARE(forcing.outcome.load(), int(ProcessPhase::Succeeded));
        QVERIFY(forcing.befores.load() > 10);
        QCOMPARE(forcing.befores.load(), forcing.afters.load());
        const double predicted = forcing.flowM3s * forcing.seconds;
        const double forcedM3 = forcing.forcedFt3 * kCubicFeetToCubicMeters;
        const double ledgerError = std::abs(forcedM3 - predicted) / predicted;
        const double exportShortfall =
            (predicted - (forcing.exportedM3 - reader.exportedM3)) / predicted;
        writeSummary({{"flowM3s", forcing.flowM3s},
                      {"simulatedSeconds", forcing.seconds},
                      {"steps", forcing.befores.load()},
                      {"predictedM3", predicted},
                      {"ledgerForcedM3", forcedM3},
                      {"ledgerRelativeError", ledgerError},
                      {"outfallExportedM3", forcing.exportedM3},
                      {"baselineExportedM3", reader.exportedM3},
                      {"baselineForcedFt3", reader.forcedFt3},
                      {"exportShortfallFraction", exportShortfall},
                      {"baselinePhase", int(baseline.phase)},
                      {"forcedPhase", int(forced.phase)}});
        QVERIFY2(ledgerError <= 1e-6, qPrintable(QString::number(ledgerError)));
        QVERIFY2(exportShortfall >= 0. && exportShortfall <= 0.02,
                 qPrintable(QString::number(exportShortfall)));
    }

    /** @brief Gate: a throwing participant fails the run with its text. */
    void throwingParticipantFailsTheRun()
    {
        QObject context;
        ThrowingParticipant thrower;
        QString error;
        QVERIFY2(join(&thrower, &context, 0., &error), qPrintable(error));
        const auto state = run("throwing");
        writeSummary({{"phase", int(state.phase)},
                      {"error", state.error},
                      {"errorCode", state.errorCode},
                      {"afters", thrower.afters.load()},
                      {"finishOutcome", thrower.outcome.load()}});
        QCOMPARE(state.phase, ProcessPhase::Failed);
        QVERIFY2(state.error.contains("participant failed on purpose"), qPrintable(state.error));
        QVERIFY2(state.error.contains(QString::fromLatin1(kPlugin)), qPrintable(state.error));
        QCOMPARE(thrower.afters.load(), 3);
        QCOMPARE(thrower.finishes.load(), 1);
        QCOMPARE(thrower.outcome.load(), int(ProcessPhase::Failed));
    }

    /** @brief A refused prepare fails the run before it starts, with the participant's text. */
    void refusedPrepareFailsTheRun()
    {
        class Refusing final : public CountingParticipant
        {
        public:
            bool prepare(const RunStep &, QString *error) override
            {
                *error = QStringLiteral("not ready on purpose");
                return false;
            }
        } refusing;
        QObject context;
        QVERIFY(join(&refusing, &context, 0.));
        const auto state = run("refusing");
        writeSummary({{"phase", int(state.phase)},
                      {"error", state.error},
                      {"errorCode", state.errorCode},
                      {"befores", refusing.befores.load()}});
        QCOMPARE(state.phase, ProcessPhase::Failed);
        QVERIFY2(state.error.contains("not ready on purpose"), qPrintable(state.error));
        QCOMPARE(refusing.befores.load(), 0);
    }

    /** @brief Milliseconds between the run log's "step loop" and "end" lines; -1 if absent. */
    double stepLoopMs(const QString &label) const
    {
        QFile log(QDir(mDirectory).filePath("out/" + label + "/model.runlog.txt"));
        if (!log.open(QIODevice::ReadOnly | QIODevice::Text))
            return -1.;
        QDateTime begin, end;
        for (const auto &line : QString::fromUtf8(log.readAll()).split('\n')) {
            const auto when = QDateTime::fromString(line.left(23), Qt::ISODateWithMs);
            if (line.endsWith(QLatin1String(" step loop")))
                begin = when;
            else if (line.endsWith(QLatin1String(" end")))
                end = when;
        }
        return begin.isValid() && end.isValid() ? double(begin.msecsTo(end)) : -1.;
    }

    /** @brief Gate: overhead with one idle participant (interval 0), measured and recorded.
     * Runs alternate without and with it (5 each), so drift in the GUI's post-run work between
     * runs falls on both; the step loop's own time comes from each run's log. */
    void idleOverheadIsRecorded()
    {
        constexpr int kRuns = 5;
        QObject context;
        CountingParticipant idle;
        QList<double> wallWithout, wallWith, loopWithout, loopWith;
        for (int i = 0; i < kRuns; ++i) {
            for (const bool with : {false, true}) {
                const auto label = QStringLiteral("%1%2").arg(with ? "with" : "without").arg(i);
                if (with)
                    QVERIFY(join(&idle, &context, 0.));
                QElapsedTimer timer;
                timer.start();
                const auto state = run(label);
                const double wall = double(timer.nsecsElapsed()) / 1e6;
                if (with)
                    mApp->unregisterRunParticipant(session(), &idle);
                QCOMPARE(state.phase, ProcessPhase::Succeeded);
                (with ? wallWith : wallWithout).append(wall);
                (with ? loopWith : loopWithout).append(stepLoopMs(label));
            }
        }
        const auto median = [](QList<double> values) {
            std::sort(values.begin(), values.end());
            return values[values.size() / 2];
        };
        const auto array = [](const QList<double> &values) {
            QJsonArray result;
            for (const double value : values)
                result.append(value);
            return result;
        };
        const int steps = idle.befores.load() / kRuns;
        const double loopDifference = median(loopWith) - median(loopWithout);
        writeSummary({{"runsEach", kRuns},
                      {"stepsPerRun", steps},
                      {"wallWithoutMs", array(wallWithout)},
                      {"wallWithMs", array(wallWith)},
                      {"stepLoopWithoutMs", array(loopWithout)},
                      {"stepLoopWithMs", array(loopWith)},
                      {"medianWallWithoutMs", median(wallWithout)},
                      {"medianWallWithMs", median(wallWith)},
                      {"medianStepLoopWithoutMs", median(loopWithout)},
                      {"medianStepLoopWithMs", median(loopWith)},
                      {"stepLoopDifferenceMs", loopDifference},
                      {"stepLoopDifferencePerStepMicroseconds",
                       steps > 0 ? loopDifference * 1e3 / steps : 0.}});
        QVERIFY(steps >= 21600);
        QVERIFY(*std::min_element(loopWithout.begin(), loopWithout.end()) >= 0.);
        QVERIFY(*std::min_element(loopWith.begin(), loopWith.end()) >= 0.);
        QCOMPARE(idle.befores.load(), idle.afters.load());
    }

    /** @brief Registration refusals, each with a reason. */
    void registrationRefusals()
    {
        QObject context;
        CountingParticipant participant;
        QString error;
        QVERIFY(!mApp->registerRunParticipant(QString::fromLatin1(kPlugin), QUuid::createUuid(),
                                              &participant, &context, 0., &error));
        const auto unknown = error;
        QVERIFY(!join(nullptr, &context, 0., &error));
        const auto nullParticipant = error;
        QVERIFY(!join(&participant, nullptr, 0., &error));
        const auto nullContext = error;
        QVERIFY(!join(&participant, &context, -1., &error));
        const auto negative = error;
        QVERIFY(join(&participant, &context, 0., &error));
        QVERIFY(!join(&participant, &context, 0., &error));
        const auto duplicate = error;
        mApp->unregisterRunParticipant(session(), &participant);
        mProject->setEngineVersion(QStringLiteral("5.2.4"), false);
        QVERIFY(!join(&participant, &context, 0., &error));
        const auto legacy = error;
        writeSummary({{"unknownSession", unknown},
                      {"nullParticipant", nullParticipant},
                      {"nullContext", nullContext},
                      {"negativeInterval", negative},
                      {"duplicate", duplicate},
                      {"legacyEngine", legacy}});
        for (const auto &reason :
             {unknown, nullParticipant, nullContext, negative, duplicate, legacy})
            QVERIFY(!reason.isEmpty());
        QVERIFY2(legacy.contains("process"), qPrintable(legacy));
    }

    /** @brief A context destroyed mid-run ends the registration: no call follows, the run
     * completes. */
    void destroyedContextStopsCalls()
    {
        auto *context = new QObject;
        SlowParticipant slow;
        QVERIFY(join(&slow, context, 0.));
        std::atomic<int> callsAtDestruction{-1};
        QTimer::singleShot(100, [&] {
            delete context; // GUI thread; returns after any call in progress
            callsAtDestruction = slow.befores.load() + slow.afters.load();
        });
        const auto state = run("destroyed");
        writeSummary({{"phase", int(state.phase)},
                      {"callsAtDestruction", callsAtDestruction.load()},
                      {"callsAtEnd", slow.befores.load() + slow.afters.load()},
                      {"finishes", slow.finishes.load()}});
        QCOMPARE(state.phase, ProcessPhase::Succeeded);
        QVERIFY2(callsAtDestruction.load() > 0, "the run ended before the context was destroyed");
        QCOMPARE(slow.befores.load() + slow.afters.load(), callsAtDestruction.load());
        QCOMPARE(slow.finishes.load(), 0);
    }

    /** @brief minSimInterval: before the first step, then no sooner than the interval. */
    void intervalLimitsCalls()
    {
        QObject context;
        CountingParticipant every, sparse;
        QVERIFY(join(&every, &context, 0.));
        QVERIFY(join(&sparse, &context, 600.));
        const auto state = run("interval");
        QJsonArray times;
        for (const double t : std::as_const(sparse.beforeTimes))
            times.append(t);
        writeSummary({{"phase", int(state.phase)},
                      {"everyCalls", every.befores.load()},
                      {"sparseCalls", sparse.befores.load()},
                      {"sparseTimes", times}});
        QCOMPARE(state.phase, ProcessPhase::Succeeded);
        QVERIFY(sparse.befores.load() >= 6 && sparse.befores.load() <= 7);
        QVERIFY(every.befores.load() > sparse.befores.load());
        for (int i = 1; i < sparse.beforeTimes.size(); ++i)
            QVERIFY(sparse.beforeTimes[i] - sparse.beforeTimes[i - 1] >= 600. - 1e-6);
        QCOMPARE(sparse.befores.load(), sparse.afters.load());
    }
};

QTEST_MAIN(TestExtensionRunParticipants)
#include "test_extensionrunparticipants.moc"
