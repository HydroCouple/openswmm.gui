/**
 * @file credentialstore.h
 * @brief Where SWMMVis keeps the secrets of its AI provider connections.
 * @details The interface is asynchronous because an operating system may ask the user before it
 * answers. A secret is never written to settings, a project, a log or an error text.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QHash>
#include <QString>
#include <functional>
namespace openswmmvis
{
/** @brief GUI-thread secret storage keyed by connection id. */
class CredentialStore
{
public:
    /// Receives an empty error on success.
    using Done = std::function<void(const QString &error)>;
    /// Receives the secret, empty when none is stored, and an error when reading failed.
    using Secret = std::function<void(const QString &secret, const QString &error)>;
    virtual ~CredentialStore() = default;
    /** @brief Whether secrets outlive the program. @return False when kept for this session only. */
    virtual bool persistent() const = 0;
    /** @brief Store or replace a secret. @param[in] id Connection id. @param[in] secret Secret text.
     * @param[in] done Called once on the GUI thread. */
    virtual void write(const QString &id, const QString &secret, Done done) = 0;
    /** @brief Read a secret. @param[in] id Connection id. @param[in] done Called once. */
    virtual void read(const QString &id, Secret done) = 0;
    /** @brief Forget a secret; one that is not there is a success.
     * @param[in] id Connection id. @param[in] done Called once. */
    virtual void remove(const QString &id, Done done) = 0;
};

/** @brief Secrets held in memory, for a computer with no usable secret store and for tests. */
class SessionCredentialStore final : public CredentialStore
{
public:
    bool persistent() const override { return false; }
    void write(const QString &id, const QString &secret, Done done) override
    {
        mSecrets.insert(id, secret);
        done({});
    }
    void read(const QString &id, Secret done) override { done(mSecrets.value(id), {}); }
    void remove(const QString &id, Done done) override
    {
        mSecrets.remove(id);
        done({});
    }

private:
    QHash<QString, QString> mSecrets; ///< Secrets by connection id, for this session.
};
}
