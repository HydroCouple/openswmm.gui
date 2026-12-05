/**
 * @file test_extensionmodelruns.cpp
 * @brief Native acceptance of runs with options (IModelRuns): inputs, outputs, refusals, files.
 * @details Drives the real main-window run controller. Non-interactive requests must refuse every
 * preflight prompt with its text and show no dialog; accepted runs report the files they write.
 * All inputs, outputs and Qt settings are kept beneath the configured verification directory.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "plugins/extensionstateregistry.h"
#include "sdk/IModelRuns.hpp"
#include "simulation/simulationrunner.h"
#include "simulation/simulationstatusmodel.h"
#include "layers/swmmresultslayer.h"
#include "map/mapcanvas.h"
#include "map/swmmlayerqsgrenderer.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "map/swmm2dresultsqsgrenderer.h"
#include <openswmm/engine/openswmm_nodes.h>
#include <QApplication>
#include <QDebug>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMdiArea>
#include <QMessageBox>
#include <QQmlEngine>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QTest>
#include <QTimer>
#include <memory>

using namespace OpenSWMM::Sdk;
using namespace openswmmvis;

/** @brief Exercise IModelRuns options through the native controller's private seam. */
class TestExtensionModelRuns final : public QObject
{
    Q_OBJECT
    std::unique_ptr<SWMMVis> mApp;               ///< Real native controller.
    QPointer<SWMMVisProjectWindow> mProject;     ///< Native model lifetime of the current case.
    ExtensionStateRegistry *mRegistry = nullptr; ///< Shared application-owned process metadata.
    QString mDirectory;                          ///< Retained current-case artifact directory.
    QStringList mDialogs; ///< Every dialog seen while a request was being prepared.

