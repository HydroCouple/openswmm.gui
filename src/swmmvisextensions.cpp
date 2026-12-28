#include "plugins/extensiontoolruns.h"
#include "plugins/extensionstateregistry.h"
#include "ui/panels/layertreepanel.h"
#include "map/mapcanvas.h"
#include "layers/openswmmvislayer.h"
/**
 * @file swmmvisextensions.cpp
 * @brief Application registration of native GUI extensions and UI bridges.
 * @details Connects public ribbon/action contributions to the existing compact toolbar and command registry, then installs guarded model facades. Safe mode skips all native extension initialization.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#if __has_include(<openswmm/engine/openswmm_abi_tag.h>)
#include <openswmm/engine/openswmm_abi_tag.h>
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_process_components.h>
#endif
#include "ui_swmmvis.h"
#include "plugins/extensionmanager.h"
#include "plugins/componentstore.h"
#include "plugins/installedcomponents.h"
#include "plugins/registryinstaller.h"
#include "plugins/registryservice.h"
#include "plugins/useraiconnections.h"
#include "plugins/extensionsharedribbon.h"
#include "plugins/guiextensionhost.h"
#include "plugins/extensionmodelaccess.h"
#include "plugins/extensiontimeseriesaccess.h"
#include "plugins/extensionactivityui.h"
#include "ui/actionregistry.h"
#include "ui/theme/iconfactory.h"
#include "ui/toolbars/compacttoolbarcontroller.h"
#include "ui/toolbars/ribbongroup.h"
#include "ui/toolbars/ribboncompactor.h"
#include "simulation/simulationstatusmodel.h"
#include "simulation/simulationrunner.h"
#include "layers/swmmresultslayer.h"
#include "layers/swmm2dresultslayer.h"
#include "animation/animationcontroller.h"
#include "plugins/extensionresultsreader.h"
#include "plugins/extensionviewaccess.h"
#include "plot/swmmoutrunlayer.h"
#include "plot/profilerouter.h"
#include "history/scenarioservice.h"
#include <QDir>
#include <QFileInfo>
#include <QApplication>
#include <QStatusBar>
#include <QToolBar>

namespace
{
/** @brief Resolve a public model facade without exposing project-window types to clients. */
SWMMVisProjectWindow *modelWindow(OpenSWMM::Sdk::IModelInstance *instance)
{
    return instance && instance->isOpen()
               ? qobject_cast<SWMMVisProjectWindow *>(instance->lifetime())
               : nullptr;
}
/** @brief Map public SDK category tokens to the existing result object kinds. */
openswmmvis::plot::ObjectRef::Kind plotKind(const QString &category)
{
    using Kind = openswmmvis::plot::ObjectRef::Kind;
    if (category == "node")
        return Kind::Node;
    if (category == "link")
        return Kind::Link;
    if (category == "subcatchment")
        return Kind::Subcatch;
    if (category == "system")
        return Kind::System;
    return Kind::Unknown;
}
/** @brief Classify an existing built-in action using the native dialog-caption convention.
 * @param[in] id Registered native command identity.
 * @param[in] action Borrowed native action, possibly null.
 * @return True for a non-extension command whose current caption advertises a dialog. */
bool isDialogCommand(const QString &id, const QAction *action)
{
    return action && !id.startsWith("ext.") &&
           (action->text().endsWith(QChar(0x2026)) || action->text().endsWith("..."));
}
/** @brief Enumerate built-in actions advertising a dialog; extension actions are excluded. */
QStringList dialogCommandIds()
{
    auto *registry = openswmmvis::ui::ActionRegistry::instance();
    QStringList ids;
    for (const auto &id : registry->registeredIds()) {
        auto *action = registry->action(id);
        if (isDialogCommand(id, action))
            ids.append(id);
    }
    return ids;
}
}

void SWMMVis::configureExtensionActivityBridge(openswmmvis::ExtensionUiBridge &bridge)
{
    bridge.logMessage = [this](const QString &level, const QString &message) {
        const auto severity = level.compare("error", Qt::CaseInsensitive) == 0
                                  ? OpenSWMMVisLogMessage::Error
                              : level.compare("warning", Qt::CaseInsensitive) == 0 ||
                                        level.compare("warn", Qt::CaseInsensitive) == 0
                                  ? OpenSWMMVisLogMessage::Warning
                                  : OpenSWMMVisLogMessage::Information;
        onLogMessage(message, severity);
    };
    bridge.progressChanged = [this](const QUuid &operationId, const QString &title,
                                    double fraction, const QString &stage) {
        mExtensionProgress.insert(operationId, {title, fraction, stage});
        applyProgressBarState();
    };
    bridge.progressFinished = [this](const QUuid &operationId) {
        mExtensionProgress.remove(operationId);
        applyProgressBarState();
    };
}

