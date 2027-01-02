/**
 * @file guiextensionhost.h
 * @brief Private per-extension implementation of the public SDK host.
 * @details The host scopes contribution identities and settings, owns UI cleanup and worker lifetime, and adapts application-provided bridges. It has no dependency on concrete model classes.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "sdk/ExtensionHost.hpp"
#include "sdk/IModelEvents.hpp"
#include "sdk/ISessionEvents.hpp"
#include "sdk/IViewEvents.hpp"
#include "sdk/IViewControls.hpp"
#include "sdk/IActivityEvents.hpp"
#include "sdk/IActivityControls.hpp"
#include "sdk/ITimeSeriesLayers.hpp"
#include "sdk/IProgress.hpp"
#include "sdk/IPreviewLayers.hpp"
#include "sdk/IToolbox.hpp"
#include "sdk/ISharedRibbon.hpp"
#include "sdk/IToolRuns.hpp"
#include "sdk/IToolPreviews.hpp"
#include "sdk/IModelRainfall.hpp"
#include "sdk/IModelRuns.hpp"
#include "sdk/IResultsAttachment.hpp"
#include "sdk/IResultsReader.hpp"
#include "sdk/IRunParticipants.hpp"
#include "sdk/IProcessNetworkSettings.hpp"
#include "sdk/IAgentTools.hpp"
#include "sdk/IAiConnections.hpp"
#include "sdk/IModelFiles.hpp"
#include "sdk/IObjectProperties.hpp"
#include "sdk/IStatusBarItems.hpp"
#include "sdk/IScenarioService.hpp"
#include "sdk/IModelInstance.hpp"
#include "sdk/IProject.hpp"
#include <QHash>
#include <QJsonArray>
#include <QMainWindow>
#include <QMdiArea>
#include <QPointer>
#include <QSettings>
#include <QThreadPool>
#include <memory>
#include <vector>

class QDockWidget;
class QLabel;
class QMessageBox;
class QPlainTextEdit;

namespace openswmmvis
{
class ExtensionNetwork;
class AiCall;
class AiConnections;
class AgentToolRegistry;
class ExtensionStateRegistry;
class ExtensionActivityUi;
class ExtensionToolbox;
class ExtensionToolRuns;
/** @brief Application callbacks keeping the generic host independent of concrete GUI registries. */
struct ExtensionUiBridge {
    /** @brief Mount a qualified tab using the extension's registered local QAction map. */
    std::function<bool(const OpenSWMM::Sdk::RibbonTabSpec &,
                       const QHash<QString, QPointer<QAction>> &)>
        addTab;
    /** @brief Remove a qualified tab and destroy its toolbar widgets. */
    std::function<void(const QString &)> removeTab;
    /** @brief Mount one owner's action groups on an explicitly shared tab. */
    std::function<bool(const OpenSWMM::Sdk::SharedRibbonTabSpec &,
                       const QHash<QString, QPointer<QAction>> &, QString *)> addSharedTab;
    /** @brief Remove only the calling host's local shared contribution. */
    std::function<void(const QString &)> removeSharedTab;
    /** @brief Publish a qualified command to the application command registry. */
    std::function<void(const QString &, QAction *)> addAction;
    /** @brief Forget a qualified command while leaving its QAction ownership unchanged. */
    std::function<void(const QString &)> removeAction;
    /** @brief The tab icon of an extension document whose view sets no window icon. */
    std::function<QIcon()> documentIcon;
    std::function<QList<QVariantMap>()> runs; ///< Snapshot normal Simulation Status rows.
    std::function<int(OpenSWMM::Sdk::IModelInstance *, QString *)>
        startRun;                       ///< Run through the application controller.
    std::function<void(int)> cancelRun; ///< Cancel one active normal/legacy run.
    std::function<QUuid(const QUuid &, quint64, QString *)>
        startRunAttempt; ///< Start one exact model generation through the native controller.
    std::function<bool(const QUuid &, QString *)>
        cancelRunAttempt; ///< Cancel only the current matching native attempt UUID.
    std::function<QUuid(const OpenSWMM::Sdk::RunRequest &, QString *)>
        startModelRun; ///< Start one exact model generation with IModelRuns options.
    std::function<OpenSWMM::Sdk::RunArtifacts(const QUuid &)>
        runArtifacts; ///< Copy the files recorded for one accepted attempt of this window.
    std::function<std::unique_ptr<OpenSWMM::Sdk::IResultsCursor>(const QString &, QString *)>
        openResults; ///< Open a results cursor; callable on any thread.
    std::function<bool(const QString &, const QUuid &, OpenSWMM::Sdk::IRunParticipant *, QObject *,
                       double, QString *)>
        registerRunParticipant; ///< Register an extension's participant in a session's runs.
    std::function<void(const QUuid &, OpenSWMM::Sdk::IRunParticipant *)>
        unregisterRunParticipant; ///< End one participant registration.
    std::function<QUuid(const QUuid &, quint64, const QString &, QString *)>
        attachResults; ///< Attach a saved results file to an exact model generation's map.
    std::function<bool(const QString &, QString *)>
        openModelFile; ///< Open a model or project file as File > Open does.
    std::function<OpenSWMM::Sdk::ScenarioState(const QUuid &)>
        scenarioState; ///< Copy an open model's scenario state.
    std::function<bool(const QUuid &, const QString &, const QString &,
                       std::function<void(const OpenSWMM::Sdk::ScenarioResult &)>, QString *)>
        createScenario; ///< Start a scenario where a Ready model's working copy is; make it current.
    std::function<bool(const QUuid &, const QString &,
                       std::function<void(const OpenSWMM::Sdk::ScenarioResult &)>, QString *)>
        commitScenario; ///< Save a Ready model and commit it with a whole message.
    std::function<QList<QVariantMap>(OpenSWMM::Sdk::IModelInstance *, const QString &)>
        plotVariables; ///< Active-result descriptor catalog.
    std::function<bool(OpenSWMM::Sdk::IModelInstance *, const QString &, const QString &,
                       const QString &)>
        timeSeries; ///< Open a standard series panel.
    std::function<bool(OpenSWMM::Sdk::IModelInstance *, const QStringList &)>
        profile;                                     ///< Open a standard named-node profile.
    std::function<QStringList()> dialogIds;          ///< Discover built-in dialog action IDs.
    std::function<bool(const QString &)> openDialog; ///< Trigger a known enabled dialog action.
    std::function<QAction *(const QString &)> dialogAction; ///< Resolve approved dialog action metadata.
    std::function<QMetaObject::Connection(QObject *, std::function<void()>)>
        watchDialogActions; ///< Observe native approved-command catalog registration changes.
    std::function<void(const QUuid &, const QString &, double, const QString &)>
        progressChanged; ///< Publish one operation with a plugin-qualified title; negative is busy.
    std::function<void(const QUuid &)>
        progressFinished; ///< Remove exactly one native progress operation, including at shutdown.
    std::function<void(const QString &, const QString &)>
        logMessage; ///< Append severity and already plugin-prefixed text to native timestamped Logs.
    AiConnections *ai = nullptr; ///< The user's AI provider connections, borrowed; may be absent.
};

