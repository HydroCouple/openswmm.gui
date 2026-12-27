/**
 * @file registryinstaller.h
 * @brief Installs one component from the signed plugin catalogue, check by check.
 *
 * The order is fixed: source, download, integrity, unpack, identity, compatibility, consent,
 * activate. A failed check deletes what was downloaded and installs nothing. Nothing is
 * requested before start(), nothing is put in the component store before confirm(), and no
 * file of the package is ever run or loaded here. Loading is the business of whatever reads
 * the store after a restart, which checks each file against the receipt first.
 */
#pragma once

#include "plugins/componentstore.h"
#include "plugins/registrycatalog.h"
#include "plugins/strictzip.h"

#include <QCryptographicHash>
#include <QFile>
#include <QObject>
#include <QPointer>
#include <QUrl>

#include <functional>
#include <memory>
#include <optional>

class QNetworkAccessManager;
class QNetworkReply;
class QSettings;

namespace openswmmvis
{

class RegistryService;

class RegistryInstaller : public QObject
{
    Q_OBJECT
public:
    /// The checks, in the order they are made.
    enum class Step {
        Source = 1,    ///< Every address is on the release pages of the registered repository.
        Download,      ///< Fetched into the store's incoming folder; never more than the catalogue says.
        Integrity,     ///< SHA-256 equals the signed catalogue's.
        Unpack,        ///< Strictly: no links, no paths out of the folder, bounded size.
        Identity,      ///< The package is the component and version the catalogue names.
        Compatibility, ///< Its native parts fit this SWMMVis.
        Consent,       ///< The user is shown what it is and agrees.
        Activate       ///< Moved into the store in one step, with a receipt.
    };
    Q_ENUM(Step)

    enum class State { Idle, Working, AwaitingConsent, Installed, Failed, Cancelled };
    Q_ENUM(State)

    /// One file to request for one part.
    struct Download {
        int part = 0; ///< Index into the component's parts.
        RegistryArtifact artifact;
    };

    /// What an installation would do. Made without any request.
    struct Plan {
        RegistryComponent component;
        qint64 indexSequence = 0;
        QList<Download> downloads;
        QStringList leftOut; ///< A sentence for each part SWMMVis does not install.
        QStringList replaces; ///< Versions installed now, which this one takes the place of.
        qint64 bytes = 0;    ///< Sum of the download sizes.
    };

    /// What the unpacked package holds, for the consent screen.
    struct Contents {
        QStringList nativeFiles; ///< Libraries and programs: code that would run with the user's rights.
        QStringList scripts;     ///< Script files. SWMMVis never runs them.
        QStringList pythonFiles;
        QStringList skills;      ///< Names of assistant skills: text an AI assistant acts on.
        int files = 0;
        qint64 bytes = 0;
    };

    /// Says why a library must not be installed as a SWMMVis extension, or nothing if it may.
    /// Must not load the library.
    using LibraryCheck = std::function<QString(const QString &path)>;

    RegistryInstaller(RegistryService *service, ComponentStore *store, QNetworkAccessManager *network,
                      QSettings *settings, QObject *parent = nullptr);
    ~RegistryInstaller() override;

    void setHost(const RegistryHost &host) { mHost = host; }
    void setLibraryCheck(LibraryCheck check) { mLibraryCheck = std::move(check); }
    void setLimits(const StrictZipLimits &limits) { mLimits = limits; }

    /// What installing `id` would fetch, or nothing with the reason in `why`. No request.
    std::optional<Plan> plan(const QString &id, QString *why = nullptr) const;

    /// Begin: checks 1 to 6. False, with message() set, when refused before any request.
    bool start(const QString &id);
    /// The user agreed (check 7): activate. Only while AwaitingConsent.
    void confirm();
    /// Stop and delete what was fetched. Allowed in any state.
    void cancel();

    State state() const { return mState; }
    Step step() const { return mStep; }
    bool busy() const { return mState == State::Working || mState == State::AwaitingConsent; }
    /// The outcome sentence of the last installation, or why start() refused.
    QString message() const { return mMessage; }
    const Plan &currentPlan() const { return mPlan; }
    const Contents &contents() const { return mContents; }

    /// The hosts a release download may be redirected to.
    static QStringList releaseHosts();
    /// Why an address is not a release file of a repository; empty if it is.
    static QString sourceProblem(const QString &repository, const QUrl &address);
    /// Why a redirect must not be followed; empty if it may.
    static QString redirectProblem(const QString &repository, const QUrl &target);
    /// One short phrase naming a check, for messages.
    static QString stepName(Step step);

    /// Take out of use every installed version the catalogue has revoked, and say so: one
    /// sentence a version. Only a catalogue whose signature was checked is obeyed.
    static QStringList applyRevocations(const RegistryService *service, ComponentStore *store);

signals:
    void stepChanged(openswmmvis::RegistryInstaller::Step step);
    void downloadProgress(qint64 received, qint64 total);
    void awaitingConsent();
    void finished(bool ok, const QString &message);

private:
    void enter(Step step);
    void fail(const QString &reason);
    void cleanUp();
    void nextDownload();
    void request(const QUrl &address);
    void onReadyRead();
    void onFinished();
    void checkPackage();
    QString stagingPath(const QString &name) const;

    RegistryService *mService;       ///< Borrowed.
    ComponentStore *mStore;          ///< Borrowed.
    QNetworkAccessManager *mNetwork; ///< Borrowed.
    QSettings *mSettings;            ///< Borrowed.
    RegistryHost mHost = RegistryHost::current();
    LibraryCheck mLibraryCheck;
    StrictZipLimits mLimits;

    State mState = State::Idle;
    Step mStep = Step::Source;
    QString mMessage;
    Plan mPlan;
    Contents mContents;
    QString mStaging;                ///< This installation's folder inside the store's incoming folder.
    int mCurrent = -1;               ///< The download in flight.
    int mRedirects = 0;
    qint64 mReceived = 0;
    qint64 mReceivedBefore = 0;      ///< Bytes of the downloads already finished.
    std::unique_ptr<QFile> mFile;
    std::unique_ptr<QCryptographicHash> mHash;
    QPointer<QNetworkReply> mReply;
};

} // namespace openswmmvis
