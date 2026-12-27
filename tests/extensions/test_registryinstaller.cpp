/**
 * @file test_registryinstaller.cpp
 * @brief An installation from the plugin catalogue: each check with a package it must refuse.
 *
 * No network: every request goes to the stand-in, which answers from archives these tests
 * build in memory. Every file written (settings, the kept catalogue, the component store and
 * what was refused) is under tests/output/registry/installer/<case>, where it can be read.
 */
#include "plugins/componentstore.h"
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
#elif defined(Q_OS_MACOS)
const QByteArray kLibrary = "libcontours.dylib";
#else
const QByteArray kLibrary = "libcontours.so";
#endif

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
    RegistryService service;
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
    // A real extension library, built with this tree, packed and installed as a listing's file.
    QFile built(QStringLiteral(SDK_CONFORMANCE_LIBRARY));
    QVERIFY2(built.open(QIODevice::ReadOnly), SDK_CONFORMANCE_LIBRARY);
    const auto libraryBytes = built.readAll();
    const auto libraryName = QFileInfo(built).fileName();
    Bench b(QStringLiteral("load_gate"));
    b.publish(kExtension,
              ziptest::makeZip({{"hydrocouple-component.json",
                                 manifestBytes(kExtension, QStringLiteral("2.1.0"), {QStringLiteral("gui-extension")})},
                                {libraryName.toUtf8(), libraryBytes, true, 0100755},
                                {"notes.txt", "A text file is no library.\n"}}));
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

QTEST_MAIN(TestRegistryInstaller)
#include "test_registryinstaller.moc"
