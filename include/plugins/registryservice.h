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
#include "plugins/registrysignature.h"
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
    /** @brief Listings that were not there when the listings were last marked as seen.
     * Nothing counts as new before the first mark. */
    QStringList newListings() const;
    /** @brief Remember the listings of the kept catalogue as seen. */
    void markListingsSeen();

    /** @brief The kept catalogue; empty until one was fetched on this computer. */
    const RegistryCatalog &catalog() const { return mCatalog; }
    bool hasCatalog() const { return mHasCatalog; }
    bool busy() const { return !mReply.isNull(); }

    /**
     * @brief The keys a catalogue's signature is accepted from.
     * @details Starts as RegistrySignature::builtInKeys(). With at least one key, a catalogue
     *   is kept only if `<address>.sig` holds for one of them, and a kept copy whose
     *   signature no longer holds is not loaded. With none, a catalogue is kept unsigned
     *   and verified() stays false. Setting the keys re-reads the kept copy under them.
     */
    void setTrustedKeys(const QList<RegistryTrustedKey> &keys);
    const QList<RegistryTrustedKey> &trustedKeys() const { return mKeys; }
    /** @brief True if the kept catalogue's signature holds for a trusted key. */
    bool verified() const { return mVerified; }
    /** @brief The name of the key that signed the kept catalogue; empty if !verified(). */
    QString signedBy() const { return mSignedBy; }
    /** @brief The address of the signature that belongs to a catalogue address. */
    static QString signatureUrl(const QString &indexUrl) { return indexUrl + QStringLiteral(".sig"); }

    /** @brief Why no request can be made now, in words for the user; empty if one can. */
    QString blockedReason() const;
    /// The network object and settings requests are made with; an installation uses the same.
    QNetworkAccessManager *network() const { return mNetwork; }
    QSettings *settings() const { return mSettings; }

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
    void onSignatureReply();
    /** @brief Start one bare request under the catalogue's rules. */
    QNetworkReply *request(const QString &address);
    /** @brief Save and adopt a catalogue that passed every check. */
    void keep(const RegistryCatalog &catalog, const QByteArray &index, const QByteArray &signature,
              const QString &signedBy);
    /** @brief Forget the kept copy, in memory and on disk. */
    void forget();
    QString cacheFile() const;
    QString signatureFile() const;

    QSettings *mSettings;             ///< Borrowed.
    QNetworkAccessManager *mNetwork;  ///< Borrowed.
    QString mCacheDirectory;
    RegistryCatalog mCatalog;
    bool mHasCatalog = false;
    QList<RegistryTrustedKey> mKeys;
    bool mVerified = false;
    QString mSignedBy;
    QByteArray mPendingIndex; ///< A downloaded index waiting for its signature.
    QPointer<QNetworkReply> mReply; ///< The request in flight: the index, then its signature.
};
}
