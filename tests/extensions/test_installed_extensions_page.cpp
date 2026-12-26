/**
 * @file test_installed_extensions_page.cpp
 * @brief Preferences → Extensions → Installed: one row per GUI extension, choices pending until Apply.
 * @details Loads the conformance and failing fixture extensions through a private
 * ExtensionManager whose INI settings live under tests/verification for review. The page is a
 * view of the manager: it shows each record's state, keeps unchecked or checked boxes as pending
 * choices until apply(), and follows enable changes made elsewhere (Tools → Plugins…).
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "plugins/extensionmanager.h"
#include "plugins/guiextensionhost.h"
#include "ui/dialogs/installedextensionspage.h"
#include <QDir>
#include <QLabel>
#include <QMainWindow>
#include <QMdiArea>
#include <QSettings>
#include <QStandardPaths>
#include <QTest>
#include <QTreeWidget>

using namespace openswmmvis;
using namespace OpenSWMM::Sdk;

namespace
{
const QString kConformance = QStringLiteral("org.openswmm.conformance");
const QString kFailed = QStringLiteral("org.openswmm.failed");

/** @brief Find an extension's row by its id. @return Borrowed row, or null when absent. */
QTreeWidgetItem *rowOf(const QWidget &page, const QString &id)
{
    auto *list = page.findChild<QTreeWidget *>(QStringLiteral("installedExtensions"));
    if (!list)
        return nullptr;
    for (int i = 0; i < list->topLevelItemCount(); ++i)
        if (list->topLevelItem(i)->data(0, Qt::UserRole).toString() == id)
            return list->topLevelItem(i);
    return nullptr;
}
} // namespace

