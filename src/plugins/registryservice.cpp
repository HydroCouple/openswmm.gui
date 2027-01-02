/**
 * @file registryservice.cpp
 * @brief The catalogue request, its conditions and the kept copy.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "plugins/registryservice.h"
#include "plugins/extensionnetwork.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>

namespace openswmmvis
{
namespace
{
const QString kCheck = QStringLiteral("registry/check");
const QString kIndexUrl = QStringLiteral("registry/indexUrl");
const QString kAsked = QStringLiteral("registry/asked");
const QString kLastChecked = QStringLiteral("registry/lastChecked");
const QString kOffline = QStringLiteral("extensions/network/offline");
/// An index is a few kilobytes per listing; anything this large is not one.
constexpr qint64 kMaxIndexBytes = 8 * 1024 * 1024;
/// The highest catalogue sequence kept from the current address, so an older catalogue is
/// refused even after the kept copy is gone.
const QString kSequenceFloor = QStringLiteral("registry/sequenceFloor");
const QString kSeenListings = QStringLiteral("registry/seenListings");
constexpr qint64 kMaxSignatureBytes = 16 * 1024;
}

RegistryService::RegistryService(QSettings *settings, QNetworkAccessManager *network,
                                 const QString &cacheDirectory, QObject *parent)
    : QObject(parent), mSettings(settings), mNetwork(network), mCacheDirectory(cacheDirectory),
      mKeys(RegistrySignature::builtInKeys())
{
    loadCache();
}

void RegistryService::setTrustedKeys(const QList<RegistryTrustedKey> &keys)
{
    mKeys = keys;
    mCatalog = RegistryCatalog();
    mHasCatalog = false;
    mVerified = false;
    mSignedBy.clear();
    loadCache();
    emit catalogChanged();
}

RegistryService *RegistryService::instance()
{
    static RegistryService *service = nullptr;
    if (!service) {
        auto *settings = new QSettings(qApp);
        const auto cache =
            QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
                .filePath(QStringLiteral("registry"));
        service = new RegistryService(settings, new ExtensionNetwork(settings, qApp), cache, qApp);
    }
    return service;
}

QString RegistryService::defaultIndexUrl()
{
    return QStringLiteral("https://registry.hydrocouple.org/index.json");
}

RegistryService::CheckPolicy RegistryService::checkPolicy() const
{
    const auto value = mSettings->value(kCheck).toString();
    if (value == QLatin1String("daily"))
        return CheckPolicy::Daily;
    if (value == QLatin1String("never"))
        return CheckPolicy::Never;
    return CheckPolicy::Ask;
}

void RegistryService::setCheckPolicy(CheckPolicy policy)
{
    if (policy == checkPolicy() && mSettings->contains(kCheck))
        return;
    mSettings->setValue(kCheck, policy == CheckPolicy::Daily   ? QStringLiteral("daily")
                                : policy == CheckPolicy::Never ? QStringLiteral("never")
                                                               : QStringLiteral("ask"));
    emit settingsChanged();
}

QString RegistryService::indexUrl() const
{
    const auto address = mSettings->value(kIndexUrl).toString().trimmed();
    return address.isEmpty() ? defaultIndexUrl() : address;
}

void RegistryService::setIndexUrl(const QString &address)
{
    const auto trimmed = address.trimmed();
    if (trimmed == mSettings->value(kIndexUrl).toString())
        return;
    const auto before = indexUrl();
    if (trimmed.isEmpty() || trimmed == defaultIndexUrl())
        mSettings->remove(kIndexUrl);
    else
        mSettings->setValue(kIndexUrl, trimmed);
    // The kept copy is the catalogue of the address it came from. Another address starts
    // with none, so its first catalogue is not measured against a different one's sequence.
    if (indexUrl() != before)
        forget();
    emit settingsChanged();
}

bool RegistryService::asked() const
{
    return mSettings->value(kAsked, false).toBool();
}

void RegistryService::setAsked(bool asked)
{
    if (asked == this->asked())
        return;
    mSettings->setValue(kAsked, asked);
    emit settingsChanged();
}

QDateTime RegistryService::lastChecked() const
{
    return mSettings->value(kLastChecked).toDateTime();
}

QString RegistryService::blockedReason() const
{
    if (mSettings->value(kOffline, false).toBool())
        return tr("Work offline is on, so the catalogue is not requested.");
    if (checkPolicy() == CheckPolicy::Never)
        return tr("The plugin catalogue is set to Never check.");
    const QUrl url(indexUrl(), QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QLatin1String("https") || url.host().isEmpty() ||
        !url.userInfo().isEmpty())
        return tr("The catalogue address must be a secure address that begins with https://.");
    return {};
}

QNetworkReply *RegistryService::request(const QString &address)
{
    QNetworkRequest request{QUrl(address, QUrl::StrictMode)};
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("SWMMVis/%1").arg(QCoreApplication::applicationVersion()));
    request.setRawHeader("Accept-Language", "en");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setTransferTimeout(30'000);
    return mNetwork->get(request);
}

QStringList RegistryService::newListings() const
{
    QStringList fresh;
    if (!mHasCatalog || !mSettings->contains(kSeenListings))
        return fresh;
    const auto seen = mSettings->value(kSeenListings).toStringList();
    for (const auto &component : mCatalog.components())
        if (!seen.contains(component.id))
            fresh << component.id;
    return fresh;
}

void RegistryService::markListingsSeen()
{
    if (!mHasCatalog)
        return;
    QStringList ids;
    for (const auto &component : mCatalog.components())
        ids << component.id;
    mSettings->setValue(kSeenListings, ids);
}

bool RegistryService::checkNow()
{
    if (busy() || !blockedReason().isEmpty())
        return false;
    mReply = request(indexUrl());
    connect(mReply, &QNetworkReply::finished, this, &RegistryService::onReply);
    connect(mReply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64) {
        if (received > kMaxIndexBytes && mReply)
            mReply->abort();
    });
    emit checkStarted();
    return true;
}

bool RegistryService::checkIfDue()
{
    if (checkPolicy() != CheckPolicy::Daily)
        return false;
    const auto last = lastChecked();
    if (last.isValid() && last.secsTo(QDateTime::currentDateTimeUtc()) < 24 * 60 * 60)
        return false;
    return checkNow();
}

void RegistryService::onReply()
{
    QNetworkReply *reply = mReply;
    mReply.clear();
    if (!reply)
        return;
    reply->deleteLater();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() != QNetworkReply::NoError) {
        emit checkFinished(false, tr("The catalogue could not be downloaded: %1")
                                      .arg(reply->errorString()));
        return;
    }
    if (status != 200) {
        emit checkFinished(false, status >= 300 && status < 400
                                      ? tr("The catalogue address sends the request elsewhere, "
                                           "which is not followed.")
                                      : tr("The catalogue host answered with status %1.").arg(status));
        return;
    }
    const auto bytes = reply->read(kMaxIndexBytes + 1);
    if (bytes.size() > kMaxIndexBytes) {
        emit checkFinished(false, tr("The file at the catalogue address is too large to be a catalogue."));
        return;
    }
    QString why;
    auto catalog = RegistryCatalog::parse(bytes, &why);
    if (!catalog) {
        emit checkFinished(false, tr("The downloaded file was not kept. %1").arg(why));
        return;
    }
    const qint64 floor = qMax(mHasCatalog ? mCatalog.sequence() : qint64(0),
                              mSettings->value(kSequenceFloor, 0).toLongLong());
    if (catalog->sequence() < floor) {
        emit checkFinished(false, tr("The downloaded catalogue is older than the one kept on this "
                                     "computer, so it was not kept."));
        return;
    }
    if (mKeys.isEmpty()) {
        keep(*catalog, bytes, {}, {});
        return;
    }
    // A key is built in, so the catalogue counts only with its signature.
    if (const auto blocked = blockedReason(); !blocked.isEmpty()) {
        emit checkFinished(false, blocked);
        return;
    }
    mPendingIndex = bytes;
    mReply = request(signatureUrl(indexUrl()));
    connect(mReply, &QNetworkReply::finished, this, &RegistryService::onSignatureReply);
    connect(mReply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64) {
        if (received > kMaxSignatureBytes && mReply)
            mReply->abort();
    });
}

void RegistryService::onSignatureReply()
{
    QNetworkReply *reply = mReply;
    mReply.clear();
    const QByteArray index = mPendingIndex;
    mPendingIndex.clear();
    if (!reply)
        return;
    reply->deleteLater();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() != QNetworkReply::NoError) {
        emit checkFinished(false, tr("The catalogue's signature could not be downloaded, so the "
                                     "catalogue was not kept: %1")
                                      .arg(reply->errorString()));
        return;
    }
    if (status != 200) {
        emit checkFinished(false, tr("The catalogue has no signature at its address (status %1), "
                                     "so it was not kept.")
                                      .arg(status));
        return;
    }
    const auto signature = reply->read(kMaxSignatureBytes + 1);
    QString why;
    QString signedBy;
    if (!RegistrySignature::verify(index, signature, mKeys, &why, &signedBy)) {
        emit checkFinished(false, why);
        return;
    }
    // Read once already in onReply(); these are the same bytes.
    if (auto catalog = RegistryCatalog::parse(index))
        keep(*catalog, index, signature, signedBy);
}

void RegistryService::keep(const RegistryCatalog &catalog, const QByteArray &index,
                           const QByteArray &signature, const QString &signedBy)
{
    QDir().mkpath(mCacheDirectory);
    bool saved = true;
    if (signature.isEmpty()) {
        QFile::remove(signatureFile());
    } else {
        QSaveFile beside(signatureFile());
        saved = beside.open(QIODevice::WriteOnly) && beside.write(signature) == signature.size() &&
                beside.commit();
    }
    QSaveFile file(cacheFile());
    if (!saved || !file.open(QIODevice::WriteOnly) || file.write(index) != index.size() ||
        !file.commit()) {
        emit checkFinished(false, tr("The catalogue could not be saved in %1.").arg(mCacheDirectory));
        return;
    }
    mCatalog = catalog;
    mHasCatalog = true;
    mVerified = !signature.isEmpty();
    mSignedBy = signedBy;
    mSettings->setValue(kSequenceFloor, mCatalog.sequence());
    mSettings->setValue(kLastChecked, QDateTime::currentDateTimeUtc());
    emit catalogChanged();
    emit checkFinished(true, tr("%n listing(s) in the catalogue.", nullptr,
                                static_cast<int>(mCatalog.components().size())));
}

void RegistryService::forget()
{
    QFile::remove(cacheFile());
    QFile::remove(signatureFile());
    mSettings->remove(kSequenceFloor);
    const bool had = mHasCatalog;
    mCatalog = RegistryCatalog();
    mHasCatalog = false;
    mVerified = false;
    mSignedBy.clear();
    if (had)
        emit catalogChanged();
}

void RegistryService::loadCache()
{
    QFile file(cacheFile());
    if (!file.open(QIODevice::ReadOnly))
        return;
    const auto index = file.readAll();
    QString signedBy;
    if (!mKeys.isEmpty()) {
        // A kept copy counts only while its signature holds, so a copy changed on disk is
        // not shown as the catalogue.
        QFile beside(signatureFile());
        if (!beside.open(QIODevice::ReadOnly) ||
            !RegistrySignature::verify(index, beside.readAll(), mKeys, nullptr, &signedBy))
            return;
    }
    if (auto catalog = RegistryCatalog::parse(index)) {
        mCatalog = *catalog;
        mHasCatalog = true;
        mVerified = !mKeys.isEmpty();
        mSignedBy = signedBy;
    }
}

QString RegistryService::cacheFile() const
{
    return QDir(mCacheDirectory).filePath(QStringLiteral("index.json"));
}

QString RegistryService::signatureFile() const
{
    return QDir(mCacheDirectory).filePath(QStringLiteral("index.json.sig"));
}
}
