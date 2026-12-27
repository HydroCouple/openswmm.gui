/**
 * @file systemcredentialstore.h
 * @brief Secrets kept by the operating system: macOS Keychain, Windows Credential Manager, and
 * the Secret Service or KWallet on Linux.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "ai/credentialstore.h"
#include <memory>
namespace openswmmvis
{
/** @brief Secrets in the operating system's own store; needs a running event loop. */
class SystemCredentialStore final : public CredentialStore
{
public:
    /** @brief Name the entries. @param[in] service Name the user sees in the system's store. */
    explicit SystemCredentialStore(QString service = QStringLiteral("SWMMVis AI connection"));
    /** @brief Whether this computer has a store. @return False on Linux without one running. */
    static bool available();
    bool persistent() const override { return true; }
    void write(const QString &id, const QString &secret, Done done) override;
    void read(const QString &id, Secret done) override;
    void remove(const QString &id, Done done) override;

private:
    QString entry(const QString &id) const;
    QString mService; ///< Service name, also part of each entry's name.
};
/** @brief The store to use here. @return The system's store, or one for this session only; ask
 * persistent() and tell the user which. */
std::unique_ptr<CredentialStore> makeCredentialStore();
}
