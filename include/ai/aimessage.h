/**
 * @file aimessage.h
 * @brief One conversation form for every AI provider: messages, tools, requests and replies.
 * @details A provider's own message content is kept beside the neutral parts and sent back
 * unchanged, because some providers refuse a conversation whose reasoning blocks were altered.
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
#include <QString>
namespace openswmmvis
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
    QList<AiPart> toolCalls() const;
};
/** @brief A piece of a reply as it arrives. */
struct AiDelta
{
    enum class Kind { Text, Reasoning, ToolName, ToolArguments };
    Kind kind = Kind::Text;
    QString text;
    int tool = -1; ///< Position of the call within the reply, for the two tool kinds.
};
}
