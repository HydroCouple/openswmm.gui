/**
 * @file IScenarioService.hpp
 * @brief Scenarios of a GeoPackage project: a tool's edit in a scenario of its own.
 * @details Optional SDK 1.14 GUI-thread capability, discovered with qobject_cast on
 * ExtensionHost::lifetime(). A tool that changes the model, such as a design storm, can put its
 * change in a new scenario ("Design storm, 100-year, 24 h") instead of the current one, so the
 * change is recorded and can be compared with the scenario it started from:
 * createScenario() starts the scenario where the working copy is and makes it current, the tool
 * edits the model as usual through IModelInstance::edit(), and commit() records the edit as one
 * revision that names the tool. The new scenario starts from the model that is loaded, so the
 * model is not reloaded: the session and its load generation stay the same.
 * Existing vtables are unchanged.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUuid>

#include <functional>

/** @brief Frozen Qt identity for scenarios of a GeoPackage project. */
#define OPENSWMM_SCENARIO_SERVICE_IID "io.opensimulator.openswmm.IScenarioService/1.0"

namespace OpenSWMM::Sdk
{
/** @brief Copied scenario state of one open model. */
struct ScenarioState {
    bool available = false;   ///< A GeoPackage project with at least one revision.
    QString reason;           ///< Why scenarios are unavailable; empty when available.
    QString scenario;         ///< Current scenario, such as "Baseline".
    QString baseRevision;     ///< Revision the working copy started from.
    bool uncommitted = false; ///< Unsaved or uncommitted changes (see createScenario()).
    QStringList scenarios;    ///< Every scenario's name.
};

/** @brief Outcome of createScenario() or commit(). */
struct ScenarioResult {
    bool ok = false;  ///< True when the call wrote what it was asked to.
    QString error;    ///< Failure text; empty on success.
    QString scenario; ///< Current scenario afterwards.
    QString revision; ///< The new scenario's start (createScenario) or the new revision (commit).
};

/** @brief Scenario calls for extensions; GUI thread only. */
class IScenarioService
{
public:
    /** @brief Destroy an implementation; extensions borrow this host-owned service. */
    virtual ~IScenarioService() = default;
    /** @brief Copy one open model's scenario state.
     * @param[in] sessionId Model session from ISessionEvents.
     * @return The state; available is false for an unknown session, a model that is not a
     * GeoPackage project, or a project without a revision, with the reason. */
    virtual ScenarioState scenarioState(const QUuid &sessionId) const = 0;
    /** @brief Start a scenario where the working copy is and make it current.
     * @details Unsaved changes are saved first, as Switch scenario does; they may be no change
     * at all once saved. Uncommitted changes then fail the call: the tool asks the user to commit
     * or park them, or to apply its edit to the current scenario instead.
     * @param[in] sessionId Model session from ISessionEvents.
     * @param[in] loadGeneration Exact Ready generation from a current state snapshot.
     * @param[in] name New scenario's name; it must not be taken.
     * @param[in] description Optional description stored with the scenario.
     * @param[in] context Optional lifetime: @p done is dropped once it is destroyed.
     * @param[in] done Called once on the GUI thread when the scenario is current or the call
     * failed. The model is the one loaded, so the session and generation stay.
     * @param[out] error Refusal text.
     * @return False, with @p error, when nothing was started: the generation is not current and
     * Ready, scenarios are unavailable, the name is empty or taken, or the save failed. @p done
     * never runs then. */
    virtual bool createScenario(const QUuid &sessionId, quint64 loadGeneration, const QString &name,
                                const QString &description, QObject *context,
                                std::function<void(const ScenarioResult &)> done,
                                QString *error = nullptr) = 0;
    /** @brief Save the model and commit its changes to the current scenario as one revision.
     * @param[in] sessionId Model session from ISessionEvents.
     * @param[in] loadGeneration Exact Ready generation from a current state snapshot.
     * @param[in] summary First line of the revision's message.
     * @param[in] details Optional further lines.
     * @param[in] tool The tool's name, such as "Design storm builder". The message ends with a
     * line naming it and the extension.
     * @param[in] context Optional lifetime: @p done is dropped once it is destroyed.
     * @param[in] done Called once on the GUI thread with the new revision, or the failure; a
     * model with nothing to commit fails.
     * @param[out] error Refusal text.
     * @return False, with @p error, when nothing was started: the generation is not current and
     * Ready, scenarios are unavailable, or the summary is empty. @p done never runs then. */
    virtual bool commit(const QUuid &sessionId, quint64 loadGeneration, const QString &summary,
                        const QString &details, const QString &tool, QObject *context,
                        std::function<void(const ScenarioResult &)> done,
                        QString *error = nullptr) = 0;
};
} // namespace OpenSWMM::Sdk

Q_DECLARE_INTERFACE(OpenSWMM::Sdk::IScenarioService, OPENSWMM_SCENARIO_SERVICE_IID)
