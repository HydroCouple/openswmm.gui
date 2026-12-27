/**
 * @file registrytestsupport.h
 * @brief A stand-in network manager for the plugin catalogue tests: it counts every request
 *        it is given and answers from memory, so no test touches the network.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "plugins/registryservice.h"
#include "plugins/registrysignature.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFileInfo>
#include <QHash>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QScopedPointer>
#include <QSettings>
#include <QTimer>
#include <cstring>

#include <openssl/evp.h>

namespace registrytest
{
/** @brief A reply that holds its answer in memory and finishes on the next event-loop turn. */
/// What became of the last answer a `CountingNetwork` gave.
struct Delivery {
    qint64 handedOut = 0; ///< Bytes the reader took.
    bool aborted = false; ///< Whether the reader stopped it.
};

class MemoryReply final : public QNetworkReply
{
public:
    /// With `chunk` above zero the body arrives that many bytes at a time, as a download
    /// does; otherwise all of it is there at once.
    MemoryReply(const QNetworkRequest &request, int status, const QByteArray &body, QObject *parent,
                const QByteArray &location = {}, qint64 chunk = 0, Delivery *delivery = nullptr)
        : QNetworkReply(parent), mBody(body), mChunk(chunk), mDelivery(delivery),
          mReleased(chunk > 0 ? 0 : body.size())
    {
        if (!location.isEmpty())
            setRawHeader("Location", location);
        setRequest(request);
        setUrl(request.url());
        setOperation(QNetworkAccessManager::GetOperation);
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
        step();
    }
    void abort() override
    {
        mAborted = true;
        if (mDelivery)
            mDelivery->aborted = true;
    }
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return mReleased - mOffset; }

protected:
    qint64 readData(char *data, qint64 maxSize) override
    {
        const qint64 count = qMin(maxSize, mReleased - mOffset);
        if (count <= 0)
            return -1;
        std::memcpy(data, mBody.constData() + mOffset, size_t(count));
        mOffset += count;
        if (mDelivery)
            mDelivery->handedOut += count;
        return count;
    }

private:
    void step()
    {
        QTimer::singleShot(0, this, [this] {
            if (mAborted)
                return;
            if (mReleased < mBody.size()) {
                mReleased = qMin(qint64(mBody.size()), mReleased + mChunk);
                emit readyRead();
                step();
                return;
            }
            setFinished(true);
            emit finished();
        });
    }

    QByteArray mBody;
    qint64 mChunk = 0;
    Delivery *mDelivery = nullptr;
    qint64 mReleased = 0;
    qint64 mOffset = 0;
    bool mAborted = false;
};

/** @brief Counts every request it is given and answers it without any network. */
class CountingNetwork final : public QNetworkAccessManager
{
public:
    using QNetworkAccessManager::QNetworkAccessManager;
    int status = 200;
    QByteArray body;
    /// What a request for an address ending in `.sig` is answered with.
    int signatureStatus = 404;
    QByteArray signatureBody;
    /// What a request for one exact address is answered with; looked up before the rest.
    struct Answer {
        int status = 200;
        QByteArray body;
        QByteArray location; ///< The Location header of a redirect.
    };
    QHash<QString, Answer> answers;
    QList<QNetworkRequest> requests;
    /// Above zero, bodies arrive this many bytes at a time.
    qint64 chunk = 0;
    /// What became of the answer to the last request.
    Delivery delivery;

protected:
    QNetworkReply *createRequest(Operation, const QNetworkRequest &request, QIODevice *) override
    {
        requests.append(request);
        delivery = {};
        const auto answer = answers.constFind(request.url().toString());
        if (answer != answers.constEnd())
            return new MemoryReply(request, answer->status, answer->body, this, answer->location, chunk,
                                   &delivery);
        if (request.url().path().endsWith(QLatin1String(".sig")))
            return new MemoryReply(request, signatureStatus, signatureBody, this, {}, chunk, &delivery);
        return new MemoryReply(request, status, body, this, {}, chunk, &delivery);
    }
};

/** @brief The index fixture's bytes. */
/**
 * @brief A signing key for tests only: the first test key of RFC 8032, section 7.1. Its
 *   private half is published in that document, so it protects nothing.
 */
