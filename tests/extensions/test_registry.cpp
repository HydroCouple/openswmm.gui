/**
 * @file test_registry.cpp
 * @brief The plugin catalogue's reader, models and request rules, with no network.
 * @details Every request the service makes goes to a stand-in network manager that counts
 * what it is given and answers from memory. Each case writes its settings, its kept copy of
 * the catalogue and a line in `requests_seen.txt` under REGISTRY_OUTPUT_DIRECTORY, where
 * they stay for review.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "plugins/registrycatalog.h"
#include "plugins/registrycatalogmodel.h"
#include "plugins/registryservice.h"
#include "registrytestsupport.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>
#include <functional>

using namespace openswmmvis;
using registrytest::Case;
using registrytest::fixture;

namespace
{
/** @brief The fixture after a change to its JSON. */
QByteArray altered(const std::function<void(QJsonObject &)> &change)
{
    auto root = QJsonDocument::fromJson(fixture()).object();
    change(root);
    return QJsonDocument(root).toJson();
}

/** @brief Change the listing at one position. */
void alterListing(QJsonObject &root, int position, const std::function<void(QJsonObject &)> &change)
{
    auto listings = root.value(QLatin1String("components")).toArray();
    auto listing = listings.at(position).toObject();
    change(listing);
    listings.replace(position, listing);
    root.insert(QLatin1String("components"), listings);
}

void alterManifest(QJsonObject &listing, const std::function<void(QJsonObject &)> &change)
{
    auto manifest = listing.value(QLatin1String("manifest")).toObject();
    change(manifest);
    listing.insert(QLatin1String("manifest"), manifest);
}

/** @brief Run a check to its end. */
bool finish(RegistryService &service, QString *message = nullptr)
{
    QSignalSpy finished(&service, &RegistryService::checkFinished);
    if (!finished.wait(2000))
        return false;
    if (message)
        *message = finished.first().at(1).toString();
    return finished.first().at(0).toBool();
}
}

class TestRegistry : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void readsTheIndex();
    void anUnknownTierIsReadAsCommunity();
    void refusesWhatIsNotAnIndex_data();
    void refusesWhatIsNotAnIndex();
    void keepsOnlySecureLinks();
    void modelListsEveryListing();
    void modelSaysWhatLoadsAListing();
    void modelMarksWhatIsInstalled();
    void filterNarrowsByWordsTierAndHost();
    void asksByDefaultAndRequestsNothing();
    void workOfflineStopsEveryRequest();
    void leavingWorkOfflineAllowsTheRequestTheUserAsksFor();
    void neverCheckStopsEveryRequest();
    void anInsecureAddressIsNotRequested();
    void checkNowMakesOneBareRequestAndKeepsTheCatalogue();
    void dailyChecksAtMostOnceADay();
    void anOlderCatalogueIsNotKept();
    void aDamagedDownloadIsNotKept();
    void aRedirectIsNotFollowed();
    void theKeptCopyLoadsWithoutARequest();
    void anOrganizationsAddressIsUsed();
    void anotherAddressStartsWithoutTheKeptCopy();
    void ed25519MatchesThePublishedVectors();
    void aSignatureFileIsReadStrictly_data();
    void aSignatureFileIsReadStrictly();
    void aSignatureMadeByTheRegistrysToolHolds();
    void withoutAKeyNoSignatureIsRequested();
    void withAKeyASignedCatalogueIsKeptAndVerified();
    void withAKeyAChangedCatalogueIsNotKept();
    void withAKeyAMissingSignatureIsNotKept();
    void withAKeyAnotherKeysSignatureIsNotKept();
    void aReplayedOlderSignedCatalogueIsNotKept();
    void aKeptCopyChangedOnDiskIsNotLoaded();
    void fitSaysWhetherAListingHasAFileForAComputer();
    void aCompiledFileFitsOnlyAnEngineBuiltWithItsToolchain();
    void anExtensionIsComparedWithTheSdkBeforeItIsDownloaded();
    void theHostCarriesTheEnginesCompatibilityKey();
    void modelShowsTheFitOfWhatIsNotInstalled();
    void revokedVersionsAreRead();
    void theBuiltInKeyIsTheRegistrys();
    void aCopyWithTheRegistrysKeyKeepsOnlyWhatTheRegistrySigned();
    void listingsAddedSinceTheyWereSeenCountAsNew();
};

void TestRegistry::initTestCase()
{
    QVERIFY2(!fixture().isEmpty(), REGISTRY_FIXTURE);
    QDir().mkpath(QStringLiteral(REGISTRY_OUTPUT_DIRECTORY));
    QFile::remove(QDir(QStringLiteral(REGISTRY_OUTPUT_DIRECTORY))
                      .filePath(QStringLiteral("requests_seen.txt")));
}

