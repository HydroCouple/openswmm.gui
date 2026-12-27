/**
 * @file      pluginsdialog.cpp
 * @brief     Tools → Plugins.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/pluginsdialog.h"

#include "plugins/componentstore.h"
#include "plugins/filefilterregistry.h"
#include "plugins/extensionmanager.h"
#include "plugins/registrycatalogmodel.h"
#include "plugins/registryinstaller.h"
#include "plugins/registryservice.h"
#include "ui/dialogs/registryinstalldialog.h"
#include <openswmm/engine/openswmm_process_components.h>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLocale>
#include <QStandardPaths>
#include <QSignalBlocker>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>
#include <QSplitter>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTreeView>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QUrl>
#include <QVBoxLayout>

namespace
{
// Columns of the Installed tree.
enum InstalledColumn { ColName, ColVersion, ColFrom, ColVendor, ColLicense, ColStatus, ColDetails };

/** @brief Where an extension's library was found, in words. */
QString extensionSource(const QString &libraryPath)
{
    const QString folder = QFileInfo(libraryPath).canonicalPath();
    const QString bundled =
        QDir(QDir(QCoreApplication::applicationDirPath()).filePath("plugins/gui")).canonicalPath();
    const QString own =
        QDir(QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
                 .filePath("plugins"))
            .canonicalPath();
    if (!bundled.isEmpty() && folder.startsWith(bundled))
        return PluginsDialog::tr("Bundled with SWMMVis");
    if (!own.isEmpty() && folder.startsWith(own))
        return PluginsDialog::tr("Your plugin folder");
    return QDir::toNativeSeparators(folder);
}

/** @brief A table row for the detail pane; the value is already safe HTML. */
QString detailRow(const QString &name, const QString &valueHtml)
{
    if (valueHtml.isEmpty())
        return {};
    return QStringLiteral("<tr><td style=\"padding:2px 14px 2px 0\">%1</td><td>%2</td></tr>")
        .arg(name.toHtmlEscaped(), valueHtml);
}

/** @brief A link, made only from an HTTPS address; anything else is shown as text. */
QString linkHtml(const QString &address, const QString &text)
{
    if (!address.startsWith(QLatin1String("https://")))
        return text.toHtmlEscaped();
    return QStringLiteral("<a href=\"%1\">%2</a>")
        .arg(QString::fromLatin1(QUrl(address).toEncoded()).toHtmlEscaped(), text.toHtmlEscaped());
}
}

PluginsDialog::PluginsDialog(QWidget *parent)
    : PluginsDialog(openswmmvis::RegistryService::instance(), parent)
{
}

PluginsDialog::PluginsDialog(openswmmvis::RegistryService *service, QWidget *parent,
                             openswmmvis::ComponentStore *store)
    : QDialog(parent), m_service(service),
      m_store(store ? store : openswmmvis::ComponentStore::instance()),
      m_ask(&RegistryConsentDialog::ask)
{
    // The same network object and settings as the catalogue check, so Work offline and the
    // request rules hold for a download as they do for the catalogue.
    m_installer = new openswmmvis::RegistryInstaller(m_service, m_store, m_service->network(),
                                                     m_service->settings(), this);
    m_installer->setLibraryCheck([](const QString &path) {
        return openswmmvis::ExtensionManager::instance()->installProblem(path);
    });
    setWindowTitle(tr("Plugins"));
    // Iteration 2 (D3) — naming wires the app-wide layout persistence.
    setObjectName(QStringLiteral("PluginsDialog"));
    resize(1000, 600);
    buildUi();
    populate();
    refreshBrowse();

    connect(openswmmvis::FileFilterRegistry::instance(),
            &openswmmvis::FileFilterRegistry::entriesChanged, this, &PluginsDialog::populate);
    connect(openswmmvis::ExtensionManager::instance(), &openswmmvis::ExtensionManager::changed,
            this, &PluginsDialog::populate);
    // Queued: setEnabled rescans, and the rescan's changed rebuilds this tree, which would
    // delete the item whose setData is still emitting this signal.
    connect(m_tree, &QTreeWidget::itemChanged, this, [](QTreeWidgetItem *item, int column) {
        const auto id = item->data(0, Qt::UserRole).toString();
        if (column != 0 || id.isEmpty())
            return;
        const bool enabled = item->checkState(0) == Qt::Checked;
        auto *manager = openswmmvis::ExtensionManager::instance();
        QMetaObject::invokeMethod(
            manager, [manager, id, enabled] { manager->setEnabled(id, enabled); },
            Qt::QueuedConnection);
    });

    using openswmmvis::RegistryService;
    connect(m_service, &RegistryService::catalogChanged, this, [this] {
        m_catalogModel->setCatalog(m_service->catalog());
        // A version the new catalogue revokes goes out of use now, not at the next start.
        if (!openswmmvis::RegistryInstaller::applyRevocations(m_service, m_store).isEmpty())
            openswmmvis::ExtensionManager::instance()->rescan();
        populate();
        refreshBrowse();
    });
    connect(m_service, &RegistryService::settingsChanged, this, &PluginsDialog::refreshBrowse);
    connect(m_service, &RegistryService::checkStarted, this, [this] {
        m_checkMessage.clear();
        refreshBrowse();
    });
    connect(m_service, &RegistryService::checkFinished, this,
            [this](bool ok, const QString &message) {
                // A check that kept a catalogue is already told by the line about it.
                m_checkMessage = ok ? QString() : message;
                refreshBrowse();
            });
}

