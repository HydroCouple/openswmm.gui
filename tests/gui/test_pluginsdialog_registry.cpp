/**
 * @file test_pluginsdialog_registry.cpp
 * @brief Tools → Plugins with the catalogue: what it asks, when it requests, what it shows.
 * @details The dialog is given a RegistryService over a stand-in network manager that counts
 * the requests it is given, so no test touches the network. Each case keeps its settings and
 * its copy of the catalogue under REGISTRY_OUTPUT_DIRECTORY, with pictures of the window.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "dialog_a11y_checks.h"
#include "plugins/componentstore.h"
#include "plugins/registrycatalogmodel.h"
#include "plugins/registryinstaller.h"
#include "plugins/registryservice.h"
#include "registrytestsupport.h"
#include "ui/dialogs/dialoglayoutwatcher.h"
#include "ui/dialogs/pluginsdialog.h"
#include "ui/dialogs/registryconsentdialog.h"
#include "ui/dialogs/registryinstalldialog.h"
#include "ziptestsupport.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTest>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QTreeView>
#include <QTreeWidget>

using openswmmvis::RegistryCatalogModel;
using openswmmvis::RegistryService;
using registrytest::Case;
using Choice = RegistryConsentDialog::Choice;

namespace
{
/** @brief Save a picture of a widget for review. */
void picture(QWidget *widget, const char *name)
{
    // Let a layout change that is still queued take effect before the picture.
    QTest::qWait(30);
    widget->grab().save(QDir(QStringLiteral(REGISTRY_OUTPUT_DIRECTORY)).filePath(QLatin1String(name)));
}

/** @brief The dialog's parts, by the names it gives them. */
struct Parts {
    explicit Parts(PluginsDialog &dialog)
        : tabs(dialog.findChild<QTabWidget *>(QStringLiteral("pluginsTabs"))),
          tree(dialog.findChild<QTreeWidget *>(QStringLiteral("pluginsTree"))),
          status(dialog.findChild<QLabel *>(QStringLiteral("pluginsBrowseStatus"))),
          empty(dialog.findChild<QLabel *>(QStringLiteral("pluginsBrowseEmpty"))),
          check(dialog.findChild<QPushButton *>(QStringLiteral("pluginsCheckNow"))),
          search(dialog.findChild<QLineEdit *>(QStringLiteral("pluginsBrowseSearch"))),
          tier(dialog.findChild<QComboBox *>(QStringLiteral("pluginsBrowseTier"))),
          host(dialog.findChild<QComboBox *>(QStringLiteral("pluginsBrowseHost"))),
          splitter(dialog.findChild<QSplitter *>(QStringLiteral("pluginsBrowseSplitter"))),
          view(dialog.findChild<QTreeView *>(QStringLiteral("pluginsBrowseView"))),
          detail(dialog.findChild<QTextBrowser *>(QStringLiteral("pluginsBrowseDetail"))),
          installNote(dialog.findChild<QLabel *>(QStringLiteral("pluginsInstallNote"))),
          install(dialog.findChild<QPushButton *>(QStringLiteral("pluginsInstall"))),
          remove(dialog.findChild<QPushButton *>(QStringLiteral("pluginsRemove")))
    {
    }
    bool complete() const
    {
        return tabs && tree && status && empty && check && search && tier && host && splitter &&
               view && detail && installNote && install && remove;
    }
    /** @brief The text of every row of the Installed tree, one line a row. */
    QString installedText() const
    {
        QStringList lines;
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            QStringList cells;
            for (int column = 0; column < tree->columnCount(); ++column)
                cells << (*it)->text(column);
            lines << cells.join(QLatin1Char('|'));
        }
        return lines.join(QLatin1Char('\n'));
    }
    /** @brief Select the listing with this identifier; false if the list does not show it. */
    bool select(const QString &id) const
    {
        for (int row = 0; row < view->model()->rowCount(); ++row) {
            const auto index = view->model()->index(row, 0);
            if (index.data(RegistryCatalogModel::IdRole).toString() == id) {
                view->setCurrentIndex(index);
                return true;
            }
        }
        return false;
    }
    /** @brief Every link target in the detail pane. */
    QStringList links() const
    {
        QStringList found;
        for (auto block = detail->document()->begin(); block.isValid(); block = block.next())
            for (auto it = block.begin(); !it.atEnd(); ++it)
                if (const auto href = it.fragment().charFormat().anchorHref(); !href.isEmpty())
                    found << href;
        found.removeDuplicates();
        return found;
    }
    /** @brief True if the detail pane holds a picture. */
    bool hasImage() const
    {
        for (auto block = detail->document()->begin(); block.isValid(); block = block.next())
            for (auto it = block.begin(); !it.atEnd(); ++it)
                if (it.fragment().charFormat().isImageFormat())
                    return true;
        return false;
    }
    QTabWidget *tabs;
    QTreeWidget *tree;
    QLabel *status;
    QLabel *empty;
    QPushButton *check;
    QLineEdit *search;
    QComboBox *tier;
    QComboBox *host;
    QSplitter *splitter;
    QTreeView *view;
    QTextBrowser *detail;
    QLabel *installNote;
    QPushButton *install;
    QPushButton *remove;
};

