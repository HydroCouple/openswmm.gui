/**
 * @file aiclient.cpp
 * @brief Destination rules, key handling and transfers of the AI provider client.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "ai/aiclient.h"
#include "ai/credentialstore.h"
#include "sdk/INetworkPolicy.hpp"
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSettings>
#include <QTimer>
#include <memory>
namespace openswmmvis
{
namespace
{
constexpr int kSilenceMs = 300000;             // A local model can take minutes to load.
constexpr qint64 kMaximumBytes = 64ll << 20;   // Far beyond any real reply.

/** @brief Take a key out of text a server or Qt wrote. @param[in] text Text.
 * @param[in] secret Key, or empty. @return Safe text. */
QString without(QString text, const QString &secret)
{
    return secret.isEmpty() ? text : text.replace(secret, QStringLiteral("…"));
}
/** @brief Describe a failed transfer. @param[in] reply Finished transfer. @param[in] body Its bytes.
 * @param[in] secret Key to leave out. @return Message for the user. */
QString failure(QNetworkReply *reply, const QByteArray &body, const QString &secret)
{
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status >= 300 && status < 400)
        return AiClient::tr("The address answered with a redirect, which is not followed. "
                            "Enter the provider's final address.");
    const auto text = aiErrorText(body);
    if (status >= 400)
        return without(text.isEmpty() ? AiClient::tr("The provider answered with HTTP status %1.").arg(status)
                                      : AiClient::tr("%1 (HTTP status %2)").arg(text).arg(status),
                       secret);
    return without(reply->errorString(), secret);
}
}

void AiCall::cancel()
{
    if (mEnded)
        return;
    AiReply reply;
    reply.cancelled = true;
    reply.detail = AiClient::tr("Stopped.");
    end(reply);
}

void AiCall::end(AiReply reply)
{
    if (mEnded)
        return;
    mEnded = true;
    if (mReply) {
        mReply->disconnect(this);
        mReply->abort();
        mReply->deleteLater();
    }
    // Never inside send() or a caller's cancel().
    QTimer::singleShot(0, this, [this, reply = std::move(reply)] {
        emit finished(reply);
        deleteLater();
    });
}

AiClient::AiClient(const OpenSWMM::Sdk::INetworkPolicy *policy, QSettings *settings,
                   CredentialStore *secrets, QObject *parent)
    : QObject(parent), mPolicy(policy), mSettings(settings), mSecrets(secrets),
      mNetwork(new QNetworkAccessManager(this))
{
    mNetwork->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
    mNetwork->setTransferTimeout(kSilenceMs);
}

QString AiClient::refusal(const AiConnection &connection) const
{
    if (const auto problem = connection.problem(); !problem.isEmpty())
        return problem;
    if (mSettings->value("extensions/network/offline", false).toBool())
        return tr("Work offline is on, so nothing was sent.");
    if (connection.address.scheme() == QLatin1String("https") && !mPolicy->allowed(connection.address))
        return tr("The network settings do not allow %1.").arg(connection.address.host());
    return {};
}

void AiClient::secret(const AiConnection &connection,
                      std::function<void(const QString &, const QString &)> done)
{
    switch (connection.secret) {
    case AiConnection::Secret::None:
        done({}, {});
        return;
    case AiConnection::Secret::Environment: {
        const auto value = qEnvironmentVariable(connection.environmentVariable.toUtf8().constData());
        done(value, value.isEmpty() ? tr("The environment variable %1 is not set.")
                                          .arg(connection.environmentVariable)
                                    : QString());
        return;
    }
    case AiConnection::Secret::Stored:
        mSecrets->read(connection.id, [done](const QString &value, const QString &error) {
            done(value, error.isEmpty() && value.isEmpty()
                            ? tr("No key is stored for this connection.") : error);
        });
        return;
    }
}