void PluginsDialog::buildUi()
{
    auto *outer = new QVBoxLayout(this);

    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("pluginsTabs"));
    m_tabs->addTab(buildInstalledTab(), tr("Installed"));
    m_tabs->addTab(buildBrowseTab(), tr("Browse"));
    m_tabs->addTab(buildUpdatesTab(), tr("Updates"));
    outer->addWidget(m_tabs, 1);

    auto *bb = new QDialogButtonBox(QDialogButtonBox::Close, this);
    outer->addWidget(bb);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_tabs, &QTabWidget::currentChanged, this, &PluginsDialog::onTabChanged);
}

QWidget *PluginsDialog::buildInstalledTab()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);

    auto *header = new QLabel(tr("What this copy of SWMMVis and its engine can load now. The tick "
                                 "decides whether a SWMMVis extension loads at the next start. "
                                 "Start with --no-extensions or hold Shift at launch for safe mode."),
                              page);
    header->setWordWrap(true);
    layout->addWidget(header);

    m_tree = new QTreeWidget(page);
    m_tree->setObjectName("pluginsTree");
    m_tree->setColumnCount(7);
    m_tree->setHeaderLabels({tr("Name"), tr("Version"), tr("From"), tr("Vendor"), tr("License"),
                             tr("Status"), tr("Details")});
    m_tree->setRootIsDecorated(true);
    m_tree->header()->setStretchLastSection(true);
    m_tree->setSortingEnabled(true);
    m_tree->setAlternatingRowColors(true);
    m_tree->setColumnWidth(ColName, 240);
    m_tree->setColumnWidth(ColVersion, 60);
    m_tree->setColumnWidth(ColFrom, 160);
    m_tree->setColumnWidth(ColVendor, 90);
    m_tree->setColumnWidth(ColLicense, 110);
    m_tree->setColumnWidth(ColStatus, 100);
    layout->addWidget(m_tree, 1);

    auto *row = new QHBoxLayout;
    auto *rescan = new QPushButton(tr("Rescan"), page);
    auto *add = new QPushButton(tr("Add directory…"), page);
    auto *folder = new QPushButton(tr("Open plugin folder"), page);
    for (auto *button : {rescan, add, folder}) {
        button->setAutoDefault(false);
        row->addWidget(button);
    }
    row->addStretch();
    layout->addLayout(row);

    connect(rescan, &QPushButton::clicked, this, &PluginsDialog::onRescan);
    connect(add, &QPushButton::clicked, this, [this]() {
        const auto path = QFileDialog::getExistingDirectory(this, tr("GUI extension directory"));
        if (!path.isEmpty())
            openswmmvis::ExtensionManager::instance()->addDirectory(path);
    });
    connect(folder, &QPushButton::clicked, this, []() {
        const auto path = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
            .filePath("plugins");
        QDir().mkpath(path);
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    });
    return page;
}

