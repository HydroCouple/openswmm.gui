/**
 * @file aiwire.cpp
 * @brief Anthropic Messages, OpenAI Responses and OpenAI-compatible chat completions.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "ai/aiwire.h"
#include <QCoreApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkRequest>
#include <QUuid>
#include <algorithm>
#include <map>
namespace openswmmvis
{
namespace
{
constexpr int kAnthropicDefaultTokens = 16000; // This format requires a limit.
using Deliver = std::function<void(const AiDelta &)>;

/** @brief Translate in this file's context. @param[in] text Source text. @return Translation. */
QString tr(const char *text)
{
    return QCoreApplication::translate("AiWire", text);
}
/** @brief Read an error value, which servers write as an object or as plain text.
 * @param[in] error Error value. @return Readable message. */
QString errorMessage(const QJsonValue &error)
{
    const auto text = error.isString() ? error.toString() : error.toObject().value("message").toString();
    return text.isEmpty() ? tr("The provider reported an error without a message.") : text;
}
/** @brief Parse a call's argument text; no text means no arguments.
 * @param[in] text Argument text. @param[in,out] call Receives the arguments or a problem. */
void parseArguments(const QString &text, AiPart &call)
{
    if (text.trimmed().isEmpty())
        return;
    const auto document = QJsonDocument::fromJson(text.toUtf8());
    if (document.isObject())
        call.arguments = document.object();
    else
        call.problem = tr("The model's arguments are not a JSON object.");
}
/** @brief Write JSON on one line. @param[in] object Object. @return Text. */
QString compact(const QJsonObject &object)
{
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

// ---- Anthropic Messages ----

/** @brief Write one neutral part as a content block. @param[in] part Part. @return Block. */
QJsonObject anthropicPart(const AiPart &part)
{
    switch (part.kind) {
    case AiPart::Kind::Image:
        return {{"type", "image"},
                {"source", QJsonObject{{"type", "base64"},
                                       {"media_type", part.mimeType},
                                       {"data", QString::fromLatin1(part.image.toBase64())}}}};
    case AiPart::Kind::ToolCall:
        return {{"type", "tool_use"},
                {"id", part.callId},
                {"name", part.toolName},
                {"input", part.arguments}};
    case AiPart::Kind::ToolResult: {
        QJsonObject result{
            {"type", "tool_result"}, {"tool_use_id", part.callId}, {"content", part.text}};
        if (part.isError)
            result["is_error"] = true;
        return result;
    }
    case AiPart::Kind::Text:
        break;
    }
    return {{"type", "text"}, {"text", part.text}};
}
/** @brief Build a Messages body. @param[in] connection Connection. @param[in] request Request.
 * @return JSON body. */
QJsonObject anthropicBody(const AiConnection &connection, const AiRequest &request)
{
    QJsonArray messages;
    for (const auto &message : request.messages) {
        const bool assistant = message.role == AiMessage::Role::Assistant;
        QJsonArray content;
        if (assistant && message.connectionId == connection.id && message.native.isArray()) {
            content = message.native.toArray();
        } else {
            // Tool results come before any text.
            for (const bool results : {true, false})
                for (const auto &part : message.parts)
                    if ((part.kind == AiPart::Kind::ToolResult) == results)
                        content.append(anthropicPart(part));
        }
        messages.append(
            QJsonObject{{"role", assistant ? "assistant" : "user"}, {"content", content}});
    }
    QJsonObject body{{"model", connection.model},
                     {"max_tokens", request.maxOutputTokens > 0 ? request.maxOutputTokens
                                                                : kAnthropicDefaultTokens},
                     {"stream", true},
                     {"messages", messages}};
    if (!request.system.isEmpty())
        body["system"] = request.system;
    QJsonArray tools;
    for (const auto &tool : request.tools)
        tools.append(QJsonObject{{"name", tool.name},
                                 {"description", tool.description},
                                 {"input_schema", tool.schema}});
    if (!tools.isEmpty())
        body["tools"] = tools;
    return body;
}
/** @brief Reads a Messages stream. */
class AnthropicDecoder final : public AiStreamDecoder
{
public:
    explicit AnthropicDecoder(QString connectionId) : mConnectionId(std::move(connectionId)) {}
    void event(const SseEvent &event, const Deliver &delta) override
    {
        const auto json = QJsonDocument::fromJson(event.data).object();
        const auto type = json.value("type").toString();
        const int index = json.value("index").toInt();
        if (type == "message_start") {
            usage(json.value("message").toObject().value("usage").toObject());
        } else if (type == "content_block_start") {
            auto &block = mBlocks[index];
            block.json = json.value("content_block").toObject();
            if (block.json.value("type") == "tool_use") {
                block.tool = mTools++;
                delta({AiDelta::Kind::ToolName, block.json.value("name").toString(), block.tool});
            }
        } else if (type == "content_block_delta") {
            blockDelta(mBlocks[index], json.value("delta").toObject(), delta);
        } else if (type == "message_delta") {
            usage(json.value("usage").toObject());
            const auto change = json.value("delta").toObject();
            mStop = change.value("stop_reason").toString();
            mDetail = change.value("stop_details").toObject().value("explanation").toString();
        } else if (type == "message_stop") {
            mEnded = true;
        } else if (type == "error") {
            mError = errorMessage(json.value("error"));
        }
    }
    AiReply finish() override
    {
        AiReply reply;
        reply.usage = mUsage;
        reply.message.role = AiMessage::Role::Assistant;
        reply.message.connectionId = mConnectionId;
        QJsonArray native;
        for (auto &[index, block] : mBlocks) {
            const auto type = block.json.value("type").toString();
            AiPart part;
            if (type == "tool_use") {
                part.kind = AiPart::Kind::ToolCall;
                part.callId = block.json.value("id").toString();
                part.toolName = block.json.value("name").toString();
                part.arguments = block.json.value("input").toObject();
                parseArguments(block.input, part);
                block.json["input"] = part.arguments;
                reply.message.parts.append(part);
            } else if (type == "text") {
                part.text = block.json.value("text").toString();
                reply.message.parts.append(part);
            }
            native.append(block.json);
        }
        reply.message.native = native;
        using Stop = AiReply::Stop;
        if (!mError.isEmpty()) {
            reply.detail = mError;
        } else if (!mEnded) {
            reply.detail = tr("The reply was cut off before it finished.");
        } else if (mStop == "end_turn" || mStop == "stop_sequence") {
            reply.stop = Stop::Finished;
        } else if (mStop == "tool_use") {
            reply.stop = Stop::ToolCalls;
        } else if (mStop == "max_tokens" || mStop == "model_context_window_exceeded") {
            reply.stop = Stop::Length;
        } else if (mStop == "refusal") {
            reply.stop = Stop::Refused;
            reply.detail = mDetail;
        } else {
            reply.detail =
                tr("The reply stopped for a reason this version does not know: %1.").arg(mStop);
        }
        return reply;
    }

private:
    /** @brief A content block, completed as its deltas arrive. */
    struct Block
    {
        QJsonObject json; ///< The block as the provider wrote it.
        QString input;    ///< Argument text of a call.
        int tool = -1;    ///< Position among the reply's calls.
    };
    /** @brief Add a delta to its block; kinds this version does not know are skipped.
     * @param[in,out] block Block. @param[in] change Delta. @param[in] delta Receives pieces. */
    void blockDelta(Block &block, const QJsonObject &change, const Deliver &delta)
    {
        const auto append = [&](const QString &key) {
            const auto text = change.value(key).toString();
            block.json[key] = block.json.value(key).toString() + text;
            return text;
        };
        const auto kind = change.value("type").toString();
        if (kind == "text_delta") {
            delta({AiDelta::Kind::Text, append("text")});
        } else if (kind == "thinking_delta") {
            const auto text = append("thinking");
            if (!text.isEmpty())
                delta({AiDelta::Kind::Reasoning, text});
        } else if (kind == "signature_delta") {
            append("signature");
        } else if (kind == "input_json_delta") {
            const auto text = change.value("partial_json").toString();
            block.input += text;
            if (!text.isEmpty())
                delta({AiDelta::Kind::ToolArguments, text, block.tool});
        }
    }
    /** @brief Take the counts given; later ones replace earlier ones, as they are totals.
     * @param[in] counts Usage object. */
    void usage(const QJsonObject &counts)
    {
        const auto take = [&](const QString &key, qint64 &value) {
            if (counts.value(key).isDouble())
                value = counts.value(key).toInteger();
        };
        take("input_tokens", mFresh);
        take("cache_creation_input_tokens", mWritten);
        take("cache_read_input_tokens", mRead);
        take("output_tokens", mUsage.output);
        if (mFresh >= 0)
            mUsage.input = mFresh + mWritten + mRead;
        mUsage.cached = mRead;
    }
    QString mConnectionId;
    std::map<int, Block> mBlocks; ///< Blocks by their index, in order.
    int mTools = 0;               ///< Calls started.
    qint64 mFresh = -1;           ///< Input not involving the cache.
    qint64 mWritten = 0;          ///< Input written to the cache.
    qint64 mRead = 0;             ///< Input read from the cache.
    AiUsage mUsage;
    QString mStop;
    QString mDetail;
    QString mError;
    bool mEnded = false; ///< Whether the closing event came.
};

// ---- OpenAI-compatible chat completions ----

/** @brief Build a chat completions body. @param[in] connection Connection.
 * @param[in] request Request. @return JSON body. */
QJsonObject openAiBody(const AiConnection &connection, const AiRequest &request)
{
    QJsonArray messages;
    if (!request.system.isEmpty())
        messages.append(QJsonObject{{"role", "system"}, {"content", request.system}});
    for (const auto &message : request.messages) {
        const bool assistant = message.role == AiMessage::Role::Assistant;
        if (assistant && message.connectionId == connection.id
            && message.native.toObject().contains("role")) {
            messages.append(message.native);
            continue;
        }
        QJsonArray content, calls;
        QString text;
        bool image = false;
        for (const auto &part : message.parts) {
            switch (part.kind) {
            case AiPart::Kind::ToolCall:
                calls.append(QJsonObject{
                    {"id", part.callId},
                    {"type", "function"},
                    {"function", QJsonObject{{"name", part.toolName},
                                             {"arguments", compact(part.arguments)}}}});
                break;
            case AiPart::Kind::ToolResult:
                // This format has no error flag, so the text says it.
                messages.append(
                    QJsonObject{{"role", "tool"},
                                {"tool_call_id", part.callId},
                                {"content", part.isError ? "Error: " + part.text : part.text}});
                break;
            case AiPart::Kind::Image:
                image = true;
                content.append(QJsonObject{
                    {"type", "image_url"},
                    {"image_url",
                     QJsonObject{{"url", "data:" + part.mimeType + ";base64,"
                                             + QString::fromLatin1(part.image.toBase64())}}}});
                break;
            case AiPart::Kind::Text:
                text += text.isEmpty() ? part.text : "\n\n" + part.text;
                content.append(QJsonObject{{"type", "text"}, {"text", part.text}});
                break;
            }
        }
        if (content.isEmpty() && calls.isEmpty())
            continue; // Tool results only; they are messages of their own here.
        // Without an image the text is sent as a string, which every compatible server takes.
        QJsonObject out{{"role", assistant ? "assistant" : "user"},
                        {"content", image ? QJsonValue(content) : QJsonValue(text)}};
        if (!calls.isEmpty())
            out["tool_calls"] = calls;
        messages.append(out);
    }
    QJsonObject body{{"model", connection.model}, {"stream", true}, {"messages", messages}};
    // Mistral refuses fields its interface does not list, and this is one.
    if (connection.address.host() != QLatin1String("api.mistral.ai"))
        body["stream_options"] = QJsonObject{{"include_usage", true}};
    if (request.maxOutputTokens > 0)
        body["max_tokens"] = request.maxOutputTokens;
    QJsonArray tools;
    for (const auto &tool : request.tools)
        tools.append(QJsonObject{{"type", "function"},
                                 {"function", QJsonObject{{"name", tool.name},
                                                          {"description", tool.description},
                                                          {"parameters", tool.schema}}}});
    if (!tools.isEmpty())
        body["tools"] = tools;
    return body;
}
/** @brief Reads a chat completions stream from any of the compatible servers. */
class OpenAiDecoder final : public AiStreamDecoder
{
public:
    explicit OpenAiDecoder(QString connectionId) : mConnectionId(std::move(connectionId)) {}
    void event(const SseEvent &event, const Deliver &delta) override
    {
        if (event.data.trimmed() == "[DONE]") {
            mEnded = true;
            return;
        }
        const auto json = QJsonDocument::fromJson(event.data).object();
        const auto choice = json.value("choices").toArray().at(0).toObject();
        for (const auto &error : {json.value("error"), choice.value("error")})
            if (!error.isUndefined() && !error.isNull())
                mError = errorMessage(error);
        const auto usage = json.value("usage").toObject();
        if (usage.value("prompt_tokens").isDouble()) {
            mUsage.input = usage.value("prompt_tokens").toInteger();
            mUsage.output = usage.value("completion_tokens").toInteger(-1);
            mUsage.cached = usage.value("prompt_tokens_details")
                                .toObject()
                                .value("cached_tokens")
                                .toInteger(-1);
        }
        const auto change = choice.value("delta").toObject();
        content(change.value("content"), delta);
        auto reasoning = change.value("reasoning").toString();
        if (reasoning.isEmpty())
            reasoning = change.value("reasoning_content").toString();
        if (!reasoning.isEmpty())
            delta({AiDelta::Kind::Reasoning, reasoning});
        mRefusal += change.value("refusal").toString();
        for (const auto &detail : change.value("reasoning_details").toArray())
            mReasoningDetails.append(detail);
        if (change.value("extra_content").isObject())
            mExtraContent = change.value("extra_content").toObject();
        for (const auto &call : change.value("tool_calls").toArray())
            tool(call.toObject(), delta);
        const auto reason = choice.value("finish_reason").toString();
        if (!reason.isEmpty())
            mFinish = reason;
    }
    AiReply finish() override
    {
        AiReply reply;
        reply.usage = mUsage;
        reply.message.role = AiMessage::Role::Assistant;
        reply.message.connectionId = mConnectionId;
        if (!mText.isEmpty()) {
            AiPart part;
            part.text = mText;
            reply.message.parts.append(part);
        }
        QJsonObject native{{"role", "assistant"}, {"content", mText}};
        QJsonArray calls;
        for (auto &call : mCalls) {
            AiPart part;
            part.kind = AiPart::Kind::ToolCall;
            part.callId = call.json.value("id").toString();
            if (part.callId.isEmpty())
                part.callId = "call_" + QUuid::createUuid().toString(QUuid::Id128);
            part.toolName = call.name;
            parseArguments(call.arguments, part);
            // Arguments that are not JSON would make the provider refuse the next request.
            const bool usable = !call.arguments.trimmed().isEmpty() && part.problem.isEmpty();
            call.json["id"] = part.callId;
            call.json["type"] = "function";
            call.json["function"] =
                QJsonObject{{"name", call.name},
                            {"arguments", usable ? call.arguments : QStringLiteral("{}")}};
            calls.append(call.json);
            reply.message.parts.append(part);
        }
        if (!calls.isEmpty())
            native["tool_calls"] = calls;
        if (!mReasoningDetails.isEmpty())
            native["reasoning_details"] = mReasoningDetails;
        if (!mExtraContent.isEmpty())
            native["extra_content"] = mExtraContent;
        reply.message.native = native;
        using Stop = AiReply::Stop;
        if (!mError.isEmpty()) {
            reply.detail = mError;
        } else if (mFinish == "content_filter" || !mRefusal.isEmpty()) {
            reply.stop = Stop::Refused;
            reply.detail = mRefusal;
        } else if (mFinish == "length") {
            reply.stop = Stop::Length;
        } else if (mFinish == "stop" || mFinish == "tool_calls" || (mFinish.isEmpty() && mEnded)) {
            // Some servers finish a reply that calls tools with "stop".
            reply.stop = mCalls.isEmpty() ? Stop::Finished : Stop::ToolCalls;
        } else if (mFinish.isEmpty()) {
            reply.detail = tr("The reply was cut off before it finished.");
        } else {
            reply.detail =
                tr("The reply stopped for a reason this version does not know: %1.").arg(mFinish);
        }
        return reply;
    }

private:
    /** @brief A tool call being received. */
    struct Call
    {
        int index = -1;    ///< Index the server gave, or minus one.
        QJsonObject json;  ///< Fields to send back, those this version does not know included.
        QString name;      ///< Tool.
        QString arguments; ///< Argument text so far.
    };
    /** @brief Take text, which one provider sends as a list of typed chunks.
     * @param[in] value Content value. @param[in] delta Receives pieces. */
    void content(const QJsonValue &value, const Deliver &delta)
    {
        if (value.isString() && !value.toString().isEmpty()) {
            mText += value.toString();
            delta({AiDelta::Kind::Text, value.toString()});
        }
        for (const auto &item : value.toArray()) {
            const auto chunk = item.toObject();
            if (chunk.value("type") == "text")
                content(chunk.value("text"), delta);
            else if (chunk.value("type") == "thinking")
                for (const auto &thought : chunk.value("thinking").toArray())
                    delta({AiDelta::Kind::Reasoning, thought.toObject().value("text").toString()});
        }
    }
    /** @brief Find the call a piece belongs to, or start one. A new id always starts a new call,
     * because some servers leave the index out or repeat it.
     * @param[in] piece Tool call delta. @return Position in mCalls. */
    qsizetype slot(const QJsonObject &piece)
    {
        const int index = piece.value("index").toInt(-1);
        const auto id = piece.value("id").toString();
        for (qsizetype i = mCalls.size() - 1; i >= 0; --i) {
            const auto known = mCalls[i].json.value("id").toString();
            const bool sameIndex = index >= 0 && mCalls[i].index == index;
            if (id.isEmpty() || known.isEmpty() ? sameIndex : known == id)
                return i;
        }
        const bool named = !piece.value("function").toObject().value("name").toString().isEmpty();
        if (id.isEmpty() && index < 0 && !named && !mCalls.isEmpty())
            return mCalls.size() - 1;
        mCalls.append(Call{index, {}, {}, {}});
        return mCalls.size() - 1;
    }
    /** @brief Add a piece to its call. @param[in] piece Tool call delta.
     * @param[in] delta Receives pieces. */
    void tool(const QJsonObject &piece, const Deliver &delta)
    {
        const auto at = slot(piece);
        auto &call = mCalls[at];
        for (auto it = piece.begin(); it != piece.end(); ++it)
            if (it.key() != "index" && it.key() != "function" && !it.value().isNull()
                && !(it.value().isString() && it.value().toString().isEmpty()))
                call.json[it.key()] = it.value();
        const auto function = piece.value("function").toObject();
        const auto name = function.value("name").toString();
        if (!name.isEmpty() && call.name.isEmpty()) {
            call.name = name;
            delta({AiDelta::Kind::ToolName, name, int(at)});
        }
        const auto value = function.value("arguments");
        const auto text = value.isObject() ? compact(value.toObject()) : value.toString();
        if (!text.isEmpty()) {
            call.arguments += text;
            delta({AiDelta::Kind::ToolArguments, text, int(at)});
        }
    }
    QString mConnectionId;
    QString mText;
    QString mRefusal;
    QString mFinish;
    QString mError;
    QList<Call> mCalls;
    QJsonArray mReasoningDetails; ///< Returned as received to the server that sent them.
    QJsonObject mExtraContent;    ///< Likewise.
    AiUsage mUsage;
    bool mEnded = false; ///< Whether the closing marker came.
};

// ---- OpenAI Responses ----

/** @brief Write a user message's text and images. @param[in] message Message.
 * @return Content parts. */
QJsonArray responsesContent(const AiMessage &message)
{
    QJsonArray content;
    for (const auto &part : message.parts) {
        if (part.kind == AiPart::Kind::Text)
            content.append(QJsonObject{{"type", "input_text"}, {"text", part.text}});
        else if (part.kind == AiPart::Kind::Image)
            content.append(QJsonObject{{"type", "input_image"},
                                       {"image_url", "data:" + part.mimeType + ";base64,"
                                                         + QString::fromLatin1(part.image.toBase64())}});
    }
    return content;
}
/** @brief Build a Responses body. Nothing is kept by the provider for later requests, so the
 * whole conversation is sent, its encrypted reasoning included.
 * @param[in] connection Connection. @param[in] request Request. @return JSON body. */
QJsonObject responsesBody(const AiConnection &connection, const AiRequest &request)
{
    QJsonArray input;
    for (const auto &message : request.messages) {
        const bool assistant = message.role == AiMessage::Role::Assistant;
        const auto own = message.native.toObject().value("output");
        if (assistant && message.connectionId == connection.id && own.isArray()) {
            for (const auto &item : own.toArray())
                input.append(item);
            continue;
        }
        // Results answer the calls before them, so they come before any text.
        for (const auto &part : message.parts)
            if (part.kind == AiPart::Kind::ToolResult)
                // This format has no error flag, so the text says it.
                input.append(QJsonObject{{"type", "function_call_output"},
                                         {"call_id", part.callId},
                                         {"output", part.isError ? "Error: " + part.text : part.text}});
        if (assistant) {
            // Another provider's reply, as plain text.
            QStringList text;
            for (const auto &part : message.parts)
                if (part.kind == AiPart::Kind::Text)
                    text += part.text;
            if (!text.isEmpty())
                input.append(QJsonObject{{"role", "assistant"}, {"content", text.join("\n\n")}});
        } else if (const auto content = responsesContent(message); !content.isEmpty()) {
            input.append(QJsonObject{{"role", "user"}, {"content", content}});
        }
        for (const auto &part : message.parts)
            if (part.kind == AiPart::Kind::ToolCall)
                input.append(QJsonObject{{"type", "function_call"},
                                         {"call_id", part.callId},
                                         {"name", part.toolName},
                                         {"arguments", compact(part.arguments)}});
    }
    QJsonObject body{{"model", connection.model},
                     {"stream", true},
                     {"store", false},
                     {"include", QJsonArray{"reasoning.encrypted_content"}},
                     {"input", input}};
    if (!request.system.isEmpty())
        body["instructions"] = request.system;
    if (request.maxOutputTokens > 0)
        body["max_output_tokens"] = request.maxOutputTokens;
    QJsonArray tools;
    for (const auto &tool : request.tools)
        // Left out, strict may be turned on, which makes every argument required.
        tools.append(QJsonObject{{"type", "function"},
                                 {"name", tool.name},
                                 {"description", tool.description},
                                 {"parameters", tool.schema},
                                 {"strict", false}});
    if (!tools.isEmpty())
        body["tools"] = tools;
    return body;
}
/** @brief Reads a Responses stream. */
class ResponsesDecoder final : public AiStreamDecoder
{
public:
    explicit ResponsesDecoder(QString connectionId) : mConnectionId(std::move(connectionId)) {}
    void event(const SseEvent &event, const Deliver &delta) override
    {
        const auto json = QJsonDocument::fromJson(event.data).object();
        const auto type = json.value("type").toString();
        const int index = json.value("output_index").toInt();
        const auto text = json.value("delta").toString();
        if (type == "response.output_text.delta") {
            delta({AiDelta::Kind::Text, text});
        } else if (type == "response.reasoning_summary_text.delta") {
            delta({AiDelta::Kind::Reasoning, text});
        } else if (type == "response.function_call_arguments.delta") {
            delta({AiDelta::Kind::ToolArguments, text, mTools.value(index, -1)});
        } else if (type == "response.output_item.added") {
            const auto item = json.value("item").toObject();
            if (item.value("type") == "function_call") {
                const int tool = int(mTools.size());
                mTools.insert(index, tool);
                delta({AiDelta::Kind::ToolName, item.value("name").toString(), tool});
            }
        } else if (type == "response.output_item.done") {
            mItems[index] = json.value("item").toObject();
        } else if (type == "response.completed" || type == "response.incomplete"
                   || type == "response.failed") {
            close(json.value("response").toObject());
        } else if (type == "error") {
            mError = errorMessage(json.contains("error") ? json.value("error") : QJsonValue(json));
        }
    }
    AiReply finish() override
    {
        AiReply reply;
        reply.usage = mUsage;
        reply.message.role = AiMessage::Role::Assistant;
        reply.message.connectionId = mConnectionId;
        QJsonArray native;
        QString refusal;
        bool calls = false;
        for (auto &[index, item] : mItems) {
            const auto type = item.value("type").toString();
            if (type == "function_call") {
                calls = true;
                AiPart part;
                part.kind = AiPart::Kind::ToolCall;
                part.callId = item.value("call_id").toString();
                part.toolName = item.value("name").toString();
                const auto arguments = item.value("arguments").toString();
                parseArguments(arguments, part);
                // Arguments that are not JSON would make the provider refuse the next request.
                if (arguments.trimmed().isEmpty() || !part.problem.isEmpty())
                    item["arguments"] = "{}";
                reply.message.parts.append(part);
            } else if (type == "message") {
                for (const auto &value : item.value("content").toArray()) {
                    const auto content = value.toObject();
                    refusal += content.value("refusal").toString();
                    AiPart part;
                    part.text = content.value("text").toString();
                    if (!part.text.isEmpty())
                        reply.message.parts.append(part);
                }
            }
            native.append(item);
        }
        reply.message.native = QJsonObject{{"output", native}};
        using Stop = AiReply::Stop;
        if (!mError.isEmpty()) {
            reply.detail = mError;
        } else if (mStatus.isEmpty()) {
            reply.detail = tr("The reply was cut off before it finished.");
        } else if (!refusal.isEmpty() || mReason == "content_filter") {
            reply.stop = Stop::Refused;
            reply.detail = refusal;
        } else if (mStatus == "completed") {
            reply.stop = calls ? Stop::ToolCalls : Stop::Finished;
        } else if (mReason == "max_output_tokens") {
            reply.stop = Stop::Length;
        } else {
            reply.detail = tr("The reply stopped for a reason this version does not know: %1.")
                               .arg(mReason.isEmpty() ? mStatus : mReason);
        }
        return reply;
    }

private:
    /** @brief Take the closing state. @param[in] response Response object. */
    void close(const QJsonObject &response)
    {
        mStatus = response.value("status").toString();
        mReason = response.value("incomplete_details").toObject().value("reason").toString();
        if (response.value("error").isObject() || mStatus == "failed")
            mError = errorMessage(response.value("error"));
        const auto usage = response.value("usage").toObject();
        mUsage.input = usage.value("input_tokens").toInteger(-1);
        mUsage.output = usage.value("output_tokens").toInteger(-1);
        mUsage.cached =
            usage.value("input_tokens_details").toObject().value("cached_tokens").toInteger(-1);
    }
    QString mConnectionId;
    std::map<int, QJsonObject> mItems; ///< Finished items as the provider wrote them, in order.
    QHash<int, int> mTools;            ///< Position among the calls, by item index.
    QString mStatus;                   ///< How the response closed; empty until it does.
    QString mReason;                   ///< Why it is incomplete.
    QString mError;
    AiUsage mUsage;
};
}

