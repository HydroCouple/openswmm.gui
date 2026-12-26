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
}

RegistryService::RegistryService(QSettings *settings, QNetworkAccessManager *network,
                                 const QString &cacheDirectory, QObject *parent)
    : QObject(parent), mSettings(settings), mNetwork(network), mCacheDirectory(cacheDirectory)
{
    loadCache();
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
    if (trimmed.isEmpty() || trimmed == defaultIndexUrl())
        mSettings->remove(kIndexUrl);
    else
        mSettings->setValue(kIndexUrl, trimmed);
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

bool RegistryService::checkNow()
{
    if (busy() || !blockedReason().isEmpty())
        return false;
    QNetworkRequest request{QUrl(indexUrl(), QUrl::StrictMode)};
    // The request names the application and its version, as any web request does, and
    // carries nothing else of the application's or the user's.
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("SWMMVis/%1").arg(QCoreApplication::applicationVersion()));
    // Qt would otherwise fill this in from the computer's language setting.
    request.setRawHeader("Accept-Language", "en");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    // A host that never answers must not leave Check now disabled for good.
    request.setTransferTimeout(30'000);
    mReply = mNetwork->get(request);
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
    if (mHasCatalog && catalog->sequence() < mCatalog.sequence()) {
        emit checkFinished(false, tr("The downloaded catalogue is older than the one kept on this "
                                     "computer, so it was not kept."));
        return;
    }
    QDir().mkpath(mCacheDirectory);
    QSaveFile file(cacheFile());
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        emit checkFinished(false, tr("The catalogue could not be saved in %1.").arg(mCacheDirectory));
        return;
    }
    mCatalog = *catalog;
    mHasCatalog = true;
    mSettings->setValue(kLastChecked, QDateTime::currentDateTimeUtc());
    emit catalogChanged();
    emit checkFinished(true, tr("%n listing(s) in the catalogue.", nullptr,
                                static_cast<int>(mCatalog.components().size())));
}

void RegistryService::loadCache()
{
    QFile file(cacheFile());
    if (!file.open(QIODevice::ReadOnly))
        return;
    if (auto catalog = RegistryCatalog::parse(file.readAll())) {
        mCatalog = *catalog;
        mHasCatalog = true;
    }
}

QString RegistryService::cacheFile() const
{
    return QDir(mCacheDirectory).filePath(QStringLiteral("index.json"));
}
}
