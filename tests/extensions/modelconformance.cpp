/**
 * @file modelconformance.cpp
 * @brief Installed-interface conformance checks inside the real running GUI.
 * @details Uses only public SDK and engine headers. A dedicated fixture directory receives
 * snapshots and a JSON report. No user model or normal application preferences are modified.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include <sdk/IGuiExtension.hpp>
#include <sdk/ExtensionHost.hpp>
#include <sdk/IProject.hpp>
#include <sdk/IModelEvents.hpp>
#include <sdk/ISessionEvents.hpp>
#include <sdk/IViewEvents.hpp>
#include <sdk/IActivityEvents.hpp>
#include <sdk/IActivityControls.hpp>
#include <sdk/IModelRuns.hpp>
#include <sdk/IResultsAttachment.hpp>
#include <sdk/IResultsReader.hpp>
#include <sdk/IRunParticipants.hpp>
#include <sdk/IModelFiles.hpp>
#include <sdk/IObjectProperties.hpp>
#include <sdk/IViewControls.hpp>
#include "../ai/standinserver.h"
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#if __has_include(<openswmm/engine/openswmm_abi_tag.h>)
#include <openswmm/engine/openswmm_abi_tag.h>
#endif
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QJsonArray>
#include <QTimer>
#include <QElapsedTimer>
#include <QThread>
#include <QAction>
#include <QComboBox>
#include <QTableView>
#include <QPushButton>
#include <QMessageBox>
#include <QDialog>
#include <QApplication>
#include <QPointer>
#include <QSet>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSettings>
#include <QDebug>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QAbstractItemModel>
#include <QHash>
#include <QRegularExpression>
#include <QPluginLoader>
#include <QLibrary>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <stdexcept>
#if defined(Q_OS_MACOS)
#include <mach-o/dyld.h>
#elif defined(Q_OS_LINUX)
#include <link.h>
#endif

using namespace OpenSWMM::Sdk;

/** @brief Count loaded engine images (file names starting "libopenswmm.engine.").
 * @return Image count, or -1 where this check is not implemented (Windows). */
static int engineImageCount()
{
    int count = 0;
#if defined(Q_OS_MACOS)
    for (uint32_t i = 0; i < _dyld_image_count(); ++i)
        if (QFileInfo(QString::fromUtf8(_dyld_get_image_name(i)))
                .fileName()
                .startsWith("libopenswmm.engine."))
            ++count;
#elif defined(Q_OS_LINUX)
    dl_iterate_phdr(
        [](dl_phdr_info *info, size_t, void *data) {
            if (info->dlpi_name && QFileInfo(QString::fromUtf8(info->dlpi_name))
                                       .fileName()
                                       .startsWith("libopenswmm.engine."))
                ++*static_cast<int *>(data);
            return 0;
        },
        &count);
#else
    count = -1;
#endif
    return count;
}

/** @brief Record delivered SDK notifications alongside actual Qt model mutations. */
struct EventConformance {
    int runNotices = 0;      ///< Number of runsChanged callbacks received by the extension.
    int beforeInsertion = 0; ///< Notification count immediately before a status row insertion.
    int insertions = 0; ///< Actual insertions observed through the standard Qt model interface.
    bool insertionsNotified = true; ///< Every completed insertion published an SDK notification.
    int viewportNotices = 0;     ///< Number of viewportChanged callbacks received by the extension.
    bool typedAvailable = false; ///< The real application exposes the optional typed service.
    int typedViewportNotices = 0; ///< Typed viewport observations paired with legacy callbacks.
    int discoveries = 0; ///< Legacy facade-discovery notices, used to detect impure getters.
    ISessionEvents *stateSource = nullptr; ///< Borrowed optional capability owned by this host.
    quint64 watermark = 0;    ///< Initial subscribe-before-snapshot cutoff; never advanced later.
    quint64 lastSequence = 0; ///< Last accepted transition, used to check global ordering.
    bool ordered = true;      ///< Every accepted transition follows the previous sequence.
    QList<StateEvent> states; ///< Owning transition copies, including historical terminal saves.
    QList<SaveRequest> beforeSaves; ///< Synchronous collection requests, copied without mutation.
    QHash<QUuid, ModelSessionState> ready; ///< Metadata captured at each ModelReady observation.
    QHash<QUuid, QString> readyMarkers; ///< Restored extension state queried immediately at Ready.
    QUuid primarySession;   ///< Open lifetime of model.inp, independent of its persistent UUID.
    QUuid survivingSession; ///< Other open lifetime in the optional duplicate-UUID fixture.
    QString recoveryPath;   ///< Final returned recovery destination for terminal-event assertions.
    IViewEvents *viewSource = nullptr; ///< Borrowed pure metadata/observation capability.
    IViewControls *controls = nullptr;  ///< Borrowed validated view controller capability.
    QList<ViewEvent> views;               ///< Copied detailed observations, never native objects.
    quint64 lastViewSequence = 0;         ///< Latest accepted detailed observation publication.
    bool viewOrdered = true;  ///< Detailed callbacks retain their shared publication order.
    QUuid boundaryAttachment; ///< Current runtime identity of the fixture polygon layer.
    QUuid commandOrigin;      ///< Token used by deliberate synchronous layer/result commands.
    QString boundaryLayerId;  ///< Native persisted polygon ID for public geometry queries only.
    qint64 finalResultsIndex = -1; ///< Last requested 1D frame, expected to be published later.
    QHash<QUuid, qint64>
        publishedCursors; ///< Fresh cursor metadata observed from delivered time events.
    IActivityEvents *activitySource = nullptr; ///< Borrowed authoritative retained activity source.
    IActivityControls *activityControls = nullptr; ///< Borrowed exact-identity native controls.
    quint64 activityWatermark = 0;    ///< Initial subscribe-before-snapshot cutoff, never advanced.
    quint64 lastActivitySequence = 0; ///< Last delivered activity publication after the cutoff.
    bool activityOrdered = true;      ///< Accepted activity publications have increasing sequences.
    QList<ActivityEvent> activities;  ///< Captured history survives metadata and model retirement.
    QUuid firstRunAttempt, secondRunAttempt; ///< Real sequential native attempts sharing one row.
    ProcessState firstRunState; ///< First terminal copy retained after replacement/closure.
};

/** @brief Public-SDK provider used to verify shared derived values across real engine edits. */
class DerivedModelAttributes final : public QObject, public IComputedAttributeProvider
{
public:
    explicit DerivedModelAttributes(QObject *parent) : QObject(parent) {}
    double factor = 2.;
    QVector<OpenSWMM::Render::AttributeField>
    fields(OpenSWMMVis::SwmmCategory category) const override
    {
        if (category != OpenSWMMVis::CatJunctions)
            return {};
        return {{"scaled", "Derived invert", QMetaType::Double, false, "m"}};
    }
    QVariant value(OpenSWMMVis::SwmmCategory, const QString &, const QString &,
                   const QVariantMap &attributes) const override
    {
        return attributes.value("invertElev").toDouble() * factor;
    }
};

/** @brief Test-only extension exercising live model edits, leases and spatial geometry contracts. */
class ModelConformance final : public QObject, public IGuiExtension
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OPENSWMM_GUI_EXTENSION_IID FILE "plugin.json")
    Q_INTERFACES(OpenSWMM::Sdk::IGuiExtension)
public:
    ExtensionInfo info() const override
    {
        return {"org.openswmm.model-conformance",
                "Model conformance",
                {},
                "1.0.0",
                {},
                {},
                "GPL-3.0-or-later",
                {}};
    }
    bool initialize(ExtensionHost *host, QString *error) override
    {
        const auto report = qEnvironmentVariable("SDK_MODEL_REPORT");
        if (report.isEmpty()) {
            if (error)
                *error = "This test fixture requires SDK_MODEL_REPORT.";
            return false;
        }
        auto events = std::make_shared<EventConformance>();
        events->controls = qobject_cast<IViewControls *>(host->lifetime());
        events->activityControls = qobject_cast<IActivityControls *>(host->lifetime());
        if (auto *source = qobject_cast<IActivityEvents *>(host->lifetime())) {
            events->activitySource = source;
            source->observeActivity(host->lifetime(), {}, [events](const ActivityEvent &event) {
                if (event.sequence <= events->activityWatermark)
                    return;
                events->activityOrdered &= event.sequence > events->lastActivitySequence;
                events->lastActivitySequence = event.sequence;
                events->activities.append(event);
            });
            events->activityWatermark = source->activitySnapshot().sequence;
            events->lastActivitySequence = events->activityWatermark;
        }
        if (auto *source = qobject_cast<IViewEvents *>(host->lifetime())) {
            events->viewSource = source;
            source->observeViews(host->lifetime(), {}, [events, source](const ViewEvent &event) {
                if (event.sequence <= events->watermark)
                    return;
                events->viewOrdered &= event.sequence > events->lastViewSequence;
                events->lastViewSequence = event.sequence;
                events->views.append(event);
                if (event.kind == ViewEventKind::ResultsTimeChanged)
                    for (const auto &result : source->viewSnapshot(event.session.sessionId).results)
                        if (result.layerSessionId == event.layerSessionId)
                            events->publishedCursors.insert(event.layerSessionId,
                                                            result.currentIndex);
            });
        }
        if (auto *source = qobject_cast<ISessionEvents *>(host->lifetime())) {
            events->stateSource = source;
            source->observeState(host->lifetime(), {}, [events, source](const StateEvent &event) {
                if (event.sequence <= events->watermark)
                    return;
                events->ordered &= event.sequence > events->lastSequence;
                events->lastSequence = event.sequence;
                events->states.append(event);
                if (event.kind == StateEventKind::ModelReady) {
                    events->ready.insert(event.session.sessionId, event.session);
                    if (auto *model = source->resolveSession(event.session.sessionId))
                        events->readyMarkers.insert(
                            event.session.sessionId,
                            model->project()->extensionData()["restoredMarker"].toString());
                }
            });
            // Registration precedes the authoritative snapshot; queued transitions at or
            // below this initial watermark belong to the adopted snapshot, not a replay.
            events->watermark = source->stateSnapshot().sequence;
            events->lastSequence = events->watermark;
            source->observeBeforeSave(host->lifetime(), [events](const SaveRequest &request) {
                events->beforeSaves.append(request);
            });
        }
        if (auto *source = qobject_cast<IModelEvents *>(host->lifetime())) {
            events->typedAvailable = true;
            source->subscribe(host->lifetime(), {{EventKind::ViewportChanged}, {}},
                              [events](const Event &) { ++events->typedViewportNotices; });
        }
        host->observe(host->lifetime(), [events](const QString &event, const QVariantMap &) {
            if (event == "runsChanged")
                ++events->runNotices;
            else if (event == "viewportChanged")
                ++events->viewportNotices;
            else if (event == "instanceOpened")
                ++events->discoveries;
        });
        // Inspect only the standard Qt model interface; no private GUI header or symbol
        // is linked into this plugin. The host installs its bridge before initialize().
        for (auto *model : host->ui()->mainWindow()->findChildren<QAbstractItemModel *>()) {
            if (!model->inherits("SimulationStatusModel"))
                continue;
            connect(model, &QAbstractItemModel::rowsAboutToBeInserted, host->lifetime(),
                    [events]() { events->beforeInsertion = events->runNotices; });
            connect(model, &QAbstractItemModel::rowsInserted, host->lifetime(), [events]() {
                ++events->insertions;
                events->insertionsNotified &= events->runNotices > events->beforeInsertion;
            });
        }
        auto *timer = new QTimer(host->lifetime());
        timer->setInterval(100);
        connect(timer, &QTimer::timeout, host->lifetime(), [this, host, timer, report, events]() {
            // Splash-screen event pumping precedes QApplication::exec(); exit() would be ignored there.
            if (QThread::currentThread()->loopLevel() == 0)
                return;
            if (++mAttempts > 300) {
                timer->stop();
                finish(report, {{"startup", false}}, "No loaded model became available.");
                return;
            }
            IModelInstance *instance = nullptr;
            if (events->stateSource) {
                const auto snapshot = events->stateSource->stateSnapshot();
                const auto primary = qEnvironmentVariable("SDK_MODEL_PRIMARY_INPUT");
                const bool multi = qEnvironmentVariableIsSet("SDK_EV2_MULTI_MODEL");
                int ready = 0;
                for (const auto &session : snapshot.sessions) {
                    if (session.status != SessionStatus::Ready ||
                        !events->readyMarkers.contains(session.sessionId))
                        continue;
                    ++ready;
                    if (primary.isEmpty() || samePath(session.inputPath, primary)) {
                        events->primarySession = session.sessionId;
                        instance = events->stateSource->resolveSession(session.sessionId);
                    } else {
                        events->survivingSession = session.sessionId;
                    }
                }
                if (ready < (multi ? 2 : 1) || !instance)
                    return;
            } else {
                const auto instances = host->instances();
                if (instances.isEmpty() || !instances.first()->isOpen())
                    return;
                instance = instances.first();
            }
            timer->stop();
            run(host, instance, report, events);
        });
        timer->start();
        return true;
    }
    void shutdown() override {}

