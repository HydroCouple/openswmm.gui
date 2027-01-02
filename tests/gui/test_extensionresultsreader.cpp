/**
 * @file test_extensionresultsreader.cpp
 * @brief Native acceptance of results cursors (IResultsReader) and attached files
 * (IResultsAttachment).
 * @details Runs real models through the native controller, then compares what a cursor reads with
 * what the application shows: 1D series with the time-series panel, 2D frames with the map's
 * displayed frame for each channel. A cursor read on a worker during playback must leave the
 * display unchanged. Inputs, outputs, summaries and Qt settings stay under the configured
 * verification directory.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "core/swmmdatetime.h"
#include "layers/swmm2dresultslayer.h"
#include "layers/swmmresultslayer.h"
#include "map/mapcanvas.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "map/swmm2dresultsqsgrenderer.h"
#include "map/swmmlayerqsgrenderer.h"
#include "plot/comparisonplotmodel.h"
#include "plot/reportseries.h"
#include "plot/swmmoutrunlayer.h"
#include "plugins/extensionresultsreader.h"
#include "plugins/extensionstateregistry.h"
#include "plugins/extensionviewaccess.h"
#include "render/sublayers/resultscalarsublayer.h"
#include "sdk/IModelRuns.hpp"
#include "simulation/simulationrunner.h"
#include "ui/dialogs/comparisonplotdialog.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMdiArea>
#include <QQmlEngine>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QTest>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <thread>

using namespace OpenSWMM::Sdk;
using namespace openswmmvis;

namespace
{
/** @brief Equal values, where NaN equals NaN (a blank cell on the map and in the cursor). */
bool same(double a, double b)
{
    return (std::isnan(a) && std::isnan(b)) || a == b;
}
/** @brief The same for two lists: NaN equals NaN. */
bool sameAll(const QVector<double> &a, const QVector<double> &b)
{
    return std::equal(a.cbegin(), a.cend(), b.cbegin(), b.cend(), same);
}
/** @brief Object kind of a cursor category. */
plot::ObjectRef::Kind kindOf(const QString &category)
{
    using Kind = plot::ObjectRef::Kind;
    return category == "node"           ? Kind::Node
           : category == "link"         ? Kind::Link
           : category == "subcatchment" ? Kind::Subcatch
           : category == "system"       ? Kind::System
                                        : Kind::Unknown;
}
/** @brief Every value a cursor reads from a 1D file: each series of each object and key. */
QVector<double> readEverything(IResultsCursor &cursor, int *reads)
{
    QVector<double> all;
    for (const auto &category : cursor.categories())
        for (const auto &variable : cursor.variables(category))
            for (const auto &name : cursor.objects(category)) {
                QVector<double> values;
                if (!cursor.series(category, name, variable.variableKey, 0, -1, &values))
                    return {};
                all += values;
                if (reads)
                    ++*reads;
            }
    return all;
}
}

/** @brief Compare results cursors with the native panel and map through private seams. */
class TestExtensionResultsReader final : public QObject
{
    Q_OBJECT
    std::unique_ptr<SWMMVis> mApp;               ///< Real native controller.
    QPointer<SWMMVisProjectWindow> mProject;     ///< Native model lifetime of the current case.
    ExtensionStateRegistry *mRegistry = nullptr; ///< Shared application-owned process metadata.
    QString mDirectory;                          ///< Retained current-case artifact directory.
    QJsonObject mSummary;                        ///< Written to summary.json after each case.

