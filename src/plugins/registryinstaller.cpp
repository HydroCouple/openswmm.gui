/**
 * @file registryinstaller.cpp
 * @brief The eight checks an installation from the plugin catalogue passes before it is kept.
 */
#include "plugins/registryinstaller.h"

#include "plugins/registryservice.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSettings>
#include <QUuid>

#include <algorithm>

namespace openswmmvis
{

namespace
{
const QString kOffline = QStringLiteral("extensions/network/offline");
const QString kManifestName = QStringLiteral("hydrocouple-component.json");
constexpr int kMaxRedirects = 4;

/// "owner/repo" in lower case from the address of a GitHub repository, or nothing.
QString repositorySlug(const QString &repository)
{
    const QUrl url(repository, QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QLatin1String("https") ||
        url.host().compare(QLatin1String("github.com"), Qt::CaseInsensitive) != 0)
        return {};
    auto path = url.path();
    if (path.endsWith(QLatin1String(".git")))
        path.chop(4);
    const auto names = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (names.size() != 2)
        return {};
    return (names.at(0) + QLatin1Char('/') + names.at(1)).toLower();
}

bool plainHttps(const QUrl &url)
{
    return url.isValid() && url.scheme() == QLatin1String("https") && !url.host().isEmpty() &&
           url.userInfo().isEmpty() && url.port() == -1;
}

bool isScript(const QString &name)
{
    static const QStringList suffixes{QStringLiteral("sh"),  QStringLiteral("bash"), QStringLiteral("zsh"),
                                      QStringLiteral("command"), QStringLiteral("bat"), QStringLiteral("cmd"),
                                      QStringLiteral("ps1"), QStringLiteral("vbs"), QStringLiteral("js"),
                                      QStringLiteral("pl"),  QStringLiteral("rb")};
    return suffixes.contains(QFileInfo(name).suffix().toLower());
}

bool isNative(const QFileInfo &file)
{
    static const QStringList suffixes{QStringLiteral("dylib"), QStringLiteral("so"),  QStringLiteral("dll"),
                                      QStringLiteral("exe"),   QStringLiteral("bundle"), QStringLiteral("node"),
                                      QStringLiteral("pyd"),   QStringLiteral("a"),   QStringLiteral("lib")};
    const auto name = file.fileName().toLower();
    if (suffixes.contains(file.suffix().toLower()) || name.contains(QLatin1String(".so.")))
        return true;
    // A program with no telling suffix: the archive marked it executable and it is not a script.
    return file.isExecutable() && !isScript(name) && file.suffix().toLower() != QLatin1String("py");
}

/// The `name` of a skill from the block at the top of its SKILL.md, or nothing.
QString skillNameIn(const QString &file)
{
    QFile skill(file);
    if (!skill.open(QIODevice::ReadOnly) || skill.size() > (qint64(1) << 20))
        return {};
    const auto lines = QString::fromUtf8(skill.readAll()).split(QLatin1Char('\n'));
    if (lines.isEmpty() || lines.first().trimmed() != QLatin1String("---"))
        return {};
    for (int i = 1; i < lines.size(); ++i) {
        const auto line = lines.at(i);
        if (line.trimmed() == QLatin1String("---"))
            break;
        if (!line.startsWith(QLatin1String("name:")))
            continue;
        auto value = line.mid(5).trimmed();
        if (value.size() >= 2 && ((value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"'))) ||
                                  (value.startsWith(QLatin1Char('\'')) && value.endsWith(QLatin1Char('\'')))))
            value = value.mid(1, value.size() - 2);
        return value;
    }
    return {};
}

/// Every file under a folder, as paths relative to it with '/', sorted.
QStringList filesUnder(const QString &folder)
{
    QStringList found;
    const QDir root(folder);
    QDirIterator walk(folder, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    while (walk.hasNext())
        found.append(root.relativeFilePath(walk.next()));
    found.sort();
    return found;
}
} // namespace

RegistryInstaller::RegistryInstaller(RegistryService *service, ComponentStore *store,
                                     QNetworkAccessManager *network, QSettings *settings, QObject *parent)
    : QObject(parent), mService(service), mStore(store), mNetwork(network), mSettings(settings)
{
}

RegistryInstaller::~RegistryInstaller()
{
    if (busy())
        cancel();
}

QStringList RegistryInstaller::releaseHosts()
{
    // Where github.com sends a request for a release file.
    return {QStringLiteral("objects.githubusercontent.com"),
            QStringLiteral("release-assets.githubusercontent.com")};
}

QString RegistryInstaller::stepName(Step step)
{
    switch (step) {
    case Step::Source:        return tr("source check");
    case Step::Download:      return tr("download");
    case Step::Integrity:     return tr("checksum check");
    case Step::Unpack:        return tr("unpacking");
    case Step::Identity:      return tr("identity check");
    case Step::Compatibility: return tr("compatibility check");
    case Step::Consent:       return tr("your agreement");
    case Step::Activate:      return tr("installation");
    }
    return {};
}

QString RegistryInstaller::sourceProblem(const QString &repository, const QUrl &address)
{
    const auto slug = repositorySlug(repository);
    if (slug.isEmpty())
        return tr("Its source repository is not a GitHub repository, so its files are not fetched.");
    if (!plainHttps(address) || address.hasQuery() || address.hasFragment())
        return tr("The address of its file is not a plain secure address.");
    const auto prefix = QStringLiteral("/%1/releases/download/").arg(slug);
    if (address.host().compare(QLatin1String("github.com"), Qt::CaseInsensitive) != 0 ||
        !address.path().toLower().startsWith(prefix) || address.path().contains(QLatin1String("..")))
        return tr("Its file is not on the release pages of its own repository (%1).").arg(repository);
    if (!address.path().endsWith(QLatin1String(".zip"), Qt::CaseInsensitive))
        return tr("Its file is not a zip archive. SWMMVis installs zip archives only.");
    return {};
}

QString RegistryInstaller::redirectProblem(const QString &repository, const QUrl &target)
{
    if (!plainHttps(target) || target.hasFragment())
        return tr("The download was sent on to an address that is not a plain secure address.");
    if (releaseHosts().contains(target.host().toLower()))
        return {};
    if (sourceProblem(repository, target).isEmpty())
        return {};
    return tr("The download was sent on to %1, which is not where its repository keeps release files.")
        .arg(target.host());
}

std::optional<RegistryInstaller::Plan> RegistryInstaller::plan(const QString &id, QString *why) const
{
    const auto refuse = [why](const QString &reason) -> std::optional<Plan> {
        if (why)
            *why = reason;
        return std::nullopt;
    };
    if (!mService->hasCatalog())
        return refuse(tr("There is no catalogue yet."));
    if (!mService->verified())
        return refuse(mService->trustedKeys().isEmpty()
                          ? tr("This copy of SWMMVis has no key for the catalogue, so it cannot check "
                               "the catalogue's signature and installs nothing from it.")
                          : tr("The catalogue's signature has not been checked, so nothing is installed "
                               "from it. Press Check now."));
    if (mSettings->value(kOffline, false).toBool())
        return refuse(tr("Work offline is on, so nothing is downloaded."));
    const auto *component = mService->catalog().find(id);
    if (!component)
        return refuse(tr("The catalogue does not list it."));
    if (!ComponentStore::validNames(component->id, component->version))
        return refuse(tr("Its identifier or version cannot be used as a folder name."));
    if (mStore->isInstalled(component->id, component->version))
        return refuse(tr("This version is already installed."));
    if (const auto *revoked = mService->catalog().revocation(component->id, component->version))
        return refuse(tr("The registry revoked this version on %1: %2").arg(revoked->date, revoked->reason));
    const auto fit = RegistryFit::of(*component, mHost);
    if (!fit.offersAFile())
        return refuse(fit.text);

    Plan plan;
    plan.component = *component;
    plan.indexSequence = mService->catalog().sequence();
    for (const auto &receipt : mStore->versionsOf(component->id))
        plan.replaces << receipt.version;
    for (int i = 0; i < component->parts.size(); ++i) {
        const auto &part = component->parts.at(i);
        if (!part.installMethod.isEmpty()) {
            plan.leftOut.append(tr("Its Python part (%1) is not installed by SWMMVis.")
                                    .arg(part.installRequirement));
            continue;
        }
        if (part.artifacts.isEmpty())
            continue;
        const RegistryArtifact *chosen = nullptr;
        for (const auto &artifact : part.artifacts) {
            const bool anySystem = artifact.platform == QLatin1String("any");
            // A file built with another C++ toolchain is not for this copy.
            const auto &toolchain = mHost.toolchainFor(part.kind);
            if ((!anySystem && artifact.platform != mHost.platform) ||
                (!artifact.arch.isEmpty() && artifact.arch != mHost.arch) ||
                (!artifact.toolchain.isEmpty() && !toolchain.isEmpty() && artifact.toolchain != toolchain))
                continue;
            // A file made for this system is preferred to one made for any.
            if (!chosen || (chosen->platform == QLatin1String("any") && !anySystem))
                chosen = &artifact;
        }
        if (!chosen)
            return refuse(fit.text);
        const auto problem = sourceProblem(component->repository, QUrl(chosen->url, QUrl::StrictMode));
        if (!problem.isEmpty())
            return refuse(problem);
        if (chosen->size <= 0 || chosen->sha256.size() != 64)
            return refuse(tr("The catalogue gives no size or checksum for its file."));
        plan.downloads.append({i, *chosen});
        plan.bytes += chosen->size;
    }
    if (plan.downloads.isEmpty())
        return refuse(tr("It has nothing that SWMMVis installs."));
    return plan;
}

QString RegistryInstaller::stagingPath(const QString &name) const
{
    return QDir(mStaging).filePath(name);
}

void RegistryInstaller::enter(Step step)
{
    mStep = step;
    emit stepChanged(step);
}

void RegistryInstaller::cleanUp()
{
    if (mReply) {
        mReply->disconnect(this);
        mReply->abort();
        mReply->deleteLater();
        mReply.clear();
    }
    mFile.reset();
    mHash.reset();
    if (!mStaging.isEmpty())
        QDir(mStaging).removeRecursively();
    mStaging.clear();
    mCurrent = -1;
}

void RegistryInstaller::fail(const QString &reason)
{
    cleanUp();
    mState = State::Failed;
    mMessage = tr("Not installed. It was refused at the %1: %2").arg(stepName(mStep), reason);
    emit finished(false, mMessage);
}

bool RegistryInstaller::start(const QString &id)
{
    if (busy())
        return false;
    mStep = Step::Source;
    mContents = {};
    mMessage.clear();
    QString why;
    const auto planned = plan(id, &why);
    if (!planned) {
        mState = State::Failed;
        mMessage = why;
        return false;
    }
    mPlan = *planned;
    // Left over from an installation that was interrupted; nothing else writes here.
    mStore->sweepIncoming();
    mStaging = QDir(mStore->incoming())
                   .filePath(QUuid::createUuid().toString(QUuid::WithoutBraces));
    if (!QDir().mkpath(stagingPath(QStringLiteral("downloads")))) {
        mState = State::Failed;
        mMessage = tr("The folder for installed plugins cannot be written: %1")
                       .arg(QDir::toNativeSeparators(mStore->home()));
        mStaging.clear();
        return false;
    }
    mState = State::Working;
    mReceivedBefore = 0;
    mCurrent = -1;
    enter(Step::Source);
    nextDownload();
    return true;
}

void RegistryInstaller::nextDownload()
{
    ++mCurrent;
    if (mCurrent >= mPlan.downloads.size()) {
        checkPackage();
        return;
    }
    mRedirects = 0;
    enter(Step::Download);
    request(QUrl(mPlan.downloads.at(mCurrent).artifact.url, QUrl::StrictMode));
}

void RegistryInstaller::request(const QUrl &address)
{
    mReceived = 0;
    mHash = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
    mFile = std::make_unique<QFile>(stagingPath(QStringLiteral("downloads/%1.zip").arg(mCurrent)));
    if (!mFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail(tr("The download could not be written to disk."));
        return;
    }
    // The same bare request the catalogue check makes: no cookies, no credentials, and
    // redirects handled here so that each one is checked before it is followed.
    QNetworkRequest request{address};
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("SWMMVis/%1").arg(QCoreApplication::applicationVersion()));
    request.setRawHeader("Accept-Language", "en");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setTransferTimeout(60'000);
    mReply = mNetwork->get(request);
    connect(mReply, &QNetworkReply::readyRead, this, &RegistryInstaller::onReadyRead);
    connect(mReply, &QNetworkReply::finished, this, &RegistryInstaller::onFinished);
}

void RegistryInstaller::onReadyRead()
{
    if (!mReply)
        return;
    const auto data = mReply->readAll();
    // Only the file itself is kept; the body of a redirect or an error page is not.
    if (mReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
        return;
    const auto expected = mPlan.downloads.at(mCurrent).artifact.size;
    mReceived += data.size();
    if (mReceived > expected) {
        fail(tr("The file is larger than the %1 the catalogue says.")
                 .arg(QLocale().formattedDataSize(expected)));
        return;
    }
    if (mFile->write(data) != data.size()) {
        fail(tr("The download could not be written to disk."));
        return;
    }
    mHash->addData(data);
    emit downloadProgress(mReceivedBefore + mReceived, mPlan.bytes);
}

void RegistryInstaller::onFinished()
{
    if (!mReply)
        return;
    onReadyRead();
    if (!mReply) // Refused while reading the last bytes.
        return;
    const auto reply = mReply.data();
    mReply.clear();
    reply->deleteLater();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto &artifact = mPlan.downloads.at(mCurrent).artifact;

    if (status >= 300 && status < 400) {
        const auto target =
            reply->url().resolved(QUrl::fromEncoded(reply->rawHeader("Location"), QUrl::StrictMode));
        // Where a download is sent on to is part of where it comes from: the source check.
        const auto problem = redirectProblem(mPlan.component.repository, target);
        if (!problem.isEmpty()) {
            mStep = Step::Source;
            fail(problem);
            return;
        }
        if (++mRedirects > kMaxRedirects) {
            fail(tr("The download was sent on too many times."));
            return;
        }
        request(target);
        return;
    }
    if (reply->error() != QNetworkReply::NoError || status != 200) {
        fail(status > 0 ? tr("The download failed (status %1).").arg(status)
                        : tr("The download failed: %1").arg(reply->errorString()));
        return;
    }
    mFile->close();
    if (mReceived != artifact.size) {
        fail(tr("The file is %1, not the %2 the catalogue says.")
                 .arg(QLocale().formattedDataSize(mReceived), QLocale().formattedDataSize(artifact.size)));
        return;
    }
    enter(Step::Integrity);
    const auto actual = QString::fromLatin1(mHash->result().toHex());
    if (actual != artifact.sha256) {
        fail(tr("The file is not the one the catalogue names. Expected SHA-256 %1, received %2. "
                "It was deleted and is not fetched from anywhere else.")
                 .arg(artifact.sha256, actual));
        return;
    }
    mReceivedBefore += mReceived;
    nextDownload();
}

void RegistryInstaller::checkPackage()
{
    const auto &component = mPlan.component;
    const auto payload = stagingPath(QStringLiteral("payload"));
    QDir().mkpath(payload);
    auto wantedKinds = component.kinds();
    wantedKinds.sort();
    wantedKinds.removeDuplicates();

    for (int i = 0; i < mPlan.downloads.size(); ++i) {
        const auto &part = component.parts.at(mPlan.downloads.at(i).part);
        const auto archive = stagingPath(QStringLiteral("downloads/%1.zip").arg(i));
        const auto folder = stagingPath(QStringLiteral("parts/%1").arg(i));
        QDir().mkpath(folder);

        enter(Step::Unpack);
        QString why;
        QList<StrictZipEntry> entries;
        if (!StrictZip::extract(archive, folder, mLimits, &entries, &why)) {
            fail(why);
            return;
        }
        QFile::remove(archive);
        const QDir unpacked(folder);
        const auto top = unpacked.entryList(QDir::AllEntries | QDir::Hidden | QDir::System |
                                            QDir::NoDotAndDotDot);

        enter(Step::Identity);
        if (top.contains(ComponentReceipt::fileName())) {
            fail(tr("The package brings a receipt of its own."));
            return;
        }
        if (part.kind == QLatin1String("agent-skill")) {
            // A skill's archive is the skill's folder and nothing else.
            if (part.skill.isEmpty() || top != QStringList{part.skill} ||
                !QFileInfo(unpacked.filePath(part.skill)).isDir()) {
                fail(tr("The archive must hold the folder of the skill \"%1\" and nothing else.")
                         .arg(part.skill));
                return;
            }
            const auto named = skillNameIn(unpacked.filePath(part.skill + QStringLiteral("/SKILL.md")));
            if (named != part.skill) {
                fail(named.isEmpty()
                         ? tr("The skill \"%1\" has no SKILL.md that names it.").arg(part.skill)
                         : tr("The skill calls itself \"%1\", not \"%2\" as the catalogue does.")
                               .arg(named, part.skill));
                return;
            }
        } else {
            QFile inside(unpacked.filePath(kManifestName));
            if (!inside.open(QIODevice::ReadOnly) || inside.size() > (qint64(1) << 20)) {
                fail(tr("The package has no %1 to say what it is.").arg(kManifestName));
                return;
            }
            const auto manifest = QJsonDocument::fromJson(inside.readAll()).object();
            inside.close();
            QStringList kinds;
            for (const auto &value : manifest.value(QStringLiteral("parts")).toArray())
                kinds.append(value.toObject().value(QStringLiteral("kind")).toString());
            kinds.sort();
            kinds.removeDuplicates();
            const auto id = manifest.value(QStringLiteral("id")).toString();
            const auto version = manifest.value(QStringLiteral("version")).toString();
            if (id != component.id || version != component.version || kinds != wantedKinds) {
                fail(tr("The package says it is %1 %2 (%3). The catalogue lists %4 %5 (%6).")
                         .arg(id.isEmpty() ? tr("unnamed") : id, version, kinds.join(QStringLiteral(", ")),
                              component.id, component.version, wantedKinds.join(QStringLiteral(", "))));
                return;
            }
            // The copy kept in the store is the signed catalogue's, written at activation.
            QFile::remove(unpacked.filePath(kManifestName));
        }

        enter(Step::Compatibility);
        if (part.kind == QLatin1String("gui-extension")) {
            QStringList libraries;
            for (const auto &file : filesUnder(folder))
                if (QLibrary::isLibrary(file))
                    libraries.append(file);
            if (libraries.isEmpty()) {
                fail(tr("The package holds no extension library for this computer."));
                return;
            }
            for (const auto &library : libraries) {
                const auto problem = mLibraryCheck ? mLibraryCheck(unpacked.filePath(library)) : QString();
                if (!problem.isEmpty()) {
                    fail(tr("%1 does not fit this copy of SWMMVis: %2").arg(library, problem));
                    return;
                }
            }
        }

        // Join the parts in one folder. Two archives must not bring the same name.
        mStep = Step::Unpack;
        for (const auto &name : unpacked.entryList(QDir::AllEntries | QDir::Hidden | QDir::System |
                                                   QDir::NoDotAndDotDot)) {
            const auto target = QDir(payload).filePath(name);
            if (QFileInfo::exists(target) || !QDir().rename(unpacked.filePath(name), target)) {
                fail(tr("Two of its archives hold \"%1\".").arg(name));
                return;
            }
        }
    }

    mContents = {};
    for (const auto &path : filesUnder(payload)) {
        const QFileInfo file(QDir(payload).filePath(path));
        ++mContents.files;
        mContents.bytes += file.size();
        if (isScript(path))
            mContents.scripts.append(path);
        else if (isNative(file))
            mContents.nativeFiles.append(path);
        else if (QStringList{QStringLiteral("py"), QStringLiteral("pyc"), QStringLiteral("whl")}
                     .contains(file.suffix().toLower()))
            mContents.pythonFiles.append(path);
        if (file.fileName() == QLatin1String("SKILL.md"))
            mContents.skills.append(QFileInfo(path).path());
    }
    enter(Step::Consent);
    mState = State::AwaitingConsent;
    emit awaitingConsent();
}

void RegistryInstaller::confirm()
{
    if (mState != State::AwaitingConsent)
        return;
    mState = State::Working;
    enter(Step::Activate);
    const auto &component = mPlan.component;
    const auto payload = stagingPath(QStringLiteral("payload"));
    const auto target = mStore->folderFor(component.id, component.version);
    if (target.isEmpty() || QFileInfo::exists(target)) {
        fail(tr("This version is already installed."));
        return;
    }
    QFile manifest(QDir(payload).filePath(kManifestName));
    if (!manifest.open(QIODevice::WriteOnly) ||
        manifest.write(component.manifestJson) != component.manifestJson.size()) {
        fail(tr("The installation could not be written to disk."));
        return;
    }
    manifest.close();

    ComponentReceipt receipt;
    receipt.id = component.id;
    receipt.version = component.version;
    receipt.tier = component.tier;
    receipt.repository = component.repository;
    receipt.kinds = component.kinds();
    receipt.indexSequence = mPlan.indexSequence;
    receipt.installedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    receipt.installedBy = QStringLiteral("SWMMVis %1").arg(QCoreApplication::applicationVersion()).trimmed();
    for (const auto &download : mPlan.downloads)
        receipt.artifacts.append({download.artifact.url, download.artifact.sha256, download.artifact.size});
    for (const auto &path : filesUnder(payload)) {
        const auto file = QDir(payload).filePath(path);
        const auto digest = ComponentStore::sha256Of(file);
        if (digest.isEmpty()) {
            fail(tr("The installation could not be read back from disk."));
            return;
        }
        receipt.files.append({path, digest, QFileInfo(file).size()});
    }
    QFile written(QDir(payload).filePath(ComponentReceipt::fileName()));
    const auto json = receipt.toJson();
    if (!written.open(QIODevice::WriteOnly) || written.write(json) != json.size()) {
        fail(tr("The installation could not be written to disk."));
        return;
    }
    written.close();

    // One rename on one file system: the version folder is either all there or not there.
    const QDir home(mStore->home());
    if (!home.mkpath(component.id) || !QDir().rename(payload, target)) {
        home.rmdir(component.id);
        fail(tr("The installation could not be moved into place."));
        return;
    }
    // An update takes the place of what was there. A version that cannot be deleted now,
    // because a program is using it, is deleted at the next start.
    for (const auto &older : mStore->versionsOf(component.id))
        if (older.version != component.version)
            mStore->remove(older.id, older.version);
    cleanUp();
    mState = State::Installed;
    mMessage = tr("%1 %2 is installed. The program it attaches to uses it from that program's "
                  "next start.")
                   .arg(component.caption, component.version);
    emit finished(true, mMessage);
}

QStringList RegistryInstaller::applyRevocations(const RegistryService *service, ComponentStore *store)
{
    QStringList told;
    if (!service->hasCatalog() || !service->verified())
        return told;
    for (const auto &receipt : store->installed()) {
        const auto *revoked = service->catalog().revocation(receipt.id, receipt.version);
        if (!revoked)
            continue;
        QString why;
        if (store->revoke(receipt.id, receipt.version, revoked->date, revoked->reason, &why))
            told << tr("%1 %2 was switched off. The registry revoked it on %3: %4")
                        .arg(receipt.id, receipt.version, revoked->date, revoked->reason);
        else
            told << tr("%1 %2 was revoked by the registry on %3 (%4), but it could not be switched off: "
                       "%5 Delete the folder %6.")
                        .arg(receipt.id, receipt.version, revoked->date, revoked->reason, why,
                             QDir::toNativeSeparators(receipt.folder));
    }
    return told;
}

void RegistryInstaller::cancel()
{
    if (!busy())
        return;
    cleanUp();
    mState = State::Cancelled;
    mMessage = tr("Not installed. What was downloaded has been deleted.");
    emit finished(false, mMessage);
}

} // namespace openswmmvis