    /** @brief Resolve a case-relative retained path and create its parent directory.
     * @param[in] name Relative fixture/output filename.
     * @return Absolute reviewable path. */
    QString path(const QString &name) const
    {
        const auto result = QDir(mDirectory).filePath(name);
        if (!QDir().mkpath(QFileInfo(result).absolutePath()))
            qFatal("Cannot create model-runs evidence directory");
        return result;
    }
    /** @brief Write a copy of the fixture, optionally with one text replacement.
     * @param[in] name Case-relative destination.
     * @param[in] from Fixture text to replace; empty copies unchanged.
     * @param[in] to Replacement text.
     * @param[in] source Fixture input; the 1D fixture by default.
     * @return Absolute path, or empty when the fixture could not be copied. */
    QString fixtureCopy(const QString &name, const QString &from = {}, const QString &to = {},
                        const QString &source = QStringLiteral(SDK_MODEL_RUNS_FIXTURE_PATH)) const
    {
        QFile fixture(source);
        if (!fixture.open(QIODevice::ReadOnly))
            return {};
        QString text = QString::fromUtf8(fixture.readAll());
        if (!from.isEmpty()) {
            if (!text.contains(from))
                return {};
            text.replace(from, to);
        }
        const auto destination = path(name);
        QFile out(destination);
        if (!out.open(QIODevice::WriteOnly) || out.write(text.toUtf8()) < 0)
            return {};
        return destination;
    }
    /** @brief Open the copied fixture through initialized native project/window wiring.
     * @param[in] source Fixture input; the 1D fixture by default.
     * @return True when the model is Ready and its window is active. */
    bool openModel(const QString &source = QStringLiteral(SDK_MODEL_RUNS_FIXTURE_PATH))
    {
        const auto input = fixtureCopy("model.inp", {}, {}, source);
        if (input.isEmpty())
            return false;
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
        return mApp->activeProjectWindow() == mProject &&
               mRegistry->session(mProject->extensionSessionId()).status == SessionStatus::Ready;
    }
    /** @brief Build a request for the current exact generation.
     * @return Non-interactive request with default options. */
    RunRequest request() const
    {
        RunRequest result;
        result.sessionId = mProject->extensionSessionId();
        result.loadGeneration = mRegistry->session(result.sessionId).loadGeneration;
        return result;
    }
    /** @brief Start a run while recording and dismissing any dialog the controller shows.
     * @param[in] options Run request.
     * @param[out] error Refusal text.
     * @return Accepted attempt UUID or null. */
    QUuid start(const RunRequest &options, QString *error)
    {
        QTimer watch;
        watch.setInterval(1);
        connect(&watch, &QTimer::timeout, &watch, [this] {
            for (auto *widget : QApplication::topLevelWidgets()) {
                auto *dialog = qobject_cast<QDialog *>(widget);
                if (!dialog || !dialog->isVisible())
                    continue;
                auto *box = qobject_cast<QMessageBox *>(dialog);
                mDialogs.append(dialog->windowTitle() + ": " + (box ? box->text() : QString()));
                dialog->reject();
            }
        });
        watch.start();
        const auto id = mApp->startModelRun(options, error);
        watch.stop();
        if (id.isNull() && error)
            qInfo().noquote() << "Refused:" << *error;
        return id;
    }
    /** @brief Wait until one accepted attempt settles.
     * @param[in] id Attempt UUID.
     * @return Terminal process copy, or an empty state when it or its runner does not finish. */
    ProcessState settle(const QUuid &id)
    {
        if (!QTest::qWaitFor([&] { return mRegistry->operation(id).isTerminal(); }, 60000))
            return {};
        const auto state = mRegistry->operation(id);
        if (!QTest::qWaitFor([&] { return mApp->mActiveRunners.isEmpty(); }, 20000))
            return {};
        return state;
    }
    /** @brief Count 1D results layers on the model's map that read one file.
     * @param[in] file Binary output path.
     * @return Matching layer count. */
    int resultLayers(const QString &file) const
    {
        int count = 0;
        for (auto *layer : mProject->canvas()->layers())
            if (auto *results = qobject_cast<SWMMResultsLayer *>(layer))
                count += SimulationRunner::sameFilePath(results->resultsFilePath(), file);
        return count;
    }
    /** @brief Check that a file exists and is not empty. @param[in] file Path. */
    static bool written(const QString &file)
    {
        return !file.isEmpty() && QFileInfo(file).isFile() && QFileInfo(file).size() > 0;
    }

private slots:
    /** @brief Isolate settings and register production canvas types before constructing windows. */
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        qputenv("QT_QUICK_BACKEND", "software");
        qunsetenv("SWMMVIS_OPEN_ON_STARTUP");
        qunsetenv("SWMMVIS_GUI_EXTENSION_PATH");
        QCoreApplication::setOrganizationName("OpenSWMMModelRunsTest");
        QCoreApplication::setApplicationName("ModelRuns");
        const QString directory = QStringLiteral(SDK_MODEL_RUNS_VERIFICATION_DIRECTORY);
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
    /** @brief Give each case its own retained folder. */
    void init()
    {
        mDirectory = QDir(QStringLiteral(SDK_MODEL_RUNS_VERIFICATION_DIRECTORY))
                         .filePath(QString::fromLatin1(QTest::currentTestFunction()) + '/' +
                                   QUuid::createUuid().toString(QUuid::WithoutBraces));
        QVERIFY(QDir().mkpath(mDirectory));
        mDialogs.clear();
    }
    /** @brief Drain accepted workers before destroying native controllers. */
    void cleanup()
    {
        if (mApp) {
            const auto runners = mApp->mActiveRunners;
            for (auto *runner : runners)
                mApp->requestRunCancellation(runner->property("extensionRunAttemptId").toUuid());
            QTRY_VERIFY_WITH_TIMEOUT(mApp->mActiveRunners.isEmpty(), 20000);
            if (mProject) {
                mProject->setHasChanges(false);
                delete mProject.data();
            }
            mApp.reset();
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();
    }
    /** @brief A non-interactive live run writes to the chosen folder and reports its files. */
    void liveRunWritesToOutputDirectory()
    {
        QVERIFY(openModel());
        auto options = request();
        options.outputDirectory = path("live-out");
        options.label = "Scripted live run";
        options.attachResults = false;
        QString error;
        const auto id = start(options, &error);
        QVERIFY2(!id.isNull(), qPrintable(error));
        QVERIFY2(mDialogs.isEmpty(), qPrintable(mDialogs.join('\n')));
        const auto accepted = mApp->runArtifacts(id);
        QVERIFY(!accepted.complete);
        QVERIFY(SimulationRunner::sameFilePath(accepted.inputPath, path("model.inp")));
        QCOMPARE(QFileInfo(accepted.reportPath).absoluteFilePath(),
                 QFileInfo(path("live-out/model.rpt")).absoluteFilePath());
        QCOMPARE(QFileInfo(accepted.outputPath).absoluteFilePath(),
                 QFileInfo(path("live-out/model.out")).absoluteFilePath());
        QVERIFY(accepted.surfaceOutputPath.isEmpty());
        QCOMPARE(mRegistry->operation(id).title, options.label);
        const auto final = settle(id);
        QCOMPARE(final.phase, ProcessPhase::Succeeded);
        const auto artifacts = mApp->runArtifacts(id);
        QVERIFY(artifacts.complete);
        QVERIFY(written(artifacts.reportPath));
        QVERIFY(written(artifacts.outputPath));
        QVERIFY(!QFileInfo::exists(path("model.out")));
        QCOMPARE(resultLayers(artifacts.outputPath), 0);
        const auto *row = mApp->mSimStatusModel->jobRecord(final.rowId);
        QVERIFY(row);
        QCOMPARE(row->instanceName, options.label);
    }
    /** @brief A snapshot runs from its own file, writes beside it and attaches its results. */
    void snapshotRunUsesItsOwnInput()
    {
        QVERIFY(openModel());
        const auto snapshot = fixtureCopy("snapshot/model-snapshot.inp");
        QVERIFY(!snapshot.isEmpty());
        const auto liveBefore = QFileInfo(path("model.inp")).lastModified();
        auto options = request();
        options.inputPath = snapshot;
        QString error;
        const auto id = start(options, &error);
        QVERIFY2(!id.isNull(), qPrintable(error));
        QVERIFY2(mDialogs.isEmpty(), qPrintable(mDialogs.join('\n')));
        QVERIFY(SimulationRunner::sameFilePath(mRegistry->operation(id).inputPath, snapshot));
        const auto final = settle(id);
        QCOMPARE(final.phase, ProcessPhase::Succeeded);
        const auto artifacts = mApp->runArtifacts(id);
        QVERIFY(artifacts.complete);
        QVERIFY(SimulationRunner::sameFilePath(artifacts.inputPath, snapshot));
        QVERIFY(SimulationRunner::sameFilePath(artifacts.outputPath,
                                               path("snapshot/model-snapshot.out")));
        QVERIFY(written(artifacts.reportPath));
        QVERIFY(written(artifacts.outputPath));
        QVERIFY(!QFileInfo::exists(path("model.out")));
        QCOMPARE(QFileInfo(path("model.inp")).lastModified(), liveBefore);
        QTRY_COMPARE(resultLayers(artifacts.outputPath), 1);
        const auto *row = mApp->mSimStatusModel->jobRecord(final.rowId);
        QVERIFY(row);
        QVERIFY(SimulationRunner::sameFilePath(row->inpPath, snapshot));
        QCOMPARE(row->instanceName, QFileInfo(snapshot).fileName());
    }
    /** @brief Existing results refuse a non-interactive run with text instead of asking. */
    void existingOutputRefusesWithoutDialog()
    {
        QVERIFY(openModel());
        QString error;
        const auto first = start(request(), &error);
        QVERIFY2(!first.isNull(), qPrintable(error));
        QCOMPARE(settle(first).phase, ProcessPhase::Succeeded);
        QVERIFY(written(path("model.out")));
        const auto second = start(request(), &error);
        QVERIFY(second.isNull());
        QVERIFY2(mDialogs.isEmpty(), qPrintable(mDialogs.join('\n')));
        QVERIFY2(error.contains(QFileInfo(path("model.out")).fileName()), qPrintable(error));
        QVERIFY(mApp->mActiveRunners.isEmpty());
        QCOMPARE(mProject->property("extensionRunCount").toInt(), 0);
    }
    /** @brief overwriteOutputs is the user's yes: a repeated run replaces its own 1D results,
     * reloading the layer that shows them, and asks nothing even when interactive. */
    void existingOutputOverwrittenWithConsent()
    {
        QVERIFY(openModel());
        QString error;
        const auto first = start(request(), &error);
        QVERIFY2(!first.isNull(), qPrintable(error));
        QCOMPARE(settle(first).phase, ProcessPhase::Succeeded);
        const auto out = path("model.out");
        QTRY_COMPARE(resultLayers(out), 1);
        QVERIFY(start(request(), &error).isNull());
        const auto before = QFileInfo(out).lastModified();
        auto options = request();
        options.overwriteOutputs = true;
        const auto second = start(options, &error);
        QVERIFY2(!second.isNull(), qPrintable(error));
        QVERIFY2(mDialogs.isEmpty(), qPrintable(mDialogs.join('\n')));
        QVERIFY(SimulationRunner::sameFilePath(mApp->runArtifacts(second).outputPath, out));
        QCOMPARE(settle(second).phase, ProcessPhase::Succeeded);
        QVERIFY(written(out));
        QVERIFY(QFileInfo(out).lastModified() > before);
        QTRY_COMPARE(resultLayers(out), 1);
        options = request();
        options.overwriteOutputs = true;
        options.interactive = true;
        const auto third = start(options, &error);
        QVERIFY2(!third.isNull(), qPrintable(error));
        QVERIFY2(mDialogs.isEmpty(), qPrintable(mDialogs.join('\n')));
        QCOMPARE(settle(third).phase, ProcessPhase::Succeeded);
    }
    /** @brief A 2D results file, which outputDirectory cannot move, refuses a repeated run
     * without consent and is replaced with it. */
    void existing2DOutputOverwrittenWithConsent()
    {
        QVERIFY(openModel(QStringLiteral(SDK_MODEL_RUNS_2D_FIXTURE_PATH)));
        auto options = request();
        options.attachResults = false;
        QString error;
        const auto first = start(options, &error);
        QVERIFY2(!first.isNull(), qPrintable(error));
        QCOMPARE(settle(first).phase, ProcessPhase::Succeeded);
        const auto h5 = mApp->runArtifacts(first).surfaceOutputPath;
        QVERIFY(SimulationRunner::sameFilePath(h5, path("surface.h5")));
        QVERIFY(written(h5));
        options = request();
        options.attachResults = false;
        options.outputDirectory = path("second-out");
        QVERIFY(start(options, &error).isNull());
        QVERIFY2(error.contains("surface.h5"), qPrintable(error));
        const auto before = QFileInfo(h5).lastModified();
        options.overwriteOutputs = true;
        const auto second = start(options, &error);
        QVERIFY2(!second.isNull(), qPrintable(error));
        QVERIFY2(mDialogs.isEmpty(), qPrintable(mDialogs.join('\n')));
        QCOMPARE(settle(second).phase, ProcessPhase::Succeeded);
        const auto artifacts = mApp->runArtifacts(second);
        QVERIFY(SimulationRunner::sameFilePath(artifacts.surfaceOutputPath, h5));
        QVERIFY(written(artifacts.outputPath));
        QVERIFY(written(h5));
        QVERIFY(QFileInfo(h5).lastModified() > before);
    }
    /** @brief An output that would replace the run's own input is refused with text. */
    void pathConflictRefusesWithoutDialog()
    {
        QVERIFY(openModel());
        const auto input = fixtureCopy("conflict/case.rpt");
        QVERIFY(!input.isEmpty());
        auto options = request();
        options.inputPath = input;
        QString error;
        QVERIFY(start(options, &error).isNull());
        QVERIFY2(mDialogs.isEmpty(), qPrintable(mDialogs.join('\n')));
        QVERIFY(!error.isEmpty());
        QFile kept(input);
        QVERIFY(kept.open(QIODevice::ReadOnly));
        QVERIFY(kept.readAll().startsWith("[TITLE]"));
    }
    /** @brief 2D enabled without a mesh refuses instead of asking to continue 1D-only. */
    void missingMeshRefusesWithoutDialog()
    {
        QVERIFY(openModel());
        QSettings().setValue(
            QStringLiteral("SWMMVis/Project/%1/Module2DEnabled").arg(path("model.inp")), true);
        const auto reset = qScopeGuard([this] {
            QSettings().remove(
                QStringLiteral("SWMMVis/Project/%1/Module2DEnabled").arg(path("model.inp")));
        });
        QString error;
        QVERIFY(start(request(), &error).isNull());
        QVERIFY2(mDialogs.isEmpty(), qPrintable(mDialogs.join('\n')));
        QVERIFY2(error.contains("mesh"), qPrintable(error));
        QVERIFY(!QFileInfo::exists(path("model.out")));
    }
    /** @brief A failed auto-save refuses with the save error instead of a critical message box. */
    void failedAutoSaveRefusesWithoutDialog()
    {
        QVERIFY(openModel());
        const int node = swmm_node_index(mProject->modelLayer()->engine(), "J1");
        QVERIFY(node >= 0);
        QVERIFY(mProject->modelLayer()->applyNodeMove(node, -75.99, 40.02));
        mProject->setHasChanges(true);
        const auto folder = QFileInfo(path("model.inp")).absolutePath();
        const auto folderPermissions = QFile::permissions(folder);
        const auto filePermissions = QFile::permissions(path("model.inp"));
        const auto restore = qScopeGuard([&] {
            QFile::setPermissions(folder, folderPermissions);
            QFile::setPermissions(path("model.inp"), filePermissions);
        });
        QVERIFY(QFile::setPermissions(path("model.inp"), QFile::ReadOwner | QFile::ReadUser));
        QVERIFY(QFile::setPermissions(folder, QFile::ReadOwner | QFile::ExeOwner | QFile::ReadUser |
                                                  QFile::ExeUser));
        QString error;
        QVERIFY(start(request(), &error).isNull());
        QVERIFY2(mDialogs.isEmpty(), qPrintable(mDialogs.join('\n')));
        QVERIFY2(error.contains("save", Qt::CaseInsensitive), qPrintable(error));
        QVERIFY(mProject->hasChanges());
    }
    /** @brief A missing input file refuses with text. */
    void missingInputRefuses()
    {
        QVERIFY(openModel());
        auto options = request();
        options.inputPath = path("absent/none.inp");
        QString error;
        QVERIFY(start(options, &error).isNull());
        QVERIFY2(mDialogs.isEmpty(), qPrintable(mDialogs.join('\n')));
        QVERIFY2(error.contains("none.inp"), qPrintable(error));
    }
    /** @brief Cancel by attempt UUID stops a long run; its files are still reported. */
    void cancelByAttemptUuid()
    {
        QVERIFY(openModel());
        const auto input = fixtureCopy("long/long.inp", "END_DATE 01/01/2026\nEND_TIME 01:00:00",
                                       "END_DATE 12/31/2026\nEND_TIME 00:00:00\nROUTING_STEP 1");
        QVERIFY(!input.isEmpty());
        auto options = request();
        options.inputPath = input;
        options.attachResults = false;
        QString error;
        const auto id = start(options, &error);
        QVERIFY2(!id.isNull(), qPrintable(error));
        QVERIFY2(mApp->requestRunCancellation(id, &error), qPrintable(error));
        const auto final = settle(id);
        QCOMPARE(final.phase, ProcessPhase::Cancelled);
        QVERIFY(final.cancelRequested);
        QVERIFY(final.progress < 1.);
        const auto artifacts = mApp->runArtifacts(id);
        QVERIFY(artifacts.complete);
        QVERIFY(written(artifacts.reportPath));
        QVERIFY(!mApp->requestRunCancellation(id, &error));
    }
    /** @brief Artifacts of an unknown attempt are empty. */
    void unknownAttemptHasNoArtifacts()
    {
        QVERIFY(openModel());
        const auto artifacts = mApp->runArtifacts(QUuid::createUuid());
        QVERIFY(artifacts.inputPath.isEmpty() && artifacts.outputPath.isEmpty());
        QVERIFY(!artifacts.complete);
    }
};

/** @brief Start QtTest with native extension discovery disabled for this isolated controller fixture.
 * @param[in] argc Original QtTest argument count.
 * @param[in] argv Original QtTest arguments.
 * @return QtTest exit status. */
int main(int argc, char **argv)
{
    QList<QByteArray> storage;
    for (int i = 0; i < argc; ++i)
        storage.append(argv[i]);
    storage.append("--no-extensions");
    QList<char *> applicationArguments;
    for (auto &value : storage)
        applicationArguments.append(value.data());
    applicationArguments.append(nullptr);
    int applicationCount = storage.size();
    QApplication application(applicationCount, applicationArguments.data());
    TestExtensionModelRuns test;
    return QTest::qExec(&test, argc, argv);
}
#include "test_extensionmodelruns.moc"
