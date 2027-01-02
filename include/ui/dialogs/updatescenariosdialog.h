/**
 * @file      updatescenariosdialog.h
 * @brief     History › Update from Baseline… (screen 05, G14): the scenarios an update moves,
 *            the method, what to send, and a card per conflict of the selected scenario.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The dialog shows an UpdatePlanModel and writes inclusion and answers back to it; the model
 * decides each row's outcome, the counts, the note and the button. A change of method, of what
 * to send or of the children needs a new dry run: the model says so (checkNeeded) and the caller
 * runs it, with setChecking() around it. "Mark their latest runs as out of date" is always on
 * (C3-34) and "Run the updated scenarios afterwards" comes later (C3-35).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef UPDATESCENARIOSDIALOG_H
#define UPDATESCENARIOSDIALOG_H

#include <QDateTime>
#include <QDialog>
#include <QHash>
#include <QPointer>

class QButtonGroup;
class QCheckBox;
class QFrame;
class QLabel;
class QPushButton;
class QRadioButton;
class QTableView;
class QVBoxLayout;

namespace openswmmvis::history
{
class UpdatePlanModel;
}

namespace openswmmvis::ui
{

class UpdateScenariosDialog : public QDialog
{
    Q_OBJECT

public:
    explicit UpdateScenariosDialog(history::UpdatePlanModel *model, QWidget *parent = nullptr);

    /// The source's head revision, for the header: its message, author and time.
    void setSourceRevision(const QString &message, const QString &author, const QDateTime &at);
    /// Where @p scenario's value of object @p kind / @p id came from ("Alt C raised it in R10
    /// …"), shown on its conflict cards.
    void setOrigin(const QString &scenario, const QString &kind, const QString &id,
                   const QString &text);
    /// A dry run is running: the plan is not final, and Update waits for it.
    void setChecking(bool checking);
    bool isChecking() const { return mChecking; }
    /// Show @p name's row and its conflicts.
    void selectScenario(const QString &name);
    QString selectedScenario() const;

    QTableView *table() const { return mTable; }
    QPushButton *updateButton() const { return mUpdate; }

private:
    void showHeader();
    /// The selected row's summary and a card per conflict; on a new selection or report only,
    /// so a value being typed survives an answer.
    void showDetail();
    QFrame *conflictCard(int row, int change, bool first);
    void showOrigins();
    void refresh();
    void applyTheme();

    QPointer<history::UpdatePlanModel> mModel;
    QString mMessage;
    QString mAuthor;
    QDateTime mAt;
    bool mChecking = false;
    QString mSelected;                 ///< The selected scenario, kept across dry runs.
    QHash<QString, QString> mOriginOf; ///< scenario, kind and ID to the origin text

    QLabel *mTitle = nullptr;
    QLabel *mSubtitle = nullptr;
    QButtonGroup *mMethods = nullptr;
    QRadioButton *mSendAll = nullptr;
    QRadioButton *mSendOnly = nullptr;
    QLabel *mReadyChip = nullptr;
    QLabel *mDecisionChip = nullptr;
    QLabel *mUpToDateChip = nullptr;
    QLabel *mCommitFirstChip = nullptr;
    QTableView *mTable = nullptr;
    QLabel *mDetailTitle = nullptr;
    QLabel *mDetailChip = nullptr;
    QLabel *mDetailSummary = nullptr;
    QVBoxLayout *mCards = nullptr;
    QList<QFrame *> mCardList;
    QLabel *mAfterText = nullptr;
    QFrame *mMethodCard = nullptr;
    QLabel *mMethodTitle = nullptr;
    QLabel *mMethodText = nullptr;
    QCheckBox *mChildren = nullptr;
    QCheckBox *mMarkRuns = nullptr;
    QCheckBox *mRunAfter = nullptr;
    QLabel *mNote = nullptr;
    QPushButton *mUpdate = nullptr;
};

} // namespace openswmmvis::ui

#endif // UPDATESCENARIOSDIALOG_H
