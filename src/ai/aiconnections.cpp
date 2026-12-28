/**
 * @file aiconnections.cpp
 * @brief Saving, removing, testing and counting for AI provider connections.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "ai/aiconnections.h"
#include <QDate>
#include <QSettings>
#include <QUuid>
#include <algorithm>
namespace openswmmvis
{
namespace
{
const QString kDefault = QStringLiteral("ai/default");
/** @brief Settings group of a connection's counts. @param[in] id Connection id. @return Group. */
QString usage(const QString &id)
{
    return QStringLiteral("ai/usage/") + id;
}
/** @brief Settings group of a connection's permissions. @param[in] id Connection id.
 * @return Group. */
QString permissions(const QString &id)
{
    return QStringLiteral("ai/permissions/") + id;
}
/** @brief Whether two addresses are the same server. @param[in] a One. @param[in] b Other.
 * @return True when scheme, host and port agree. */
bool sameServer(const QUrl &a, const QUrl &b)
{
    const auto port = [](const QUrl &url) { return url.port(url.scheme() == "http" ? 80 : 443); };
    return a.scheme() == b.scheme() && a.host() == b.host() && port(a) == port(b);
}
}

AiConnections::AiConnections(const OpenSWMM::Sdk::INetworkPolicy *policy, QSettings *settings,
                             std::unique_ptr<CredentialStore> secrets, QObject *parent)
    : QObject(parent), mPolicy(policy), mSettings(settings), mSecrets(std::move(secrets)),
      mStore(settings), mClient(policy, settings, mSecrets.get())
{
}
AiConnections::~AiConnections() = default;

AiConnection AiConnections::find(const QString &id) const
{
    for (const auto &connection : all())
        if (connection.id == id)
            return connection;
    return {};
}

QString AiConnections::defaultId() const
{
    const auto chosen = mSettings->value(kDefault).toString();
    if (!chosen.isEmpty() && !find(chosen).id.isEmpty())
        return chosen;
    const auto connections = all();
    return connections.isEmpty() ? QString() : connections.first().id;
}

void AiConnections::setDefault(const QString &id)
{
    mSettings->setValue(kDefault, id);
    emit changed();
}

bool AiConnections::offline() const
{
    return mSettings->value("extensions/network/offline", false).toBool();
}

bool AiConnections::needsKey(const AiConnection &connection) const
{
    if (connection.secret != AiConnection::Secret::Stored)
        return false;
    const auto saved = find(connection.id);
    return saved.id.isEmpty() || saved.secret != AiConnection::Secret::Stored
           || !sameServer(saved.address, connection.address);
}

void AiConnections::save(AiConnection connection, const QString &key, QObject *context, Done done)
{
    const auto answer = [context = QPointer<QObject>(context), done](const QString &error) {
        if (context)
            done(error);
    };
    auto error = connection.problem();
    if (error.isEmpty() && key.isEmpty() && needsKey(connection))
        error = tr("Enter the key for this address.");
    if (!error.isEmpty()) {
        answer(error);
        return;
    }
    const bool hadKey = find(connection.id).secret == AiConnection::Secret::Stored
                        && !find(connection.id).id.isEmpty();
    if (connection.id.isEmpty())
        connection.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto then = [self = QPointer<AiConnections>(this), connection,
                       answer](const QString &error) {
        if (self && error.isEmpty())
            self->finishSave(connection);
        answer(error);
    };
    const bool stored = connection.secret == AiConnection::Secret::Stored;
    if (stored && !key.isEmpty())
        mSecrets->write(connection.id, key, then);
    else if (!stored && hadKey)
        mSecrets->remove(connection.id, then); // It is no longer used, so it is not left behind.
    else
        then({});
}

void AiConnections::finishSave(const AiConnection &connection)
{
    if (all().isEmpty())
        mSettings->setValue(kDefault, connection.id);
    mStore.save(connection);
    mTested.remove(connection.id);
    emit changed();
}

void AiConnections::remove(const QString &id, QObject *context, Done done)
{
    const auto then = [self = QPointer<AiConnections>(this), context = QPointer<QObject>(context),
                       id, done](const QString &error) {
        if (self && error.isEmpty()) {
            self->mStore.remove(id);
            self->mSettings->remove(usage(id));
            self->mSettings->remove(permissions(id));
            self->mTested.remove(id);
            if (self->mSettings->value(kDefault).toString() == id)
                self->mSettings->remove(kDefault);
            emit self->changed();
        }
        if (context)
            done(error);
    };
    if (find(id).secret == AiConnection::Secret::Stored)
        mSecrets->remove(id, then);
    else
        then({});
}

void AiConnections::test(const AiConnection &connection, const QString &key, QObject *context,
                         AiClient::Models done)
{
    if (!key.isEmpty() || needsKey(connection)) {
        // Not saved yet: a client of its own, whose key is forgotten with it.
        auto *trial = new QObject(this);
        auto secrets = std::make_shared<SessionCredentialStore>();
        auto edited = connection;
        edited.id = QStringLiteral("trial");
        if (!key.isEmpty())
            secrets->write(edited.id, key, [](const QString &) {});
        auto *client = new AiClient(mPolicy, mSettings, secrets.get(), trial);
        client->models(edited, trial,
                       [trial, secrets, context = QPointer<QObject>(context),
                        done](const QList<AiModel> &models, const QString &error) {
                           trial->deleteLater();
                           if (context)
                               done(models, error);
                       });
        return;
    }
    const bool isSaved = !find(connection.id).id.isEmpty();
    mClient.models(connection, this,
                   [this, id = connection.id, address = connection.address, isSaved,
                    context = QPointer<QObject>(context),
                    done](const QList<AiModel> &models, const QString &error) {
                       // Only a result for what is saved says anything about it.
                       if (isSaved && find(id).address == address) {
                           mTested[id] = error.isEmpty() ? Status{Status::Kind::Works, tr("Works")}
                                                         : Status{Status::Kind::Problem, error};
                           emit changed();
                       }
                       if (context)
                           done(models, error);
                   });
}

