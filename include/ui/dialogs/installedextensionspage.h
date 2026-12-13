/**
 * @file installedextensionspage.h
 * @brief Preferences → Extensions → Installed: turn GUI extensions on or off for the next launch.
 * @details A view of ExtensionManager's records, like Tools → Plugins…: one row per discovered
 * extension with its name, version, vendor and status. Checkbox changes stay pending until the
 * Preferences dialog's Apply or OK calls apply(); closing the dialog without either discards
 * them. The page follows ExtensionManager::changed, so a change made in the Plugins dialog shows
 * here at once while this page's own pending choices are kept. Native extensions are never
 * unloaded in a running session, so every change takes effect at the next launch.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once

#include <QHash>
#include <QWidget>

class QLabel;
class QTreeWidget;

namespace openswmmvis
{
class ExtensionManager;
}

/** @brief Pending enable switches over the GUI extension inventory. GUI thread only. */
class InstalledExtensionsPage : public QWidget
{
    Q_OBJECT
public:
    /** @brief Build the list from the manager's current records and follow its changes.
     * @param[in] manager Required borrowed manager; must outlive this page.
     * @param[in] parent Optional QWidget owner. */
    explicit InstalledExtensionsPage(openswmmvis::ExtensionManager *manager,
                                     QWidget *parent = nullptr);
    /** @brief Write each pending choice through ExtensionManager::setEnabled, then clear them.
     * @note Rows without a pending choice are not written, so a change made elsewhere since the
     * page opened is never put back. */
    void apply();

private:
    /** @brief Rebuild the rows from the manager's records, keeping pending choices that still
     * differ from the stored state. */
    void populate();

    openswmmvis::ExtensionManager *m_manager = nullptr;
    QTreeWidget *m_list = nullptr;
    QLabel *m_safeMode = nullptr;
    QHash<QString, bool> m_pending; ///< Extension id -> enabled at next launch, not yet applied.
};
