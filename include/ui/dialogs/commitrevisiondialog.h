/**
 * @file      commitrevisiondialog.h
 * @brief     Commit revision (screen 03): message, changes, author, model check and options.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * A view: the caller fills it from the scenario service and the model check, and reads the
 * message and options back when it is accepted. It calls no engine.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef COMMITREVISIONDIALOG_H
#define COMMITREVISIONDIALOG_H

#include "history/changesetmodel.h"
#include "history/scenariohistory.h"

#include <QDialog>

class QCheckBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListView;
class QPlainTextEdit;
class QPushButton;
class QStandardItemModel;

namespace openswmmvis::ui
{

class CommitRevisionDialog : public QDialog
{
    Q_OBJECT

public:
    explicit CommitRevisionDialog(QWidget *parent = nullptr);

    /// "Alt A", "R7", "R5"; an empty @p scenario or @p baseRevision for the first revision.
    void setTarget(const QString &scenario, const QString &newRevision,
                   const QString &baseRevision);
    /// The objects the revision records, one row each.
    void setChanges(const QVector<history::ObjectChange> &objects);
    /// The journal's edits that stand, in order: Summary joins them with "; ", Details lists
    /// them when there are several.
    void setDraft(const QStringList &edits);
    /// Confirm undoing @p revision ("R4") instead, whose message starts with @p summary.
    /// Summary takes the engine's message, Revert "<summary>"; the options are hidden.
    void setUndo(const QString &revision, const QString &summary);
    void setActor(const history::Actor &actor);
    /// What the model check found; the banner shows when it found anything.
    void setModelCheck(int errors, int warnings, const QString &firstMessage);
    /// Offer "Save the current view with this revision", which holds @p summary ("6 layers with
    /// their styles and labels, and the map extent"); an empty @p summary hides the offer.
    void setViewSummary(const QString &summary);
    void setSaveView(bool save);

    /// Summary, then Details after a blank line when there are any.
    QString message() const;
    bool runAfterCommit() const;
    /// Save the current view with the revision: checked, and offered.
    bool saveView() const;
    /// The milestone to tag the revision with; empty unless Mark as a milestone is checked.
    QString milestoneName() const;
    QPushButton *commitButton() const { return mCommit; }

private:
    void updateHeader();
    void updateCommitButton();
    void applyTheme();

    QString mScenario;
    QString mNewRevision;
    QString mBaseRevision;
    QString mUndoRevision; ///< Empty for a commit.
    QString mUndoSummary;
    int mObjectCount = 0;

    QLabel *mTitle = nullptr;
    QLabel *mSubtitle = nullptr;
    QLineEdit *mSummary = nullptr;
    QPlainTextEdit *mDetails = nullptr;
    QLabel *mDraftHint = nullptr;
    QListView *mChanges = nullptr;
    QStandardItemModel *mChangeRows = nullptr;
    QLabel *mAuthor = nullptr;
    QLabel *mMadeWith = nullptr;
    QFrame *mBanner = nullptr;
    QLabel *mBannerIcon = nullptr;
    QLabel *mBannerText = nullptr;
    QWidget *mView = nullptr;
    QFrame *mViewBox = nullptr;
    QCheckBox *mSaveView = nullptr;
    QLabel *mViewHint = nullptr;
    QWidget *mOptions = nullptr;
    QCheckBox *mRunAfter = nullptr;
    QCheckBox *mMilestone = nullptr;
    QLineEdit *mMilestoneName = nullptr;
    QPushButton *mCommit = nullptr;
};

} // namespace openswmmvis::ui

#endif // COMMITREVISIONDIALOG_H