QWidget *PluginsDialog::buildBrowseTab()
{
    using openswmmvis::RegistryCatalog;
    using openswmmvis::RegistryCatalogModel;

    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);

    auto *top = new QHBoxLayout;
    m_browseStatus = new QLabel(page);
    m_browseStatus->setObjectName(QStringLiteral("pluginsBrowseStatus"));
    // The status can quote a message built from a downloaded file.
    m_browseStatus->setTextFormat(Qt::PlainText);
    m_browseStatus->setWordWrap(true);
    top->addWidget(m_browseStatus, 1);
    m_checkNow = new QPushButton(tr("Check now"), page);
    m_checkNow->setObjectName(QStringLiteral("pluginsCheckNow"));
    m_checkNow->setAutoDefault(false);
    top->addWidget(m_checkNow);
    layout->addLayout(top);

    auto *filters = new QHBoxLayout;
    m_search = new QLineEdit(page);
    m_search->setObjectName(QStringLiteral("pluginsBrowseSearch"));
    m_search->setPlaceholderText(tr("Find by name, identifier or keyword"));
    m_search->setClearButtonEnabled(true);
    filters->addWidget(m_search, 1);
    auto *tierLabel = new QLabel(tr("Checked how far"), page);
    m_tierFilter = new QComboBox(page);
    m_tierFilter->setObjectName(QStringLiteral("pluginsBrowseTier"));
    tierLabel->setBuddy(m_tierFilter);
    filters->addWidget(tierLabel);
    filters->addWidget(m_tierFilter);
    auto *hostLabel = new QLabel(tr("Attaches to"), page);
    m_hostFilter = new QComboBox(page);
    m_hostFilter->setObjectName(QStringLiteral("pluginsBrowseHost"));
    hostLabel->setBuddy(m_hostFilter);
    m_hostFilter->addItem(tr("Anything"), QString());
    for (const auto &host : RegistryCatalogModel::hosts())
        m_hostFilter->addItem(RegistryCatalogModel::hostLabel(host), host);
    filters->addWidget(hostLabel);
    filters->addWidget(m_hostFilter);
    layout->addLayout(filters);

    m_catalogModel = new RegistryCatalogModel(this);
    m_catalogModel->setCatalog(m_service->catalog());
    m_filterModel = new openswmmvis::RegistryFilterModel(this);
    m_filterModel->setSourceModel(m_catalogModel);

    m_browseSplitter = new QSplitter(Qt::Horizontal, page);
    m_browseSplitter->setObjectName(QStringLiteral("pluginsBrowseSplitter"));
    m_browseView = new QTreeView(m_browseSplitter);
    m_browseView->setObjectName(QStringLiteral("pluginsBrowseView"));
    m_browseView->setModel(m_filterModel);
    m_browseView->setRootIsDecorated(false);
    m_browseView->setUniformRowHeights(true);
    m_browseView->setAlternatingRowColors(true);
    m_browseView->setSortingEnabled(true);
    m_browseView->sortByColumn(RegistryCatalogModel::Name, Qt::AscendingOrder);
    m_browseView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_browseView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    // License and author are in the detail pane; the list keeps to what tells listings apart.
    m_browseView->setColumnHidden(RegistryCatalogModel::License, true);
    m_browseView->setColumnHidden(RegistryCatalogModel::Author, true);
    // The name takes the room the other columns leave, so the list needs no sideways scroll.
    m_browseView->header()->setStretchLastSection(false);
    m_browseView->header()->setSectionResizeMode(RegistryCatalogModel::Name, QHeaderView::Stretch);
    m_browseView->setColumnWidth(RegistryCatalogModel::Kind, 140);
    m_browseView->setColumnWidth(RegistryCatalogModel::Tier, 110);
    m_browseView->setColumnWidth(RegistryCatalogModel::Version, 60);
    m_browseView->setColumnWidth(RegistryCatalogModel::Status, 70);
    m_detail = new QTextBrowser(m_browseSplitter);
    m_detail->setObjectName(QStringLiteral("pluginsBrowseDetail"));
    // Links open in the web browser, only on a click, and only if they are secure addresses.
    m_detail->setOpenLinks(false);
    connect(m_detail, &QTextBrowser::anchorClicked, this, [](const QUrl &url) {
        if (url.scheme() == QLatin1String("https"))
            QDesktopServices::openUrl(url);
    });
    m_browseSplitter->setStretchFactor(0, 3);
    m_browseSplitter->setStretchFactor(1, 2);
    layout->addWidget(m_browseSplitter, 1);

    m_browseEmpty = new QLabel(page);
    m_browseEmpty->setObjectName(QStringLiteral("pluginsBrowseEmpty"));
    m_browseEmpty->setAlignment(Qt::AlignCenter);
    m_browseEmpty->setWordWrap(true);
    layout->addWidget(m_browseEmpty, 1);

    auto *footer = new QLabel(tr("Listed is not endorsed: a listing says who publishes a plugin and "
                                 "how far it was checked. Change how often the catalogue is "
                                 "checked, or point to your own copy, in Preferences, Network."),
                              page);
    footer->setWordWrap(true);

    // Under the list and the detail pane: what can be done with the selected listing.
    auto *installRow = new QHBoxLayout;
    m_installNote = new QLabel(page);
    m_installNote->setObjectName(QStringLiteral("pluginsInstallNote"));
    m_installNote->setTextFormat(Qt::PlainText);
    m_installNote->setWordWrap(true);
    installRow->addWidget(m_installNote, 1);
    m_remove = new QPushButton(tr("Remove"), page);
    m_remove->setObjectName(QStringLiteral("pluginsRemove"));
    m_remove->setAutoDefault(false);
    installRow->addWidget(m_remove);
    m_install = new QPushButton(tr("Install…"), page);
    m_install->setObjectName(QStringLiteral("pluginsInstall"));
    m_install->setAutoDefault(false);
    installRow->addWidget(m_install);
    layout->addLayout(installRow);
    layout->addWidget(footer);

    connect(m_install, &QPushButton::clicked, this, &PluginsDialog::onInstall);
    connect(m_remove, &QPushButton::clicked, this, &PluginsDialog::onRemove);
    connect(m_checkNow, &QPushButton::clicked, this, &PluginsDialog::onCheckNow);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_filterModel->setSearchText(text);
        refreshBrowse();
    });
    connect(m_tierFilter, &QComboBox::currentIndexChanged, this, [this] {
        m_filterModel->setTier(m_tierFilter->currentData().toString());
        refreshBrowse();
    });
    connect(m_hostFilter, &QComboBox::currentIndexChanged, this, [this] {
        m_filterModel->setHost(m_hostFilter->currentData().toString());
        refreshBrowse();
    });
    connect(m_browseView->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            &PluginsDialog::showDetail);
    return page;
}

