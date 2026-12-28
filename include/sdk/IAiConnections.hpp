/**
 * @file IAiConnections.hpp
 * @brief Conversations with the AI providers the user has connected.
 * @details Optional SDK 1.15 GUI-thread capability, discovered with qobject_cast on
 * ExtensionHost::lifetime(). The user adds connections, with their own keys, under Preferences,
 * AI providers. An extension names a connection and never sees its key. Every provider takes and
 * gives the same conversation form.
 *
 * To continue a conversation, append the reply's message as it is, then the next user message.
 * After a reply that calls tools, the next user message holds one ToolResult for each call, all
 * together. Never change or remove an earlier message: some providers refuse that, and the
 * others charge for reading the conversation again.
 * Existing vtables are unchanged.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QObject>
#include <QString>
#include <QUuid>

#include <functional>

/** @brief Frozen Qt identity for AI provider connections. */
#define OPENSWMM_AI_CONNECTIONS_IID "io.opensimulator.openswmm.IAiConnections/1.0"

namespace OpenSWMM::Sdk
{
/** @brief One piece of a message. */
struct AiPart
{
    enum class Kind { Text, Image, ToolCall, ToolResult };
    Kind kind = Kind::Text;
    QString text;          ///< Text, or a tool result's text.
    QByteArray image;      ///< Encoded image bytes.
    QString mimeType;      ///< Image type, such as image/png.
    QString callId;        ///< Links a tool result to its call.
    QString toolName;      ///< Called tool.
    QJsonObject arguments; ///< Parsed arguments of a call.
    QString problem;       ///< Why a call cannot run, such as arguments that are not JSON.
    bool isError = false;  ///< Whether a tool result reports a failure.
};
/** @brief One turn of a conversation. */
struct AiMessage
{
    enum class Role { User, Assistant };
    Role role = Role::User;
    QList<AiPart> parts;
    QJsonValue native;    ///< The provider's own form of an assistant message.
    QString connectionId; ///< Connection native came from; it is sent to no other.
};
/** @brief A tool a model may ask for. */
struct AiTool
{
    QString name;        ///< Letters, digits, underscore and hyphen; at most 64 characters.
    QString description; ///< What it does and when to use it.
    QJsonObject schema;  ///< JSON Schema of its arguments.
};
/** @brief One request. Earlier messages must be sent as they were; only append. */
struct AiRequest
{
    QString system;
    QList<AiMessage> messages;
    QList<AiTool> tools;
    int maxOutputTokens = 0; ///< Zero for the format's default.
};
/** @brief Tokens the provider counted; minus one where it did not say. */
struct AiUsage
{
    qint64 input = -1;  ///< All input, cached or not.
    qint64 cached = -1; ///< Part of input read from the provider's cache.
    qint64 output = -1;
};
/** @brief A finished reply or failure. */
struct AiReply
{
    enum class Stop { Finished, ToolCalls, Length, Refused, Error };
    AiMessage message;
    Stop stop = Stop::Error;
    QString detail;             ///< Why it was refused or failed. Never holds a key.
    int httpStatus = 0;         ///< Status, when the server answered.
    int retryAfterSeconds = -1; ///< Wait the server asked for.
    bool cancelled = false;     ///< Whether the user stopped it.
    AiUsage usage;
    /** @brief The calls to run. @return Empty unless the reply stopped to call tools, so a
     * cut-off or refused reply never runs one. */
    QList<AiPart> toolCalls() const
    {
        QList<AiPart> calls;
        if (stop == Stop::ToolCalls)
            for (const auto &part : message.parts)
                if (part.kind == AiPart::Kind::ToolCall)
                    calls.append(part);
        return calls;
    }
};
/** @brief A piece of a reply as it arrives. */
struct AiDelta
{
    enum class Kind { Text, Reasoning, ToolName, ToolArguments };
    Kind kind = Kind::Text;
    QString text;
    int tool = -1; ///< Position of the call within the reply, for the two tool kinds.
};
/** @brief A connection the user added. It never holds a key. */
struct AiConnectionInfo
{
    QString id;             ///< Stays the same when the user edits the connection.
    QString name;           ///< The user's name for it.
    QString host;           ///< Server the conversation is sent to.
    QString model;          ///< Model the user chose.
    bool isDefault = false; ///< Whether it is used when no connection is named.
    QString problem;        ///< Why it cannot be used now; empty when nothing is known to be wrong.
};

/** @brief AI provider calls for extensions; GUI thread only. */
class IAiConnections
{
public:
    /** @brief Destroy an implementation; extensions borrow this host-owned service. */
    virtual ~IAiConnections() = default;
    /** @brief List the user's connections. ExtensionHost::observe() reports a change as
     * aiConnectionsChanged. @return Copied values, by name; empty until the user adds one. */
    virtual QList<AiConnectionInfo> aiConnections() const = 0;
    /** @brief Send a conversation and receive the reply as it is written.
     * @details The first request an extension sends through a connection waits while SWMMVis asks
     * the user whether it may use that connection. The answer is remembered and can be changed in
     * Preferences. The user's provider charges for each request, so send one only for something the
     * user asked for. What is sent leaves the computer unless the connection's server is on it.
     * @param[in] connectionId Connection, or empty for the user's default.
     * @param[in] request The whole conversation so far.
     * @param[in] context Required GUI-thread lifetime: destroying it stops the request, and no
     * callback runs after that.
     * @param[in] delta Optional receiver of each new piece.
     * @param[in] finished Called once with the whole reply, or with what went wrong. Not called
     * when the context or the extension has gone.
     * @param[out] error Refusal text.
     * @return The request's identity, or a null one, with @p error, when nothing was sent and no
     * callback will run. */
    virtual QUuid sendAiRequest(const QString &connectionId, const AiRequest &request,
                                QObject *context, std::function<void(const AiDelta &)> delta,
                                std::function<void(const AiReply &)> finished,
                                QString *error = nullptr) = 0;
    /** @brief Stop a request; finished is still called, with cancelled set.
     * @param[in] requestId Identity sendAiRequest() returned; one that has ended is ignored. */
    virtual void cancelAiRequest(const QUuid &requestId) = 0;
};
} // namespace OpenSWMM::Sdk

Q_DECLARE_INTERFACE(OpenSWMM::Sdk::IAiConnections, OPENSWMM_AI_CONNECTIONS_IID)
