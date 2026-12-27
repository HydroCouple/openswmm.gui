/**
 * @file      updateplanmodel.h
 * @brief     Update scenarios from Baseline (screen 05, G14): one row per scenario of the update,
 *            the method, what to send, which scenarios to include and the answers to conflicts.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The rows come from the engine's dry run (swmm_scn_update_from with dry_run), parents first.
 * The model keeps the settings that need a new dry run (method, Only the newest revision,
 * children) and says so with checkNeeded(); the dialog's caller runs it and hands the report
 * back. Inclusion and answers are kept across dry runs: inclusion by scenario name, answers by
 * conflict (scenario, object, field and row key), since a change's index differs between
 * methods. Up to date and Commit first rows cannot be included, and a scenario built on an
 * excluded one is excluded with it (C3-37). Answers are given in display units and sent in
 * stored units.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef UPDATEPLANMODEL_H
#define UPDATEPLANMODEL_H

#include "history/changesetmodel.h"
#include "history/scenariohistory.h"

#include <QAbstractTableModel>
#include <QHash>
#include <QSet>

#include <optional>

namespace openswmmvis::history
{

class UpdatePlanModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column {
        IncludeColumn = 0,
        ScenarioColumn,
        BuiltOnColumn,
        BringsColumn,
        ResultColumn,
        RunColumn,
        ColumnCount
    };
    /// A row's outcome, as the Result column shows it.
    enum class Outcome {
        UpToDate,    ///< It has everything it would be sent.
        Clean,       ///< It updates with no conflict.
        Conflict,    ///< A conflict has no answer, or it cannot update here.
        Resolved,    ///< Every conflict has an answer.
        CommitFirst, ///< The open working copy has uncommitted changes.
    };
    enum Role {
        NameRole = Qt::UserRole + 1,
        LaneRole,      ///< int: the scenario's lane, for its color
        OutcomeRole,   ///< int (Outcome)
        ConflictsRole, ///< int: the row's conflicts without an answer
    };

    /// One conflict of one row: the row and the change's index in its scenario's changes.
    struct ConflictRef {
        int row = -1;
        int change = -1;
    };

    explicit UpdatePlanModel(QObject *parent = nullptr);

    /// The project's history and the scenario the update takes from ("Baseline"). Field labels
    /// and units come from @p describer (the open model) and @p flowUnits.
    void setSource(const State &state, const QString &source, const ObjectDescriber &describer,
                   int flowUnits);
    const State &state() const { return mState; }
    QString source() const { return mSource; }
    /// The source's head and its label ("R8").
    QString sourceHead() const { return mSourceHead; }
    QString sourceHeadLabel() const;
    /// What the source's head changed, against its first parent, for the dialog's header.
    void setSourceChanges(const QVector<Change> &changes);
    /// "Outfall O1 invert elevation 4961.5 to 4960.0 ft", or "3 changes"; empty before
    /// setSourceChanges.
    QString sourceSummary() const;

    /// A dry run's report: replaces the rows, keeping inclusion and answers where they apply.
    void setReport(const UpdateReport &report);
    const UpdateReport &report() const { return mReport; }

    int method() const { return mMethod; }
    /// SWMM_SCN_UPDATE_REBASE or _MERGE; checkNeeded() follows a change.
    void setMethod(int method);
    /// Send only the source's head revision; refused when the head has no parent.
    bool sendsOnlyHead() const { return mOnlyHead; }
    bool canSendOnlyHead() const;
    void setSendOnlyHead(bool only);
    /// Also update the scenarios built on an updated one, after it.
    bool includesChildren() const { return mChildren; }
    void setIncludeChildren(bool children);
    /// "Alt H after Alt A": a child of the report and its parent; empty when there is none.
    QString childExample() const;

    /// The options of a dry run with the current settings (no answers: their indices belong to
    /// the run they answer).
    UpdateOptions dryRunOptions() const;
    /// The scenarios the update moves now, parents first.
    QStringList targets() const;
    /// The update's options: the settings and the answers of the targets, in stored units.
    UpdateOptions options() const;

    const UpdateScenario &scenario(int row) const { return mReport.scenarios[row]; }
    int rowOf(const QString &name) const;
    Outcome outcome(int row) const;
    /// The row's scenario is built on another row's scenario; -1 when it is not.
    int parentRow(int row) const;
    bool canInclude(int row) const;
    bool isIncluded(int row) const;
    void setIncluded(int row, bool included);
    /// Included, with no conflict left, and its parent row (if any) updates now too.
    bool updatesNow(int row) const;

    /// The row's conflicts, in change order.
    QVector<int> conflictsOf(int row) const;
    /// Every row's conflicts, rows in order.
    QVector<ConflictRef> conflicts() const;
    /// The other rows with the same conflict: the same object, field, row key, ancestor and
    /// source value (C3-36).
    QVector<int> sameConflictRows(int row, int change) const;
    /// Answer conflict @p change of @p row (SWMM_SCN_KEEP_SCENARIO, _TAKE_SOURCE or _USE_VALUE
    /// with @p value in display units); with @p forSame, the same conflict of every other row too.
    void setAnswer(int row, int change, int choice, const QString &value, bool forSame);
    std::optional<UpdateResolution> answer(int row, int change) const;

    /// "Outfall" (the object's type) and "Invert elevation" (the field) of a change.
    QString objectTypeOf(int row, int change) const;
    QString fieldOf(int row, int change) const;
    /// The three values of a change in display units, and their units.
    QString ancestorText(int row, int change) const;
    QString sourceText(int row, int change) const;
    QString scenarioText(int row, int change) const;
    QString unitsOf(int row, int change) const;

    /// Rows with @p outcome; Clean counts the rows that update now (C3-37's "ready"), Conflict
    /// the included rows that wait for a decision.
    int count(Outcome outcome) const;
    /// Rows that update now, and included rows that stay as they are.
    int toUpdate() const;
    int waiting() const;
    bool canUpdate() const { return toUpdate() > 0; }
    /// "Update 5 scenarios"
    QString actionText() const;
    /// "5 scenarios will update now. 3 with conflicts stay as they are until you decide."
    QString footnote() const;
    /// A row's plain summary: why it is up to date, must commit first, follows its parent, ...
    QString summaryOf(int row) const;
    /// The row's new head under the current method ("New head: a merge revision with ...").
    QString afterText(int row) const;
    /// What the method makes of each scenario.
    QString methodTitle() const;
    QString methodText() const;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role = Qt::EditRole) override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;

signals:
    /// The method, what to send or the children changed: run a new dry run (dryRunOptions()).
    void checkNeeded();
    /// Inclusion or an answer changed: outcomes, counts and the note follow.
    void planChanged();

private:
    /// An answer, kept by conflict: the value in display units.
    struct Answer {
        int choice = 0;
        QString value;
    };
    QString answerKey(const QString &scenario, const UpdateChange &c) const;
    Change asChange(const UpdateChange &c) const;
    QString valueText(const UpdateChange &c, bool has, const QString &stored) const;
    QString bringsIn(int row) const;
    QString builtOnText(int row) const;
    QString runText(int row) const;
    QString outcomeText(int row) const;
    void notifyRows();

    State mState;
    QString mSource;
    QString mSourceHead;
    QHash<QString, int> mLanes; ///< Scenario name to its lane.
    UpdateReport mReport;
    QVector<Change> mSourceChanges;
    ChangeSetModel *mFormat = nullptr; ///< Field labels and display values.
    int mMethod = 0;
    bool mOnlyHead = false;
    bool mChildren = true;
    QSet<QString> mExcluded;
    QHash<QString, Answer> mAnswers;
};

} // namespace openswmmvis::history

#endif // UPDATEPLANMODEL_H
