/**
 * @file test_registryinstaller.cpp
 * @brief An installation from the plugin catalogue: each check with a package it must refuse.
 *
 * No network: every request goes to the stand-in, which answers from archives these tests
 * build in memory. Every file written (settings, the kept catalogue, the component store and
 * what was refused) is under tests/output/registry/installer/<case>, where it can be read.
 */
#include "plugins/componentstore.h"
#include "plugins/installedcomponents.h"
#include "plugins/extensionmanager.h"
#include "plugins/registryinstaller.h"
#include "plugins/registryservice.h"
#include "registrytestsupport.h"
#include "ziptestsupport.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <QRegularExpression>
#include <QProcess>
#include <QSignalSpy>
#include <QTest>

#include <functional>

using openswmmvis::ComponentReceipt;
using openswmmvis::ComponentStore;
using openswmmvis::RegistryInstaller;
using openswmmvis::RegistryService;

namespace
{
const QString kExtension = QStringLiteral("org.example.swmmvis.contours");   // Verified, one gui-extension part.
const QString kSkill = QStringLiteral("org.example.skills.calibration");     // Community, one agent-skill part.
const QString kRiver = QStringLiteral("org.example.coupling.river");         // A model component and a pip part.
const QString kSkillName = QStringLiteral("calibrate-model");

#if defined(Q_OS_WIN)
const QByteArray kLibrary = "contours.dll";
const QByteArray kLibrarySuffix = ".dll";
#elif defined(Q_OS_MACOS)
const QByteArray kLibrary = "libcontours.dylib";
const QByteArray kLibrarySuffix = ".dylib";
#else
const QByteArray kLibrary = "libcontours.so";
const QByteArray kLibrarySuffix = ".so";
#endif

/// A file name that QLibrary::isLibrary() takes for a library on this system: only a folder
/// that holds one is handed to a loader, and the suffix it knows differs by system.
QByteArray libraryName(const char *stem)
{
    return QByteArray(stem) + kLibrarySuffix;
}

QString sha256(const QByteArray &bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QByteArray manifestBytes(const QString &id, const QString &version, const QStringList &kinds)
{
    QJsonArray parts;
    for (const auto &kind : kinds)
        parts.append(QJsonObject{{QStringLiteral("kind"), kind}});
    return QJsonDocument(QJsonObject{{QStringLiteral("schema"), QStringLiteral("hydrocouple.component/1")},
                                     {QStringLiteral("id"), id},
                                     {QStringLiteral("version"), version},
                                     {QStringLiteral("parts"), parts}})
        .toJson();
}

/// A well-formed extension package: its manifest, a library and a note.
QByteArray extensionZip(const QString &id = kExtension, const QString &version = QStringLiteral("2.1.0"),
                        const QStringList &kinds = {QStringLiteral("gui-extension")})
{
    return ziptest::makeZip({{"hydrocouple-component.json", manifestBytes(id, version, kinds)},
                             {kLibrary, QByteArray(4096, 'L'), true, 0100755},
                             {"docs/", {}, false, 0040755},
                             {"docs/README.txt", "Draws depth contours.\n"}});
}

QByteArray skillText(const QString &name)
{
    return QStringLiteral("---\nname: %1\ndescription: Calibrate a model against observations.\n---\n"
                          "# Calibrate a model\n\nAsk for the observations first.\n")
        .arg(name)
        .toUtf8();
}

/// A well-formed skill package: the skill's folder and nothing else.
QByteArray skillZip(const QString &folder = kSkillName, const QString &named = kSkillName)
{
    return ziptest::makeZip({{folder.toUtf8() + "/", {}, false, 0040755},
                             {folder.toUtf8() + "/SKILL.md", skillText(named)}});
}

/// A package holding a real extension library, built with this tree: the SDK's conformance plugin.
QByteArray realExtensionZip(QString *libraryName)
{
    QFile built(QStringLiteral(SDK_CONFORMANCE_LIBRARY));
    if (!built.open(QIODevice::ReadOnly))
        return {};
    *libraryName = QFileInfo(built).fileName();
    return ziptest::makeZip({{"hydrocouple-component.json",
                              manifestBytes(kExtension, QStringLiteral("2.1.0"), {QStringLiteral("gui-extension")})},
                             {libraryName->toUtf8(), built.readAll(), true, 0100755},
                             {"notes.txt", "A text file is no library.\n"}});
}

struct Bench : registrytest::Case {
    explicit Bench(const QString &name)
        : Case(name), store(QDir(folder).filePath(QStringLiteral("components"))),
          service(settings.data(), &network, cache), installer(&service, &store, &network, settings.data())
    {
        index = QJsonDocument::fromJson(registrytest::fixture()).object();
        // The fixture leaves the skill unnamed; a skill that can be installed has a name.
        edit(kSkill, [](QJsonObject &manifest) {
            auto parts = manifest.value(QStringLiteral("parts")).toArray();
            auto part = parts.at(0).toObject();
            part.insert(QStringLiteral("skill"), kSkillName);
            parts[0] = part;
            manifest.insert(QStringLiteral("parts"), parts);
        });
        service.setTrustedKeys({registrytest::testKey().trusted()});
        installer.setHost({QStringLiteral("macos"), QStringLiteral("arm64"), {}});
        installer.setLibraryCheck([this](const QString &path) {
            librariesChecked << QFileInfo(path).fileName();
            return libraryProblem;
        });
    }

    void edit(const QString &id, const std::function<void(QJsonObject &manifest)> &change)
    {
        auto components = index.value(QStringLiteral("components")).toArray();
        for (int i = 0; i < components.size(); ++i) {
            auto component = components.at(i).toObject();
            if (component.value(QStringLiteral("id")).toString() != id)
                continue;
            auto manifest = component.value(QStringLiteral("manifest")).toObject();
            change(manifest);
            component.insert(QStringLiteral("manifest"), manifest);
            components[i] = component;
        }
        index.insert(QStringLiteral("components"), components);
    }

    QString repositoryOf(const QString &id) const
    {
        for (const auto &value : index.value(QStringLiteral("components")).toArray())
            if (value.toObject().value(QStringLiteral("id")).toString() == id)
                return value.toObject().value(QStringLiteral("repository")).toString();
        return {};
    }

    QString urlFor(const QString &id, int part = 0) const
    {
        return QStringLiteral("%1/releases/download/v1/package-%2.zip").arg(repositoryOf(id)).arg(part);
    }

    /// List `archive` as the one file of a part, at `address`, and answer requests for it.
    void publish(const QString &id, const QByteArray &archive, int part = 0, QString address = {})
    {
        if (address.isEmpty())
            address = urlFor(id, part);
        edit(id, [&](QJsonObject &manifest) {
            auto parts = manifest.value(QStringLiteral("parts")).toArray();
            auto entry = parts.at(part).toObject();
            entry.insert(QStringLiteral("artifacts"),
                         QJsonArray{QJsonObject{{QStringLiteral("platform"), QStringLiteral("any")},
                                                {QStringLiteral("url"), address},
                                                {QStringLiteral("sha256"), sha256(archive)},
                                                {QStringLiteral("size"), archive.size()}}});
            parts[part] = entry;
            manifest.insert(QStringLiteral("parts"), parts);
        });
        network.answers[address] = {200, archive, {}};
        ziptest::writeFile(QDir(folder).filePath(QStringLiteral("served")),
                           QStringLiteral("%1-%2.zip").arg(id).arg(part), archive);
    }

    /// Sign the index, serve it, and let the service check it. True when it was kept and verified.
    bool check()
    {
        const auto bytes = QJsonDocument(index).toJson();
        serveSigned(bytes);
        QSignalSpy done(&service, &RegistryService::checkFinished);
        if (!service.checkNow())
            return false;
        if (done.isEmpty() && !done.wait(5000))
            return false;
        return service.verified();
    }

    /// Start, and wait for the question or the end. True when the installer waits for agreement.
    bool run(const QString &id)
    {
        QSignalSpy asked(&installer, &RegistryInstaller::awaitingConsent);
        QSignalSpy ended(&installer, &RegistryInstaller::finished);
        if (!installer.start(id))
            return false;
        for (int i = 0; i < 200 && asked.isEmpty() && ended.isEmpty(); ++i)
            QTest::qWait(10);
        return !asked.isEmpty();
    }

    /// Check the catalogue and install a listing as it stands; true when it is in the store.
    bool install(const QString &id)
    {
        if (!check() || !run(id))
            return false;
        installer.confirm();
        return installer.state() == RegistryInstaller::State::Installed;
    }

    /// The next catalogue: a higher sequence number, as a later harvest gives it.
    void next()
    {
        index.insert(QStringLiteral("sequence"), index.value(QStringLiteral("sequence")).toInteger() + 1);
    }

    /// List a version as revoked, as the registry does.
    void revoke(const QString &id, const QString &version, const QString &date, const QString &reason)
    {
        auto list = index.value(QStringLiteral("revoked")).toArray();
        list.append(QJsonObject{{QStringLiteral("id"), id},
                                {QStringLiteral("version"), version},
                                {QStringLiteral("date"), date},
                                {QStringLiteral("reason"), reason}});
        index.insert(QStringLiteral("revoked"), list);
    }

    int requestsFor(const QString &address) const
    {
        int count = 0;
        for (const auto &request : network.requests)
            count += request.url().toString() == address;
        return count;
    }

    /// Nothing was installed and nothing was left behind.
    bool nothingKept() const
    {
        return store.installed().isEmpty() && QDir(store.incoming()).isEmpty() &&
               QDir(store.home()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden)
                   .filter(QRegularExpression(QStringLiteral("^[^.]")))
                   .isEmpty();
    }

    QJsonObject index;
    ComponentStore store;
    registrytest::KeylessService service;
    RegistryInstaller installer;
    QString libraryProblem;
    QStringList librariesChecked;
};
} // namespace

class TestRegistryInstaller : public QObject
{
    Q_OBJECT
private slots:
    void nothingIsInstalledFromACatalogueThatWasNotChecked();
    void workOfflineStopsItBeforeAnyRequest();
    void anAddressOffTheRepositorysReleasePagesIsRefused_data();
    void anAddressOffTheRepositorysReleasePagesIsRefused();
    void anAddressWithANameAndPasswordIsRefusedTwice();
    void aSkillInstallsThroughARedirectToTheReleaseHost();
    void anExtensionInstallsWithItsReceipt();
    void aPartInstalledWithPipIsLeftOutAndSaidSo();
    void theFileBuiltWithTheEnginesToolchainIsTheOneInstalled();
    void aRedirectElsewhereIsRefused_data();
    void aRedirectElsewhereIsRefused();
    void aFileOfAnotherSizeIsRefused_data();
    void aFileOfAnotherSizeIsRefused();
    void aFailedDownloadIsRefused();
    void aFileWithAnotherChecksumIsRefusedAndNotFetchedAgain();
    void anArchiveThatBreaksTheRulesIsRefused_data();
    void anArchiveThatBreaksTheRulesIsRefused();
    void aPackageThatIsNotTheListedOneIsRefused_data();
    void aPackageThatIsNotTheListedOneIsRefused();
    void aLibraryThatDoesNotFitIsRefused();
    void anExtensionWithoutALibraryIsRefused();
    void decliningInstallsNothing();
    void anInstallationThatCannotBeMovedInIsRolledBack();
    void theSameVersionIsNotInstalledTwice();
    void aFileChangedAfterInstallationIsNotVouchedFor();
    void aFolderWithoutAGoodReceiptIsNotListed();
    void removingDeletesTheVersion();
    void anInstalledExtensionIsOfferedOnlyWhileItMatchesItsReceipt();
    void aNewerInstalledExtensionIsUsedInPlaceOfTheBundledOne();
    void aPackageMadeByTheSdksToolFitsAndInstalls();
    void aRevokedVersionIsSwitchedOffAndNamed();
    void aRevokedExtensionIsNotLoadedAtTheNextStart();
    void anUncheckedCatalogueSwitchesNothingOff();
    void aVersionThatCannotBeMovedAsideLosesItsReceipt();
    void theFilesOfARevokedVersionCanBeDeleted();
    void anUpdateTakesThePlaceOfTheInstalledVersion();
    void theVersionInstalledLastIsTheOneInUse();
    void onlyTheVersionInUseIsOfferedForLoading();
    void componentsAreHandedToTheirLoadersOnlyWhileTheyMatchTheirReceipts();
    void aBackendFolderJoinsTheEnginesSearchPathOnce();
    void anIoPluginFolderJoinsTheEnginesPluginSearchPathOnce();
};

void TestRegistryInstaller::nothingIsInstalledFromACatalogueThatWasNotChecked()
{
    Bench b(QStringLiteral("unchecked_catalogue"));
    b.publish(kSkill, skillZip());
    // No key: the catalogue is kept, but nothing vouches for it.
    b.service.setTrustedKeys({});
    b.network.body = QJsonDocument(b.index).toJson();
    QSignalSpy done(&b.service, &RegistryService::checkFinished);
    QVERIFY(b.service.checkNow());
    QVERIFY(done.wait(5000));
    QVERIFY(b.service.hasCatalog());
    QVERIFY(!b.service.verified());

    QString why;
    QVERIFY(!b.installer.plan(kSkill, &why));
    QVERIFY2(why.contains(QLatin1String("no key")), qPrintable(why));
    QVERIFY(!b.installer.start(kSkill));
    QCOMPARE(b.installer.state(), RegistryInstaller::State::Failed);
    QCOMPARE(b.requestsFor(b.urlFor(kSkill)), 0);
    QVERIFY(b.nothingKept());
}

void TestRegistryInstaller::workOfflineStopsItBeforeAnyRequest()
{
    Bench b(QStringLiteral("work_offline"));
    b.publish(kSkill, skillZip());
    QVERIFY(b.check());
    b.settings->setValue(QStringLiteral("extensions/network/offline"), true);
    const auto before = b.network.requests.size();
    QString why;
    QVERIFY(!b.installer.plan(kSkill, &why));
    QVERIFY2(why.contains(QLatin1String("offline")), qPrintable(why));
    QVERIFY(!b.installer.start(kSkill));
    QCOMPARE(b.network.requests.size(), before);
    QVERIFY(b.nothingKept());
}

void TestRegistryInstaller::anAddressOffTheRepositorysReleasePagesIsRefused_data()
{
    QTest::addColumn<QString>("address");
    const auto base = QStringLiteral("https://github.com/example/calibration-skill/releases/download/v1/");
    QTest::newRow("another host") << QStringLiteral("https://downloads.example.org/skill.zip");
    QTest::newRow("another repository")
        << QStringLiteral("https://github.com/someone-else/calibration-skill/releases/download/v1/skill.zip");
    QTest::newRow("not a release file")
        << QStringLiteral("https://github.com/example/calibration-skill/raw/main/skill.zip");
    QTest::newRow("a look-alike host") << QStringLiteral("https://github.com.example.org/example/"
                                                         "calibration-skill/releases/download/v1/skill.zip");
    QTest::newRow("with a query") << base + QStringLiteral("skill.zip?token=1");
    QTest::newRow("on another port")
        << QStringLiteral("https://github.com:8443/example/calibration-skill/releases/download/v1/skill.zip");
    QTest::newRow("climbing out")
        << QStringLiteral("https://github.com/example/calibration-skill/releases/download/../../../x/skill.zip");
    QTest::newRow("not a zip archive") << base + QStringLiteral("skill.tar.gz");
}

void TestRegistryInstaller::anAddressOffTheRepositorysReleasePagesIsRefused()
{
    QFETCH(QString, address);
    Bench b(QStringLiteral("source_") + QString::fromLatin1(QTest::currentDataTag()).replace(QLatin1Char(' '), QLatin1Char('_')));
    b.publish(kSkill, skillZip(), 0, address);
    QVERIFY(b.check());
    QString why;
    QVERIFY(!b.installer.plan(kSkill, &why));
    QVERIFY(!why.isEmpty());
    QVERIFY(!b.installer.start(kSkill));
    QCOMPARE(b.requestsFor(address), 0);
    QVERIFY(b.nothingKept());
}

void TestRegistryInstaller::anAddressWithANameAndPasswordIsRefusedTwice()
{
    const auto address =
        QStringLiteral("https://user:secret@github.com/example/calibration-skill/releases/download/v1/skill.zip");
    // A catalogue that lists such an address is not kept at all,
    Bench b(QStringLiteral("source_name_and_password"));
    b.publish(kSkill, skillZip(), 0, address);
    QVERIFY(!b.check());
    QVERIFY(!b.service.hasCatalog());
    QVERIFY(!b.installer.start(kSkill));
    QCOMPARE(b.requestsFor(address), 0);
    // and the source check refuses the address on its own account.
    QVERIFY(!RegistryInstaller::sourceProblem(b.repositoryOf(kSkill), address).isEmpty());
    QVERIFY(RegistryInstaller::sourceProblem(b.repositoryOf(kSkill), b.urlFor(kSkill)).isEmpty());
    QVERIFY(b.nothingKept());
}

void TestRegistryInstaller::aSkillInstallsThroughARedirectToTheReleaseHost()
{
    Bench b(QStringLiteral("skill_installs"));
    const auto archive = skillZip();
    b.publish(kSkill, archive);
    // As github.com does: the release address answers with a redirect to the release host.
    const auto stored = QStringLiteral("https://release-assets.githubusercontent.com/github-production-release-asset/"
                                       "1/abc?sp=r&sig=xyz");
    b.network.answers[b.urlFor(kSkill)] = {302, {}, stored.toUtf8()};
    b.network.answers[stored] = {200, archive, {}};
    QVERIFY(b.check());

    const auto planned = b.installer.plan(kSkill);
    QVERIFY(planned);
    QCOMPARE(planned->downloads.size(), 1);
    QCOMPARE(planned->bytes, qint64(archive.size()));

    QVERIFY(b.run(kSkill));
    QCOMPARE(b.installer.state(), RegistryInstaller::State::AwaitingConsent);
    QCOMPARE(b.installer.contents().skills, QStringList{kSkillName});
    QVERIFY(b.installer.contents().nativeFiles.isEmpty());
    // Checked and unpacked, but not yet in the store.
    QVERIFY(b.store.installed().isEmpty());

    QSignalSpy ended(&b.installer, &RegistryInstaller::finished);
    b.installer.confirm();
    QCOMPARE(ended.size(), 1);
    QVERIFY2(ended.first().at(0).toBool(), qPrintable(ended.first().at(1).toString()));
    QCOMPARE(b.installer.state(), RegistryInstaller::State::Installed);

    const auto installed = b.store.installed();
    QCOMPARE(installed.size(), 1);
    const auto &receipt = installed.first();
    QCOMPARE(receipt.id, kSkill);
    QCOMPARE(receipt.version, QStringLiteral("0.3.0"));
    QCOMPARE(receipt.tier, QStringLiteral("community"));
    QCOMPARE(receipt.repository, b.repositoryOf(kSkill));
    QCOMPARE(receipt.kinds, QStringList{QStringLiteral("agent-skill")});
    QCOMPARE(receipt.indexSequence, b.service.catalog().sequence());
    QCOMPARE(receipt.artifacts.size(), 1);
    QCOMPARE(receipt.artifacts.first().sha256, sha256(archive));
    QCOMPARE(receipt.folder, b.store.folderFor(kSkill, QStringLiteral("0.3.0")));
    // The skill, as the archive gave it; and the manifest, as the signed catalogue gave it.
    QFile skill(QDir(receipt.folder).filePath(kSkillName + QStringLiteral("/SKILL.md")));
    QVERIFY(skill.open(QIODevice::ReadOnly));
    QCOMPARE(skill.readAll(), skillText(kSkillName));
    QFile manifest(QDir(receipt.folder).filePath(QStringLiteral("hydrocouple-component.json")));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    const auto kept = QJsonDocument::fromJson(manifest.readAll()).object();
    QCOMPARE(kept.value(QStringLiteral("id")).toString(), kSkill);
    QCOMPARE(kept.value(QStringLiteral("parts")).toArray().at(0).toObject().value(QStringLiteral("skill")).toString(),
             kSkillName);
    // Every file but the receipt is in the receipt, with the digest it has.
    QStringList listed;
    for (const auto &file : receipt.files) {
        listed << file.path;
        QCOMPARE(ComponentStore::changedSinceInstall(receipt, file.path), QString());
    }
    QCOMPARE(listed, (QStringList{kSkillName + QStringLiteral("/SKILL.md"),
                                  QStringLiteral("hydrocouple-component.json")}));
    QVERIFY(QDir(b.store.incoming()).isEmpty());
    // One request to the release address, one to where it was sent on; nothing else.
    QCOMPARE(b.requestsFor(b.urlFor(kSkill)), 1);
    QCOMPARE(b.requestsFor(stored), 1);
}

void TestRegistryInstaller::anExtensionInstallsWithItsReceipt()
{
    Bench b(QStringLiteral("extension_installs"));
    b.publish(kExtension, extensionZip());
    QVERIFY(b.check());
    QVERIFY(b.run(kExtension));
    QCOMPARE(b.librariesChecked, QStringList{QString::fromLatin1(kLibrary)});
    QCOMPARE(b.installer.contents().nativeFiles, QStringList{QString::fromLatin1(kLibrary)});
    QCOMPARE(b.installer.contents().files, 2);
    b.installer.confirm();
    QCOMPARE(b.installer.state(), RegistryInstaller::State::Installed);
    const auto installed = b.store.installed();
    QCOMPARE(installed.size(), 1);
    const QDir folder(installed.first().folder);
    QVERIFY(folder.exists(QString::fromLatin1(kLibrary)));
    QVERIFY(folder.exists(QStringLiteral("docs/README.txt")));
    QVERIFY(folder.exists(QStringLiteral("receipt.json")));
    QCOMPARE(installed.first().tier, QStringLiteral("verified"));
    QCOMPARE(installed.first().files.size(), 3);
    QVERIFY(b.store.isInstalled(kExtension, QStringLiteral("2.1.0")));
}

void TestRegistryInstaller::theFileBuiltWithTheEnginesToolchainIsTheOneInstalled()
{
    const auto libcxx = QStringLiteral("macos-arm64-64-itanium-libc++1");
    // An engine plugin offers two files for this system. The first was built with another
    // toolchain, and its address answers nothing here.
    const auto offer = [&](Bench &b) {
        const auto kind = QStringLiteral("engine-io");
        b.publish(kExtension, extensionZip(kExtension, QStringLiteral("2.1.0"), {kind}));
        const auto other = b.urlFor(kExtension, 7);
        b.edit(kExtension, [&](QJsonObject &manifest) {
            auto parts = manifest.value(QStringLiteral("parts")).toArray();
            auto part = parts.at(0).toObject();
            auto mine = part.value(QStringLiteral("artifacts")).toArray().at(0).toObject();
            mine.insert(QStringLiteral("platform"), QStringLiteral("macos"));
            mine.insert(QStringLiteral("arch"), QStringLiteral("arm64"));
            auto theirs = mine;
            mine.insert(QStringLiteral("toolchain"), libcxx);
            theirs.insert(QStringLiteral("toolchain"), QStringLiteral("macos-arm64-64-itanium-libstdc++6"));
            theirs.insert(QStringLiteral("url"), other);
            part.insert(QStringLiteral("artifacts"), QJsonArray{theirs, mine});
            part.insert(QStringLiteral("kind"), kind);
            parts[0] = part;
            manifest.insert(QStringLiteral("parts"), parts);
        });
        return other;
    };
    openswmmvis::RegistryHost host{QStringLiteral("macos"), QStringLiteral("arm64"), {}};

    Bench b(QStringLiteral("toolchain_choice"));
    const auto other = offer(b);
    host.toolchain = libcxx;
    b.installer.setHost(host);
    QVERIFY2(b.install(kExtension), qPrintable(b.installer.message()));
    QCOMPARE(b.requestsFor(other), 0);
    QCOMPARE(b.requestsFor(b.urlFor(kExtension)), 1);

    // An engine built with a third toolchain: no file is for it, and none is asked for.
    Bench c(QStringLiteral("toolchain_none"));
    const auto unasked = offer(c);
    host.toolchain = QStringLiteral("macos-arm64-64-itanium-other");
    c.installer.setHost(host);
    QVERIFY(c.check());
    QVERIFY(!c.run(kExtension));
    QVERIFY2(c.installer.message().contains(QStringLiteral("another version of the engine")),
             qPrintable(c.installer.message()));
    QCOMPARE(c.requestsFor(unasked) + c.requestsFor(c.urlFor(kExtension)), 0);
    QVERIFY(c.store.installed().isEmpty());
}

void TestRegistryInstaller::aPartInstalledWithPipIsLeftOutAndSaidSo()
{
    Bench b(QStringLiteral("pip_part_left_out"));
    b.publish(kRiver, ziptest::makeZip({{"hydrocouple-component.json",
                                         manifestBytes(kRiver, QStringLiteral("1.4.2"),
                                                       {QStringLiteral("model-component"),
                                                        QStringLiteral("python-extension")})},
                                        {"data/reaches.csv", "id,length\n1,120\n"}}));
    QVERIFY(b.check());
    const auto planned = b.installer.plan(kRiver);
    QVERIFY(planned);
    QCOMPARE(planned->downloads.size(), 1);
    QCOMPARE(planned->leftOut.size(), 1);
    QVERIFY(planned->leftOut.first().contains(QLatin1String("river-coupling==1.4.2")));
    QVERIFY(b.run(kRiver));
    QVERIFY(b.installer.contents().nativeFiles.isEmpty());
    b.installer.confirm();
    QCOMPARE(b.store.installed().size(), 1);
}

void TestRegistryInstaller::aRedirectElsewhereIsRefused_data()
{
    QTest::addColumn<QByteArray>("location");
    QTest::newRow("another host") << QByteArray("https://downloads.example.org/skill.zip");
    QTest::newRow("not secure") << QByteArray("http://release-assets.githubusercontent.com/a/b");
    QTest::newRow("a look-alike host") << QByteArray("https://release-assets.githubusercontent.com.example.org/a");
    QTest::newRow("another repository")
        << QByteArray("https://github.com/someone-else/calibration-skill/releases/download/v1/package-0.zip");
}

void TestRegistryInstaller::aRedirectElsewhereIsRefused()
{
    QFETCH(QByteArray, location);
    Bench b(QStringLiteral("redirect_") + QString::fromLatin1(QTest::currentDataTag()).replace(QLatin1Char(' '), QLatin1Char('_')));
    const auto archive = skillZip();
    b.publish(kSkill, archive);
    b.network.answers[b.urlFor(kSkill)] = {302, {}, location};
    b.network.answers[QString::fromLatin1(location)] = {200, archive, {}};
    QVERIFY(b.check());
    QVERIFY(!b.run(kSkill));
    QCOMPARE(b.installer.state(), RegistryInstaller::State::Failed);
    QCOMPARE(b.installer.step(), RegistryInstaller::Step::Source);
    // The address it was sent on to was never requested.
    QCOMPARE(b.requestsFor(QString::fromLatin1(location)), 0);
    QVERIFY(b.nothingKept());
}

void TestRegistryInstaller::aFileOfAnotherSizeIsRefused_data()
{
    QTest::addColumn<int>("extraBytes");
    QTest::newRow("larger") << 1;
    QTest::newRow("much larger") << 5'000'000;
    QTest::newRow("smaller") << -1;
    QTest::newRow("empty") << -1'000'000;
}

void TestRegistryInstaller::aFileOfAnotherSizeIsRefused()
{
    QFETCH(int, extraBytes);
    Bench b(QStringLiteral("size_") + QString::fromLatin1(QTest::currentDataTag()).replace(QLatin1Char(' '), QLatin1Char('_')));
    const auto archive = skillZip();
    b.publish(kSkill, archive);
    auto served = archive;
    if (extraBytes > 0)
        served.append(QByteArray(extraBytes, 'x'));
    else
        served.chop(qMin(qsizetype(-extraBytes), served.size()));
    b.network.answers[b.urlFor(kSkill)] = {200, served, {}};
    QVERIFY(b.check());
    b.network.chunk = 64 * 1024; // The file arrives a piece at a time, as a download does.
    QVERIFY(!b.run(kSkill));
    QCOMPARE(b.installer.state(), RegistryInstaller::State::Failed);
    QCOMPARE(b.installer.step(), RegistryInstaller::Step::Download);
    QVERIFY2(b.installer.message().contains(QLatin1String("catalogue says")), qPrintable(b.installer.message()));
    if (extraBytes > 0) {
        // Stopped at the first piece past the listed size, not after the whole of it came.
        QVERIFY2(b.installer.message().contains(QLatin1String("larger than")), qPrintable(b.installer.message()));
        QVERIFY(b.network.delivery.aborted);
        QVERIFY2(b.network.delivery.handedOut <= archive.size() + b.network.chunk,
                 qPrintable(QString::number(b.network.delivery.handedOut)));
    }
    QVERIFY(b.nothingKept());
}

void TestRegistryInstaller::aFailedDownloadIsRefused()
{
    Bench b(QStringLiteral("download_404"));
    b.publish(kSkill, skillZip());
    b.network.answers[b.urlFor(kSkill)] = {404, "Not Found", {}};
    QVERIFY(b.check());
    QVERIFY(!b.run(kSkill));
    QCOMPARE(b.installer.step(), RegistryInstaller::Step::Download);
    QVERIFY2(b.installer.message().contains(QLatin1String("404")), qPrintable(b.installer.message()));
    QVERIFY(b.nothingKept());
}

void TestRegistryInstaller::aFileWithAnotherChecksumIsRefusedAndNotFetchedAgain()
{
    Bench b(QStringLiteral("checksum_differs"));
    const auto archive = skillZip();
    b.publish(kSkill, archive);
    // The same size, one byte different: only the checksum can tell.
    auto served = archive;
    served[served.size() / 2] = char(served.at(served.size() / 2) ^ 0x01);
    b.network.answers[b.urlFor(kSkill)] = {200, served, {}};
    QVERIFY(b.check());
    QVERIFY(!b.run(kSkill));
    QCOMPARE(b.installer.state(), RegistryInstaller::State::Failed);
    QCOMPARE(b.installer.step(), RegistryInstaller::Step::Integrity);
    // Both checksums are shown, so the two can be compared by eye.
    QVERIFY2(b.installer.message().contains(sha256(archive)), qPrintable(b.installer.message()));
    QVERIFY(b.installer.message().contains(sha256(served)));
    QCOMPARE(b.requestsFor(b.urlFor(kSkill)), 1);
    QVERIFY(b.nothingKept());
}

void TestRegistryInstaller::anArchiveThatBreaksTheRulesIsRefused_data()
{
    QTest::addColumn<QByteArray>("archive");
    const auto manifest = manifestBytes(kExtension, QStringLiteral("2.1.0"), {QStringLiteral("gui-extension")});
    QTest::newRow("a path out of the folder")
        << ziptest::makeZip({{"hydrocouple-component.json", manifest}, {"../outside.txt", "x"}});
    QTest::newRow("an absolute path")
        << ziptest::makeZip({{"hydrocouple-component.json", manifest}, {"/etc/outside.txt", "x"}});
    QTest::newRow("a link")
        << ziptest::makeZip({{"hydrocouple-component.json", manifest},
                             {kLibrary, "/usr/lib/libSystem.B.dylib", false, 0120777}});
    QTest::newRow("not an archive") << QByteArray(2048, 'z');
}

void TestRegistryInstaller::anArchiveThatBreaksTheRulesIsRefused()
{
    QFETCH(QByteArray, archive);
    Bench b(QStringLiteral("unpack_") + QString::fromLatin1(QTest::currentDataTag()).replace(QLatin1Char(' '), QLatin1Char('_')));
    b.publish(kExtension, archive);
    QVERIFY(b.check());
    QVERIFY(!b.run(kExtension));
    QCOMPARE(b.installer.state(), RegistryInstaller::State::Failed);
    QCOMPARE(b.installer.step(), RegistryInstaller::Step::Unpack);
    QVERIFY(b.nothingKept());
    // Nothing was written beside the store either.
    QVERIFY(!QFileInfo::exists(QDir(b.folder).filePath(QStringLiteral("outside.txt"))));
    QVERIFY(!QFileInfo::exists(QDir(b.store.home()).filePath(QStringLiteral("outside.txt"))));
}

void TestRegistryInstaller::aPackageThatIsNotTheListedOneIsRefused_data()
{
    QTest::addColumn<QString>("id");
    QTest::addColumn<QByteArray>("archive");
    const QStringList gui{QStringLiteral("gui-extension")};
    const QByteArray library(64, 'L');
    QTest::newRow("another identifier")
        << kExtension << extensionZip(QStringLiteral("org.example.swmmvis.other"));
    QTest::newRow("another version") << kExtension << extensionZip(kExtension, QStringLiteral("2.1.1"));
    QTest::newRow("other kinds")
        << kExtension << extensionZip(kExtension, QStringLiteral("2.1.0"), {QStringLiteral("engine-io")});
    QTest::newRow("more kinds than listed")
        << kExtension
        << extensionZip(kExtension, QStringLiteral("2.1.0"), {QStringLiteral("gui-extension"), QStringLiteral("engine-io")});
    QTest::newRow("no manifest") << kExtension << ziptest::makeZip({{kLibrary, library}});
    QTest::newRow("a manifest that is not JSON")
        << kExtension << ziptest::makeZip({{"hydrocouple-component.json", "not json"}, {kLibrary, library}});
    QTest::newRow("a receipt of its own")
        << kExtension
        << ziptest::makeZip({{"hydrocouple-component.json", manifestBytes(kExtension, QStringLiteral("2.1.0"), gui)},
                             {kLibrary, library},
                             {"receipt.json", "{}"}});
    QTest::newRow("a skill folder with another name") << kSkill << skillZip(QStringLiteral("other-skill"), kSkillName);
    QTest::newRow("a skill that names itself otherwise") << kSkill << skillZip(kSkillName, QStringLiteral("other-skill"));
    QTest::newRow("a skill with something beside it")
        << kSkill
        << ziptest::makeZip({{kSkillName.toUtf8() + "/SKILL.md", skillText(kSkillName)}, {"run-me.sh", "#!/bin/sh\n"}});
    QTest::newRow("a skill without its text")
        << kSkill << ziptest::makeZip({{kSkillName.toUtf8() + "/notes.txt", "no skill here"}});
}

void TestRegistryInstaller::aPackageThatIsNotTheListedOneIsRefused()
{
    QFETCH(QString, id);
    QFETCH(QByteArray, archive);
    Bench b(QStringLiteral("identity_") + QString::fromLatin1(QTest::currentDataTag()).replace(QLatin1Char(' '), QLatin1Char('_')));
    b.publish(id, archive);
    QVERIFY(b.check());
    QVERIFY(!b.run(id));
    QCOMPARE(b.installer.state(), RegistryInstaller::State::Failed);
    QCOMPARE(b.installer.step(), RegistryInstaller::Step::Identity);
    QVERIFY(b.nothingKept());
}

void TestRegistryInstaller::aLibraryThatDoesNotFitIsRefused()
{
    Bench b(QStringLiteral("compatibility_other_build"));
    b.publish(kExtension, extensionZip());
    b.libraryProblem = QStringLiteral("Built for another version of Qt.");
    QVERIFY(b.check());
    QVERIFY(!b.run(kExtension));
    QCOMPARE(b.installer.step(), RegistryInstaller::Step::Compatibility);
    QVERIFY2(b.installer.message().contains(b.libraryProblem), qPrintable(b.installer.message()));
    QVERIFY(b.nothingKept());
}

void TestRegistryInstaller::anExtensionWithoutALibraryIsRefused()
{
    Bench b(QStringLiteral("compatibility_no_library"));
    b.publish(kExtension,
              ziptest::makeZip({{"hydrocouple-component.json",
                                 manifestBytes(kExtension, QStringLiteral("2.1.0"), {QStringLiteral("gui-extension")})},
                                {"docs/README.txt", "No library in here.\n"}}));
    QVERIFY(b.check());
    QVERIFY(!b.run(kExtension));
    QCOMPARE(b.installer.step(), RegistryInstaller::Step::Compatibility);
    QVERIFY(b.librariesChecked.isEmpty());
    QVERIFY(b.nothingKept());
}

void TestRegistryInstaller::decliningInstallsNothing()
{
    Bench b(QStringLiteral("consent_declined"));
    b.publish(kExtension, extensionZip());
    QVERIFY(b.check());
    QVERIFY(b.run(kExtension));
    QCOMPARE(b.installer.step(), RegistryInstaller::Step::Consent);
    QVERIFY(!QDir(b.store.incoming()).isEmpty());
    QSignalSpy ended(&b.installer, &RegistryInstaller::finished);
    b.installer.cancel();
    QCOMPARE(ended.size(), 1);
    QVERIFY(!ended.first().at(0).toBool());
    QCOMPARE(b.installer.state(), RegistryInstaller::State::Cancelled);
    QVERIFY(b.nothingKept());
    // Agreeing afterwards does nothing: there is nothing left to agree to.
    b.installer.confirm();
    QVERIFY(b.nothingKept());
}

void TestRegistryInstaller::anInstallationThatCannotBeMovedInIsRolledBack()
{
    Bench b(QStringLiteral("activate_rolled_back"));
    b.publish(kExtension, extensionZip());
    QVERIFY(b.check());
    QVERIFY(b.run(kExtension));
    // Something takes the version's place while the question is on screen.
    const auto target = b.store.folderFor(kExtension, QStringLiteral("2.1.0"));
    QVERIFY(QDir().mkpath(target));
    ziptest::writeFile(target, QStringLiteral("placed-by-someone-else.txt"), "not ours");
    b.installer.confirm();
    QCOMPARE(b.installer.state(), RegistryInstaller::State::Failed);
    QCOMPARE(b.installer.step(), RegistryInstaller::Step::Activate);
    // What was there is untouched, nothing of the package joined it, and no receipt vouches for it.
    QCOMPARE(QDir(target).entryList(QDir::Files), QStringList{QStringLiteral("placed-by-someone-else.txt")});
    QVERIFY(b.store.installed().isEmpty());
    QVERIFY(QDir(b.store.incoming()).isEmpty());
}

void TestRegistryInstaller::theSameVersionIsNotInstalledTwice()
{
    Bench b(QStringLiteral("installed_twice"));
    b.publish(kSkill, skillZip());
    QVERIFY(b.check());
    QVERIFY(b.run(kSkill));
    b.installer.confirm();
    QCOMPARE(b.store.installed().size(), 1);
    const auto requests = b.network.requests.size();
    QString why;
    QVERIFY(!b.installer.plan(kSkill, &why));
    QVERIFY2(why.contains(QLatin1String("already installed")), qPrintable(why));
    QVERIFY(!b.installer.start(kSkill));
    QCOMPARE(b.network.requests.size(), requests);
    QCOMPARE(b.store.installed().size(), 1);
}

void TestRegistryInstaller::aFileChangedAfterInstallationIsNotVouchedFor()
{
    Bench b(QStringLiteral("changed_after_install"));
    b.publish(kExtension, extensionZip());
    QVERIFY(b.check());
    QVERIFY(b.run(kExtension));
    b.installer.confirm();
    auto receipt = b.store.installed().first();
    const auto library = QString::fromLatin1(kLibrary);
    QCOMPARE(ComponentStore::changedSinceInstall(receipt, library), QString());

    // The same size, other bytes.
    QFile file(QDir(receipt.folder).filePath(library));
    QVERIFY(file.setPermissions(file.permissions() | QFileDevice::WriteOwner));
    QVERIFY(file.open(QIODevice::ReadWrite));
    QVERIFY(file.seek(100));
    QCOMPARE(file.write("X"), qint64(1));
    file.close();
    QVERIFY2(ComponentStore::changedSinceInstall(receipt, library).contains(QLatin1String("changed after")),
             qPrintable(ComponentStore::changedSinceInstall(receipt, library)));

    // A file put there later is in no receipt.
    ziptest::writeFile(receipt.folder, QStringLiteral("added-later.dylib"), "L");
    QVERIFY(ComponentStore::changedSinceInstall(receipt, QStringLiteral("added-later.dylib"))
                .contains(QLatin1String("not in the receipt")));
    // The untouched file is still vouched for.
    QCOMPARE(ComponentStore::changedSinceInstall(receipt, QStringLiteral("docs/README.txt")), QString());
}

void TestRegistryInstaller::aFolderWithoutAGoodReceiptIsNotListed()
{
    Bench b(QStringLiteral("store_bad_receipts"));
    const QDir home(b.store.home());
    // No receipt at all.
    ziptest::writeFile(home.filePath(QStringLiteral("org.example.copied/1.0.0")), QStringLiteral("lib.dylib"), "L");
    // A receipt for another component, copied into this folder.
    ComponentReceipt other;
    other.id = QStringLiteral("org.example.trusted");
    other.version = QStringLiteral("1.0.0");
    other.tier = QStringLiteral("verified");
    ziptest::writeFile(home.filePath(QStringLiteral("org.example.imposter/1.0.0")), QStringLiteral("receipt.json"),
                       other.toJson());
    // A receipt that is not a receipt.
    ziptest::writeFile(home.filePath(QStringLiteral("org.example.broken/1.0.0")), QStringLiteral("receipt.json"),
                       "{\"schema\": \"something-else/1\"}");
    // A receipt that lists a file outside its folder.
    ComponentReceipt climbing;
    climbing.id = QStringLiteral("org.example.climbing");
    climbing.version = QStringLiteral("1.0.0");
    climbing.files.append({QStringLiteral("../../outside.dylib"), QString(64, QLatin1Char('a')), 1});
    ziptest::writeFile(home.filePath(QStringLiteral("org.example.climbing/1.0.0")), QStringLiteral("receipt.json"),
                       climbing.toJson());
    QStringList problems;
    QVERIFY(b.store.installed(&problems).isEmpty());
    QCOMPARE(problems.size(), 4);
    // Names that could leave the store are no folder at all.
    QVERIFY(b.store.folderFor(QStringLiteral("../escape"), QStringLiteral("1.0.0")).isEmpty());
    QVERIFY(b.store.folderFor(QStringLiteral("org.example.x"), QStringLiteral("1.0/../..")).isEmpty());
    QVERIFY(b.store.folderFor(QStringLiteral("org.example.x"), QStringLiteral("..")).isEmpty());
    QVERIFY(!b.store.folderFor(QStringLiteral("org.example.x"), QStringLiteral("1.0.0-rc.1+build.5")).isEmpty());
}

void TestRegistryInstaller::removingDeletesTheVersion()
{
    Bench b(QStringLiteral("remove"));
    b.publish(kSkill, skillZip());
    QVERIFY(b.check());
    QVERIFY(b.run(kSkill));
    b.installer.confirm();
    QCOMPARE(b.store.installed().size(), 1);
    QString why;
    QVERIFY2(b.store.remove(kSkill, QStringLiteral("0.3.0"), &why), qPrintable(why));
    QVERIFY(b.store.installed().isEmpty());
    QVERIFY(!QFileInfo::exists(QDir(b.store.home()).filePath(kSkill)));
    QVERIFY(!b.store.remove(kSkill, QStringLiteral("0.3.0"), &why));
    // And it can be installed again.
    QVERIFY(b.installer.plan(kSkill));
}

void TestRegistryInstaller::anInstalledExtensionIsOfferedOnlyWhileItMatchesItsReceipt()
{
    // A real extension library, packed and installed as a listing's file.
    QString libraryName;
    const auto package = realExtensionZip(&libraryName);
    QVERIFY2(!package.isEmpty(), SDK_CONFORMANCE_LIBRARY);
    Bench b(QStringLiteral("load_gate"));
    b.publish(kExtension, package);
    using openswmmvis::ExtensionManager;
    ExtensionManager manager(ExtensionManager::buildManifest(), b.settings.data());
    manager.setComponentStore(&b.store);
    // The installer asks the manager, as SWMMVis does: the real check, not a stand-in.
    b.installer.setLibraryCheck([&](const QString &path) { return manager.installProblem(path); });
    QVERIFY(b.check());
    QVERIFY2(b.run(kExtension), qPrintable(b.installer.message()));
    b.installer.confirm();
    QCOMPARE(b.installer.state(), RegistryInstaller::State::Installed);
    const QDir folder(b.store.folderFor(kExtension, QStringLiteral("2.1.0")));
    const auto installed = folder.filePath(libraryName);

    const auto recordFor = [&](const QString &path) -> std::optional<openswmmvis::GuiExtensionRecord> {
        for (const auto &record : manager.records())
            if (record.path == path)
                return record;
        return std::nullopt;
    };

    // As installed: found in the store, read, and fit to load.
    manager.rescan();
    auto record = recordFor(installed);
    QVERIFY(record);
    QCOMPARE(record->info.id, QStringLiteral("org.openswmm.conformance"));
    QVERIFY2(record->error.isEmpty(), qPrintable(record->error));

    // A copy put beside it later is in no receipt: named, and not offered for loading.
    const auto added = folder.filePath(QStringLiteral("added-later.") + QFileInfo(libraryName).suffix());
    QVERIFY(QFile::copy(installed, added));
    // One byte of the installed library changed, its size kept.
    QFile file(installed);
    QVERIFY(file.setPermissions(file.permissions() | QFileDevice::WriteOwner));
    QVERIFY(file.open(QIODevice::ReadWrite));
    QVERIFY(file.seek(file.size() / 2));
    char byte = 0;
    QCOMPARE(file.read(&byte, 1), qint64(1));
    QVERIFY(file.seek(file.size() / 2));
    byte = char(byte ^ 0x01);
    QCOMPARE(file.write(&byte, 1), qint64(1));
    file.close();

    manager.rescan();
    record = recordFor(installed);
    QVERIFY(record);
    QVERIFY2(record->error.contains(QLatin1String("changed after")), qPrintable(record->error));
    QCOMPARE(record->state, QStringLiteral("Not loaded"));
    QVERIFY(record->info.id.isEmpty()); // Not even its metadata was read.
    auto extra = recordFor(added);
    QVERIFY(extra);
    QVERIFY2(extra->error.contains(QLatin1String("not in the receipt")), qPrintable(extra->error));

    // Starting loads neither: no host is ever asked for, and neither file is in the process.
    int hostsAskedFor = 0;
    manager.start([&](const QString &) {
        ++hostsAskedFor;
        return std::unique_ptr<OpenSWMM::Sdk::ExtensionHost>();
    });
    for (const auto &each : manager.records())
        if (each.path.startsWith(folder.absolutePath()))
            QVERIFY2(!each.loaded && !each.error.isEmpty(), qPrintable(each.path));
    QVERIFY(!QLibrary(installed).isLoaded());
    QVERIFY(!QLibrary(added).isLoaded());
    Q_UNUSED(hostsAskedFor) // Extensions in the user's own folders may load; these two did not.
    manager.shutdown();

    // What is not an extension is not installed as one.
    const auto text = ziptest::writeFile(b.folder, QStringLiteral("not-an-extension.") + QFileInfo(libraryName).suffix(),
                                         "plain text");
    QVERIFY(!manager.installProblem(text).isEmpty());
}

void TestRegistryInstaller::aNewerInstalledExtensionIsUsedInPlaceOfTheBundledOne()
{
    // The conformance extension, version 1.0.0, is the installed one. The bundled one is the same
    // library with the version in its metadata rewritten; only its metadata is ever read.
    QString libraryName;
    const auto package = realExtensionZip(&libraryName);
    QVERIFY2(!package.isEmpty(), SDK_CONFORMANCE_LIBRARY);
    Bench b(QStringLiteral("newer_than_bundled"));
    b.publish(kExtension, package);
    using openswmmvis::ExtensionManager;
    ExtensionManager manager(ExtensionManager::buildManifest(), b.settings.data());
    manager.setComponentStore(&b.store);
    const QDir shipped(QDir(b.folder).filePath(QStringLiteral("shipped")));
    QVERIFY(QDir().mkpath(shipped.path()));
    manager.setBundledDirectory(shipped.path());
    b.installer.setLibraryCheck([&](const QString &path) { return manager.installProblem(path); });
    QVERIFY2(b.install(kExtension), qPrintable(b.installer.message()));
    const auto installed =
        QDir(b.store.folderFor(kExtension, QStringLiteral("2.1.0"))).filePath(libraryName);

    const auto bundledPath = shipped.filePath(libraryName);
    const auto ship = [&](const QByteArray &version) {
        QFile source(QStringLiteral(SDK_CONFORMANCE_LIBRARY));
        if (!source.open(QIODevice::ReadOnly))
            return false;
        auto bytes = source.readAll();
        const QByteArray stored("gversione1.0.0"); // The CBOR of "version": "1.0.0".
        if (bytes.count(stored) != 1)
            return false;
        bytes.replace(stored, "gversione" + version);
        QFile file(bundledPath);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    const auto recordFor = [&](const QString &path) {
        for (const auto &record : manager.records())
            if (record.path == QFileInfo(path).canonicalFilePath() || record.path == path)
                return record;
        return openswmmvis::GuiExtensionRecord();
    };

    // SWMMVis ships an older one: the installed one is used, and the other says why it is not.
    QVERIFY(ship("0.9.0"));
    manager.rescan();
    QVERIFY2(recordFor(installed).error.isEmpty(), qPrintable(recordFor(installed).error));
    QCOMPARE(recordFor(bundledPath).info.version, QStringLiteral("0.9.0"));
    QCOMPARE(recordFor(bundledPath).state, QStringLiteral("Replaced"));
    QVERIFY(recordFor(bundledPath).error.contains(QStringLiteral("1.0.0")));

    // A later SWMMVis ships the same or a newer one: that one is used again.
    for (const auto &version : {QByteArray("1.0.0"), QByteArray("1.1.0")}) {
        QVERIFY(ship(version));
        manager.rescan();
        QVERIFY2(recordFor(bundledPath).error.isEmpty(), qPrintable(recordFor(bundledPath).error));
        QVERIFY(recordFor(installed).error.contains(QStringLiteral("Duplicate")));
    }

    // An installed copy that was changed after installation replaces nothing.
    QVERIFY(ship("0.9.0"));
    QFile file(installed);
    QVERIFY(file.setPermissions(file.permissions() | QFileDevice::WriteOwner));
    QVERIFY(file.open(QIODevice::Append));
    QCOMPARE(file.write("x"), qint64(1));
    file.close();
    manager.rescan();
    QVERIFY2(recordFor(bundledPath).error.isEmpty(), qPrintable(recordFor(bundledPath).error));
    QCOMPARE(recordFor(installed).state, QStringLiteral("Not loaded"));
}

void TestRegistryInstaller::aPackageMadeByTheSdksToolFitsAndInstalls()
{
    const auto python = QStringLiteral(PACKAGE_TOOL_PYTHON);
    if (python.isEmpty())
        QSKIP("No Python to run the packaging tool with.");
    Bench b(QStringLiteral("sdk_tool"));
    const QDir work(b.folder);
    const auto run = [&](const QStringList &arguments) {
        QProcess tool;
        tool.setProcessChannelMode(QProcess::MergedChannels);
        tool.start(python, QStringList{QStringLiteral(PACKAGE_TOOL)} + arguments);
        const bool ended = tool.waitForFinished(60000);
        return ended && tool.exitCode() == 0 ? QByteArray() : "failed: " + tool.readAll();
    };
    // The conformance extension's own metadata, under the listing's identity.
    QFile metadata(QStringLiteral(SDK_CONFORMANCE_METADATA));
    QVERIFY(metadata.open(QIODevice::ReadOnly));
    auto built = QJsonDocument::fromJson(metadata.readAll()).object();
    built.insert(QStringLiteral("id"), kExtension);
    built.insert(QStringLiteral("version"), QStringLiteral("2.1.0"));
    built.insert(QStringLiteral("vendor"), QStringLiteral("Example Author"));
    built.insert(QStringLiteral("licenseType"), QStringLiteral("MIT"));
    const auto plugin = ziptest::writeFile(b.folder, QStringLiteral("plugin.json"), QJsonDocument(built).toJson());
    const auto about = ziptest::writeFile(b.folder, QStringLiteral("about.json"),
                                          R"({"description": "Draws depth contours."})");
    const auto license = ziptest::writeFile(b.folder, QStringLiteral("LICENSE"), "MIT\n");
    const auto packages = work.filePath(QStringLiteral("packages"));
    QCOMPARE(run({QStringLiteral("pack"), QStringLiteral("--metadata"), plugin, QStringLiteral("--about"), about,
                  QStringLiteral("--library"), QStringLiteral(SDK_CONFORMANCE_LIBRARY),
                  QStringLiteral("--include"), license, QStringLiteral("--out"), packages}),
             QByteArray());
    const auto release = b.repositoryOf(kExtension) + QStringLiteral("/releases/download/v2.1.0");
    QCOMPARE(run({QStringLiteral("join"), QStringLiteral("--packages"), packages, QStringLiteral("--release-url"),
                  release, QStringLiteral("--out"), packages}),
             QByteArray());

    // The registry lists the manifest as the tool wrote it, and the release serves the package.
    QFile joined(QDir(packages).filePath(kExtension + QStringLiteral(".hydrocouple-component.json")));
    QVERIFY(joined.open(QIODevice::ReadOnly));
    const auto manifest = QJsonDocument::fromJson(joined.readAll()).object();
    b.edit(kExtension, [&](QJsonObject &listed) { listed = manifest; });
    const auto zips = QDir(packages).entryList({QStringLiteral("*.zip")});
    QCOMPARE(zips.size(), 1);
    QFile package(QDir(packages).filePath(zips.first()));
    QVERIFY(package.open(QIODevice::ReadOnly));
    b.network.answers[release + QLatin1Char('/') + zips.first()] = {200, package.readAll(), {}};

    // This computer, with the real checks SWMMVis makes: known to fit before it is downloaded.
    const auto host = openswmmvis::RegistryHost::current();
    b.installer.setHost(host);
    openswmmvis::ExtensionManager manager(openswmmvis::ExtensionManager::buildManifest(), b.settings.data());
    b.installer.setLibraryCheck([&](const QString &path) { return manager.installProblem(path); });
    QVERIFY(b.check());
    QCOMPARE(openswmmvis::RegistryFit::of(*b.service.catalog().find(kExtension), host).verdict,
             openswmmvis::RegistryFit::Verdict::Fits);
    QVERIFY2(b.install(kExtension), qPrintable(b.installer.message()));
    const QDir folder(b.store.folderFor(kExtension, QStringLiteral("2.1.0")));
    QVERIFY(QFileInfo::exists(folder.filePath(QStringLiteral("LICENSE"))));
    QVERIFY(QFileInfo::exists(folder.filePath(QFileInfo(QStringLiteral(SDK_CONFORMANCE_LIBRARY)).fileName())));
}

void TestRegistryInstaller::aRevokedVersionIsSwitchedOffAndNamed()
{
    const auto version = QStringLiteral("0.3.0");
    const auto date = QStringLiteral("2026-12-27");
    const auto reason = QStringLiteral("It sends the model to a third party.");
    Bench b(QStringLiteral("revoked_switched_off"));
    b.publish(kSkill, skillZip());
    QVERIFY(b.install(kSkill));
    const auto folder = b.store.folderFor(kSkill, version);
    QVERIFY(QFileInfo(folder).isDir());
    // The catalogue it was installed from revokes nothing.
    QVERIFY(RegistryInstaller::applyRevocations(&b.service, &b.store).isEmpty());
    QVERIFY(b.store.isInstalled(kSkill, version));

    // A later catalogue revokes that version.
    b.next();
    b.revoke(kSkill, version, date, reason);
    b.revoke(kRiver, QStringLiteral("1.4.2"), date, QStringLiteral("Not installed here, so nothing to do."));
    QVERIFY(b.check());
    const auto told = RegistryInstaller::applyRevocations(&b.service, &b.store);
    QCOMPARE(told.size(), 1);
    for (const auto &word : {kSkill, version, date, reason})
        QVERIFY2(told.first().contains(word), qPrintable(told.first()));

    // No program finds it any more: its folder is gone from where every reader looks.
    QVERIFY(b.store.installed().isEmpty());
    QVERIFY(b.store.active().isEmpty());
    QVERIFY(!QFileInfo::exists(QDir(b.store.home()).filePath(kSkill)));
    // Its files are kept aside with the reason, for the user to look at or delete.
    const auto aside = b.store.revoked();
    QCOMPARE(aside.size(), 1);
    QCOMPARE(aside.first().id, kSkill);
    QCOMPARE(aside.first().version, version);
    QCOMPARE(aside.first().date, date);
    QCOMPARE(aside.first().reason, reason);
    QVERIFY(QFileInfo::exists(QDir(aside.first().folder).filePath(kSkillName + QStringLiteral("/SKILL.md"))));

    // Said once: a second pass finds nothing left to switch off.
    QVERIFY(RegistryInstaller::applyRevocations(&b.service, &b.store).isEmpty());
    // And it is not installed again while the catalogue still lists that version.
    QString why;
    QVERIFY(!b.installer.plan(kSkill, &why));
    QVERIFY2(why.contains(QLatin1String("revoked")) && why.contains(reason), qPrintable(why));
    QVERIFY(!b.installer.start(kSkill));
    QCOMPARE(b.requestsFor(b.urlFor(kSkill)), 1); // The one download of the first installation.
}

void TestRegistryInstaller::aRevokedExtensionIsNotLoadedAtTheNextStart()
{
    QString libraryName;
    const auto package = realExtensionZip(&libraryName);
    QVERIFY2(!package.isEmpty(), SDK_CONFORMANCE_LIBRARY);
    Bench b(QStringLiteral("revoked_at_start"));
    b.publish(kExtension, package);
    using openswmmvis::ExtensionManager;
    {
        // One run of SWMMVis: the extension is installed and found fit to load.
        ExtensionManager manager(ExtensionManager::buildManifest(), b.settings.data());
        manager.setComponentStore(&b.store);
        b.installer.setLibraryCheck([&](const QString &path) { return manager.installProblem(path); });
        QVERIFY2(b.install(kExtension), qPrintable(b.installer.message()));
        manager.rescan();
        bool offered = false;
        for (const auto &record : manager.records())
            offered = offered || (record.path.startsWith(b.store.home()) && record.error.isEmpty());
        QVERIFY(offered);
    }
    const auto installed = QDir(b.store.folderFor(kExtension, QStringLiteral("2.1.0"))).filePath(libraryName);
    QVERIFY(QFileInfo::exists(installed));

    // The catalogue kept on this computer comes to revoke it.
    b.next();
    b.revoke(kExtension, QStringLiteral("2.1.0"), QStringLiteral("2026-12-28"),
             QStringLiteral("It crashes SWMMVis when a model has no outfall."));
    QVERIFY(b.check());

    // The next start, in the order SWMMVis keeps: revocations first, then the extensions.
    const auto told = RegistryInstaller::applyRevocations(&b.service, &b.store);
    QCOMPARE(told.size(), 1);
    QVERIFY2(told.first().contains(kExtension) && told.first().contains(QLatin1String("no outfall")),
             qPrintable(told.first()));
    ExtensionManager manager(ExtensionManager::buildManifest(), b.settings.data());
    manager.setComponentStore(&b.store);
    manager.start([](const QString &) { return std::unique_ptr<OpenSWMM::Sdk::ExtensionHost>(); });
    for (const auto &record : manager.records())
        QVERIFY2(!record.path.startsWith(b.store.home()), qPrintable(record.path));
    QVERIFY(!QFileInfo::exists(installed));
    QVERIFY(!QLibrary(installed).isLoaded());
    manager.shutdown();
}

void TestRegistryInstaller::anUncheckedCatalogueSwitchesNothingOff()
{
    Bench b(QStringLiteral("revoked_unchecked"));
    b.publish(kSkill, skillZip());
    QVERIFY(b.install(kSkill));
    // The same list of revoked versions, in a catalogue that no key vouches for.
    b.next();
    b.revoke(kSkill, QStringLiteral("0.3.0"), QStringLiteral("2026-12-27"), QStringLiteral("Says who?"));
    b.service.setTrustedKeys({});
    b.network.body = QJsonDocument(b.index).toJson();
    QSignalSpy done(&b.service, &RegistryService::checkFinished);
    QVERIFY(b.service.checkNow());
    QVERIFY(done.wait(5000));
    QVERIFY(b.service.hasCatalog());
    QVERIFY(!b.service.verified());
    QCOMPARE(b.service.catalog().revoked().size(), 1);

    QVERIFY(RegistryInstaller::applyRevocations(&b.service, &b.store).isEmpty());
    QVERIFY(b.store.isInstalled(kSkill, QStringLiteral("0.3.0")));
    QVERIFY(b.store.revoked().isEmpty());
}

void TestRegistryInstaller::aVersionThatCannotBeMovedAsideLosesItsReceipt()
{
    Bench b(QStringLiteral("revoked_cannot_move"));
    b.publish(kSkill, skillZip());
    QVERIFY(b.install(kSkill));
    // Something is in the way of the folder revoked versions are moved to.
    ziptest::writeFile(b.store.home(), QStringLiteral(".revoked"), "in the way");
    QVERIFY(b.store.revoke(kSkill, QStringLiteral("0.3.0"), QStringLiteral("2026-12-27"), QStringLiteral("x")));
    // It is still on disk, but nothing uses a folder without a receipt, and that is said.
    QStringList problems;
    QVERIFY(b.store.installed(&problems).isEmpty());
    QCOMPARE(problems.size(), 1);
    QVERIFY2(problems.first().contains(QLatin1String("no receipt")), qPrintable(problems.first()));
    // What is not installed cannot be revoked.
    QString why;
    QVERIFY(!b.store.revoke(kRiver, QStringLiteral("1.4.2"), QStringLiteral("2026-12-27"), QStringLiteral("x"), &why));
    QVERIFY(!why.isEmpty());
}

void TestRegistryInstaller::theFilesOfARevokedVersionCanBeDeleted()
{
    Bench b(QStringLiteral("revoked_deleted"));
    b.publish(kSkill, skillZip());
    QVERIFY(b.install(kSkill));
    QVERIFY(b.store.revoke(kSkill, QStringLiteral("0.3.0"), QStringLiteral("2026-12-27"), QStringLiteral("x")));
    QCOMPARE(b.store.revoked().size(), 1);
    QVERIFY(b.store.removeRevoked(kSkill, QStringLiteral("0.3.0")));
    QVERIFY(b.store.revoked().isEmpty());
    QVERIFY(b.nothingKept());
    QVERIFY(!QFileInfo::exists(QDir(b.store.home()).filePath(QStringLiteral(".revoked"))));
    // A name that could leave the folder deletes nothing.
    QVERIFY(!b.store.removeRevoked(QStringLiteral(".."), QStringLiteral("..")));
}

void TestRegistryInstaller::anUpdateTakesThePlaceOfTheInstalledVersion()
{
    Bench b(QStringLiteral("update_replaces"));
    b.publish(kSkill, skillZip());
    QVERIFY(b.install(kSkill));
    QVERIFY(b.installer.currentPlan().replaces.isEmpty());

    // A later catalogue lists the next version, which is another file.
    b.next();
    b.edit(kSkill, [](QJsonObject &manifest) { manifest.insert(QStringLiteral("version"), QStringLiteral("0.3.1")); });
    const auto newer = ziptest::makeZip({{kSkillName.toUtf8() + "/", {}, false, 0040755},
                                         {kSkillName.toUtf8() + "/SKILL.md",
                                          skillText(kSkillName) + "\nCheck the units as well.\n"}});
    b.publish(kSkill, newer);
    QVERIFY(b.check());
    // Nothing happens by itself: the installed version stays until the user asks.
    QVERIFY(b.store.isInstalled(kSkill, QStringLiteral("0.3.0")));
    const auto plan = b.installer.plan(kSkill);
    QVERIFY(plan.has_value());
    QCOMPARE(plan->replaces, QStringList{QStringLiteral("0.3.0")});
    // The same checks as a first installation, and the same question.
    QVERIFY(b.run(kSkill));
    QCOMPARE(b.installer.step(), RegistryInstaller::Step::Consent);
    QVERIFY(b.store.isInstalled(kSkill, QStringLiteral("0.3.0")));
    b.installer.confirm();
    QCOMPARE(b.installer.state(), RegistryInstaller::State::Installed);
    const auto versions = b.store.versionsOf(kSkill);
    QCOMPARE(versions.size(), 1);
    QCOMPARE(versions.first().version, QStringLiteral("0.3.1"));
    QFile text(QDir(versions.first().folder).filePath(kSkillName + QStringLiteral("/SKILL.md")));
    QVERIFY(text.open(QIODevice::ReadOnly));
    QVERIFY(text.readAll().contains("Check the units as well."));
}

void TestRegistryInstaller::theVersionInstalledLastIsTheOneInUse()
{
    Bench b(QStringLiteral("active_version"));
    const auto put = [&](const QString &version, const QString &at) {
        ComponentReceipt receipt;
        receipt.id = kSkill;
        receipt.version = version;
        receipt.tier = QStringLiteral("community");
        receipt.repository = QStringLiteral("https://github.com/example/calibration-skill");
        receipt.kinds = QStringList{QStringLiteral("agent-skill")};
        receipt.indexSequence = 1;
        receipt.installedAt = at;
        receipt.installedBy = QStringLiteral("a test");
        ziptest::writeFile(b.store.folderFor(kSkill, version), ComponentReceipt::fileName(), receipt.toJson());
    };
    // An update that could not delete the version before it leaves both on disk.
    put(QStringLiteral("0.3.0"), QStringLiteral("2026-12-26T10:00:00Z"));
    put(QStringLiteral("0.2.9"), QStringLiteral("2026-12-27T10:00:00Z"));
    QCOMPARE(b.store.installed().size(), 2);
    auto inUse = b.store.active();
    QCOMPARE(inUse.size(), 1);
    QCOMPARE(inUse.first().version, QStringLiteral("0.2.9")); // The later installation, not the higher number.
    // At the next start the other one goes.
    b.store.sweepSuperseded();
    const auto left = b.store.installed();
    QCOMPARE(left.size(), 1);
    QCOMPARE(left.first().version, QStringLiteral("0.2.9"));
}

void TestRegistryInstaller::onlyTheVersionInUseIsOfferedForLoading()
{
    QString libraryName;
    const auto package = realExtensionZip(&libraryName);
    QVERIFY2(!package.isEmpty(), SDK_CONFORMANCE_LIBRARY);
    Bench b(QStringLiteral("load_gate_one_version"));
    b.publish(kExtension, package);
    using openswmmvis::ExtensionManager;
    ExtensionManager manager(ExtensionManager::buildManifest(), b.settings.data());
    manager.setComponentStore(&b.store);
    b.installer.setLibraryCheck([&](const QString &path) { return manager.installProblem(path); });
    QVERIFY2(b.install(kExtension), qPrintable(b.installer.message()));

    // A second version of it is on disk, installed later: an update whose predecessor could
    // not be deleted yet. Its receipt vouches for its own copy of the library.
    const auto first = b.store.versionsOf(kExtension).first();
    const QDir newer(b.store.folderFor(kExtension, QStringLiteral("2.2.0")));
    QVERIFY(QDir().mkpath(newer.path()));
    QVERIFY(QFile::copy(QDir(first.folder).filePath(libraryName), newer.filePath(libraryName)));
    auto receipt = first;
    receipt.version = QStringLiteral("2.2.0");
    receipt.installedAt = QStringLiteral("2099-01-01T00:00:00Z");
    receipt.files = {{libraryName, ComponentStore::sha256Of(newer.filePath(libraryName)),
                      QFileInfo(newer.filePath(libraryName)).size()}};
    ziptest::writeFile(newer.path(), ComponentReceipt::fileName(), receipt.toJson());
    QCOMPARE(b.store.installed().size(), 2);

    manager.rescan();
    QStringList offered;
    for (const auto &record : manager.records())
        if (record.path.startsWith(b.store.home()))
            offered << record.path;
    // One library, of the version in use: two versions of one extension never both load.
    QCOMPARE(offered, QStringList{newer.filePath(libraryName)});
}

void TestRegistryInstaller::componentsAreHandedToTheirLoadersOnlyWhileTheyMatchTheirReceipts()
{
    using openswmmvis::InstalledComponents;
    const auto riverVersion = QStringLiteral("1.4.2");
    Bench b(QStringLiteral("handed_to_loaders"));
    // A model component with its library in a subfolder. Beside it in the store, a skill and a
    // SWMMVis extension, which has a library too but is no business of the engine's.
    b.publish(kRiver, ziptest::makeZip({{"hydrocouple-component.json",
                                         manifestBytes(kRiver, riverVersion,
                                                       {QStringLiteral("model-component"),
                                                        QStringLiteral("python-extension")})},
                                        {"lib/", {}, false, 0040755},
                                        {"lib/" + libraryName("libriver"), QByteArray(2048, 'R'), true, 0100755},
                                        {"data/reaches.csv", "id,length\n1,120\n"}}));
    b.publish(kSkill, skillZip());
    b.publish(kExtension, extensionZip());
    QVERIFY2(b.install(kRiver), qPrintable(b.installer.message()));
    QVERIFY2(b.install(kSkill), qPrintable(b.installer.message()));
    QVERIFY2(b.install(kExtension), qPrintable(b.installer.message()));
    QCOMPARE(b.store.installed().size(), 3);
    const QDir river(b.store.folderFor(kRiver, riverVersion));
    const auto libraries = river.filePath(QStringLiteral("lib"));

    // The folder that holds its library goes to the component loader and to Composer. Nothing
    // of the skill or of the extension is handed over: each loader gets its own kinds only.
    auto handed = InstalledComponents::read(b.store);
    QCOMPARE(handed.componentFolders, QStringList{libraries});
    QVERIFY(handed.backendFolders.isEmpty());
    QVERIFY2(handed.withheld.isEmpty(), qPrintable(handed.withheld.join(QLatin1Char('\n'))));

    // A changed skill is its own reader's to refuse. It is not reported here as withheld from
    // the engine, which never had it.
    const auto skill = b.store.versionsOf(kSkill).first();
    ziptest::writeFile(QDir(skill.folder).filePath(kSkillName), QStringLiteral("SKILL.md"), "changed");
    QVERIFY(!ComponentStore::changedSinceInstall(skill).isEmpty());
    handed = InstalledComponents::read(b.store);
    QCOMPARE(handed.componentFolders, QStringList{libraries});
    QVERIFY2(handed.withheld.isEmpty(), qPrintable(handed.withheld.join(QLatin1Char('\n'))));

    // A loader that is given the folder loads every library in it. So one file added later is
    // enough to withhold the whole version, wherever in the version folder it is.
    const auto added = QString::fromLatin1(libraryName("libadded"));
    ziptest::writeFile(libraries, added, QByteArray(64, 'A'));
    handed = InstalledComponents::read(b.store);
    QVERIFY(handed.componentFolders.isEmpty());
    QCOMPARE(handed.withheld.size(), 1);
    QVERIFY2(handed.withheld.first().contains(kRiver) && handed.withheld.first().contains(riverVersion) &&
                 handed.withheld.first().contains(QLatin1String("lib/") + added),
             qPrintable(handed.withheld.first()));
    QVERIFY(QFile::remove(QDir(libraries).filePath(added)));
    QCOMPARE(InstalledComponents::read(b.store).componentFolders, QStringList{libraries});

    // A link is not the file that was installed, also when it points at a good library.
    const auto link = river.filePath(QString::fromLatin1(libraryName("liblink")));
    QVERIFY(QFile::link(QDir(libraries).filePath(QString::fromLatin1(libraryName("libriver"))), link));
    QVERIFY(InstalledComponents::read(b.store).componentFolders.isEmpty());
    QVERIFY(QFile::remove(link));

    // A file of the receipt that was changed, though it is no library.
    QVERIFY(ComponentStore::changedSinceInstall(b.store.versionsOf(kRiver).first()).isEmpty());
    ziptest::writeFile(river.filePath(QStringLiteral("data")), QStringLiteral("reaches.csv"), "id,length\n1,999\n");
    handed = InstalledComponents::read(b.store);
    QVERIFY(handed.componentFolders.isEmpty());
    QVERIFY2(handed.withheld.first().contains(QLatin1String("data/reaches.csv")), qPrintable(handed.withheld.first()));
    ziptest::writeFile(river.filePath(QStringLiteral("data")), QStringLiteral("reaches.csv"), "id,length\n1,120\n");
    QCOMPARE(InstalledComponents::read(b.store).componentFolders, QStringList{libraries});

    // A version the registry revoked is in no loader's hands.
    b.next();
    b.revoke(kRiver, riverVersion, QStringLiteral("2026-12-28"), QStringLiteral("Wrong sign on the exchanged flow."));
    QVERIFY(b.check());
    QCOMPARE(RegistryInstaller::applyRevocations(&b.service, &b.store).size(), 1);
    handed = InstalledComponents::read(b.store);
    QVERIFY(handed.componentFolders.isEmpty() && handed.withheld.isEmpty());
}

void TestRegistryInstaller::aBackendFolderJoinsTheEnginesSearchPathOnce()
{
    using openswmmvis::InstalledComponents;
    Bench b(QStringLiteral("backend_search_path"));
    // The river listing, republished as a compute backend for this test.
    b.edit(kRiver, [](QJsonObject &manifest) {
        manifest.insert(QStringLiteral("parts"),
                        QJsonArray{QJsonObject{{QStringLiteral("kind"), QStringLiteral("compute-backend")}}});
    });
    b.publish(kRiver, ziptest::makeZip({{"hydrocouple-component.json",
                                         manifestBytes(kRiver, QStringLiteral("1.4.2"),
                                                       {QStringLiteral("compute-backend")})},
                                        {libraryName("libopenswmm_gpu_test"), QByteArray(2048, 'G'), true, 0100755}}));
    QVERIFY2(b.install(kRiver), qPrintable(b.installer.message()));
    const auto folder = b.store.folderFor(kRiver, QStringLiteral("1.4.2"));
    const auto handed = InstalledComponents::read(b.store);
    QCOMPARE(handed.backendFolders, QStringList{folder});
    QVERIFY(handed.componentFolders.isEmpty());

    const auto native = QDir::toNativeSeparators(folder);
    const QString sep(QDir::listSeparator());
    QCOMPARE(handed.backendSearchPath(QString()), native);
    // What the user set stays first; the installed folder is added once.
    QCOMPARE(handed.backendSearchPath(QStringLiteral("/opt/gpu")), QStringLiteral("/opt/gpu") + sep + native);
    QCOMPARE(handed.backendSearchPath(QStringLiteral("/opt/gpu") + sep + native),
             QStringLiteral("/opt/gpu") + sep + native);
    QCOMPARE(InstalledComponents().backendSearchPath(QStringLiteral("/opt/gpu")), QStringLiteral("/opt/gpu"));
}

void TestRegistryInstaller::anIoPluginFolderJoinsTheEnginesPluginSearchPathOnce()
{
    using openswmmvis::InstalledComponents;
    Bench b(QStringLiteral("io_plugin_search_path"));
    // The river listing, republished as an engine file-format plugin for this test.
    b.edit(kRiver, [](QJsonObject &manifest) {
        manifest.insert(QStringLiteral("parts"),
                        QJsonArray{QJsonObject{{QStringLiteral("kind"), QStringLiteral("engine-io")}}});
    });
    b.publish(kRiver, ziptest::makeZip({{"hydrocouple-component.json",
                                         manifestBytes(kRiver, QStringLiteral("1.4.2"),
                                                       {QStringLiteral("engine-io")})},
                                        {libraryName("libopenswmm_io_test"), QByteArray(2048, 'I'), true, 0100755}}));
    QVERIFY2(b.install(kRiver), qPrintable(b.installer.message()));
    const auto folder = b.store.folderFor(kRiver, QStringLiteral("1.4.2"));
    auto handed = InstalledComponents::read(b.store);
    QCOMPARE(handed.ioPluginFolders, QStringList{folder});
    QVERIFY(handed.componentFolders.isEmpty() && handed.backendFolders.isEmpty());

    const auto native = QDir::toNativeSeparators(folder);
    const QString sep(QDir::listSeparator());
    QCOMPARE(handed.ioPluginSearchPath(QString()), native);
    // What the user set stays first; the installed folder is added once.
    QCOMPARE(handed.ioPluginSearchPath(QStringLiteral("/opt/io")), QStringLiteral("/opt/io") + sep + native);
    QCOMPARE(handed.ioPluginSearchPath(QStringLiteral("/opt/io") + sep + native),
             QStringLiteral("/opt/io") + sep + native);
    QCOMPARE(handed.backendSearchPath(QStringLiteral("/opt/gpu")), QStringLiteral("/opt/gpu"));

    // A file changed after the install: the engine would load it, so the folder is withheld.
    QFile changed(QDir(folder).filePath(QStringLiteral("libopenswmm_io_test.dylib")));
    QVERIFY(changed.open(QIODevice::WriteOnly | QIODevice::Truncate));
    changed.write(QByteArray(2048, 'X'));
    changed.close();
    handed = InstalledComponents::read(b.store);
    QVERIFY(handed.ioPluginFolders.isEmpty());
    QCOMPARE(handed.withheld.size(), 1);
    QCOMPARE(handed.ioPluginSearchPath(QStringLiteral("/opt/io")), QStringLiteral("/opt/io"));
}

QTEST_MAIN(TestRegistryInstaller)
#include "test_registryinstaller.moc"