struct TestKey {
    QByteArray seed;      ///< The 32 private bytes.
    QByteArray publicKey; ///< The 32 public bytes.
    openswmmvis::RegistryTrustedKey trusted(const QString &name = QStringLiteral("test key")) const
    {
        return {name, publicKey};
    }
};
inline TestKey testKey()
{
    return {QByteArray::fromHex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60"),
            QByteArray::fromHex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a")};
}
/** @brief A second key, RFC 8032's test 2, for a signature by someone else. */
inline TestKey otherKey()
{
    return {QByteArray::fromHex("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb"),
            QByteArray::fromHex("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c")};
}
/** @brief The Ed25519 signature of a message under a private seed; empty on failure. */
inline QByteArray signEd25519(const QByteArray &message, const QByteArray &seed)
{
    QByteArray signature(64, '\0');
    size_t length = 64;
    EVP_PKEY *key = EVP_PKEY_new_raw_private_key(
        EVP_PKEY_ED25519, nullptr, reinterpret_cast<const unsigned char *>(seed.constData()),
        size_t(seed.size()));
    EVP_MD_CTX *context = EVP_MD_CTX_new();
    const bool ok = key && context &&
                    EVP_DigestSignInit(context, nullptr, nullptr, nullptr, key) == 1 &&
                    EVP_DigestSign(context, reinterpret_cast<unsigned char *>(signature.data()),
                                   &length,
                                   reinterpret_cast<const unsigned char *>(message.constData()),
                                   size_t(message.size())) == 1 &&
                    length == 64;
    EVP_MD_CTX_free(context);
    EVP_PKEY_free(key);
    return ok ? signature : QByteArray();
}
/** @brief The `index.json.sig` the registry would publish for an index, signed with a key. */
inline QByteArray signatureFileFor(const QByteArray &index, const TestKey &key = testKey())
{
    QJsonObject object;
    object.insert(QLatin1String("schema"), openswmmvis::RegistrySignature::schema());
    object.insert(QLatin1String("algorithm"), QStringLiteral("ed25519"));
    object.insert(QLatin1String("keyId"), key.trusted().id());
    object.insert(QLatin1String("sequence"),
                  QJsonDocument::fromJson(index).object().value(QLatin1String("sequence")));
    object.insert(QLatin1String("sha256"),
                  QString::fromLatin1(
                      QCryptographicHash::hash(index, QCryptographicHash::Sha256).toHex()));
    object.insert(QLatin1String("signature"),
                  QString::fromLatin1(signEd25519(index, key.seed).toBase64()));
    return QJsonDocument(object).toJson();
}
inline QByteArray fixture()
{
    QFile file(QStringLiteral(REGISTRY_FIXTURE));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/**
 * @brief The catalogue service as a copy of SWMMVis with no built-in key has it.
 * @details The tests sign with their own key, never the registry's, whose private half no
 *  test can have. So each starts without a key and sets the test key where it needs one.
 */
class KeylessService : public openswmmvis::RegistryService
{
public:
    KeylessService(QSettings *settings, QNetworkAccessManager *network,
                   const QString &cacheDirectory)
        : RegistryService(settings, network, cacheDirectory)
    {
        setTrustedKeys({});
    }
};

/** @brief A file of the copy of the registry's index as it was published, signed, on
 *  2026-12-27. It lets a test check the built-in key without the network. */
inline QByteArray published(const char *name)
{
    QFile file(QFileInfo(QStringLiteral(REGISTRY_FIXTURE)).dir().filePath(
        QStringLiteral("published_2026-12-27/") + QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/** @brief One case's own folder, settings and stand-in network. The folder is emptied when
 *  the case starts and left in place when it ends, with a line in `requests_seen.txt`. */
struct Case {
    explicit Case(const QString &name)
        : folder(QDir(QStringLiteral(REGISTRY_OUTPUT_DIRECTORY)).filePath(name)),
          cache(QDir(folder).filePath(QStringLiteral("registry")))
    {
        QDir(folder).removeRecursively();
        QDir().mkpath(folder);
        settings.reset(new QSettings(QDir(folder).filePath(QStringLiteral("settings.ini")),
                                     QSettings::IniFormat));
        network.body = fixture();
    }
    ~Case()
    {
        QFile log(QDir(QStringLiteral(REGISTRY_OUTPUT_DIRECTORY))
                      .filePath(QStringLiteral("requests_seen.txt")));
        if (log.open(QIODevice::Append | QIODevice::Text)) {
            QStringList urls;
            for (const auto &request : network.requests)
                urls << request.url().toString();
            log.write(QStringLiteral("%1: %2 request(s) %3\n")
                          .arg(QFileInfo(folder).fileName())
                          .arg(network.requests.size())
                          .arg(urls.join(QLatin1Char(' ')))
                          .toUtf8());
        }
        settings->sync();
    }
    /** @brief Put the fixture where the service keeps its copy, as an earlier check would. */
    void keepFixture()
    {
        QDir().mkpath(cache);
        QFile file(QDir(cache).filePath(QStringLiteral("index.json")));
        if (file.open(QIODevice::WriteOnly))
            file.write(fixture());
    }
    /** @brief Answer the next check with an index and the signature a key gives it. */
    void serveSigned(const QByteArray &index, const TestKey &key = testKey())
    {
        network.body = index;
        network.signatureStatus = 200;
        network.signatureBody = signatureFileFor(index, key);
    }
    QString folder;
    QString cache;
    QScopedPointer<QSettings> settings;
    CountingNetwork network;
};
}
