/**
 * @file      exportpatchdialog.h
 * @brief     History › Export patch…: the changes between two states of the project, written as
 *            a patch file another project can apply.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * From and To list the working copy's base and the working copy, then the scenarios, the
 * milestones and the revisions, newest first. The caller asks where to save the file. With
 * "One patch per revision" (screen 17, G17) the dialog lists the patches the engine would write,
 * one per revision on To's first-parent line after From, and takes a folder instead; the
 * working copy's uncommitted changes are never in a series (owner, M-1).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef EXPORTPATCHDIALOG_H
#define EXPORTPATCHDIALOG_H

#include <QDialog>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableView;

namespace openswmmvis::history
{
class ExportSeriesModel;
struct State;
}

namespace openswmmvis::ui
{

class ExportPatchDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ExportPatchDialog(QWidget *parent = nullptr);

    /// Fill From and To from @p state; From starts at the working copy's base, To at the
    /// working copy.
    void setState(const history::State &state);
    /// A ref as the engine takes it; empty for the working copy's base (From) or the working
    /// copy (To). In a series, From is always a revision: the engine needs one.
    QString fromRef() const;
    QString toRef() const;
    /// Empty: the engine titles the patch with the newest revision's message.
    QString title() const;
    QPushButton *exportButton() const { return mExport; }

    /// One patch per revision, written into a folder (screen 17).
    bool isSeries() const;
    void setSeries(bool series);
    QString folder() const;
    void setFolder(const QString &folder);
    /// The series' patches; their object counts are set on it as they are read.
    history::ExportSeriesModel *series() const { return mSeriesModel; }

signals:
    /// The series' revisions changed: their object counts are wanted (ExportSeriesModel).
    void seriesRangeChanged();

protected:
    void showEvent(QShowEvent *event) override;

private:
    void validate();
    /// Size the patches table to its rows, at most five; again once shown, when the header has
    /// its style.
    void fitPatchTable();
    /// The series' rows, its box text and its parts' visibility, after From, To or the check box.
    void showSeries();
    void chooseFolder();
    void applyTheme();

    QComboBox *mFrom = nullptr;
    QComboBox *mTo = nullptr;
    QLineEdit *mTitle = nullptr;
    QLabel *mProblem = nullptr;
    QPushButton *mExport = nullptr;
    QString mBaseRevision; ///< The revision From's first entry stands for.
    QString mScenario;     ///< The working copy's scenario.
    int mUncommitted = 0;  ///< Objects the working copy changed since its base.

    QFrame *mSeriesBox = nullptr;
    QCheckBox *mSeries = nullptr;
    QLabel *mSeriesText = nullptr;
    QWidget *mPatches = nullptr; ///< The Patches heading and table.
    QLabel *mPatchesHint = nullptr;
    QTableView *mPatchTable = nullptr;
    QWidget *mFolderRow = nullptr;
    QLineEdit *mFolder = nullptr;
    QLabel *mUncommittedNote = nullptr;
    QLabel *mCount = nullptr;
    history::ExportSeriesModel *mSeriesModel = nullptr;
};

} // namespace openswmmvis::ui

#endif // EXPORTPATCHDIALOG_H
