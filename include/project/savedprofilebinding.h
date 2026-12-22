/**
 * @file      savedprofilebinding.h
 * @brief     Ties an open profile (2D section or 1D network) to its entry in the project's saved
 *            profiles: Save, Save as new, live updates, Revert, and renames or deletions made
 *            elsewhere.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#ifndef OPENSWMMVIS_SAVEDPROFILEBINDING_H
#define OPENSWMMVIS_SAVEDPROFILEBINDING_H

#include "plot/profilesectionseries.h"

#include <QObject>
#include <QPointer>

#include <functional>

class ProfileSectionStore;

namespace openswmmvis::project
{
/**
 * @brief The controller between one open profile and the store.
 *
 * The profile view supplies two functions: one that reads what it shows as a definition, one that
 * shows a definition. An unsaved profile stays out of the store. Once saved (or opened from a
 * saved entry) the profile updates its entry as it is edited (captureChanged()), and Revert
 * returns both to the last Save. The binding owns the saved name: it replaces the title the view
 * reports, follows a rename made elsewhere (renamed()), and an entry deleted elsewhere leaves the
 * profile unsaved.
 */
class SavedProfileBinding : public QObject
{
    Q_OBJECT
public:
    /** @brief What the profile shows, as a definition (its ID and title are replaced). */
    using Capture = std::function<ProfileSection::Definition()>;
    /** @brief Show a definition; false with a reason leaves the profile as it was. */
    using Apply = std::function<bool(const ProfileSection::Definition &, QString *)>;

    /**
     * @param[in] store The project's saved profiles; null disables saving and opening.
     * @param[in] capture Reads the profile; called on every write.
     * @param[in] apply Shows an entry (open and revert).
     */
    SavedProfileBinding(ProfileSectionStore *store, Capture capture, Apply apply,
                        QObject *parent = nullptr);

    [[nodiscard]] bool hasStore() const { return !m_store.isNull(); }
    /** @brief True while the profile has an entry in the store. */
    [[nodiscard]] bool isSaved() const { return !m_id.isEmpty(); }
    /** @return The entry's ID; empty while unsaved. */
    [[nodiscard]] QString savedId() const { return m_id; }
    /** @return The entry's name; empty while unsaved. */
    [[nodiscard]] QString savedName() const { return m_name; }
    /** @brief True while there is a saved state to go back to. */
    [[nodiscard]] bool canRevert() const { return isSaved(); }

    /**
     * @brief Show the saved entry @p id and tie the profile to it. Nothing is written, so opening
     * does not mark the project changed; the entry is the revert point.
     * @return False (profile untouched) for an unknown ID, no store, or a refused apply.
     */
    bool open(const QString &id, QString *error = nullptr);
    /**
     * @brief Save the profile as a new entry under @p name (trimmed, not empty) and a new ID, and
     * tie the profile to it: the first Save, and Save as new for a saved profile.
     */
    bool saveAs(const QString &name, QString *error = nullptr);
    /**
     * @brief Write a saved profile and make this its revert point.
     * @return False while unsaved (ask for a name, then saveAs()) or when the store refuses.
     */
    bool save(QString *error = nullptr);
    /** @brief Show the revert point again and write it, keeping the current name. */
    bool revert(QString *error = nullptr);
    /** @brief Rename the entry (trimmed, not empty). */
    bool rename(const QString &name, QString *error = nullptr);
    /**
     * @brief The profile was edited: a saved profile writes its entry. Ignored while unsaved and
     * while the binding is showing an entry.
     */
    void captureChanged();

signals:
    /** @brief The profile became saved or unsaved, moved to another entry, or was renamed. */
    void bindingChanged();
    /** @brief The entry was renamed elsewhere; the profile should show @p name. */
    void renamed(const QString &name);
    /** @brief A live update was refused by the store. */
    void saveFailed(const QString &error);

private:
    ProfileSection::Definition current() const;
    const ProfileSection::Definition *entry(const QString &id) const;
    bool write(const ProfileSection::Definition &definition, QString *error);
    bool show(const ProfileSection::Definition &definition, QString *error);
    void onStoreChanged();

    QPointer<ProfileSectionStore> m_store;
    Capture m_capture;
    Apply m_apply;
    QString m_id;
    QString m_name;
    ProfileSection::Definition m_revertPoint;
    bool m_writing = false;
    bool m_applying = false;
};

} // namespace openswmmvis::project

#endif // OPENSWMMVIS_SAVEDPROFILEBINDING_H
