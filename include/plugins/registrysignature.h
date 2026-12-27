/**
 * @file registrysignature.h
 * @brief The signature of the plugin catalogue: who may sign it and whether a signature holds.
 * @details The HydroCouple Registry publishes `index.json.sig` beside `index.json`. It is a
 * small JSON file that names the signing key and carries an Ed25519 signature of the exact
 * bytes of `index.json`. SWMMVis accepts a catalogue only when that signature holds for a
 * key built into SWMMVis, so a catalogue changed on the way, or served from a copy of the
 * address someone else controls, is refused.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

namespace openswmmvis
{
/** @brief A public key SWMMVis accepts catalogue signatures from. */
struct RegistryTrustedKey {
    QString name;         ///< Whose key it is, for messages.
    QByteArray publicKey; ///< The 32 bytes of an Ed25519 public key.

    /** @brief The key's identifier: the SHA-256 of its 32 bytes, as 64 hexadecimal digits. */
    QString id() const;
};

/**
 * @brief Reads `index.json.sig` and checks it against an index and a list of trusted keys.
 * @note Pure functions; safe on any thread.
 */
class RegistrySignature
{
public:
    /** @brief The `schema` value of a signature file this build reads. */
    static QString schema() { return QStringLiteral("hydrocouple.registry-signature/1"); }

    /**
     * @brief The keys built into this copy of SWMMVis.
     * @return The HydroCouple Registry's index signing key. A copy built with an empty list
     *   can read a catalogue but never reports it as verified, and installs nothing from it.
     */
    static QList<RegistryTrustedKey> builtInKeys();

    /**
     * @param[in] index The exact bytes of the downloaded `index.json`.
     * @param[in] signatureFile The exact bytes of the downloaded `index.json.sig`.
     * @param[in] keys The keys a signature is accepted from.
     * @param[out] why On refusal, one sentence for the user.
     * @param[out] signedBy On success, the name of the key that signed.
     * @return True only if the file is well formed, names a key in @p keys, and its signature
     *   holds for @p index under that key.
     */
    static bool verify(const QByteArray &index, const QByteArray &signatureFile,
                       const QList<RegistryTrustedKey> &keys, QString *why = nullptr,
                       QString *signedBy = nullptr);

    /**
     * @param[in] message The signed bytes.
     * @param[in] signature 64 bytes.
     * @param[in] publicKey 32 bytes.
     * @return True if @p signature is the Ed25519 signature of @p message under @p publicKey.
     */
    static bool verifyEd25519(const QByteArray &message, const QByteArray &signature,
                              const QByteArray &publicKey);
};
}
