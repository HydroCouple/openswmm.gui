/**
 * @file      switchscenariodialog.h
 * @brief     History › Switch scenario…: load another scenario into the working copy (a small
 *            dialog in the style of screen 02).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef SWITCHSCENARIODIALOG_H
#define SWITCHSCENARIODIALOG_H

#include <QDialog>
#include <QHash>

class QAbstractItemModel;
class QButtonGroup;
class QCheckBox;
class QFrame;
class QLabel;
class QGroupBox;
class QLineEdit;
class QListView;
class QPushButton;
class QRadioButton;

namespace openswmmvis::ui
{

class SwitchScenarioDialog : public QDialog
{
    Q_OBJECT

public:
    /// What to do with the working copy's uncommitted changes before switching; None when it
    /// has none, or when the scenario starts at its base, so the changes come along.
    enum class Uncommitted { None, Commit, Park, Discard };

    /// A view saved with a scenario's head (G16).
    struct ViewOffer {
        QString revision; ///< "R5"
        /// "Saved by Ada Modeler, Dec 16: 6 layers with their styles and labels, and the map
        /// extent."
        QString detail;
    };

    /// @p scenarios: the project's ScenarioListModel, shared with the Scenarios dock.
    explicit SwitchScenarioDialog(QAbstractItemModel *scenarios, QWidget *parent = nullptr);

    /// Select the scenario named @p name.
    void setScenario(const QString &name);
    /// Ask what to do with @p count uncommitted changes on @p scenario (empty when the working
    /// copy is on no scenario), based on revision @p baseRevision; @p draft fills the commit
    /// message. The question shows for a scenario whose head is another revision.
    void setUncommitted(int count, const QString &scenario, const QString &baseRevision,
                        const QString &draft);
    /// The views saved with scenario heads, by revision ID. A scenario whose head has one offers
    /// to restore it, checked.
    void setViewOffers(const QHash<QString, ViewOffer> &offers);

    /// The selected scenario; empty when none, or when it is the current one.
    QString scenario() const;
    Uncommitted uncommitted() const;
    QString commitMessage() const;
    /// Restore the view saved with the selected scenario's head: offered and checked.
    bool restoreView() const;
    QPushButton *switchButton() const { return mSwitch; }

private:
    void validate();
    void applyTheme();

    int mUncommitted = 0;
    QString mBaseRevision;
    QListView *mList = nullptr;
    QGroupBox *mChanges = nullptr;
    QButtonGroup *mChoice = nullptr;
    QRadioButton *mCommit = nullptr;
    QLineEdit *mMessage = nullptr;
    QHash<QString, ViewOffer> mOffers;
    QString mOfferedHead; ///< The head the restore box describes.
    QFrame *mViewBox = nullptr;
    QCheckBox *mRestoreView = nullptr;
    QLabel *mViewDetail = nullptr;
    QPushButton *mSwitch = nullptr;
};

} // namespace openswmmvis::ui

#endif // SWITCHSCENARIODIALOG_H
