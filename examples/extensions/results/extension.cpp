/**
 * @file extension.cpp
 * @brief Installed-SDK example attaching a run's results to the map and reading them on a worker.
 * @details One button runs a snapshot of the active model without prompts or results on the map.
 * When the run finishes, its binary output is attached with IResultsAttachment, and a runJob()
 * worker opens its own cursor with IResultsReader to find the largest flow in any link.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include <sdk/ExtensionHost.hpp>
#include <sdk/IActivityEvents.hpp>
#include <sdk/IGuiExtension.hpp>
#include <sdk/IModelInstance.hpp>
#include <sdk/IModelRuns.hpp>
#include <sdk/IResultsAttachment.hpp>
#include <sdk/IResultsReader.hpp>
#include <sdk/ISessionEvents.hpp>
#include <sdk/IViewEvents.hpp>

#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QThread>
#include <QVBoxLayout>

#include <limits>
#include <memory>
#include <stdexcept>

using namespace OpenSWMM::Sdk;

/** @brief Dock with one command: run, attach the output, read it on a worker. */
class ResultsExample final : public QObject, public IGuiExtension, public IDockPanelFactory
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OPENSWMM_GUI_EXTENSION_IID FILE "plugin.json")
    Q_INTERFACES(OpenSWMM::Sdk::IGuiExtension)
public:
    /** @brief Describe this example. @return Owning metadata matching plugin.json. */
    ExtensionInfo info() const override
    {
        return {"org.openswmm.results-example",
                tr("Results example"),
                tr("Attach a run's results to the map and read them on a worker"),
                "1.0.0",
                "OpenSWMM",
                {},
                "GPL-3.0-or-later",
                {"results", "example"}};
    }
    /** @brief Discover the services and register the dock.
     * @param[in] host Borrowed host, valid until shutdown.
     * @param[out] error Missing-capability text.
     * @return True when every service is present and the dock is registered. */
    bool initialize(ExtensionHost *host, QString *error) override
    {
        mHost = host;
        mRuns = qobject_cast<IModelRuns *>(host->lifetime());
        mReader = qobject_cast<IResultsReader *>(host->lifetime());
        mAttachment = qobject_cast<IResultsAttachment *>(host->lifetime());
        mSessions = qobject_cast<ISessionEvents *>(host->lifetime());
        mActivity = qobject_cast<IActivityEvents *>(host->lifetime());
        mViews = qobject_cast<IViewEvents *>(host->lifetime());
        if (!mRuns || !mReader || !mAttachment || !mSessions || !mActivity || !mViews) {
            if (error)
                *error = tr("This example needs SDK 1.13 runs, results, session, activity and "
                            "view services.");
            return false;
        }
        setObjectName(info().id);
        return host->ui()->registerDockPanelFactory(this);
    }
    void shutdown() override
    {
        mHost = nullptr;
        mRuns = nullptr;
        mReader = nullptr;
        mAttachment = nullptr;
        mSessions = nullptr;
        mActivity = nullptr;
        mViews = nullptr;
    }
    QStringList contributions() const override { return {"dock"}; }
    QString id() const override { return "results"; }
    QString title() const override { return tr("Results example"); }
    /** @brief Build the dock contents. @param[in] host Borrowed host. @return Owning widget. */
    QWidget *create(ExtensionHost *host) override
    {
        Q_UNUSED(host)
        auto *widget = new QWidget;
        auto *layout = new QVBoxLayout(widget);
        mStatus = new QLabel(tr("Open a model, then run it and read its results."), widget);
        mStatus->setObjectName("ext." + info().id + ".results-status");
        mStatus->setWordWrap(true);
        auto *start = new QPushButton(tr("Run, attach and read the results"), widget);
        start->setObjectName("ext." + info().id + ".results-start");
        connect(start, &QPushButton::clicked, this, &ResultsExample::run);
        layout->addWidget(mStatus);
        layout->addWidget(start);
        layout->addStretch();
        return widget;
    }