AiCall *AiClient::send(const AiConnection &connection, const AiRequest &request)
{
    auto *call = new AiCall(this);
    AiReply failed;
    failed.detail = refusal(connection);
    if (failed.detail.isEmpty() && connection.model.isEmpty())
        failed.detail = tr("No model is chosen for this connection.");
    if (!failed.detail.isEmpty()) {
        call->end(failed);
        return call;
    }
    const auto body =
        QJsonDocument(aiRequestBody(connection, request)).toJson(QJsonDocument::Compact);
    secret(connection, [this, self = QPointer<AiClient>(this), call = QPointer<AiCall>(call),
                        connection, body](const QString &value, const QString &error) {
        if (!self || !call || call->mEnded)
            return;
        if (error.isEmpty()) {
            start(call, connection, body, value);
            return;
        }
        AiReply failed;
        failed.detail = error;
        call->end(failed);
    });
    return call;
}

void AiClient::start(AiCall *call, const AiConnection &connection, const QByteArray &body,
                     const QString &secret)
{
    QNetworkRequest request(connection.endpoint(aiMessagesPath(connection.format)));
    setAiHeaders(request, connection.format, secret);
    request.setRawHeader("Accept", "text/event-stream");
    auto *reply = mNetwork->post(request, body);
    call->mReply = reply;
    /** @brief What is read so far. */
    struct State
    {
        SseParser parser;
        std::unique_ptr<AiStreamDecoder> decoder;
        QByteArray errorBody;
        qint64 bytes = 0;
    };
    auto state = std::make_shared<State>();
    state->decoder = makeAiDecoder(connection);
    const auto take = [call, state](const QList<SseEvent> &events) {
        for (const auto &event : events) {
            if (call->mEnded)
                return; // A receiver stopped the call.
            state->decoder->event(event, [call](const AiDelta &delta) {
                if (!call->mEnded)
                    emit call->delta(delta);
            });
        }
    };
    const auto read = [call, reply, state, take] {
        const auto bytes = reply->readAll();
        state->bytes += bytes.size();
        if (state->bytes > kMaximumBytes) {
            AiReply failed;
            failed.detail = tr("The reply is too large and was stopped.");
            call->end(failed);
        } else if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200) {
            take(state->parser.feed(bytes));
        } else {
            state->errorBody += bytes;
        }
    };
    connect(reply, &QNetworkReply::readyRead, call, read);
    connect(reply, &QNetworkReply::finished, call, [call, reply, state, take, read, secret] {
        read();
        if (call->mEnded)
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        AiReply result;
        if (status == 200) {
            take(state->parser.finish());
            if (call->mEnded)
                return;
            result = state->decoder->finish();
            // A dropped connection is the reason a reply was cut off.
            if (result.stop == AiReply::Stop::Error && reply->error() != QNetworkReply::NoError)
                result.detail = reply->errorString();
            result.detail = without(result.detail, secret);
        } else {
            result.detail = failure(reply, state->errorBody, secret);
            bool seconds = false;
            const int wait = reply->rawHeader("Retry-After").toInt(&seconds);
            result.retryAfterSeconds = seconds ? wait : -1;
        }
        result.httpStatus = status;
        call->end(result);
    });
}

void AiClient::models(const AiConnection &connection, QObject *context, Models done)
{
    const auto answer = [this, context = QPointer<QObject>(context), done](
                            const QList<AiModel> &models, const QString &error) {
        QTimer::singleShot(0, this, [context, done, models, error] {
            if (context)
                done(models, error);
        });
    };
    if (const auto problem = refusal(connection); !problem.isEmpty()) {
        answer({}, problem);
        return;
    }
    secret(connection, [this, self = QPointer<AiClient>(this), connection,
                        answer](const QString &value, const QString &error) {
        if (!self)
            return;
        if (!error.isEmpty()) {
            answer({}, error);
            return;
        }
        auto url = connection.endpoint("models");
        if (connection.format == AiConnection::Format::Anthropic)
            url.setQuery("limit=1000"); // The default page holds 20.
        QNetworkRequest request(url);
        setAiHeaders(request, connection.format, value);
        auto *reply = mNetwork->get(request);
        connect(reply, &QNetworkReply::finished, this, [reply, value, answer] {
            reply->deleteLater();
            const auto body = reply->readAll();
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto found = status == 200 ? aiModels(body) : QList<AiModel>();
            answer(found, status != 200 ? failure(reply, body, value)
                          : found.isEmpty()
                              ? tr("The provider listed no models. A model id can still be typed.")
                              : QString());
        });
    });
}
}
