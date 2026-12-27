/**
 * @file registrycatalogmodel.cpp
 * @brief Rows, roles and filters for the plugin catalogue.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "plugins/registrycatalogmodel.h"

namespace openswmmvis
{
RegistryCatalogModel::RegistryCatalogModel(QObject *parent) : QAbstractTableModel(parent) {}

void RegistryCatalogModel::setCatalog(const RegistryCatalog &catalog)
{
    beginResetModel();
    mCatalog = catalog;
    endResetModel();
}

void RegistryCatalogModel::setUpdatableIds(const QSet<QString> &ids)
{
    mUpdatable = ids;
    if (rowCount() > 0)
        emit dataChanged(index(0, Status), index(rowCount() - 1, Status), {Qt::DisplayRole});
}

void RegistryCatalogModel::setInstalledIds(const QSet<QString> &ids)
{
    mInstalled = ids;
    if (rowCount() > 0)
        emit dataChanged(index(0, Status), index(rowCount() - 1, Status), {Qt::DisplayRole});
}

void RegistryCatalogModel::setHost(const RegistryHost &host)
{
    mHost = host;
    if (rowCount() > 0)
        emit dataChanged(index(0, Status), index(rowCount() - 1, Status),
                         {Qt::DisplayRole, FitRole, FitTextRole});
}

QStringList RegistryCatalogModel::hosts()
{
    return {QStringLiteral("engine"), QStringLiteral("composer"), QStringLiteral("swmmvis"),
            QStringLiteral("assistant"), QStringLiteral("python")};
}

QString RegistryCatalogModel::hostLabel(const QString &host)
{
    if (host == QLatin1String("engine"))
        return tr("Engine");
    if (host == QLatin1String("composer"))
        return tr("Composer");
    if (host == QLatin1String("swmmvis"))
        return tr("SWMMVis");
    if (host == QLatin1String("assistant"))
        return tr("AI assistant");
    if (host == QLatin1String("python"))
        return tr("Python");
    return host;
}

QStringList RegistryCatalogModel::hostsOf(const RegistryComponent &component)
{
    // What loads each kind of part, from the registry design's table of kinds.
    static const QHash<QString, QStringList> loadedBy{
        {QStringLiteral("engine-io"), {QStringLiteral("engine")}},
        {QStringLiteral("compute-backend"), {QStringLiteral("engine")}},
        {QStringLiteral("model-component"), {QStringLiteral("engine"), QStringLiteral("composer")}},
        {QStringLiteral("adapter"), {QStringLiteral("composer"), QStringLiteral("engine")}},
        {QStringLiteral("workflow"), {QStringLiteral("composer")}},
        {QStringLiteral("gui-extension"), {QStringLiteral("swmmvis")}},
        {QStringLiteral("python-extension"), {QStringLiteral("swmmvis")}},
        {QStringLiteral("agent-skill"), {QStringLiteral("assistant")}},
        {QStringLiteral("environment"), {QStringLiteral("python")}},
        {QStringLiteral("content-pack"), {QStringLiteral("engine")}}};
    QStringList found;
    for (const auto &kind : component.kinds())
        for (const auto &host : loadedBy.value(kind))
            if (!found.contains(host))
                found.append(host);
    return found;
}

int RegistryCatalogModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(mCatalog.components().size());
}

int RegistryCatalogModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant RegistryCatalogModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= mCatalog.components().size())
        return {};
    const auto &component = mCatalog.components().at(index.row());
    const auto kinds = [&] {
        QStringList labels;
        for (const auto &kind : component.kinds())
            labels.append(mCatalog.label(QStringLiteral("kinds"), kind));
        return labels.join(QStringLiteral(", "));
    };
    switch (role) {
    case Qt::DisplayRole:
        switch (index.column()) {
        case Name:
            return component.caption;
        case Kind:
            return kinds();
        case Tier:
            return mCatalog.label(QStringLiteral("tiers"), component.tier);
        case Version:
            return component.version;
        case License:
            return component.license;
        case Author:
            return component.vendor;
        case Status:
            // What is installed needs no verdict; anything else says whether it could be.
            if (mUpdatable.contains(component.id))
                return tr("Update listed");
            if (mInstalled.contains(component.id))
                return tr("Installed");
            if (const auto fit = RegistryFit::of(component, mHost);
                fit.verdict != RegistryFit::Verdict::NothingToInstall)
                return fit.text;
            return QString();
        default:
            return {};
        }
    case IdRole:
        return component.id;
    case TierRole:
        return component.tier;
    case HostsRole:
        return hostsOf(component);
    case FitRole:
        return static_cast<int>(RegistryFit::of(component, mHost).verdict);
    case FitTextRole:
        return RegistryFit::of(component, mHost).text;
    case SearchRole:
        return QStringList{component.id, component.caption, component.description,
                           component.vendor, component.keywords.join(QLatin1Char(' ')), kinds()}
            .join(QLatin1Char(' '))
            .toLower();
    default:
        return {};
    }
}

QVariant RegistryCatalogModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case Name:
        return tr("Name");
    case Kind:
        return tr("Kind");
    case Tier:
        return tr("Checked how far");
    case Version:
        return tr("Version");
    case License:
        return tr("License");
    case Author:
        return tr("Author");
    case Status:
        return tr("Status");
    default:
        return {};
    }
}

RegistryFilterModel::RegistryFilterModel(QObject *parent) : QSortFilterProxyModel(parent)
{
    setSortCaseSensitivity(Qt::CaseInsensitive);
}

void RegistryFilterModel::setSearchText(const QString &text)
{
    mWords = text.toLower().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    invalidateFilter();
}

void RegistryFilterModel::setTier(const QString &tier)
{
    mTier = tier;
    invalidateFilter();
}

void RegistryFilterModel::setHost(const QString &host)
{
    mHost = host;
    invalidateFilter();
}

bool RegistryFilterModel::filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const
{
    const auto index = sourceModel()->index(sourceRow, 0, sourceParent);
    if (!mTier.isEmpty() && index.data(RegistryCatalogModel::TierRole).toString() != mTier)
        return false;
    if (!mHost.isEmpty() &&
        !index.data(RegistryCatalogModel::HostsRole).toStringList().contains(mHost))
        return false;
    const auto text = index.data(RegistryCatalogModel::SearchRole).toString();
    for (const auto &word : mWords)
        if (!text.contains(word))
            return false;
    return true;
}
}
