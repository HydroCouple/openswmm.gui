/**
 * @file      savedprofilesmodel.cpp
 * @brief     The Saved profiles manager's model and filter.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include "project/savedprofilesmodel.h"

#include "project/profilesectionstore.h"

#include <QDateTime>
#include <QLineF>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace openswmmvis::project
{
using ProfileSection::Definition;
using ProfileSection::ProfileKind;
using Origin = SavedProfileEntry::Origin;

namespace
{
bool fail(QString *error, const QString &why)
{
    if (error)
        *error = why;
    return false;
}

QString number(double value, int decimals)
{
    return QString::number(value, 'f', decimals);
}

QString pipes(int count)
{
    return count == 1 ? SavedProfilesModel::tr("1 pipe") : SavedProfilesModel::tr("%1 pipes").arg(count);
}
} // namespace

SavedProfilesModel::SavedProfilesModel(ProfileSectionStore *store, ModelProfilesAccess model,
                                       QObject *parent)
    : QAbstractListModel(parent), m_store(store), m_model(std::move(model))
{
    if (store)
        connect(store, &ProfileSectionStore::definitionsChanged, this,
                &SavedProfilesModel::refresh);
    m_entries = savedProfileEntries(store ? store->definitions() : QVector<Definition>{},
                                    m_model.read ? m_model.read() : QList<ModelProfile>{});
}

void SavedProfilesModel::refresh()
{
    beginResetModel();
    m_entries = savedProfileEntries(m_store ? m_store->definitions() : QVector<Definition>{},
                                    m_model.read ? m_model.read() : QList<ModelProfile>{});
    endResetModel();
}

int SavedProfilesModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_entries.size());
}

SavedProfileEntry SavedProfilesModel::entry(int row) const
{
    return row >= 0 && row < m_entries.size() ? m_entries[row] : SavedProfileEntry{};
}

int SavedProfilesModel::count(std::optional<ProfileKind> kind) const
{
    return int(std::count_if(m_entries.cbegin(), m_entries.cend(), [&](const auto &entry) {
        return !kind || entry.kind == *kind;
    }));
}

QHash<int, QByteArray> SavedProfilesModel::roleNames() const
{
    return {{NameRole, "name"},
            {KindRole, "kind"},
            {KindLabelRole, "kindLabel"},
            {OriginRole, "origin"},
            {DetailRole, "detail"},
            {SavedRole, "saved"},
            {DefinitionIdRole, "definitionId"}};
}

const Definition *SavedProfilesModel::definition(const SavedProfileEntry &entry) const
{
    if (!m_store || entry.definitionId.isEmpty())
        return nullptr;
    for (const auto &d : m_store->definitions())
        if (d.id == entry.definitionId)
            return &d;
    return nullptr;
}

QString SavedProfilesModel::detail(const SavedProfileEntry &entry) const
{
    if (entry.origin == Origin::Model)
        return tr("%1. Opens with the default look until it is saved here")
            .arg(pipes(int(entry.links.size())));
    const auto *d = definition(entry);
    if (!d)
        return {};
    QStringList parts;
    const QString units =
        d->horizontalUnits.isEmpty() ? QString() : QStringLiteral(" ") + d->horizontalUnits;
    if (d->kind == ProfileKind::Network) {
        parts << pipes(int(d->networkLinks.size()));
    } else {
        double length = 0.0;
        for (qsizetype i = 1; i < d->scenePolyline.size(); ++i)
            length += QLineF(d->scenePolyline[i - 1], d->scenePolyline[i]).length();
        parts << number(length, length >= 10.0 ? 0 : 1) + units;
        const int scalars =
            int(std::count_if(d->series.cbegin(), d->series.cend(), [](const auto &s) {
                return s.role == ProfileSection::SeriesRole::Scalar;
            }));
        if (scalars > 0)
            parts << (scalars == 1 ? tr("1 scalar") : tr("%1 scalars").arg(scalars));
    }
    if (d->view) {
        if (!d->view->markerShown)
            parts << tr("marker off");
        else if (std::isfinite(d->view->markerStation))
            parts << tr("marker at %1").arg(number(d->view->markerStation, 1) +
                                            (d->kind == ProfileKind::Section ? units : QString()));
        else
            parts << tr("marker on");
    }
    return parts.join(QStringLiteral(", "));
}

QString SavedProfilesModel::savedText(const SavedProfileEntry &entry) const
{
    if (entry.origin == Origin::Model)
        return tr("Listed in the model");
    const auto *d = definition(entry);
    if (!d || !d->savedAt.isValid())
        return {};
    const QDateTime local = d->savedAt.toLocalTime();
    if (local.date() == QDate::currentDate())
        return tr("Saved today at %1").arg(local.time().toString(QStringLiteral("HH:mm")));
    return tr("Saved %1").arg(local.date().toString(QStringLiteral("d MMM yyyy")));
}

QVariant SavedProfilesModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_entries.size())
        return {};
    const auto &e = m_entries[index.row()];
    switch (role) {
    case Qt::DisplayRole:
    case NameRole:
        return e.name;
    case Qt::ToolTipRole:
        return detail(e);
    case KindRole:
        return int(e.kind);
    case KindLabelRole:
        return e.kind == ProfileKind::Section ? tr("2D section") : tr("1D network");
    case OriginRole:
        return int(e.origin);
    case DetailRole:
        return detail(e);
    case SavedRole:
        return savedText(e);
    case DefinitionIdRole:
        return e.definitionId;
    default:
        return {};
    }
}

bool SavedProfilesModel::nameTaken(const QString &name, int exceptRow) const
{
    for (int row = 0; row < m_entries.size(); ++row)
        if (row != exceptRow && m_entries[row].name == name)
            return true;
    return false;
}

bool SavedProfilesModel::writeModel(const std::function<void(QList<ModelProfile> &)> &edit,
                                    QString *error)
{
    if (!m_model.read || !m_model.write)
        return fail(error, tr("Open the model to change the profiles saved in it."));
    auto profiles = m_model.read();
    edit(profiles);
    return m_model.write(profiles, error);
}

bool SavedProfilesModel::rename(int row, const QString &name, QString *error)
{
    if (row < 0 || row >= m_entries.size())
        return fail(error, tr("Choose a profile to rename."));
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return fail(error, tr("The profile needs a name."));
    const auto e = m_entries[row];
    if (trimmed == e.name)
        return true;
    if (nameTaken(trimmed, row))
        return fail(error, tr("Another saved profile is called %1.").arg(trimmed));
    if (e.origin != Origin::Project &&
        !writeModel(
            [&](QList<ModelProfile> &profiles) {
                for (auto &profile : profiles)
                    if (profile.name == e.name)
                        profile.name = trimmed;
            },
            error))
        return false;
    if (const auto *d = definition(e)) {
        auto renamed = *d;
        renamed.title = trimmed;
        if (!m_store->saveDefinition(renamed, error))
            return false;
    }
    refresh();
    return true;
}

bool SavedProfilesModel::duplicate(int row, QString *error, QString *copyName)
{
    if (row < 0 || row >= m_entries.size())
        return fail(error, tr("Choose a profile to duplicate."));
    const auto e = m_entries[row];
    QString name = tr("%1 (copy)").arg(e.name);
    for (int n = 2; nameTaken(name, -1); ++n)
        name = tr("%1 (copy %2)").arg(e.name).arg(n);
    if (e.kind == ProfileKind::Network &&
        !writeModel([&](QList<ModelProfile> &profiles) { profiles.append({name, e.links}); },
                    error))
        return false;
    if (const auto *d = definition(e)) {
        auto copy = *d;
        copy.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        copy.title = name;
        if (!m_store->saveDefinition(copy, error))
            return false;
    }
    refresh();
    if (copyName)
        *copyName = name;
    return true;
}

bool SavedProfilesModel::remove(int row, QString *error)
{
    if (row < 0 || row >= m_entries.size())
        return fail(error, tr("Choose a profile to delete."));
    const auto e = m_entries[row];
    if (e.origin != Origin::Project &&
        !writeModel(
            [&](QList<ModelProfile> &profiles) {
                profiles.removeIf([&](const ModelProfile &p) { return p.name == e.name; });
            },
            error))
        return false;
    if (!e.definitionId.isEmpty() && m_store)
        m_store->removeDefinition(e.definitionId);
    refresh();
    return true;
}

void SavedProfilesFilter::setKind(std::optional<ProfileKind> kind)
{
    m_kind = kind;
    invalidateFilter();
}

void SavedProfilesFilter::setText(const QString &text)
{
    m_text = text.trimmed();
    invalidateFilter();
}

bool SavedProfilesFilter::filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const
{
    const QModelIndex index = sourceModel()->index(sourceRow, 0, sourceParent);
    if (m_kind && index.data(SavedProfilesModel::KindRole).toInt() != int(*m_kind))
        return false;
    return m_text.isEmpty() || index.data(SavedProfilesModel::NameRole)
                                   .toString()
                                   .contains(m_text, Qt::CaseInsensitive);
}

} // namespace openswmmvis::project