    /** @brief Resolve a case-relative retained path and create its parent directory.
     * @param[in] name Relative fixture/output filename. @return Absolute reviewable path. */
    QString path(const QString &name) const
    {
        const auto result = QDir(mDirectory).filePath(name);
        if (!QDir().mkpath(QFileInfo(result).absolutePath()))
            qFatal("Cannot create results-reader evidence directory");
        return result;
    }
    /** @brief Write a copy of a fixture into the case folder, optionally with one replacement.
     * @param[in] fixture Source input. @param[in] name Case-relative destination.
     * @param[in] from Text to replace; empty copies unchanged. @param[in] to Replacement.
     * @return Absolute path, or empty on failure. */
    QString fixtureCopy(const QString &fixture, const QString &name, const QString &from = {},
                        const QString &to = {}) const
    {
        QFile in(fixture);
        if (!in.open(QIODevice::ReadOnly))
            return {};
        QString text = QString::fromUtf8(in.readAll());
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
    /** @brief Open an input through initialized native project/window wiring.
     * @param[in] input Case-local input. @return True when the model is Ready and active. */
    bool openModel(const QString &input)
    {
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
    /** @brief Run the open model to completion through IModelRuns.
     * @param[in] attach Whether the run attaches its results to the map.
     * @param[out] artifacts Files the run wrote. @return True for a succeeded run. */
    bool run(bool attach, RunArtifacts *artifacts)
    {
        RunRequest request;
        request.sessionId = mProject->extensionSessionId();
        request.loadGeneration = mRegistry->session(request.sessionId).loadGeneration;
        request.outputDirectory = path("run");
        request.attachResults = attach;
        QString error;
        const auto id = mApp->startModelRun(request, &error);
        if (id.isNull()) {
            qWarning().noquote() << "Run refused:" << error;
            return false;
        }
        if (!QTest::qWaitFor([&] { return mRegistry->operation(id).isTerminal(); }, 300000) ||
            !QTest::qWaitFor([&] { return mApp->mActiveRunners.isEmpty(); }, 20000))
            return false;
        // Results attach after OperationFinished is delivered.
        QCoreApplication::processEvents();
        *artifacts = mApp->runArtifacts(id);
        mSummary["run"] = QJsonObject{{"phase", int(mRegistry->operation(id).phase)},
                                      {"output", artifacts->outputPath},
                                      {"surfaceOutput", artifacts->surfaceOutputPath}};
        return mRegistry->operation(id).phase == ProcessPhase::Succeeded && artifacts->complete;
    }
    /** @brief Copy the model's results view states as IViewEvents::viewSnapshot() returns them.
     * @return Snapshot results. */
    QList<ResultsViewState> viewResults() const
    {
        return mRegistry->viewSnapshot(mProject->extensionSessionId()).results;
    }
    /** @brief Find the map layer with a view attachment UUID. @param[in] id Attachment UUID.
     * @return Borrowed layer or null. */
    OpenSWMMVisLayer *layerFor(const QUuid &id) const
    {
        auto *access = ExtensionViewAccess::find(mProject);
        for (auto *layer : mProject->canvas()->layers())
            if (access && access->identity(layer) == id)
                return layer;
        return nullptr;
    }
    /** @brief Values the map displays for one 2D channel at the layer's current period.
     * @param[in] layer 2D results layer. @param[in] key Channel variable key.
     * @return One value per cell, NaN where the map shows no value; empty when unavailable. */
    static QVector<double> displayed2D(const SWMM2DResultsLayer &layer, const QString &key)
    {
        QVector<double> result;
        if (key == QLatin1String("depth")) {
            for (float value : layer.current_depths_)
                result.append(value);
            return result;
        }
        const auto frame = layer.resultFrame(key, layer.currentTimeIndex());
        if (!frame || !frame->error.isEmpty() || frame->values.size() != frame->status.size())
            return {};
        for (std::size_t c = 0; c < frame->values.size(); ++c)
            result.append(frame->status[c] == io::Mesh2DValueStatus::Valid
                              ? double(frame->values[c])
                              : std::numeric_limits<double>::quiet_NaN());
        return result;
    }
    /** @brief Show one 2D period and wait until the map has published it.
     * @param[in] layer 2D results layer. @param[in] period Frame index. @return True on display. */
    static bool show2D(SWMM2DResultsLayer &layer, int period)
    {
        layer.setCurrentTimeIndex(period);
        return QTest::qWaitFor(
            [&] {
                return layer.currentTimeIndex() == period && layer.published_key_.frame == period &&
                       !layer.current_depths_.empty();
            },
            20000);
    }

private slots:
    /** @brief Isolate settings and register production canvas types before constructing windows. */
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        qputenv("QT_QUICK_BACKEND", "software");
        qunsetenv("SWMMVIS_OPEN_ON_STARTUP");
        qunsetenv("SWMMVIS_GUI_EXTENSION_PATH");
        QCoreApplication::setOrganizationName("OpenSWMMResultsReaderTest");
        QCoreApplication::setApplicationName("ResultsReader");
        const QString directory = QStringLiteral(SDK_RESULTS_READER_VERIFICATION_DIRECTORY);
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
        mDirectory = QDir(QStringLiteral(SDK_RESULTS_READER_VERIFICATION_DIRECTORY))
                         .filePath(QString::fromLatin1(QTest::currentTestFunction()) + '/' +
                                   QUuid::createUuid().toString(QUuid::WithoutBraces));
        QVERIFY(QDir().mkpath(mDirectory));
        mSummary = {};
    }
    /** @brief Write the case summary and destroy the native controller. */
    void cleanup()
    {
        mSummary["passed"] = !QTest::currentTestFailed();
        QFile summary(path("summary.json"));
        if (summary.open(QIODevice::WriteOnly))
            summary.write(QJsonDocument(mSummary).toJson());
        if (mApp) {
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

    /** @brief Each series read through the cursor equals the series the time-series panel shows.
     * @details Keys are the IPlotService keys of the active results layer, in its order. Each key
     * is opened in the panel the way IPlotService::timeSeries() opens it. */
    void seriesMatchTimeSeriesPanel()
    {
        QVERIFY(openModel(fixtureCopy(SDK_RESULTS_1D_FIXTURE_PATH, "model.inp")));
        RunArtifacts artifacts;
        QVERIFY(run(true, &artifacts));
        auto *layer = mProject->activeResultsLayer();
        QVERIFY(layer && layer->hasOpenResults());
        QVERIFY(SimulationRunner::sameFilePath(layer->resultsFilePath(), artifacts.outputPath));
        QString error;
        const auto cursor = openResultsCursor(artifacts.outputPath, &error);
        QVERIFY2(cursor, qPrintable(error));
        QCOMPARE(cursor->categories(), QStringList({"node", "link", "subcatchment", "system"}));
        QCOMPARE(cursor->periodCount(), qint64(layer->totalTimeSteps()));

        const plot::SwmmOutRunLayer panelSource(layer);
        QJsonArray compared;
        for (const auto &category : cursor->categories()) {
            const auto kind = kindOf(category);
            const auto descriptors = panelSource.allDescriptorsForKind(kind);
            QStringList expected, keys;
            for (const auto &descriptor : descriptors)
                expected << plot::sdkVariableKey(descriptor);
            for (const auto &variable : cursor->variables(category)) {
                keys << variable.variableKey;
                QVERIFY(variable.channelId.isEmpty());
            }
            QCOMPARE(keys, expected);
            // The panel's name for each key, which IPlotService::variables() also gives.
            for (const auto &descriptor : descriptors) {
                const auto label =
                    cursor->variableLabel(category, plot::sdkVariableKey(descriptor));
                QVERIFY2(!label.isEmpty(), qPrintable(plot::sdkVariableKey(descriptor)));
                QCOMPARE(label, descriptor.label());
            }
            const auto names = cursor->objects(category);
            QVERIFY(!names.isEmpty());
            if (category == "system")
                QCOMPARE(names, QStringList{QString()});
            for (int i = 0; category != "system" && i < names.size(); ++i)
                QCOMPARE(category == "node"   ? layer->nodeOutputIndex(names[i])
                         : category == "link" ? layer->linkOutputIndex(names[i])
                                              : layer->subcatchOutputIndex(names[i]),
                         i);
            for (const auto &descriptor : descriptors) {
                const auto key = plot::sdkVariableKey(descriptor);
                if (category == "system" && (descriptor.isSpecies() || descriptor.isMeshVariable()))
                    continue; // IPlotService::timeSeries refuses these too
                QStringList targets{names.first()};
                if (names.size() > 1)
                    targets << names.last();
                for (const auto &name : std::as_const(targets)) {
                    if (!plot::reportseries::parseKey(descriptor.variableKey).subId.isEmpty() &&
                        !panelSource.resultDescriptorsFor({kind, name}).contains(descriptor)) {
                        // The panel does not offer it; a plugin reads that there is none.
                        QVector<double> none;
                        QVERIFY(cursor->series(category, name, key, 0, -1, &none, &error));
                        QCOMPARE(none.size(), qsizetype(cursor->periodCount()));
                        QVERIFY(std::all_of(none.cbegin(), none.cend(),
                                            [](double v) { return std::isnan(v); }));
                        continue;
                    }
                    const int before = mApp->ensureComparisonPlotDialog()->model()->seriesCount();
                    if (category == "system")
                        mApp->openComparisonPlotForSystemAttribute(descriptor.attr);
                    else
                        mApp->openComparisonPlotForDescriptorOnLayer(
                            {category == "node"   ? SWMMObjectRef::Node
                             : category == "link" ? SWMMObjectRef::Link
                                                  : SWMMObjectRef::Subcatchment,
                             name},
                            descriptor, layer);
                    auto *model = mApp->ensureComparisonPlotDialog()->model();
                    QCOMPARE(model->seriesCount(), before + 1);
                    plot::SeriesData shown;
                    model->resolveSeries(model->seriesCount() - 1, shown);
                    QVERIFY2(shown.ok, qPrintable(shown.errorMessage));
                    QVector<double> read;
                    QVERIFY2(cursor->series(category, name, key, 0, -1, &read, &error),
                             qPrintable(error));
                    QCOMPARE(qsizetype(shown.values.size()), read.size());
                    QCOMPARE(read.size(), qsizetype(cursor->periodCount()));
                    for (qsizetype i = 0; i < read.size(); ++i)
                        QVERIFY2(same(read[i], shown.values[std::size_t(i)]),
                                 qPrintable(QString("%1 %2 %3 period %4: %5 != %6")
                                                .arg(category, name, key)
                                                .arg(i)
                                                .arg(read[i])
                                                .arg(shown.values[std::size_t(i)])));
                    if (shown.recordedReportDates)
                        for (qsizetype i = 0; i < read.size(); ++i)
                            QCOMPARE(cursor->periodTime(i), core::swmmReportDateTimeToQDateTime(
                                                                shown.timesJulian[std::size_t(i)]));
                    QVector<double> slice;
                    QVERIFY(cursor->series(category, name, key, 3, 4, &slice, &error));
                    QCOMPARE(slice, read.mid(3, 4));
                    compared.append(QJsonObject{{"category", category},
                                                {"object", name},
                                                {"key", key},
                                                {"periods", int(read.size())}});
                }
            }
        }
        mSummary["compared"] = compared;
        QVERIFY(compared.size() >= 40);
    }

    /** @brief A 1D frame holds the value of every object's series at that period. */
    void framesMatchSeries()
    {
        QVERIFY(openModel(fixtureCopy(SDK_RESULTS_1D_FIXTURE_PATH, "model.inp")));
        RunArtifacts artifacts;
        QVERIFY(run(false, &artifacts));
        QString error;
        const auto cursor = openResultsCursor(artifacts.outputPath, &error);
        QVERIFY2(cursor, qPrintable(error));
        const qint64 last = cursor->periodCount() - 1;
        int frames = 0;
        for (const auto &category : cursor->categories()) {
            const auto names = cursor->objects(category);
            for (const auto &variable : cursor->variables(category))
                for (const qint64 period : {qint64(0), last / 2, last}) {
                    QVector<double> frame;
                    QVERIFY2(cursor->frame(category, variable.variableKey, period, &frame, &error),
                             qPrintable(error));
                    QCOMPARE(frame.size(), names.size());
                    for (qsizetype j = 0; j < names.size(); ++j) {
                        QVector<double> one;
                        QVERIFY(cursor->series(category, names[j], variable.variableKey, period, 1,
                                               &one, &error));
                        QCOMPARE(one.size(), qsizetype(1));
                        QVERIFY2(same(frame[j], one[0]),
                                 qPrintable(category + ' ' + variable.variableKey));
                    }
                    ++frames;
                }
        }
        mSummary["frames"] = frames;
    }

    /** @brief Flow units are the file's flow units, for IPlotService and the cursor alike. */
    void flowUnitsNameTheFile()
    {
        QVERIFY(openModel(fixtureCopy(SDK_RESULTS_1D_FIXTURE_PATH, "model.inp",
                                      "FLOW_UNITS           CFS", "FLOW_UNITS           GPM")));
        RunArtifacts artifacts;
        QVERIFY(run(false, &artifacts));
        QString error;
        const auto cursor = openResultsCursor(artifacts.outputPath, &error);
        QVERIFY2(cursor, qPrintable(error));
        QJsonObject units;
        for (const auto &category : cursor->categories())
            for (const auto &variable : cursor->variables(category))
                units[category + ' ' + variable.variableKey] = variable.units;
        mSummary["units"] = units;
        const auto key = [](plot::PlotAttribute attribute) {
            return plot::sdkVariableKey(plot::ResultDescriptor::forAttribute(attribute));
        };
        QCOMPARE(units["link " + key(plot::PlotAttribute::LinkFlow)].toString(), QString("GPM"));
        QCOMPARE(units["node " + key(plot::PlotAttribute::NodeTotalInflow)].toString(),
                 QString("GPM"));
        QCOMPARE(units["system " + key(plot::PlotAttribute::SystemRunoff)].toString(),
                 QString("GPM"));
        QCOMPARE(units["node " + key(plot::PlotAttribute::NodeDepth)].toString(), QString("ft"));
        QCOMPARE(units["link species:TSS"].toString(), QString());
    }

    /** @brief A cursor read on a worker during playback leaves the displayed values unchanged. */
    void cursorOnWorkerDuringPlayback()
    {
        QVERIFY(openModel(fixtureCopy(SDK_RESULTS_1D_FIXTURE_PATH, "model.inp")));
        RunArtifacts artifacts;
        QVERIFY(run(true, &artifacts));
        auto *layer = mProject->activeResultsLayer();
        QVERIFY(layer && layer->hasOpenResults());
        const int steps = layer->totalTimeSteps();
        struct Shown {
            QVector<float> nodes, links, subcatchments;
            QDateTime time;
        };
        const auto shown = [&] {
            return Shown{layer->m_nodeResults, layer->m_linkResults, layer->m_subcatchResults,
                         layer->currentDateTime()};
        };
        QVector<Shown> baseline;
        for (int step = 0; step < steps; ++step) {
            layer->setCurrentTimeStep(step);
            baseline.append(shown());
        }
        QString error;
        const auto reference = openResultsCursor(artifacts.outputPath, &error);
        QVERIFY2(reference, qPrintable(error));
        const auto expected = readEverything(*reference, nullptr);
        QVERIFY(!expected.isEmpty());

        std::atomic<int> reads{0};
        std::atomic<bool> stop{false}, started{false};
        QVector<double> firstPass;
        QString workerError;
        int passes = 0;
        std::thread worker([&] {
            // Opened on the worker, as an extension's runJob() would.
            const auto cursor = openResultsCursor(artifacts.outputPath, &workerError);
            started = true;
            if (!cursor)
                return;
            int counted = 0;
            do {
                const auto values = readEverything(*cursor, &counted);
                reads = counted;
                if (!sameAll(values, expected)) {
                    workerError = QStringLiteral("A worker pass read different values");
                    firstPass = values;
                    return;
                }
                if (!passes++)
                    firstPass = values;
            } while (!stop);
        });
        const auto joined = qScopeGuard([&] {
            stop = true;
            if (worker.joinable())
                worker.join();
        });
        QVERIFY(QTest::qWaitFor([&] { return started && reads > 0; }, 20000));
        const int readsBefore = reads;
        int mismatches = 0;
        for (int round = 0; round < 3; ++round)
            for (int step = 0; step < steps; ++step) {
                layer->setCurrentTimeStep(step);
                QCoreApplication::processEvents();
                const auto now = shown();
                const auto &then = baseline[step];
                mismatches += layer->currentTimeStep() != step || now.nodes != then.nodes ||
                              now.links != then.links || now.subcatchments != then.subcatchments ||
                              now.time != then.time;
            }
        const int readsDuring = reads - readsBefore;
        stop = true;
        worker.join();
        QVERIFY2(workerError.isEmpty(), qPrintable(workerError));
        mSummary["playback"] =
            QJsonObject{{"steps", steps},           {"rounds", 3},
                        {"mismatches", mismatches}, {"workerReadsDuringPlayback", readsDuring},
                        {"workerPasses", passes},   {"valuesPerPass", int(expected.size())}};
        QCOMPARE(mismatches, 0);
        QVERIFY(readsDuring > 0);
        QVERIFY(sameAll(firstPass, expected));
    }

    /** @brief Attached files appear in viewSnapshot().results; 2D frames equal the map's. */
    void twoDFramesMatchMap()
    {
        QVERIFY(openModel(fixtureCopy(SDK_RESULTS_2D_FIXTURE_PATH, "model.inp")));
        RunArtifacts artifacts;
        QVERIFY(run(false, &artifacts));
        QVERIFY(QFileInfo(artifacts.surfaceOutputPath).isFile());
        for (const auto &state : viewResults())
            QVERIFY(!SimulationRunner::sameFilePath(state.path, artifacts.outputPath) &&
                    !SimulationRunner::sameFilePath(state.path, artifacts.surfaceOutputPath));

        // Attach both files the run wrote; a second attach reuses each layer.
        const auto sessionId = mProject->extensionSessionId();
        const auto generation = mRegistry->session(sessionId).loadGeneration;
        QString error;
        const auto oneD =
            mApp->attachResultsFile(sessionId, generation, artifacts.outputPath, &error);
        QVERIFY2(!oneD.isNull(), qPrintable(error));
        const auto twoD =
            mApp->attachResultsFile(sessionId, generation, artifacts.surfaceOutputPath, &error);
        QVERIFY2(!twoD.isNull(), qPrintable(error));
        const int layers = mProject->canvas()->layers().size();
        QCOMPARE(mApp->attachResultsFile(sessionId, generation, artifacts.outputPath, &error),
                 oneD);
        QCOMPARE(
            mApp->attachResultsFile(sessionId, generation, artifacts.surfaceOutputPath, &error),
            twoD);
        QCOMPARE(mProject->canvas()->layers().size(), layers);
        // A saved run's 2D scene is built off the GUI thread: Loading until the layer adopts it.
        QVERIFY(QTest::qWaitFor(
            [&] {
                for (const auto &state : viewResults())
                    if (state.layerSessionId == twoD)
                        return state.availability != ResultAvailability::Loading;
                return false;
            },
            20000));
        ResultsViewState state1D, state2D;
        for (const auto &state : viewResults()) {
            if (state.layerSessionId == oneD)
                state1D = state;
            if (state.layerSessionId == twoD)
                state2D = state;
        }
        QCOMPARE(state1D.dimension, QString("1d"));
        QVERIFY(SimulationRunner::sameFilePath(state1D.path, artifacts.outputPath));
        QCOMPARE(state1D.availability, ResultAvailability::Ready);
        QCOMPARE(state2D.dimension, QString("2d"));
        QVERIFY(SimulationRunner::sameFilePath(state2D.path, artifacts.surfaceOutputPath));
        QCOMPARE(state2D.availability, ResultAvailability::Ready);
        mSummary["attached"] = QJsonObject{{"oneD", oneD.toString()},
                                           {"twoD", twoD.toString()},
                                           {"periods1D", int(state1D.periodCount)},
                                           {"periods2D", int(state2D.periodCount)}};

        auto *layer = qobject_cast<SWMM2DResultsLayer *>(layerFor(twoD));
        QVERIFY(layer && layer->source());
        layer->setVisible(true);
        // Result channels beside the default depth fill: one stored and one derived variable
        // that change every period.
        QStringList added, catalog;
        for (const auto &variable : layer->resultVariables()) {
            catalog << variable.key();
            const bool reported = variable.temporal == io::Mesh2DResultVariable::Temporal::Reported;
            if ((variable.key() == "surface:Mesh2_face_vx" && !added.contains(variable.key())) ||
                (variable.derived && reported && added.filter("derived:").isEmpty()))
                added << variable.key();
        }
        mSummary["catalog"] = QJsonArray::fromStringList(catalog);
        QVERIFY2(added.size() == 2, qPrintable(added.join(", ")));
        for (const auto &key : added)
            QVERIFY(layer->addResultSublayer(key));
        QCoreApplication::processEvents();
        QList<ResultVariableState> channels;
        for (const auto &state : viewResults())
            if (state.layerSessionId == twoD)
                channels = state.variables;
        QStringList keys;
        for (const auto &channel : channels)
            keys << channel.variableKey;
        QVERIFY2(keys.contains("depth") && keys.contains(added[0]) && keys.contains(added[1]),
                 qPrintable(keys.join(", ")));

        const auto cursor = openResultsCursor(artifacts.surfaceOutputPath, &error);
        QVERIFY2(cursor, qPrintable(error));
        auto *source = layer->source();
        QCOMPARE(cursor->categories(), QStringList{"cell"});
        const auto cells = cursor->objects("cell");
        QCOMPARE(cells.size(), qsizetype(source->triangleCount()));
        QCOMPARE(cells.first(), QString("0"));
        QCOMPARE(cells.last(), QString::number(source->triangleCount() - 1));
        QCOMPARE(cursor->periodCount(), qint64(source->timeCount()));
        for (int period = 0; period < source->timeCount(); ++period)
            QCOMPARE(cursor->periodTime(period), source->simTimeAt(period));
        QStringList cursorKeys;
        for (const auto &variable : cursor->variables("cell"))
            cursorKeys << variable.variableKey;
        for (const auto &key : keys)
            QVERIFY2(cursorKeys.contains(key), qPrintable(key));
        // Every key has the map's name: the depth legend's for depth, each result row's (before
        // its units) for the rows drawn here, the catalog label (dataset when unlabeled) for all.
        for (const auto &key : cursorKeys)
            QVERIFY2(!cursor->variableLabel("cell", key).isEmpty(), qPrintable(key));
        QCOMPARE(cursor->variableLabel("cell", "depth"), QString("Depth"));
        for (const auto &variable : layer->resultVariables())
            QCOMPARE(cursor->variableLabel("cell", variable.key()),
                     variable.label.isEmpty() ? variable.dataset : variable.label);
        int rowsCompared = 0;
        for (auto *sublayer : layer->sublayers())
            if (auto *row = qobject_cast<OpenSWMM::Render::ResultScalarSublayer *>(sublayer);
                row && added.contains(row->variableKey())) {
                const auto label = cursor->variableLabel("cell", row->variableKey());
                QVERIFY2(row->displayName().startsWith(label + " ["),
                         qPrintable(row->displayName()));
                ++rowsCompared;
            }
        QCOMPARE(rowsCompared, added.size());

        QJsonArray compared;
        int wet = 0;
        const int last = source->timeCount() - 1;
        for (const int period : {0, last / 2, last}) {
            QVERIFY(show2D(*layer, period));
            for (const auto &channel : channels) {
                const auto shownValues = displayed2D(*layer, channel.variableKey);
                QVERIFY2(!shownValues.isEmpty(), qPrintable(channel.variableKey));
                QVector<double> read;
                QVERIFY2(cursor->frame("cell", channel.variableKey, period, &read, &error),
                         qPrintable(error));
                QCOMPARE(read.size(), shownValues.size());
                int finite = 0;
                for (qsizetype c = 0; c < read.size(); ++c) {
                    QVERIFY2(same(read[c], shownValues[c]),
                             qPrintable(QString("%1 period %2 cell %3: %4 != %5")
                                            .arg(channel.variableKey)
                                            .arg(period)
                                            .arg(c)
                                            .arg(read[c])
                                            .arg(shownValues[c])));
                    finite += std::isfinite(read[c]);
                    if (channel.variableKey == "depth" && read[c] > 0.0)
                        ++wet;
                }
                compared.append(QJsonObject{{"channel", channel.channelId},
                                            {"key", channel.variableKey},
                                            {"period", period},
                                            {"cells", int(read.size())},
                                            {"finite", finite}});
                QVERIFY2(finite > 0, qPrintable(channel.variableKey + " is blank everywhere"));
            }
        }
        QVERIFY(wet > 0);
        mSummary["compared"] = compared;
        mSummary["wetCellPeriods"] = wet;

        // A 2D series is the cell's value in each frame.
        QVector<double> series, frame;
        QVERIFY(cursor->series("cell", cells[cells.size() / 2], "depth", 0, -1, &series, &error));
        QCOMPARE(series.size(), qsizetype(cursor->periodCount()));
        QVERIFY(cursor->frame("cell", "depth", last, &frame, &error));
        QVERIFY(same(series.last(), frame[cells.size() / 2]));

        // Playback of the 2D map while a worker reads every frame through its own cursor.
        QVector<QVector<double>> baseline;
        for (int period = 0; period <= last; ++period) {
            QVERIFY(show2D(*layer, period));
            baseline.append(displayed2D(*layer, "depth"));
        }
        std::atomic<bool> stop{false};
        std::atomic<int> reads{0};
        QString workerError;
        std::thread worker([&] {
            const auto own = openResultsCursor(artifacts.surfaceOutputPath, &workerError);
            if (!own)
                return;
            do
                for (int period = 0; period <= last && !stop; ++period) {
                    QVector<double> values;
                    if (!own->frame("cell", added[0], period, &values, &workerError) ||
                        !own->frame("cell", "depth", period, &values, &workerError))
                        return;
                    if (values.size() != baseline[period].size()) {
                        workerError = QStringLiteral("A worker frame has the wrong size");
                        return;
                    }
                    for (qsizetype c = 0; c < values.size(); ++c)
                        if (!same(values[c], baseline[period][c])) {
                            workerError = QStringLiteral("A worker frame differs from the map");
                            return;
                        }
                    ++reads;
                }
            while (!stop);
        });
        const auto joined = qScopeGuard([&] {
            stop = true;
            if (worker.joinable())
                worker.join();
        });
        QVERIFY(QTest::qWaitFor([&] { return reads > 0 || !workerError.isEmpty(); }, 20000));
        const int readsBefore = reads;
        int mismatches = 0;
        for (int round = 0; round < 3; ++round)
            for (int period = 0; period <= last; ++period) {
                QVERIFY(show2D(*layer, period));
                const auto now = displayed2D(*layer, "depth");
                for (qsizetype c = 0; c < now.size(); ++c)
                    if (!same(now[c], baseline[period][c])) {
                        ++mismatches;
                        break;
                    }
            }
        const int readsDuring = reads - readsBefore;
        stop = true;
        worker.join();
        QVERIFY2(workerError.isEmpty(), qPrintable(workerError));
        mSummary["playback"] = QJsonObject{{"periods", last + 1},
                                           {"rounds", 3},
                                           {"mismatches", mismatches},
                                           {"workerFramesDuringPlayback", readsDuring}};
        QCOMPARE(mismatches, 0);
        QVERIFY(readsDuring > 0);
    }

    /** @brief C-8 (2026-12-24): a finished 2D run
     *  opens its results on their peak with one scan
     *  of the frames; the layer does not scan every
     *  frame again for its per-cell peaks. */
    void aFinishedRunScansItsFramesOnce()
    {
        QVERIFY(openModel(fixtureCopy(SDK_RESULTS_2D_FIXTURE_PATH, "model.inp")));
        RunArtifacts artifacts;
        QVERIFY(run(true, &artifacts));
        SWMM2DResultsLayer *layer = nullptr;
        for (auto *candidate : mProject->canvas()->layers())
            if (auto *twoD = qobject_cast<SWMM2DResultsLayer *>(candidate))
                layer = twoD;
        QVERIFY(layer && layer->source() && !layer->source()->isLive());
        QVERIFY(layer->source()->timeCount() > 2);
        QVERIFY(layer->maxDepth() > 0.0);       // tuned to the run's peak
        QCOMPARE(layer->cellMaxFramesDone_, 0); // no per-cell scan
    }

    /** @brief Unknown files, keys, objects and periods are refused with a reason. */
    void unknownInputsRefused()
    {
        QString error;
        QVERIFY(!openResultsCursor(path("missing.out"), &error));
        QVERIFY(!error.isEmpty());
        QFile text(path("not-results.out"));
        QVERIFY(text.open(QIODevice::WriteOnly));
        text.write("not a binary output\n");
        text.close();
        error.clear();
        QVERIFY(!openResultsCursor(text.fileName(), &error));
        QVERIFY(!error.isEmpty());
        error.clear();
        QVERIFY(!openResultsCursor(path("missing.h5"), &error));
        QVERIFY(!error.isEmpty());

        QVERIFY(openModel(fixtureCopy(SDK_RESULTS_1D_FIXTURE_PATH, "model.inp")));
        RunArtifacts artifacts;
        QVERIFY(run(false, &artifacts));
        const auto cursor = openResultsCursor(artifacts.outputPath, &error);
        QVERIFY2(cursor, qPrintable(error));
        const auto node = cursor->objects("node").first();
        const auto depth = plot::sdkVariableKey(
            plot::ResultDescriptor::forAttribute(plot::PlotAttribute::NodeDepth));
        QVector<double> values{1.0};
        QStringList reasons;
        const auto refused = [&](bool ok) {
            reasons << error;
            const bool result = !ok && !error.isEmpty() && values.isEmpty();
            error.clear();
            values = {1.0};
            return result;
        };
        QVERIFY(cursor->objects("cell").isEmpty() && cursor->variables("cell").isEmpty());
        QVERIFY(cursor->variableLabel("cell", depth).isEmpty());
        QVERIFY(cursor->variableLabel("node", "fixed:-7").isEmpty());
        QVERIFY(!cursor->variableLabel("node", depth).isEmpty());
        QVERIFY(refused(cursor->series("cell", "0", depth, 0, -1, &values, &error)));
        QVERIFY(refused(cursor->series("node", "no-such-node", depth, 0, -1, &values, &error)));
        QVERIFY(refused(cursor->series("node", node, "fixed:-7", 0, -1, &values, &error)));
        QVERIFY(refused(
            cursor->series("node", node, depth, cursor->periodCount(), 1, &values, &error)));
        QVERIFY(refused(cursor->frame("node", depth, -1, &values, &error)));
        QVERIFY(refused(cursor->frame("node", depth, cursor->periodCount(), &values, &error)));
        QVERIFY(refused(cursor->frame("node", "fixed:-7", 0, &values, &error)));
        QVERIFY(!cursor->periodTime(-1).isValid());
        QVERIFY(!cursor->periodTime(cursor->periodCount()).isValid());

        const auto sessionId = mProject->extensionSessionId();
        const auto generation = mRegistry->session(sessionId).loadGeneration;
        QVERIFY(mApp->attachResultsFile(sessionId, generation + 1, artifacts.outputPath, &error)
                    .isNull());
        reasons << error;
        QVERIFY(!error.isEmpty());
        error.clear();
        QVERIFY(
            mApp->attachResultsFile(QUuid::createUuid(), generation, artifacts.outputPath, &error)
                .isNull());
        reasons << error;
        QVERIFY(!error.isEmpty());
        error.clear();
        QVERIFY(
            mApp->attachResultsFile(sessionId, generation, path("missing.out"), &error).isNull());
        reasons << error;
        QVERIFY(!error.isEmpty());
        error.clear();
        QVERIFY(mApp->attachResultsFile(sessionId, generation, text.fileName(), &error).isNull());
        reasons << error;
        QVERIFY(!error.isEmpty());
        mSummary["reasons"] = QJsonArray::fromStringList(reasons);
    }
};

/** @brief Start QtTest with native extension discovery disabled for this isolated fixture.
 * @param[in] argc Original QtTest argument count. @param[in] argv Original QtTest arguments.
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
    TestExtensionResultsReader test;
    return QTest::qExec(&test, argc, argv);
}
#include "test_extensionresultsreader.moc"