void SWMMVis::initializeExtensions()
{
    using namespace openswmmvis;
    using namespace openswmmvis::ui;
    using namespace OpenSWMM::Sdk;
    ensureActivityWindowId(this);
    ToolRunStore::forWindow(this)->setLayerNavigator([this](const ToolResult &result, bool activate) {
        auto *registry = ExtensionStateRegistry::instance();
        const auto session = registry->session(result.sessionId);
        auto *project = qobject_cast<SWMMVisProjectWindow *>(registry->ownerForSession(result.sessionId));
        if (!project || !ui->mdiAreaCentral->subWindowList().contains(project) ||
            session.status != SessionStatus::Ready || session.loadGeneration != result.loadGeneration ||
            result.layerSessionId.isNull() || !project->canvas())
            return false;
        int matches = 0;
        bool attached = false;
        for (const auto &layer : registry->viewSnapshot(result.sessionId).layers) {
            if (layer.layerId == result.layerId)
                ++matches;
            if (layer.layerSessionId == result.layerSessionId && layer.layerId == result.layerId)
                attached = true;
        }
        if (!attached || matches != 1)
            return false;
        QPointer<OpenSWMMVisLayer> target;
        int nativeMatches = 0;
        for (auto *layer : project->canvas()->layers())
            if (layer->layerId() == result.layerId) {
                target = layer;
                ++nativeMatches;
            }
        if (!target || nativeMatches != 1)
            return false;
        if (activate) {
            const QPointer<SWMMVisProjectWindow> guard(project);
            ui->mdiAreaCentral->setActiveSubWindow(project);
            const auto current = registry->session(result.sessionId);
            if (!guard || !target || current.status != SessionStatus::Ready ||
                current.loadGeneration != result.loadGeneration ||
                !guard->canvas() || !guard->canvas()->layers().contains(target) ||
                !mLayerTreePanel || !mLayerTreePanel->focusLayer(target))
                return false;
            ui->dockWidgetSWMMLayers->show();
            ui->dockWidgetSWMMLayers->raise();
        }
        return true;
    });
    const QPointer<ExtensionSharedRibbon> sharedRibbon = new ExtensionSharedRibbon(this, mCompactToolbar);
    auto *manager = ExtensionManager::instance();
#ifdef OPENSWMM_ENGINE_ABI_TAG
    manager->setEngineRuntimeAbiTag(QString::fromUtf8(swmm_engine_abi_tag()));
#endif
#ifdef OPENSWMM_ENGINE_COMPATIBILITY_KEY
    // What a listing's compiled files are compared with before one is offered for installation.
    openswmmvis::RegistryHost::setEngineCompatibilityKey(QString::fromUtf8(swmm_engine_compatibility_key()));
#endif
    const bool safe = QCoreApplication::arguments().contains("--no-extensions") ||
                      QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier);
    // Before anything is loaded: what an update replaced is deleted, and what the registry has
    // revoked is moved out of use and named. No request is made; the kept catalogue is read.
    auto *installedStore = openswmmvis::ComponentStore::instance();
    installedStore->sweepSuperseded();
    const auto switchedOff = openswmmvis::RegistryInstaller::applyRevocations(
        openswmmvis::RegistryService::instance(), installedStore);
    for (const auto &sentence : switchedOff)
        onLogMessage(sentence, OpenSWMMVisLogMessage::Warning);
    if (!switchedOff.isEmpty())
        statusBar()->showMessage(tr("%n installed plugin(s) were switched off because the registry "
                                    "revoked them. See Tools, Plugins, Updates.",
                                    nullptr, static_cast<int>(switchedOff.size())),
                                 20000);
    // Installed components reach the engine this process hosts: model components through its
    // component search path, compute backends through its backend search path, file-format
    // plugins through its plugin search path. Only a version
    // whose folder still matches its receipt is handed over, because the engine may load every
    // library it finds there. With nothing installed, nothing is scanned.
    const auto handed = openswmmvis::InstalledComponents::read(*installedStore);
    for (const auto &sentence : handed.withheld)
        onLogMessage(sentence, OpenSWMMVisLogMessage::Warning);
    for (const auto &folder : handed.componentFolders) {
        const int code = swmm_component_search_path_add(QDir::toNativeSeparators(folder).toUtf8().constData());
        // SWMM_ERR_PLUGIN: this engine was built without the component layer.
        if (code != SWMM_OK && code != SWMM_ERR_PLUGIN)
            onLogMessage(tr("The engine did not accept the installed component folder %1.").arg(folder),
                         OpenSWMMVisLogMessage::Warning);
    }
    if (!handed.backendFolders.isEmpty())
        qputenv("OPENSWMM_GPU_PLUGIN_PATH",
                handed.backendSearchPath(qEnvironmentVariable("OPENSWMM_GPU_PLUGIN_PATH")).toLocal8Bit());
    // Read by each engine, and each file-format listing, made after this point. An engine
    // without a plugin search path does not read the variable.
    if (!handed.ioPluginFolders.isEmpty())
        qputenv("OPENSWMM_PLUGIN_PATH",
                handed.ioPluginSearchPath(qEnvironmentVariable("OPENSWMM_PLUGIN_PATH")).toLocal8Bit());
    manager->start(
        [this, sharedRibbon](const QString &id) -> std::unique_ptr<ExtensionHost> {
            ExtensionUiBridge bridge;
            configureExtensionActivityBridge(bridge);
            bridge.addTab = [this](const RibbonTabSpec &spec,
                                   const QHash<QString, QPointer<QAction>> &actions) {
                if (!mCompactToolbar || mCompactToolbar->tabIds().contains(spec.id))
                    return false;
                auto *bar = new QToolBar(spec.title, this);
                bar->setObjectName(spec.id);
                for (const auto &groupSpec : spec.groups) {
                    auto *group = new RibbonGroup(groupSpec.caption, bar);
                    for (const auto &actionId : groupSpec.actionIds)
                        group->addAction(actions.value(actionId));
                    bar->addWidget(group);
                }
                mCompactToolbar->addTab(spec.id, spec.title, {bar}, spec.contextual);
                const auto groups = bar->findChildren<RibbonGroup *>(Qt::FindDirectChildrenOnly);
                if (!groups.isEmpty())
                    new RibbonCompactor(bar, groups);
                return true;
            };
            bridge.removeTab = [this](const QString &id) {
                const auto bars = mCompactToolbar->toolbarsForTab(id);
                mCompactToolbar->removeTab(id);
                qDeleteAll(bars);
            };
            bridge.addSharedTab = [sharedRibbon, id](const SharedRibbonTabSpec &spec,
                const QHash<QString, QPointer<QAction>> &actions, QString *error) {
                return sharedRibbon && sharedRibbon->add(id, spec, actions, error);
            };
            bridge.removeSharedTab = [sharedRibbon, id](const QString &localId) {
                if (sharedRibbon)
                    sharedRibbon->remove(id, localId);
            };
            bridge.addAction = [](const QString &id, QAction *action) {
                ActionRegistry::instance()->registerExtensionAction(id, action);
            };
            bridge.removeAction = [](const QString &id) {
                ActionRegistry::instance()->unregisterExtensionAction(id);
            };
            bridge.documentIcon = [] {
                return openswmmvis::ui::IconFactory::icon(QStringLiteral("ExtensionDocument"));
            };
            bridge.runs = [this]() {
                QList<QVariantMap> rows;
                const QStringList statuses{"idle", "running", "success", "failed", "cancelled"};
                for (int row = 0; mSimStatusModel && row < mSimStatusModel->rowCount(); ++row) {
                    const auto *job = mSimStatusModel->jobRecord(mSimStatusModel->jobIdForRow(row));
                    if (!job)
                        continue;
                    rows.append({{"id", job->id},
                                 {"name", job->instanceName},
                                 {"inputPath", job->inpPath},
                                 {"engineVersion", job->engineVersion},
                                 {"status", statuses.value(static_cast<int>(job->status))},
                                 {"progress", job->progress},
                                 {"start", job->startedAt},
                                 {"end", job->finishedAt},
                                 {"errorCode", job->errorCode},
                                 {"error", job->errorMessage},
                                 {"warnings", job->warnings},
                                 {"runoffErrorPercent", job->runoffErrPct},
                                 {"routingErrorPercent", job->routingErrPct},
                                 {"twoDErrorPercent", job->twoDErrPct}});
                }
                return rows;
            };
            bridge.startRun = [this](IModelInstance *instance, QString *error) {
                auto *window = modelWindow(instance);
                if (!window || window->isUntitled()) {
                    if (error)
                        *error = tr("Save an open model before starting a run.");
                    return -1;
                }
                if (!window->property("extensionWriteLease").toString().isEmpty() ||
                    window->property("extensionReadLeases").toInt() ||
                    window->property("extensionRunCount").toInt()) {
                    if (error)
                        *error = tr("The model is locked by an extension lease or an active run.");
                    return -1;
                }
                if (window->hasChanges() && !window->save(error))
                    return -1;
                ui->mdiAreaCentral->setActiveSubWindow(window);
                onRunSimulation();
                const int job = mSimStatusModel->ensureJobForModel(window, window->windowTitle(),
                                                                   window->modelFilePath(),
                                                                   window->engineVersion());
                if (!mActiveRunners.contains(job)) {
                    if (error)
                        *error = tr(
                            "The run did not start; review Simulation Status and application messages.");
                    return -1;
                }
                return job;
            };
            bridge.cancelRun = [this](int id) {
                if (auto *runner = mActiveRunners.value(id))
                    requestRunCancellation(runner->property("extensionRunAttemptId").toUuid());
            };
            bridge.startRunAttempt = [this](const QUuid &sessionId, quint64 generation,
                                             QString *error) {
                return startRunAttemptForSession(sessionId, generation, error);
            };
            bridge.cancelRunAttempt = [this](const QUuid &operationId, QString *error) {
                return requestRunCancellation(operationId, error);
            };
            bridge.startModelRun = [this](const OpenSWMM::Sdk::RunRequest &request,
                                          QString *error) { return startModelRun(request, error); };
            bridge.runArtifacts = [this](const QUuid &operationId) {
                return runArtifacts(operationId);
            };
            bridge.openResults = [](const QString &path, QString *error) {
                return openswmmvis::openResultsCursor(path, error);
            };
            bridge.registerRunParticipant = [this](const QString &pluginId, const QUuid &sessionId,
                                                   IRunParticipant *participant, QObject *context,
                                                   double interval, QString *error) {
                return registerRunParticipant(pluginId, sessionId, participant, context, interval,
                                              error);
            };
            bridge.unregisterRunParticipant = [this](const QUuid &sessionId,
                                                     IRunParticipant *participant) {
                unregisterRunParticipant(sessionId, participant);
            };
            bridge.attachResults = [this](const QUuid &sessionId, quint64 loadGeneration,
                                          const QString &path, QString *error) {
                return attachResultsFile(sessionId, loadGeneration, path, error);
            };
            bridge.openModelFile = [this](const QString &path, QString *error) {
                return openModelFile(path, error);
            };
            bridge.scenarioState = [this](const QUuid &sessionId) {
                return scenarioStateForSession(sessionId);
            };
            bridge.createScenario =
                [this](const QUuid &sessionId, const QString &name, const QString &description,
                       std::function<void(const OpenSWMM::Sdk::ScenarioResult &)> done,
                       QString *error) {
                    return createScenarioForSession(sessionId, name, description, std::move(done),
                                                    error);
                };
            bridge.commitScenario =
                [this](const QUuid &sessionId, const QString &message,
                       std::function<void(const OpenSWMM::Sdk::ScenarioResult &)> done,
                       QString *error) {
                    return commitScenarioForSession(sessionId, message, std::move(done), error);
                };
            bridge.plotVariables = [](IModelInstance *instance, const QString &category) {
                QList<QVariantMap> values;
                auto *window = modelWindow(instance);
                const auto kind = plotKind(category);
                if (!window || !window->activeResultsLayer() ||
                    kind == openswmmvis::plot::ObjectRef::Kind::Unknown)
                    return values;
                const openswmmvis::plot::SwmmOutRunLayer source(window->activeResultsLayer());
                const int flowUnits = window->activeResultsLayer()->flowUnits();
                for (const auto &descriptor : source.resultDescriptorsForKind(kind))
                    values.append(
                        {{"key", openswmmvis::plot::sdkVariableKey(descriptor)},
                         {"label", descriptor.label()},
                         {"units", openswmmvis::plot::sdkVariableUnits(descriptor, flowUnits)}});
                return values;
            };
            bridge.timeSeries = [this](IModelInstance *instance, const QString &category,
                                       const QString &name, const QString &key) {
                auto *window = modelWindow(instance);
                const auto kind = plotKind(category);
                if (!window || !window->activeResultsLayer() ||
                    kind == openswmmvis::plot::ObjectRef::Kind::Unknown)
                    return false;
                const openswmmvis::plot::SwmmOutRunLayer source(window->activeResultsLayer());
                for (const auto &descriptor : source.resultDescriptorsForKind(kind)) {
                    if (openswmmvis::plot::sdkVariableKey(descriptor) != key)
                        continue;
                    ui->mdiAreaCentral->setActiveSubWindow(window);
                    if (kind == openswmmvis::plot::ObjectRef::Kind::System) {
                        if (descriptor.isSpecies() || descriptor.isMeshVariable())
                            return false;
                        openComparisonPlotForSystemAttribute(descriptor.attr);
                    } else {
                        const auto type = category == "node"   ? SWMMObjectRef::Node
                                          : category == "link" ? SWMMObjectRef::Link
                                                               : SWMMObjectRef::Subcatchment;
                        if (instance->attributes(category, name).isEmpty())
                            return false;
                        openComparisonPlotForDescriptorOnLayer({type, name}, descriptor,
                                                               window->activeResultsLayer());
                    }
                    return true;
                }
                return false;
            };
            bridge.profile = [this](IModelInstance *instance, const QStringList &names) {
                auto *window = modelWindow(instance);
                if (!window || names.size() < 2)
                    return false;
                auto engine = window->modelLayer()->engine();
                ProfileRouter::Path path;
                for (const auto &name : names) {
                    const int node = swmm_node_index(engine, name.toUtf8().constData());
                    if (node < 0)
                        return false;
                    path.nodes.append(node);
                }
                for (qsizetype i = 1; i < path.nodes.size(); ++i) {
                    int found = -1;
                    for (int link = 0; link < swmm_link_count(engine); ++link) {
                        int from = -1, to = -1;
                        swmm_link_get_from_node(engine, link, &from);
                        swmm_link_get_to_node(engine, link, &to);
                        if ((from == path.nodes[i - 1] && to == path.nodes[i]) ||
                            (to == path.nodes[i - 1] && from == path.nodes[i])) {
                            found = link;
                            break;
                        }
                    }
                    if (found < 0)
                        return false;
                    path.linkIds.append(found);
                }
                ui->mdiAreaCentral->setActiveSubWindow(window);
                openProfilePlotFor(path);
                return true;
            };
            bridge.dialogIds = dialogCommandIds;
            bridge.dialogAction = [](const QString &id) -> QAction * {
                return dialogCommandIds().contains(id) ? ActionRegistry::instance()->action(id)
                                                       : nullptr;
            };
            bridge.watchDialogActions = [](QObject *context, std::function<void()> changed) {
                auto *registry = ActionRegistry::instance();
                auto *guard = new QObject(context);
                auto watched = std::make_shared<QHash<QString, QPointer<QAction>>>();
                auto eligible = std::make_shared<QHash<QString, bool>>();
                const auto notify = [guard = QPointer<QObject>(guard), changed] {
                    if (guard && changed)
                        changed();
                };
                const auto bind = [registry, guard, watched, eligible, notify] {
                    for (const auto &id : registry->registeredIds()) {
                        if (id.startsWith("ext."))
                            continue;
                        auto *action = registry->action(id);
                        if (!action || watched->value(id) == action)
                            continue;
                        watched->insert(id, action);
                        eligible->insert(id, isDialogCommand(id, action));
                        const QPointer<QAction> current(action);
                        QObject::connect(action, &QAction::changed, guard,
                            [registry, watched, eligible, notify, current, id] {
                                if (watched->value(id) != current)
                                    return;
                                const bool approved = current && registry->action(id) == current &&
                                                      isDialogCommand(id, current);
                                if (eligible->value(id) != approved) {
                                    eligible->insert(id, approved);
                                    notify();
                                }
                            });
                        QObject::connect(action, &QObject::destroyed, guard,
                            [watched, eligible, notify, id, current] {
                                if (watched->value(id) != current)
                                    return;
                                const bool approved = eligible->take(id);
                                watched->remove(id);
                                if (approved)
                                    notify();
                            });
                    }
                };
                bind();
                return QObject::connect(registry, &ActionRegistry::actionRegistered, guard,
                    [bind, notify] { bind(); notify(); });
            };
            bridge.openDialog = [](const QString &id) {
                if (!dialogCommandIds().contains(id))
                    return false;
                auto *action = ActionRegistry::instance()->action(id);
                if (!action || !action->isEnabled())
                    return false;
                action->trigger();
                return true;
            };
            bridge.ai = userAiConnections();
            auto host = std::make_unique<GuiExtensionHost>(
                id, ExtensionManager::instance()->manifest(), this, ui->mdiAreaCentral,
                std::move(bridge), &mSettings);
            installExtensionModelAccess(
                host.get(),
                [this]() {
                    QList<SWMMVisProjectWindow *> windows;
                    for (auto *sub : ui->mdiAreaCentral->subWindowList())
                        if (auto *window = qobject_cast<SWMMVisProjectWindow *>(sub);
                            window && !window->isClosing())
                            windows.append(window);
                    return windows;
                },
                [this]() { return activeProjectWindow(); });
            installExtensionTimeSeriesAccess(host.get());
            if (mSimStatusModel) {
                const auto runsChanged = [guard = QPointer<GuiExtensionHost>(host.get())]() {
                    if (guard)
                        guard->notify("runsChanged");
                };
                connect(mSimStatusModel, &QAbstractItemModel::dataChanged, host.get(), runsChanged);
                // New runs, warnings and project closure mutate row membership without
                // dataChanged. Publish only after the mutation so runs() sees its result.
                connect(mSimStatusModel, &QAbstractItemModel::rowsInserted, host.get(), runsChanged);
                connect(mSimStatusModel, &QAbstractItemModel::rowsRemoved, host.get(), runsChanged);
                connect(mSimStatusModel, &QAbstractItemModel::modelReset, host.get(), runsChanged);
            }
            return host;
        },
        safe);
}