QWidget *PluginsDialog::buildUpdatesTab()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    auto *intro = new QLabel(tr("Updates are never installed by themselves. Each one goes through the "
                                "same checks as a first install."),
                             page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    m_updates = new QTreeWidget(page);
    m_updates->setObjectName(QStringLiteral("pluginsUpdates"));
    m_updates->setAccessibleName(tr("Updates and revoked versions"));
    m_updates->setHeaderLabels({tr("Name"), tr("Installed"), tr("Listed"), tr("What happened")});
    m_updates->setRootIsDecorated(false);
    m_updates->setAlternatingRowColors(true);
    m_updates->setWordWrap(true);
    m_updates->header()->setStretchLastSection(true);
    layout->addWidget(m_updates, 1);

    m_updatesDetail = new QLabel(page);
    m_updatesDetail->setObjectName(QStringLiteral("pluginsUpdatesDetail"));
    m_updatesDetail->setTextFormat(Qt::PlainText);
    m_updatesDetail->setWordWrap(true);
    m_updatesDetail->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_updatesDetail);

    auto *row = new QHBoxLayout;
    m_updatesNote = new QLabel(page);
    m_updatesNote->setObjectName(QStringLiteral("pluginsUpdatesNote"));
    m_updatesNote->setTextFormat(Qt::PlainText);
    m_updatesNote->setWordWrap(true);
    row->addWidget(m_updatesNote, 1);
    m_deleteRevoked = new QPushButton(tr("Delete its files"), page);
    m_deleteRevoked->setObjectName(QStringLiteral("pluginsDeleteRevoked"));
    m_deleteRevoked->setAutoDefault(false);
    row->addWidget(m_deleteRevoked);
    m_reviewUpdate = new QPushButton(tr("Review update…"), page);
    m_reviewUpdate->setObjectName(QStringLiteral("pluginsReviewUpdate"));
    m_reviewUpdate->setAutoDefault(false);
    row->addWidget(m_reviewUpdate);
    layout->addLayout(row);

    connect(m_reviewUpdate, &QPushButton::clicked, this, &PluginsDialog::onReviewUpdate);
    connect(m_deleteRevoked, &QPushButton::clicked, this, &PluginsDialog::onDeleteRevoked);
    connect(m_updates, &QTreeWidget::currentItemChanged, this, [this] {
        const auto *item = m_updates->currentItem();
        const bool revoked = item && item->data(0, Qt::UserRole + 1).toBool();
        m_reviewUpdate->setEnabled(item && !revoked);
        m_deleteRevoked->setEnabled(revoked);
        m_updatesDetail->setText(item ? item->text(3) : QString());
        m_updatesDetail->setVisible(item != nullptr);
    });
    return page;
}

void PluginsDialog::refreshUpdates()
{
    const auto &catalog = m_service->catalog();
    m_updates->clear();
    QSet<QString> updatable;
    for (const auto &receipt : m_store->active()) {
        const auto *listing = catalog.find(receipt.id);
        if (!listing || listing->version == receipt.version)
            continue;
        updatable.insert(receipt.id);
        QString what = tr("%1 installed, %2 listed.").arg(receipt.version, listing->version);
        // A tier belongs to one checked version, so a newer one may stand lower.
        if (listing->tier != receipt.tier)
            what += QLatin1Char(' ') + tr("The installed version was %1; the listed one is %2.")
                                           .arg(catalog.label(QStringLiteral("tiers"), receipt.tier),
                                                catalog.label(QStringLiteral("tiers"), listing->tier));
        auto *item = new QTreeWidgetItem(m_updates, {listing->caption, receipt.version, listing->version, what});
        item->setData(0, Qt::UserRole, receipt.id);
        item->setToolTip(0, receipt.id);
        item->setToolTip(3, what);
    }
    const auto revoked = m_store->revoked();
    for (const auto &version : revoked) {
        const auto *listing = catalog.find(version.id);
        const QString what = tr("Revoked by the registry on %1 and switched off: %2 Its files are kept "
                                "in %3 until you delete them.")
                                 .arg(version.date, version.reason, QDir::toNativeSeparators(version.folder));
        auto *item = new QTreeWidgetItem(
            m_updates, {listing ? listing->caption : version.id, version.version, QString(), what});
        item->setData(0, Qt::UserRole, version.id);
        item->setData(0, Qt::UserRole + 1, true);
        item->setData(0, Qt::UserRole + 2, version.version);
        item->setToolTip(0, version.id);
        item->setToolTip(3, what);
    }
    for (int column = 0; column < 3; ++column)
        m_updates->resizeColumnToContents(column);
    if (m_updates->topLevelItemCount() > 0)
        m_updates->setCurrentItem(m_updates->topLevelItem(0));
    else {
        m_reviewUpdate->setEnabled(false);
        m_deleteRevoked->setEnabled(false);
        m_updatesDetail->hide();
    }
    m_updatesNote->setText(revoked.isEmpty()
                               ? tr("No installed version has been revoked. A revoked version is switched "
                                    "off at the next start and named here with the reason.")
                               : tr("A revoked version is not used by any program. Deleting its files "
                                    "cannot be undone."));
    const int count = m_updates->topLevelItemCount();
    m_tabs->setTabText(m_tabs->indexOf(m_updates->parentWidget()),
                       count > 0 ? tr("Updates (%1)").arg(count) : tr("Updates"));
    m_catalogModel->setUpdatableIds(updatable);
}