/** @brief Counts how often the first-use question is put, and answers it. */
struct Asker {
    int count = 0;
    Choice answer = Choice::NotNow;
    QString address;
    bool wasDefault = false;
    PluginsDialog::AskHandler handler()
    {
        return [this](const QString &indexUrl, bool isDefault, QWidget *) {
            ++count;
            address = indexUrl;
            wasDefault = isDefault;
            return answer;
        };
    }
};
}

class TestPluginsDialogRegistry : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void installedTabListsWhatCanLoad();
    void nothingIsRequestedBeforeTheAnswer();
    void checkDailyIsRememberedAndChecksOnOpening();
    void workOfflineNeitherAsksNorRequests();
    void theStatusLineSaysWhetherTheSignatureHolds();
    void browseListsFiltersAndDescribes();
    void listingTextIsShownAsText();
    void theQuestionSaysWhatIsSent();
    void installIsOffWithTheReasonUntilTheCatalogueIsChecked();
    void aSkillIsInstalledAndRemovedFromBrowse();
    void theUpdatesTabNamesWhatIsNewerAndWhatWasRevoked();
    void bothDialogsPassTheAccessibilityChecks();
};

void TestPluginsDialogRegistry::initTestCase()
{
    QVERIFY2(!registrytest::fixture().isEmpty(), REGISTRY_FIXTURE);
    QDir().mkpath(QStringLiteral(REGISTRY_OUTPUT_DIRECTORY));
    // Settings of this test only.
    QCoreApplication::setOrganizationName(QStringLiteral("openswmm-test"));
    QCoreApplication::setApplicationName(QStringLiteral("pluginsdialog-test"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral(REGISTRY_OUTPUT_DIRECTORY));
    QFile::remove(QDir(QStringLiteral(REGISTRY_OUTPUT_DIRECTORY))
                      .filePath(QStringLiteral("requests_seen.txt")));
}

void TestPluginsDialogRegistry::installedTabListsWhatCanLoad()
{
    Case c(QStringLiteral("dialog_installed"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    PluginsDialog dialog(&service, nullptr);
    const Parts p(dialog);
    QVERIFY(p.complete());
    QCOMPARE(p.tabs->count(), 3);
    QCOMPARE(p.tabs->tabText(0), QStringLiteral("Installed"));
    QCOMPARE(p.tabs->tabText(1), QStringLiteral("Browse"));
    QCOMPARE(p.tabs->tabText(2), QStringLiteral("Updates"));
    QCOMPARE(p.tabs->currentIndex(), 0);

    QCOMPARE(p.tree->columnCount(), 7);
    QStringList headers;
    for (int column = 0; column < p.tree->columnCount(); ++column)
        headers << p.tree->headerItem()->text(column);
    QCOMPARE(headers, (QStringList{QStringLiteral("Name"), QStringLiteral("Version"),
                                   QStringLiteral("From"), QStringLiteral("Vendor"),
                                   QStringLiteral("License"), QStringLiteral("Status"),
                                   QStringLiteral("Details")}));
    QStringList roots;
    for (int i = 0; i < p.tree->topLevelItemCount(); ++i)
        roots << p.tree->topLevelItem(i)->text(0);
    roots.sort();
    QCOMPARE(roots, (QStringList{QStringLiteral("Engine process components"),
                                 QStringLiteral("File formats"),
                                 QStringLiteral("SWMMVis extensions")}));

    // Every file format says where it came from.
    QTreeWidgetItem *formats = nullptr;
    for (int i = 0; i < p.tree->topLevelItemCount(); ++i)
        if (p.tree->topLevelItem(i)->text(0) == QLatin1String("File formats"))
            formats = p.tree->topLevelItem(i);
    QVERIFY(formats && formats->childCount() > 0);
    int listed = 0;
    for (int group = 0; group < formats->childCount(); ++group)
        for (int row = 0; row < formats->child(group)->childCount(); ++row, ++listed)
            QVERIFY2(!formats->child(group)->child(row)->text(2).isEmpty(),
                     qPrintable(formats->child(group)->child(row)->text(0)));
    QVERIFY(listed > 0);

    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    picture(&dialog, "plugins_installed.png");
    QTest::qWait(50);
    QCOMPARE(c.network.requests.size(), 0);
}

void TestPluginsDialogRegistry::nothingIsRequestedBeforeTheAnswer()
{
    Case c(QStringLiteral("dialog_ask"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    PluginsDialog dialog(&service, nullptr);
    Asker asker;
    dialog.setAskHandler(asker.handler());
    const Parts p(dialog);
    QVERIFY(p.complete());

    // Opening the window on its first tab asks nothing and requests nothing.
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QTest::qWait(50);
    QCOMPARE(asker.count, 0);
    QCOMPARE(c.network.requests.size(), 0);

    // Browse puts the question once. The answer here is Not now.
    p.tabs->setCurrentIndex(1);
    QCOMPARE(asker.count, 1);
    QCOMPARE(asker.address, RegistryService::defaultIndexUrl());
    QVERIFY(asker.wasDefault);
    QTest::qWait(50);
    QCOMPARE(c.network.requests.size(), 0);
    QVERIFY(service.asked());
    QCOMPARE(service.checkPolicy(), RegistryService::CheckPolicy::Ask);
    QVERIFY(!service.hasCatalog());
    QVERIFY(p.empty->isVisible());
    QVERIFY(!p.splitter->isVisible());
    QVERIFY(p.status->text().contains(QStringLiteral("has not been downloaded")));
    picture(&dialog, "plugins_browse_before_any_check.png");

    // It is not put again, on this tab or in another window.
    p.tabs->setCurrentIndex(0);
    p.tabs->setCurrentIndex(1);
    QCOMPARE(asker.count, 1);
    {
        PluginsDialog second(&service, nullptr);
        second.setAskHandler(asker.handler());
        second.show();
        QVERIFY(QTest::qWaitForWindowExposed(&second));
        second.findChild<QTabWidget *>(QStringLiteral("pluginsTabs"))->setCurrentIndex(1);
        QTest::qWait(50);
        QCOMPARE(asker.count, 1);
        QCOMPARE(c.network.requests.size(), 0);
    }

    // Check now is the user's own request: one request, and the list fills.
    QVERIFY(p.check->isEnabled());
    QSignalSpy finished(&service, &RegistryService::checkFinished);
    p.check->click();
    QVERIFY(!p.check->isEnabled());
    QVERIFY(finished.wait(2000));
    QCOMPARE(c.network.requests.size(), 1);
    QCOMPARE(asker.count, 1);
    QVERIFY(p.check->isEnabled());
    QCOMPARE(p.view->model()->rowCount(), 9);
    QVERIFY(p.splitter->isVisible());
    QVERIFY(!p.empty->isVisible());
    QVERIFY(p.status->text().contains(QStringLiteral("9 listing")));
    // The count is told once, and a copy with no key says the signature is not checked.
    QCOMPARE(p.status->text().count(QStringLiteral("9 listing")), 1);
    QVERIFY(p.status->text().contains(QStringLiteral("has no key")));
    QCOMPARE(service.checkPolicy(), RegistryService::CheckPolicy::Ask);
}

void TestPluginsDialogRegistry::theStatusLineSaysWhetherTheSignatureHolds()
{
    Case c(QStringLiteral("dialog_signed"));
    c.serveSigned(registrytest::fixture());
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    service.setTrustedKeys({registrytest::testKey().trusted(QStringLiteral("HydroCouple Registry"))});
    service.setAsked(true);
    PluginsDialog dialog(&service, nullptr);
    Parts p(dialog);
    QVERIFY(p.complete());
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    p.tabs->setCurrentIndex(1);
    QSignalSpy finished(&service, &RegistryService::checkFinished);
    p.check->click();
    QVERIFY(finished.wait(2000));
    QCOMPARE(p.view->model()->rowCount(), 9);
    QVERIFY2(p.status->text().contains(QStringLiteral("Its signature holds (HydroCouple Registry)")),
             qPrintable(p.status->text()));
    QVERIFY(!p.status->text().contains(QStringLiteral("has no key")));
    picture(&dialog, "plugins_browse_signed.png");

    // A catalogue changed after it was signed is not shown; the kept one stays, with the reason.
    auto changed = registrytest::fixture();
    changed.replace("Depth Contours", "Depth Contourz");
    c.network.body = changed;
    p.check->click();
    QVERIFY(finished.wait(2000));
    QCOMPARE(p.view->model()->rowCount(), 9);
    QVERIFY2(p.status->text().contains(QStringLiteral("do not belong together")),
             qPrintable(p.status->text()));
    QVERIFY(p.status->text().contains(QStringLiteral("Its signature holds")));
    QVERIFY(p.select(QStringLiteral("org.example.swmmvis.contours")));
    QVERIFY(p.detail->toPlainText().contains(QStringLiteral("Depth Contours (test listing)")));
    picture(&dialog, "plugins_browse_changed_catalogue_refused.png");
}

void TestPluginsDialogRegistry::checkDailyIsRememberedAndChecksOnOpening()
{
    Case c(QStringLiteral("dialog_daily"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    Asker asker;
    asker.answer = Choice::CheckDaily;
    {
        PluginsDialog dialog(&service, nullptr);
        dialog.setAskHandler(asker.handler());
        const Parts p(dialog);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QCOMPARE(c.network.requests.size(), 0);
        QSignalSpy finished(&service, &RegistryService::checkFinished);
        p.tabs->setCurrentIndex(1);
        QCOMPARE(asker.count, 1);
        QCOMPARE(service.checkPolicy(), RegistryService::CheckPolicy::Daily);
        QCOMPARE(c.settings->value(QStringLiteral("registry/check")).toString(),
                 QStringLiteral("daily"));
        QVERIFY(finished.wait(2000));
        QCOMPARE(c.network.requests.size(), 1);
        QCOMPARE(p.view->model()->rowCount(), 9);
    }
    {
        // Opened again the same day: the kept copy is shown and nothing is requested.
        PluginsDialog dialog(&service, nullptr);
        dialog.setAskHandler(asker.handler());
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QTest::qWait(50);
        QCOMPARE(c.network.requests.size(), 1);
        QCOMPARE(Parts(dialog).view->model()->rowCount(), 9);
    }
    {
        // Opened more than a day later: one request, with no question.
        c.settings->setValue(QStringLiteral("registry/lastChecked"),
                             QDateTime::currentDateTimeUtc().addSecs(-25 * 60 * 60));
        PluginsDialog dialog(&service, nullptr);
        dialog.setAskHandler(asker.handler());
        QSignalSpy finished(&service, &RegistryService::checkFinished);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        // The check may already have ended while the window was being shown.
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(c.network.requests.size(), 2);
        QCOMPARE(asker.count, 1);
    }
}

void TestPluginsDialogRegistry::workOfflineNeitherAsksNorRequests()
{
    Case c(QStringLiteral("dialog_offline"));
    c.settings->setValue(QStringLiteral("extensions/network/offline"), true);
    c.settings->setValue(QStringLiteral("registry/check"), QStringLiteral("daily"));
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    PluginsDialog dialog(&service, nullptr);
    Asker asker;
    asker.answer = Choice::CheckNow;
    dialog.setAskHandler(asker.handler());
    const Parts p(dialog);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    p.tabs->setCurrentIndex(1);
    QCOMPARE(asker.count, 0);
    QVERIFY(!p.check->isEnabled());
    QVERIFY(p.status->text().contains(QStringLiteral("Work offline")));
    p.check->click();
    QTest::qWait(50);
    QCOMPARE(asker.count, 0);
    QCOMPARE(c.network.requests.size(), 0);
    QVERIFY(!service.asked());
    picture(&dialog, "plugins_browse_work_offline.png");
}

void TestPluginsDialogRegistry::browseListsFiltersAndDescribes()
{
    Case c(QStringLiteral("dialog_browse"));
    c.keepFixture();
    c.settings->setValue(QStringLiteral("registry/asked"), true);
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    QVERIFY(service.hasCatalog());
    PluginsDialog dialog(&service, nullptr);
    const Parts p(dialog);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    p.tabs->setCurrentIndex(1);
    QCOMPARE(p.view->model()->rowCount(), 9);
    QVERIFY(p.view->currentIndex().isValid());
    QVERIFY(!p.detail->toPlainText().isEmpty());

    // The tier filter carries the catalogue's own labels, most checked first.
    QStringList tiers;
    for (int i = 0; i < p.tier->count(); ++i)
        tiers << p.tier->itemText(i);
    QCOMPARE(tiers, (QStringList{QStringLiteral("Any"), QStringLiteral("Built in"),
                                 QStringLiteral("Bundled"), QStringLiteral("Verified"),
                                 QStringLiteral("Community")}));
    p.tier->setCurrentIndex(p.tier->findData(QStringLiteral("community")));
    QCOMPARE(p.view->model()->rowCount(), 2);
    p.tier->setCurrentIndex(0);
    p.host->setCurrentIndex(p.host->findData(QStringLiteral("swmmvis")));
    QCOMPARE(p.view->model()->rowCount(), 2);
    p.host->setCurrentIndex(0);
    p.search->setText(QStringLiteral("hdf5"));
    QCOMPARE(p.view->model()->rowCount(), 1);
    p.search->setText(QStringLiteral("no-listing-has-this"));
    QCOMPARE(p.view->model()->rowCount(), 0);
    QVERIFY(p.empty->isVisible());
    QVERIFY(p.empty->text().contains(QStringLiteral("Nothing matches")));
    p.search->clear();
    QCOMPARE(p.view->model()->rowCount(), 9);
    QVERIFY(p.splitter->isVisible());

    // A listing with files: what it is, where it comes from, and each file's size and checksum.
    QVERIFY(p.select(QStringLiteral("org.example.swmmvis.contours")));
    const auto text = p.detail->toPlainText();
    for (const auto *expected : {"Depth Contours (test listing)", "org.example.swmmvis.contours",
                                 "Verified", "SWMMVis extension", "MIT", "2.1.0", "Example Author",
                                 "example/swmmvis-contours", "macos arm64", "windows x86_64",
                                 "linux x86_64"})
        QVERIFY2(text.contains(QLatin1String(expected)), expected);
    QVERIFY(text.contains(QStringLiteral("SHA-256 ") + QString(64, QLatin1Char('a'))));
    // Whether it has a file for the computer the test runs on, in the detail and in the list.
    QVERIFY(text.contains(QStringLiteral("This computer")));
    const auto fit = openswmmvis::RegistryFit::of(
        *service.catalog().find(QStringLiteral("org.example.swmmvis.contours")),
        openswmmvis::RegistryHost::current());
    QVERIFY(fit.verdict != openswmmvis::RegistryFit::Verdict::NothingToInstall);
    QVERIFY2(text.contains(fit.text), qPrintable(fit.text));
    QCOMPARE(p.view->currentIndex().siblingAtColumn(RegistryCatalogModel::Status).data().toString(),
             fit.text);
    QCOMPARE(p.links(), (QStringList{QStringLiteral("https://github.com/example/swmmvis-contours"),
                                     QStringLiteral("https://example.org/contours")}));
    picture(&dialog, "plugins_browse.png");

    // A built-in listing has nothing to install, and says so by leaving the note out.
    QVERIFY(p.select(QStringLiteral("org.hydrocouple.openswmm.builtin.input")));
    QVERIFY(p.detail->toPlainText().contains(QStringLiteral("Nothing to install")));
    QVERIFY(!p.install->isEnabled());
    QVERIFY(!p.remove->isVisible());

    // A part installed by pip names its package.
    QVERIFY(p.select(QStringLiteral("org.example.coupling.river")));
    QVERIFY(p.detail->toPlainText().contains(QStringLiteral("river-coupling==1.4.2")));
    QVERIFY(p.detail->toPlainText().contains(QStringLiteral("Engine, Composer, SWMMVis")));

    // Showing all of this requested nothing.
    QTest::qWait(50);
    QCOMPARE(c.network.requests.size(), 0);
}

void TestPluginsDialogRegistry::listingTextIsShownAsText()
{
    Case c(QStringLiteral("dialog_listing_text"));
    c.keepFixture();
    c.settings->setValue(QStringLiteral("registry/asked"), true);
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    PluginsDialog dialog(&service, nullptr);
    const Parts p(dialog);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    p.tabs->setCurrentIndex(1);
    QVERIFY(p.select(QStringLiteral("org.example.skills.calibration")));

    // The listing's markup arrives as the characters its author typed.
    const auto text = p.detail->toPlainText();
    QVERIFY(text.contains(QStringLiteral("Calibration helper <img src=x onerror=alert(1)>")));
    QVERIFY(text.contains(QStringLiteral("<script>alert(1)</script>")));
    QVERIFY(text.contains(QStringLiteral("<a href=\"javascript:alert(1)\">click</a>")));
    QVERIFY(text.contains(QStringLiteral("Someone <b>bold</b>")));
    QVERIFY(!p.hasImage());
    // Its only link is its repository: the http project page and the javascript citation
    // were not kept, and nothing in its text became a link.
    QCOMPARE(p.links(), QStringList{QStringLiteral("https://github.com/example/calibration-skill")});
    QVERIFY(!text.contains(QStringLiteral("Project page")));
    QVERIFY(!text.contains(QStringLiteral("How to cite")));
    // The note every Community listing carries.
    QVERIFY(text.contains(QStringLiteral("its code was not")));
    // The list shows the same characters.
    QCOMPARE(p.view->currentIndex().siblingAtColumn(RegistryCatalogModel::Name).data().toString(),
             QStringLiteral("Calibration helper <img src=x onerror=alert(1)>"));
    picture(&dialog, "plugins_browse_listing_text.png");
    QCOMPARE(c.network.requests.size(), 0);
}

void TestPluginsDialogRegistry::theQuestionSaysWhatIsSent()
{
    {
        RegistryConsentDialog dialog(RegistryService::defaultIndexUrl(), true);
        const auto *sent = dialog.findChild<QLabel *>(QStringLiteral("registryConsentWhatIsSent"));
        QVERIFY(sent);
        QCOMPARE(sent->textFormat(), Qt::PlainText);
        for (const auto *expected : {"registry.hydrocouple.org", "GitHub", "no account",
                                     "no identifier", "IP address", "its signature"})
            QVERIFY2(sent->text().contains(QLatin1String(expected)), expected);
        // Enter must not start a request: the default button is Not now.
        auto *notNow = dialog.findChild<QPushButton *>(QStringLiteral("registryConsentNotNow"));
        QVERIFY(notNow && notNow->isDefault());
        QCOMPARE(dialog.choice(), Choice::NotNow);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        picture(&dialog, "registry_consent.png");
        QTest::keyClick(&dialog, Qt::Key_Return);
        QCOMPARE(dialog.choice(), Choice::NotNow);
        QCOMPARE(dialog.result(), int(QDialog::Rejected));
    }
    {
        RegistryConsentDialog dialog(RegistryService::defaultIndexUrl(), true);
        dialog.findChild<QPushButton *>(QStringLiteral("registryConsentDaily"))->click();
        QCOMPARE(dialog.choice(), Choice::CheckDaily);
    }
    {
        RegistryConsentDialog dialog(RegistryService::defaultIndexUrl(), true);
        dialog.findChild<QPushButton *>(QStringLiteral("registryConsentNow"))->click();
        QCOMPARE(dialog.choice(), Choice::CheckNow);
    }
    {
        RegistryConsentDialog dialog(RegistryService::defaultIndexUrl(), true);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QTest::keyClick(&dialog, Qt::Key_Escape);
        QCOMPARE(dialog.choice(), Choice::NotNow);
    }
    {
        // An organization's own address is named, and GitHub is not.
        RegistryConsentDialog dialog(
            QStringLiteral("https://plugins.example-utility.org/hydrocouple/index.json"), false);
        const auto text =
            dialog.findChild<QLabel *>(QStringLiteral("registryConsentWhatIsSent"))->text();
        QVERIFY(text.contains(QStringLiteral("plugins.example-utility.org")));
        QVERIFY(!text.contains(QStringLiteral("GitHub")));
        QVERIFY(!text.contains(QStringLiteral("registry.hydrocouple.org")));
    }
}

void TestPluginsDialogRegistry::installIsOffWithTheReasonUntilTheCatalogueIsChecked()
{
    // A kept catalogue that no key vouches for is listed, and nothing is installed from it.
    Case c(QStringLiteral("dialog_install_unchecked"));
    c.keepFixture();
    c.settings->setValue(QStringLiteral("registry/asked"), true);
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    openswmmvis::ComponentStore store(QDir(c.folder).filePath(QStringLiteral("components")));
    PluginsDialog dialog(&service, nullptr, &store);
    const Parts p(dialog);
    QVERIFY(p.complete());
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    p.tabs->setCurrentIndex(1);
    QVERIFY(p.select(QStringLiteral("org.example.swmmvis.contours")));
    QVERIFY(p.install->isVisible());
    QVERIFY(!p.install->isEnabled());
    QVERIFY2(p.installNote->text().contains(QStringLiteral("no key")), qPrintable(p.installNote->text()));
    QCOMPARE(p.install->toolTip(), p.installNote->text());
    QVERIFY(!p.remove->isVisible());
    picture(&dialog, "plugins_browse_install_off.png");
    QCOMPARE(c.network.requests.size(), 0);
}

void TestPluginsDialogRegistry::aSkillIsInstalledAndRemovedFromBrowse()
{
    const auto id = QStringLiteral("org.example.skills.calibration");
    const auto skill = QStringLiteral("calibrate-model");
    Case c(QStringLiteral("dialog_install_skill"));

    // The fixture's skill listing, given a name and one file: an archive made here.
    const auto archive = ziptest::makeZip(
        {{skill.toUtf8() + "/", {}, false, 0040755},
         {skill.toUtf8() + "/SKILL.md",
          "---\nname: calibrate-model\ndescription: Calibrate a model.\n---\n# Calibrate\n"}});
    const auto address =
        QStringLiteral("https://github.com/example/calibration-skill/releases/download/v0.3.0/skill.zip");
    auto index = QJsonDocument::fromJson(registrytest::fixture()).object();
    auto components = index.value(QStringLiteral("components")).toArray();
    for (int i = 0; i < components.size(); ++i) {
        auto component = components.at(i).toObject();
        if (component.value(QStringLiteral("id")).toString() != id)
            continue;
        QCOMPARE(component.value(QStringLiteral("repository")).toString(),
                 QStringLiteral("https://github.com/example/calibration-skill"));
        auto manifest = component.value(QStringLiteral("manifest")).toObject();
        auto parts = manifest.value(QStringLiteral("parts")).toArray();
        auto part = parts.at(0).toObject();
        part.insert(QStringLiteral("skill"), skill);
        part.insert(QStringLiteral("artifacts"),
                    QJsonArray{QJsonObject{
                        {QStringLiteral("platform"), QStringLiteral("any")},
                        {QStringLiteral("url"), address},
                        {QStringLiteral("sha256"),
                         QString::fromLatin1(
                             QCryptographicHash::hash(archive, QCryptographicHash::Sha256).toHex())},
                        {QStringLiteral("size"), archive.size()}}});
        parts[0] = part;
        manifest.insert(QStringLiteral("parts"), parts);
        component.insert(QStringLiteral("manifest"), manifest);
        components[i] = component;
    }
    index.insert(QStringLiteral("components"), components);
    c.serveSigned(QJsonDocument(index).toJson());
    c.network.answers[address] = {200, archive, {}};

    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    service.setTrustedKeys({registrytest::testKey().trusted(QStringLiteral("HydroCouple Registry"))});
    service.setAsked(true);
    openswmmvis::ComponentStore store(QDir(c.folder).filePath(QStringLiteral("components")));
    PluginsDialog dialog(&service, nullptr, &store);
    const Parts p(dialog);
    QVERIFY(p.complete());
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    p.tabs->setCurrentIndex(1);
    QSignalSpy finished(&service, &RegistryService::checkFinished);
    p.check->click();
    QVERIFY(finished.wait(2000));
    QVERIFY(service.verified());
    QVERIFY(p.select(id));
    QVERIFY2(p.install->isEnabled(), qPrintable(p.installNote->text()));
    QVERIFY(!p.remove->isVisible());
    const auto requestsBefore = c.network.requests.size();

    // SWMMVis reopens a window on the page it was closed on; an earlier installation ended on 3.
    QSettings().setValue(QStringLiteral("Dialogs/RegistryInstallDialog/page/registryInstallPages"), 3);
    openswmmvis::ui::DialogLayoutWatcher watcher;
    qApp->installEventFilter(&watcher);

    // The installation window is modal: a timer works it, one page at a time.
    QStringList seen;
    bool confirmWasOffUntilTicked = false, nothingRequestedBeforeProceed = false;
    QTimer driver;
    driver.setInterval(20);
    connect(&driver, &QTimer::timeout, this, [&] {
        auto *window = qobject_cast<RegistryInstallDialog *>(QApplication::activeModalWidget());
        if (!window)
            return;
        auto *pages = window->findChild<QStackedWidget *>(QStringLiteral("registryInstallPages"));
        auto button = [&](const char *name) {
            return window->findChild<QPushButton *>(QLatin1String(name));
        };
        const auto page = pages->currentIndex();
        if (page == 0 && !seen.contains(QStringLiteral("before"))) {
            seen << QStringLiteral("before");
            nothingRequestedBeforeProceed = c.network.requests.size() == requestsBefore;
            picture(window, "install_1_before.png");
            // A failed check marks this test failed; the window is worked on regardless.
            swmmvis_test::assertDialogA11y(window);
            button("registryInstallProceed")->click();
        } else if (page == 2 && !seen.contains(QStringLiteral("consent"))) {
            seen << QStringLiteral("consent");
            auto *second = window->findChild<QCheckBox *>(QStringLiteral("registryInstallSecondAsk"));
            auto *confirm = button("registryInstallConfirm");
            confirmWasOffUntilTicked = second->isVisible() && !confirm->isEnabled();
            picture(window, "install_2_consent.png");
            second->setChecked(true);
            if (confirm->isEnabled())
                confirm->click();
        } else if (page == 3 && !seen.contains(QStringLiteral("outcome"))) {
            seen << QStringLiteral("outcome");
            picture(window, "install_3_outcome.png");
            button("registryInstallClose")->click();
        }
    });
    driver.start();
    p.install->click(); // Returns when the installation window closes.
    driver.stop();
    qApp->removeEventFilter(&watcher);

    QCOMPARE(seen, (QStringList{QStringLiteral("before"), QStringLiteral("consent"), QStringLiteral("outcome")}));
    QVERIFY(nothingRequestedBeforeProceed);
    QVERIFY(confirmWasOffUntilTicked);
    QCOMPARE(c.network.requests.size(), requestsBefore + 1);
    QVERIFY(store.isInstalled(id, QStringLiteral("0.3.0")));
    QVERIFY(QFileInfo::exists(
        QDir(store.folderFor(id, QStringLiteral("0.3.0"))).filePath(skill + QStringLiteral("/SKILL.md"))));

    // The window says so: in the list, beside the buttons and on the Installed tab.
    QVERIFY(p.select(id));
    QCOMPARE(p.view->currentIndex().siblingAtColumn(RegistryCatalogModel::Status).data().toString(),
             QStringLiteral("Installed"));
    QVERIFY2(p.installNote->text().contains(QStringLiteral("0.3.0 is installed")),
             qPrintable(p.installNote->text()));
    QVERIFY(!p.install->isEnabled());
    QVERIFY(p.remove->isVisible());
    QVERIFY2(p.installedText().contains(QStringLiteral("Installed from the catalogue")),
             qPrintable(p.installedText()));
    QVERIFY(p.installedText().contains(QStringLiteral("Catalogue, Community")));
    picture(&dialog, "plugins_browse_installed.png");

    // Remove asks first. Cancel keeps it; Remove deletes it.
    for (const bool agree : {false, true}) {
        QTimer::singleShot(50, this, [agree] {
            auto *question = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!question)
                return;
            for (auto *each : question->buttons())
                if ((question->buttonRole(each) == QMessageBox::DestructiveRole) == agree) {
                    each->click();
                    return;
                }
        });
        p.remove->click();
        QCOMPARE(store.isInstalled(id, QStringLiteral("0.3.0")), !agree);
    }
    QVERIFY(p.select(id));
    QVERIFY(!p.remove->isVisible());
    QVERIFY2(p.install->isEnabled(), qPrintable(p.installNote->text()));
    QVERIFY(!p.installedText().contains(QStringLiteral("Installed from the catalogue")));
    QVERIFY(QDir(store.incoming()).isEmpty());
}

void TestPluginsDialogRegistry::theUpdatesTabNamesWhatIsNewerAndWhatWasRevoked()
{
    const auto skill = QStringLiteral("org.example.skills.calibration");   // Listed at 0.3.0, Community.
    const auto extension = QStringLiteral("org.example.swmmvis.contours"); // Listed at 2.1.0, Verified.
    const auto reason = QStringLiteral("It crashes SWMMVis <b>when</b> a model has no outfall.");
    Case c(QStringLiteral("dialog_updates"));
    openswmmvis::ComponentStore store(QDir(c.folder).filePath(QStringLiteral("components")));
    // Two versions installed from an earlier catalogue, as their receipts say.
    const auto put = [&](const QString &id, const QString &version, const QString &kind) {
        openswmmvis::ComponentReceipt receipt;
        receipt.id = id;
        receipt.version = version;
        receipt.tier = QStringLiteral("verified");
        receipt.repository = QStringLiteral("https://github.com/example/") + id;
        receipt.kinds = QStringList{kind};
        receipt.indexSequence = 1;
        receipt.installedAt = QStringLiteral("2026-12-20T09:00:00Z");
        receipt.installedBy = QStringLiteral("a test");
        ziptest::writeFile(store.folderFor(id, version), openswmmvis::ComponentReceipt::fileName(),
                           receipt.toJson());
    };
    put(skill, QStringLiteral("0.2.9"), QStringLiteral("agent-skill"));
    put(extension, QStringLiteral("2.1.0"), QStringLiteral("gui-extension"));

    // Today's catalogue revokes the installed version of the extension.
    auto index = QJsonDocument::fromJson(registrytest::fixture()).object();
    index.insert(QStringLiteral("revoked"),
                 QJsonArray{QJsonObject{{QStringLiteral("id"), extension},
                                        {QStringLiteral("version"), QStringLiteral("2.1.0")},
                                        {QStringLiteral("date"), QStringLiteral("2026-12-28")},
                                        {QStringLiteral("reason"), reason}}});
    c.serveSigned(QJsonDocument(index).toJson());
    // All but two of its listings were there when the window was last closed.
    QStringList seen;
    for (const auto &value : index.value(QStringLiteral("components")).toArray())
        seen << value.toObject().value(QStringLiteral("id")).toString();
    seen.removeLast();
    seen.removeLast();
    c.settings->setValue(QStringLiteral("registry/seenListings"), seen);

    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    service.setTrustedKeys({registrytest::testKey().trusted(QStringLiteral("HydroCouple Registry"))});
    service.setAsked(true);
    PluginsDialog dialog(&service, nullptr, &store);
    const Parts p(dialog);
    QVERIFY(p.complete());
    auto *updates = dialog.findChild<QTreeWidget *>(QStringLiteral("pluginsUpdates"));
    auto *note = dialog.findChild<QLabel *>(QStringLiteral("pluginsUpdatesNote"));
    auto *review = dialog.findChild<QPushButton *>(QStringLiteral("pluginsReviewUpdate"));
    auto *erase = dialog.findChild<QPushButton *>(QStringLiteral("pluginsDeleteRevoked"));
    auto *detail = dialog.findChild<QLabel *>(QStringLiteral("pluginsUpdatesDetail"));
    QVERIFY(updates && note && review && erase && detail);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    // Without a catalogue there is nothing to compare with, and nothing is switched off.
    QCOMPARE(p.tabs->count(), 3);
    QCOMPARE(p.tabs->tabText(2), QStringLiteral("Updates"));
    QCOMPARE(updates->topLevelItemCount(), 0);
    QVERIFY(!review->isEnabled() && !erase->isEnabled());
    QVERIFY(store.isInstalled(extension, QStringLiteral("2.1.0")));

    p.tabs->setCurrentIndex(1);
    QSignalSpy finished(&service, &RegistryService::checkFinished);
    p.check->click();
    QVERIFY(finished.wait(2000));
    QVERIFY(service.verified());

    // The revoked version is out of use at once, and its files are kept aside.
    QVERIFY(!store.isInstalled(extension, QStringLiteral("2.1.0")));
    QCOMPARE(store.revoked().size(), 1);
    QVERIFY(store.isInstalled(skill, QStringLiteral("0.2.9"))); // Nothing is updated by itself.
    QCOMPARE(p.tabs->tabText(2), QStringLiteral("Updates (2)"));
    QVERIFY2(p.status->text().contains(QStringLiteral("2 new, 1 to update, 1 revoked.")),
             qPrintable(p.status->text()));
    QVERIFY(p.select(skill));
    QCOMPARE(p.view->currentIndex().siblingAtColumn(RegistryCatalogModel::Status).data().toString(),
             QStringLiteral("Update listed"));
    QCOMPARE(p.install->text(), QStringLiteral("Update…"));
    QVERIFY2(p.installNote->text().contains(QStringLiteral("0.2.9 is installed; the catalogue lists 0.3.0")),
             qPrintable(p.installNote->text()));

    p.tabs->setCurrentIndex(2);
    QCOMPARE(updates->topLevelItemCount(), 2);
    QTreeWidgetItem *newer = nullptr, *revoked = nullptr;
    for (int row = 0; row < updates->topLevelItemCount(); ++row) {
        auto *item = updates->topLevelItem(row);
        (item->text(2).isEmpty() ? revoked : newer) = item;
    }
    QVERIFY(newer && revoked);
    QCOMPARE(newer->text(1), QStringLiteral("0.2.9"));
    QCOMPARE(newer->text(2), QStringLiteral("0.3.0"));
    QVERIFY2(newer->text(3).contains(QStringLiteral("0.2.9 installed, 0.3.0 listed.")), qPrintable(newer->text(3)));
    // A tier belongs to one version: the newer one was not checked as far.
    QVERIFY2(newer->text(3).contains(QStringLiteral("was Verified; the listed one is Community")),
             qPrintable(newer->text(3)));
    QCOMPARE(revoked->text(0), QStringLiteral("Depth Contours (test listing)"));
    QCOMPARE(revoked->text(1), QStringLiteral("2.1.0"));
    // Named with the day and the reason, and the reason is shown as the text it is.
    QVERIFY2(revoked->text(3).contains(QStringLiteral("2026-12-28")) && revoked->text(3).contains(reason),
             qPrintable(revoked->text(3)));
    updates->setCurrentItem(newer);
    QVERIFY(review->isEnabled() && !erase->isEnabled());
    updates->setCurrentItem(revoked);
    QVERIFY(!review->isEnabled() && erase->isEnabled());
    // The whole reason is readable under the list, however narrow the column.
    QVERIFY(detail->isVisible());
    QVERIFY2(detail->text().contains(reason) && detail->wordWrap() && detail->textFormat() == Qt::PlainText,
             qPrintable(detail->text()));
    picture(&dialog, "plugins_updates.png");
    swmmvis_test::assertDialogA11y(&dialog);

    // Deleting its files leaves the update, and the tab counts one.
    erase->click();
    QVERIFY(store.revoked().isEmpty());
    QCOMPARE(updates->topLevelItemCount(), 1);
    QCOMPARE(p.tabs->tabText(2), QStringLiteral("Updates (1)"));
    QVERIFY2(note->text().contains(QStringLiteral("No installed version has been revoked")),
             qPrintable(note->text()));

    // Closing the window marks the listings as seen: none is new the next time.
    QCOMPARE(service.newListings().size(), 2);
    dialog.reject();
    QVERIFY(service.newListings().isEmpty());
}

void TestPluginsDialogRegistry::bothDialogsPassTheAccessibilityChecks()
{
    Case c(QStringLiteral("dialog_a11y"));
    c.keepFixture();
    registrytest::KeylessService service(c.settings.get(), &c.network, c.cache);
    PluginsDialog plugins(&service, nullptr);
    swmmvis_test::assertDialogA11y(&plugins);
    RegistryConsentDialog consent(RegistryService::defaultIndexUrl(), true);
    swmmvis_test::assertDialogA11y(&consent);
    QCOMPARE(c.network.requests.size(), 0);
}

QTEST_MAIN(TestPluginsDialogRegistry)
#include "test_pluginsdialog_registry.moc"
