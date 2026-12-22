/**
 * @file      applypatchdialog.h
 * @brief     History › Apply patch… (screen 04, G10): a patch checked against the working copy,
 *            its conflict mode, a dry run preview, the changes and a card per conflict.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The dialog shows a PatchApplyModel and writes the answers back to it; the model decides each
 * object's status, the counts, the note and whether Apply and commit is allowed. Accepting it
 * leaves the apply to the caller (the model's mode and resolutions say how).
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
class QFrame;
class QLabel;
class QListView;
class QPushButton;
class QVBoxLayout;

namespace openswmmvis::history
{
class PatchApplyModel;
}

namespace openswmmvis::ui
{

class PatchPreviewView;

class ApplyPatchDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ApplyPatchDialog(history::PatchApplyModel *model, QWidget *parent = nullptr);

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
    /// The header, the mode tooltips, the preview caption and After applying.
    void showPatch();
    /// A card per conflicting change; on a new patch only, so answers being typed survive.
    void rebuildCards();
    void refresh();
    void applyTheme();
    QFrame *conflictCard(int change);
    /// "kind\nid" of an object in the target.
    static QString originKey(const QString &kind, const QString &id);
    /// The origin kept for @p change's object, on its card.
    void showOrigin(int change);
    void saveReportAs();

    QPointer<history::PatchApplyModel> mModel;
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
    PatchPreviewView *mPreview = nullptr;
    QListView *mList = nullptr;
    QVBoxLayout *mCards = nullptr;
    QHash<int, QFrame *> mCardOf;      ///< By change index.
    QHash<QString, QString> mOriginOf; ///< By originKey.
    QFrame *mAfter = nullptr;
    QLabel *mAfterText = nullptr;
    QLabel *mNote = nullptr;
    QPushButton *mApply = nullptr;
};

} // namespace openswmmvis::ui

#endif // APPLYPATCHDIALOG_H
