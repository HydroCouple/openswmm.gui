/**
 * @file runparticipantslot.h
 * @brief One extension run participant registration, shared by the main window and its runs.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "sdk/IRunParticipants.hpp"

#include <QList>
#include <QMetaObject>
#include <QString>
#include <memory>
#include <mutex>

namespace openswmmvis::simulation
{
/** @brief A registration (IRunParticipants). The main window creates it on the GUI thread; a run
 * holds a copy of the session's list and calls the participant on the run thread under mutex.
 * Ending the registration clears active under the same mutex, so it waits for a call in
 * progress and no call follows. */
struct RunParticipantSlot {
    QString pluginId;                                      ///< Registering extension.
    OpenSWMM::Sdk::IRunParticipant *participant = nullptr; ///< Borrowed from the extension.
    double minSimInterval = 0.;                            ///< Simulated seconds between calls.
    QList<QMetaObject::Connection> endings; ///< Context and session ends; GUI thread only.
    std::mutex mutex;                       ///< Held for each call.
    bool active = true;                     ///< Guarded by mutex.
};

/** @brief The registrations of one model session, in registration order. */
using RunParticipantSlots = QList<std::shared_ptr<RunParticipantSlot>>;
}