void PluginsDialog::onReviewUpdate()
{
    if (const auto *item = m_updates->currentItem())
        install(item->data(0, Qt::UserRole).toString());
}

void PluginsDialog::onDeleteRevoked()
{
    const auto *item = m_updates->currentItem();
    if (!item || !item->data(0, Qt::UserRole + 1).toBool())
        return;
    QString why;
    if (!m_store->removeRevoked(item->data(0, Qt::UserRole).toString(),
                                item->data(0, Qt::UserRole + 2).toString(), &why))
        QMessageBox::warning(this, tr("Delete revoked version"), why);
    refreshUpdates();
    refreshBrowse();
}

void PluginsDialog::done(int result)
{
    // What is listed now has been seen; only what is added later counts as new.
    m_service->markListingsSeen();
    QDialog::done(result);
}

void PluginsDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    if (m_shown)
        return;
    m_shown = true;
    // Acts only under the Daily setting, which the user chose, and at most once a day.
    m_service->checkIfDue();
}

void PluginsDialog::onRescan()
{
    openswmmvis::FileFilterRegistry::instance()->rescan();
    openswmmvis::ExtensionManager::instance()->rescan();
    // populate() runs via the entriesChanged signal, but trigger explicitly
    // for the no-op case where no entries change.
    populate();
}

void PluginsDialog::onTabChanged(int index)
{
    if (m_tabs->widget(index) == m_browseStatus->parentWidget())
        askOnce();
}

void PluginsDialog::onCheckNow()
{
    if (!m_service->asked()) {
        askOnce();
        return;
    }
    m_service->checkNow();
}

void PluginsDialog::askOnce()
{
    // Nothing to ask while no request could be made; the status line says why.
    if (m_service->asked() || !m_service->blockedReason().isEmpty())
        return;
    using openswmmvis::RegistryService;
    const auto choice = m_ask(m_service->indexUrl(),
                              m_service->indexUrl() == RegistryService::defaultIndexUrl(), this);
    m_service->setAsked(true);
    if (choice == RegistryConsentDialog::Choice::CheckDaily)
        m_service->setCheckPolicy(RegistryService::CheckPolicy::Daily);
    if (choice != RegistryConsentDialog::Choice::NotNow)
        m_service->checkNow();
}

void PluginsDialog::refreshBrowse()
{
    using openswmmvis::RegistryCatalog;
    const auto &catalog = m_service->catalog();

    // The tier filter follows the catalogue's own labels.
    {
        const QSignalBlocker blocker(m_tierFilter);
        const auto chosen = m_tierFilter->currentData().toString();
        m_tierFilter->clear();
        m_tierFilter->addItem(tr("Any"), QString());
        const auto described = catalog.tokens(QStringLiteral("tiers"));
        for (const auto &tier : RegistryCatalog::tiers())
            if (described.isEmpty() || described.contains(tier))
                m_tierFilter->addItem(catalog.label(QStringLiteral("tiers"), tier), tier);
        m_tierFilter->setCurrentIndex(qMax(0, m_tierFilter->findData(chosen)));
    }

    const QString blocked = m_service->blockedReason();
    QStringList status;
    if (m_service->busy()) {
        status << tr("Checking the catalogue…");
    } else if (m_service->hasCatalog()) {
        status << tr("Catalogue of %1 with %n listing(s).", nullptr,
                     static_cast<int>(catalog.components().size()))
                      .arg(catalog.generated());
        if (const auto last = m_service->lastChecked(); last.isValid())
            status << tr("Last checked %1.")
                          .arg(QLocale().toString(last.toLocalTime(), QLocale::ShortFormat));
        if (m_service->verified())
            status << tr("Its signature holds (%1).").arg(m_service->signedBy());
        else
            status << tr("This copy of SWMMVis has no key for the catalogue, so its signature "
                         "is not checked.");
        int updates = 0;
        for (const auto &receipt : m_store->active())
            if (const auto *listing = catalog.find(receipt.id))
                updates += listing->version != receipt.version;
        status << tr("%1 new, %2 to update, %3 revoked.")
                      .arg(m_service->newListings().size())
                      .arg(updates)
                      .arg(m_store->revoked().size());
    } else {
        status << tr("The catalogue has not been downloaded to this computer.");
    }
    if (!m_checkMessage.isEmpty() && !m_service->busy())
        status << (m_service->hasCatalog() ? tr("The last check changed nothing: %1").arg(m_checkMessage)
                                           : m_checkMessage);
    if (!blocked.isEmpty())
        status << blocked;
    m_browseStatus->setText(status.join(QLatin1Char(' ')));
    m_checkNow->setEnabled(blocked.isEmpty() && !m_service->busy());
    m_checkNow->setToolTip(blocked);

    const bool any = m_filterModel->rowCount() > 0;
    m_browseSplitter->setVisible(any);
    m_browseEmpty->setVisible(!any);
    m_browseEmpty->setText(m_service->hasCatalog()
                               ? tr("Nothing matches. Clear the search or a filter.")
                               : tr("Nothing is listed yet. Check now downloads the catalogue."));
    if (any && !m_browseView->currentIndex().isValid())
        m_browseView->setCurrentIndex(m_filterModel->index(0, 0));
    showDetail();
}

