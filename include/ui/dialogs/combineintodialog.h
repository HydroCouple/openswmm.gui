/**
 * @file      combineintodialog.h
 * @brief     History › Combine into… (screen 13, G13).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef COMBINEINTODIALOG_H
#define COMBINEINTODIALOG_H

#include <QDialog>
#include <QHash>
#include <QList>
#include <QPointer>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QTableView;
class QVBoxLayout;
class QWidget;

namespace openswmmvis::history
{
class CombinePlanModel;
}

namespace openswmmvis::ui
{

/**
 * @brief Combine one scenario into another: the objects either side changed, how each combines,
 *   and the answers to its conflicts.
 * @details The dialog shows a CombinePlanModel: the pickers set its pair, the table lists its
 *   rows, the details pane shows the selected object with its conflicts, and the answers go back
 *   to the model. The engine work is the caller's: it starts the combine once the banner's
 *   question about uncommitted changes is answered (continueRequested, or at once when there is
 *   none) and whenever the model asks (checkNeeded), and commits it on combineRequested.
 */
class CombineIntoDialog : public QDialog
{
    Q_OBJECT

public:
    /// What happens to the working copy's uncommitted changes before the switch.
    enum class Uncommitted { Commit, Park, Discard };

    explicit CombineIntoDialog(history::CombinePlanModel *model, QWidget *parent = nullptr);

    /// The working copy's scenario (or its revision, "R5") and its uncommitted changes: with
    /// some, the banner asks what happens to them, and nothing starts until Continue.
    void setWorkingCopy(const QString &open, int uncommitted, const QString &draft);
    /// The banner's question is answered: it says where combining happens.
    void setStarted();
    bool isStarted() const { return mStarted; }
    Uncommitted uncommitted() const;
    QString commitMessage() const;
    /// The engine is at work; @p what is the note meanwhile ("Combining Alt A into Baseline…").
    void setBusy(bool busy, const QString &what = {});
    /// Where a conflict's values came from: "Baseline changed it in R2 (…)."
    void setOrigin(const QString &kind, const QString &id, const QString &text);
    void selectObject(const QString &kind, const QString &id);
    /// The selected object's ID; empty when none.
    QString selectedObject() const { return mSelectedId; }
    QPushButton *combineButton() const { return mCombine; }
    QTableView *table() const { return mTable; }

signals:
    /// Continue: the banner's answer about uncommitted changes is in uncommitted().
    void continueRequested();
    /// Combine and commit.
    void combineRequested();

private:
    void fillPickers();
    /// A picker changed: the model takes the pair; one scenario on both sides swaps them.
    void pick(QComboBox *changed);
    void showDetail();
    QFrame *conflictCard(int conflict, bool first);
    void showOrigins();
    void refresh();
    void applyTheme();

    QPointer<history::CombinePlanModel> mModel;
    QLabel *mTitle = nullptr;
    QLabel *mSubtitle = nullptr;
    QComboBox *mSource = nullptr;
    QComboBox *mTarget = nullptr;
    QLabel *mCommon = nullptr;
    QLabel *mCleanChip = nullptr;
    QLabel *mDecisionChip = nullptr;
    QLabel *mResolvedChip = nullptr;
    QLabel *mAdjacentChip = nullptr;
    QLabel *mByLineChip = nullptr;
    QFrame *mBanner = nullptr;
    QLabel *mBannerIcon = nullptr;
    QLabel *mBannerText = nullptr;
    QWidget *mBannerChoices = nullptr;
    QRadioButton *mCommitFirst = nullptr;
    QLineEdit *mCommitMessage = nullptr;
    QRadioButton *mPark = nullptr;
    QRadioButton *mDiscard = nullptr;
    QPushButton *mContinue = nullptr;
    QTableView *mTable = nullptr;
    QLabel *mDetailTitle = nullptr;
    QLabel *mDetailChip = nullptr;
    QLabel *mDetailSummary = nullptr;
    QVBoxLayout *mCards = nullptr;
    QList<QFrame *> mCardList;
    QFrame *mWarnings = nullptr;
    QLabel *mWarningsText = nullptr;
    QFrame *mMethodCard = nullptr;
    QLabel *mMethodText = nullptr;
    QCheckBox *mRunAfter = nullptr;
    QLabel *mNote = nullptr;
    QPushButton *mCombine = nullptr;
    QString mSelectedKind;
    QString mSelectedId;
    QHash<QString, QString> mOriginOf; ///< "kind\nid" to where its values came from
    QString mOpen;
    int mUncommitted = 0;
    bool mStarted = false;
    bool mBusy = false;
    QString mBusyText;
};

} // namespace openswmmvis::ui

#endif // COMBINEINTODIALOG_H
