/**
 * @file      applypatchdialog.h
 * @brief     History › Apply patch… (screen 04, G10; screen 18, G17/G18): a patch, or a series
 *            of patches, checked against the working copy, its conflict mode, how renamed
 *            objects are matched, a dry run preview, the changes and a card per conflict.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The dialog shows a PatchSeriesModel, one patch at a time (M-3), and writes the answers back
 * to the patch's PatchApplyModel; the models decide each object's status, the counts, the note
 * and whether Apply and commit is allowed. A single patch is a series of one, and the strip of
 * patches shows only for a series. The match row sets the series' ID map, matching by location
 * and its tolerance, an ambiguous match's card picks a candidate: each change asks the caller
 * for a new check (PatchSeriesModel::matchingChanged). Accepting the dialog leaves the apply to
 * the caller (the series' mode, resolutions and matching say how).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef APPLYPATCHDIALOG_H
#define APPLYPATCHDIALOG_H

#include "history/engineobjectdescriber.h"

#include <QColor>
#include <QDialog>
#include <QHash>
#include <QPointer>

class QAbstractButton;
class QButtonGroup;
class QCheckBox;
class QFrame;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListView;
class QPushButton;
class QSortFilterProxyModel;
class QToolButton;
class QVBoxLayout;

namespace openswmmvis::history
{
class PatchApplyModel;
class PatchSeriesModel;
}

namespace openswmmvis::ui
{

class PatchPreviewView;

class ApplyPatchDialog : public QDialog
{
    Q_OBJECT

public:
    /// One patch: a series of one, which takes @p model as its child.
    explicit ApplyPatchDialog(history::PatchApplyModel *model, QWidget *parent = nullptr);
    /// Patches applied in order (screen 18).
    explicit ApplyPatchDialog(history::PatchSeriesModel *series, QWidget *parent = nullptr);

    history::PatchSeriesModel *series() const;

    /// The patch's file name, and the labels of its revisions in this project ("R5"); a label
    /// left empty shows the start of the revision's ID.
    void setPatchFile(const QString &fileName, const QString &fromLabel = {},
                      const QString &toLabel = {});
    /// The working copy's scenario as the cards name it ("Alt B: green infrastructure"), and its
    /// lane color for the dot.
    void setTarget(const QString &title, const QColor &lane = {});
    void setNetwork(const history::NetworkSketch &network);
    /// Where the target's value of object @p kind / @p id came from, under its conflict cards:
    /// "Alt B changed it in R6 (openswmm.mcp for Caleb: underdrain tie-in)." Kept by object, as
    /// the strict and the three-way check number their changes apart.
    void setOrigin(const QString &kind, const QString &id, const QString &text);

    /// Write the check as Markdown (Save report…).
    bool saveReport(const QString &path) const;
    QPushButton *applyButton() const { return mApply; }

private:
    void build();
    /// Show the series' current patch: the list, preview and cards follow its model.
    void showCurrent();
    /// A button per patch, on a new series; their text and look follow refreshStrip().
    void rebuildStrip();
    void refreshStrip();
    /// The match row from the series' matching.
    void refreshMatching();
    void chooseIdMap();
    void setTolerance();
    void saveMatchesAs();
    /// The header, the mode tooltips, the preview caption and After applying.
    void showPatch();
    /// A card per conflicting change; on a new patch only, so answers being typed survive.
    void rebuildCards();
    void refresh();
    void applyTheme();
    QFrame *conflictCard(int change);
    /// An ambiguous match: its candidates and "Skip this change".
    QFrame *candidateCard(int change);
    /// An object matched by ID or the map far from where the patch has it.
    QFrame *farCard(int row);
    /// "kind\nid" of an object in the target.
    static QString originKey(const QString &kind, const QString &id);
    /// The origin kept for @p change's object, on its card.
    void showOrigin(int change);
    void saveReportAs();

    QPointer<history::PatchSeriesModel> mSeries;
    QPointer<history::PatchApplyModel> mModel; ///< The series' current patch.
    QString mFileName;
    QString mFromLabel;
    QString mToLabel;
    QString mTargetTitle;
    QColor mLane;

    QLabel *mTitle = nullptr;
    QLabel *mSubtitle = nullptr;
    QLabel *mTarget = nullptr;
    QButtonGroup *mModes = nullptr;
    QLabel *mModeHelp = nullptr;
    QLabel *mCleanChip = nullptr;
    QLabel *mAlreadyChip = nullptr;
    QLabel *mSkippedChip = nullptr;
    QLabel *mConflictChip = nullptr;
    QWidget *mMatchRow = nullptr;
    QLabel *mIdMap = nullptr;
    QToolButton *mIdMapClear = nullptr;
    QCheckBox *mByLocation = nullptr;
    QLineEdit *mTolerance = nullptr;
    QLabel *mToleranceUnits = nullptr;
    QPushButton *mSaveMatches = nullptr;
    QWidget *mStrip = nullptr;
    QHBoxLayout *mStripLayout = nullptr;
    QVector<QPushButton *> mStripButtons;
    QLabel *mChangesHeading = nullptr;
    QLabel *mNotChecked = nullptr;
    QSortFilterProxyModel *mProxy = nullptr;
    PatchPreviewView *mPreview = nullptr;
    QListView *mList = nullptr;
    QVBoxLayout *mCards = nullptr;
    QHash<int, QFrame *> mCardOf; ///< By change index.
    QVector<QFrame *> mFarCards;
    QHash<QString, QString> mOriginOf; ///< By originKey.
    QFrame *mAfter = nullptr;
    QLabel *mAfterText = nullptr;
    QLabel *mNote = nullptr;
    QPushButton *mApply = nullptr;
};

} // namespace openswmmvis::ui

#endif // APPLYPATCHDIALOG_H