private:
    /** @brief Compare existing fixture paths without depending on spelling or symlink aliases. */
    static bool samePath(const QString &a, const QString &b)
    {
        return !a.isEmpty() && !b.isEmpty() &&
               QFileInfo(a).canonicalFilePath() == QFileInfo(b).canonicalFilePath();
    }
    /** @brief Select the tested map so main-window actions address the intended session. */
    static void activate(IModelInstance *instance)
    {
        if (auto *window = qobject_cast<QMdiSubWindow *>(instance->lifetime()))
            if (auto *mdi = window->mdiArea())
                mdi->setActiveSubWindow(window);
    }
    /** @brief Copy one live session without retaining a model facade or native owner. */
    static ModelSessionState sessionState(const EventConformance &events, const QUuid &id)
    {
        if (events.stateSource)
            for (const auto &session : events.stateSource->stateSnapshot().sessions)
                if (session.sessionId == id)
                    return session;
        return {};
    }
    /** @brief Copy one retained process by its source-issued identity.
     * @param[in] events Observed source capability.
     * @param[in] id Exact accepted attempt UUID.
     * @return Owning retained state, or an empty state after retirement. */
    static ProcessState processState(const EventConformance &events, const QUuid &id)
    {
        if (events.activitySource)
            for (const auto &process : events.activitySource->activitySnapshot().processes)
                if (process.operationId == id)
                    return process;
        return {};
    }
    /** @brief Count captured transitions for one exact attempt, independent of current snapshots.
     * @param[in] events Retained observation history.
     * @param[in] id Source-issued operation identity.
     * @param[in] kind Expected transition.
     * @return Number of matching delivered records. */
    static int activityCount(const EventConformance &events, const QUuid &id,
                             ActivityEventKind kind)
    {
        return int(std::count_if(events.activities.cbegin(), events.activities.cend(),
                                 [&](const ActivityEvent &event) {
                                     return event.process.operationId == id && event.kind == kind;
                                 }));
    }
    /** @brief Validate a real runner's copied terminal against its native presentation row.
     * @param[in] events Authoritative source and captured transition history.
     * @param[in] id Exact attempt under test.
     * @param[in] row Legacy native presentation row, never used as operation identity.
     * @return True for one accepted/started/successful terminal with captured model identity. */
    static bool successfulNativeAttempt(const EventConformance &events, const QUuid &id, int row)
    {
        const auto process = processState(events, id);
        const auto session = sessionState(events, events.primarySession);
        return !id.isNull() && process.operationId == id && process.kind == ProcessKind::Run &&
               process.phase == ProcessPhase::Succeeded && process.rowId == row &&
               process.sessionId == events.primarySession &&
               process.instanceId == session.instanceId &&
               process.loadGeneration == session.loadGeneration &&
               samePath(process.inputPath, session.inputPath) && !process.engineVersion.isEmpty() &&
               !process.title.isEmpty() &&
               process.windowId == events.activitySource->activitySnapshot().ui.windowId &&
               process.ownerId.isNull() && process.ownerPluginId.isEmpty() &&
               process.progress == 1. && !process.cancelRequested && process.error.isEmpty() &&
               process.errorCode == 0 && process.acceptedAt.isValid() &&
               process.startedAt.isValid() && process.finishedAt.isValid() &&
               activityCount(events, id, ActivityEventKind::OperationAccepted) == 1 &&
               activityCount(events, id, ActivityEventKind::OperationStarted) == 1 &&
               activityCount(events, id, ActivityEventKind::OperationFinished) == 1;
    }
    /** @brief Start a second real run while accepting only its known fixture overwrite prompt.
     * @param[in] events Exact generation and typed native controller.
     * @param[out] overwriteAccepted Records whether the expected native question was answered.
     * @param[out] error Optional native refusal diagnostic.
     * @return New accepted UUID; unrelated native questions remain unanswered.
     * @note macOS can discard native message-box titles. Match the exact adopted output path,
     * overwrite message, question icon and Yes/No buttons instead. A bounded fallback declines
     * only that known output question; other dialogs remain subject to the runner timeout. */
    static QUuid repeatNativeRun(const EventConformance &events, bool &overwriteAccepted,
                                 QString *error)
    {
        QString outputPath;
        if (events.viewSource)
            for (const auto &result :
                 events.viewSource->viewSnapshot(events.primarySession).results)
                if (result.dimension == "1d" && !result.path.isEmpty() &&
                    (outputPath.isEmpty() || result.active))
                    outputPath = result.path;
        if (outputPath.isEmpty()) {
            if (error)
                *error = "The first native run did not publish its actual output path.";
            return {};
        }
        QTimer answer;
        answer.setInterval(1);
        answer.setTimerType(Qt::PreciseTimer);
        QElapsedTimer elapsed;
        elapsed.start();
        QObject::connect(
            &answer, &QTimer::timeout, &answer,
            [&overwriteAccepted, outputPath, &elapsed, diagnosed = QSet<QString>{},
             fallbackLogged = false]() mutable {
                for (auto *widget : QApplication::topLevelWidgets()) {
                    auto *question = qobject_cast<QMessageBox *>(widget);
                    if (!question || !question->isVisible())
                        continue;
                    const auto text = question->text();
                    const bool knownOutput =
                        question->standardButtons() == (QMessageBox::Yes | QMessageBox::No) &&
                        text.contains(outputPath) &&
                        text.contains("Running the simulation will overwrite them.");
                    if (knownOutput && question->icon() == QMessageBox::Question) {
                        if (auto *yes = question->button(QMessageBox::Yes)) {
                            overwriteAccepted = true;
                            yes->click();
                        }
                        continue;
                    }
                    const auto diagnostic = question->windowTitle() + '\n' + text;
                    if (diagnosed.size() < 4 && !diagnosed.contains(diagnostic)) {
                        diagnosed.insert(diagnostic);
                        qWarning().noquote() << "SDK repeat-run unmatched modal:"
                                             << question->windowTitle().left(256) << text.left(2048)
                                             << "icon=" << question->icon()
                                             << "buttons=" << int(question->standardButtons())
                                             << "expected output=" << outputPath;
                    }
                    if (knownOutput && elapsed.elapsed() >= 5000) {
                        qWarning() << "SDK repeat-run known overwrite fallback declined.";
                        if (auto *no = question->button(QMessageBox::No))
                            no->click();
                    }
                }
                if (!fallbackLogged && elapsed.elapsed() >= 5000) {
                    fallbackLogged = true;
                    qWarning() << "SDK repeat-run overwrite responder exceeded five seconds.";
                }
            },
            Qt::DirectConnection);
        answer.start();
        const auto generation = sessionState(events, events.primarySession).loadGeneration;
        return events.activityControls->startRunAttempt(events.primarySession, generation, error);
    }
    /** @brief Copy one current attachment from the public metadata snapshot. */
    static LayerViewState layerState(const EventConformance &events, const QUuid &id)
    {
        if (events.viewSource)
            for (const auto &layer : events.viewSource->viewSnapshot(events.primarySession).layers)
                if (layer.layerSessionId == id)
                    return layer;
        return {};
    }
    /** @brief Construct a fresh-generation request without relying on saved native IDs. */
    static ViewCommand viewCommand(const EventConformance &events, ViewCommandKind kind,
                                   const QUuid &attachment)
    {
        ViewCommand request;
        request.kind = kind;
        request.sessionId = events.primarySession;
        request.loadGeneration = sessionState(events, events.primarySession).loadGeneration;
        request.layerSessionId = attachment;
        request.origin = events.commandOrigin;
        return request;
    }
    /** @brief Exercise pure view reads and deliberate layer commands, restoring the original state. */
    static void exerciseViewLayers(IModelInstance *instance, const QString &layerId,
                                   QJsonObject &checks,
                                   const std::shared_ptr<EventConformance> &events)
    {
        checks["viewServicesAvailable"] = events->viewSource && events->controls;
        if (!events->viewSource || !events->controls)
            return;
        auto snapshot = events->viewSource->viewSnapshot(events->primarySession);
        checks["viewSnapshotReady"] = snapshot.session.status == SessionStatus::Ready &&
                                      snapshot.session.sessionId == events->primarySession;
        bool pure = true;
        for (int i = 0; i < 3; ++i) {
            const auto copy = events->viewSource->viewSnapshot(events->primarySession);
            pure &=
                copy.sequence == snapshot.sequence && copy.layers.size() == snapshot.layers.size();
        }
        checks["viewGettersArePure"] = pure;
        LayerViewState original;
        for (const auto &layer : snapshot.layers)
            if (layer.layerId == layerId)
                original = layer;
        events->boundaryLayerId = layerId;
        events->boundaryAttachment = original.layerSessionId;
        events->commandOrigin = QUuid::createUuid();
        checks["runtimeLayerIdentityAvailable"] =
            !original.layerSessionId.isNull() && original.vector;
        if (original.layerSessionId.isNull())
            return;
        QString error;
        auto request = viewCommand(*events, ViewCommandKind::RenameLayer, original.layerSessionId);
        request.text = "SDK reviewed boundary";
        checks["viewRenameCommand"] =
            events->controls->executeViewCommand(request, &error) &&
            layerState(*events, original.layerSessionId).title == request.text;
        request.kind = ViewCommandKind::SetLayerVisible;
        request.enabled = !original.visible;
        checks["viewVisibilityCommand"] =
            events->controls->executeViewCommand(request, &error) &&
            layerState(*events, original.layerSessionId).visible == request.enabled;
        const auto noOp = events->viewSource->viewSnapshot(events->primarySession).sequence;
        checks["viewCommandNoOpIsPure"] =
            events->controls->executeViewCommand(request, &error) &&
            events->viewSource->viewSnapshot(events->primarySession).sequence == noOp;
        request.kind = ViewCommandKind::SetLayerOpacity;
        request.number = 0.45;
        checks["viewOpacityCommand"] =
            events->controls->executeViewCommand(request, &error) &&
            qAbs(layerState(*events, original.layerSessionId).opacity - request.number) < 1e-9;
        request.number = 2.;
        checks["invalidViewOpacityRefused"] =
            !events->controls->executeViewCommand(request, &error) && !error.isEmpty();
        request.kind = ViewCommandKind::SetLayerFilter;
        request.text = "name IS NOT NULL";
        checks["viewFilterCommand"] =
            events->controls->executeViewCommand(request, &error) &&
            layerState(*events, original.layerSessionId).filter == request.text;
        const auto selected = events->controls->selectedLayerFeatures(events->primarySession,
                                                                      original.layerSessionId);
        const auto boundary = instance->project()->boundaryFeatures(layerId);
        request.kind = ViewCommandKind::SelectLayerFeatures;
        if (!boundary.isEmpty())
            request.featureIds = {boundary.first()["id"].toLongLong()};
        checks["viewFeatureSelectionCommand"] =
            !request.featureIds.isEmpty() &&
            events->controls->executeViewCommand(request, &error) &&
            events->controls->selectedLayerFeatures(events->primarySession,
                                                    original.layerSessionId) == request.featureIds;
        request.loadGeneration += 1;
        checks["staleViewGenerationRefused"] =
            !events->controls->executeViewCommand(request, &error) && !error.isEmpty();
        request.loadGeneration -= 1;
        request.featureIds = selected;
        bool restored = events->controls->executeViewCommand(request, &error);
        request.kind = ViewCommandKind::SetLayerFilter;
        request.text = original.filter;
        restored &= events->controls->executeViewCommand(request, &error);
        request.kind = ViewCommandKind::SetLayerOpacity;
        request.number = original.opacity;
        restored &= events->controls->executeViewCommand(request, &error);
        request.kind = ViewCommandKind::SetLayerVisible;
        request.enabled = original.visible;
        restored &= events->controls->executeViewCommand(request, &error);
        request.kind = ViewCommandKind::RenameLayer;
        request.text = original.title;
        restored &= events->controls->executeViewCommand(request, &error);
        checks["viewCommandsRestoreReviewBoundary"] = restored;
    }
    /** @brief Use result commands only after an attached reader has adopted its metadata. */
    static void exerciseResultViews(QJsonObject &checks,
                                    const std::shared_ptr<EventConformance> &events)
    {
        if (!events->viewSource || !events->controls)
            return;
        const auto snapshot = events->viewSource->viewSnapshot(events->primarySession);
        ResultsViewState ready;
        for (const auto &result : snapshot.results)
            if (result.dimension == "1d" && result.availability == ResultAvailability::Ready &&
                result.periodCount > 1) {
                ready = result;
                break;
            }
        checks["viewResultsReaderReady"] =
            !ready.layerSessionId.isNull() && ready.sourceGeneration > 0;
        if (ready.layerSessionId.isNull())
            return;
        QString error;
        auto request = viewCommand(*events, ViewCommandKind::ActivateResults, ready.layerSessionId);
        checks["viewActivateResultsCommand"] =
            events->controls->executeViewCommand(request, &error);
        request.kind = ViewCommandKind::SetResultsVariable;
        request.text =
            !ready.variables.isEmpty() && ready.variables.first().variableKey == "NodeHead"
                ? QStringLiteral("NodeDepth")
                : QStringLiteral("NodeHead");
        checks["viewResultVariableCommand"] = events->controls->executeViewCommand(request, &error);
        request.kind = ViewCommandKind::SetResultsTime;
        request.index = ready.currentIndex == 0 ? std::min<qint64>(3, ready.periodCount - 1) : 0;
        events->finalResultsIndex = request.index;
        checks["viewResultTimeCommand"] = events->controls->executeViewCommand(request, &error);
        const auto state = events->viewSource->viewSnapshot(events->primarySession);
        bool final = false;
        for (const auto &result : state.results)
            if (result.layerSessionId == ready.layerSessionId)
                final = result.active && result.currentIndex == request.index &&
                        !result.variables.isEmpty() &&
                        result.variables.first().variableKey == request.text &&
                        !result.variables.first().units.isEmpty();
        checks["viewPublishedResultsMetadata"] = final;
        const auto watermark = state.sequence;
        checks["viewResultNoOpIsPure"] =
            events->controls->executeViewCommand(request, &error) &&
            events->viewSource->viewSnapshot(events->primarySession).sequence == watermark;
        request.index = ready.periodCount;
        checks["invalidViewResultFrameRefused"] =
            !events->controls->executeViewCommand(request, &error) && !error.isEmpty();
    }
    /** @brief Drive two independently built example buttons through ordinary Qt widgets. */
    static void exerciseViewConsumers(ExtensionHost *host, QJsonObject &checks,
                                      const std::shared_ptr<EventConformance> &events)
    {
        if (!qEnvironmentVariableIsSet("SDK_VIEW_CONSUMERS"))
            return;
        const QStringList ids{QStringLiteral("org.openswmm.views-example"),
                              QStringLiteral("org.openswmm.views-second")};
        const bool original = layerState(*events, events->boundaryAttachment).visible;
        bool commands = true;
        for (qsizetype index = 0; index < ids.size(); ++index) {
            const QString prefix = "ext." + ids[index] + '.';
            auto *label = host->ui()->mainWindow()->findChild<QLabel *>(prefix + "views-status");
            auto *choice = host->ui()->mainWindow()->findChild<QComboBox *>(prefix + "views-layer");
            auto *button =
                host->ui()->mainWindow()->findChild<QPushButton *>(prefix + "views-toggle");
            checks["viewConsumerLoaded:" + ids[index]] = label && choice && button;
            const int selected = choice ? choice->findData(events->boundaryAttachment) : -1;
            if (!label || !choice || !button || selected < 0) {
                commands = false;
                continue;
            }
            choice->setCurrentIndex(selected);
            button->click();
            const bool expected = index == 0 ? !original : original;
            commands &= label->property("commandsAccepted").toInt() == 1 &&
                        layerState(*events, events->boundaryAttachment).visible == expected;
        }
        checks["viewConsumersShareNativeCommands"] =
            commands && layerState(*events, events->boundaryAttachment).visible == original;
        // Qt returns the existing plugin instance from the already loaded library.
        // Inspecting its child metaobject requires neither a GUI symbol nor a private header.
        QList<const QMetaObject *> metaobjects;
        const auto paths = qEnvironmentVariable("SDK_VIEW_PLUGIN_DIRS")
                               .split(QDir::listSeparator(), Qt::SkipEmptyParts);
        for (const auto &directory : paths)
            for (const auto &file : QDir(directory).entryList(QDir::Files)) {
                const auto path = QDir(directory).filePath(file);
                if (!file.contains("views_example") || !QLibrary::isLibrary(path))
                    continue;
                QPluginLoader loader(path);
                auto *plugin = loader.instance();
                if (!plugin || !ids.contains(plugin->objectName()))
                    continue;
                auto *adapter =
                    plugin->findChild<QObject *>("ext." + plugin->objectName() + ".view-adapter");
                if (adapter)
                    metaobjects.append(adapter->metaObject());
            }
        checks["viewConsumerAdapterMetaobjectsDistinct"] =
            metaobjects.size() == 2 && metaobjects[0] != metaobjects[1];
    }
    /** @brief Check queued observations after deliberate commands have returned to the GUI loop. */
    static void verifyViewObservations(ExtensionHost *host, QJsonObject &checks,
                                       const std::shared_ptr<EventConformance> &events)
    {
        if (!events->viewSource)
            return;
        const QList<ViewEventKind> expected{
            ViewEventKind::ModelGeometryChanged,   ViewEventKind::AttributeSchemaChanged,
            ViewEventKind::AttributeValuesChanged, ViewEventKind::LayerAdded,
            ViewEventKind::LayerMetadataChanged,   ViewEventKind::LayerFilterChanged,
            ViewEventKind::LayerSelectionChanged,  ViewEventKind::ResultsSourceChanged,
            ViewEventKind::ResultsVariableChanged, ViewEventKind::ResultsTimeChanged};
        bool kinds = true, origin = false, finalTime = false;
        for (const auto kind : expected) {
            bool found = false;
            for (const auto &event : events->views)
                found |= event.session.sessionId == events->primarySession && event.kind == kind;
            kinds &= found;
        }
        for (const auto &event : events->views) {
            if (event.session.sessionId != events->primarySession)
                continue;
            origin |= !events->commandOrigin.isNull() && event.origin == events->commandOrigin;
            if (event.kind == ViewEventKind::ResultsTimeChanged)
                finalTime |= events->finalResultsIndex >= 0 &&
                             events->publishedCursors.value(event.layerSessionId, -1) ==
                                 events->finalResultsIndex;
        }
        checks["detailedViewKindsObserved"] = kinds;
        checks["viewCommandOriginObserved"] = origin;
        checks["finalPublishedResultCursorObserved"] = finalTime;
        checks["detailedViewObservationsOrdered"] = events->viewOrdered;
        if (qEnvironmentVariableIsSet("SDK_VIEW_CONSUMERS")) {
            auto *first = host->ui()->mainWindow()->findChild<QLabel *>(
                "ext.org.openswmm.views-example.views-status");
            auto *second = host->ui()->mainWindow()->findChild<QLabel *>(
                "ext.org.openswmm.views-second.views-status");
            checks["viewConsumersObserveCommonState"] =
                first && second && first->property("viewEvents").toInt() > 0 &&
                second->property("viewEvents").toInt() > 0 &&
                first->property("lastSequence").toULongLong() ==
                    second->property("lastSequence").toULongLong() &&
                first->property("layerCount").toInt() == second->property("layerCount").toInt() &&
                first->property("resultCount").toInt() == second->property("resultCount").toInt();
        }
    }
    /** @brief Record every assertion and exit the dedicated GUI process with its test status. */
    static void finish(const QString &path, QJsonObject checks, const QString &error = {})
    {
        bool ok = error.isEmpty();
        for (const auto &value : checks)
            ok = ok && value.toBool();
        QFile file(path);
        if (file.open(QIODevice::WriteOnly))
            file.write(QJsonDocument(QJsonObject{{"ok", ok}, {"checks", checks}, {"error", error}})
                           .toJson());
        else
            ok = false;
        QCoreApplication::exit(ok ? 0 : 1);
    }
    /** @brief Open a Data tool through its real action, with legacy fixture compatibility.
     * @param[in] host Conformance SDK host providing ordinary main-window Qt access.
     * @param[in] terrain True opens elevation; false opens USGS observations.
     * @return Borrowed tool contents, or null if the independently built plugin is absent. */
    static QWidget *dataPanel(ExtensionHost *host, bool terrain = false)
    {
        auto *window = host->ui()->mainWindow();
        const auto tool = terrain ? QStringLiteral("terrain") : QStringLiteral("sites");
        const auto name = QStringLiteral("dataToolPanel.") + tool;
        const auto command = QStringLiteral("ext.org.hydrocouple.swmmvis.data.%1.%2")
                                 .arg(terrain ? QStringLiteral("terrain") : QStringLiteral("usgs"), tool);
        if (auto *panel = window->findChild<QWidget *>(name))
            return panel;
        for (auto *action : window->actions())
            if (action->objectName() == command) {
                action->trigger();
                break;
            }
        if (auto *panel = window->findChild<QWidget *>(name))
            return panel;
        return window->findChild<QWidget *>(QStringLiteral("dataPreviewPanel"));
    }

    /** @brief Exercise the separately built Data plugin through its ordinary Qt widgets.
     * @param[in] host Borrowed conformance host, used only for public SDK/Qt access.
     * @param[in] instance Live model whose loaded boundary is the fixture area.
     * @param[in] checks Current owning assertion results.
     * @param[in] done GUI-thread continuation receiving the augmented results.
     * @note Optional, enabled by SDK_DATA_CATALOGUE; all catalog responses are local fixtures. */
    static void exerciseDataPreviewNow(ExtensionHost *host, IModelInstance *instance,
                                       QJsonObject checks,
                                       const std::shared_ptr<EventConformance> &events,
                                       std::function<void(QJsonObject)> done)
    {
        const auto sites = qEnvironmentVariable("SDK_DATA_CATALOGUE");
        if (sites.isEmpty()) {
            done(checks);
            return;
        }
        auto *panel = dataPanel(host);
        checks["dataPluginLoaded"] = bool(panel);
        auto *area = panel ? panel->findChild<QComboBox *>("dataAreaMode") : nullptr;
        auto *source = panel ? panel->findChild<QComboBox *>("dataSource") : nullptr;
        auto *table = panel ? panel->findChild<QTableView *>("dataCatalogue") : nullptr;
        auto *exportButton = panel ? panel->findChild<QPushButton *>("dataExport") : nullptr;
        if (!area || !source || !table || !exportButton) {
            checks["dataPreviewControls"] = false;
            done(checks);
            return;
        }
        checks["dataPreviewControls"] = true;
        // A user chooses the model map before opening Data; plots intentionally have no active model.
        if (auto *window = qobject_cast<QMdiSubWindow *>(instance->lifetime()))
            if (auto *mdi = window->mdiArea())
                mdi->setActiveSubWindow(window);
        source->setCurrentIndex(0);
        area->setCurrentIndex(1);
        QTimer::singleShot(0, panel, [panel, sites]() {
            QMetaObject::invokeMethod(panel, "loadCatalogue", Q_ARG(QString, sites));
        });
        const auto before = instance->project()->layers().size();
        auto stage = std::make_shared<int>(0);
        auto attempts = std::make_shared<int>(0);
        auto *timer = new QTimer(host->lifetime());
        timer->setInterval(100);
        connect(
            timer, &QTimer::timeout, host->lifetime(),
            [host, instance, panel = QPointer<QWidget>(panel), area, source, table, exportButton,
             sites, before, stage, attempts, timer, checks, events,
             done = std::move(done)]() mutable {
                if (!panel || ++*attempts > 100) {
                    timer->stop();
                    checks["dataPreviewCompleted"] = false;
                    if (panel) {
                        const auto *status = panel->findChild<QLabel *>("dataStatus");
                        qWarning().noquote() << "Data preview did not complete; stage" << *stage
                                             << "rows" << table->model()->rowCount() << "status"
                                             << (status ? status->text() : QString{});
                        for (auto *choice : panel->findChildren<QComboBox *>())
                            qWarning() << choice->objectName() << choice->count()
                                       << choice->currentText() << choice->currentData();
                    }
                    done(checks);
                    return;
                }
                if ((*stage < 2 || *stage == 10 || *stage == 11 || *stage == 14 || *stage == 15) &&
                    table->model()->rowCount() != 2)
                    return;
                if (*stage == 0) {
                    QStringList ids;
                    for (int i = 0; i < table->model()->rowCount(); ++i)
                        ids.append(table->model()->index(i, 1).data().toString());
                    checks["dataSitesRespectHoleAndParts"] =
                        ids.contains("outer") && ids.contains("second") && !ids.contains("hole");
                    table->selectRow(0);
                    *stage = 14;
                    return;
                }
                if (*stage == 14) {
                    // Native preview selection advances the model revision. Its detailed
                    // queued event must rebase the reviewed source before writes enable.
                    if (!exportButton->isEnabled())
                        return;
                    checks["dataSelectionEnablesExport"] = true;
                    area->setCurrentIndex(0);
                    checks["dataAreaChangeInvalidatesReview"] =
                        table->model()->rowCount() == 0 && !exportButton->isEnabled();
                    area->setCurrentIndex(1);
                    QMetaObject::invokeMethod(panel, "loadCatalogue", Q_ARG(QString, sites));
                    *stage = events->viewSource && events->controls ? 10 : 1;
                    return;
                }
                if (*stage == 10) {
                    QString error;
                    auto request = viewCommand(*events, ViewCommandKind::SetLayerFilter,
                                               events->boundaryAttachment);
                    request.text = "name IS NOT NULL";
                    const auto layerCount = instance->project()->layers().size();
                    table->selectRow(0);
                    const bool applied = events->controls->executeViewCommand(request, &error);
                    checks["dataViewFilterCommandAccepted"] = applied;
                    if (qEnvironmentVariableIsSet("SDK_DATA_TYPED_CONSUMER")) {
                        exportButton->click();
                        checks["dataPendingFilterExportRefused"] =
                            applied && instance->project()->layers().size() == layerCount &&
                            !exportButton->isEnabled();
                    }
                    *stage = 12;
                    return;
                }
                if (*stage == 12) {
                    checks["dataViewFilterInvalidatesReview"] =
                        checks.value("dataViewFilterCommandAccepted").toBool() &&
                        table->model()->rowCount() == 0 && !exportButton->isEnabled();
                    QString error;
                    auto request = viewCommand(*events, ViewCommandKind::SetLayerFilter,
                                               events->boundaryAttachment);
                    checks["dataViewFilterRestored"] =
                        events->controls->executeViewCommand(request, &error);
                    QMetaObject::invokeMethod(panel, "loadCatalogue", Q_ARG(QString, sites));
                    *stage = 11;
                    return;
                }
                if (*stage == 11) {
                    QString error;
                    auto request = viewCommand(*events, ViewCommandKind::SelectLayerFeatures,
                                               events->boundaryAttachment);
                    const auto boundary =
                        instance->project()->boundaryFeatures(events->boundaryLayerId);
                    if (!boundary.isEmpty())
                        request.featureIds = {boundary.first()["id"].toLongLong()};
                    const bool applied = !request.featureIds.isEmpty() &&
                                         events->controls->executeViewCommand(request, &error);
                    checks["dataViewSelectionCommandAccepted"] = applied;
                    *stage = 13;
                    return;
                }
                if (*stage == 13) {
                    checks["dataViewSelectionInvalidatesReview"] =
                        checks.value("dataViewSelectionCommandAccepted").toBool() &&
                        table->model()->rowCount() == 0 && !exportButton->isEnabled();
                    QString error;
                    auto request = viewCommand(*events, ViewCommandKind::SelectLayerFeatures,
                                               events->boundaryAttachment);
                    checks["dataViewSelectionRestored"] =
                        events->controls->executeViewCommand(request, &error);
                    QMetaObject::invokeMethod(panel, "loadCatalogue", Q_ARG(QString, sites));
                    *stage = 1;
                    return;
                }
                if (*stage == 1) {
                    table->selectRow(0);
                    *stage = 15;
                    return;
                }
                if (*stage == 15) {
                    if (!exportButton->isEnabled())
                        return;
                    const auto selected = table->model()->index(0, 1).data().toString();
                    const auto countBeforeExport = instance->project()->layers().size();
                    exportButton->click();
                    checks["dataExportAddsMapLayer"] =
                        instance->project()->layers().size() == countBeforeExport + 1;
                    checks["dataExportKeepsSelectedIdentity"] = false;
                    checks["dataExportKeepsReviewedArea"] = false;
                    checks["dataExportKeepsSavedResponseOrigin"] = false;
                    const QDir directory(QDir(instance->project()->directory())
                                             .filePath("data/external/preview-layers"));
                    const auto files = directory.entryList({"*.geojson"}, QDir::Files);
                    if (!files.isEmpty()) {
                        QFile file(directory.filePath(files.first()));
                        file.open(QIODevice::ReadOnly);
                        const auto saved = QJsonDocument::fromJson(file.readAll()).object();
                        checks["dataExportKeepsSelectedIdentity"] =
                            saved["features"].toArray().size() == 1 &&
                            saved["features"].toArray().first().toObject()["id"] == selected;
                        const auto area = saved["review"].toObject()["area"].toObject();
                        checks["dataExportKeepsReviewedArea"] =
                            area["type"] == "MultiPolygon" &&
                            area["coordinates"].toArray().first().toArray().size() == 2;
                        const auto review = saved["review"].toObject();
                        checks["dataExportKeepsSavedResponseOrigin"] =
                            review["response"].toObject()["kind"] == "saved" &&
                            review["response"].toObject()["path"] == sites &&
                            !review["intendedQuery"].toString().isEmpty();
                    }
                    auto *terrain = dataPanel(host, true);
                    if (terrain && terrain != panel) {
                        checks["dataToolPanelsIndependent"] = true;
                        panel = terrain;
                        area = panel->findChild<QComboBox *>("dataAreaMode");
                        source = panel->findChild<QComboBox *>("dataSource");
                        table = panel->findChild<QTableView *>("dataCatalogue");
                        exportButton = panel->findChild<QPushButton *>("dataExport");
                        if (!area || !source || !table || !exportButton) {
                            timer->stop();
                            checks["dataTerrainToolControls"] = false;
                            done(checks);
                            return;
                        }
                        area->setCurrentIndex(1);
                    } else {
                        source->setCurrentIndex(1);
                    }
                    QMetaObject::invokeMethod(
                        panel, "loadCatalogue",
                        Q_ARG(QString, qEnvironmentVariable("SDK_DATA_TERRAIN")));
                    *stage = 2;
                    return;
                }
                if (table->model()->rowCount() != 1)
                    return;
                if (checks.value("dataToolPanelsIndependent").toBool()) {
                    auto *sitesPanel = dataPanel(host);
                    auto *sitesTable = sitesPanel ? sitesPanel->findChild<QTableView *>("dataCatalogue")
                                                   : nullptr;
                    checks["dataSitePreviewSurvivesTerrainPreview"] =
                        sitesTable && sitesTable != table && sitesTable->model()->rowCount() == 2;
                }
                checks["dataFootprintsRespectExactArea"] =
                    table->model()->index(0, 1).data().toString() == "footprint-inside";
                // Native previews appear in Layers. Clearing the DEM removes its
                // disposable attachment while the exported feature layer stays loaded.
                const auto countWithTerrain = instance->project()->layers().size();
                checks["dataNativePreviewLayersRemainInspectable"] =
                    countWithTerrain == before + 3;
                auto *clear = panel->findChild<QPushButton *>("dataClearPreview");
                const bool canClear = clear && clear->isEnabled();
                if (canClear)
                    clear->click();
                checks["dataFootprintPreviewIsTransient"] = canClear &&
                    table->model()->rowCount() == 0 &&
                    instance->project()->layers().size() == countWithTerrain - 1;
                if (!checks.value("dataFootprintPreviewIsTransient").toBool()) {
                    const auto *status = panel->findChild<QLabel *>("dataStatus");
                    qWarning() << "Data clear did not settle" << "enabled" << canClear
                               << "rows" << table->model()->rowCount()
                               << "layers before" << countWithTerrain
                               << "layers after" << instance->project()->layers().size()
                               << "status" << (status ? status->text() : QString{});
                }
                auto *sitesPanel = dataPanel(host);
                auto *sitesTable = sitesPanel ? sitesPanel->findChild<QTableView *>("dataCatalogue")
                                               : nullptr;
                checks["dataDemClearKeepsGagePreview"] = sitesTable && sitesTable != table &&
                    sitesTable->model()->rowCount() == 2;
                timer->stop();
                checks["dataPreviewCompleted"] = true;
                done(checks);
            });
        timer->start();
    }
    /** @brief Exercise the migrated Data panel against real deferred source changes.
     * @param[in] host Public host and ordinary Qt contribution owner.
     * @param[in] instance Exact primary model facade, independent of persistent UUID duplication.
     * @param[in] checks Owning prior conformance assertions.
     * @param[in] events Borrowed typed source/control capabilities and captured identities.
     * @param[in] done Continuation after the bounded offline workflow.
     * @note CRS/source geometry mutation without a public controller is covered by the
     * installed-SDK offline panel suite; this workflow uses existing native controller routes. */
    static void exerciseTypedDataPreview(ExtensionHost *host, IModelInstance *instance,
                                         QJsonObject checks,
                                         const std::shared_ptr<EventConformance> &events,
                                         std::function<void(QJsonObject)> done)
    {
        if (!qEnvironmentVariableIsSet("SDK_DATA_TYPED_CONSUMER")) {
            done(checks);
            return;
        }
        const QPointer<QWidget> panel(
            dataPanel(host));
        auto *area = panel ? panel->findChild<QComboBox *>("dataAreaMode") : nullptr;
        auto *source = panel ? panel->findChild<QComboBox *>("dataSource") : nullptr;
        auto *layers = panel ? panel->findChild<QComboBox *>("dataBoundaryLayer") : nullptr;
        auto *table = panel ? panel->findChild<QTableView *>("dataCatalogue") : nullptr;
        auto *exportButton = panel ? panel->findChild<QPushButton *>("dataExport") : nullptr;
        auto *status = panel ? panel->findChild<QLabel *>("dataStatus") : nullptr;
        QPointer<QWidget> canvas;
        for (auto *widget : instance->lifetime()->findChildren<QWidget *>())
            if (widget->inherits("MapCanvas")) {
                canvas = widget;
                break;
            }
        if (!panel || !area || !source || !layers || !table || !exportButton || !status ||
            !canvas || !events->controls || !events->viewSource) {
            checks["dataTypedLiveControlsAvailable"] = false;
            done(checks);
            return;
        }
        checks["dataTypedLiveControlsAvailable"] = true;
        const auto original = layerState(*events, events->boundaryAttachment);
        const auto originalSize = canvas->size();
        ResultsViewState originalResults;
        for (const auto &result : events->viewSource->viewSnapshot(events->primarySession).results)
            if (result.dimension == "1d" && result.availability == ResultAvailability::Ready &&
                result.periodCount > 1) {
                originalResults = result;
                break;
            }
        const auto sites = qEnvironmentVariable("SDK_DATA_CATALOGUE");
        source->setCurrentIndex(0);
        area->setCurrentIndex(1);
        QMetaObject::invokeMethod(panel, "loadCatalogue", Q_ARG(QString, sites));
        auto *timer = new QTimer(host->lifetime());
        timer->setInterval(100);
        connect(
            timer, &QTimer::timeout, host->lifetime(),
            [host, instance, panel, area, source, layers, table, exportButton, status, canvas,
             original, originalSize, originalResults, sites, events, checks, done = std::move(done),
             timer, stage = 0, attempts = 0, settle = 0, commandAccepted = false,
             otherLayer = QString{}, otherAttachment = QUuid{}, replacementId = QString{},
             previousAttachment = QUuid{}, previousViewport = QJsonObject{},
             otherOpacity = 1.]() mutable {
                if (!panel || !canvas || ++attempts > 150) {
                    timer->stop();
                    timer->deleteLater();
                    checks["dataTypedLiveWorkflowCompleted"] = false;
                    if (panel)
                        qWarning().noquote()
                            << "Typed Data workflow did not complete; stage" << stage << "rows"
                            << table->model()->rowCount() << "status" << status->text();
                    done(checks);
                    return;
                }
                const auto load = [&] {
                    source->setCurrentIndex(0);
                    area->setCurrentIndex(1);
                    QMetaObject::invokeMethod(panel, "loadCatalogue", Q_ARG(QString, sites));
                };
                const auto rows = [&] { return table->model()->rowCount(); };
                const auto cleared = [&] { return rows() == 0 && !exportButton->isEnabled(); };
                const auto selectedReview = [&] {
                    table->clearSelection();
                    table->selectRow(0);
                    return rows() == 2 && exportButton->isEnabled();
                };
                const bool awaitingSites = stage == 0 || stage == 2 || stage == 4 || stage == 10 ||
                                           stage == 13 || stage == 15;
                if (awaitingSites && rows() != 2)
                    return;
                QString error;
                if (stage == 0) {
                    auto request = viewCommand(*events, ViewCommandKind::RenameLayer,
                                               events->boundaryAttachment);
                    request.text = "Typed reviewed boundary";
                    commandAccepted = events->controls->executeViewCommand(request, &error);
                    stage = 1;
                } else if (stage == 1) {
                    checks["dataTypedBoundaryRenameInvalidates"] = commandAccepted && cleared();
                    auto request = viewCommand(*events, ViewCommandKind::RenameLayer,
                                               events->boundaryAttachment);
                    request.text = original.title;
                    checks["dataTypedBoundaryRenameRestored"] =
                        events->controls->executeViewCommand(request, &error);
                    load();
                    stage = 2;
                } else if (stage == 2) {
                    auto request = viewCommand(*events, ViewCommandKind::SetLayerVisible,
                                               events->boundaryAttachment);
                    request.enabled = !original.visible;
                    commandAccepted = events->controls->executeViewCommand(request, &error);
                    stage = 3;
                } else if (stage == 3) {
                    checks["dataTypedBoundaryVisibilityInvalidates"] = commandAccepted && cleared();
                    auto request = viewCommand(*events, ViewCommandKind::SetLayerVisible,
                                               events->boundaryAttachment);
                    request.enabled = original.visible;
                    checks["dataTypedBoundaryVisibilityRestored"] =
                        events->controls->executeViewCommand(request, &error);
                    load();
                    stage = 4;
                } else if (stage == 4) {
                    otherLayer = instance->project()->addFeatureLayer(
                        QFileInfo(instance->inpPath()).dir().filePath("boundary.geojson"),
                        "Unrelated typed source", &error);
                    for (const auto &layer :
                         events->viewSource->viewSnapshot(events->primarySession).layers)
                        if (layer.layerId == otherLayer)
                            otherAttachment = layer.layerSessionId;
                    checks["dataTypedUnrelatedLayerAdded"] =
                        !otherLayer.isEmpty() && !otherAttachment.isNull();
                    otherOpacity = layerState(*events, otherAttachment).opacity;
                    auto request =
                        viewCommand(*events, ViewCommandKind::SetLayerOpacity, otherAttachment);
                    request.number = otherOpacity == .35 ? .6 : .35;
                    commandAccepted = events->controls->executeViewCommand(request, &error);
                    if (!originalResults.layerSessionId.isNull()) {
                        request = viewCommand(*events, ViewCommandKind::SetResultsTime,
                                              originalResults.layerSessionId);
                        request.index = originalResults.currentIndex == 0 ? 1 : 0;
                        checks["dataTypedResultPlaybackCommand"] =
                            events->controls->executeViewCommand(request, &error);
                    }
                    settle = 0;
                    stage = 5;
                } else if (stage == 5) {
                    if (++settle < 3)
                        return;
                    checks["dataTypedUnrelatedLayerPresentationPlaybackPreserves"] =
                        commandAccepted && selectedReview();
                    auto request =
                        viewCommand(*events, ViewCommandKind::SetLayerOpacity, otherAttachment);
                    request.number = otherOpacity;
                    bool restored = events->controls->executeViewCommand(request, &error);
                    request = viewCommand(*events, ViewCommandKind::RemoveLayer, otherAttachment);
                    restored &= events->controls->executeViewCommand(request, &error);
                    if (!originalResults.layerSessionId.isNull()) {
                        request = viewCommand(*events, ViewCommandKind::SetResultsTime,
                                              originalResults.layerSessionId);
                        request.index = originalResults.currentIndex;
                        restored &= events->controls->executeViewCommand(request, &error);
                    }
                    checks["dataTypedUnrelatedChangesRestored"] = restored;
                    settle = 0;
                    stage = 6;
                } else if (stage == 6) {
                    if (++settle < 3)
                        return;
                    checks["dataTypedUnrelatedRemovalPreserves"] = selectedReview();
                    previousViewport = instance->project()->viewportBoundary(&error);
                    canvas->resize(canvas->width() + 101, canvas->height());
                    checks["dataTypedPolygonViewportActuallyChanged"] =
                        instance->project()->viewportBoundary(&error) != previousViewport;
                    stage = 7;
                } else if (stage == 7) {
                    checks["dataTypedPolygonIgnoresViewportChanges"] = selectedReview();
                    canvas->resize(originalSize);
                    area->setCurrentIndex(0);
                    QMetaObject::invokeMethod(panel, "loadCatalogue", Q_ARG(QString, sites));
                    stage = 8;
                } else if (stage == 8) {
                    if (!status->text().contains("results intersect the reviewed area"))
                        return;
                    previousViewport = instance->project()->viewportBoundary(&error);
                    canvas->resize(canvas->width() + 113, canvas->height());
                    checks["dataTypedViewportActuallyChanged"] =
                        instance->project()->viewportBoundary(&error) != previousViewport;
                    stage = 9;
                } else if (stage == 9) {
                    checks["dataTypedViewportReviewInvalidates"] =
                        cleared() &&
                        !status->text().contains("results intersect the reviewed area");
                    canvas->resize(originalSize);
                    load();
                    stage = 10;
                } else if (stage == 10) {
                    previousAttachment = events->boundaryAttachment;
                    auto request =
                        viewCommand(*events, ViewCommandKind::RemoveLayer, previousAttachment);
                    commandAccepted = events->controls->executeViewCommand(request, &error);
                    stage = 11;
                } else if (stage == 11) {
                    checks["dataTypedBoundaryRemovalInvalidates"] = commandAccepted && cleared();
                    replacementId = instance->project()->addFeatureLayer(
                        QFileInfo(instance->inpPath()).dir().filePath("boundary.geojson"),
                        original.title, &error);
                    for (const auto &layer :
                         events->viewSource->viewSnapshot(events->primarySession).layers)
                        if (layer.layerId == replacementId) {
                            events->boundaryAttachment = layer.layerSessionId;
                            events->boundaryLayerId = layer.layerId;
                        }
                    checks["dataTypedReattachedBoundaryHasNewIdentity"] =
                        !replacementId.isEmpty() && !events->boundaryAttachment.isNull() &&
                        events->boundaryAttachment != previousAttachment;
                    stage = 12;
                } else if (stage == 12) {
                    const int index = layers->findData(replacementId);
                    if (index < 0)
                        return;
                    layers->setCurrentIndex(index);
                    load();
                    stage = 13;
                } else if (stage == 13) {
                    checks["dataTypedReattachedBoundaryCanBeReviewed"] = selectedReview();
                    if (events->survivingSession.isNull()) {
                        timer->stop();
                        timer->deleteLater();
                        checks["dataTypedLiveWorkflowCompleted"] = true;
                        done(checks);
                        return;
                    }
                    auto *other = events->stateSource->resolveSession(events->survivingSession);
                    checks["dataTypedDuplicateUuidOtherModelAvailable"] =
                        other && other != instance && other->id() == instance->id();
                    if (other)
                        activate(other);
                    stage = 14;
                } else if (stage == 14) {
                    checks["dataTypedDuplicateUuidSwitchClearsReview"] =
                        cleared() && layers->count() == 0;
                    activate(instance);
                    stage = 16;
                } else if (stage == 16) {
                    const int index = layers->findData(replacementId);
                    if (index < 0)
                        return;
                    layers->setCurrentIndex(index);
                    load();
                    stage = 15;
                } else if (stage == 15) {
                    checks["dataTypedExactSessionRestoredAfterSwitch"] = selectedReview();
                    timer->stop();
                    timer->deleteLater();
                    checks["dataTypedLiveWorkflowCompleted"] = true;
                    done(checks);
                }
            });
        timer->start();
    }
    /** @brief Drive independent installed activity consumers through their explicit UI buttons.
     * @param[in] host Public conformance host; it has no authority over the consumers' jobs.
     * @param[in] instance Cached native model context retained while a utility document is active.
     * @param[in] checks Owning results accumulated by earlier live checks.
     * @param[in] events Managed activity history from the conformance host's own scope.
     * @param[in] done Continuation called after bounded queued delivery and model focus restoration.
     * @details Real short worker tasks prove private terminal scope. Real extension documents
     * prove that copied MDI focus differs from the legacy cached model context. */
    static void exerciseActivityConsumers(ExtensionHost *host, IModelInstance *instance,
                                          QJsonObject checks,
                                          const std::shared_ptr<EventConformance> &events,
                                          std::function<void(QJsonObject)> done)
    {
        if (!qEnvironmentVariableIsSet("SDK_ACTIVITY_CONSUMERS")) {
            done(checks);
            return;
        }
        const QStringList ids{"org.openswmm.activity-example", "org.openswmm.activity-second"};
        QList<QPointer<QLabel>> labels;
        QList<QUuid> documents;
        auto *modelWindow = qobject_cast<QMdiSubWindow *>(instance->lifetime());
        const QPointer<QMdiArea> mdi(modelWindow ? modelWindow->mdiArea() : nullptr);
        bool mounted = events->activitySource && events->activityControls && mdi;
        for (const auto &id : ids) {
            const auto prefix = "ext." + id + '.';
            auto *label = host->ui()->mainWindow()->findChild<QLabel *>(prefix + "activity-status");
            auto *work =
                host->ui()->mainWindow()->findChild<QPushButton *>(prefix + "activity-work");
            auto *document =
                host->ui()->mainWindow()->findChild<QPushButton *>(prefix + "activity-document");
            checks["activityConsumerLoaded:" + id] = label && work && document;
            labels.append(label);
            if (!mounted || !label || !work || !document) {
                mounted = false;
                continue;
            }
            work->click();
            document->click();
            const auto state = events->activitySource->activitySnapshot().ui;
            DocumentState active;
            for (const auto &item : state.documents)
                if (item.documentId == state.activeDocumentId)
                    active = item;
            documents.append(active.documentId);
            mounted &= !active.documentId.isNull() && active.kind == DocumentKind::Extension &&
                       active.ownerPluginId == id && active.sessionId.isNull() && active.active &&
                       mdi->activeSubWindow() && mdi->activeSubWindow() != modelWindow &&
                       host->activeInstance() == instance;
        }
        checks["activityConsumerDocumentsMountWithActualFocus"] =
            mounted && documents.size() == 2 && documents[0] != documents[1];
        if (!mounted || documents.size() != 2) {
            done(checks);
            return;
        }
        UiActivityCommand request;
        request.windowId = events->activitySource->activitySnapshot().ui.windowId;
        request.entityId = documents.first();
        QString error;
        checks["activityDocumentActivationCommand"] =
            events->activityControls->executeActivityUiCommand(request, &error);
        auto *timer = new QTimer(host->lifetime());
        timer->setInterval(25);
        auto elapsed = std::make_shared<QElapsedTimer>();
        elapsed->start();
        const QPointer<QMdiSubWindow> guardedModel(modelWindow);
        connect(timer, &QTimer::timeout, host->lifetime(),
                [host, instance, checks, events, done = std::move(done), labels, documents, mdi,
                 guardedModel, timer, elapsed, restoring = false,
                 restoredDocument = QUuid{}]() mutable {
                    const auto state = events->activitySource->activitySnapshot();
                    bool ready = labels.size() == 2 && labels[0] && labels[1];
                    for (const auto &label : labels)
                        ready &= label && label->property("ownJobTerminals").toInt() == 1 &&
                                 label->property("sharedRunTerminals").toInt() == 2 &&
                                 label->property("activeDocumentId").toUuid() ==
                                     (restoring ? restoredDocument : documents.first());
                    if (restoring)
                        ready &= state.ui.activeDocumentId == restoredDocument && mdi &&
                                 guardedModel && mdi->activeSubWindow() == guardedModel;
                    if (!ready && elapsed->elapsed() < 10000)
                        return;
                    if (restoring || !ready) {
                        timer->stop();
                        timer->deleteLater();
                        checks["activityConsumerQueuedDeliveryCompleted"] = ready;
                        checks["activityRestoresNativeModelFocus"] = restoring && ready;
                        done(checks);
                        return;
                    }
                    const auto firstJob = labels[0]->property("lastJobId").toUuid();
                    const auto secondJob = labels[1]->property("lastJobId").toUuid();
                    bool privateScope =
                        !firstJob.isNull() && !secondJob.isNull() && firstJob != secondJob;
                    for (const auto &process : state.processes)
                        privateScope &=
                            process.operationId != firstJob && process.operationId != secondJob;
                    for (const auto &event : events->activities)
                        privateScope &= event.process.operationId != firstJob &&
                                        event.process.operationId != secondJob;
                    QString error;
                    privateScope &= !events->activityControls->cancelOperation(firstJob, &error) &&
                                    !error.isEmpty();
                    checks["activityConsumersObserveOnlyOwnJobTerminals"] =
                        privateScope && labels[0]->property("ownJobTerminals").toInt() == 1 &&
                        labels[1]->property("ownJobTerminals").toInt() == 1;
                    checks["activityConsumersObserveBothNativeAttempts"] =
                        labels[0]->property("sharedRunTerminals").toInt() == 2 &&
                        labels[1]->property("sharedRunTerminals").toInt() == 2;
                    checks["activityUtilityFocusDiffersFromCachedModel"] =
                        state.ui.activeDocumentId == documents.first() && mdi && guardedModel &&
                        mdi->activeSubWindow() != guardedModel &&
                        host->activeInstance() == instance;
                    if (qEnvironmentVariableIsSet("SDK_DATA_TYPED_CONSUMER")) {
                        auto *panel =
                            dataPanel(host);
                        auto *table =
                            panel ? panel->findChild<QTableView *>("dataCatalogue") : nullptr;
                        auto *exportButton =
                            panel ? panel->findChild<QPushButton *>("dataExport") : nullptr;
                        checks["dataTypedUtilityFocusKeepsExactModelReview"] =
                            table && exportButton && table->model()->rowCount() == 2 &&
                            exportButton->isEnabled();
                    }
                    for (const auto &document : state.ui.documents)
                        if (document.kind == DocumentKind::Model &&
                            document.sessionId == events->primarySession)
                            restoredDocument = document.documentId;
                    UiActivityCommand restore;
                    restore.windowId = state.ui.windowId;
                    restore.entityId = restoredDocument;
                    checks["activityRestoreModelCommandAccepted"] =
                        !restoredDocument.isNull() &&
                        events->activityControls->executeActivityUiCommand(restore, &error);
                    restoring = true;
                });
        timer->start();
    }
    /** @brief Drive the installed-SDK engine example and check one engine image in the process.
     * @param[in] host Conformance SDK host.
     * @param[in] instance Primary model; the example reads it through a read lease.
     * @param[in] checks Current owning assertion results.
     * @param[in] done GUI-thread continuation receiving the augmented results.
     * @note Enabled by SDK_ENGINE_CONSUMER. The example links OpenSWMMVis::Engine from the
     * installed SDK, so a second engine image here means its reference did not bind to ours. */
    static void exerciseEngineConsumer(ExtensionHost *host, IModelInstance *instance,
                                       QJsonObject checks, std::function<void(QJsonObject)> done)
    {
        if (!qEnvironmentVariableIsSet("SDK_ENGINE_CONSUMER")) {
            done(checks);
            return;
        }
        const QString prefix = "ext.org.openswmm.engine-example.";
        auto *window = host->ui()->mainWindow();
        const QPointer<QLabel> label = window->findChild<QLabel *>(prefix + "engine-status");
        auto *run = window->findChild<QPushButton *>(prefix + "engine-run");
        checks["engineConsumerLoaded"] = label && run;
        if (!label || !run) {
            done(checks);
            return;
        }
        checks["engineConsumerAbiMatchesHost"] =
            label->property("engineAbiTag").toString() == QString::fromUtf8(swmm_engine_abi_tag());
        activate(instance);
        run->click();
        QString error;
        auto lease = instance->acquireLease(LeaseKind::Read, &error);
        const auto engine = lease ? static_cast<SWMM_Engine>(lease->engine()) : nullptr;
        const int nodes = engine ? swmm_node_count(engine) : -1;
        const int links = engine ? swmm_link_count(engine) : -1;
        double invert = 0.;
        const bool invertRead = engine && swmm_node_get_invert_elev(engine, 0, &invert) == SWMM_OK;
        lease.reset();
        const auto exampleInvert = label->property("leaseFirstNodeInvert");
        checks["engineConsumerReadThroughLease"] =
            nodes > 0 && invertRead && label->property("leaseNodes").toInt() == nodes &&
            label->property("leaseLinks").toInt() == links && exampleInvert.isValid() &&
            qAbs(exampleInvert.toDouble() - invert) < 1e-12;
        auto *timer = new QTimer(host->lifetime());
        timer->setInterval(25);
        auto elapsed = std::make_shared<QElapsedTimer>();
        elapsed->start();
        connect(timer, &QTimer::timeout, host->lifetime(),
                [label, timer, elapsed, checks, done = std::move(done)]() mutable {
                    const auto state = label ? label->property("privateState").toString() : "";
                    if (state == "running" && elapsed->elapsed() < 30000)
                        return;
                    timer->stop();
                    timer->deleteLater();
                    const auto output = label ? label->property("privateOutput").toString() : "";
                    checks["engineConsumerPrivateSnapshotRun"] =
                        state == "finished" && label->property("privateSteps").toInt() > 0 &&
                        QFileInfo(output).size() > 0;
                    const int images = engineImageCount();
                    if (images >= 0)
                        checks["engineConsumerOneEngineImage"] = images == 1;
                    done(checks);
                });
        timer->start();
    }
    /** @brief Start a run with options while recording and dismissing any dialog it shows.
     * @param[in] runs Host capability.
     * @param[in] request Run request.
     * @param[out] error Refusal text.
     * @param[out] dialogs Title and text of every dialog seen during the call.
     * @return Accepted attempt UUID or null. */
    static QUuid startWithoutDialogs(IModelRuns *runs, const RunRequest &request, QString *error,
                                     QStringList &dialogs)
    {
        QTimer watch;
        watch.setInterval(1);
        QObject::connect(&watch, &QTimer::timeout, &watch, [&dialogs] {
            for (auto *widget : QApplication::topLevelWidgets()) {
                auto *dialog = qobject_cast<QDialog *>(widget);
                if (!dialog || !dialog->isVisible())
                    continue;
                auto *box = qobject_cast<QMessageBox *>(dialog);
                dialogs.append(dialog->windowTitle() + ": " + (box ? box->text() : QString()));
                dialog->reject();
            }
        });
        watch.start();
        const auto id = runs->startRun(request, error);
        if (id.isNull() && error)
            qInfo().noquote() << "SDK model run refused:" << *error;
        return id;
    }
    /** @brief Continue once an attempt's OperationFinished arrives, with its files checked then.
     * @param[in] host Conformance host; its lifetime guards the observer.
     * @param[in] runs Host capability read inside the observation.
     * @param[in] events Shared activity source.
     * @param[in] id Accepted attempt.
     * @param[in] next Receives the terminal event, the artifacts and whether the report and
     * binary output existed and were non-empty when OperationFinished was delivered. A null
     * attempt or no terminal within 20 s delivers an empty event. */
    static void whenFinished(ExtensionHost *host, IModelRuns *runs,
                             const std::shared_ptr<EventConformance> &events, const QUuid &id,
                             std::function<void(ActivityEvent, RunArtifacts, bool)> next)
    {
        auto *context = new QObject(host->lifetime());
        auto fired = std::make_shared<bool>(false);
        auto finish = [host, context, fired, next](const ActivityEvent &event,
                                                   const RunArtifacts &artifacts, bool written) {
            if (*fired)
                return;
            *fired = true;
            context->deleteLater();
            QTimer::singleShot(0, host->lifetime(), [next, event, artifacts, written] {
                next(event, artifacts, written);
            });
        };
        if (id.isNull()) {
            finish({}, {}, false);
            return;
        }
        events->activitySource->observeActivity(
            context, {{ActivityEventKind::OperationFinished}, id, {}},
            [runs, id, finish](const ActivityEvent &event) {
                const auto artifacts = runs->runArtifacts(id);
                const auto written = [](const QString &file) {
                    return !file.isEmpty() && QFileInfo(file).size() > 0;
                };
                finish(event, artifacts,
                       written(artifacts.reportPath) && written(artifacts.outputPath));
            });
        QTimer::singleShot(20000, context, [finish] { finish({}, {}, false); });
    }
    /** @brief R2: runs with options through IModelRuns in the real application.
     * @param[in] host Conformance SDK host.
     * @param[in] instance Primary model, idle after the two native runs.
     * @param[in] checks Current owning assertion results.
     * @param[in] events Shared activity source and controls.
     * @param[in] done GUI-thread continuation receiving the augmented results.
     * @note One run at a time: a refused live run (the native runs left outputs), a live run into
     * a new folder, a snapshot run, a long run cancelled by its UUID, then the installed runs
     * example when SDK_RUNS_CONSUMER is set. Outputs stay in the run's evidence folder. */
    static void exerciseModelRuns(ExtensionHost *host, IModelInstance *instance, QJsonObject checks,
                                  const std::shared_ptr<EventConformance> &events,
                                  std::function<void(QJsonObject)> done)
    {
        auto *runs = qobject_cast<IModelRuns *>(host->lifetime());
        checks["modelRunsAvailable"] = bool(runs);
        if (!runs || !events->activitySource || !events->activityControls) {
            done(checks);
            return;
        }
        activate(instance);
        const QDir folder = QFileInfo(qEnvironmentVariable("SDK_MODEL_REPORT")).absoluteDir();
        RunRequest base;
        base.sessionId = events->primarySession;
        base.loadGeneration = sessionState(*events, events->primarySession).loadGeneration;
        const auto liveInput = sessionState(*events, events->primarySession).inputPath;
        QStringList dialogs;
        QString error;
        checks["modelRunsPreflightRefusalHasTextAndNoDialog"] =
            startWithoutDialogs(runs, base, &error, dialogs).isNull() && !error.isEmpty() &&
            dialogs.isEmpty();
        auto live = base;
        live.outputDirectory = folder.filePath("r2-live");
        live.label = "R2 live run";
        live.attachResults = false;
        const auto liveId = startWithoutDialogs(runs, live, &error, dialogs);
        checks["modelRunsLiveRunAccepted"] = !liveId.isNull() && dialogs.isEmpty();
        whenFinished(
            host, runs, events, liveId,
            [=](ActivityEvent event, RunArtifacts artifacts, bool written) mutable {
                const QString liveOutput = artifacts.outputPath; // R3 attaches this file
                checks["modelRunsLiveRunArtifactsAtFinish"] =
                    event.process.phase == ProcessPhase::Succeeded && written &&
                    artifacts.complete && samePath(artifacts.inputPath, liveInput) &&
                    samePath(QFileInfo(artifacts.outputPath).absolutePath(),
                             live.outputDirectory) &&
                    event.process.title == live.label;
                QString error;
                const auto snapshot = instance->snapshot(&error);
                auto copy = base;
                copy.inputPath = snapshot;
                copy.outputDirectory = folder.filePath("r2-snapshot");
                QStringList dialogs;
                const auto snapshotId = startWithoutDialogs(runs, copy, &error, dialogs);
                checks["modelRunsSnapshotRunAccepted"] =
                    !snapshot.isEmpty() && !snapshotId.isNull() && dialogs.isEmpty();
                whenFinished(
                    host, runs, events, snapshotId,
                    [=](ActivityEvent event, RunArtifacts artifacts, bool written) mutable {
                        checks["modelRunsSnapshotRunArtifactsAtFinish"] =
                            event.process.phase == ProcessPhase::Succeeded && written &&
                            artifacts.complete && samePath(artifacts.inputPath, snapshot) &&
                            samePath(event.process.inputPath, snapshot) &&
                            samePath(QFileInfo(artifacts.outputPath).absolutePath(),
                                     copy.outputDirectory);
                        // A year at one-second steps: long enough that the cancel lands mid-run.
                        QFile source(snapshot);
                        QString text = source.open(QIODevice::ReadOnly)
                                           ? QString::fromUtf8(source.readAll())
                                           : QString();
                        const auto option = [](const char *key) {
                            return QRegularExpression(
                                QStringLiteral("^%1\\s.*$").arg(QLatin1String(key)),
                                QRegularExpression::MultilineOption);
                        };
                        text.replace(option("END_DATE"), "END_DATE 12/31/2026");
                        text.replace(option("END_TIME"), "END_TIME 00:00:00");
                        text.remove(option("ROUTING_STEP"));
                        text.replace("[OPTIONS]\n", "[OPTIONS]\nROUTING_STEP 1\n");
                        const auto longInput = folder.filePath("r2-cancel/long.inp");
                        QDir().mkpath(QFileInfo(longInput).absolutePath());
                        QFile out(longInput);
                        const bool prepared = text.contains("END_DATE 12/31/2026") &&
                                              out.open(QIODevice::WriteOnly) &&
                                              out.write(text.toUtf8()) > 0;
                        out.close();
                        auto longRun = base;
                        longRun.inputPath = longInput;
                        longRun.attachResults = false;
                        QString error;
                        QStringList dialogs;
                        const auto longId = startWithoutDialogs(runs, longRun, &error, dialogs);
                        const bool cancelAccepted =
                            !longId.isNull() &&
                            events->activityControls->cancelOperation(longId, &error);
                        whenFinished(
                            host, runs, events, longId,
                            [=](ActivityEvent event, RunArtifacts artifacts, bool) mutable {
                                QString error;
                                checks["modelRunsCancelByAttemptUuid"] =
                                    prepared && cancelAccepted &&
                                    event.process.phase == ProcessPhase::Cancelled &&
                                    event.process.cancelRequested && event.process.progress < 1. &&
                                    artifacts.complete &&
                                    !events->activityControls->cancelOperation(longId, &error);
                                exerciseResults(
                                    host, instance, checks, events, liveOutput,
                                    [host, events, done](QJsonObject checks) mutable {
                                        exerciseParticipants(
                                            host, checks, events,
                                            [host, events, done](QJsonObject checks) mutable {
                                                exerciseModelFiles(
                                                    host, checks, events,
                                                    [host, done](QJsonObject checks) mutable {
                                                        exerciseRunsConsumer(
                                                            host, checks,
                                                            [host,
                                                             done](QJsonObject checks) mutable {
                                                                exerciseResultsConsumer(
                                                                    host, checks,
                                                                    [host, done](
                                                                        QJsonObject checks) mutable {
                                                                        exerciseAiConsumer(
                                                                            host, checks,
                                                                            std::move(done));
                                                                    });
                                                            });
                                                    });
                                            });
                                    });
                            });
                    });
            });
    }
    /** @brief Every value a cursor holds: each series of each object and variable, in order.
     * @param[in] cursor Open results cursor. @return Values, empty when any read fails. */
    static QVector<double> everySeries(IResultsCursor &cursor)
    {
        QVector<double> all;
        for (const auto &category : cursor.categories())
            for (const auto &variable : cursor.variables(category))
                for (const auto &name : cursor.objects(category)) {
                    QVector<double> values;
                    if (!cursor.series(category, name, variable.variableKey, 0, -1, &values))
                        return {};
                    all += values;
                }
        return all;
    }
    /** @brief R3: results cursors and attached files through the SDK in the real application.
     * @param[in] host Conformance SDK host.
     * @param[in] instance Primary model.
     * @param[in] checks Current owning assertion results.
     * @param[in] events Shared view source and session states.
     * @param[in] output Binary output of the R2 live run, which did not attach its results.
     * @param[in] done GUI-thread continuation receiving the augmented results.
     * @note The cursor's keys and units must equal IPlotService's for the active results file; the
     * live run's output is attached and must appear in viewSnapshot().results; a runJob() worker
     * opens its own cursor and must read what the GUI thread reads. */
    static void exerciseResults(ExtensionHost *host, IModelInstance *instance, QJsonObject checks,
                                const std::shared_ptr<EventConformance> &events,
                                const QString &output, std::function<void(QJsonObject)> done)
    {
        auto *reader = qobject_cast<IResultsReader *>(host->lifetime());
        auto *attachment = qobject_cast<IResultsAttachment *>(host->lifetime());
        checks["resultsReaderAvailable"] = bool(reader);
        checks["resultsAttachmentAvailable"] = bool(attachment);
        if (!reader || !attachment || output.isEmpty()) {
            done(checks);
            return;
        }
        QString active, error;
        for (const auto &state : events->viewSource->viewSnapshot(events->primarySession).results)
            if (state.active && state.dimension == QLatin1String("1d"))
                active = state.path;
        bool sameKeys = false;
        bool sameLabels = false;
        if (const auto cursor = reader->openResults(active, &error)) {
            sameKeys = sameLabels = true;
            for (const auto &category : cursor->categories()) {
                QStringList plotted, read, plottedLabels, readLabels;
                for (const auto &variable : host->plots()->variables(instance, category)) {
                    plotted << variable["key"].toString() + '|' + variable["units"].toString();
                    plottedLabels << variable["label"].toString();
                }
                for (const auto &variable : cursor->variables(category)) {
                    read << variable.variableKey + '|' + variable.units;
                    const auto label = cursor->variableLabel(category, variable.variableKey);
                    sameLabels = sameLabels && !label.isEmpty();
                    readLabels << label;
                }
                sameKeys = sameKeys && !read.isEmpty() && plotted == read;
                sameLabels = sameLabels && plottedLabels == readLabels;
            }
        }
        checks["resultsCursorKeysAreIPlotServiceKeys"] = sameKeys;
        // Every key has a name, the one IPlotService gives it.
        checks["resultsCursorLabelsAreIPlotServiceLabels"] = sameLabels;

        const auto generation = sessionState(*events, events->primarySession).loadGeneration;
        const auto id =
            attachment->attachResults(events->primarySession, generation, output, &error);
        bool shown = false;
        for (const auto &state : events->viewSource->viewSnapshot(events->primarySession).results)
            shown =
                shown || (state.layerSessionId == id && state.dimension == QLatin1String("1d") &&
                          samePath(state.path, output) && state.periodCount > 0);
        checks["resultsAttachedFileInViewSnapshot"] = !id.isNull() && shown;
        checks["resultsAttachRefusesStaleGeneration"] =
            attachment->attachResults(events->primarySession, generation + 1, output, &error)
                .isNull() &&
            !error.isEmpty();

        auto expected = std::make_shared<QVector<double>>();
        if (const auto cursor = reader->openResults(output, &error))
            *expected = everySeries(*cursor);
        auto read = std::make_shared<QVector<double>>();
        auto worker = std::make_shared<bool>(false);
        auto *gui = QThread::currentThread();
        auto *job = host->runJob(
            "R3 results cursor",
            [reader, output, read, worker, gui](IJobContext &) {
                *worker = QThread::currentThread() != gui;
                QString error;
                const auto cursor = reader->openResults(output, &error);
                if (!cursor)
                    throw std::runtime_error(error.toStdString());
                *read = everySeries(*cursor);
            },
            [=](bool ok, const QString &failure) mutable {
                if (!ok)
                    qWarning().noquote() << "R3 results cursor job failed:" << failure;
                checks["resultsCursorOnJobWorker"] =
                    ok && *worker && !expected->isEmpty() && *read == *expected;
                done(checks);
            });
        if (!job) {
            checks["resultsCursorOnJobWorker"] = false;
            done(checks);
        }
    }
    /** @brief R4: run participants through the SDK in the real application.
     * @param[in] host Conformance SDK host.
     * @param[in] checks Current owning assertion results.
     * @param[in] events Shared activity source.
     * @param[in] done GUI-thread continuation receiving the augmented results.
     * @note A counting participant registered for the primary session must be prepared once,
     * called around every step in pairs and finished with Succeeded by a run started through
     * IModelRuns. Registrations for an unknown session and of the same participant twice are
     * refused with text; after unregistering, it can be registered again. */
    static void exerciseParticipants(ExtensionHost *host, QJsonObject checks,
                                     const std::shared_ptr<EventConformance> &events,
                                     std::function<void(QJsonObject)> done)
    {
        auto *participants = qobject_cast<IRunParticipants *>(host->lifetime());
        auto *runs = qobject_cast<IModelRuns *>(host->lifetime());
        checks["runParticipantsAvailable"] = bool(participants);
        if (!participants || !runs) {
            done(checks);
            return;
        }
        struct Counter final : IRunParticipant {
            std::atomic<int> prepares{0}, befores{0}, afters{0}, finishes{0}, outcome{0};
            bool prepare(const RunStep &step, QString *) override
            {
                ++prepares;
                return step.engine != nullptr;
            }
            void beforeStep(const RunStep &) override { ++befores; }
            void afterStep(const RunStep &) override { ++afters; }
            void finish(const RunStep &, ProcessPhase phase) override
            {
                outcome = int(phase);
                ++finishes;
            }
        };
        auto counter = std::make_shared<Counter>();
        auto *context = new QObject(host->lifetime());
        const auto session = events->primarySession;
        QString error;
        checks["runParticipantsUnknownSessionRefused"] =
            !participants->registerRunParticipant(QUuid::createUuid(), counter.get(), context, 0.,
                                                  &error) &&
            !error.isEmpty();
        const bool registered =
            participants->registerRunParticipant(session, counter.get(), context, 0., &error);
        checks["runParticipantsDuplicateRefused"] =
            registered &&
            !participants->registerRunParticipant(session, counter.get(), context, 0., &error) &&
            !error.isEmpty();
        RunRequest request;
        request.sessionId = session;
        request.loadGeneration = sessionState(*events, session).loadGeneration;
        request.outputDirectory = QFileInfo(qEnvironmentVariable("SDK_MODEL_REPORT"))
                                      .absoluteDir()
                                      .filePath("r4-participants");
        request.label = "R4 participants run";
        request.attachResults = false;
        QStringList dialogs;
        const auto id = registered ? startWithoutDialogs(runs, request, &error, dialogs) : QUuid();
        whenFinished(host, runs, events, id, [=](ActivityEvent event, RunArtifacts, bool) mutable {
            checks["runParticipantsCalledByRun"] =
                !id.isNull() && dialogs.isEmpty() &&
                event.process.phase == ProcessPhase::Succeeded && counter->prepares == 1 &&
                counter->befores > 0 && counter->befores == counter->afters &&
                counter->finishes == 1 && counter->outcome == int(ProcessPhase::Succeeded);
            participants->unregisterRunParticipant(session, counter.get());
            QString error;
            const bool again =
                participants->registerRunParticipant(session, counter.get(), context, 0., &error);
            checks["runParticipantsUnregisterEndsRegistration"] = again;
            participants->unregisterRunParticipant(session, counter.get());
            delete context;
            done(checks);
        });
    }
    /** @brief Open model files through the SDK in the real application (IModelFiles).
     * @param[in] host Conformance SDK host.
     * @param[in] checks Current owning assertion results.
     * @param[in] events Shared lifecycle source.
     * @param[in] done GUI-thread continuation receiving the augmented results.
     * @note An empty path and a missing file are refused with text; the primary model's input,
     * opened again, is accepted and opens no second session. Later checks count sessions, so no
     * new model is opened here: test_extensionmodelfiles opens new ones through the same
     * main-window method. */
    static void exerciseModelFiles(ExtensionHost *host, QJsonObject checks,
                                   const std::shared_ptr<EventConformance> &events,
                                   std::function<void(QJsonObject)> done)
    {
        auto *files = qobject_cast<IModelFiles *>(host->lifetime());
        checks["modelFilesAvailable"] = bool(files);
        if (!files || !events->stateSource) {
            done(checks);
            return;
        }
        QString error;
        checks["modelFilesEmptyPathRefused"] =
            !files->openModelFile({}, &error) && !error.isEmpty();
        const auto input = sessionState(*events, events->primarySession).inputPath;
        const auto missing = QFileInfo(input).absoluteDir().filePath("model-files-missing.inp");
        checks["modelFilesMissingFileRefused"] =
            !files->openModelFile(missing, &error) && error.contains("model-files-missing.inp");
        const auto sessions = events->stateSource->stateSnapshot().sessions.size();
        const bool reopened = files->openModelFile(input, &error) && error.isEmpty();
        QTimer::singleShot(250, host->lifetime(), [=]() mutable {
            checks["modelFilesOpenModelFocusedNotReopened"] =
                reopened && events->stateSource->stateSnapshot().sessions.size() == sessions;
            done(checks);
        });
    }
    /** @brief Drive the installed-SDK runs example: a non-interactive snapshot run and its files.
     * @param[in] host Conformance SDK host.
     * @param[in] checks Current owning assertion results.
     * @param[in] done GUI-thread continuation receiving the augmented results.
     * @note Enabled by SDK_RUNS_CONSUMER. */
    static void exerciseRunsConsumer(ExtensionHost *host, QJsonObject checks,
                                     std::function<void(QJsonObject)> done)
    {
        if (!qEnvironmentVariableIsSet("SDK_RUNS_CONSUMER")) {
            done(checks);
            return;
        }
        const QString prefix = "ext.org.openswmm.runs-example.";
        auto *window = host->ui()->mainWindow();
        const QPointer<QLabel> label = window->findChild<QLabel *>(prefix + "runs-status");
        auto *start = window->findChild<QPushButton *>(prefix + "runs-start");
        checks["runsConsumerLoaded"] = label && start;
        if (!label || !start) {
            done(checks);
            return;
        }
        start->click();
        auto *timer = new QTimer(host->lifetime());
        timer->setInterval(25);
        auto elapsed = std::make_shared<QElapsedTimer>();
        elapsed->start();
        connect(timer, &QTimer::timeout, host->lifetime(),
                [label, timer, elapsed, checks, done = std::move(done)]() mutable {
                    const auto state = label ? label->property("runState").toString() : "";
                    if (state == "running" && elapsed->elapsed() < 20000)
                        return;
                    timer->stop();
                    timer->deleteLater();
                    checks["runsConsumerSnapshotRunFilesAtFinish"] =
                        state == "succeeded" && label->property("filesWritten").toBool() &&
                        label->property("artifactsComplete").toBool() &&
                        !label->property("runId").toUuid().isNull();
                    done(checks);
                });
        timer->start();
    }
    /** @brief Drive the installed-SDK results example: run, attach the output, read it on a worker.
     * @param[in] host Conformance SDK host.
     * @param[in] checks Current owning assertion results.
     * @param[in] done GUI-thread continuation receiving the augmented results.
     * @note Enabled by SDK_RESULTS_CONSUMER. */
    static void exerciseResultsConsumer(ExtensionHost *host, QJsonObject checks,
                                        std::function<void(QJsonObject)> done)
    {
        if (!qEnvironmentVariableIsSet("SDK_RESULTS_CONSUMER")) {
            done(checks);
            return;
        }
        const QString prefix = "ext.org.openswmm.results-example.";
        auto *window = host->ui()->mainWindow();
        const QPointer<QLabel> label = window->findChild<QLabel *>(prefix + "results-status");
        auto *start = window->findChild<QPushButton *>(prefix + "results-start");
        checks["resultsConsumerLoaded"] = label && start;
        if (!label || !start) {
            done(checks);
            return;
        }
        start->click();
        auto *timer = new QTimer(host->lifetime());
        timer->setInterval(25);
        auto elapsed = std::make_shared<QElapsedTimer>();
        elapsed->start();
        connect(timer, &QTimer::timeout, host->lifetime(),
                [label, timer, elapsed, checks, done = std::move(done)]() mutable {
                    const auto state = label ? label->property("runState").toString() : "";
                    if ((state == "running" || state == "attached") && elapsed->elapsed() < 30000)
                        return;
                    timer->stop();
                    timer->deleteLater();
                    qInfo().noquote()
                        << "Results example:" << state << (label ? label->text() : QString());
                    checks["resultsConsumerAttachedAndReadOnWorker"] =
                        state == "read" && label->property("inSnapshot").toBool() &&
                        label->property("readOnWorker").toBool() &&
                        !label->property("layerSessionId").toUuid().isNull() &&
                        label->property("periods").toLongLong() > 0 &&
                        !label->property("peakLink").toString().isEmpty() &&
                        std::isfinite(label->property("peakFlow").toDouble());
                    checks["resultsConsumerLabelReadOnWorker"] =
                        state == "read" && !label->property("variableLabel").toString().isEmpty();
                    done(checks);
                });
        timer->start();
    }
    /** @brief Drive the installed-SDK AI example: a streamed reply, a tool call and the answer
     * after it, from each of the three formats.
     * @param[in] host Conformance SDK host.
     * @param[in] checks Current owning assertion results.
     * @param[in] done GUI-thread continuation receiving the augmented results.
     * @note Enabled by SDK_AI_CONSUMER. The provider is a server in this process and the key is
     * made up; the connections are written to the run's own settings. */
    static void exerciseAiConsumer(ExtensionHost *host, QJsonObject checks,
                                   std::function<void(QJsonObject)> done)
    {
        if (!qEnvironmentVariableIsSet("SDK_AI_CONSUMER")) {
            done(checks);
            return;
        }
        const QString prefix = "ext.org.openswmm.ai-example.";
        auto *window = host->ui()->mainWindow();
        const QPointer<QPlainTextEdit> shown =
            window->findChild<QPlainTextEdit *>(prefix + "conversation");
        auto *question = window->findChild<QLineEdit *>(prefix + "question");
        auto *ask = window->findChild<QPushButton *>(prefix + "ask");
        auto *picker = window->findChild<QComboBox *>(prefix + "connection");
        checks["aiConsumerLoaded"] = shown && question && ask && picker;
        if (!shown || !question || !ask || !picker) {
            done(checks);
            return;
        }
        checks["aiConsumerStartsWithNoConnection"] = picker->count() == 0;
        auto server = std::make_shared<StandInServer>();
        qputenv("SDK_AI_TEST_KEY", "made-up-key-0123456789");
        QSettings settings;
        const QStringList formats{"anthropic", "openai", "openai-responses"};
        for (const auto &format : formats) {
            const QString group = "ai/connections/" + format + "/";
            settings.setValue(group + "name", format);
            settings.setValue(group + "format", format);
            settings.setValue(group + "address", server->address());
            settings.setValue(group + "model", "model-x");
            settings.setValue(group + "secret", "environment");
            settings.setValue(group + "environmentVariable", "SDK_AI_TEST_KEY");
        }
        settings.setValue("ai/default", formats.first());
        const auto answer = [](const QString &name) {
            QFile file(QStringLiteral(SDK_AI_DATA_DIRECTORY "/") + name + ".sse");
            return file.open(QIODevice::ReadOnly)
                       ? file.readAll().replace("describe_model", "open_models")
                       : QByteArray();
        };
        const auto start = [=](int index) {
            const QStringList names{"anthropic", "openai", "responses"};
            server->requests.clear();
            server->answers = {answer(names[index] + "_tools"),
                               index == 1 ? answer("openai_cut") + "data: [DONE]\n\n"
                                          : answer(names[index] + "_text")};
            // The first question goes to the default. Its reply announces the change that fills
            // the picker, which the settings written above did not.
            if (index > 0)
                picker->setCurrentIndex(picker->findData(formats[index]));
            shown->clear();
            question->setText("Which models are open?");
            ask->click();
        };
        auto index = std::make_shared<int>(0);
        auto elapsed = std::make_shared<QElapsedTimer>();
        auto *timer = new QTimer(host->lifetime());
        timer->setInterval(25);
        connect(timer, &QTimer::timeout, host->lifetime(), [=]() mutable {
            // Each connection is asked about once, before anything is sent to it.
            if (auto *box = window->findChild<QMessageBox *>("aiPermission");
                box && !box->isHidden()) {
                checks["aiConsumerAskedFirst_" + formats[*index]] =
                    server->requests.isEmpty() && box->text().contains("AI example");
                box->grab().save(QFileInfo(qEnvironmentVariable("SDK_MODEL_REPORT"))
                                     .dir()
                                     .filePath("ai-permission-" + formats[*index] + ".png"));
                for (auto *button : box->buttons())
                    if (box->buttonRole(button) == QMessageBox::AcceptRole)
                        button->click();
                return;
            }
            if (!ask->isEnabled() && elapsed->elapsed() < 15000)
                return;
            const auto &format = formats[*index];
            const auto text = shown->toPlainText();
            qInfo().noquote() << "AI example," << format << ":" << text;
            const QStringList paths{"/v1/messages", "/v1/chat/completions", "/v1/responses"};
            bool authorized = server->requests.size() == 2;
            for (const auto &request : server->requests)
                authorized = authorized && request.line.contains(paths[*index].toLatin1() + ' ') &&
                             request.headers.value("authorization") ==
                                 "Bearer made-up-key-0123456789" &&
                             !request.body.contains("made-up-key");
            checks["aiConsumerRequests_" + format] = authorized;
            checks["aiConsumerTool_" + format] =
                text.contains("[open_models: ") && !text.contains("No model is open") &&
                server->requests.value(1).body.contains("This call is not valid.");
            // The text before the calls, and the text after their results.
            checks["aiConsumerReply_" + format] =
                text.contains("Reading both") && !text.trimmed().endsWith(']');
            shown->window()->grab().save(
                QFileInfo(qEnvironmentVariable("SDK_MODEL_REPORT")).dir().filePath(
                    "ai-example-" + format + ".png"));
            checks["aiConsumerPickerFilledByEvent"] = picker->count() == 3;
            if (++*index < formats.size()) {
                elapsed->restart();
                start(*index);
                return;
            }
            timer->stop();
            timer->deleteLater();
            QSettings counted;
            int asked = 0;
            for (const auto &one : formats)
                asked += checks["aiConsumerAskedFirst_" + one].toBool();
            checks["aiConsumerAskedForEachConnection"] = asked == formats.size();
            checks["aiConsumerTokensCountedForExtension"] =
                counted.value("ai/usage/openai-responses/by/org.openswmm.ai-example/input")
                    .toLongLong() == 260;
            done(checks);
        });
        elapsed->start();
        start(0);
        timer->start();
    }
    /** @brief Inspect ordinary Qt values from two independently built consumer-local adapters.
     * @param[in] host Public host and standard QObject contribution tree.
     * @param[in,out] checks Owning acceptance results augmented by value/metaobject checks.
     * @param[in] events Shared source used only to compare copied snapshots and query purity.
     * @note JSON captures demonstrate primitive representation, not a Python interpreter/binding. */
    static void exerciseValueConsumers(ExtensionHost *host, QJsonObject &checks,
                                       const std::shared_ptr<EventConformance> &events)
    {
        if (!qEnvironmentVariableIsSet("SDK_VALUE_CONSUMERS"))
            return;
        const QStringList ids{"org.openswmm.values-example", "org.openswmm.values-second"};
        QList<const QMetaObject *> metaobjects;
        for (const auto &id : ids) {
            const auto prefix = "ext." + id + '.';
            auto *label = host->ui()->mainWindow()->findChild<QLabel *>(prefix + "values-status");
            auto *refresh =
                host->ui()->mainWindow()->findChild<QPushButton *>(prefix + "values-refresh");
            checks["valueConsumerLoaded:" + id] = label && refresh;
            if (!label || !refresh)
                continue;
            const auto before = events->stateSource->stateSnapshot().sequence;
            refresh->click();
            checks["valueConsumerSnapshotsArePure:" + id] =
                events->stateSource->stateSnapshot().sequence == before;
            checks["valueConsumerObservedAllDomains:" + id] =
                label->property("stateEvents").toString().toULongLong() > 0 &&
                label->property("viewEvents").toString().toULongLong() > 0 &&
                label->property("activityEvents").toString().toULongLong() > 0 &&
                label->property("lastSequence").toString().toULongLong() >
                    label->property("snapshotWatermark").toString().toULongLong();
            const auto capture =
                qEnvironmentVariable("SDK_VALUE_CAPTURE_PATH").replace("{pluginId}", id);
            QFile file(capture);
            bool valid =
                file.open(QIODevice::ReadOnly) && file.size() > 0 && file.size() < 20 * 1024 * 1024;
            QSet<QString> eventDomains, snapshotDomains;
            quint64 previous = 0;
            while (valid && !file.atEnd()) {
                QJsonParseError error;
                const auto record = QJsonDocument::fromJson(file.readLine(), &error).object();
                const auto domain = record["domain"].toString();
                const auto type = record["type"].toString();
                const auto data = record["data"].toObject();
                bool sequenceOk = false;
                const auto sequence = data["sequence"].toString().toULongLong(&sequenceOk);
                valid &= error.error == QJsonParseError::NoError &&
                         record["schemaVersion"].toInt() == 1 &&
                         record["schema"].toString() == "org.openswmm.gui.value-events" &&
                         (domain == "state" || domain == "view" || domain == "activity") &&
                         (type == "event" || type == "snapshot") && record["available"].toBool() &&
                         data["sequence"].isString() && sequenceOk;
                if (type == "event") {
                    valid &= sequence > previous;
                    previous = sequence;
                    eventDomains.insert(domain);
                } else {
                    snapshotDomains.insert(domain);
                }
            }
            checks["valueConsumerPrimitiveCaptureOrdered:" + id] =
                valid && eventDomains.size() == 3 && snapshotDomains.size() == 3;
        }
        for (const auto &directory : qEnvironmentVariable("SDK_VALUE_PLUGIN_DIRS")
                                         .split(QDir::listSeparator(), Qt::SkipEmptyParts))
            for (const auto &file : QDir(directory).entryList(QDir::Files)) {
                const auto path = QDir(directory).filePath(file);
                if (!file.contains("values_example") || !QLibrary::isLibrary(path))
                    continue;
                QPluginLoader loader(path);
                auto *plugin = loader.instance();
                if (!plugin || !ids.contains(plugin->objectName()))
                    continue;
                auto *adapter =
                    plugin->findChild<QObject *>("ext." + plugin->objectName() + ".value-adapter");
                QVariantMap state, view, activity;
                bool values =
                    adapter &&
                    QMetaObject::invokeMethod(adapter, "stateSnapshot",
                                              Q_RETURN_ARG(QVariantMap, state)) &&
                    QMetaObject::invokeMethod(
                        adapter, "viewSnapshot", Q_RETURN_ARG(QVariantMap, view),
                        Q_ARG(QString, events->primarySession.toString(QUuid::WithoutBraces))) &&
                    QMetaObject::invokeMethod(adapter, "activitySnapshot",
                                              Q_RETURN_ARG(QVariantMap, activity));
                const auto sessionCount = events->stateSource->stateSnapshot().sessions.size();
                checks["valueConsumerMetaobjectSnapshots:" + plugin->objectName()] =
                    values && state.value("available").toBool() &&
                    view.value("available").toBool() && activity.value("available").toBool() &&
                    state.value("data").toMap().value("sessions").toList().size() == sessionCount &&
                    view.value("data")
                            .toMap()
                            .value("session")
                            .toMap()
                            .value("sessionId")
                            .toString() == events->primarySession.toString(QUuid::WithoutBraces) &&
                    !plugin->property("captureFailed").toBool();
                if (adapter)
                    metaobjects.append(adapter->metaObject());
            }
        checks["valueConsumerAdapterMetaobjectsDistinct"] =
            metaobjects.size() == 2 && metaobjects[0] != metaobjects[1];
    }
    /** @brief Let queued view publications settle before optional Data/activity/value continuations. */
    static void exerciseDataPreview(ExtensionHost *host, IModelInstance *instance,
                                    QJsonObject checks,
                                    const std::shared_ptr<EventConformance> &events,
                                    std::function<void(QJsonObject)> done)
    {
        QTimer::singleShot(
            0, host->lifetime(),
            [host, instance, checks, events, done = std::move(done)]() mutable {
                exerciseDataPreviewNow(
                    host, instance, checks, events,
                    [host, instance, events, done = std::move(done)](QJsonObject result) {
                        exerciseTypedDataPreview(
                            host, instance, result, events,
                            [host, instance, events, done](QJsonObject typedResult) {
                                exerciseActivityConsumers(
                                    host, instance, typedResult, events,
                                    [host, instance, events, done](QJsonObject activityResult) {
                                        exerciseEngineConsumer(
                                            host, instance, activityResult,
                                            [host, instance, events,
                                             done](QJsonObject engineResult) {
                                                exerciseModelRuns(
                                                    host, instance, engineResult, events,
                                                    [host, events,
                                                     done](QJsonObject runsResult) mutable {
                                                        exerciseValueConsumers(host, runsResult,
                                                                               events);
                                                        done(runsResult);
                                                    });
                                            });
                                    });
                            });
                    });
            });
    }
    /** @brief Exercise real facades without private GUI classes or executable symbols. */
    static void run(ExtensionHost *host, IModelInstance *instance, const QString &report,
                    const std::shared_ptr<EventConformance> &events)
    {
        QJsonObject checks;
        checks["typedEventServiceAvailable"] = events->typedAvailable;
        checks["lifecycleServiceAvailable"] = bool(events->stateSource);
        checks["activityServicesAvailable"] = events->activitySource && events->activityControls;
        activate(instance);
        const auto initialState = sessionState(*events, events->primarySession);
        if (events->stateSource) {
            checks["readySessionResolves"] =
                initialState.status == SessionStatus::Ready && initialState.loadGeneration > 0 &&
                events->stateSource->resolveSession(events->primarySession) == instance;
            checks["extensionStateRestoredBeforeReady"] =
                events->readyMarkers.value(events->primarySession) == "primary";
            const auto selectedProject = qEnvironmentVariable("SDK_EV2_PROJECT_PATH");
            checks["selectedProjectRestoredBeforeReady"] =
                samePath(events->ready.value(events->primarySession).projectPath,
                         selectedProject) &&
                samePath(initialState.projectPath, selectedProject) &&
                samePath(instance->project()->path(), selectedProject);
            if (qEnvironmentVariableIsSet("SDK_EV2_MULTI_MODEL")) {
                const auto other = sessionState(*events, events->survivingSession);
                checks["duplicateUuidHasDistinctSessions"] =
                    !events->primarySession.isNull() && !events->survivingSession.isNull() &&
                    events->primarySession != events->survivingSession &&
                    initialState.instanceId == other.instanceId &&
                    events->stateSource->resolveSession(events->survivingSession) != instance;
                checks["secondSessionRestoredBeforeReady"] =
                    other.status == SessionStatus::Ready &&
                    events->readyMarkers.value(events->survivingSession) == "secondary" &&
                    samePath(events->ready.value(events->survivingSession).projectPath,
                             selectedProject);
            }
            // Materialize the legacy facade view once, then repeatedly query both APIs.
            // These synchronous reads must not advance registry state or discover facades.
            host->instances();
            host->projects();
            const auto beforeGetters = events->stateSource->stateSnapshot();
            const int discoveries = events->discoveries;
            const auto observations = events->states.size();
            bool stable = true;
            for (int i = 0; i < 3; ++i) {
                host->instances();
                host->projects();
                instance->project()->instances();
                const auto current = events->stateSource->stateSnapshot();
                stable &= current.sequence == beforeGetters.sequence &&
                          current.sessions.size() == beforeGetters.sessions.size() &&
                          events->stateSource->resolveSession(events->primarySession) == instance;
            }
            checks["lifecycleGettersArePure"] = stable && events->discoveries == discoveries &&
                                                events->states.size() == observations;
        }
        QString error;
#ifdef OPENSWMM_ENGINE_ABI_TAG
        checks["runtimeEngineAbiMatchesHost"] =
            host->manifest().engineAbiTag == QString::fromUtf8(swmm_engine_abi_tag());
        checks["runtimeEngineAbiMatchesHeaders"] =
            host->manifest().engineAbiTag == QString::fromUtf8(OPENSWMM_ENGINE_ABI_TAG);
#endif
        checks["restoredInstanceIdentity"] =
            instance->id() == QUuid("124ed789-2774-4e8f-a166-4bdf76e83e09");
        auto *derived = new DerivedModelAttributes(host->lifetime());
        const QString derivedKey = "ext.org.openswmm.model-conformance.derived.scaled";
        checks["computedProviderRegistered"] =
            instance->registerAttributeProvider("derived", derived, derived, &error);
        checks["computedProviderDuplicateRefused"] =
            !instance->registerAttributeProvider("derived", derived, derived, &error);
        bool advertised = false;
        for (const auto &field :
             instance->attributeProvider()->availableAttributes(OpenSWMMVis::CatJunctions))
            advertised = advertised || field.name == derivedKey;
        checks["computedFieldAdvertised"] = advertised;
        auto read = instance->acquireLease(LeaseKind::Read, &error);
        checks["readLease"] = bool(read && read->engine());
        checks["exclusiveLease"] = !instance->acquireLease(LeaseKind::Write, &error);
        checks["runLeaseExclusion"] = host->runRegistry()->start(instance, &error) < 0;
        read.reset();
        auto native = instance->nativeEdit("Conformance native edit", &error);
        if (!native) {
            finish(report, checks, error);
            return;
        }
        auto engine = native->engine();
        const int node = swmm_node_index(engine, "J1");
        double before = 0;
        swmm_node_get_invert_elev(engine, node, &before);
        checks["nativeWrite"] = swmm_node_set_invert_elev(engine, node, before + 2.) == SWMM_OK;
        checks["nativeCommit"] = native->commit(&error);
        native.reset();
        const auto committedState = sessionState(*events, events->primarySession);
        checks["nativeCommitAdvancesRevisions"] =
            committedState.stateRevision > initialState.stateRevision &&
            committedState.modelRevision > initialState.modelRevision;
        auto borrowed = instance->acquireLease(LeaseKind::Read, &error);
        double after = 0;
        swmm_node_get_invert_elev(borrowed->engine(), swmm_node_index(borrowed->engine(), "J1"),
                                  &after);
        checks["mirrorAndEngineUpdated"] = qAbs(after - before - 2.) < 1e-9;
        checks["computedValueAfterNativeCommit"] =
            qAbs(instance->attributes("node", "J1").value(derivedKey).toDouble() - after * 2.) <
            1e-9;
        borrowed.reset();
        auto undo = host->ui()->mainWindow()->findChild<QAction *>("actionUndo");
        activate(instance);
        if (undo)
            undo->trigger();
        const auto undoneState = sessionState(*events, events->primarySession);
        checks["undoAdvancesStateRevision"] =
            undoneState.stateRevision > committedState.stateRevision;
        borrowed = instance->acquireLease(LeaseKind::Read, &error);
        swmm_node_get_invert_elev(borrowed->engine(), swmm_node_index(borrowed->engine(), "J1"),
                                  &after);
        checks["nativeUndo"] = undo && qAbs(after - before) < 1e-9;
        checks["computedValueAfterUndo"] =
            qAbs(instance->attributes("node", "J1").value(derivedKey).toDouble() - before * 2.) <
            1e-9;
        borrowed.reset();
        // SDK 1.15: what setAttribute() takes, by the same names, before and after an edit.
        const auto property = [&](const QString &category, const QString &name,
                                  const QString &field) {
            ObjectProperty found;
            if (const auto *service = qobject_cast<IObjectProperties *>(host->lifetime()))
                for (const auto &item :
                     service->objectProperties(events->primarySession, category, name))
                    if (item.name == field)
                        found = item;
            return found;
        };
        const auto invert = property("node", "J1", "invertElev");
        checks["objectPropertyBefore"] =
            invert.writable && qAbs(invert.value.toDouble() - before) < 1e-9;
        checks["objectPropertyReadOnly"] = !property("node", "J1", "nodeKind").writable
                                           && !property("node", "J1", "nodeKind").choices.isEmpty();
        checks["objectPropertyUnknown"] = property("node", "no such node", "invertElev").name.isEmpty();
        auto mediated = instance->edit("Conformance mediated edit", &error);
        if (!mediated) {
            finish(report, checks, error);
            return;
        }
        checks["mediatedWrite"] =
            mediated->setAttribute("node", "J1", "invertElev", before + 3., &error);
        checks["mediatedCommit"] = mediated->commit(&error);
        mediated.reset();
        checks["objectPropertyAfter"] =
            qAbs(property("node", "J1", "invertElev").value.toDouble() - before - 3.) < 1e-9;
        borrowed = instance->acquireLease(LeaseKind::Read, &error);
        swmm_node_get_invert_elev(borrowed->engine(), swmm_node_index(borrowed->engine(), "J1"),
                                  &after);
        checks["mediatedValue"] = qAbs(after - before - 3.) < 1e-9;
        borrowed.reset();
        auto aborted = instance->nativeEdit("Conformance abort", &error);
        swmm_node_set_invert_elev(aborted->engine(), swmm_node_index(aborted->engine(), "J1"),
                                  before + 9.);
        checks["abort"] = aborted->abort(&error);
        aborted.reset();
        borrowed = instance->acquireLease(LeaseKind::Read, &error);
        swmm_node_get_invert_elev(borrowed->engine(), swmm_node_index(borrowed->engine(), "J1"),
                                  &after);
        checks["abortRestored"] = qAbs(after - before - 3.) < 1e-9;
        borrowed.reset();
        derived->factor = 3.;
        instance->refreshAttributeProvider("derived");
        checks["computedValueRefreshed"] =
            qAbs(instance->attributes("node", "J1").value(derivedKey).toDouble() - after * 3.) <
            1e-9;
        instance->unregisterAttributeProvider("derived");
        checks["computedProviderUnregistered"] =
            !instance->attributes("node", "J1").contains(derivedKey);
        instance->registerAttributeProvider("derived", derived, derived, &error);
        delete derived;
        checks["computedGuardCleanup"] = !instance->attributes("node", "J1").contains(derivedKey);
        auto *closeProvider = new DerivedModelAttributes(host->lifetime());
        checks["computedProviderBeforeClose"] =
            instance->registerAttributeProvider("derived", closeProvider, closeProvider, &error);
        const auto snapshot = instance->snapshot(&error);
        checks["snapshotExists"] = !snapshot.isEmpty() && QFile::exists(snapshot);
        auto *project = instance->project();
        project->setExtensionData({{"previewMode", "viewport"}});
        checks["projectData"] = project->extensionData()["previewMode"].toString() == "viewport";
        const auto projectPath = project->path();
        const auto extensionData = project->extensionData();
        const auto recovery = project->autosave(&error);
        events->recoveryPath = recovery;
        checks["autosaveExists"] = !recovery.isEmpty() && QFile::exists(recovery);
        checks["autosaveKeepsProjectPath"] = project->path() == projectPath;
        checks["autosaveKeepsExtensionState"] = project->extensionData() == extensionData;
        QFile recovered(recovery);
        if (recovered.open(QIODevice::ReadOnly)) {
            const auto saved = QJsonDocument::fromJson(recovered.readAll()).object();
            const auto session = saved["sessions"].toArray().first().toObject();
            checks["autosaveExtensionData"] = session["extensions"]
                                                  .toObject()["org.openswmm.model-conformance"]
                                                  .toObject()["previewMode"]
                                                  .toString() == "viewport";
            checks["autosaveSnapshotReference"] = QFile::exists(
                QFileInfo(recovery).absoluteDir().filePath(session["inpPath"].toString()));
        }
        checks["dialogCommandDiscovery"] = !host->dialogs()->ids().isEmpty();
        checks["unknownDialogRefused"] = !host->dialogs()->open("missing.command");
        checks["invalidProfileRefused"] = !host->plots()->profile(instance, {"J1", "missing"});
        const auto boundary = project->viewportBoundary(&error);
        checks["viewportBoundary"] = boundary["type"].toString() == "Polygon";
        checks["viewportResizeNotified"] = false;
        for (auto *widget : instance->lifetime()->findChildren<QWidget *>()) {
            if (!widget->inherits("MapCanvas"))
                continue;
            const auto size = widget->size();
            const int notices = events->viewportNotices;
            widget->resize(size.width() + 137, size.height());
            const auto resized = project->viewportBoundary(&error);
            checks["viewportResizeNotified"] =
                resized != boundary && events->viewportNotices > notices;
            const int afterResize = events->viewportNotices;
            widget->resize(widget->width() * 2, widget->height() * 2);
            checks["unchangedViewportNotRepeated"] = project->viewportBoundary(&error) == resized &&
                                                     events->viewportNotices == afterResize;
            widget->resize(size);
            checks["typedViewportMatchesLegacy"] =
                events->typedViewportNotices == events->viewportNotices;
            break;
        }
        if (qEnvironmentVariableIsSet("SDK_TYPED_CONSUMERS")) {
            for (const auto &id : {QStringLiteral("org.openswmm.events-example"),
                                   QStringLiteral("org.openswmm.events-second")}) {
                auto *label = host->ui()->mainWindow()->findChild<QLabel *>(
                    QStringLiteral("ext.%1.events-status").arg(id));
                checks["typedConsumerLoaded:" + id] =
                    label && label->property("typedEvents").toULongLong() == 1 &&
                    label->property("adapterEvents").toULongLong() == 1;
            }
        }
        const auto layerId =
            project->addFeatureLayer(QFileInfo(report).absoluteDir().filePath("boundary.geojson"),
                                     "Download boundary", &error);
        checks["featureLayerAdded"] = !layerId.isEmpty();
        exerciseViewLayers(instance, layerId, checks, events);
        const auto features = project->boundaryFeatures(layerId);
        checks["boundaryFeatureListed"] = features.size() == 1;
        QJsonObject polygon;
        if (!features.isEmpty())
            polygon =
                project->boundaryPolygon(layerId, features.first()["id"].toLongLong(), &error);
        checks["multipartBoundary"] = polygon["type"].toString() == "MultiPolygon" &&
                                      polygon["coordinates"].toArray().size() == 2;
        checks["boundaryHolesPreserved"] =
            !polygon.isEmpty() && polygon["coordinates"].toArray().first().toArray().size() == 2;
        const auto layerCount = project->layers().size();
        const QJsonObject site{
            {"type", "Feature"},
            {"geometry", QJsonObject{{"type", "Point"}, {"coordinates", QJsonArray{-76., 40.}}}}};
        const QJsonObject footprint{{"type", "Feature"}, {"geometry", polygon}};
        checks["previewOverlay"] = project->showPreview(
            {{"type", "FeatureCollection"}, {"features", QJsonArray{site, footprint}}}, &error);
        project->clearPreview();
        checks["previewIsTransient"] = project->layers().size() == layerCount;
        if (!events->activitySource || !events->activityControls) {
            finish(report, checks, "The activity source or controls are unavailable.");
            return;
        }
        const auto runGeneration = sessionState(*events, events->primarySession).loadGeneration;
        checks["activityStaleGenerationStartRefused"] =
            events->activityControls
                ->startRunAttempt(events->primarySession, runGeneration + 1, &error)
                .isNull() &&
            !error.isEmpty();
        events->firstRunAttempt = events->activityControls->startRunAttempt(events->primarySession,
                                                                            runGeneration, &error);
        const auto acceptedRun = processState(*events, events->firstRunAttempt);
        const int job = acceptedRun.rowId;
        checks["scriptedRunStarted"] = job >= 0;
        checks["nativeRunHasSourceIssuedIdentity"] =
            !events->firstRunAttempt.isNull() &&
            acceptedRun.operationId == events->firstRunAttempt &&
            acceptedRun.kind == ProcessKind::Run &&
            acceptedRun.sessionId == events->primarySession &&
            acceptedRun.loadGeneration == runGeneration;
        if (job < 0) {
            finish(report, checks, error);
            return;
        }
        auto *completed = new QTimer(host->lifetime());
        completed->setInterval(100);
        auto attempts = std::make_shared<int>(0);
        auto repeated = std::make_shared<bool>(false);
        connect(
            completed, &QTimer::timeout, host->lifetime(),
            [host, instance, job, completed, report, checks, attempts, repeated, events]() mutable {
                if (++*attempts > 400) {
                    completed->stop();
                    finish(report, checks, "The scripted run did not finish.");
                    return;
                }
                for (const auto &run : host->runRegistry()->runs()) {
                    if (run["id"].toInt() != job || run["status"].toString() == "running" ||
                        run["status"].toString() == "idle")
                        continue;
                    const auto activeAttempt =
                        *repeated ? events->secondRunAttempt : events->firstRunAttempt;
                    if (!processState(*events, activeAttempt).isTerminal() ||
                        activityCount(*events, activeAttempt,
                                      ActivityEventKind::OperationFinished) == 0)
                        return;
                    completed->stop();
                    if (!*repeated) {
                        checks["firstNativeAttemptSucceeded"] =
                            run["status"].toString() == "success" &&
                            successfulNativeAttempt(*events, activeAttempt, job);
                        events->firstRunState = processState(*events, activeAttempt);
                        QString error;
                        checks["settledNativeCancellationRefused"] =
                            !events->activityControls->cancelOperation(activeAttempt, &error) &&
                            !error.isEmpty();
                        bool overwriteAccepted = false;
                        events->secondRunAttempt =
                            repeatNativeRun(*events, overwriteAccepted, &error);
                        const auto second = processState(*events, events->secondRunAttempt);
                        checks["secondNativeAttemptUsesNewUuidAndSameRow"] =
                            !events->secondRunAttempt.isNull() &&
                            events->secondRunAttempt != events->firstRunAttempt &&
                            second.rowId == job && second.sessionId == events->primarySession;
                        checks["nativeRepeatUsesNormalOverwritePrompt"] = overwriteAccepted;
                        checks["supersededNativeAttemptRetiresFromSnapshot"] =
                            processState(*events, events->firstRunAttempt).operationId.isNull();
                        checks["staleNativeCancellationCannotRetargetRow"] =
                            !events->activityControls->cancelOperation(events->firstRunAttempt,
                                                                       &error) &&
                            !error.isEmpty() && !second.cancelRequested;
                        if (events->secondRunAttempt.isNull()) {
                            finish(report, checks, error);
                            return;
                        }
                        *repeated = true;
                        completed->start();
                        return;
                    }
                    checks["secondNativeAttemptSucceeded"] =
                        successfulNativeAttempt(*events, events->secondRunAttempt, job);
                    checks["supersededNativeTerminalHistoryRetained"] =
                        events->firstRunState.phase == ProcessPhase::Succeeded &&
                        activityCount(*events, events->firstRunAttempt,
                                      ActivityEventKind::OperationFinished) == 1 &&
                        activityCount(*events, events->firstRunAttempt,
                                      ActivityEventKind::OperationRemoved) == 1;
                    checks["activityObservationsOrdered"] = events->activityOrdered;
                    checks["runInsertionNotified"] =
                        events->insertions > 0 && events->insertionsNotified;
                    checks["scriptedRunSucceeded"] = run["status"].toString() == "success";
                    checks["resultsMetadata"] = !instance->results().isEmpty();
                    const auto variables = host->plots()->variables(instance, "node");
                    checks["plotVariableDiscovery"] = !variables.isEmpty();
                    if (!variables.isEmpty())
                        checks["timeSeriesPlot"] = host->plots()->timeSeries(
                            instance, "node", "J1", variables.first()["key"].toString());
                    checks["profilePlot"] = host->plots()->profile(instance, {"J1", "O1"});
                    QTimer::singleShot(
                        400, host->lifetime(),
                        [host, instance, job, report, checks, events]() mutable {
                            exerciseResultViews(checks, events);
                            exerciseViewConsumers(host, checks, events);
                            exerciseDataPreview(
                                host, instance, checks, events,
                                [host, instance, job, report, events](QJsonObject checks) mutable {
                                    verifyViewObservations(host, checks, events);
                                    QUuid recoveryOperation;
                                    int recoveryCollections = 0;
                                    for (const auto &request : events->beforeSaves) {
                                        if (request.sessionId == events->primarySession &&
                                            request.kind == SaveKind::Recovery) {
                                            ++recoveryCollections;
                                            recoveryOperation = request.operationId;
                                        }
                                    }
                                    int recoveryStarts = 0;
                                    int recoveryFinishes = 0;
                                    bool recoverySucceeded = false;
                                    for (const auto &state : events->states) {
                                        if (state.session.sessionId != events->primarySession ||
                                            state.save.operationId != recoveryOperation ||
                                            state.save.kind != SaveKind::Recovery)
                                            continue;
                                        if (state.kind == StateEventKind::SaveStarted)
                                            ++recoveryStarts;
                                        if (state.kind == StateEventKind::SaveFinished) {
                                            ++recoveryFinishes;
                                            recoverySucceeded =
                                                state.save.outcome == SaveOutcome::Succeeded &&
                                                state.save.error.isEmpty() &&
                                                samePath(state.save.targetPath,
                                                         events->recoveryPath);
                                        }
                                    }
                                    checks["recoveryHasOneCorrelatedTerminal"] =
                                        !recoveryOperation.isNull() && recoveryCollections == 1 &&
                                        recoveryStarts == 1 && recoveryFinishes == 1 &&
                                        recoverySucceeded;
                                    if (qEnvironmentVariableIsSet("SDK_LIFECYCLE_CONSUMER")) {
                                        auto *label = host->ui()->mainWindow()->findChild<QLabel *>(
                                            "ext.org.openswmm.lifecycle-example.lifecycle-status");
                                        const int expected =
                                            qEnvironmentVariableIsSet("SDK_EV2_MULTI_MODEL") ? 2
                                                                                             : 1;
                                        checks["lifecycleConsumerLoaded"] = bool(label);
                                        checks["lifecycleConsumerObservedReady"] =
                                            label &&
                                            label->property("readyEvents").toInt() >= expected &&
                                            label->property("queuedEvents").toInt() > 0 &&
                                            label->property("sessionCount").toInt() == expected &&
                                            label->property("lastSequence").toULongLong() >
                                                label->property("snapshotWatermark").toULongLong();
                                        checks["lifecycleConsumerCollectedSave"] =
                                            label && label->property("beforeSaves").toInt() > 0;
                                    }
                                    const auto identity = instance->id();
                                    const int beforeRemoval = events->runNotices;
                                    instance->lifetime()->deleteLater();
                                    QTimer::singleShot(
                                        250, host->lifetime(),
                                        [host, instance, identity, job, report, checks, events,
                                         beforeRemoval]() mutable {
                                            checks["closedFacadeIsInert"] = !instance->isOpen();
                                            checks["closedFacadeKeepsIdentity"] =
                                                instance->id() == identity;
                                            bool targetJobPresent = false;
                                            for (const auto &run : host->runRegistry()->runs())
                                                targetJobPresent |= run["id"].toInt() == job;
                                            checks["runRemovalNotified"] =
                                                !targetJobPresent &&
                                                events->runNotices > beforeRemoval;
                                            checks["lifecycleObservationsOrdered"] =
                                                events->ordered;
                                            checks["nativeTerminalHistorySurvivesModelClose"] =
                                                processState(*events, events->firstRunAttempt)
                                                    .operationId.isNull() &&
                                                processState(*events, events->secondRunAttempt)
                                                    .operationId.isNull() &&
                                                activityCount(
                                                    *events, events->firstRunAttempt,
                                                    ActivityEventKind::OperationFinished) == 1 &&
                                                activityCount(
                                                    *events, events->secondRunAttempt,
                                                    ActivityEventKind::OperationFinished) == 1 &&
                                                activityCount(
                                                    *events, events->secondRunAttempt,
                                                    ActivityEventKind::OperationRemoved) == 1;
                                            checks["activityObservationsOrderedAfterClose"] =
                                                events->activityOrdered;
                                            if (events->viewSource && events->controls) {
                                                checks["retiredViewSnapshotIsEmpty"] =
                                                    events->viewSource
                                                        ->viewSnapshot(events->primarySession)
                                                        .session.sessionId.isNull();
                                                auto stale = viewCommand(
                                                    *events, ViewCommandKind::SetLayerVisible,
                                                    events->boundaryAttachment);
                                                stale.loadGeneration = 1;
                                                QString error;
                                                checks["retiredViewCommandRefused"] =
                                                    !events->controls->executeViewCommand(stale,
                                                                                          &error) &&
                                                    !error.isEmpty();
                                            }
                                            if (events->stateSource) {
                                                checks["closedSessionDoesNotResolve"] =
                                                    !events->stateSource->resolveSession(
                                                        events->primarySession) &&
                                                    sessionState(*events, events->primarySession)
                                                        .sessionId.isNull();
                                                int closed = 0;
                                                for (const auto &state : events->states)
                                                    if (state.session.sessionId ==
                                                            events->primarySession &&
                                                        state.kind == StateEventKind::SessionClosed)
                                                        ++closed;
                                                checks["oneAuthoritativeSessionClosed"] =
                                                    closed == 1;
                                                if (closed != 1 || !checks.value(
                                                        "nativeTerminalHistorySurvivesModelClose").toBool())
                                                    qWarning() << "Closure observations" << "session closed" << closed
                                                        << "first finishes" << activityCount(*events,
                                                            events->firstRunAttempt, ActivityEventKind::OperationFinished)
                                                        << "second finishes" << activityCount(*events,
                                                            events->secondRunAttempt, ActivityEventKind::OperationFinished)
                                                        << "second removals" << activityCount(*events,
                                                            events->secondRunAttempt, ActivityEventKind::OperationRemoved)
                                                        << "states" << events->states.size()
                                                        << "activities" << events->activities.size();
                                                if (qEnvironmentVariableIsSet(
                                                        "SDK_EV2_MULTI_MODEL")) {
                                                    const auto other = sessionState(
                                                        *events, events->survivingSession);
                                                    auto *survivor =
                                                        events->stateSource->resolveSession(
                                                            events->survivingSession);
                                                    checks["duplicateUuidSurvivorRemainsReady"] =
                                                        other.status == SessionStatus::Ready &&
                                                        survivor && survivor != instance &&
                                                        survivor->isOpen() &&
                                                        survivor->id() == identity;
                                                }
                                            }
                                            if (qEnvironmentVariableIsSet(
                                                    "SDK_LIFECYCLE_CONSUMER")) {
                                                auto *label =
                                                    host->ui()->mainWindow()->findChild<QLabel *>(
                                                        "ext.org.openswmm.lifecycle-example.lifecycle-status");
                                                checks["lifecycleConsumerRefreshesAfterClose"] =
                                                    label &&
                                                    label->property("sessionCount").toInt() ==
                                                        (qEnvironmentVariableIsSet(
                                                             "SDK_EV2_MULTI_MODEL")
                                                             ? 1
                                                             : 0);
                                            }
                                            finish(report, checks);
                                        });
                                });
                        });
                    return;
                }
            });
        completed->start();
    }
    int mAttempts = 0; ///< Bounded startup polling avoids hanging an unsuccessful GUI load.
};
#include "modelconformance.moc"
