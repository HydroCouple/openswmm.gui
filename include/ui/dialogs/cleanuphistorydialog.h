/**
 * @file      cleanuphistorydialog.h
 * @brief     Scenario Manager › Clean up… (screen 20, G22): a dry run of what can go, in three
 *            parts that can each be left out, and the button that frees it.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The dialog shows a CleanUpModel and writes the parts and the run rules back to it. A change of
 * the rules needs a new dry run: the model says so (checkNeeded) and the caller runs it, with
 * setChecking() around it. The button emits freeRequested() and the dialog stays open, with
 * setFreeing(), until the caller closes it: nothing else can write the project meanwhile.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef CLEANUPHISTORYDIALOG_H
#define CLEANUPHISTORYDIALOG_H

#include <QDialog>

class QCheckBox;
class QFrame;
class QGridLayout;
class QLabel;
class QPushButton;
class QSpinBox;
class QTableView;
class QVBoxLayout;

namespace openswmmvis::history
{
class CleanUpModel;
}

namespace openswmmvis::ui
{

class CleanUpHistoryDialog : public QDialog
{
    Q_OBJECT

public:
    /// @p project is the file's name, for the header.
    CleanUpHistoryDialog(history::CleanUpModel *model, const QString &project, int runs,
                         QWidget *parent = nullptr);

    /// A dry run is under way: the numbers are not those of the rules on screen.
    void setChecking(bool on);
    /// The clean up is under way: nothing can be changed and the dialog cannot be closed.
    void setFreeing(bool on);
    /// The clean up or a dry run failed: say why in the banner.
    void setFailure(const QString &message);

    void reject() override;

signals:
    void freeRequested();

private:
    /// One part's card: its header with the check box, number, title and total. @p body receives
    /// the layout of what is under the header.
    QFrame *addPart(QVBoxLayout *to, int number, const QString &title, const char *name,
                    QCheckBox **check, QLabel **total, QVBoxLayout **body);
    void refresh();
    void applyTheme();

    history::CleanUpModel *mModel = nullptr;
    QString mProject;
    int mRunCount = 0;
    bool mChecking = false;
    bool mFreeing = false;
    QString mFailure;
    QLabel *mSubtitle = nullptr;
    QWidget *mBody = nullptr;
    QCheckBox *mModels = nullptr, *mRuns = nullptr, *mCompact = nullptr;
    QLabel *mModelsTotal = nullptr, *mRunsTotal = nullptr;
    QLabel *mModelsText = nullptr;
    QFrame *mKept = nullptr;
    QLabel *mKeptTitle = nullptr;
    QGridLayout *mKeptGrid = nullptr;
    QCheckBox *mOlder = nullptr;
    QSpinBox *mDays = nullptr;
    QCheckBox *mNewest = nullptr;
    QTableView *mTable = nullptr;
    QLabel *mRunsNote = nullptr;
    QLabel *mCompactText = nullptr;
    QFrame *mBanner = nullptr;
    QLabel *mBannerText = nullptr;
    QLabel *mSummary = nullptr;
    QPushButton *mCancel = nullptr;
    QPushButton *mFree = nullptr;
};

} // namespace openswmmvis::ui

#endif // CLEANUPHISTORYDIALOG_H
