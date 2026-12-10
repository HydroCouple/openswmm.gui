/**
 * @file extension.cpp
 * @brief Installed-SDK example running a model snapshot without prompts through IModelRuns.
 * @details One button writes a snapshot of the active model, runs it through the native run
 * controller into a folder beside the snapshot without dialogs or results on the map, and, when
 * IActivityEvents reports the attempt finished, reads the files the run wrote.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include <sdk/ExtensionHost.hpp>
#include <sdk/IActivityEvents.hpp>
#include <sdk/IGuiExtension.hpp>
#include <sdk/IModelInstance.hpp>
#include <sdk/IModelRuns.hpp>
#include <sdk/ISessionEvents.hpp>

#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

using namespace OpenSWMM::Sdk;

/** @brief Dock with one command: snapshot, run without prompts, read the run's files. */
class RunsExample final : public QObject, public IGuiExtension, public IDockPanelFactory
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OPENSWMM_GUI_EXTENSION_IID FILE "plugin.json")
    Q_INTERFACES(OpenSWMM::Sdk::IGuiExtension)
public:
    /** @brief Describe this example. @return Owning metadata matching plugin.json. */
    ExtensionInfo info() const override
    {
        return {"org.openswmm.runs-example",
                tr("Runs example"),
                tr("Run a model snapshot without prompts and read its output files"),
                "1.0.0",
                "OpenSWMM",
                {},
                "GPL-3.0-or-later",
                {"runs", "example"}};
    }
    /** @brief Discover the run, session and activity services and register the dock.
     * @param[in] host Borrowed host, valid until shutdown.
     * @param[out] error Missing-capability text.
     * @return True when every service is present and the dock is registered. */
    bool initialize(ExtensionHost *host, QString *error) override
    {
        mHost = host;
        mRuns = qobject_cast<IModelRuns *>(host->lifetime());
        mSessions = qobject_cast<ISessionEvents *>(host->lifetime());
        mActivity = qobject_cast<IActivityEvents *>(host->lifetime());
        if (!mRuns || !mSessions || !mActivity) {
            if (error)
                *error = tr("This example needs SDK 1.13 runs, session and activity services.");
            return false;
        }
        setObjectName(info().id);
        return host->ui()->registerDockPanelFactory(this);
    }
    void shutdown() override
    {
        mHost = nullptr;
        mRuns = nullptr;
        mSessions = nullptr;
        mActivity = nullptr;
    }
    QStringList contributions() const override { return {"dock"}; }
    QString id() const override { return "runs"; }
    QString title() const override { return tr("Runs example"); }
    /** @brief Build the dock contents. @param[in] host Borrowed host. @return Owning widget. */
    QWidget *create(ExtensionHost *host) override
    {
        Q_UNUSED(host)
        auto *widget = new QWidget;
        auto *layout = new QVBoxLayout(widget);
        mStatus = new QLabel(tr("Open a model, then run a snapshot of it."), widget);
        mStatus->setObjectName("ext." + info().id + ".runs-status");
        mStatus->setWordWrap(true);
        auto *start = new QPushButton(tr("Run a snapshot without prompts"), widget);
        start->setObjectName("ext." + info().id + ".runs-start");
        connect(start, &QPushButton::clicked, this, &RunsExample::runSnapshot);
        layout->addWidget(mStatus);
        layout->addWidget(start);
        layout->addStretch();
        return widget;
    }

private:
    /** @brief Snapshot the active model and run the snapshot into a folder beside it. */
    void runSnapshot()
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
        request.outputDirectory = input.dir().filePath(input.completeBaseName() + ".runs-example");
        request.label = tr("Runs example");
        request.interactive = false;
        request.attachResults = false;
        const auto id = mRuns->startRun(request, &error);
        mStatus->setProperty("runId", id);
        if (id.isNull()) {
            mStatus->setProperty("runState", "refused");
            show(tr("Run refused: %1").arg(error));
            return;
        }
        mStatus->setProperty("runState", "running");
        show(tr("Running %1 …").arg(input.fileName()));
        // Subscribed right after acceptance: the finished event is delivered later, queued.
        auto *observer = new QObject(this);
        mActivity->observeActivity(observer, {{ActivityEventKind::OperationFinished}, id, {}},
                                   [this, observer, id](const ActivityEvent &event) {
                                       observer->deleteLater();
                                       finished(id, event.process.phase);
                                   });
    }
    /** @brief Read the files of a finished attempt.
     * @param[in] id Attempt UUID.
     * @param[in] phase Terminal phase. */
    void finished(const QUuid &id, ProcessPhase phase)
    {
        if (!mStatus || !mRuns)
            return;
        const auto files = mRuns->runArtifacts(id);
        const auto written = [](const QString &file) {
            return !file.isEmpty() && QFileInfo(file).size() > 0;
        };
        const char *state = phase == ProcessPhase::Succeeded   ? "succeeded"
                            : phase == ProcessPhase::Cancelled ? "cancelled"
                                                               : "failed";
        mStatus->setProperty("runState", state);
        mStatus->setProperty("artifactsComplete", files.complete);
        mStatus->setProperty("filesWritten",
                             written(files.reportPath) && written(files.outputPath));
        mStatus->setProperty("reportPath", files.reportPath);
        mStatus->setProperty("outputPath", files.outputPath);
        show(tr("Run %1. Report: %2. Output: %3").arg(state, files.reportPath, files.outputPath));
    }
    /** @brief Show a status line. @param[in] text Message. */
    void show(const QString &text)
    {
        if (mStatus)
            mStatus->setText(text);
    }

    ExtensionHost *mHost = nullptr;
    IModelRuns *mRuns = nullptr;
    ISessionEvents *mSessions = nullptr;
    IActivityEvents *mActivity = nullptr;
    QPointer<QLabel> mStatus;
};

#include "extension.moc"