SWMMVisProjectWindow *SWMMVis::projectWindowForSession(const QUuid &sessionId) const
{
    auto *registry = openswmmvis::ExtensionStateRegistry::instance();
    auto *window = registry
                       ? qobject_cast<SWMMVisProjectWindow *>(registry->ownerForSession(sessionId))
                       : nullptr;
    return window && isAncestorOf(window) && !window->isClosing() ? window : nullptr;
}

OpenSWMM::Sdk::ScenarioState SWMMVis::scenarioStateForSession(const QUuid &sessionId) const
{
    OpenSWMM::Sdk::ScenarioState out;
    auto *window = projectWindowForSession(sessionId);
    if (!window) {
        out.reason = tr("No open model has this session.");
        return out;
    }
    const auto *service = window->scenarioService();
    const openswmmvis::history::State &state = service->state();
    out.scenario = state.status.scenario;
    out.baseRevision = state.status.baseRevisionId;
    out.uncommitted = window->hasChanges() || state.status.dirty;
    for (const auto &ref : state.refs)
        if (ref.isScenario())
            out.scenarios << ref.name;
    if (!service->isAvailable())
        out.reason = service->unavailableReason();
    else if (!state.ok())
        out.reason = state.error;
    else if (state.status.baseRevisionId.isEmpty())
        out.reason = tr("The project has no revision yet: commit it first.");
    out.available = out.reason.isEmpty();
    return out;
}

