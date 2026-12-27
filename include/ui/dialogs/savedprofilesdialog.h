/**
 * @file      savedprofilesdialog.h
 * @brief     The Saved profiles manager: every profile saved in the project (2D sections and 1D
 *            network profiles) and in the model's [PROFILES], with Open, Rename, Duplicate and
 *            Delete, the kind filters, find, and the project's reopen setting.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#ifndef OPENSWMMVIS_SAVEDPROFILESDIALOG_H
#define OPENSWMMVIS_SAVEDPROFILESDIALOG_H

#include "project/savedprofilesmodel.h"

#include <QDialog>

#include <optional>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListView;
class QPushButton;
class QToolButton;

namespace openswmmvis::ui
{
/**
 * @brief A non-modal window over SavedProfilesModel. Opening is the app's job: the window asks
 * for it with openRequested(). Rename, Duplicate and Delete act through the model.
 */
class SavedProfilesDialog : public QDialog
{
    Q_OBJECT
public:
    /**
     * @param[in] store The project's saved profiles (borrowed).
     * @param[in] model The model's [PROFILES], read and written through functions.
     * @param[in] projectFile The project file the profiles are kept in; empty while unsaved.
     */
    SavedProfilesDialog(ProfileSectionStore *store, project::ModelProfilesAccess model,
                        const QString &projectFile, QWidget *parent = nullptr);

    [[nodiscard]] project::SavedProfilesModel *model() const { return m_model; }
    /** @brief Show the project's reopen setting (no signal). */
    void setReopen(bool reopen);
    [[nodiscard]] bool reopen() const;
    /** @brief List only profiles of @p kind (all for none), as the filter buttons do. */
    void showKind(std::optional<ProfileSection::ProfileKind> kind);
    /** @brief Show the project file the profiles are kept in. */
    void setProjectFile(const QString &projectFile);

    /** @brief Rename the selected profile (the Rename button asks for the name first). */
    bool renameSelected(const QString &name);
    /** @brief Duplicate the selected profile and select the copy. */
    bool duplicateSelected();
    /** @brief Delete the selected profile (the Delete button asks first). */
    bool removeSelected();

signals:
    /** @brief Open this profile (the Open button, a double click or Return). */
    void openRequested(const openswmmvis::project::SavedProfileEntry &entry);
    /** @brief The reopen setting was changed here. */
    void reopenChanged(bool reopen);

private:
    [[nodiscard]] int selectedRow() const;
    void selectName(const QString &name);
    void refreshCounts();
    void refreshButtons();
    void report(const QString &title, const QString &error);

    project::SavedProfilesModel *m_model = nullptr;
    project::SavedProfilesFilter *m_filter = nullptr;
    QLabel *m_project = nullptr;
    QLineEdit *m_find = nullptr;
    QToolButton *m_all = nullptr;
    QToolButton *m_network = nullptr;
    QToolButton *m_section = nullptr;
    QListView *m_list = nullptr;
    QLabel *m_count = nullptr;
    QPushButton *m_open = nullptr;
    QPushButton *m_rename = nullptr;
    QPushButton *m_duplicate = nullptr;
    QPushButton *m_delete = nullptr;
    QCheckBox *m_reopen = nullptr;
    QString m_keptName; // selection kept across a refresh
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_SAVEDPROFILESDIALOG_H
