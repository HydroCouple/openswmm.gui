/**
 * @file registrysignature.cpp
 * @brief Reading and checking the plugin catalogue's signature.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "plugins/registrysignature.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <openssl/evp.h>

namespace openswmmvis
{
namespace
{
QString tr(const char *text)
{
    return QCoreApplication::translate("RegistrySignature", text);
}
constexpr qsizetype kMaxSignatureFileBytes = 16 * 1024;
}

QString RegistryTrustedKey::id() const
{
    return QString::fromLatin1(
        QCryptographicHash::hash(publicKey, QCryptographicHash::Sha256).toHex());
}

QList<RegistryTrustedKey> RegistrySignature::builtInKeys()
{
    // The public half of the key the HydroCouple Registry signs its index with, as the
    // registry publishes it in keys/index-signing.pub. Its identifier there is
    // 2b9ec7376fdc3d1059a880f49a872b04ec6f4d4bb9cc3ae1fe51a8d7f2372d60. The private half never
    // enters this repository. A replacement key is added beside this one, and this one is
    // removed only after copies that know the new key have been out long enough.
    return {{QStringLiteral("HydroCouple Registry"),
             QByteArray::fromHex(
                 "d99fe19565c7d6c75515f3fa4fe8672e954dca4faef456f90719e0d8086afa0d")}};
}

bool RegistrySignature::verifyEd25519(const QByteArray &message, const QByteArray &signature,
                                      const QByteArray &publicKey)
{
    if (signature.size() != 64 || publicKey.size() != 32)
        return false;
    EVP_PKEY *key = EVP_PKEY_new_raw_public_key(
        EVP_PKEY_ED25519, nullptr, reinterpret_cast<const unsigned char *>(publicKey.constData()),
        static_cast<size_t>(publicKey.size()));
    if (!key)
        return false;
    bool holds = false;
    if (EVP_MD_CTX *context = EVP_MD_CTX_new()) {
        holds = EVP_DigestVerifyInit(context, nullptr, nullptr, nullptr, key) == 1 &&
                EVP_DigestVerify(context,
                                 reinterpret_cast<const unsigned char *>(signature.constData()),
                                 static_cast<size_t>(signature.size()),
                                 reinterpret_cast<const unsigned char *>(message.constData()),
                                 static_cast<size_t>(message.size())) == 1;
        EVP_MD_CTX_free(context);
    }
    EVP_PKEY_free(key);
    return holds;
}

bool RegistrySignature::verify(const QByteArray &index, const QByteArray &signatureFile,
                               const QList<RegistryTrustedKey> &keys, QString *why,
                               QString *signedBy)
{
    const auto refuse = [why](const QString &reason) {
        if (why)
            *why = reason;
        return false;
    };
    if (signatureFile.size() > kMaxSignatureFileBytes)
        return refuse(tr("The catalogue's signature file is too large to be one."));
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(signatureFile, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return refuse(tr("The catalogue's signature file cannot be read."));
    const auto object = document.object();
    if (object.value(QLatin1String("schema")).toString() != schema())
        return refuse(tr("The catalogue's signature file is of a kind this version of SWMMVis "
                         "does not read."));
    if (object.value(QLatin1String("algorithm")).toString() != QLatin1String("ed25519"))
        return refuse(tr("The catalogue is signed in a way this version of SWMMVis does not check."));

    const auto keyId = object.value(QLatin1String("keyId")).toString();
    const RegistryTrustedKey *key = nullptr;
    for (const auto &candidate : keys)
        if (candidate.publicKey.size() == 32 && candidate.id() == keyId)
            key = &candidate;
    if (!key)
        return refuse(tr("The catalogue is signed with a key this copy of SWMMVis does not know."));

    static const QRegularExpression base64(QStringLiteral("^[A-Za-z0-9+/]{86}==$"));
    const auto text = object.value(QLatin1String("signature")).toString();
    if (!base64.match(text).hasMatch())
        return refuse(tr("The catalogue's signature file carries no usable signature."));
    const auto signature = QByteArray::fromBase64(text.toLatin1());

    // The file also says which index it was made for, so a catalogue replaced between the two
    // requests is told apart from one that was tampered with. The signature decides either way.
    const auto named = object.value(QLatin1String("sha256")).toString();
    const auto actual = QString::fromLatin1(
        QCryptographicHash::hash(index, QCryptographicHash::Sha256).toHex());
    if (!verifyEd25519(index, signature, key->publicKey))
        return refuse(named != actual
                          ? tr("The catalogue and its signature do not belong together. The "
                               "catalogue may have been updated during the check; try again.")
                          : tr("The catalogue's signature does not hold, so it was not kept."));
    if (signedBy)
        *signedBy = key->name;
    return true;
}
}
