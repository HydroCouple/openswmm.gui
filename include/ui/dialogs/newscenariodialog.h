/**
 * @file      newscenariodialog.h
 * @brief     New scenario from this run… (screen 02): name a scenario at the revision a run used,
 *            or at the latest revision of that revision's scenario, and optionally switch to it.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef NEWSCENARIODIALOG_H
#define NEWSCENARIODIALOG_H

#include <QDialog>

class QButtonGroup;
class QCheckBox;
class QFrame;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;

namespace openswmmvis::history
{
struct State;
}

namespace openswmmvis::ui
{

class NewScenarioDialog : public QDialog
{
    Q_OBJECT

public:
    /// What to do with the working copy's uncommitted changes before switching; None when it has
    /// none, when the dialog does not switch, or when the scenario starts at the working copy's
    /// base, so the changes come along.
    enum class Uncommitted { None, Commit, Park, Discard };

    explicit NewScenarioDialog(QWidget *parent = nullptr);

    /// The run card and the Start from choices for run @p runId of @p state: the revision the
    /// run used, and the head of the scenario whose line holds that revision when it is newer.
    void setRun(const history::State &state, const QString &runId);
    /// Start from the working copy instead (History › New scenario…): the revision it is based
    /// on, with no run card and no baseline; its uncommitted changes come along on a switch.
    void setSource(const history::State &state);
    /// Names a new scenario cannot take: the project's scenarios and milestones.
    void setTakenNames(const QStringList &names);
    /// Ask what to do with @p count uncommitted changes on @p scenario (empty when the working
    /// copy is on no scenario), based on revision @p baseRevision; @p draft fills the commit
    /// message. The question shows when the dialog switches to a scenario starting elsewhere.
    void setUncommitted(int count, const QString &scenario, const QString &baseRevision,
                        const QString &draft);

    QString name() const;
    QString description() const;
    /// The revision the scenario starts at; empty without a run revision.
    QString startRevision() const;
    Uncommitted uncommitted() const;
    QString commitMessage() const;
    bool keepRunAsBaseline() const;
    bool switchNow() const;
    QPushButton *createButton() const { return mCreate; }

private:
    QLabel *mTitle = nullptr;
    void validate();
    void applyTheme();

    bool mCompleted = false;
    QString mRunRevision;
    QString mLatestRevision;
    QStringList mTaken;
    int mUncommitted = 0;
    QString mBaseRevision;
    QFrame *mCard = nullptr;
    QLabel *mCardIcon = nullptr;
    QLabel *mRunTitle = nullptr;
    QLabel *mRunDetail = nullptr;
    QLabel *mRunRevisionLine = nullptr;
    QLineEdit *mName = nullptr;
    QLabel *mNameProblem = nullptr;
    QPlainTextEdit *mDescription = nullptr;
    QRadioButton *mFromRun = nullptr;
    QRadioButton *mFromLatest = nullptr;
    QGroupBox *mChanges = nullptr;
    QButtonGroup *mChoice = nullptr;
    QRadioButton *mCommit = nullptr;
    QLineEdit *mMessage = nullptr;
    QCheckBox *mKeepBaseline = nullptr;
    QCheckBox *mSwitch = nullptr;
    QPushButton *mCreate = nullptr;
};

} // namespace openswmmvis::ui

#endif // NEWSCENARIODIALOG_H
