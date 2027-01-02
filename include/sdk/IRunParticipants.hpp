/**
 * @file IRunParticipants.hpp
 * @brief Extension code that takes part in the GUI's own native simulation runs, step by step.
 * @details SDK 1.13 optional capability, discovered with qobject_cast on ExtensionHost::lifetime().
 * An extension registers an IRunParticipant for one open model session. Every native run of that
 * session then calls the participant on the run's own thread: once after the engine is
 * initialized and before it starts, before and after its physical steps, and once when the run
 * ends, while the engine is still open. Existing vtables are unchanged.
 *
 * Contract for IRunParticipant calls:
 * - They run on the simulation's thread, never the GUI thread. The engine handle in RunStep is
 *   valid only during the call; never keep it, close it, destroy it, step it or change its
 *   lifecycle.
 * - Use only the engine's public C API there: reads, and the runtime setters the engine permits
 *   in step callbacks (for example the forcing and coupling prescriptions). Make no SDK or GUI
 *   call; post work for the GUI thread with QMetaObject::invokeMethod and Qt::QueuedConnection.
 * - An exception thrown from a call, or false from prepare(), fails the run with the text
 *   "Run participant <extension id>: <message>"; no step call follows. finish() follows every
 *   prepare() that returned true. A crash in a participant ends the run and may end the
 *   application.
 * - Keep calls short: the run waits for them.
 *
 * A registration lasts until it is unregistered, its context is destroyed, its session closes or
 * the extension stops. A run takes the registrations its session has when it starts.
 * Registration is refused, with the reason, for a session whose model does not run in process
 * (the legacy SWMM 5 engine and component runs use child processes). A run of such a model calls
 * no participants and says so in Output.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "IActivityEvents.hpp"

#include <QObject>
#include <QString>
#include <QUuid>

/** @brief Frozen Qt identity for taking part in native simulation runs. */
#define OPENSWMM_RUN_PARTICIPANTS_IID "io.opensimulator.openswmm.IRunParticipants/1.0"

namespace OpenSWMM::Sdk
{
/** @brief Where a run is when a participant is called. */
struct RunStep {
    void *engine = nullptr; ///< Borrowed `SWMM_Engine`, valid only during the call.
    double simSeconds = 0.; ///< Simulated seconds since the run's start time.
    double dtSeconds = 0.;  ///< Proposed step before a step, actual step after it; 0 otherwise.
    QUuid operationId;      ///< The run's IActivityEvents operation identity.
};

/** @brief Extension code called on a native run's thread; implemented by the extension. */
class IRunParticipant
{
public:
    /** @brief Destroy an implementation; the host never deletes a participant. */
    virtual ~IRunParticipant() = default;
    /** @brief The engine is initialized and not yet started. RunStep::simSeconds is 0.
     * @param[in] step The run.
     * @param[out] error Why the run must not go ahead.
     * @return False to fail the run with error before it starts. */
    virtual bool prepare(const RunStep &step, QString *error) = 0;
    /** @brief Before a physical step: the time to install runtime prescriptions for it.
     * @param[in] step Start-of-step time and proposed step length. */
    virtual void beforeStep(const RunStep &step) = 0;
    /** @brief After the step that followed a beforeStep() call of this participant.
     * @param[in] step End-of-step time and actual step length. */
    virtual void afterStep(const RunStep &step) = 0;
    /** @brief The run has ended or stopped; the engine is still open for reads.
     * @param[in] step End time. @param[in] outcome Succeeded, Failed or Cancelled. */
    virtual void finish(const RunStep &step, ProcessPhase outcome) = 0;
};

/** @brief Registration of run participants for open model sessions; GUI thread. */
class IRunParticipants
{
public:
    /** @brief Destroy an implementation; extensions borrow the host-owned capability. */
    virtual ~IRunParticipants() = default;
    /** @brief Call participant in every native run of a session.
     * @param[in] sessionId Open model session (ISessionEvents).
     * @param[in] participant Borrowed; it must outlive its registration.
     * @param[in] context GUI-thread owner; its destruction ends the registration.
     * @param[in] minSimInterval Simulated seconds between calls: the participant is called
     * before the first step, then before the first step at least this long after its last call;
     * 0 calls it at every step. beforeStep() and afterStep() always come in pairs.
     * @param[out] error Optional refusal reason: a null participant or context, a context on
     * another thread, a session that is not open, a model that does not run in process, a
     * negative or non-finite interval, or a participant already registered for the session.
     * @return True when registered. */
    virtual bool registerRunParticipant(const QUuid &sessionId, IRunParticipant *participant,
                                        QObject *context, double minSimInterval,
                                        QString *error = nullptr) = 0;
    /** @brief End a registration. A call in progress finishes first; none follows.
     * @param[in] sessionId Its session. @param[in] participant Its participant. */
    virtual void unregisterRunParticipant(const QUuid &sessionId, IRunParticipant *participant) = 0;
};
}

Q_DECLARE_INTERFACE(OpenSWMM::Sdk::IRunParticipants, OPENSWMM_RUN_PARTICIPANTS_IID)
