/**
 * @file agenttoolregistry.h
 * @brief The tools extensions offer to an assistant, and the calls in progress.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "sdk/IAgentTools.hpp"
#include <QHash>
#include <QMap>
#include <QPointer>

namespace openswmmvis
{
/** @brief One main window's tools, shared by its extension hosts. GUI thread only. */
class AgentToolRegistry final : public QObject
{
    Q_OBJECT
public:
    using Run = OpenSWMM::Sdk::IAgentTools::Run;
    using Answer = std::function<void(const OpenSWMM::Sdk::AgentToolResult &)>;
    /** @brief Find or make a window's registry. @param[in] window Owner. @return Borrowed. */
    static AgentToolRegistry *forWindow(QObject *window);
    /** @brief Add a tool. @param[in] info Tool and owner. @param[in] context Its lifetime.
     * @param[in] run Starts a call. @param[in] cancel Optional. @return Refusal, or empty. */
    QString add(const OpenSWMM::Sdk::AgentToolInfo &info, QObject *context, Run run,
                std::function<void(const QUuid &)> cancel);
    /** @brief Remove a tool and fail its calls. @param[in] extension Owner. @param[in] name Name. */
    void remove(const QString &extension, const QString &name);
    /** @brief Forget a stopping extension: its tools, and the calls it made.
     * @param[in] extension Its id. */
    void removeExtension(const QString &extension);
    /** @brief List all tools. @return Copies, by extension and name. */
    QList<OpenSWMM::Sdk::AgentToolInfo> tools() const;
    /** @brief Start a call. @param[in] caller Calling extension. @param[in] extension Owner.
     * @param[in] name Tool. @param[in] arguments Arguments. @param[in] context Caller's lifetime.
     * @param[in] finished Receives the answer. @param[out] error Refusal.
     * @return Identity, or null. */
    QUuid call(const QString &caller, const QString &extension, const QString &name,
               const QJsonObject &arguments, QObject *context, Answer finished, QString *error);
    /** @brief Ask a call to stop. @param[in] caller Who made it. @param[in] id Its identity. */
    void cancel(const QString &caller, const QUuid &id);
signals:
    void changed();

private:
    using Key = QPair<QString, QString>; ///< Extension and name.
    struct Tool
    {
        OpenSWMM::Sdk::AgentToolInfo info;
        QPointer<QObject> context;
        Run run;
        std::function<void(const QUuid &)> cancel;
        QMetaObject::Connection gone;
    };
    struct Call
    {
        Key tool;
        QString caller;
        QPointer<QObject> context;
        Answer finished;
        QMetaObject::Connection gone;
    };
    explicit AgentToolRegistry(QObject *window) : QObject(window) {}
    void answer(const QUuid &id, const OpenSWMM::Sdk::AgentToolResult &result);
    void stop(const Key &tool, const QUuid &id);
    QMap<Key, Tool> mTools;
    QHash<QUuid, Call> mCalls;
};
} // namespace openswmmvis