bool SWMMVis::createScenarioForSession(
    const QUuid &sessionId, const QString &name, const QString &description,
    std::function<void(const OpenSWMM::Sdk::ScenarioResult &)> done, QString *error)
{
    auto *window = projectWindowForSession(sessionId);
    if (!window) {
        if (error)
            *error = tr("No open model has this session.");
        return false;
    }
    const QString base = window->scenarioService()->state().status.baseRevisionId;
    const QString trimmed = name.trimmed();
    return window->startToolScenario(
        trimmed, description,
        [trimmed, base, done](const openswmmvis::history::Result &r) {
            OpenSWMM::Sdk::ScenarioResult out;
            out.ok = r.ok();
            out.error = r.error;
            if (out.ok) {
                out.scenario = trimmed;
                out.revision = base;
            }
            if (done)
                done(out);
        },
        error);
}

bool SWMMVis::commitScenarioForSession(
    const QUuid &sessionId, const QString &message,
    std::function<void(const OpenSWMM::Sdk::ScenarioResult &)> done, QString *error)
{
    auto *window = projectWindowForSession(sessionId);
    if (!window) {
        if (error)
            *error = tr("No open model has this session.");
        return false;
    }
    const QPointer<SWMMVisProjectWindow> owner(window);
    return window->commitToolEdit(
        message,
        [owner, done](const openswmmvis::history::Result &r) {
            OpenSWMM::Sdk::ScenarioResult out;
            out.ok = r.ok();
            out.error = r.error;
            if (out.ok)
                out.revision = r.value;
            if (owner)
                out.scenario = owner->scenarioService()->state().status.scenario;
            if (done)
                done(out);
        },
        error);
}

