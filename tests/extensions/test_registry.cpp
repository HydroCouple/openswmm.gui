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
                          QStringLiteral("verified"), QStringLiteral("community")}));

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
    QTest::newRow("unknown tier") << altered([&](QJsonObject &root) {
        alterListing(root, 0, [&](QJsonObject &listing) {
            listing.insert(key("tier"), QStringLiteral("endorsed"));
        });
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
    RegistryService service(c.settings.get(), &c.network, c.cache);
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
    RegistryService service(c.settings.get(), &c.network, c.cache);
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
    RegistryService service(c.settings.get(), &c.network, c.cache);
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
    RegistryService service(c.settings.get(), &c.network, c.cache);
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
    RegistryService service(c.settings.get(), &c.network, c.cache);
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
    RegistryService service(c.settings.get(), &c.network, c.cache);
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
    RegistryService service(c.settings.get(), &c.network, c.cache);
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
    RegistryService service(c.settings.get(), &c.network, c.cache);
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
    RegistryService service(c.settings.get(), &c.network, c.cache);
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
    RegistryService service(c.settings.get(), &c.network, c.cache);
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
        RegistryService service(c.settings.get(), &c.network, c.cache);
        QVERIFY(service.checkNow());
        QVERIFY(finish(service));
    }
    QCOMPARE(c.network.requests.size(), 1);
    // The next start of the application: the kept copy is there, and nothing is asked for.
    RegistryService next(c.settings.get(), &c.network, c.cache);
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
    RegistryService afterDamage(c.settings.get(), &c.network, c.cache);
    QVERIFY(!afterDamage.hasCatalog());
    QCOMPARE(c.network.requests.size(), 1);
}

void TestRegistry::anOrganizationsAddressIsUsed()
{
    Case c(QStringLiteral("own_address"));
    RegistryService service(c.settings.get(), &c.network, c.cache);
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

QTEST_MAIN(TestRegistry)
#include "test_registry.moc"
