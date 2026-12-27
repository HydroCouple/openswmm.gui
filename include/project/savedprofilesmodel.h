/**
 * @file      savedprofilesmodel.h
 * @brief     The Saved profiles manager's model: one row per saved profile (the project's and the
 *            model's [PROFILES]), its kind, detail and saved-time lines, and rename, duplicate and
 *            delete acting where each profile is saved; plus the kind and name filter.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#ifndef OPENSWMMVIS_SAVEDPROFILESMODEL_H
#define OPENSWMMVIS_SAVEDPROFILESMODEL_H

#include "project/savedprofiles.h"

#include <QAbstractListModel>
#include <QPointer>
#include <QSortFilterProxyModel>

#include <functional>
#include <optional>

class ProfileSectionStore;

namespace openswmmvis::project
{
/** @brief The model's [PROFILES], read and written through functions (in the app, the engine). */
struct ModelProfilesAccess {
    std::function<QList<ModelProfile>()> read;
    /** @brief Replace every model profile; false with a reason when the model refuses. */
    std::function<bool(const QList<ModelProfile> &, QString *)> write;
};

/**
 * @brief Rows of savedProfileEntries() over the store and the model, refreshed when the store
 * changes (and after its own model edits).
 */
class SavedProfilesModel : public QAbstractListModel
{
    Q_OBJECT
public:
    enum Role {
        NameRole = Qt::UserRole + 1,
        KindRole,         // int(ProfileSection::ProfileKind)
        KindLabelRole,    // "2D section" or "1D network"
        OriginRole,       // int(SavedProfileEntry::Origin)
        DetailRole,       // length or pipes, scalars, marker
        SavedRole,        // "Saved today at 19:04", "Saved 19 Dec 2026", "Listed in the model"
        DefinitionIdRole, // the project entry's ID; empty for a model-only profile
    };

    SavedProfilesModel(ProfileSectionStore *store, ModelProfilesAccess model,
                       QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    /** @brief The row's entry; a default entry for a row out of range. */
    [[nodiscard]] SavedProfileEntry entry(int row) const;
    /** @brief Rows of one kind, or all rows for nullopt. */
    [[nodiscard]] int count(std::optional<ProfileSection::ProfileKind> kind) const;
    /** @brief Read the store and the model again (the model's [PROFILES] changed elsewhere). */
    void refresh();

    /**
     * @brief Rename the row's profile where it is saved (project, model or both). The name is
     * trimmed; a blank name or one another row already has is refused.
     */
    bool rename(int row, const QString &name, QString *error = nullptr);
    /**
     * @brief Copy the row's profile under "<name> (copy)" (then "(copy 2)", ...): a section in the
     * project, a network profile in the project and the model, a model-only one in the model.
     * @param[out] copyName Optional: the copy's name.
     */
    bool duplicate(int row, QString *error = nullptr, QString *copyName = nullptr);
    /** @brief Delete the row's profile everywhere it is saved. */
    bool remove(int row, QString *error = nullptr);

private:
    const ProfileSection::Definition *definition(const SavedProfileEntry &entry) const;
    bool nameTaken(const QString &name, int exceptRow) const;
    bool writeModel(const std::function<void(QList<ModelProfile> &)> &edit, QString *error);
    QString detail(const SavedProfileEntry &entry) const;
    QString savedText(const SavedProfileEntry &entry) const;

    QPointer<ProfileSectionStore> m_store;
    ModelProfilesAccess m_model;
    QVector<SavedProfileEntry> m_entries;
};

/** @brief The manager's filter: one kind or all, and a case-insensitive find on the name. */
class SavedProfilesFilter : public QSortFilterProxyModel
{
    Q_OBJECT
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;
    void setKind(std::optional<ProfileSection::ProfileKind> kind);
    void setText(const QString &text);

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    std::optional<ProfileSection::ProfileKind> m_kind;
    QString m_text;
};

} // namespace openswmmvis::project

#endif // OPENSWMMVIS_SAVEDPROFILESMODEL_H
