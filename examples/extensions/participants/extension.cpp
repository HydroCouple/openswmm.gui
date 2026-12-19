/**
 * @file extension.cpp
 * @brief Installed-SDK example of an idle run participant (IRunParticipants).
 * @details Registers a step counter for every model as it becomes ready. Native runs call it on
 * their own thread; at the end of each run it posts the count to the GUI thread, which writes it
 * to this extension's Output.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include <sdk/ExtensionHost.hpp>
#include <sdk/IGuiExtension.hpp>
#include <sdk/IRunParticipants.hpp>
#include <sdk/ISessionEvents.hpp>

#include <QMetaObject>
#include <QPointer>

#include <map>
#include <memory>

using namespace OpenSWMM::Sdk;

/** @brief Counts a run's steps on the run thread; reports on the GUI thread. */
class StepCounter final : public IRunParticipant
{
public:
    /** @param[in] receiver GUI-thread object that receives the report. @param[in] host Host. */
    StepCounter(QObject *receiver, ExtensionHost *host) : mReceiver(receiver), mHost(host) {}
    bool prepare(const RunStep &, QString *) override
    {
        mSteps = 0;
        return true;
    }
    void beforeStep(const RunStep &) override { ++mSteps; }
    void afterStep(const RunStep &) override {}
    void finish(const RunStep &step, ProcessPhase outcome) override
    {
        // The run thread makes no SDK call; the GUI thread writes the Output.
        const QString text = QObject::tr("Run participant example: %1 steps over %2 s (%3).")
                                 .arg(mSteps)
                                 .arg(step.simSeconds, 0, 'f', 0)
                                 .arg(outcome == ProcessPhase::Succeeded   ? "Succeeded"
                                      : outcome == ProcessPhase::Cancelled ? "Cancelled"
                                                                           : "Failed");
        QMetaObject::invokeMethod(
            mReceiver, [host = mHost, text] { host->console()->append("info", text); },
            Qt::QueuedConnection);
    }

private:
    QObject *mReceiver;
    ExtensionHost *mHost;
    int mSteps = 0; ///< Run thread only; one run of a model at a time.
};

/** @brief Installed-SDK plugin registering a StepCounter for every ready model. */
class ParticipantsExample final : public QObject, public IGuiExtension
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OPENSWMM_GUI_EXTENSION_IID FILE "plugin.json")
    Q_INTERFACES(OpenSWMM::Sdk::IGuiExtension)
public:
    ExtensionInfo info() const override
    {
        return {"org.openswmm.participants-example",
                "Run participant example",
                "Count the steps of every native run",
                "1.0.0",
                "OpenSWMM",
                {},
                "GPL-3.0-or-later",
                {}};
    }
    bool initialize(ExtensionHost *host, QString *error) override
    {
        mHost = host;
        mParticipants = qobject_cast<IRunParticipants *>(host->lifetime());
        auto *sessions = qobject_cast<ISessionEvents *>(host->lifetime());
        if (!mParticipants || !sessions) {
            if (error)
                *error = tr("This example needs SDK 1.13 run participant and session services.");
            return false;
        }
        mContext = new QObject(host->lifetime());
        sessions->observeState(mContext,
                               {{StateEventKind::ModelReady, StateEventKind::SessionClosed}, {}},
                               [this](const StateEvent &event) {
                                   if (event.kind == StateEventKind::SessionClosed)
                                       leave(event.session.sessionId);
                                   else
                                       join(event.session.sessionId);
                               });
        for (const auto &session : sessions->stateSnapshot().sessions)
            if (session.status == SessionStatus::Ready)
                join(session.sessionId);
        return true;
    }
    void shutdown() override
    {
        while (!mCounters.empty())
            leave(mCounters.begin()->first);
        delete mContext;
        mParticipants = nullptr;
        mHost = nullptr;
    }
    QStringList contributions() const override { return {}; }

private:
    void join(const QUuid &session)
    {
        if (mCounters.count(session))
            return;
        auto counter = std::make_unique<StepCounter>(mContext, mHost);
        QString error;
        // Interval 0: called before and after every step.
        if (mParticipants->registerRunParticipant(session, counter.get(), mContext, 0., &error))
            mCounters.emplace(session, std::move(counter));
        else
            mHost->console()->append("warning", tr("Steps are not counted: %1").arg(error));
    }
    void leave(const QUuid &session)
    {
        const auto found = mCounters.find(session);
        if (found == mCounters.end())
            return;
        mParticipants->unregisterRunParticipant(session, found->second.get());
        mCounters.erase(found);
    }

    ExtensionHost *mHost = nullptr;
    IRunParticipants *mParticipants = nullptr;
    QPointer<QObject> mContext;
    std::map<QUuid, std::unique_ptr<StepCounter>> mCounters;
};
#include "extension.moc"