void TestRegistry::readsTheIndex()
{
    QString error = QStringLiteral("unset");
    const auto catalog = RegistryCatalog::parse(fixture(), &error);
    QVERIFY2(catalog.has_value(), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(catalog->sequence(), qint64(1798245340));
    QCOMPARE(catalog->generated(), QStringLiteral("2026-12-26"));
    QCOMPARE(catalog->components().size(), 9);
    QCOMPARE(catalog->label(QStringLiteral("tiers"), QStringLiteral("built-in")),
             QStringLiteral("Built in"));
    QCOMPARE(catalog->label(QStringLiteral("tiers"), QStringLiteral("no-such-tier")),
             QStringLiteral("no-such-tier"));
    QVERIFY(!catalog->description(QStringLiteral("tiers"), QStringLiteral("community")).isEmpty());
    QCOMPARE(RegistryCatalog::tiers(),
             (QStringList{QStringLiteral("built-in"), QStringLiteral("bundled"),
                          QStringLiteral("official"), QStringLiteral("verified"),
                          QStringLiteral("community")}));

    const auto *input = catalog->find(QStringLiteral("org.hydrocouple.openswmm.builtin.input"));
    QVERIFY(input);
    QCOMPARE(input->caption, QStringLiteral("Default SWMM Input Plugin"));
    QCOMPARE(input->tier, QStringLiteral("built-in"));
    QCOMPARE(input->kinds(), QStringList{QStringLiteral("engine-io")});
    QVERIFY(input->parts.first().artifacts.isEmpty());

    const auto *contours = catalog->find(QStringLiteral("org.example.swmmvis.contours"));
    QVERIFY(contours);
    QCOMPARE(contours->parts.first().artifacts.size(), 3);
    QCOMPARE(contours->parts.first().artifacts.first().platform, QStringLiteral("macos"));
    QCOMPARE(contours->parts.first().artifacts.first().size, qint64(1843200));
    QCOMPARE(contours->parts.first().artifacts.first().sha256, QString(64, QLatin1Char('a')));

    const auto *river = catalog->find(QStringLiteral("org.example.coupling.river"));
    QVERIFY(river);
    QCOMPARE(river->kinds(), (QStringList{QStringLiteral("model-component"),
                                          QStringLiteral("python-extension")}));
    QCOMPARE(river->parts.last().installMethod, QStringLiteral("pip"));
    QCOMPARE(river->parts.last().installRequirement, QStringLiteral("river-coupling==1.4.2"));
    QVERIFY(!catalog->find(QStringLiteral("org.example.absent")));
}

void TestRegistry::anUnknownTierIsReadAsCommunity()
{
    // A tier the registry adds later must not cost this version the whole catalogue.
    const auto catalog = RegistryCatalog::parse(altered([](QJsonObject &root) {
        alterListing(root, 0, [](QJsonObject &listing) {
            listing.insert(QLatin1String("tier"), QStringLiteral("endorsed"));
        });
        alterListing(root, 1, [](QJsonObject &listing) {
            listing.insert(QLatin1String("tier"), QStringLiteral("official"));
        });
    }));
    QVERIFY(catalog.has_value());
    QCOMPARE(catalog->components().size(), 9);
    QCOMPARE(catalog->components().at(0).tier, QStringLiteral("community"));
    QCOMPARE(catalog->components().at(1).tier, QStringLiteral("official"));
}

void TestRegistry::refusesWhatIsNotAnIndex_data()
{
    QTest::addColumn<QByteArray>("bytes");
    const auto key = [](const char *name) { return QLatin1String(name); };
    QTest::newRow("empty") << QByteArray();
    QTest::newRow("not JSON") << QByteArray("<html>Not found</html>");
    QTest::newRow("a JSON list") << QByteArray("[1, 2]");
    QTest::newRow("another schema") << altered([&](QJsonObject &root) {
        root.insert(key("schema"), QStringLiteral("hydrocouple.registry-index/2"));
    });
    QTest::newRow("no sequence") << altered([&](QJsonObject &root) { root.remove(key("sequence")); });
    QTest::newRow("sequence not a whole number") << altered([&](QJsonObject &root) {
        root.insert(key("sequence"), 1.5);
    });
    QTest::newRow("no listings") << altered([&](QJsonObject &root) { root.remove(key("components")); });
    QTest::newRow("no kinds") << altered([&](QJsonObject &root) {
        auto categories = root.value(key("categories")).toObject();
        categories.remove(key("kinds"));
        root.insert(key("categories"), categories);
    });
    QTest::newRow("identifier without a dot") << altered([&](QJsonObject &root) {
        alterListing(root, 0, [&](QJsonObject &listing) {
            listing.insert(key("id"), QStringLiteral("nodot"));
        });
    });
    QTest::newRow("identifier used twice") << altered([&](QJsonObject &root) {
        auto listings = root.value(key("components")).toArray();
        listings.append(listings.at(0));
        root.insert(key("components"), listings);
    });
    QTest::newRow("manifest names another identifier") << altered([&](QJsonObject &root) {
        alterListing(root, 0, [&](QJsonObject &listing) {
            alterManifest(listing, [&](QJsonObject &manifest) {
                manifest.insert(key("id"), QStringLiteral("org.example.other"));
            });
        });
    });
    QTest::newRow("repository not secure") << altered([&](QJsonObject &root) {
        alterListing(root, 0, [&](QJsonObject &listing) {
            listing.insert(key("repository"), QStringLiteral("http://github.com/HydroCouple/x"));
        });
    });
    QTest::newRow("no tier") << altered([&](QJsonObject &root) {
        alterListing(root, 0, [&](QJsonObject &listing) { listing.remove(key("tier")); });
    });
    QTest::newRow("no version") << altered([&](QJsonObject &root) {
        alterListing(root, 0, [&](QJsonObject &listing) {
            alterManifest(listing, [&](QJsonObject &manifest) { manifest.remove(key("version")); });
        });
    });
    QTest::newRow("no parts") << altered([&](QJsonObject &root) {
        alterListing(root, 0, [&](QJsonObject &listing) {
            alterManifest(listing, [&](QJsonObject &manifest) {
                manifest.insert(key("parts"), QJsonArray());
            });
        });
    });
    QTest::newRow("unknown kind of part") << altered([&](QJsonObject &root) {
        alterListing(root, 0, [&](QJsonObject &listing) {
            alterManifest(listing, [&](QJsonObject &manifest) {
                manifest.insert(key("parts"),
                                QJsonArray{QJsonObject{{key("kind"), QStringLiteral("kernel-driver")}}});
            });
        });
    });
    // The seventh listing is the test extension with three files.
    const auto alterFile = [&](const std::function<void(QJsonObject &)> &change) {
        return altered([&](QJsonObject &root) {
            auto listings = root.value(key("components")).toArray();
            int position = -1;
            for (int i = 0; i < listings.size(); ++i)
                if (listings.at(i).toObject().value(key("id")).toString() ==
                    QLatin1String("org.example.swmmvis.contours"))
                    position = i;
            alterListing(root, position, [&](QJsonObject &listing) {
                alterManifest(listing, [&](QJsonObject &manifest) {
                    auto parts = manifest.value(key("parts")).toArray();
                    auto part = parts.at(0).toObject();
                    auto files = part.value(key("artifacts")).toArray();
                    auto file = files.at(0).toObject();
                    change(file);
                    files.replace(0, file);
                    part.insert(key("artifacts"), files);
                    parts.replace(0, part);
                    manifest.insert(key("parts"), parts);
                });
            });
        });
    };
    QTest::newRow("file address not secure") << alterFile([&](QJsonObject &file) {
        file.insert(key("url"), QStringLiteral("http://example.org/contours.zip"));
    });
    QTest::newRow("file checksum too short") << alterFile([&](QJsonObject &file) {
        file.insert(key("sha256"), QStringLiteral("abc123"));
    });
    QTest::newRow("file checksum not hexadecimal") << alterFile([&](QJsonObject &file) {
        file.insert(key("sha256"), QString(64, QLatin1Char('z')));
    });
    QTest::newRow("file without a size") << alterFile([&](QJsonObject &file) {
        file.remove(key("size"));
    });
    QTest::newRow("file without a platform") << alterFile([&](QJsonObject &file) {
        file.remove(key("platform"));
    });
}

void TestRegistry::refusesWhatIsNotAnIndex()
{
    QFETCH(QByteArray, bytes);
    QString error;
    QVERIFY(!RegistryCatalog::parse(bytes, &error).has_value());
    QVERIFY(!error.isEmpty());
}

void TestRegistry::keepsOnlySecureLinks()
{
    const auto catalog = RegistryCatalog::parse(fixture());
    QVERIFY(catalog.has_value());
    const auto *skill = catalog->find(QStringLiteral("org.example.skills.calibration"));
    QVERIFY(skill);
    // The fixture gives this listing an http project page and a javascript citation.
    QVERIFY(skill->url.isEmpty());
    QVERIFY(skill->citation.isEmpty());
    QCOMPARE(catalog->find(QStringLiteral("org.example.swmmvis.contours"))->url,
             QStringLiteral("https://example.org/contours"));
}

void TestRegistry::modelListsEveryListing()
{
    RegistryCatalogModel model;
    QCOMPARE(model.rowCount(), 0);
    model.setCatalog(*RegistryCatalog::parse(fixture()));
    QCOMPARE(model.rowCount(), 9);
    QCOMPARE(model.columnCount(), int(RegistryCatalogModel::ColumnCount));
    QCOMPARE(model.headerData(RegistryCatalogModel::Tier, Qt::Horizontal).toString(),
             QStringLiteral("Checked how far"));
    const auto first = model.index(0, RegistryCatalogModel::Name);
    QCOMPARE(first.data().toString(), QStringLiteral("Default SWMM Input Plugin"));
    QCOMPARE(first.data(RegistryCatalogModel::IdRole).toString(),
             QStringLiteral("org.hydrocouple.openswmm.builtin.input"));
    QCOMPARE(model.index(0, RegistryCatalogModel::Kind).data().toString(),
             QStringLiteral("Engine file format"));
    QCOMPARE(model.index(0, RegistryCatalogModel::Tier).data().toString(), QStringLiteral("Built in"));
    QCOMPARE(model.index(0, RegistryCatalogModel::Version).data().toString(), QStringLiteral("1.0.0"));
    QCOMPARE(model.index(0, RegistryCatalogModel::License).data().toString(),
             QStringLiteral("Apache-2.0"));
    QCOMPARE(model.index(0, RegistryCatalogModel::Author).data().toString(),
             QStringLiteral("HydroCouple"));
    QVERIFY(!model.index(0, 0, model.index(0, 0)).isValid());
    QCOMPARE(model.rowCount(model.index(0, 0)), 0);
}

void TestRegistry::modelSaysWhatLoadsAListing()
{
    const auto catalog = *RegistryCatalog::parse(fixture());
    const auto hosts = [&](const char *id) {
        return RegistryCatalogModel::hostsOf(*catalog.find(QLatin1String(id)));
    };
    QCOMPARE(hosts("org.hydrocouple.openswmm.builtin.input"), QStringList{QStringLiteral("engine")});
    QCOMPARE(hosts("org.example.swmmvis.contours"), QStringList{QStringLiteral("swmmvis")});
    QCOMPARE(hosts("org.example.skills.calibration"), QStringList{QStringLiteral("assistant")});
    QCOMPARE(hosts("org.example.coupling.river"),
             (QStringList{QStringLiteral("engine"), QStringLiteral("composer"),
                          QStringLiteral("swmmvis")}));
    for (const auto &host : RegistryCatalogModel::hosts())
        QVERIFY(RegistryCatalogModel::hostLabel(host) != host);
}

void TestRegistry::modelMarksWhatIsInstalled()
{
    RegistryCatalogModel model;
    model.setCatalog(*RegistryCatalog::parse(fixture()));
    QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
    model.setInstalledIds({QStringLiteral("org.example.swmmvis.contours")});
    QCOMPARE(changed.size(), 1);
    int marked = 0;
    for (int row = 0; row < model.rowCount(); ++row) {
        const bool installed = model.index(row, RegistryCatalogModel::Status).data().toString() ==
                               QLatin1String("Installed");
        QCOMPARE(installed, model.index(row, 0).data(RegistryCatalogModel::IdRole).toString() ==
                                QLatin1String("org.example.swmmvis.contours"));
        marked += installed;
    }
    QCOMPARE(marked, 1);
}

void TestRegistry::filterNarrowsByWordsTierAndHost()
{
    RegistryCatalogModel model;
    model.setCatalog(*RegistryCatalog::parse(fixture()));
    RegistryFilterModel filter;
    filter.setSourceModel(&model);
    QCOMPARE(filter.rowCount(), 9);

    filter.setTier(QStringLiteral("built-in"));
    QCOMPARE(filter.rowCount(), 6);
    filter.setTier(QStringLiteral("community"));
    QCOMPARE(filter.rowCount(), 2);
    filter.setTier(QStringLiteral("bundled"));
    QCOMPARE(filter.rowCount(), 0);
    filter.setTier(QString());

    filter.setHost(QStringLiteral("engine"));
    QCOMPARE(filter.rowCount(), 7);
    filter.setHost(QStringLiteral("swmmvis"));
    QCOMPARE(filter.rowCount(), 2);
    filter.setHost(QStringLiteral("assistant"));
    QCOMPARE(filter.rowCount(), 1);
    filter.setHost(QString());

    filter.setSearchText(QStringLiteral("HDF5"));
    QCOMPARE(filter.rowCount(), 1);
    filter.setSearchText(QStringLiteral("  river   COUPLING "));
    QCOMPARE(filter.rowCount(), 1);
    filter.setSearchText(QStringLiteral("org.example"));
    QCOMPARE(filter.rowCount(), 3);
    filter.setSearchText(QStringLiteral("org.example"));
    filter.setTier(QStringLiteral("verified"));
    QCOMPARE(filter.rowCount(), 1);
    filter.setSearchText(QStringLiteral("nothing-has-this-word"));
    QCOMPARE(filter.rowCount(), 0);
}

void TestRegistry::asksByDefaultAndRequestsNothing()
{
    Case c(QStringLiteral("ask_by_default"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    QCOMPARE(service.checkPolicy(), RegistryService::CheckPolicy::Ask);
    QVERIFY(!service.asked());
    QVERIFY(!service.hasCatalog());
    QVERIFY(!service.lastChecked().isValid());
    QCOMPARE(service.indexUrl(), RegistryService::defaultIndexUrl());
    QVERIFY(service.blockedReason().isEmpty());
    // Opening the window calls this; under Ask it does nothing.
    QVERIFY(!service.checkIfDue());
    QTest::qWait(50);
    QCOMPARE(c.network.requests.size(), 0);
    QVERIFY(!QFile::exists(QDir(c.cache).filePath(QStringLiteral("index.json"))));
}

void TestRegistry::workOfflineStopsEveryRequest()
{
    Case c(QStringLiteral("work_offline"));
    c.settings->setValue(QStringLiteral("extensions/network/offline"), true);
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    for (const auto policy : {RegistryService::CheckPolicy::Ask, RegistryService::CheckPolicy::Daily}) {
        service.setCheckPolicy(policy);
        QVERIFY(!service.blockedReason().isEmpty());
        QVERIFY(!service.checkNow());
        QVERIFY(!service.checkIfDue());
    }
    QTest::qWait(50);
    QCOMPARE(c.network.requests.size(), 0);
    QVERIFY(!service.hasCatalog());
}

void TestRegistry::leavingWorkOfflineAllowsTheRequestTheUserAsksFor()
{
    Case c(QStringLiteral("work_offline_then_online"));
    c.settings->setValue(QStringLiteral("extensions/network/offline"), true);
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    QVERIFY(!service.checkNow());
    QCOMPARE(c.network.requests.size(), 0);
    c.settings->setValue(QStringLiteral("extensions/network/offline"), false);
    QVERIFY(service.blockedReason().isEmpty());
    QVERIFY(service.checkNow());
    QVERIFY(finish(service));
    QCOMPARE(c.network.requests.size(), 1);
}

void TestRegistry::neverCheckStopsEveryRequest()
{
    Case c(QStringLiteral("never_check"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    service.setCheckPolicy(RegistryService::CheckPolicy::Never);
    QCOMPARE(c.settings->value(QStringLiteral("registry/check")).toString(), QStringLiteral("never"));
    QVERIFY(!service.blockedReason().isEmpty());
    QVERIFY(!service.checkNow());
    QVERIFY(!service.checkIfDue());
    QTest::qWait(50);
    QCOMPARE(c.network.requests.size(), 0);
}

void TestRegistry::anInsecureAddressIsNotRequested()
{
    Case c(QStringLiteral("insecure_address"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    for (const auto *address : {"http://registry.example.org/index.json", "ftp://example.org/i.json",
                                "file:///etc/passwd", "https://user:secret@example.org/index.json",
                                "not an address"}) {
        service.setIndexUrl(QString::fromLatin1(address));
        QVERIFY2(!service.blockedReason().isEmpty(), address);
        QVERIFY2(!service.checkNow(), address);
    }
    QTest::qWait(50);
    QCOMPARE(c.network.requests.size(), 0);
}

void TestRegistry::checkNowMakesOneBareRequestAndKeepsTheCatalogue()
{
    Case c(QStringLiteral("check_now"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    QSignalSpy started(&service, &RegistryService::checkStarted);
    QSignalSpy changed(&service, &RegistryService::catalogChanged);
    QVERIFY(service.checkNow());
    QVERIFY(service.busy());
    // A second press while one is running starts nothing.
    QVERIFY(!service.checkNow());
    QString message;
    QVERIFY(finish(service, &message));
    QVERIFY(!service.busy());
    QCOMPARE(started.size(), 1);
    QCOMPARE(changed.size(), 1);
    QCOMPARE(c.network.requests.size(), 1);

    // The request: the catalogue address, the application's name and version, nothing else.
    const auto request = c.network.requests.first();
    QCOMPARE(request.url(), QUrl(RegistryService::defaultIndexUrl()));
    QVERIFY(!request.url().hasQuery());
    QVERIFY(!request.url().hasFragment());
    QVERIFY(request.url().userInfo().isEmpty());
    // Two headers in all, both fixed: the application's name and version, and a language
    // that is the same on every computer, so Qt does not send the computer's own.
    QStringList headers;
    for (const auto &name : request.rawHeaderList())
        headers << QString::fromLatin1(name).toLower();
    headers.sort();
    QCOMPARE(headers, (QStringList{QStringLiteral("accept-language"), QStringLiteral("user-agent")}));
    QCOMPARE(request.rawHeader("Accept-Language"), QByteArrayLiteral("en"));
    QVERIFY(request.rawHeader("User-Agent").startsWith("SWMMVis/"));
    QVERIFY(!request.rawHeader("User-Agent").contains(' '));
    QCOMPARE(request.attribute(QNetworkRequest::CookieLoadControlAttribute).toInt(),
             int(QNetworkRequest::Manual));
    QCOMPARE(request.attribute(QNetworkRequest::CookieSaveControlAttribute).toInt(),
             int(QNetworkRequest::Manual));
    QCOMPARE(request.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(),
             int(QNetworkRequest::ManualRedirectPolicy));

    QVERIFY(service.hasCatalog());
    QCOMPARE(service.catalog().components().size(), 9);
    QVERIFY(message.contains(QStringLiteral("9")));
    QVERIFY(service.lastChecked().isValid());
    QVERIFY(qAbs(service.lastChecked().secsTo(QDateTime::currentDateTimeUtc())) < 60);
    QFile kept(QDir(c.cache).filePath(QStringLiteral("index.json")));
    QVERIFY(kept.open(QIODevice::ReadOnly));
    QCOMPARE(kept.readAll(), fixture());
    // Asking did not answer the first-use question or change the setting.
    QVERIFY(!service.asked());
    QCOMPARE(service.checkPolicy(), RegistryService::CheckPolicy::Ask);
}

void TestRegistry::dailyChecksAtMostOnceADay()
{
    Case c(QStringLiteral("daily"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    service.setCheckPolicy(RegistryService::CheckPolicy::Daily);
    QVERIFY(service.checkIfDue());
    QVERIFY(finish(service));
    QCOMPARE(c.network.requests.size(), 1);

    QVERIFY(!service.checkIfDue());
    c.settings->setValue(QStringLiteral("registry/lastChecked"),
                         QDateTime::currentDateTimeUtc().addSecs(-23 * 60 * 60));
    QVERIFY(!service.checkIfDue());
    QTest::qWait(50);
    QCOMPARE(c.network.requests.size(), 1);

    c.settings->setValue(QStringLiteral("registry/lastChecked"),
                         QDateTime::currentDateTimeUtc().addSecs(-25 * 60 * 60));
    QVERIFY(service.checkIfDue());
    QVERIFY(finish(service));
    QCOMPARE(c.network.requests.size(), 2);
}

void TestRegistry::anOlderCatalogueIsNotKept()
{
    Case c(QStringLiteral("older_catalogue"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    QVERIFY(service.checkNow());
    QVERIFY(finish(service));
    const auto sequence = service.catalog().sequence();

    c.network.body = altered([&](QJsonObject &root) {
        root.insert(QLatin1String("sequence"), sequence - 1);
        auto listings = root.value(QLatin1String("components")).toArray();
        listings.removeLast();
        root.insert(QLatin1String("components"), listings);
    });
    QSignalSpy changed(&service, &RegistryService::catalogChanged);
    QVERIFY(service.checkNow());
    QString message;
    QVERIFY(!finish(service, &message));
    QVERIFY(message.contains(QStringLiteral("older")));
    QCOMPARE(changed.size(), 0);
    QCOMPARE(service.catalog().sequence(), sequence);
    QCOMPARE(service.catalog().components().size(), 9);
    QFile kept(QDir(c.cache).filePath(QStringLiteral("index.json")));
    QVERIFY(kept.open(QIODevice::ReadOnly));
    QCOMPARE(kept.readAll(), fixture());

    // The same sequence again, and a newer one, are kept.
    c.network.body = altered([&](QJsonObject &root) {
        root.insert(QLatin1String("sequence"), sequence + 1);
    });
    QVERIFY(service.checkNow());
    QVERIFY(finish(service));
    QCOMPARE(service.catalog().sequence(), sequence + 1);
}

void TestRegistry::aDamagedDownloadIsNotKept()
{
    Case c(QStringLiteral("damaged_download"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    c.network.body = QByteArrayLiteral("<html>Sign in to continue</html>");
    QVERIFY(service.checkNow());
    QString message;
    QVERIFY(!finish(service, &message));
    QVERIFY(!message.isEmpty());
    QVERIFY(!service.hasCatalog());
    QVERIFY(!service.lastChecked().isValid());
    QVERIFY(!QFile::exists(QDir(c.cache).filePath(QStringLiteral("index.json"))));

    c.network.body = fixture();
    c.network.status = 404;
    QVERIFY(service.checkNow());
    QVERIFY(!finish(service, &message));
    QVERIFY(message.contains(QStringLiteral("404")));
    QVERIFY(!service.hasCatalog());
}

void TestRegistry::aRedirectIsNotFollowed()
{
    Case c(QStringLiteral("redirect"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    c.network.status = 302;
    QVERIFY(service.checkNow());
    QVERIFY(!finish(service));
    QTest::qWait(50);
    QCOMPARE(c.network.requests.size(), 1);
    QVERIFY(!service.hasCatalog());
}

void TestRegistry::theKeptCopyLoadsWithoutARequest()
{
    Case c(QStringLiteral("kept_copy"));
    {
        registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
        QVERIFY(service.checkNow());
        QVERIFY(finish(service));
    }
    QCOMPARE(c.network.requests.size(), 1);
    // The next start of the application: the kept copy is there, and nothing is asked for.
    registrytest::KeylessService next(c.settings.get(), &c.network, c.cache);
    QVERIFY(next.hasCatalog());
    QCOMPARE(next.catalog().components().size(), 9);
    QVERIFY(next.lastChecked().isValid());
    QVERIFY(!next.checkIfDue());
    QTest::qWait(50);
    QCOMPARE(c.network.requests.size(), 1);

    // A kept copy that was damaged on disk is not shown.
    QFile damaged(QDir(c.cache).filePath(QStringLiteral("index.json")));
    QVERIFY(damaged.open(QIODevice::WriteOnly | QIODevice::Truncate));
    damaged.write("{");
    damaged.close();
    registrytest::KeylessService afterDamage(c.settings.get(), &c.network, c.cache);
    QVERIFY(!afterDamage.hasCatalog());
    QCOMPARE(c.network.requests.size(), 1);
}

void TestRegistry::anOrganizationsAddressIsUsed()
{
    Case c(QStringLiteral("own_address"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    QSignalSpy changed(&service, &RegistryService::settingsChanged);
    service.setIndexUrl(QStringLiteral("  https://plugins.example-utility.org/hydrocouple/index.json "));
    QCOMPARE(changed.size(), 1);
    QCOMPARE(service.indexUrl(),
             QStringLiteral("https://plugins.example-utility.org/hydrocouple/index.json"));
    QVERIFY(service.checkNow());
    QVERIFY(finish(service));
    QCOMPARE(c.network.requests.size(), 1);
    QCOMPARE(c.network.requests.first().url().host(), QStringLiteral("plugins.example-utility.org"));

    // An empty address, or the published one, goes back to the default and stores nothing.
    service.setIndexUrl(QString());
    QCOMPARE(service.indexUrl(), RegistryService::defaultIndexUrl());
    QVERIFY(!c.settings->contains(QStringLiteral("registry/indexUrl")));
    service.setIndexUrl(RegistryService::defaultIndexUrl());
    QVERIFY(!c.settings->contains(QStringLiteral("registry/indexUrl")));
}

void TestRegistry::anotherAddressStartsWithoutTheKeptCopy()
{
    Case c(QStringLiteral("another_address"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    QVERIFY(service.checkNow());
    QVERIFY(finish(service));
    const auto sequence = service.catalog().sequence();

    // Another address has its own catalogue, numbered in its own way.
    QSignalSpy changed(&service, &RegistryService::catalogChanged);
    service.setIndexUrl(QStringLiteral("https://plugins.example-utility.org/hydrocouple/index.json"));
    QCOMPARE(changed.size(), 1);
    QVERIFY(!service.hasCatalog());
    QVERIFY(!QFile::exists(QDir(c.cache).filePath(QStringLiteral("index.json"))));
    c.network.body = altered([&](QJsonObject &root) {
        root.insert(QLatin1String("sequence"), sequence - 1000);
    });
    QVERIFY(service.checkNow());
    QVERIFY(finish(service));
    QCOMPARE(service.catalog().sequence(), sequence - 1000);
}

void TestRegistry::ed25519MatchesThePublishedVectors()
{
    using openswmmvis::RegistrySignature;
    // RFC 8032, section 7.1, tests 1 to 3: public key, message, signature.
    struct Vector {
        const char *publicKey;
        const char *message;
        const char *signature;
    };
    const Vector vectors[] = {
        {"d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
         "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
         "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"},
        {"3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
         "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
         "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"},
        {"fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
         "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
         "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"},
    };
    for (const auto &vector : vectors) {
        const auto key = QByteArray::fromHex(vector.publicKey);
        const auto message = QByteArray::fromHex(vector.message);
        auto signature = QByteArray::fromHex(vector.signature);
        QVERIFY(RegistrySignature::verifyEd25519(message, signature, key));
        QVERIFY(!RegistrySignature::verifyEd25519(message + 'x', signature, key));
        signature[5] = char(signature[5] ^ 1);
        QVERIFY(!RegistrySignature::verifyEd25519(message, signature, key));
    }
    // The test helper signs as the vectors do, so the signatures it makes below are real ones.
    QCOMPARE(registrytest::signEd25519(QByteArray(), registrytest::testKey().seed).toHex(),
             QByteArray(vectors[0].signature));
    // Lengths that cannot be a key or a signature are refused, not read.
    QVERIFY(!RegistrySignature::verifyEd25519({}, QByteArray(63, 'a'), registrytest::testKey().publicKey));
    QVERIFY(!RegistrySignature::verifyEd25519({}, QByteArray::fromHex(vectors[0].signature), QByteArray(31, 'a')));
}

void TestRegistry::aSignatureFileIsReadStrictly_data()
{
    QTest::addColumn<QByteArray>("file");
    QTest::addColumn<QString>("says");
    const auto index = fixture();
    const auto good = QJsonDocument::fromJson(registrytest::signatureFileFor(index)).object();
    const auto with = [&](const char *name, const QJsonValue &value) {
        auto object = good;
        object.insert(QLatin1String(name), value);
        return QJsonDocument(object).toJson();
    };
    QTest::newRow("not JSON") << QByteArray("signature") << QStringLiteral("cannot be read");
    QTest::newRow("a list") << QByteArray("[]") << QStringLiteral("cannot be read");
    QTest::newRow("too large") << QByteArray(17 * 1024, ' ') << QStringLiteral("too large");
    QTest::newRow("another schema") << with("schema", QStringLiteral("hydrocouple.registry-signature/2"))
                                    << QStringLiteral("does not read");
    QTest::newRow("another algorithm") << with("algorithm", QStringLiteral("rsa"))
                                       << QStringLiteral("does not check");
    QTest::newRow("an unknown key") << with("keyId", QString(64, QLatin1Char('0')))
                                    << QStringLiteral("does not know");
    QTest::newRow("no signature") << with("signature", QString()) << QStringLiteral("no usable");
    QTest::newRow("a short signature") << with("signature", QStringLiteral("AAAA"))
                                       << QStringLiteral("no usable");
    QTest::newRow("another index's signature")
        << registrytest::signatureFileFor(index + "\n") << QStringLiteral("do not belong together");
    {
        // Made for this index by its own account, but the signature is not this index's.
        auto object = good;
        auto signature = QByteArray::fromBase64(object.value(QLatin1String("signature")).toString().toLatin1());
        signature[0] = char(signature[0] ^ 1);
        object.insert(QLatin1String("signature"), QString::fromLatin1(signature.toBase64()));
        QTest::newRow("a changed signature") << QJsonDocument(object).toJson()
                                             << QStringLiteral("does not hold");
    }
}

void TestRegistry::aSignatureFileIsReadStrictly()
{
    using openswmmvis::RegistrySignature;
    QFETCH(QByteArray, file);
    QFETCH(QString, says);
    const QList<openswmmvis::RegistryTrustedKey> keys{registrytest::testKey().trusted()};
    QString why;
    QString signedBy;
    QVERIFY(!RegistrySignature::verify(fixture(), file, keys, &why, &signedBy));
    QVERIFY2(why.contains(says), qPrintable(why));
    QVERIFY(signedBy.isEmpty());
    // The well-formed file holds, and only for the index it was made for and a known key.
    QVERIFY(RegistrySignature::verify(fixture(), registrytest::signatureFileFor(fixture()), keys, &why, &signedBy));
    QCOMPARE(signedBy, QStringLiteral("test key"));
    QVERIFY(!RegistrySignature::verify(fixture(), registrytest::signatureFileFor(fixture()), {}));
}

void TestRegistry::aSignatureMadeByTheRegistrysToolHolds()
{
    using openswmmvis::RegistrySignature;
    // The fixture's signature was written by the registry's tools/sign_index.py, not by this
    // test's helper, so this is the two sides agreeing on the format.
    QFile file(QStringLiteral(REGISTRY_FIXTURE) + QStringLiteral(".sig"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto published = file.readAll();
    QString why;
    QVERIFY2(RegistrySignature::verify(fixture(), published, {registrytest::testKey().trusted()}, &why),
             qPrintable(why));
    // An Ed25519 signature has one value, so the helper's file says the same as the tool's.
    QCOMPARE(QJsonDocument::fromJson(published).object(),
             QJsonDocument::fromJson(registrytest::signatureFileFor(fixture())).object());
}

void TestRegistry::withoutAKeyNoSignatureIsRequested()
{
    Case c(QStringLiteral("no_key"));
    c.serveSigned(fixture());
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    // A copy with no key, which is the state every test above ran in.
    QVERIFY(service.trustedKeys().isEmpty());
    QVERIFY(service.checkNow());
    QVERIFY(finish(service));
    QCOMPARE(c.network.requests.size(), 1);
    QVERIFY(service.hasCatalog());
    QVERIFY(!service.verified());
    QVERIFY(service.signedBy().isEmpty());
    QVERIFY(!QFile::exists(QDir(c.cache).filePath(QStringLiteral("index.json.sig"))));
}

void TestRegistry::withAKeyASignedCatalogueIsKeptAndVerified()
{
    Case c(QStringLiteral("signed"));
    c.serveSigned(fixture());
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    service.setTrustedKeys({registrytest::testKey().trusted(QStringLiteral("HydroCouple Registry"))});
    QSignalSpy started(&service, &RegistryService::checkStarted);
    QVERIFY(service.checkNow());
    QString message;
    QVERIFY(finish(service, &message));
    QCOMPARE(started.size(), 1);
    QVERIFY(service.hasCatalog());
    QVERIFY(service.verified());
    QCOMPARE(service.signedBy(), QStringLiteral("HydroCouple Registry"));

    // Two requests: the catalogue, then its signature at the same address with `.sig`. The
    // second is as bare as the first.
    QCOMPARE(c.network.requests.size(), 2);
    QCOMPARE(c.network.requests.at(0).url(), QUrl(RegistryService::defaultIndexUrl()));
    QCOMPARE(c.network.requests.at(1).url(), QUrl(RegistryService::defaultIndexUrl() + QStringLiteral(".sig")));
    const auto second = c.network.requests.at(1);
    QVERIFY(!second.url().hasQuery());
    QStringList headers;
    for (const auto &name : second.rawHeaderList())
        headers << QString::fromLatin1(name).toLower();
    headers.sort();
    QCOMPARE(headers, (QStringList{QStringLiteral("accept-language"), QStringLiteral("user-agent")}));
    QCOMPARE(second.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(),
             int(QNetworkRequest::ManualRedirectPolicy));
    QCOMPARE(second.attribute(QNetworkRequest::CookieLoadControlAttribute).toInt(),
             int(QNetworkRequest::Manual));

    // Both files are kept, and a new start reads them back as verified with no request.
    QVERIFY(QFile::exists(QDir(c.cache).filePath(QStringLiteral("index.json.sig"))));
    registrytest::KeylessService again(c.settings.get(), &c.network, c.cache);
    // Before it is given the key it reads the kept copy as any catalogue, unverified.
    QVERIFY(again.hasCatalog());
    QVERIFY(!again.verified());
    again.setTrustedKeys({registrytest::testKey().trusted()});
    QVERIFY(again.hasCatalog());
    QVERIFY(again.verified());
    QCOMPARE(c.network.requests.size(), 2);
}

void TestRegistry::withAKeyAChangedCatalogueIsNotKept()
{
    Case c(QStringLiteral("changed_catalogue"));
    c.serveSigned(fixture());
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    service.setTrustedKeys({registrytest::testKey().trusted()});
    QVERIFY(service.checkNow());
    QVERIFY(finish(service));
    const auto sequence = service.catalog().sequence();

    // A newer catalogue in which one download address was changed after it was signed.
    const auto newer = altered([&](QJsonObject &root) {
        root.insert(QLatin1String("sequence"), sequence + 1);
    });
    c.serveSigned(newer);
    auto changed = newer;
    QVERIFY(changed.contains("example/swmmvis-contours/releases"));
    changed.replace("example/swmmvis-contours/releases", "exampl3/swmmvis-contours/releases");
    c.network.body = changed;
    QSignalSpy replaced(&service, &RegistryService::catalogChanged);
    QVERIFY(service.checkNow());
    QString message;
    QVERIFY(!finish(service, &message));
    QVERIFY2(message.contains(QStringLiteral("do not belong together")), qPrintable(message));
    QCOMPARE(replaced.size(), 0);
    QCOMPARE(service.catalog().sequence(), sequence);
    QVERIFY(service.verified());
    QFile kept(QDir(c.cache).filePath(QStringLiteral("index.json")));
    QVERIFY(kept.open(QIODevice::ReadOnly));
    QCOMPARE(kept.readAll(), fixture());

    // The same change with a signature file that claims to be for the changed bytes.
    auto claim = QJsonDocument::fromJson(c.network.signatureBody).object();
    claim.insert(QLatin1String("sha256"),
                 QString::fromLatin1(QCryptographicHash::hash(changed, QCryptographicHash::Sha256).toHex()));
    c.network.signatureBody = QJsonDocument(claim).toJson();
    QVERIFY(service.checkNow());
    QVERIFY(!finish(service, &message));
    QVERIFY2(message.contains(QStringLiteral("does not hold")), qPrintable(message));
    QCOMPARE(service.catalog().sequence(), sequence);
}

void TestRegistry::withAKeyAMissingSignatureIsNotKept()
{
    Case c(QStringLiteral("missing_signature"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    service.setTrustedKeys({registrytest::testKey().trusted()});
    QVERIFY(service.checkNow());
    QString message;
    QVERIFY(!finish(service, &message));
    QVERIFY2(message.contains(QStringLiteral("no signature")), qPrintable(message));
    QCOMPARE(c.network.requests.size(), 2);
    QVERIFY(!service.hasCatalog());
    QVERIFY(!QFile::exists(QDir(c.cache).filePath(QStringLiteral("index.json"))));

    // A signature address that sends the request elsewhere is not followed either.
    c.network.signatureStatus = 302;
    QVERIFY(service.checkNow());
    QVERIFY(!finish(service, &message));
    QVERIFY(!service.hasCatalog());
}

void TestRegistry::withAKeyAnotherKeysSignatureIsNotKept()
{
    Case c(QStringLiteral("another_key"));
    c.serveSigned(fixture(), registrytest::otherKey());
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    service.setTrustedKeys({registrytest::testKey().trusted()});
    QVERIFY(service.checkNow());
    QString message;
    QVERIFY(!finish(service, &message));
    QVERIFY2(message.contains(QStringLiteral("does not know")), qPrintable(message));
    QVERIFY(!service.hasCatalog());

    // Signed by the other key but naming the trusted one.
    auto claim = QJsonDocument::fromJson(c.network.signatureBody).object();
    claim.insert(QLatin1String("keyId"), registrytest::testKey().trusted().id());
    c.network.signatureBody = QJsonDocument(claim).toJson();
    QVERIFY(service.checkNow());
    QVERIFY(!finish(service, &message));
    QVERIFY2(message.contains(QStringLiteral("does not hold")), qPrintable(message));
    QVERIFY(!service.hasCatalog());

    // Once both keys are trusted, that first signature is accepted.
    c.serveSigned(fixture(), registrytest::otherKey());
    service.setTrustedKeys({registrytest::testKey().trusted(),
                            registrytest::otherKey().trusted(QStringLiteral("next key"))});
    QVERIFY(service.checkNow());
    QVERIFY(finish(service));
    QCOMPARE(service.signedBy(), QStringLiteral("next key"));
}

void TestRegistry::aReplayedOlderSignedCatalogueIsNotKept()
{
    Case c(QStringLiteral("replayed"));
    const QList<openswmmvis::RegistryTrustedKey> keys{registrytest::testKey().trusted()};
    const auto sequence = QJsonDocument::fromJson(fixture()).object().value(QLatin1String("sequence")).toInteger();
    // Yesterday's catalogue, genuinely signed, still lists a version that today's has dropped.
    const auto older = altered([&](QJsonObject &root) {
        root.insert(QLatin1String("sequence"), sequence - 1);
    });
    {
        registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
        service.setTrustedKeys(keys);
        c.serveSigned(fixture());
        QVERIFY(service.checkNow());
        QVERIFY(finish(service));
        c.serveSigned(older);
        QVERIFY(service.checkNow());
        QString message;
        QVERIFY(!finish(service, &message));
        QVERIFY2(message.contains(QStringLiteral("older")), qPrintable(message));
        QCOMPARE(service.catalog().sequence(), sequence);
        // Refused on its sequence alone: its signature was not even asked for.
        QCOMPARE(c.network.requests.size(), 3);
    }
    // Deleting the kept copy does not open the door to the older one.
    QVERIFY(QFile::remove(QDir(c.cache).filePath(QStringLiteral("index.json"))));
    QVERIFY(QFile::remove(QDir(c.cache).filePath(QStringLiteral("index.json.sig"))));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    service.setTrustedKeys(keys);
    QVERIFY(!service.hasCatalog());
    c.serveSigned(older);
    QVERIFY(service.checkNow());
    QString message;
    QVERIFY(!finish(service, &message));
    QVERIFY2(message.contains(QStringLiteral("older")), qPrintable(message));
    QVERIFY(!service.hasCatalog());
    // Today's is kept again.
    c.serveSigned(fixture());
    QVERIFY(service.checkNow());
    QVERIFY(finish(service));
    QCOMPARE(service.catalog().sequence(), sequence);
}

void TestRegistry::aKeptCopyChangedOnDiskIsNotLoaded()
{
    Case c(QStringLiteral("changed_on_disk"));
    const QList<openswmmvis::RegistryTrustedKey> keys{registrytest::testKey().trusted()};
    {
        registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
        service.setTrustedKeys(keys);
        c.serveSigned(fixture());
        QVERIFY(service.checkNow());
        QVERIFY(finish(service));
    }
    QFile kept(QDir(c.cache).filePath(QStringLiteral("index.json")));
    QVERIFY(kept.open(QIODevice::ReadOnly));
    auto bytes = kept.readAll();
    kept.close();
    QVERIFY(bytes.contains("example/swmmvis-contours/releases"));
    bytes.replace("example/swmmvis-contours/releases", "exampl3/swmmvis-contours/releases");
    QVERIFY(kept.open(QIODevice::WriteOnly | QIODevice::Truncate));
    kept.write(bytes);
    kept.close();

    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    service.setTrustedKeys(keys);
    QVERIFY(!service.hasCatalog());
    QVERIFY(!service.verified());
    QCOMPARE(c.network.requests.size(), 2);
}

void TestRegistry::aCompiledFileFitsOnlyAnEngineBuiltWithItsToolchain()
{
    using openswmmvis::RegistryFit;
    using openswmmvis::RegistryHost;
    using Verdict = RegistryFit::Verdict;
    const auto id = QStringLiteral("org.example.swmmvis.contours");
    const auto libcxx = QStringLiteral("macos-arm64-64-itanium-libc++1");
    // Every file of the listing says which toolchain it was built with. It is made an engine
    // plugin: a SWMMVis extension's file is compared with the SDK's compiler instead.
    const auto built = [&](const QJsonValue &toolchain) {
        return RegistryCatalog::parse(altered([&](QJsonObject &root) {
            const auto listings = root.value(QLatin1String("components")).toArray();
            for (int position = 0; position < listings.size(); ++position) {
                if (listings.at(position).toObject().value(QLatin1String("id")).toString() != id)
                    continue;
                alterListing(root, position, [&](QJsonObject &listing) {
                    alterManifest(listing, [&](QJsonObject &manifest) {
                        auto parts = manifest.value(QLatin1String("parts")).toArray();
                        auto part = parts.at(0).toObject();
                        auto files = part.value(QLatin1String("artifacts")).toArray();
                        for (int i = 0; i < files.size(); ++i) {
                            auto file = files.at(i).toObject();
                            file.insert(QLatin1String("toolchain"), toolchain);
                            files.replace(i, file);
                        }
                        part.insert(QLatin1String("artifacts"), files);
                        part.insert(QLatin1String("kind"), QStringLiteral("engine-io"));
                        parts.replace(0, part);
                        manifest.insert(QLatin1String("parts"), parts);
                    });
                });
            }
        }));
    };
    const auto catalog = built(libcxx);
    QVERIFY(catalog.has_value());
    const auto *contours = catalog->find(id);
    QVERIFY(contours != nullptr);
    QCOMPARE(contours->parts.first().artifacts.first().toolchain, libcxx);

    RegistryHost mac{QStringLiteral("macos"), QStringLiteral("arm64"), {}};
    // An engine that does not say what it was built with: the file is offered, as unchecked.
    QCOMPARE(RegistryFit::of(*contours, mac).verdict, Verdict::Unchecked);
    QVERIFY(RegistryFit::of(*contours, mac).offersAFile());
    mac.toolchain = libcxx;
    QCOMPARE(RegistryFit::of(*contours, mac).verdict, Verdict::Fits);
    mac.toolchain = QStringLiteral("macos-arm64-64-itanium-libstdc++6");
    QCOMPARE(RegistryFit::of(*contours, mac).verdict, Verdict::OtherBuild);
    QVERIFY(!RegistryFit::of(*contours, mac).offersAFile());
    // The other system comes first: a file for no system of this computer is not about toolchains.
    RegistryHost armLinux{QStringLiteral("linux"), QStringLiteral("arm64"), {}};
    armLinux.toolchain = libcxx;
    QCOMPARE(RegistryFit::of(*contours, armLinux).verdict, Verdict::OtherProcessor);

    // A file that names no toolchain is for any, as before.
    const auto plain = RegistryCatalog::parse(fixture());
    QVERIFY(plain.has_value());
    QCOMPARE(RegistryFit::of(*plain->find(id), mac).verdict, Verdict::Fits);
    // A toolchain that is not text is not read as "none".
    QVERIFY(!built(7).has_value());
}

void TestRegistry::theHostCarriesTheEnginesCompatibilityKey()
{
    using openswmmvis::RegistryHost;
    const auto api = QStringLiteral("openswmm-engine-compat/1:") + QString(64, QLatin1Char('a'));
    const auto toolchain = QStringLiteral("macos-arm64-64-itanium-libc++1");
    // The extension SDK's own entries are there with or without an engine's key.
    const auto sdkOnly = RegistryHost::current();
    QVERIFY(!sdkOnly.compatibility.contains(QStringLiteral("engineApi")) && sdkOnly.toolchain.isEmpty());
    QVERIFY(!sdkOnly.sdkToolchain.isEmpty());
    QCOMPARE(sdkOnly.compatibility.size(), 2);

    RegistryHost::setEngineCompatibilityKey(api + QLatin1Char(':') + toolchain);
    auto host = RegistryHost::current();
    QCOMPARE(host.compatibility.value(QStringLiteral("engineApi")), api);
    QCOMPARE(host.compatibility.size(), 3);
    QCOMPARE(host.toolchain, toolchain);

    // Anything but the engine's compatibility key gives nothing to compare with.
    const QStringList others{QStringLiteral("openswmm-engine-abi/1:abc:def"), api, QString(api + QLatin1Char(':')),
                             QStringLiteral("openswmm-engine-compat/1"), QString()};
    for (const auto &other : others) {
        RegistryHost::setEngineCompatibilityKey(other);
        host = RegistryHost::current();
        QVERIFY2(host.compatibility == sdkOnly.compatibility && host.toolchain.isEmpty(), qPrintable(other));
    }
}

void TestRegistry::anExtensionIsComparedWithTheSdkBeforeItIsDownloaded()
{
    using openswmmvis::RegistryFit;
    using openswmmvis::RegistryHost;
    using Verdict = RegistryFit::Verdict;
    RegistryHost host{QStringLiteral("macos"), QStringLiteral("arm64"),
                      {{QStringLiteral("swmmvisSdkApi"), QStringLiteral("1.14")},
                       {QStringLiteral("qt"), QStringLiteral("6.9.3")}},
                      QStringLiteral("macos-arm64-64-itanium-libc++1"), QStringLiteral("appleclang-17-8")};
    const auto verdict = [&](const QString &sdk, const QString &qt, const QString &toolchain) {
        openswmmvis::RegistryPart part;
        part.kind = QStringLiteral("gui-extension");
        part.compatibility = {{QStringLiteral("swmmvisSdkApi"), sdk}, {QStringLiteral("qt"), qt}};
        openswmmvis::RegistryArtifact file;
        file.platform = host.platform;
        file.arch = host.arch;
        file.toolchain = toolchain;
        part.artifacts = {file};
        openswmmvis::RegistryComponent component;
        component.parts = {part};
        return RegistryFit::of(component, host).verdict;
    };
    const auto clang = QStringLiteral("appleclang-17-8");
    const auto qt = QStringLiteral("6.9.3");
    QCOMPARE(verdict(QStringLiteral("1.14"), qt, clang), Verdict::Fits);
    // An older SDK of the same major version and another Qt patch level load; the rest does not.
    QCOMPARE(verdict(QStringLiteral("1.9"), QStringLiteral("6.9.1"), clang), Verdict::Fits);
    QCOMPARE(verdict(QStringLiteral("1.15"), qt, clang), Verdict::OtherBuild);
    QCOMPARE(verdict(QStringLiteral("2.0"), qt, clang), Verdict::OtherBuild);
    QCOMPARE(verdict(QStringLiteral("1.14"), QStringLiteral("6.10.0"), clang), Verdict::OtherBuild);
    // Its toolchain is the SDK's compiler ABI, never the engine's toolchain.
    QCOMPARE(verdict(QStringLiteral("1.14"), qt, QStringLiteral("appleclang-21-8")), Verdict::OtherBuild);
    QCOMPARE(verdict(QStringLiteral("1.14"), qt, host.toolchain), Verdict::OtherBuild);
    host.sdkToolchain.clear();
    QCOMPARE(verdict(QStringLiteral("1.14"), qt, clang), Verdict::Unchecked);
}

void TestRegistry::fitSaysWhetherAListingHasAFileForAComputer()
{
    using openswmmvis::RegistryFit;
    using openswmmvis::RegistryHost;
    using Verdict = RegistryFit::Verdict;
    const auto catalog = RegistryCatalog::parse(altered([](QJsonObject &root) {
        // The coupling component says which engine interface it was built against.
        alterListing(root, 8, [](QJsonObject &listing) {
            alterManifest(listing, [](QJsonObject &manifest) {
                auto parts = manifest.value(QLatin1String("parts")).toArray();
                auto part = parts.at(0).toObject();
                part.insert(QLatin1String("compatibility"),
                            QJsonObject{{QStringLiteral("engineApi"), QStringLiteral("abc")},
                                        {QStringLiteral("level"), 3}});
                parts.replace(0, part);
                manifest.insert(QLatin1String("parts"), parts);
            });
        });
    }));
    QVERIFY(catalog.has_value());
    const auto verdict = [&](const char *id, const RegistryHost &host) {
        const auto *component = catalog->find(QLatin1String(id));
        return component ? RegistryFit::of(*component, host).verdict : Verdict::OtherSystem;
    };
    const RegistryHost mac{QStringLiteral("macos"), QStringLiteral("arm64"), {}};
    const RegistryHost intelMac{QStringLiteral("macos"), QStringLiteral("x86_64"), {}};
    const RegistryHost windows{QStringLiteral("windows"), QStringLiteral("x86_64"), {}};
    const RegistryHost armLinux{QStringLiteral("linux"), QStringLiteral("arm64"), {}};

    // Built into the engine: no file and no install step on any computer.
    QCOMPARE(verdict("org.hydrocouple.openswmm.builtin.input", mac), Verdict::NothingToInstall);
    QCOMPARE(verdict("org.hydrocouple.openswmm.builtin.input", windows), Verdict::NothingToInstall);
    // One file per system and processor.
    QCOMPARE(verdict("org.example.swmmvis.contours", mac), Verdict::Fits);
    QCOMPARE(verdict("org.example.swmmvis.contours", windows), Verdict::Fits);
    QCOMPARE(verdict("org.example.swmmvis.contours", intelMac), Verdict::OtherProcessor);
    QCOMPARE(verdict("org.example.swmmvis.contours", armLinux), Verdict::OtherProcessor);
    // A file for any system.
    QCOMPARE(verdict("org.example.skills.calibration", windows), Verdict::Fits);
    QCOMPARE(verdict("org.example.skills.calibration", armLinux), Verdict::Fits);
    // A file for one system only, with compatibility keys.
    QCOMPARE(verdict("org.example.coupling.river", windows), Verdict::OtherSystem);
    QCOMPARE(verdict("org.example.coupling.river", mac), Verdict::Unchecked);
    auto knows = mac;
    knows.compatibility = {{QStringLiteral("engineApi"), QStringLiteral("abc")},
                           {QStringLiteral("level"), QStringLiteral("3")}};
    QCOMPARE(verdict("org.example.coupling.river", knows), Verdict::Fits);
    knows.compatibility.insert(QStringLiteral("engineApi"), QStringLiteral("abd"));
    QCOMPARE(verdict("org.example.coupling.river", knows), Verdict::OtherBuild);
    knows.compatibility.remove(QStringLiteral("level"));
    QCOMPARE(verdict("org.example.coupling.river", knows), Verdict::OtherBuild);

    // Each verdict has words, and only the ones with a file for this computer offer one.
    const auto *river = catalog->find(QStringLiteral("org.example.coupling.river"));
    QVERIFY(RegistryFit::of(*river, windows).text.contains(QStringLiteral("Windows")));
    QVERIFY(!RegistryFit::of(*river, windows).offersAFile());
    QVERIFY(RegistryFit::of(*river, mac).offersAFile());
    QVERIFY(!RegistryFit::of(*catalog->find(QStringLiteral("org.hydrocouple.openswmm.builtin.input")), mac)
                 .offersAFile());

    // A compatibility value that is neither text nor a whole number is not a catalogue.
    QString why;
    QVERIFY(!RegistryCatalog::parse(altered([](QJsonObject &root) {
        alterListing(root, 8, [](QJsonObject &listing) {
            alterManifest(listing, [](QJsonObject &manifest) {
                auto parts = manifest.value(QLatin1String("parts")).toArray();
                auto part = parts.at(0).toObject();
                part.insert(QLatin1String("compatibility"), QJsonObject{{QStringLiteral("level"), 1.5}});
                parts.replace(0, part);
                manifest.insert(QLatin1String("parts"), parts);
            });
        });
    }), &why));
    QVERIFY2(why.contains(QStringLiteral("compatibility")), qPrintable(why));
}

void TestRegistry::modelShowsTheFitOfWhatIsNotInstalled()
{
    const auto catalog = RegistryCatalog::parse(fixture());
    QVERIFY(catalog.has_value());
    RegistryCatalogModel model;
    model.setCatalog(*catalog);
    model.setHost({QStringLiteral("windows"), QStringLiteral("x86_64"), {}});
    const auto status = [&](const char *id) {
        for (int row = 0; row < model.rowCount(); ++row)
            if (model.index(row, 0).data(RegistryCatalogModel::IdRole).toString() == QLatin1String(id))
                return model.index(row, RegistryCatalogModel::Status).data().toString();
        return QStringLiteral("not listed");
    };
    QCOMPARE(status("org.hydrocouple.openswmm.builtin.input"), QString());
    QCOMPARE(status("org.example.swmmvis.contours"), QStringLiteral("Fits this computer"));
    QCOMPARE(status("org.example.coupling.river"), QStringLiteral("No file for Windows"));
    QSignalSpy changed(&model, &RegistryCatalogModel::dataChanged);
    model.setHost({QStringLiteral("macos"), QStringLiteral("arm64"), {}});
    QCOMPARE(changed.size(), 1);
    QCOMPARE(status("org.example.coupling.river"), QStringLiteral("Fits this computer"));
    // What is installed says so, whatever the computer.
    model.setInstalledIds({QStringLiteral("org.example.coupling.river")});
    QCOMPARE(status("org.example.coupling.river"), QStringLiteral("Installed"));
}

void TestRegistry::revokedVersionsAreRead()
{
    const auto river = QStringLiteral("org.example.coupling.river");
    const QJsonObject good{{QStringLiteral("id"), river},
                           {QStringLiteral("version"), QStringLiteral("1.4.1")},
                           {QStringLiteral("date"), QStringLiteral("2026-12-27")},
                           {QStringLiteral("reason"), QStringLiteral("Wrong sign on the exchanged flow.")}};
    // An index from before revocations has no such list: nothing is revoked, and it is read.
    const auto before = RegistryCatalog::parse(fixture());
    QVERIFY(before.has_value());
    QVERIFY(before->revoked().isEmpty());

    const auto catalog = RegistryCatalog::parse(
        altered([&](QJsonObject &root) { root.insert(QLatin1String("revoked"), QJsonArray{good}); }));
    QVERIFY(catalog.has_value());
    QCOMPARE(catalog->revoked().size(), 1);
    const auto *found = catalog->revocation(river, QStringLiteral("1.4.1"));
    QVERIFY(found);
    QCOMPARE(found->date, QStringLiteral("2026-12-27"));
    QCOMPARE(found->reason, QStringLiteral("Wrong sign on the exchanged flow."));
    // Another version of the same component is not revoked by it.
    QVERIFY(!catalog->revocation(river, QStringLiteral("1.4.2")));

    // A list that cannot be read in full is not acted on in part: the catalogue is refused.
    auto noReason = good;
    noReason.remove(QStringLiteral("reason"));
    auto badId = good;
    badId.insert(QStringLiteral("id"), QStringLiteral("../river"));
    const QList<QJsonValue> unreadable{QJsonValue(QStringLiteral("none")), QJsonValue(QJsonObject{}),
                                       QJsonValue(QJsonArray{noReason}), QJsonValue(QJsonArray{badId}),
                                       QJsonValue(QJsonArray{good, QStringLiteral("and this")})};
    for (const auto &list : unreadable) {
        QString why;
        QVERIFY(!RegistryCatalog::parse(
                     altered([&](QJsonObject &root) { root.insert(QLatin1String("revoked"), list); }), &why)
                     .has_value());
        QVERIFY2(why.contains(QLatin1String("revoked")), qPrintable(why));
    }
}

void TestRegistry::listingsAddedSinceTheyWereSeenCountAsNew()
{
    const auto lake = QStringLiteral("org.example.coupling.lake");
    Case c(QStringLiteral("new_listings"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    QVERIFY(service.newListings().isEmpty()); // No catalogue yet.
    QVERIFY(service.checkNow());
    QVERIFY(finish(service));
    // The first catalogue: nothing was seen before it, so nothing is called new.
    QVERIFY(service.newListings().isEmpty());
    service.markListingsSeen();
    QVERIFY(service.newListings().isEmpty());

    // A later catalogue adds one listing.
    c.network.body = altered([&](QJsonObject &root) {
        root.insert(QLatin1String("sequence"), root.value(QLatin1String("sequence")).toInteger() + 1);
        auto listings = root.value(QLatin1String("components")).toArray();
        auto added = listings.at(8).toObject();
        added.insert(QLatin1String("id"), lake);
        auto manifest = added.value(QLatin1String("manifest")).toObject();
        manifest.insert(QLatin1String("id"), lake);
        added.insert(QLatin1String("manifest"), manifest);
        listings.append(added);
        root.insert(QLatin1String("components"), listings);
    });
    QVERIFY(service.checkNow());
    QVERIFY(finish(service));
    QCOMPARE(service.catalog().components().size(), 10);
    QCOMPARE(service.newListings(), QStringList{lake});
    // Once seen it is new no longer, also after a restart.
    service.markListingsSeen();
    QVERIFY(service.newListings().isEmpty());
    registrytest::KeylessService next(c.settings.get(), &c.network, c.cache);
    QVERIFY(next.newListings().isEmpty());
}

void TestRegistry::theBuiltInKeyIsTheRegistrys()
{
    const auto keys = RegistrySignature::builtInKeys();
    QCOMPARE(keys.size(), 1);
    QCOMPARE(keys.first().name, QStringLiteral("HydroCouple Registry"));
    // The identifier the registry publishes for keys/index-signing.pub.
    QCOMPARE(keys.first().id(),
             QStringLiteral("2b9ec7376fdc3d1059a880f49a872b04ec6f4d4bb9cc3ae1fe51a8d7f2372d60"));

    // The index and signature the registry published on 2026-12-27, kept as files. Only the
    // holder of the private key could have made a signature that holds here.
    const auto index = registrytest::published("index.json");
    const auto signature = registrytest::published("index.json.sig");
    QVERIFY(!index.isEmpty() && !signature.isEmpty());
    QString why, signedBy;
    QVERIFY2(RegistrySignature::verify(index, signature, keys, &why, &signedBy), qPrintable(why));
    QCOMPARE(signedBy, QStringLiteral("HydroCouple Registry"));

    // One byte of the index changed, and the same signature no longer holds.
    auto changed = index;
    changed[changed.size() / 2] = static_cast<char>(changed.at(changed.size() / 2) ^ 1);
    QVERIFY(!RegistrySignature::verify(changed, signature, keys, &why));
    // The tests' own key is not the registry's.
    QVERIFY(!RegistrySignature::verify(index, registrytest::signatureFileFor(index), keys, &why));
}

void TestRegistry::aCopyWithTheRegistrysKeyKeepsOnlyWhatTheRegistrySigned()
{
    // The service as SWMMVis makes it, with the key built in.
    Case c(QStringLiteral("built_in_key"));
    RegistryService service(c.settings.get(), &c.network, c.cache);
    QCOMPARE(service.trustedKeys().size(), 1);

    // An index with no signature, and one signed by another key, are not kept.
    QVERIFY(service.checkNow());
    QVERIFY(!finish(service));
    QVERIFY(!service.hasCatalog());
    c.serveSigned(fixture());
    QVERIFY(service.checkNow());
    QVERIFY(!finish(service));
    QVERIFY(!service.hasCatalog());
    QVERIFY(!QFile::exists(QDir(c.cache).filePath(QStringLiteral("index.json"))));

    // What the registry published is kept, verified, and named as the registry's.
    c.network.body = registrytest::published("index.json");
    c.network.signatureStatus = 200;
    c.network.signatureBody = registrytest::published("index.json.sig");
    QVERIFY(service.checkNow());
    QString message;
    QVERIFY2(finish(service, &message), qPrintable(message));
    QVERIFY(service.hasCatalog());
    QVERIFY(service.verified());
    QCOMPARE(service.signedBy(), QStringLiteral("HydroCouple Registry"));
    QCOMPARE(service.catalog().components().size(), 6);
    QVERIFY(service.catalog().revoked().isEmpty());

    // And it is still verified when SWMMVis starts again, from the kept copy alone.
    const auto requests = c.network.requests.size();
    RegistryService next(c.settings.get(), &c.network, c.cache);
    QVERIFY(next.hasCatalog() && next.verified());
    QCOMPARE(c.network.requests.size(), requests);
}

QTEST_MAIN(TestRegistry)
#include "test_registry.moc"