/** @brief The Installed page over a manager that loaded one good and one failing extension. */
class InstalledExtensionsPageTest : public QObject
{
    Q_OBJECT
    std::unique_ptr<QSettings> settings;
    QMainWindow window;
    QMdiArea *mdi = nullptr;
    std::unique_ptr<GuiExtensionHost> host(const QString &id)
    {
        ExtensionUiBridge bridge;
        bridge.addTab = [](const RibbonTabSpec &, const QHash<QString, QPointer<QAction>> &) {
            return true;
        };
        bridge.removeTab = [](const QString &) {};
        return std::make_unique<GuiExtensionHost>(id, ExtensionManager::buildManifest(), &window,
                                                  mdi, std::move(bridge), settings.get());
    }
    void startBothFixtures(ExtensionManager &manager, bool safeMode = false)
    {
        manager.addDirectory(SDK_CONFORMANCE_DIRECTORY);
        manager.addDirectory(SDK_FAILED_DIRECTORY);
        manager.start([this](const QString &id) { return host(id); }, safeMode);
    }
    QString enabledKey(const QString &id) const
    {
        return QStringLiteral("extensions/enabled/") + id;
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QDir().mkpath(SDK_VERIFICATION_DIRECTORY);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           QStringLiteral(SDK_VERIFICATION_DIRECTORY "/qt-settings"));
        mdi = new QMdiArea(&window);
        window.setCentralWidget(mdi);
    }
    void init()
    {
        settings = std::make_unique<QSettings>(
            QStringLiteral(SDK_VERIFICATION_DIRECTORY "/settings.ini"), QSettings::IniFormat);
        settings->clear();
    }

    /** @brief Every discovered extension gets a row: name, version, status, error as tooltip. */
    void listsEachExtensionWithItsState()
    {
        ExtensionManager manager(ExtensionManager::buildManifest(), settings.get());
        startBothFixtures(manager);
        InstalledExtensionsPage page(&manager);
        auto *list = page.findChild<QTreeWidget *>(QStringLiteral("installedExtensions"));
        QVERIFY(list);
        QCOMPARE(list->topLevelItemCount(), 2);
        auto *loaded = rowOf(page, kConformance);
        auto *failed = rowOf(page, kFailed);
        QVERIFY(loaded && failed);
        QCOMPARE(loaded->text(0), QStringLiteral("SDK conformance"));
        QCOMPARE(loaded->text(1), QStringLiteral("1.0.0"));
        QCOMPARE(loaded->text(3), QStringLiteral("Loaded"));
        QCOMPARE(loaded->checkState(0), Qt::Checked);
        QCOMPARE(failed->text(0), QStringLiteral("Failed initialization"));
        QCOMPARE(failed->text(3), QStringLiteral("Failed"));
        QVERIFY2(failed->toolTip(3).contains(QStringLiteral("Intentional initialization failure")),
                 qPrintable(failed->toolTip(3)));
        auto *note = page.findChild<QLabel *>(QStringLiteral("extensionsRestartNote"));
        QVERIFY(note);
        QVERIFY2(note->text().contains(QStringLiteral("restart"), Qt::CaseInsensitive),
                 qPrintable(note->text()));
        auto *safe = page.findChild<QLabel *>(QStringLiteral("extensionsSafeMode"));
        QVERIFY(safe);
        QVERIFY(!safe->isVisibleTo(&page));
    }

    /** @brief A changed box writes nothing until apply(); a page closed without it writes nothing. */
    void choicesWaitForApply()
    {
        ExtensionManager manager(ExtensionManager::buildManifest(), settings.get());
        startBothFixtures(manager);
        {
            InstalledExtensionsPage discarded(&manager);
            auto *row = rowOf(discarded, kFailed);
            QVERIFY(row);
            row->setCheckState(0, Qt::Unchecked);
        }
        QVERIFY(!settings->contains(enabledKey(kFailed)));

        InstalledExtensionsPage page(&manager);
        auto *row = rowOf(page, kConformance);
        QVERIFY(row);
        row->setCheckState(0, Qt::Unchecked);
        QVERIFY(!settings->contains(enabledKey(kConformance)));
        QCOMPARE(row->text(3), QStringLiteral("Loaded"));

        page.apply();
        QCOMPARE(settings->value(enabledKey(kConformance)).toBool(), false);
        QVERIFY(!settings->contains(enabledKey(kFailed)));
        row = rowOf(page, kConformance);
        QVERIFY(row);
        QCOMPARE(row->checkState(0), Qt::Unchecked);
        QVERIFY2(row->text(3).contains(QStringLiteral("restart to disable")),
                 qPrintable(row->text(3)));

        row->setCheckState(0, Qt::Checked);
        page.apply();
        QCOMPARE(settings->value(enabledKey(kConformance)).toBool(), true);
        row = rowOf(page, kConformance);
        QVERIFY(row);
        QCOMPARE(row->text(3), QStringLiteral("Loaded"));
    }

    /** @brief A change made in Tools → Plugins… shows at once; this page's pending choices stay. */
    void followsChangesMadeElsewhere()
    {
        ExtensionManager manager(ExtensionManager::buildManifest(), settings.get());
        startBothFixtures(manager);
        InstalledExtensionsPage page(&manager);
        auto *failed = rowOf(page, kFailed);
        QVERIFY(failed);
        failed->setCheckState(0, Qt::Unchecked);

        manager.setEnabled(kConformance, false); // what the Plugins dialog's checkbox does
        auto *row = rowOf(page, kConformance);
        QVERIFY(row);
        QCOMPARE(row->checkState(0), Qt::Unchecked);
        QVERIFY2(row->text(3).contains(QStringLiteral("restart to disable")),
                 qPrintable(row->text(3)));
        failed = rowOf(page, kFailed);
        QVERIFY(failed);
        QCOMPARE(failed->checkState(0), Qt::Unchecked);
        QVERIFY(!settings->contains(enabledKey(kFailed)));

        // Apply writes only this page's own choice; it does not put the other row back.
        page.apply();
        QCOMPARE(settings->value(enabledKey(kFailed)).toBool(), false);
        QCOMPARE(settings->value(enabledKey(kConformance)).toBool(), false);
    }

    /** @brief In safe mode the rows keep their configured choice and a line says why none loaded. */
    void safeModeSaysThisLaunchHasNoExtensions()
    {
        ExtensionManager manager(ExtensionManager::buildManifest(), settings.get());
        startBothFixtures(manager, true);
        InstalledExtensionsPage page(&manager);
        auto *safe = page.findChild<QLabel *>(QStringLiteral("extensionsSafeMode"));
        QVERIFY(safe);
        QVERIFY(safe->isVisibleTo(&page));
        auto *row = rowOf(page, kConformance);
        QVERIFY(row);
        QCOMPARE(row->checkState(0), Qt::Checked);
        QCOMPARE(row->text(3), QStringLiteral("Safe mode"));
    }
};

QTEST_MAIN(InstalledExtensionsPageTest)
#include "test_installed_extensions_page.moc"