void PluginsDialog::showDetail()
{
    using openswmmvis::RegistryCatalogModel;
    const auto &catalog = m_catalogModel->catalog();
    const auto *component = catalog.find(
        m_browseView->currentIndex().data(RegistryCatalogModel::IdRole).toString());
    refreshInstallRow();
    if (!component) {
        m_detail->clear();
        return;
    }
    // Every value below is written by the listing's author. It is escaped here, so none of
    // it can be read as markup, and a link is made only from a secure address.
    const auto esc = [](const QString &text) { return text.toHtmlEscaped(); };
    const auto labels = [&](const QString &list, const QStringList &tokens) {
        QStringList out;
        for (const auto &token : tokens)
            out << catalog.label(list, token);
        return esc(out.join(QStringLiteral(", ")));
    };
    QStringList hostNames;
    for (const auto &host : RegistryCatalogModel::hostsOf(*component))
        hostNames << RegistryCatalogModel::hostLabel(host);

    QString html = QStringLiteral("<h3>%1</h3><p><code>%2</code></p>")
                       .arg(esc(component->caption), esc(component->id));
    html += QStringLiteral("<p><b>%1.</b> %2</p>")
                .arg(esc(catalog.label(QStringLiteral("tiers"), component->tier)),
                     esc(catalog.description(QStringLiteral("tiers"), component->tier)));
    if (component->tier == QLatin1String("community"))
        html += QStringLiteral("<p>%1</p>")
                    .arg(esc(tr("Its author and manifest were reviewed; its code was not. Native "
                                "code runs with your own rights on this computer.")));
    html += QStringLiteral("<p>%1</p>").arg(esc(component->description));

    html += QStringLiteral("<table>");
    html += detailRow(tr("Kind"), labels(QStringLiteral("kinds"), component->kinds()));
    html += detailRow(tr("Attaches to"), esc(hostNames.join(QStringLiteral(", "))));
    html += detailRow(tr("Function"),
                      labels(QStringLiteral("functions"), QStringList{component->function}));
    html += detailRow(tr("Domains"), labels(QStringLiteral("domains"), component->domains));
    html += detailRow(tr("License"), esc(component->license));
    html += detailRow(tr("Version"), esc(component->version));
    html += detailRow(tr("This computer"),
                      esc(openswmmvis::RegistryFit::of(*component, m_catalogModel->host()).text));
    html += detailRow(tr("Author"), esc(component->vendor));
    html += detailRow(tr("Maintainers"), esc(component->maintainers.join(QStringLiteral(", "))));
    html += detailRow(tr("Source"), linkHtml(component->repository,
                                             QString(component->repository)
                                                 .remove(QStringLiteral("https://github.com/"))));
    if (!component->url.isEmpty())
        html += detailRow(tr("Project page"),
                          linkHtml(component->url, QString(component->url).remove(QStringLiteral("https://"))));
    if (!component->citation.isEmpty())
        html += detailRow(tr("Citation"), linkHtml(component->citation, tr("How to cite")));
    html += QStringLiteral("</table>");

    QStringList files;
    for (const auto &part : component->parts) {
        for (const auto &artifact : part.artifacts)
            files << QStringLiteral("<li>%1, %2<br><code>SHA-256 %3</code></li>")
                         .arg(esc(artifact.arch.isEmpty()
                                      ? artifact.platform
                                      : artifact.platform + QLatin1Char(' ') + artifact.arch),
                              esc(QLocale().formattedDataSize(artifact.size)), esc(artifact.sha256));
        if (part.installMethod == QLatin1String("pip"))
            files << QStringLiteral("<li>%1</li>")
                         .arg(esc(tr("Python package: %1").arg(part.installRequirement)));
    }
    if (!files.isEmpty())
        html += QStringLiteral("<p><b>%1</b></p><ul>%2</ul>")
                    .arg(esc(tr("Files in the author's release")), files.join(QString()));
    m_detail->setHtml(html);
}