/** Per-extension facade: ownership and IDs cannot cross another extension's namespace. */
class GuiExtensionHost final : public QObject,
                               public OpenSWMM::Sdk::ExtensionHost,
                               public OpenSWMM::Sdk::IUiHost,
                               public OpenSWMM::Sdk::ISettings,
                               public OpenSWMM::Sdk::IConsole,
                               public OpenSWMM::Sdk::IRunRegistry,
                               public OpenSWMM::Sdk::IPlotService,
                               public OpenSWMM::Sdk::IDialogs,
                               public OpenSWMM::Sdk::IModelEvents,
                               public OpenSWMM::Sdk::ISessionEvents,
                               public OpenSWMM::Sdk::IViewEvents,
                               public OpenSWMM::Sdk::IViewControls,
                               public OpenSWMM::Sdk::IActivityEvents,
                               public OpenSWMM::Sdk::IActivityControls,
                               public OpenSWMM::Sdk::ITimeSeriesLayers,
                               public OpenSWMM::Sdk::IProgress,
                               public OpenSWMM::Sdk::IPreviewLayers,
                               public OpenSWMM::Sdk::IToolbox,
                               public OpenSWMM::Sdk::IToolRuns,
                               public OpenSWMM::Sdk::IToolPreviews,
                               public OpenSWMM::Sdk::ISharedRibbon,
                               public OpenSWMM::Sdk::IModelRainfall,
                               public OpenSWMM::Sdk::IModelRuns,
                               public OpenSWMM::Sdk::IResultsReader,
                               public OpenSWMM::Sdk::IRunParticipants,
                               public OpenSWMM::Sdk::IResultsAttachment,
                               public OpenSWMM::Sdk::IProcessNetworkSettings,
                               public OpenSWMM::Sdk::IModelFiles,
                               public OpenSWMM::Sdk::IStatusBarItems,
                               public OpenSWMM::Sdk::IScenarioService,
                               public OpenSWMM::Sdk::IAiConnections,
                               public OpenSWMM::Sdk::IAgentTools,
                               public OpenSWMM::Sdk::IObjectProperties
{
    Q_OBJECT
    Q_INTERFACES(OpenSWMM::Sdk::IModelEvents OpenSWMM::Sdk::ISessionEvents OpenSWMM::Sdk::IViewEvents OpenSWMM::Sdk::IViewControls OpenSWMM::Sdk::IActivityEvents OpenSWMM::Sdk::IActivityControls OpenSWMM::Sdk::ITimeSeriesLayers OpenSWMM::Sdk::IProgress OpenSWMM::Sdk::IPreviewLayers OpenSWMM::Sdk::IToolbox OpenSWMM::Sdk::IToolRuns OpenSWMM::Sdk::IToolPreviews OpenSWMM::Sdk::ISharedRibbon OpenSWMM::Sdk::IModelRainfall OpenSWMM::Sdk::IModelRuns OpenSWMM::Sdk::IResultsReader OpenSWMM::Sdk::IRunParticipants OpenSWMM::Sdk::IResultsAttachment OpenSWMM::Sdk::IProcessNetworkSettings OpenSWMM::Sdk::IModelFiles OpenSWMM::Sdk::IStatusBarItems OpenSWMM::Sdk::IScenarioService OpenSWMM::Sdk::IAiConnections OpenSWMM::Sdk::IAgentTools OpenSWMM::Sdk::IObjectProperties)
public:
    /** @brief Construct one extension's namespaced implementation of host services.
     * @param[in] id Validated extension identity.
     * @param[in] manifest Host build compatibility identity.
     * @param[in] window Borrowed main window, kept alive through host shutdown.
     * @param[in] mdi Borrowed MDI area for extension document widgets.
     * @param[in] bridge Application action/ribbon callbacks; values captured by ownership.
     * @param[in] settings Required borrowed host settings, outliving this host.
     * @param[in] parent Optional QObject owner; the manager normally owns the host by unique_ptr.
     * @param[in] stateRegistry Borrowed authoritative registry, or null for the application registry. */
    GuiExtensionHost(QString id, OpenSWMM::Sdk::CompatibilityManifest manifest, QMainWindow *window,
                     QMdiArea *mdi, ExtensionUiBridge bridge, QSettings *settings,
                     QObject *parent = nullptr, ExtensionStateRegistry *stateRegistry = nullptr);
    /** @brief Join workers, remove preferences/views/docks/tabs/actions, and release output widgets. */
    ~GuiExtensionHost() override;
    OpenSWMM::Sdk::CompatibilityManifest manifest() const override { return mManifest; }
    QString pluginId() const override { return mId; }
    QObject *lifetime() const override { return const_cast<GuiExtensionHost *>(this); }
    QList<OpenSWMM::Sdk::IProject *> projects() const override;
    OpenSWMM::Sdk::IProject *activeProject() const override;
    QList<OpenSWMM::Sdk::IModelInstance *> instances() const override;
    OpenSWMM::Sdk::IModelInstance *activeInstance() const override;
    OpenSWMM::Sdk::IUiHost *ui() override { return this; }
    OpenSWMM::Sdk::ISettings *settings() override { return this; }
    OpenSWMM::Sdk::IConsole *console() override { return this; }
    /** @copydoc OpenSWMM::Sdk::IProgress::beginProgress */
    QUuid beginProgress(const QString &title, QObject *context) override;
    /** @copydoc OpenSWMM::Sdk::IProgress::updateProgress */
    bool updateProgress(const QUuid &operationId, double fraction, const QString &stage) override;
    /** @copydoc OpenSWMM::Sdk::IProgress::finishProgress */
    bool finishProgress(const QUuid &operationId, OpenSWMM::Sdk::ProgressOutcome outcome,
                        const QString &detail = {}) override;
    /** @copydoc OpenSWMM::Sdk::IToolbox::registerTool */
    bool registerTool(const OpenSWMM::Sdk::ToolSpec &spec, QObject *context,
                      std::function<QWidget *(OpenSWMM::Sdk::ExtensionHost *)> create,
                      QString *error = nullptr) override;
    /** @copydoc OpenSWMM::Sdk::IToolbox::unregisterTool */
    void unregisterTool(const QString &id) override;
    /** @copydoc OpenSWMM::Sdk::IToolbox::openTool */
    bool openTool(const QString &id, QString *error = nullptr) override;
    /** @brief Resolve an own registered launch action for tool validation.
     * @param[in] id Extension-local registered command identity.
     * @return Borrowed registered action, or null when unavailable. */
    QAction *registeredToolAction(const QString &id) const { return mActions.value(id); }
    /** @brief Publish or retire a tool dock in the existing activity observation service.
     * @param[in] id Extension-local tool dock identity.
     * @param[in] dock Borrowed live dock, or null to retire its activity registration. */
    void trackToolDock(const QString &id, QDockWidget *dock);
    /** @copydoc OpenSWMM::Sdk::IToolRuns::beginToolRun */
    QUuid beginToolRun(const OpenSWMM::Sdk::ToolRunRequest &request, QObject *context,
                       std::function<void()> cancel = {}) override;
    /** @copydoc OpenSWMM::Sdk::IToolRuns::updateToolRun */
    bool updateToolRun(const QUuid &id, double fraction, const QString &stage) override;
    /** @copydoc OpenSWMM::Sdk::IToolRuns::appendToolMessage */
    bool appendToolMessage(const QUuid &id, const QString &level, const QString &text) override;
    /** @copydoc OpenSWMM::Sdk::IToolRuns::addToolResult */
    bool addToolResult(const QUuid &id, const OpenSWMM::Sdk::ToolResult &result) override;
    /** @copydoc OpenSWMM::Sdk::IToolRuns::finishToolRun */
    bool finishToolRun(const QUuid &id, OpenSWMM::Sdk::ToolRunOutcome outcome,
                       const QString &detail = {}) override;
    /** @copydoc OpenSWMM::Sdk::IToolRuns::cancelToolRun */
    bool cancelToolRun(const QUuid &id) override;
    /** @copydoc OpenSWMM::Sdk::IToolRuns::toolRuns */
    QList<OpenSWMM::Sdk::ToolRunState> toolRuns() const override;
    /** @copydoc OpenSWMM::Sdk::IToolRuns::runToolJob */
    OpenSWMM::Sdk::IJob *runToolJob(
        const QUuid &id, const QString &title,
        std::function<void(OpenSWMM::Sdk::IJobContext &)> work,
        std::function<void(bool, const QString &)> finished = {}) override;
    /** @copydoc OpenSWMM::Sdk::IToolRuns::importToolTimeSeries */
    OpenSWMM::Sdk::IJob *importToolTimeSeries(
        const QUuid &id, const OpenSWMM::Sdk::TimeSeriesImportRequest &request, QObject *context,
        std::function<void(const OpenSWMM::Sdk::TimeSeriesImportResult &)> finished,
        QString *error = nullptr) override;
    /** @copydoc OpenSWMM::Sdk::IToolPreviews::showToolPreview */
    bool showToolPreview(const QUuid &sessionId, quint64 loadGeneration, const QString &toolId,
                         const QJsonObject &collection, QString *error = nullptr) override;
    /** @copydoc OpenSWMM::Sdk::IToolPreviews::clearToolPreview */
    void clearToolPreview(const QUuid &sessionId, const QString &toolId) override;
    /** @copydoc OpenSWMM::Sdk::IToolPreviews::toolPreviewLayer */
    QUuid toolPreviewLayer(const QUuid &sessionId, const QString &toolId,
                           QList<qint64> *featureIds = nullptr) const override;
    /** @brief Install native owner/session/tool preview routes during model bridge setup.
     * @param[in] show GUI-thread publisher validating the exact model generation.
     * @param[in] clear GUI-thread cleanup limited to the named tool/session preview.
     * @param[in] lookup Lookup-only resolver of the current native attachment and FIDs. */
    void setToolPreviews(
        std::function<bool(const QUuid &, quint64, const QString &, const QJsonObject &, QString *)> show,
        std::function<void(const QUuid &, const QString &)> clear,
        std::function<QUuid(const QUuid &, const QString &, QList<qint64> *)> lookup);
    /** @copydoc OpenSWMM::Sdk::IModelRuns::startRun */
    QUuid startRun(const OpenSWMM::Sdk::RunRequest &request, QString *error = nullptr) override;
    /** @copydoc OpenSWMM::Sdk::IModelRuns::runArtifacts */
    OpenSWMM::Sdk::RunArtifacts runArtifacts(const QUuid &operationId) const override;
    /** @copydoc OpenSWMM::Sdk::IResultsReader::openResults */
    std::unique_ptr<OpenSWMM::Sdk::IResultsCursor>
    openResults(const QString &path, QString *error = nullptr) const override;
    /** @copydoc OpenSWMM::Sdk::IRunParticipants::registerRunParticipant */
    bool registerRunParticipant(const QUuid &sessionId, OpenSWMM::Sdk::IRunParticipant *participant,
                                QObject *context, double minSimInterval,
                                QString *error = nullptr) override;
    /** @copydoc OpenSWMM::Sdk::IRunParticipants::unregisterRunParticipant */
    void unregisterRunParticipant(const QUuid &sessionId,
                                  OpenSWMM::Sdk::IRunParticipant *participant) override;
    /** @copydoc OpenSWMM::Sdk::IResultsAttachment::attachResults */
    QUuid attachResults(const QUuid &sessionId, quint64 loadGeneration, const QString &path,
                        QString *error = nullptr) override;
    /** @copydoc OpenSWMM::Sdk::IModelFiles::openModelFile */
    bool openModelFile(const QString &path, QString *error = nullptr) override;
    /** @copydoc OpenSWMM::Sdk::IScenarioService::scenarioState */
    OpenSWMM::Sdk::ScenarioState scenarioState(const QUuid &sessionId) const override;
    /** @copydoc OpenSWMM::Sdk::IScenarioService::createScenario */
    bool createScenario(const QUuid &sessionId, quint64 loadGeneration, const QString &name,
                        const QString &description, QObject *context,
                        std::function<void(const OpenSWMM::Sdk::ScenarioResult &)> done,
                        QString *error = nullptr) override;
    /** @copydoc OpenSWMM::Sdk::IScenarioService::commit */
    bool commit(const QUuid &sessionId, quint64 loadGeneration, const QString &summary,
                const QString &details, const QString &tool, QObject *context,
                std::function<void(const OpenSWMM::Sdk::ScenarioResult &)> done,
                QString *error = nullptr) override;
    /** @copydoc OpenSWMM::Sdk::IStatusBarItems::setStatusBarItem */
    QList<OpenSWMM::Sdk::AiConnectionInfo> aiConnections() const override;
    QUuid sendAiRequest(const QString &connectionId, const OpenSWMM::Sdk::AiRequest &request,
                        QObject *context,
                        std::function<void(const OpenSWMM::Sdk::AiDelta &)> delta,
                        std::function<void(const OpenSWMM::Sdk::AiReply &)> finished,
                        QString *error = nullptr) override;
    void cancelAiRequest(const QUuid &requestId) override;
    bool addAgentTool(const OpenSWMM::Sdk::AgentTool &tool, QObject *context, Run run,
                      std::function<void(const QUuid &)> cancel = {},
                      QString *error = nullptr) override;
    void removeAgentTool(const QString &name) override;
    QList<OpenSWMM::Sdk::AgentToolInfo> agentTools() const override;
    QUuid callAgentTool(const QString &extensionId, const QString &name,
                        const QJsonObject &arguments, QObject *context,
                        std::function<void(const OpenSWMM::Sdk::AgentToolResult &)> finished,
                        QString *error = nullptr) override;
    void cancelAgentTool(const QUuid &callId) override;
    QList<OpenSWMM::Sdk::ObjectProperty> objectProperties(const QUuid &sessionId,
                                                          const QString &category,
                                                          const QString &name) const override;
    /** @brief Install the native property reader.
     * @param[in] read GUI-thread callback that checks the model and the object. */
    void setObjectPropertyReader(
        std::function<QList<OpenSWMM::Sdk::ObjectProperty>(const QUuid &, const QString &,
                                                           const QString &)> read)
    { mObjectProperties = std::move(read); }
    bool setStatusBarItem(const QString &id, const QString &text,
                          const QString &toolTip = {}) override;
    /** @copydoc OpenSWMM::Sdk::IStatusBarItems::removeStatusBarItem */
    bool removeStatusBarItem(const QString &id) override;
    /** @copydoc OpenSWMM::Sdk::IModelRainfall::modelRainfall */
    bool modelRainfall(const QUuid &sessionId, quint64 generation,
                       OpenSWMM::Sdk::RainfallModelInfo *info, QString *error = nullptr) const override;
    /** @brief Install the native model rainfall metadata reader.
     * @param[in] read GUI-thread callback validating target, lease, native units and locations. */
    void setRainfallReader(std::function<bool(const QUuid &, quint64,
                           OpenSWMM::Sdk::RainfallModelInfo *, QString *)> read)
    { mRainfallReader = std::move(read); }
    OpenSWMM::Sdk::INetworkPolicy *network() override;
    /** @copydoc OpenSWMM::Sdk::IProcessNetworkSettings::processNetworkSettings */
    OpenSWMM::Sdk::ProcessNetworkSettings processNetworkSettings(const QUrl &url) const override;
    OpenSWMM::Sdk::IRunRegistry *runRegistry() override { return this; }
    OpenSWMM::Sdk::IPlotService *plots() override { return this; }
    OpenSWMM::Sdk::IDialogs *dialogs() override { return this; }
    QList<QVariantMap> runs() const override;
    int start(OpenSWMM::Sdk::IModelInstance *instance, QString *error = nullptr) override;
    void cancel(int id) override;
    QList<QVariantMap> variables(OpenSWMM::Sdk::IModelInstance *instance,
                                 const QString &category) const override;
    bool timeSeries(OpenSWMM::Sdk::IModelInstance *instance, const QString &category,
                    const QString &name, const QString &variableKey) override;
    bool profile(OpenSWMM::Sdk::IModelInstance *instance, const QStringList &nodes) override;
    QStringList ids() const override;
    bool open(const QString &id) override;
    bool isDark() const override;
    QColor themeColor(QPalette::ColorRole role) const override;
    /** @brief Connect a synchronous GUI-thread listener to this extension's scoped event stream.
     * @param[in] context Required GUI-thread QObject lifetime guard, automatically disconnecting on destruction.
     * @param[in] callback Owning receiver of the event name and copied metadata.
     * @return Qt connection for optional early disconnect; invalid for an empty callback, null or
     * off-thread context, off-thread registration, or a stopping host.
     * @note Moving the context to another thread is unsupported and suppresses delivery there.
     * Shutdown suppresses all subsequent delivery. Observer exceptions are logged and isolated. */
    QMetaObject::Connection
    observe(QObject *context,
            std::function<void(const QString &, const QVariantMap &)> callback) override;
    /** @brief Subscribe to typed SDK 1.2 notifications using a frozen optional interface.
     * @param[in] context Required GUI-thread receiver whose destruction disconnects delivery.
     * @param[in] filter Copied event-kind and model-identity filter; empty fields match all.
     * @param[in] callback Synchronous observer receiving a borrowed typed value during the call.
     * @return Disconnectable connection, or invalid for an unavailable context/callback/host.
     * @note Has the same thread, lifetime, exception and shutdown guards as observe().
     * Publication sequence is local to this host and is not a model revision. */
    QMetaObject::Connection
    subscribe(QObject *context, const OpenSWMM::Sdk::EventFilter &filter,
              std::function<void(const OpenSWMM::Sdk::Event &)> callback) override;
    /** @brief Copy live session metadata and its atomic registry watermark.
     * @return Owning snapshot, or empty off the GUI thread/after shutdown. */
    OpenSWMM::Sdk::StateSnapshot stateSnapshot() const override;
    /** @brief Start a guarded native observation import through the installed application bridge.
     * @param[in] request Exact session/generation and completed local asset paths.
     * @param[in] context Required GUI-thread receiver lifetime.
     * @param[in] finished Managed terminal receiver suppressed during shutdown.
     * @param[out] error Immediate refusal detail, cleared on acceptance.
     * @return Borrowed cancellable worker handle, null for an invalid/unavailable request. */
    OpenSWMM::Sdk::IJob *importTimeSeries(
        const OpenSWMM::Sdk::TimeSeriesImportRequest &request, QObject *context,
        std::function<void(const OpenSWMM::Sdk::TimeSeriesImportResult &)> finished,
        QString *error = nullptr) override;
    /** @brief Query bounded native observation-layer metadata for one Ready session.
     * @param[in] sessionId Exact open lifetime; persistent UUIDs are not accepted.
     * @return At most 1000 copied layer descriptors, empty off-thread/after closure. */
    QList<OpenSWMM::Sdk::TimeSeriesLayerInfo> timeSeriesLayers(const QUuid &sessionId) const override;
    /** @brief Install private native dataset routes before extension initialization.
     * @param[in] importer Cancellable application import/controller bridge.
     * @param[in] layers Lookup-only attached collection metadata query. */
    void setTimeSeriesControls(
        std::function<OpenSWMM::Sdk::IJob *(
            const OpenSWMM::Sdk::TimeSeriesImportRequest &, QObject *,
            std::function<void(const OpenSWMM::Sdk::TimeSeriesImportResult &)>, QString *)> importer,
        std::function<QList<OpenSWMM::Sdk::TimeSeriesLayerInfo>(const QUuid &)> layers);
    /** @copydoc OpenSWMM::Sdk::IPreviewLayers::previewLayer */
    QUuid previewLayer(const QUuid &sessionId, QList<qint64> *featureIds = nullptr) const override;
    /** @brief Install the private native preview-layer lookup before extension initialization.
     * @param[in] lookup Session-scoped resolver for this host's own preview facade. */
    void setPreviewLayers(std::function<QUuid(const QUuid &, QList<qint64> *)> lookup);
    /** @brief Install a host-internal publication cancellation hook on a retained job.
     * @param[in] job Borrowed job issued by this host.
     * @param[in] hook Thread-safe callback invoked by IJob::cancel(), including after worker
     * settlement. Use only copied atomic state, never GUI objects. Empty clears the hook.
     * @note GUI-thread registration; this does not alter the frozen worker/activity outcome. */
    void setJobCancellationHook(OpenSWMM::Sdk::IJob *job, std::function<void()> hook);
    /** @brief Report shutdown or wrong-thread access before private bridges read GUI state.
     * @return True outside the host thread or once shutdown begins. */
    bool isStopping() const;
    /** @brief Resolve a ready session without creating a facade or emitting events.
     * @param[in] sessionId Per-open session identity, independent of the saved instance UUID.
     * @return Borrowed live facade, or null for unavailable/unready/retired sessions. */
    OpenSWMM::Sdk::IModelInstance *resolveSession(const QUuid &sessionId) const override;
    /** @brief Observe queued lifecycle/state changes after this registration's watermark.
     * @param[in] context Required GUI-thread lifetime guard.
     * @param[in] filter Copied kind/session selection.
     * @param[in] callback GUI-thread observer; each delivery rechecks session generation/lifetime.
     * @return Disconnectable handle, or invalid for an unavailable context/callback/host. */
    QMetaObject::Connection observeState(
        QObject *context, const OpenSWMM::Sdk::StateEventFilter &filter,
        std::function<void(const OpenSWMM::Sdk::StateEvent &)> callback) override;
    /** @brief Collect plugin state synchronously before an accepted save writes it.
     * @param[in] context Required GUI-thread lifetime guard.
     * @param[in] callback Short non-vetoing collector; must not start writes/runs or nested event loops.
     * @return Disconnectable handle, or invalid for unavailable context/callback/host. */
    QMetaObject::Connection observeBeforeSave(
        QObject *context, std::function<void(const OpenSWMM::Sdk::SaveRequest &)> callback) override;
    /** @brief Copy tracked native view metadata without creating trackers or facades.
     * @param[in] sessionId Per-open model identity.
     * @return Owning state, or a null-session value when unavailable. */
    OpenSWMM::Sdk::ViewSnapshot viewSnapshot(const QUuid &sessionId) const override;
    /** @brief Observe future IViewEvents domain invalidations on the ordered shared dispatcher.
     * @param[in] context Required GUI-thread lifetime guard.
     * @param[in] filter Copied reason/session/attachment filter.
     * @param[in] callback Managed exception-isolated observer.
     * @return Disconnectable handle, or invalid for an unavailable registration. */
    QMetaObject::Connection observeViews(
        QObject *context, const OpenSWMM::Sdk::ViewEventFilter &filter,
        std::function<void(const OpenSWMM::Sdk::ViewEvent &)> callback) override;
    /** @brief Apply a validated view controller command.
     * @param[in] command Owning request targeting a Ready session and current attachment.
     * @param[out] error Optional refusal detail, cleared on success.
     * @return True for an accepted command/no-op. */
    bool executeViewCommand(const OpenSWMM::Sdk::ViewCommand &command,
                             QString *error = nullptr) override;
    /** @brief Copy a bounded sorted page of selected vector FIDs.
     * @param[in] sessionId Ready model lifetime.
     * @param[in] layerSessionId Current runtime attachment UUID.
     * @param[in] offset Nonnegative sorted-result offset.
     * @param[in] limit Positive requested count, capped at 5000.
     * @return Copied selected identities, or empty on invalid/unavailable input. */
    QList<qint64> selectedLayerFeatures(const QUuid &sessionId, const QUuid &layerSessionId,
                                        int offset = 0, int limit = 500) const override;
    /** @brief Copy retained process and scoped UI state without native mutation.
     * @return Owning snapshot, empty on the wrong thread/after host stop. */
    OpenSWMM::Sdk::ActivitySnapshot activitySnapshot() const override;
    /** @brief Subscribe to future scoped activity metadata on the shared ordered dispatcher.
     * @param[in] context Required GUI-thread receiver lifetime.
     * @param[in] filter Copied reason/attempt/session filter.
     * @param[in] callback Short managed exception-isolated observer.
     * @return Disconnectable handle, invalid for unavailable registration. */
    QMetaObject::Connection observeActivity(
        QObject *context, const OpenSWMM::Sdk::ActivityEventFilter &filter,
        std::function<void(const OpenSWMM::Sdk::ActivityEvent &)> callback) override;
    /** @brief Start an exact Ready model generation via the native run controller.
     * @param[in] sessionId Per-open native model identity.
     * @param[in] loadGeneration Exact accepted model generation.
     * @param[out] error Optional refusal detail.
     * @return Accepted attempt UUID, null if refused before acceptance. */
    QUuid startRunAttempt(const QUuid &sessionId, quint64 loadGeneration,
                          QString *error = nullptr) override;
    /** @brief Resolve an own retained IJob handle without dereferencing foreign pointers.
     * @param[in] job Borrowed handle from this host's runJob().
     * @return Unique job UUID, or null. */
    QUuid jobOperationId(OpenSWMM::Sdk::IJob *job) const override;
    /** @brief Cancel an exact shared run or this host's own worker.
     * @param[in] operationId Unique retained attempt.
     * @param[out] error Optional refusal detail.
     * @return True for accepted/idempotent active cancellation. */
    bool cancelOperation(const QUuid &operationId, QString *error = nullptr) override;
    /** @brief Validate current runtime UI identities and use scoped native routes.
     * @param[in] command Copied window/target/action request.
     * @param[out] error Optional refusal detail.
     * @return True for accepted/no-op, false when stale/foreign/unavailable. */
    bool executeActivityUiCommand(const OpenSWMM::Sdk::UiActivityCommand &command,
                                   QString *error = nullptr) override;
    /** @brief Read the stable per-host lifetime used for private activity scope.
     * @return Runtime owner UUID, independent of the configured plugin ID. */
    QUuid activityOwnerId() const { return mActivityOwnerId; }
    /** @brief Read the main-window lifetime established at host construction.
     * @return Runtime window UUID, null without a main window. */
    QUuid activityWindowId() const { return mActivityWindowId; }
    /** @brief Start one worker, retaining its handle and progress UI until host cleanup.
     * @param[in] title User-visible stage caption and durable operation-marker description.
     * @param[in] work Worker-only operation; it must cooperate with cancellation.
     * @param[in] finished Optional GUI-thread receiver of worker status and exception text.
     * @return Borrowed job handle, or null if the host is stopping or work is empty. */
    OpenSWMM::Sdk::IJob *runJob(const QString &title,
                                std::function<void(OpenSWMM::Sdk::IJobContext &)> work,
                                std::function<void(bool, const QString &)> finished = {}) override;
    void prepareShutdown() override;
    QVariant value(const QString &key, const QVariant &fallback = {}) const override;
    void setValue(const QString &key, const QVariant &value) override;
    void remove(const QString &key) override;
    QStringList keys() const override;
    void append(const QString &level, const QString &text) override;
    void clear() override;
    void appendLocation(const QString &level, const QString &text, const QString &path,
                        int line) override;
    /** @brief Register a guarded source-location callback for this output channel.
     * @param[in] context Borrowed GUI-thread receiver lifetime; null disables navigation.
     * @param[in] handler Owning callback receiving the source path and one-based line. */
    void setLocationHandler(QObject *context,
                            std::function<void(const QString &, int)> handler) override;
    bool registerAction(const QString &id, QAction *action) override;
    void unregisterAction(const QString &id) override;
    /** @copydoc OpenSWMM::Sdk::ISharedRibbon::registerSharedRibbonTab */
    bool registerSharedRibbonTab(const OpenSWMM::Sdk::SharedRibbonTabSpec &spec,
                                  QString *error = nullptr) override;
    /** @copydoc OpenSWMM::Sdk::ISharedRibbon::unregisterSharedRibbonTab */
    void unregisterSharedRibbonTab(const QString &id) override;
    bool registerRibbonTab(const OpenSWMM::Sdk::RibbonTabSpec &tab) override;
    void unregisterRibbonTab(const QString &id) override;
    bool registerDockPanelFactory(OpenSWMM::Sdk::IDockPanelFactory *factory) override;
    void unregisterDockPanelFactory(const QString &id) override;
    bool registerDocumentViewFactory(OpenSWMM::Sdk::IDocumentViewFactory *factory) override;
    void unregisterDocumentViewFactory(const QString &kind) override;
    QWidget *openDocumentView(const QString &kind,
                              OpenSWMM::Sdk::IModelInstance *instance) override;
    bool registerPreferencesPage(OpenSWMM::Sdk::IPreferencesPageFactory *factory) override;
    void unregisterPreferencesPage(const QString &id) override;
    void showDock(const QString &id) override;
    void statusMessage(const QString &text, int milliseconds = 5000) override;
    void message(const QString &title, const QString &text) override;
    void postToMainThread(std::function<void()> callback) override;
    QWidget *mainWindow() const override { return mWindow; }
    /** @brief Install GUI-thread model enumeration adapters before initialize() runs.
     * @param[in] projects Owning callback returning borrowed guarded project facades.
     * @param[in] active Owning callback resolving the active model facade, or null. */
    void setModelAccess(std::function<QList<OpenSWMM::Sdk::IProject *>()> projects,
                        std::function<OpenSWMM::Sdk::IModelInstance *()> active);
    /** @brief Install a lookup-only per-session facade resolver during host setup.
     * @param[in] resolver Borrowed-facade lookup, confined to the GUI thread. */
    void setSessionResolver(
        std::function<OpenSWMM::Sdk::IModelInstance *(const QUuid &)> resolver);
    /** @brief Access the application registry used by this host's private model bridge.
     * @return Borrowed registry, or null during application teardown. */
    ExtensionStateRegistry *stateRegistry() const;
    /** @brief Install private native view-controller routes during host setup.
     * @param[in] execute Validated native command callback.
     * @param[in] selection Lookup-only paged vector-selection callback. */
    void setViewControls(
        std::function<bool(const OpenSWMM::Sdk::ViewCommand &, QString *)> execute,
        std::function<QList<qint64>(const QUuid &, const QUuid &, int, int)> selection);
    /** @brief Deliver an owning metadata notification to extension observers.
     * @param[in] event SDK event name.
     * @param[in] data Copied metadata; model events contain a persistent id.
     * @note GUI-thread publication only; off-thread calls and calls after shutdown begins are ignored. */
    void notify(const QString &event, const QVariantMap &data = {});
    /** @brief Restore this plugin's known views and retain unavailable kinds as pending.
     * @param[in] instance Borrowed stable model facade.
     * @param[in] views Saved project view entries from every extension; foreign prefixes are ignored. */
    void restoreViews(OpenSWMM::Sdk::IModelInstance *instance, const QJsonArray &views);
    /** @brief Capture live and pending view state for one model.
     * @param[in] instance Borrowed model facade whose views should be saved.
     * @return Owning JSON entries containing fully qualified kind and factory state. */
    QJsonArray saveViews(OpenSWMM::Sdk::IModelInstance *instance) const;
signals:
    /** @brief Release model contributions before the loader calls plugin shutdown. */
    void aboutToShutdown();
    /** @brief Notify observers on the GUI thread.
     * @param[in] event SDK event name.
     * @param[in] data Owning metadata map. */
    void eventOccurred(const QString &event, const QVariantMap &data);
    /** @brief Publish one canonical typed notification before its legacy projection.
     * @param[in] event Owning domain value with per-host publication sequence.
     * @note Private implementation signal; plugins discover IModelEvents instead. */
    void typedEventOccurred(const OpenSWMM::Sdk::Event &event);

protected:
    /** @brief Publish theme changes and activate output source locations.
     * @param[in] object Watched window or output viewport.
     * @param[in] event Borrowed Qt event; located output double-clicks invoke the guarded handler.
     * @return True for a handled output location; otherwise QObject's event-filter result. */
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    struct Job;
    /** @brief Check a scenario call's target: the GUI thread, a Ready and current generation
     * that is not saving. @param[out] error Refusal text. @return True when it may go on. */
    bool readyForScenarios(const QUuid &sessionId, quint64 loadGeneration, QString *error) const;
    /** @brief GUI-thread state for one owned shared-progress operation. */
    struct ProgressOperation {
        QPointer<QObject> context; ///< Required owner lifetime, never dereferenced off-thread.
        QMetaObject::Connection destroyed; ///< Auto-release registration, removed at settlement.
        QDateTime startedAt; ///< UTC acceptance time for timing metadata in progress logs.
        QString title; ///< Local title; native bridge receives plugin-qualified text.
        QString stage; ///< Latest stage, compared to coalesce repeated log messages.
        double fraction = -1.; ///< Normalized progress, negative for indeterminate.
        quint64 revision = 0; ///< Reentrancy fence for synchronous native publication.
    };
    /** @brief Begin progress with an already allocated identity, also used by retained jobs.
     * @param[in] title Nonempty local caption.
     * @param[in] context Required GUI-thread lifetime guard.
     * @param[in] operationId Unique identity reserved before synchronous native publication.
     * @return Identity while still owned, null if validation/publication released it. */
    QUuid beginProgressOperation(const QString &title, QObject *context, const QUuid &operationId);
    /** @brief Release an operation before native/log callbacks, including context destruction.
     * @param[in] operationId Owned active UUID.
     * @param[in] outcome Terminal log classification.
     * @param[in] detail Optional literal terminal explanation.
     * @param[in] writeLog False for silent host shutdown cleanup.
     * @return True only when an owned operation was removed. */
    bool releaseProgress(const QUuid &operationId, OpenSWMM::Sdk::ProgressOutcome outcome,
                         const QString &detail, bool writeLog);
    struct View {
        QString kind;
        OpenSWMM::Sdk::IModelInstance *instance;
        QPointer<QWidget> widget;
    };
    QString qualified(const QString &id) const;
    QString settingsKey(const QString &key) const;
    void checkThread() const;
    QString mId;
    OpenSWMM::Sdk::CompatibilityManifest mManifest;
    QPointer<QMainWindow> mWindow;
    QPointer<QMdiArea> mMdi;
    QSettings *mSettings;
    ExtensionUiBridge mBridge;
    QHash<QString, QPointer<QAction>> mActions;
    QStringList mTabs;
    QHash<QString, OpenSWMM::Sdk::SharedRibbonTabSpec> mSharedTabs; ///< Own shared contributions only.
    QHash<QString, QUuid> mSharedTabRegistrations; ///< Fence native assembly against replacement.
    /** @brief Retire own contributions referencing a removed action.
     * @param[in] id Extension-local registered action identity. */
    void removeSharedTabsForAction(const QString &id);
    QHash<QString, QPointer<QDockWidget>> mDocks;
    QHash<QString, QPointer<QLabel>> mStatusItems; ///< Own status bar items by local id.
    QHash<QString, OpenSWMM::Sdk::IDocumentViewFactory *> mFactories;
    QList<View> mViews;
    QHash<OpenSWMM::Sdk::IModelInstance *, QJsonArray> mPending;
    QPointer<QDockWidget> mOutput;
    QPointer<QPlainTextEdit> mText;
    QPointer<QObject> mLocationContext;
    std::function<void(const QString &, int)> mLocationHandler;
    QThreadPool mPool;
    ExtensionNetwork *mNetwork = nullptr;
    QPointer<AiConnections> mAi;                  ///< The user's connections, if any are offered.
    /** @brief One unfinished AI request. */
    struct AiRequestState
    {
        QString connectionId;
        QPointer<AiCall> call;       ///< Null while the user is being asked.
        std::function<void()> begin; ///< Sends it, once allowed.
        std::function<void(const OpenSWMM::Sdk::AiReply &)> answer; ///< Ends it.
    };
    QHash<QUuid, AiRequestState> mAiCalls;          ///< Own unfinished requests.
    QHash<QString, QPointer<QMessageBox>> mAiAsked; ///< Open questions, by connection id.
    void askForAi(const QString &connectionId);     ///< Ask whether this extension may use it.
    void answerAi(const QString &connectionId, bool allowed); ///< Settle the requests waiting.
    void forgetAi(const QUuid &requestId); ///< Drop a request and a question nobody waits for.
    std::vector<std::unique_ptr<Job>> mJobs;
    QHash<QUuid, ProgressOperation> mProgress; ///< Per-host UUID ownership; finished IDs are erased.
    std::unique_ptr<ExtensionToolbox> mToolbox; ///< Own lazy tool contributions.
    std::unique_ptr<ExtensionToolRuns> mToolRuns; ///< Run controller with window-owned history.
    std::function<bool(const QUuid &, quint64, const QString &, const QJsonObject &, QString *)> mShowToolPreview;
    std::function<void(const QUuid &, const QString &)> mClearToolPreview;
    std::function<QUuid(const QUuid &, const QString &, QList<qint64> *)> mToolPreviewLayer;
    std::function<bool(const QUuid &, quint64, OpenSWMM::Sdk::RainfallModelInfo *, QString *)>
        mRainfallReader; ///< Installed native read path; never used after host shutdown.
    std::function<QList<OpenSWMM::Sdk::ObjectProperty>(const QUuid &, const QString &,
                                                       const QString &)>
        mObjectProperties; ///< Installed native property reader.
    QPointer<AgentToolRegistry> mAgentTools; ///< The window's tools; none without a window.
    QString caption() const; ///< This extension's name for the user.
    bool mStopping = false;
    /// This extension's run participant registrations, ended when it stops.
    QList<QPair<QUuid, OpenSWMM::Sdk::IRunParticipant *>> mRunParticipants;
    QUuid mActivityOwnerId = QUuid::createUuid(); ///< Unique per-host private activity scope.
    QUuid mActivityWindowId; ///< Established main-window lifetime.
    std::unique_ptr<ExtensionActivityUi> mActivityUi; ///< Native scoped UI observation/controller bridge.
    quint64 mEventSequence = 0; ///< Per-host typed publication identity, not state revision.
    QPointer<ExtensionStateRegistry> mStateRegistry; ///< Shared authoritative lifecycle source.
    QList<QMetaObject::Connection> mStateConnections; ///< Session callbacks, cleared at shutdown.
    std::function<OpenSWMM::Sdk::IModelInstance *(const QUuid &)> mSessionResolver;
    std::function<bool(const OpenSWMM::Sdk::ViewCommand &, QString *)> mViewCommand;
    std::function<QList<qint64>(const QUuid &, const QUuid &, int, int)> mViewSelection;
    std::function<OpenSWMM::Sdk::IJob *(
        const OpenSWMM::Sdk::TimeSeriesImportRequest &, QObject *,
        std::function<void(const OpenSWMM::Sdk::TimeSeriesImportResult &)>, QString *)> mTimeSeriesImport;
    std::function<QList<OpenSWMM::Sdk::TimeSeriesLayerInfo>(const QUuid &)> mTimeSeriesLayers;
    std::function<QUuid(const QUuid &, QList<qint64> *)> mPreviewLayer;
    std::function<QList<OpenSWMM::Sdk::IProject *>()> mProjects;
    std::function<OpenSWMM::Sdk::IModelInstance *()> mActive;
    /** @brief Request one own job cancellation without relying on title or public handle layout.
     * @param[in] operationId Unique own worker UUID.
     * @param[out] error Optional refusal detail.
     * @return True for accepted active cancellation, false after settlement/when unknown. */
    bool cancelOwnJobOperation(const QUuid &operationId, QString *error);
};
}
