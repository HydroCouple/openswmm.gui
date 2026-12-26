/**
 * @file registryservice.h
 * @brief Decides when the plugin catalogue may be requested, fetches it and keeps the copy.
 * @details The one place that makes the catalogue request. Nothing is requested unless the
 * user chose it: checkNow() is called from a button the user pressed, checkIfDue() only acts
 * under the Daily setting, and neither acts when Work offline is set or the setting is Never.
 * The request carries no identifier and no query; it is for one public file.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "plugins/registrycatalog.h"
#include <QDateTime>
#include <QObject>
#include <QPointer>

class QNetworkAccessManager;
class QNetworkReply;
class QSettings;

namespace openswmmvis
{
/** @brief GUI-thread controller for the catalogue; settings and network must outlive it. */
class RegistryService : public QObject
{
    Q_OBJECT
public:
    /** @brief When SWMMVis may request the catalogue by itself. */
    enum class CheckPolicy {
        Ask,   ///< Never by itself; only when the user presses Check now.
        Daily, ///< When the Plugins window opens, at most once in 24 hours.
        Never  ///< Not at all; Check now is refused too.
    };
    Q_ENUM(CheckPolicy)

    /** @brief Construct a service.
     * @param[in] settings Borrowed settings, read and written under `registry/` and read at
     *   `extensions/network/offline`.
     * @param[in] network Borrowed manager every request goes through. The application passes
     *   an ExtensionNetwork, which enforces HTTPS, Work offline and the allowed hosts again.
     * @param[in] cacheDirectory Folder that holds the kept copy, `index.json`.
     * @param[in] parent Optional QObject owner. */
    RegistryService(QSettings *settings, QNetworkAccessManager *network,
                    const QString &cacheDirectory, QObject *parent = nullptr);

    /** @brief The application's service, created on first use on the GUI thread. */
    static RegistryService *instance();
    /** @brief The catalogue address used when the user has entered none. */
    static QString defaultIndexUrl();

    CheckPolicy checkPolicy() const;
    void setCheckPolicy(CheckPolicy policy);
    /** @brief The address in use: the user's, or defaultIndexUrl(). */
    QString indexUrl() const;
    /** @brief Set the user's address; an empty one returns to defaultIndexUrl(). */
    void setIndexUrl(const QString &address);
    /** @brief True once the user has answered the first-use question. */
    bool asked() const;
    void setAsked(bool asked);
    /** @brief When the catalogue was last fetched; invalid if never. */
    QDateTime lastChecked() const;

    /** @brief The kept catalogue; empty until one was fetched on this computer. */
    const RegistryCatalog &catalog() const { return mCatalog; }
    bool hasCatalog() const { return mHasCatalog; }
    bool busy() const { return !mReply.isNull(); }

    /** @brief Why no request can be made now, in words for the user; empty if one can. */
    QString blockedReason() const;

    /** @brief Fetch now, because the user asked.
     * @return False, with no request made, if blockedReason() is not empty or a fetch is
     *   already running. */
    bool checkNow();
    /** @brief Fetch if the setting is Daily and the last fetch is 24 hours old or older.
     * @return True if a request was started. */
    bool checkIfDue();

signals:
    /** @brief The kept catalogue was replaced. */
    void catalogChanged();
    /** @brief A setting under `registry/` changed through this service. */
    void settingsChanged();
    void checkStarted();
    /** @brief A fetch ended.
     * @param ok True if a catalogue was read and kept.
     * @param message For the user: what was kept, or why nothing was. */
    void checkFinished(bool ok, const QString &message);

private:
    void loadCache();
    void onReply();
    QString cacheFile() const;

    QSettings *mSettings;             ///< Borrowed.
    QNetworkAccessManager *mNetwork;  ///< Borrowed.
    QString mCacheDirectory;
    RegistryCatalog mCatalog;
    bool mHasCatalog = false;
    QPointer<QNetworkReply> mReply;
};
}