void PluginsDialog::refreshInstallRow()
{
    using openswmmvis::RegistryCatalogModel;
    const auto *component = m_catalogModel->catalog().find(
        m_browseView->currentIndex().data(RegistryCatalogModel::IdRole).toString());
    const bool listed = component != nullptr;
    m_installNote->setVisible(listed);
    m_install->setVisible(listed);
    m_remove->setVisible(listed);
    if (!listed)
        return;
    QStringList versions;
    for (const auto &receipt : m_store->versionsOf(component->id))
        versions << receipt.version;
    const bool thisVersion = versions.contains(component->version);
    QString why;
    const bool installable = m_installer->plan(component->id, &why).has_value();
    m_install->setEnabled(installable && !m_installer->busy());
    m_install->setToolTip(installable ? QString() : why);
    m_install->setText(versions.isEmpty() || thisVersion ? tr("Install…") : tr("Update…"));
    m_remove->setEnabled(!versions.isEmpty());
    m_remove->setVisible(!versions.isEmpty());
    if (thisVersion)
        m_installNote->setText(tr("Version %1 is installed from the catalogue. The program it "
                                  "attaches to uses it from that program's next start.")
                                   .arg(component->version));
    else if (!versions.isEmpty())
        m_installNote->setText(tr("Version %1 is installed; the catalogue lists %2.")
                                   .arg(versions.join(QStringLiteral(", ")), component->version));
    else if (component->tier == QLatin1String("built-in"))
        m_installNote->setText(tr("It is part of the engine or of SWMMVis: there is nothing to install."));
    else
        m_installNote->setText(installable ? tr("It can be installed on this computer.") : why);
}

void PluginsDialog::onInstall()
{
    using openswmmvis::RegistryCatalogModel;
    install(m_browseView->currentIndex().data(RegistryCatalogModel::IdRole).toString());
}

void PluginsDialog::install(const QString &id)
{
    QString why;
    const auto plan = m_installer->plan(id, &why);
    if (!plan) {
        refreshInstallRow();
        return;
    }
    const auto &catalog = m_catalogModel->catalog();
    RegistryInstallDialog dialog(m_installer, *plan,
                                 catalog.label(QStringLiteral("tiers"), plan->component.tier),
                                 catalog.description(QStringLiteral("tiers"), plan->component.tier), this);
    dialog.exec();
    populate();
    refreshBrowse();
}

void PluginsDialog::onRemove()
{
    using openswmmvis::RegistryCatalogModel;
    const auto *component = m_catalogModel->catalog().find(
        m_browseView->currentIndex().data(RegistryCatalogModel::IdRole).toString());
    if (!component)
        return;
    const auto versions = m_store->versionsOf(component->id);
    if (versions.isEmpty())
        return;
    QStringList names;
    for (const auto &receipt : versions)
        names << receipt.version;
    QMessageBox ask(QMessageBox::Question, tr("Remove plugin"),
                    tr("Remove %1 %2 from this computer?").arg(component->caption, names.join(QStringLiteral(", "))),
                    QMessageBox::NoButton, this);
    ask.setObjectName(QStringLiteral("pluginsRemoveQuestion"));
    ask.setTextFormat(Qt::PlainText);
    ask.setInformativeText(tr("Its files are deleted. If it is loaded now, it stays in use until "
                              "SWMMVis is restarted."));
    auto *remove = ask.addButton(tr("Remove"), QMessageBox::DestructiveRole);
    ask.setDefaultButton(ask.addButton(QMessageBox::Cancel));
    ask.exec();
    if (ask.clickedButton() != remove)
        return;
    QStringList failures;
    for (const auto &receipt : versions) {
        QString why;
        if (!m_store->remove(receipt.id, receipt.version, &why))
            failures << why;
    }
    if (!failures.isEmpty())
        QMessageBox::warning(this, tr("Remove plugin"), failures.join(QLatin1Char('\n')));
    openswmmvis::ExtensionManager::instance()->rescan();
    populate();
    refreshBrowse();
}