QUuid SWMMVis::attachResultsFile(const QUuid &sessionId, quint64 loadGeneration,
                                 const QString &path, QString *error)
{
    const auto refuse = [error](const QString &text) {
        if (error)
            *error = text;
        return QUuid{};
    };
    if (error)
        error->clear();
    auto *registry = openswmmvis::ExtensionStateRegistry::instance();
    auto *window = registry
                       ? qobject_cast<SWMMVisProjectWindow *>(registry->ownerForSession(sessionId))
                       : nullptr;
    const auto state = registry ? registry->session(sessionId) : OpenSWMM::Sdk::ModelSessionState{};
    if (!window || !isAncestorOf(window) || window->isClosing() || !window->canvas() ||
        !window->modelLayer() || state.status != OpenSWMM::Sdk::SessionStatus::Ready ||
        state.loadGeneration != loadGeneration)
        return refuse(tr("The model generation is unavailable."));
    const QFileInfo file(path);
    if (!file.isFile())
        return refuse(tr("Results file does not exist: %1").arg(path));
    const QPointer<SWMMVisProjectWindow> owner(window);
    OpenSWMMVisLayer *attached = nullptr;
    if (file.suffix().compare(QLatin1String("out"), Qt::CaseInsensitive) == 0) {
        QString reason;
        if (!openswmmvis::plot::SwmmOutFile::open(path, &reason))
            return refuse(reason);
        // As a finished run attaches its binary output (the classic post-run open).
        const QString report = file.dir().filePath(file.completeBaseName() + ".rpt");
        SWMMResultsLayer *layer =
            findOrCreateResultsLayer(window, path, QFileInfo(report).isFile() ? report : QString());
        const QPointer<SWMMResultsLayer> guard(layer);
        if (!guard || !owner || owner->isClosing())
            return refuse(tr("The model's map closed while the results were attached."));
        if (!layer->hasOpenResults()) {
            QList<QString> warnings, errors;
            layer->closeResults();
            if (!guard || !layer->openResults(warnings, errors) || !guard || !owner)
                return refuse(errors.isEmpty() ? tr("Cannot open %1.").arg(path)
                                               : errors.join('\n'));
            layer->autoStretchColorRamp();
            if (!guard || !owner)
                return refuse(tr("The model's map closed while the results were attached."));
            owner->setActiveResultsLayer(layer);
            if (guard && owner == activeProjectWindow() && owner->activeResultsLayer() == layer)
                mAnimationController->setPrimaryLayer(layer);
        }
        attached = guard.data();
    } else {
        // As Add 2D Results attaches a surface output; an open file is focused, not added again.
        HDF5Mesh2DSource probe;
        if (!probe.open(path) || probe.triangleCount() <= 0)
            return refuse(tr("Cannot read a 2D surface output: %1").arg(path));
        maybeLoad2DResults(window, window->modelLayer()->modelFilePath(), path);
        if (!owner || owner->isClosing() || !owner->canvas())
            return refuse(tr("The model's map closed while the results were attached."));
        for (auto *layer : owner->canvas()->layers())
            if (auto *results = qobject_cast<SWMM2DResultsLayer *>(layer))
                if (auto *source = dynamic_cast<HDF5Mesh2DSource *>(results->source());
                    source && SimulationRunner::sameFilePath(source->path(), path))
                    attached = results;
    }
    auto *access = openswmmvis::ExtensionViewAccess::find(owner);
    const QUuid id = access && attached ? access->identity(attached) : QUuid{};
    return id.isNull() ? refuse(tr("The results were not attached to the map: %1").arg(path)) : id;
}