QString aiMessagesPath(AiConnection::Format format)
{
    switch (format) {
    case AiConnection::Format::Anthropic:
        return QStringLiteral("messages");
    case AiConnection::Format::OpenAiResponses:
        return QStringLiteral("responses");
    case AiConnection::Format::OpenAiCompatible:
        break;
    }
    return QStringLiteral("chat/completions");
}

QJsonObject aiRequestBody(const AiConnection &connection, const AiRequest &request)
{
    switch (connection.format) {
    case AiConnection::Format::Anthropic:
        return anthropicBody(connection, request);
    case AiConnection::Format::OpenAiResponses:
        return responsesBody(connection, request);
    case AiConnection::Format::OpenAiCompatible:
        break;
    }
    return openAiBody(connection, request);
}

void setAiHeaders(QNetworkRequest &request, AiConnection::Format format, const QString &secret)
{
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    if (format == AiConnection::Format::Anthropic)
        request.setRawHeader("anthropic-version", "2026-10-21");
    if (!secret.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + secret.toUtf8());
}

std::unique_ptr<AiStreamDecoder> makeAiDecoder(const AiConnection &connection)
{
    if (connection.format == AiConnection::Format::Anthropic)
        return std::make_unique<AnthropicDecoder>(connection.id);
    if (connection.format == AiConnection::Format::OpenAiResponses)
        return std::make_unique<ResponsesDecoder>(connection.id);
    return std::make_unique<OpenAiDecoder>(connection.id);
}

QString aiErrorText(const QByteArray &body)
{
    const auto json = QJsonDocument::fromJson(body).object();
    return json.contains("error") ? errorMessage(json.value("error"))
                                  : json.value("message").toString();
}

QList<AiModel> aiModels(const QByteArray &body)
{
    QList<AiModel> models;
    for (const auto &item : QJsonDocument::fromJson(body).object().value("data").toArray()) {
        const auto id = item.toObject().value("id").toString();
        const auto name = item.toObject().value("display_name").toString();
        if (!id.isEmpty())
            models.append({id, name.isEmpty() ? id : name});
    }
    std::sort(models.begin(), models.end(),
              [](const AiModel &a, const AiModel &b) { return a.id < b.id; });
    return models;
}
}
