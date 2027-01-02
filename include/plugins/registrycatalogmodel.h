/**
 * @file registrycatalogmodel.h
 * @brief Table and filter models over the plugin catalogue, for any view that lists it.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "plugins/registrycatalog.h"
#include <QAbstractTableModel>
#include <QSet>
#include <QSortFilterProxyModel>

namespace openswmmvis
{
/** @brief One row per listing. Cell text is the listing's own and must be shown as plain text. */
class RegistryCatalogModel final : public QAbstractTableModel
{
    Q_OBJECT
public:
    enum Column { Name, Kind, Tier, Version, License, Author, Status, ColumnCount };
    enum Role {
        IdRole = Qt::UserRole + 1, ///< QString: the listing's identifier.
        TierRole,                  ///< QString: the tier token.
        HostsRole,                 ///< QStringList: host tokens, see hostsOf().
        SearchRole,                ///< QString: lower-case text a search is matched against.
        FitRole,                   ///< int: the RegistryFit::Verdict for the host set.
        FitTextRole                ///< QString: that verdict in words.
    };

    explicit RegistryCatalogModel(QObject *parent = nullptr);

    /** @brief Replace the rows with a catalogue's listings. */
    void setCatalog(const RegistryCatalog &catalog);
    /** @brief Identifiers this copy of SWMMVis and its engine already have; marks Status. */
    void setInstalledIds(const QSet<QString> &ids);
    /** @brief Identifiers installed from the catalogue at another version than it lists now. */
    void setUpdatableIds(const QSet<QString> &ids);
    /** @brief The computer listings are compared with; starts as RegistryHost::current(). */
    void setHost(const RegistryHost &host);
    const RegistryHost &host() const { return mHost; }
    const RegistryCatalog &catalog() const { return mCatalog; }

    /** @brief What loads a part of each kind: "engine", "composer", "swmmvis", "assistant"
     *  or "python". A listing with several parts can attach to several hosts. */
    static QStringList hostsOf(const RegistryComponent &component);
    /** @brief The host tokens in display order. */
    static QStringList hosts();
    /** @brief Display name of a host token. */
    static QString hostLabel(const QString &host);

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;

private:
    RegistryCatalog mCatalog;
    QSet<QString> mInstalled;
    QSet<QString> mUpdatable;
    RegistryHost mHost = RegistryHost::current();
};

/** @brief Narrows a RegistryCatalogModel by search text, tier and host. */
class RegistryFilterModel final : public QSortFilterProxyModel
{
    Q_OBJECT
public:
    explicit RegistryFilterModel(QObject *parent = nullptr);
    /** @brief Words that must all appear in a listing's name, identifier, description,
     *  author, keywords or kinds. */
    void setSearchText(const QString &text);
    /** @brief Show one tier only; an empty token shows all. */
    void setTier(const QString &tier);
    /** @brief Show only listings with a part this host loads; an empty token shows all. */
    void setHost(const QString &host);

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    QStringList mWords;
    QString mTier;
    QString mHost;
};
}
