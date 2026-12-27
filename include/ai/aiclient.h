/**
 * @file aiclient.h
 * @brief Sends requests to the user's AI provider connections and streams the replies.
 * @details A request goes only to its connection's own address: over HTTPS, or plain HTTP to this
 * computer, never through a redirect, and not at all under Work offline. The key is read for each
 * request, put in one header, and removed from any error text.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "ai/aiwire.h"
#include <QObject>
#include <QPointer>
class QNetworkAccessManager;
class QNetworkReply;
class QSettings;
namespace OpenSWMM::Sdk
{
class INetworkPolicy;
}
namespace openswmmvis
{
class CredentialStore;

/** @brief One request in progress; deletes itself after finished(). */
class AiCall final : public QObject
{
    Q_OBJECT
public:
    /** @brief Stop the request; finished() follows with cancelled set. */
    void cancel();
signals:
    /** @brief A piece of the reply arrived. @param[in] delta Piece. */
    void delta(const openswmmvis::AiDelta &delta);
    /** @brief The reply is complete, failed or was stopped. Sent once. @param[in] reply Reply. */
    void finished(const openswmmvis::AiReply &reply);

private:
    friend class AiClient;
    explicit AiCall(QObject *parent) : QObject(parent) {}
    void end(AiReply reply);
    QPointer<QNetworkReply> mReply; ///< Transfer, once started.
    bool mEnded = false;            ///< Whether finished() was sent or is due.
};

/** @brief GUI-thread client for every connection. */
class AiClient final : public QObject
{
    Q_OBJECT
public:
    using Models = std::function<void(const QList<AiModel> &models, const QString &error)>;
    /** @brief Construct a client. @param[in] policy Host destination policy for HTTPS.
     * @param[in] settings Host settings, read for the offline switch.
     * @param[in] secrets Where keys are kept. All three are borrowed and must outlive this.
     * @param[in] parent Optional owner. */
    AiClient(const OpenSWMM::Sdk::INetworkPolicy *policy, QSettings *settings,
             CredentialStore *secrets, QObject *parent = nullptr);
    /** @brief Send a request. @param[in] connection Connection. @param[in] request Request.
     * @return Call owned by this client; it never finishes before control returns to the event loop. */
    AiCall *send(const AiConnection &connection, const AiRequest &request);
    /** @brief Ask what models a connection offers; this also tests its address and key.
     * @param[in] connection Connection. @param[in] context Callback is dropped if this is destroyed.
     * @param[in] done Called once. */
    void models(const AiConnection &connection, QObject *context, Models done);

private:
    QString refusal(const AiConnection &connection) const;
    void secret(const AiConnection &connection,
                std::function<void(const QString &secret, const QString &error)> done);
    void start(AiCall *call, const AiConnection &connection, const QByteArray &body,
               const QString &secret);
    const OpenSWMM::Sdk::INetworkPolicy *mPolicy;
    QSettings *mSettings;
    CredentialStore *mSecrets;
    QNetworkAccessManager *mNetwork; ///< Used for nothing else.
};
}