AiConnections::Status AiConnections::status(const AiConnection &connection) const
{
    if (const auto problem = connection.problem(); !problem.isEmpty())
        return {Status::Kind::Problem, problem};
    if (connection.secret == AiConnection::Secret::Environment
        && qEnvironmentVariableIsEmpty(connection.environmentVariable.toUtf8().constData()))
        return {Status::Kind::Problem,
                tr("The variable %1 is not set").arg(connection.environmentVariable)};
    // Only a session store is asked: the system's may put a question to the user.
    if (connection.secret == AiConnection::Secret::Stored && !keepsKeys()) {
        bool missing = false;
        mSecrets->read(connection.id,
                       [&missing](const QString &key, const QString &) { missing = key.isEmpty(); });
        if (missing)
            return {Status::Kind::Problem, tr("Enter the key again: it was kept for one session")};
    }
    auto status = mTested.value(connection.id, {Status::Kind::NotTested, tr("Not tested")});
    if (status.kind != Status::Kind::Problem
        && mSettings->value(usage(connection.id) + "/toolModel").toString() == connection.model
        && !connection.model.isEmpty())
        status = {Status::Kind::Works, tr("Works, can use tools")};
    return status;
}

AiConnections::Tokens AiConnections::tokens(const QString &id) const
{
    return counts(usage(id), usage(id));
}

AiConnections::Tokens AiConnections::counts(const QString &month, const QString &group) const
{
    if (mSettings->value(month + "/month").toString() != QDate::currentDate().toString("yyyy-MM"))
        return {};
    return {mSettings->value(group + "/input").toLongLong(),
            mSettings->value(group + "/output").toLongLong()};
}

QMap<QString, AiConnections::Tokens> AiConnections::tokensByExtension(const QString &id) const
{
    mSettings->beginGroup(usage(id) + "/by");
    const auto extensions = mSettings->childGroups();
    mSettings->endGroup();
    QMap<QString, Tokens> found;
    for (const auto &extension : extensions)
        if (const auto used = counts(usage(id), usage(id) + "/by/" + extension);
            used.input + used.output > 0)
            found.insert(extension, used);
    return found;
}

AiConnections::Permission AiConnections::permission(const QString &id,
                                                   const QString &extension) const
{
    const auto answer = mSettings->value(permissions(id) + '/' + extension + "/allowed");
    return !answer.isValid() ? Permission::NotAsked
           : answer.toBool() ? Permission::Allowed
                             : Permission::Denied;
}

void AiConnections::setPermission(const QString &id, const Grant &grant)
{
    if (find(id).id.isEmpty())
        return;
    const auto group = permissions(id) + '/' + grant.extension;
    mSettings->setValue(group + "/allowed", grant.allowed);
    mSettings->setValue(group + "/name", grant.name);
    emit changed();
}

QList<AiConnections::Grant> AiConnections::grants(const QString &id) const
{
    mSettings->beginGroup(permissions(id));
    const auto extensions = mSettings->childGroups();
    mSettings->endGroup();
    QList<Grant> found;
    for (const auto &extension : extensions)
        found.append({extension,
                      mSettings->value(permissions(id) + '/' + extension + "/name").toString(),
                      permission(id, extension) == Permission::Allowed});
    std::sort(found.begin(), found.end(), [](const Grant &a, const Grant &b) {
        return a.name.localeAwareCompare(b.name) < 0;
    });
    return found;
}

AiCall *AiConnections::send(const QString &id, const AiRequest &request, const QString &extension)
{
    const auto connection = find(id);
    auto *call = mClient.send(connection, request);
    connect(call, &AiCall::finished, this, [this, connection, extension](const AiReply &reply) {
        record(connection, reply, extension);
    });
    return call;
}

void AiConnections::record(const AiConnection &connection, const AiReply &reply,
                           const QString &extension)
{
    if (find(connection.id).id.isEmpty())
        return; // Removed while the reply was on its way.
    const auto group = usage(connection.id);
    const auto month = QDate::currentDate().toString("yyyy-MM");
    if (mSettings->value(group + "/month").toString() != month) {
        for (const char *old : {"/input", "/output", "/by"})
            mSettings->remove(group + old);
        mSettings->setValue(group + "/month", month);
    }
    for (const auto &counted : {group, group + "/by/" + extension}) {
        const auto used = counts(group, counted);
        mSettings->setValue(counted + "/input", used.input + qMax<qint64>(0, reply.usage.input));
        mSettings->setValue(counted + "/output", used.output + qMax<qint64>(0, reply.usage.output));
    }
    if (!reply.toolCalls().isEmpty())
        mSettings->setValue(group + "/toolModel", connection.model);
    emit changed();
}
}