private:
    /** @brief Run a snapshot of the active model into a folder beside it, results off the map. */
    void run()
    {
        auto *instance = mHost ? mHost->activeInstance() : nullptr;
        if (!instance || !mStatus) {
            show(tr("Open a model first."));
            return;
        }
        RunRequest request;
        for (const auto &session : mSessions->stateSnapshot().sessions)
            if (mSessions->resolveSession(session.sessionId) == instance) {
                request.sessionId = session.sessionId;
                request.loadGeneration = session.loadGeneration;
            }
        QString error;
        request.inputPath = instance->snapshot(&error);
        if (request.sessionId.isNull() || request.inputPath.isEmpty()) {
            show(error.isEmpty() ? tr("The active model is not ready.") : error);
            return;
        }
        const QFileInfo input(request.inputPath);
        request.outputDirectory =
            input.dir().filePath(input.completeBaseName() + ".results-example");
        request.label = tr("Results example");
        request.interactive = false;
        request.attachResults = false;
        const auto id = mRuns->startRun(request, &error);
        if (id.isNull()) {
            mStatus->setProperty("runState", "refused");
            show(tr("Run refused: %1").arg(error));
            return;
        }
        mStatus->setProperty("runState", "running");
        show(tr("Running %1 …").arg(input.fileName()));
        auto *observer = new QObject(this);
        mActivity->observeActivity(observer, {{ActivityEventKind::OperationFinished}, id, {}},
                                   [this, observer, id, request](const ActivityEvent &event) {
                                       observer->deleteLater();
                                       if (event.process.phase != ProcessPhase::Succeeded) {
                                           mStatus->setProperty("runState", "failed");
                                           show(tr("The run did not succeed."));
                                           return;
                                       }
                                       attachAndRead(request, mRuns->runArtifacts(id).outputPath);
                                   });
    }
    /** @brief Attach the output to the model's map, then read it on a worker.
     * @param[in] request The finished run's request (its model session and generation).
     * @param[in] output Binary output the run wrote. */
    void attachAndRead(const RunRequest &request, const QString &output)
    {
        if (!mStatus || !mAttachment || !mReader)
            return;
        QString error;
        const auto layer =
            mAttachment->attachResults(request.sessionId, request.loadGeneration, output, &error);
        bool inSnapshot = false;
        for (const auto &results : mViews->viewSnapshot(request.sessionId).results)
            inSnapshot = inSnapshot || (!layer.isNull() && results.layerSessionId == layer);
        mStatus->setProperty("layerSessionId", layer);
        mStatus->setProperty("inSnapshot", inSnapshot);
        if (layer.isNull()) {
            mStatus->setProperty("runState", "failed");
            show(tr("Attach refused: %1").arg(error));
            return;
        }
        mStatus->setProperty("runState", "attached");
        show(tr("Attached %1. Reading it on a worker …").arg(QFileInfo(output).fileName()));

        // The worker gets plain values; the cursor is opened, used and closed on it.
        struct Peak {
            QString label;
            QString link;
            double flow = -std::numeric_limits<double>::infinity();
            qint64 periods = 0;
            bool worker = false;
        };
        auto peak = std::make_shared<Peak>();
        auto *reader = mReader;
        auto *gui = QThread::currentThread();
        const QPointer<QLabel> status(mStatus);
        mHost->runJob(
            tr("Read link flows"),
            [reader, output, peak, gui](IJobContext &job) {
                peak->worker = QThread::currentThread() != gui;
                QString error;
                const auto cursor = reader->openResults(output, &error);
                if (!cursor)
                    throw std::runtime_error(error.toStdString());
                // The first link variable is flow; the cursor names it as the plot panel does.
                const auto variables = cursor->variables("link");
                if (variables.isEmpty())
                    throw std::runtime_error("The output has no link variables.");
                peak->label = cursor->variableLabel("link", variables.first().variableKey);
                peak->periods = cursor->periodCount();
                for (const auto &link : cursor->objects("link")) {
                    if (job.isCancelled())
                        return;
                    QVector<double> flows;
                    if (!cursor->series("link", link, variables.first().variableKey, 0, -1, &flows,
                                        &error))
                        throw std::runtime_error(error.toStdString());
                    for (const double flow : flows)
                        if (flow > peak->flow) {
                            peak->flow = flow;
                            peak->link = link;
                        }
                }
            },
            [this, status, peak](bool ok, const QString &failure) {
                if (!status)
                    return;
                status->setProperty("runState", ok ? "read" : "failed");
                status->setProperty("readOnWorker", peak->worker);
                status->setProperty("periods", peak->periods);
                status->setProperty("variableLabel", peak->label);
                status->setProperty("peakLink", peak->link);
                status->setProperty("peakFlow", peak->flow);
                if (!ok)
                    show(tr("Reading failed: %1").arg(failure));
                else if (peak->link.isEmpty())
                    show(tr("The output reports no link flows; add [REPORT] LINKS ALL."));
                else
                    show(tr("Largest %1: %2 in link %3 over %4 periods.")
                             .arg(peak->label)
                             .arg(peak->flow)
                             .arg(peak->link)
                             .arg(peak->periods));
            });
    }
    /** @brief Show a status line. @param[in] text Message. */
    void show(const QString &text)
    {
        if (mStatus)
            mStatus->setText(text);
    }

    ExtensionHost *mHost = nullptr;
    IModelRuns *mRuns = nullptr;
    IResultsReader *mReader = nullptr;
    IResultsAttachment *mAttachment = nullptr;
    ISessionEvents *mSessions = nullptr;
    IActivityEvents *mActivity = nullptr;
    IViewEvents *mViews = nullptr;
    QPointer<QLabel> mStatus;
};

#include "extension.moc"
