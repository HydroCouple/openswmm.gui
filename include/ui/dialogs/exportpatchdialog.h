/**
 * @file      exportpatchdialog.h
 * @brief     History › Export patch…: the changes between two states of the project, written as
 *            a patch file another project can apply.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * From and To list the working copy's base and the working copy, then the scenarios, the
 * milestones and the revisions, newest first. The caller asks where to save the file.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef EXPORTPATCHDIALOG_H
#define EXPORTPATCHDIALOG_H

#include <QDialog>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace openswmmvis::history
{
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
    /// copy (To).
    QString fromRef() const;
    QString toRef() const;
    /// Empty: the engine titles the patch with the newest revision's message.
    QString title() const;
    QPushButton *exportButton() const { return mExport; }

private:
    void validate();

    QComboBox *mFrom = nullptr;
    QComboBox *mTo = nullptr;
    QLineEdit *mTitle = nullptr;
    QLabel *mProblem = nullptr;
    QPushButton *mExport = nullptr;
    QString mBaseRevision; ///< The revision From's first entry stands for.
};

} // namespace openswmmvis::ui

#endif // EXPORTPATCHDIALOG_H
