/**
 * @file aiwire.h
 * @brief The two wire formats: request bodies, headers, streamed replies, errors and model lists.
 * @details Written against the providers' published HTTP interfaces, read December 27, 2026.
 * No sampling settings, forced tool choice or reasoning switches are sent: some current models
 * reject them.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "ai/aiconnection.h"
#include "ai/aimessage.h"
#include "ai/sseparser.h"
#include <functional>
#include <memory>
class QNetworkRequest;
namespace openswmmvis
{
/** @brief A model a connection offers. */
struct AiModel
{
    QString id;
    QString name; ///< Display name, or the id.
};
/** @brief Builds one reply from its events. */
class AiStreamDecoder
{
public:
    virtual ~AiStreamDecoder() = default;
    /** @brief Take the next event. @param[in] event Event. @param[in] delta Receives new pieces. */
    virtual void event(const SseEvent &event, const std::function<void(const AiDelta &)> &delta) = 0;
    /** @brief Close the reply; a stream cut short becomes an error. @return Finished reply. */
    virtual AiReply finish() = 0;
};
/** @brief Path of the conversation endpoint. @param[in] format Wire format. @return Relative path. */
QString aiMessagesPath(AiConnection::Format format);
/** @brief Build a request body. @param[in] connection Connection. @param[in] request Request.
 * @return JSON body asking for a stream. */
QJsonObject aiRequestBody(const AiConnection &connection, const AiRequest &request);
/** @brief Set the format's headers. @param[in,out] request Request.
 * @param[in] format Wire format. @param[in] secret Key, or empty for none. */
void setAiHeaders(QNetworkRequest &request, AiConnection::Format format, const QString &secret);
/** @brief Make a decoder. @param[in] connection Connection the reply comes from. @return Decoder. */
std::unique_ptr<AiStreamDecoder> makeAiDecoder(const AiConnection &connection);
/** @brief Read the message out of an error body. @param[in] body Response bytes.
 * @return Provider's message, or empty. */
QString aiErrorText(const QByteArray &body);
/** @brief Read a model list. @param[in] body Response bytes. @return Models by id. */
QList<AiModel> aiModels(const QByteArray &body);
}
