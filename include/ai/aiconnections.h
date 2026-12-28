/**
 * @file aiconnections.h
 * @brief The one place SWMMVis changes and watches its AI provider connections.
 * @details The model behind every view of the connections: settings, the key store and the client
 * together, with one changed() signal. A key can go in, be replaced or be removed here; no
 * function returns one.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "ai/aiclient.h"
#include "ai/credentialstore.h"
#include <QHash>
#include <QMap>
#include <memory>
namespace openswmmvis
{
/** @brief GUI-thread model of the user's connections. */
class AiConnections final : public QObject
{
    Q_OBJECT
public:
    using Done = std::function<void(const QString &error)>;
    /** @brief What is known about a connection. */
    struct Status
    {
        enum class Kind { NotTested, Works, Problem };
        Kind kind = Kind::NotTested;
        QString text; ///< For the user.
    };
    /** @brief Tokens counted in one month. */
    struct Tokens
    {
        qint64 input = 0;
        qint64 output = 0;
    };
    /** @brief Construct the model. @param[in] policy Borrowed destination policy.
     * @param[in] settings Borrowed host settings. @param[in] secrets Key store, owned from here on.
     * @param[in] parent Optional owner. */
    AiConnections(const OpenSWMM::Sdk::INetworkPolicy *policy, QSettings *settings,
                  std::unique_ptr<CredentialStore> secrets, QObject *parent = nullptr);
    ~AiConnections() override;
    /** @brief List connections by name. @return Copies. */
    QList<AiConnection> all() const { return mStore.all(); }
    /** @brief The connection used unless another is picked. @return Its id, or empty. */
    QString defaultId() const;
    /** @brief Choose the default. @param[in] id Connection id. */
    void setDefault(const QString &id);
    /** @brief Whether keys outlive the program here. @return False for this session only. */
    bool keepsKeys() const { return mSecrets->persistent(); }
    /** @brief Whether Work offline is on. @return True when nothing may be sent. */
    bool offline() const;
    /** @brief Whether saving needs a key to be typed: there is none yet, or the address moved to
     * another server, which must not receive a key entered for the first one.
     * @param[in] connection Connection as edited. @return True when it does. */
    bool needsKey(const AiConnection &connection) const;
    /** @brief Add or replace a connection. The key is stored first; if that fails nothing changes.
     * @param[in] connection Connection; an empty id makes a new one.
     * @param[in] key New key, or empty to keep the stored one.
     * @param[in] context The answer is dropped if this is destroyed. @param[in] done Called once. */
    void save(AiConnection connection, const QString &key, QObject *context, Done done);
    /** @brief Remove a connection and its key. If the key cannot be removed, nothing changes.
     * @param[in] id Connection id. @param[in] context As for save(). @param[in] done Called once. */
    void remove(const QString &id, QObject *context, Done done);
    /** @brief List a connection's models, which tests its address and key.
     * @param[in] connection Saved connection, or one being edited.
     * @param[in] key Key being typed, or empty to use the stored one.
     * @param[in] context As for save(). @param[in] done Called once. */
    void test(const AiConnection &connection, const QString &key, QObject *context,
              AiClient::Models done);
    /** @brief What is known about a connection. @param[in] connection Saved one. @return Status. */
    Status status(const AiConnection &connection) const;
    /** @brief Tokens used this month. @param[in] id Connection id. @return Counts. */
    Tokens tokens(const QString &id) const;
    /** @brief Tokens each extension used this month. @param[in] id Connection id.
     * @return Counts by extension id. */
    QMap<QString, Tokens> tokensByExtension(const QString &id) const;
    /** @brief Whether an extension may use a connection. */
    enum class Permission { NotAsked, Allowed, Denied };
    /** @brief An answer the user gave about one extension. */
    struct Grant
    {
        QString extension; ///< Extension id.
        QString name;      ///< Its name when the user answered.
        bool allowed = false;
    };
    /** @brief The user's answer. @param[in] id Connection id. @param[in] extension Extension id.
     * @return Answer, or NotAsked. */
    Permission permission(const QString &id, const QString &extension) const;
    /** @brief Remember an answer. Ignored for a connection that has been removed.
     * @param[in] id Connection id. @param[in] grant Extension and answer. */
    void setPermission(const QString &id, const Grant &grant);
    /** @brief Every answer about a connection. @param[in] id Connection id. @return By name. */
    QList<Grant> grants(const QString &id) const;
    /** @brief Send a conversation and count what it used. The caller checks permission().
     * @param[in] id Connection id. @param[in] request Request.
     * @param[in] extension Extension it is sent for. @return Call, deleted after it finishes. */
    AiCall *send(const QString &id, const AiRequest &request, const QString &extension);
    /** @brief Count a reply's tokens and learn from it. @param[in] connection Connection it came
     * from. @param[in] reply Finished reply. @param[in] extension Extension it was for. */
    void record(const AiConnection &connection, const AiReply &reply, const QString &extension);
signals:
    /** @brief A connection, the default, a status or a count changed. */
    void changed();

private:
    AiConnection find(const QString &id) const;
    /** @brief Read counts, if they are from this month. @param[in] month Group holding the month.
     * @param[in] group Group holding the counts. @return Counts, or zeros. */
    Tokens counts(const QString &month, const QString &group) const;
    void finishSave(const AiConnection &connection);
    const OpenSWMM::Sdk::INetworkPolicy *mPolicy;
    QSettings *mSettings;
    std::unique_ptr<CredentialStore> mSecrets;
    AiConnectionStore mStore;
    AiClient mClient;
    QHash<QString, Status> mTested; ///< Results of this session's tests, by connection id.
};
}
