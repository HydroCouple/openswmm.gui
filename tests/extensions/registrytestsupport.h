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
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QScopedPointer>
#include <QSettings>
#include <QTimer>
#include <cstring>

namespace registrytest
{
/** @brief A reply that holds its answer in memory and finishes on the next event-loop turn. */
class MemoryReply final : public QNetworkReply
{
public:
    MemoryReply(const QNetworkRequest &request, int status, const QByteArray &body, QObject *parent)
        : QNetworkReply(parent), mBody(body)
    {
        setRequest(request);
        setUrl(request.url());
        setOperation(QNetworkAccessManager::GetOperation);
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
        QTimer::singleShot(0, this, [this] {
            setFinished(true);
            emit finished();
        });
    }
    void abort() override {}
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return mBody.size() - mOffset; }

protected:
    qint64 readData(char *data, qint64 maxSize) override
    {
        const qint64 count = qMin(maxSize, qint64(mBody.size()) - mOffset);
        if (count <= 0)
            return -1;
        std::memcpy(data, mBody.constData() + mOffset, size_t(count));
        mOffset += count;
        return count;
    }

private:
    QByteArray mBody;
    qint64 mOffset = 0;
};

/** @brief Counts every request it is given and answers it without any network. */
class CountingNetwork final : public QNetworkAccessManager
{
public:
    using QNetworkAccessManager::QNetworkAccessManager;
    int status = 200;
    QByteArray body;
    QList<QNetworkRequest> requests;

protected:
    QNetworkReply *createRequest(Operation, const QNetworkRequest &request, QIODevice *) override
    {
        requests.append(request);
        return new MemoryReply(request, status, body, this);
    }
};

/** @brief The index fixture's bytes. */
inline QByteArray fixture()
{
    QFile file(QStringLiteral(REGISTRY_FIXTURE));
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
    QString folder;
    QString cache;
    QScopedPointer<QSettings> settings;
    CountingNetwork network;
};
}
