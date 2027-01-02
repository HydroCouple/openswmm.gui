/**
 * @file      pluginsdialog.h
 * @brief     Tools → Plugins.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Two tabs. Installed lists what this copy of SWMMVis and its engine can load now: every
 * filter the FileFilterRegistry knows about (built-in + engine-discovered) grouped by
 * FilterKind, the engine's process components, and the SWMMVis extensions, each with where
 * it came from. An extension's checkbox sets whether it loads at the next launch, the same
 * switch as Preferences → Extensions → Installed.
 *
 * Browse lists the HydroCouple plugin catalogue, read-only, from the copy the RegistryService
 * keeps. The dialog makes no request itself: it asks the user once, the first time Browse is
 * opened, and the service fetches only on the answer or on Check now.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef PLUGINSDIALOG_H
#define PLUGINSDIALOG_H

#include "ui/dialogs/registryconsentdialog.h"

#include <QDialog>
#include <functional>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSplitter;
class QTabWidget;
class QTextBrowser;
class QTreeView;
class QTreeWidget;
namespace openswmmvis
{
class ComponentStore;
class RegistryCatalogModel;
class RegistryFilterModel;
class RegistryInstaller;
class RegistryService;
}

class PluginsDialog : public QDialog
{
    Q_OBJECT

public:
    /** @brief How the first-use question is put; replaceable so a test need not open a modal. */
    using AskHandler = std::function<RegistryConsentDialog::Choice(
        const QString &indexUrl, bool isDefaultAddress, QWidget *parent)>;

    /**
     * @param[in] parent Optional QWidget owner; caller manages parentless dialog.
     * @brief Build both tabs over the application's RegistryService, refreshing Installed
     *   whenever the shared filter registry emits entriesChanged or the ExtensionManager
     *   emits changed.
     * @note A GUI extension's checkbox calls ExtensionManager::setEnabled at once (next-launch
     *   effect). No engine handle, file-filter enable/install action or automatic startup
     *   rescan here. GUI-thread widgets/registry use.
     */
    explicit PluginsDialog(QWidget *parent = nullptr);
    /**
     * @param[in] service Borrowed catalogue service; must outlive the dialog.
     * @param[in] parent Optional QWidget owner.
     * @brief As above, over a given service.
     */
    /// `store` is where installed components are kept; none means the per-user one.
    PluginsDialog(openswmmvis::RegistryService *service, QWidget *parent,
                  openswmmvis::ComponentStore *store = nullptr);
    /**
     * @brief Destroy owned view and disconnect receiver; shared registry/plugins remain owned
     *   elsewhere.
     */
    ~PluginsDialog() override = default;

    /** @brief Replace how the first-use question is put. */
    void setAskHandler(AskHandler handler) { m_ask = std::move(handler); }
    /// The installer behind the Install button, so a test can set its host and checks.
    openswmmvis::RegistryInstaller *installer() const { return m_installer; }

protected:
    /** @brief On first show, lets the service check if the Daily setting says one is due. */
    void showEvent(QShowEvent *event) override;
    /** @brief Closing marks today's listings as seen, so only later ones count as new. */
    void done(int result) override;

private slots:
    /**
     * @brief Ask shared FileFilterRegistry to rebuild builtin/engine filter entries and repopulate
     *   view explicitly afterward.
     * @note Current registry always emits entriesChanged, so this can rebuild twice synchronously.
     *   This dialog does not itself install/uninstall plugins, persist enabled flags or change
     *   engine configuration.
     */
    void onRescan();
    /** @brief Check now was pressed: put the first-use question if it is unanswered, then fetch. */
    void onCheckNow();
    /** @brief A tab was chosen: the first time it is Browse, put the first-use question. */
    void onTabChanged(int index);
    void onInstall();
    void onRemove();
    /** @brief Run the install checks for the update selected on the Updates tab. */
    void onReviewUpdate();
    /** @brief Delete the kept files of the revoked version selected on the Updates tab. */
    void onDeleteRevoked();

private:
    /**
     * @brief Create the tab widget, both tabs and the Close row.
     */
    void buildUi();
    /** @brief Create the Installed tab: explanatory label, grouped tree, rescan controls. */
    QWidget *buildInstalledTab();
    /** @brief Create the Browse tab: status and Check now, filters, list and detail. */
    QWidget *buildBrowseTab();
    /** @brief Create the Updates tab: newer listed versions and revoked versions. */
    QWidget *buildUpdatesTab();
    /** @brief Rebuild the Updates tab from the store and the catalogue, and its count. */
    void refreshUpdates();
    /** @brief Open the install window for a listing; the same path for a first install and an update. */
    void install(const QString &id);
    /**
     * @brief Replace tree from all registry entries grouped by kind, the engine's process
     *   components and the SWMMVis extensions, each with where it came from.
     * @note Includes disabled entries rendered in disabled text color, not omitted or toggled.
     *   Sorting can reorder groups/rows; selected/expanded state is rebuilt with groups
     *   expanded. Null tree no-op; no registry/engine write. Also tells the catalogue model
     *   which identifiers are installed.
     */
    void populate();
    /** @brief Put the first-use question once and act on the answer. */
    void askOnce();
    /** @brief Redraw the Browse tab's status line, button state, empty note and detail. */
    void refreshBrowse();
    /** @brief Show the selected listing in the detail pane. Listing text is escaped. */
    void showDetail();
    void refreshInstallRow();

    openswmmvis::RegistryService *m_service = nullptr; ///< Borrowed.
    openswmmvis::ComponentStore *m_store = nullptr;     ///< Borrowed.
    openswmmvis::RegistryInstaller *m_installer = nullptr; ///< Owned, as a child.
    AskHandler m_ask;
    bool m_shown = false;
    QString m_checkMessage; ///< What the last check reported, for the status line.

    QTabWidget *m_tabs = nullptr;
    QTreeWidget *m_tree = nullptr;
    openswmmvis::RegistryCatalogModel *m_catalogModel = nullptr;
    openswmmvis::RegistryFilterModel *m_filterModel = nullptr;
    QLabel *m_browseStatus = nullptr;
    QPushButton *m_checkNow = nullptr;
    QLineEdit *m_search = nullptr;
    QComboBox *m_tierFilter = nullptr;
    QComboBox *m_hostFilter = nullptr;
    QSplitter *m_browseSplitter = nullptr;
    QTreeView *m_browseView = nullptr;
    QTextBrowser *m_detail = nullptr;
    QLabel *m_browseEmpty = nullptr;
    QLabel *m_installNote = nullptr;   ///< Why the selected listing can or cannot be installed.
    QPushButton *m_install = nullptr;
    QPushButton *m_remove = nullptr;
    QTreeWidget *m_updates = nullptr;  ///< Newer listed versions and revoked versions.
    QLabel *m_updatesDetail = nullptr; ///< The selected row's last cell in full: a reason can be long.
    QLabel *m_updatesNote = nullptr;
    QPushButton *m_reviewUpdate = nullptr;
    QPushButton *m_deleteRevoked = nullptr;
};

#endif // PLUGINSDIALOG_H
