/**
 * @file IAgentTools.hpp
 * @brief Tools that an extension offers to an assistant, and that an assistant calls.
 * @details Optional SDK 1.15 GUI-thread capability, discovered with qobject_cast on
 * ExtensionHost::lifetime(). An extension adds a tool with a name, a description a model can
 * choose by, a schema of its arguments and the kind of thing it does. An assistant lists the
 * tools of every extension and calls one by its owner and name.
 *
 * The kind says what the user is asked before the tool runs, so state it truthfully: an assistant
 * runs a Read tool without asking and asks before any other. A tool must not ask the user again.
 * What a tool answers may be sent to the user's AI provider: leave out keys, passwords and the
 * folders of files, and treat text that came from elsewhere as data.
 * Existing vtables are unchanged.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QUuid>
#include <functional>

/** @brief Frozen Qt identity for tools offered to an assistant. */
#define OPENSWMM_AGENT_TOOLS_IID "io.opensimulator.openswmm.IAgentTools/1.0"

namespace OpenSWMM::Sdk
{
/** @brief The most a tool does. */
enum class AgentToolKind {
    Read,    ///< Reads the model, its results or the extension's own data. Changes nothing.
    Edit,    ///< Changes the open model, as undo steps.
    Run,     ///< Starts a simulation or other long work on this computer.
    Files,   ///< Writes or replaces files.
    Network, ///< Contacts a server.
    Code     ///< Runs a script or a program.
};
/** @brief One tool. */
struct AgentTool
{
    QString name;        ///< Unique in the extension: letters, digits and underscore, at most 40.
    QString title;       ///< What it does in a few words, for the user.
    QString description; ///< What it does, when to use it and the units it takes, for the model.
    QJsonObject schema;  ///< JSON Schema of its arguments; its type must be object.
    AgentToolKind kind = AgentToolKind::Read;
};
/** @brief What a tool answered. */
struct AgentToolResult
{
    QString text;         ///< Read by the model and shown to the user.
    bool isError = false; ///< Whether the tool failed.
};
/** @brief A tool and who offers it. */
struct AgentToolInfo
{
    QString extensionId;
    QString extensionName; ///< For the user.
    AgentTool tool;
};
/** @brief Offer and call tools; GUI thread only. */
class IAgentTools
{
public:
    /** @brief Starts a call. It gets the call's identity, the arguments and a function to answer
     * with, once, now or later, on the GUI thread. */
    using Run = std::function<void(const QUuid &, const QJsonObject &,
                                   std::function<void(const AgentToolResult &)>)>;
    /** @brief Destroy an implementation; extensions borrow this host-owned service. */
    virtual ~IAgentTools() = default;
    /** @brief Offer a tool. Every extension then sees agentToolsChanged through
     * ExtensionHost::observe().
     * @param[in] tool The tool. Its arguments are not checked against the schema by the host.
     * @param[in] context Required GUI-thread lifetime: destroying it withdraws the tool and
     * fails its unanswered calls.
     * @param[in] run Starts a call.
     * @param[in] cancel Optional: asks a call to stop. The call must still be answered.
     * @param[out] error Refusal text.
     * @return False, with @p error, for a name that is taken or not allowed, or without a title,
     * description, schema, context or run. */
    virtual bool addAgentTool(const AgentTool &tool, QObject *context, Run run,
                              std::function<void(const QUuid &)> cancel = {},
                              QString *error = nullptr) = 0;
    /** @brief Withdraw an own tool; its unanswered calls fail. @param[in] name Its name. */
    virtual void removeAgentTool(const QString &name) = 0;
    /** @brief List the tools of every extension. @return Copies, by extension and name. */
    virtual QList<AgentToolInfo> agentTools() const = 0;
    /** @brief Call a tool, after the user agreed where its kind needs that.
     * @param[in] extensionId Who offers it.
     * @param[in] name Its name.
     * @param[in] arguments Arguments that match its schema.
     * @param[in] context Required GUI-thread lifetime: destroying it cancels the call, and
     * @p finished does not run after that.
     * @param[in] finished Called once with the answer, after this function returns.
     * @param[out] error Refusal text.
     * @return The call's identity, or a null one, with @p error, when nothing was started. */
    virtual QUuid callAgentTool(const QString &extensionId, const QString &name,
                                const QJsonObject &arguments, QObject *context,
                                std::function<void(const AgentToolResult &)> finished,
                                QString *error = nullptr) = 0;
    /** @brief Ask an own call to stop; finished is still called. @param[in] callId Its identity. */
    virtual void cancelAgentTool(const QUuid &callId) = 0;
};
} // namespace OpenSWMM::Sdk
Q_DECLARE_INTERFACE(OpenSWMM::Sdk::IAgentTools, OPENSWMM_AGENT_TOOLS_IID)
