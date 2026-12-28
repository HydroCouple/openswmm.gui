/**
 * @file      exportprojectdialog.h
 * @brief     File › Export project… (screen 23, G27): where the copy goes, what it holds, and
 *            the files it cannot hold.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The dialog shows an ExportProjectModel and writes the choices back to it. The button emits
 * exportRequested() and the dialog stays open, with setExporting(), until the caller closes it.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef EXPORTPROJECTDIALOG_H
#define EXPORTPROJECTDIALOG_H

#include <QDialog>

class QCheckBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QTableView;
class QVBoxLayout;

namespace openswmmvis::history
{
class ExportProjectModel;
}

namespace openswmmvis::ui
{

class ExportProjectDialog : public QDialog
{
    Q_OBJECT

public:
    /// @p unsaved: the open project has edits its file does not.
    ExportProjectDialog(history::ExportProjectModel *model, bool unsaved,
                        QWidget *parent = nullptr);

    /// The export is under way: nothing can be changed and the dialog cannot be closed.
    void setExporting(bool on);
    /// The export failed: say why in the banner.
    void setFailure(const QString &message);

    void reject() override;

signals:
    void exportRequested();

private:
    /// One part's card: its header with the check box and total; @p body receives the layout under
    /// it.
    QFrame *addPart(QVBoxLayout *to, const QString &title, const char *name, QCheckBox **check,
                    QLabel **total, QVBoxLayout **body);
    void browse();
    void refresh();
    void applyTheme();

    history::ExportProjectModel *mModel = nullptr;
    bool mUnsaved = false;
    bool mExporting = false;
    QString mFailure;
    QWidget *mBody = nullptr;
    QLineEdit *mPath = nullptr;
    QPushButton *mBrowse = nullptr;
    QCheckBox *mAlways = nullptr, *mHistory = nullptr, *mRuns = nullptr;
    QLabel *mModelTotal = nullptr, *mHistoryTotal = nullptr, *mRunsTotal = nullptr;
    QLabel *mModelText = nullptr, *mHistoryText = nullptr;
    QRadioButton *mAllRuns = nullptr, *mNewestRuns = nullptr;
    QLabel *mAllRunsSize = nullptr, *mNewestRunsSize = nullptr;
    QCheckBox *mResultFiles = nullptr;
    QFrame *mOutside = nullptr;
    QTableView *mTable = nullptr;
    QFrame *mBanner = nullptr;
    QLabel *mBannerText = nullptr;
    QLabel *mSummary = nullptr;
    QPushButton *mCancel = nullptr;
    QPushButton *mExport = nullptr;
};

} // namespace openswmmvis::ui

#endif // EXPORTPROJECTDIALOG_H