void PluginsDialog::populate()
{
    if (!m_tree)
        return;
    const QSignalBlocker blocker(m_tree);
    m_tree->clear();
    QSet<QString> installedIds;
    auto *ioRoot = new QTreeWidgetItem(m_tree, {tr("File formats")});
    ioRoot->setExpanded(true);

    using openswmmvis::FileFilterRegistry;
    using openswmmvis::FilterKind;

    auto *reg = FileFilterRegistry::instance();
    const auto entries = reg->allEntries();

    QHash<FilterKind, QTreeWidgetItem *> kindItems;
    auto kindRoot = [&](FilterKind k) -> QTreeWidgetItem * {
        auto it = kindItems.find(k);
        if (it != kindItems.end())
            return it.value();
        auto *parent = new QTreeWidgetItem(ioRoot);
        parent->setText(0, tr(FileFilterRegistry::kindLabel(k)));
        parent->setFirstColumnSpanned(true);
        parent->setExpanded(true);
        kindItems.insert(k, parent);
        return parent;
    };

    for (const auto &e : entries) {
        auto *parent = kindRoot(e.kind);
        auto *child = new QTreeWidgetItem(parent);
        child->setText(ColName, e.description);
        child->setText(ColFrom, e.pluginId.isEmpty() ? tr("Built into SWMMVis")
                                : FileFilterRegistry::isBuiltinPlugin(e.pluginId)
                                    ? tr("Built into the engine")
                                    : tr("Engine plugin"));
        child->setToolTip(ColFrom, e.pluginId);
        child->setText(ColStatus, e.canRead && e.canWrite ? tr("Reads and writes")
                                  : e.canRead             ? tr("Reads")
                                  : e.canWrite            ? tr("Writes")
                                                          : QString());
        child->setText(ColDetails, e.patterns.join(QLatin1String(" ")));
        if (!e.pluginId.isEmpty())
            installedIds.insert(e.pluginId);
        if (!e.enabled) {
            for (int c = 0; c < m_tree->columnCount(); ++c)
                child->setForeground(c, palette().color(QPalette::Disabled, QPalette::Text));
        }
    }
    auto *processRoot = new QTreeWidgetItem(m_tree, {tr("Engine process components")});
    processRoot->setExpanded(true);
    for (int i = 0; i < swmm_process_component_known_count(); ++i) {
        char id[256]{}, description[1024]{};
        int implemented = 0;
        if (swmm_process_component_known_get(i, id, sizeof(id), description, sizeof(description),
                                             &implemented) != SWMM_OK)
            continue;
        auto *item = new QTreeWidgetItem(processRoot);
        item->setText(ColName, QString::fromUtf8(id));
        item->setText(ColFrom, tr("Built into the engine"));
        item->setText(ColStatus, implemented ? tr("Available") : tr("Not implemented"));
        item->setText(ColDetails, QString::fromUtf8(description));
        if (implemented)
            installedIds.insert(QString::fromUtf8(id));
    }
    auto *guiRoot = new QTreeWidgetItem(m_tree, {tr("SWMMVis extensions")});
    guiRoot->setExpanded(true);
    for (const auto &record : openswmmvis::ExtensionManager::instance()->records()) {
        auto *item = new QTreeWidgetItem(guiRoot);
        item->setText(ColName, record.info.caption.isEmpty() ? record.info.id : record.info.caption);
        item->setData(0, Qt::UserRole, record.info.id);
        if (!record.info.id.isEmpty()) {
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(0, record.enabled ? Qt::Checked : Qt::Unchecked);
            installedIds.insert(record.info.id);
        }
        item->setText(ColVersion, record.info.version);
        item->setText(ColFrom, extensionSource(record.path));
        item->setText(ColVendor, record.info.vendor);
        item->setText(ColLicense, record.info.licenseType);
        item->setText(ColStatus, record.state);
        const QString builtAgainst =
            tr("Built against SDK %1, Qt %2, %3").arg(record.builtAgainst.sdkApiVersion,
                record.builtAgainst.qtVersion, record.builtAgainst.arch);
        const QString problem = record.error.isEmpty() ? record.warning : record.error;
        item->setText(ColDetails, problem.isEmpty() ? builtAgainst : problem);
        item->setToolTip(ColName, record.path);
        item->setToolTip(ColDetails, (record.error + "\n" + record.warning + "\n" + builtAgainst).trimmed());
        for (const auto &child : record.children) {
            auto *row = new QTreeWidgetItem(item);
            row->setText(ColName, child.caption);
            row->setText(ColVersion, child.version);
            row->setText(ColVendor, child.vendor);
            row->setText(ColLicense, child.licenseType);
        }
    }
    // What was installed from the catalogue, by its receipts. A folder whose receipt cannot
    // be trusted is listed with the reason, so that it is not silently ignored.
    QStringList problems;
    const auto receipts = m_store->installed(&problems);
    if (!receipts.isEmpty() || !problems.isEmpty()) {
        auto *storeRoot = new QTreeWidgetItem(m_tree, {tr("Installed from the catalogue")});
        storeRoot->setExpanded(true);
        const auto &catalog = m_service->catalog();
        for (const auto &receipt : receipts) {
            const auto *listing = catalog.find(receipt.id);
            auto *item = new QTreeWidgetItem(storeRoot);
            item->setText(ColName, listing ? listing->caption : receipt.id);
            item->setToolTip(ColName, receipt.id);
            item->setText(ColVersion, receipt.version);
            item->setText(ColFrom, tr("Catalogue, %1").arg(catalog.label(QStringLiteral("tiers"), receipt.tier)));
            item->setToolTip(ColFrom, receipt.repository);
            if (listing) {
                item->setText(ColVendor, listing->vendor);
                item->setText(ColLicense, listing->license);
            }
            item->setText(ColStatus, tr("Installed"));
            item->setText(ColDetails, QDir::toNativeSeparators(receipt.folder));
            installedIds.insert(receipt.id);
        }
        for (const auto &problem : problems) {
            auto *item = new QTreeWidgetItem(storeRoot);
            item->setText(ColName, tr("Not used"));
            item->setText(ColStatus, tr("Not used"));
            item->setText(ColDetails, problem);
            item->setToolTip(ColDetails, problem);
        }
    }
    if (m_catalogModel)
        m_catalogModel->setInstalledIds(installedIds);
    if (m_updates)
        refreshUpdates();
}
