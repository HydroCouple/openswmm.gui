/**
 * @file installedextensionspage.cpp
 * @brief Preferences → Extensions → Installed.
 * @details Rows are rebuilt from ExtensionManager::records() whenever the manager changes. A box
 * the user changes is held in m_pending until apply(); a pending choice that the stored state has
 * caught up with (for example through Tools → Plugins…) is dropped at the next rebuild.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "ui/dialogs/installedextensionspage.h"

#include "plugins/extensionmanager.h"

#include <QHeaderView>
#include <QLabel>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <utility>

namespace
{
/// Item data role holding the record's stored next-launch choice.
constexpr int kStoredEnabledRole = Qt::UserRole + 1;
} // namespace

InstalledExtensionsPage::InstalledExtensionsPage(openswmmvis::ExtensionManager *manager,
                                                 QWidget *parent)
    : QWidget(parent), m_manager(manager)
{
    Q_ASSERT(m_manager);
    setObjectName(QStringLiteral("extensionsInstalledPage"));
    auto *layout = new QVBoxLayout(this);

    m_safeMode = new QLabel(tr("SWMMVis started without extensions this time (safe mode). The "
                               "boxes below set which extensions load at the next launch."),
                            this);
    m_safeMode->setObjectName(QStringLiteral("extensionsSafeMode"));
    m_safeMode->setWordWrap(true);
    layout->addWidget(m_safeMode);

    m_list = new QTreeWidget(this);
    m_list->setObjectName(QStringLiteral("installedExtensions"));
    m_list->setRootIsDecorated(false);
    m_list->setColumnCount(4);
    m_list->setHeaderLabels({tr("Extension"), tr("Version"), tr("Vendor"), tr("Status")});
    m_list->header()->setStretchLastSection(true);
    m_list->setColumnWidth(0, 220);
    layout->addWidget(m_list, 1);

    auto *note = new QLabel(tr("Changes take effect after you restart SWMMVis. To start once with "
                               "every extension off, hold Shift at launch or start SWMMVis with "
                               "--no-extensions."),
                            this);
    note->setObjectName(QStringLiteral("extensionsRestartNote"));
    note->setWordWrap(true);
    layout->addWidget(note);

    connect(m_list, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int column) {
        const QString id = item->data(0, Qt::UserRole).toString();
        if (column != 0 || id.isEmpty())
            return;
        const bool enabled = item->checkState(0) == Qt::Checked;
        if (enabled == item->data(0, kStoredEnabledRole).toBool())
            m_pending.remove(id);
        else
            m_pending.insert(id, enabled);
    });
    connect(m_manager, &openswmmvis::ExtensionManager::changed, this,
            &InstalledExtensionsPage::populate);
    populate();
}

void InstalledExtensionsPage::apply()
{
    // setEnabled rescans and the page rebuilds; take the choices first so it shows stored state.
    const auto choices = std::exchange(m_pending, {});
    for (auto it = choices.cbegin(); it != choices.cend(); ++it)
        m_manager->setEnabled(it.key(), it.value());
}

void InstalledExtensionsPage::populate()
{
    const QSignalBlocker blocker(m_list);
    m_list->clear();
    m_safeMode->setVisible(m_manager->safeMode());
    QHash<QString, bool> stillPending;
    for (const auto &record : m_manager->records()) {
        const QString &id = record.info.id;
        auto *item = new QTreeWidgetItem(m_list);
        item->setText(0, record.info.caption.isEmpty() ? id : record.info.caption);
        item->setText(1, record.info.version);
        item->setText(2, record.info.vendor);
        item->setText(3, record.state);
        item->setData(0, Qt::UserRole, id);
        item->setData(0, kStoredEnabledRole, record.enabled);
        const QString details = record.error.isEmpty() ? record.warning : record.error;
        const QString tip =
            details.isEmpty() ? record.path : details + QLatin1Char('\n') + record.path;
        for (int column = 0; column < m_list->columnCount(); ++column)
            item->setToolTip(column, tip);
        if (id.isEmpty())
            continue;
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        const auto pending = m_pending.constFind(id);
        bool enabled = record.enabled;
        if (pending != m_pending.cend() && pending.value() != record.enabled) {
            enabled = pending.value();
            stillPending.insert(id, enabled);
        }
        item->setCheckState(0, enabled ? Qt::Checked : Qt::Unchecked);
    }
    m_pending = stillPending;
}
