/**
 * @file      combineplanmodel.h
 * @brief     Combine into… (screen 13, G13): one scenario's changes combined into another.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The rows are the objects either side changed since their common ancestor, one row per object
 * (C3-40), with what each side changed and the result: clean, both kept, a conflict, an adjacent
 * edit or merged by line. The model reads the merge the engine started in the target's working
 * copy (engine::merge) and the two compares of the ancestor with each side; it keeps the answers
 * to the merge's conflicts until the combine is committed. The pair is the model's: the dialog's
 * pickers set it, and a new pair asks for a new merge (checkNeeded).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef COMBINEPLANMODEL_H
#define COMBINEPLANMODEL_H

#include "history/changesetmodel.h"
#include "history/scenariohistory.h"

#include <QAbstractTableModel>
#include <QHash>

#include <optional>

namespace openswmmvis::history
{

class CombinePlanModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column { ObjectColumn = 0, TheirsColumn, OursColumn, ResultColumn, ColumnCount };
    /// A row's result, as the Result column shows it.
    enum class Outcome {
        Clean,        ///< Only one side changed it.
        BothKept,     ///< Both sides changed it, in different fields.
        Conflict,     ///< A field both sides changed differently has no answer.
        Resolved,     ///< Every conflict of it has an answer.
        AdjacentEdit, ///< Only this side changed it, and the other side edited an object one
                      ///< link away.
        MergedByLine, ///< Both sides changed its text, in different lines.
    };
    enum Role {
        TypeRole = Qt::UserRole + 1, ///< "Conduit": the object's type, after its ID
        OutcomeRole,                 ///< int (Outcome)
    };

    explicit CombinePlanModel(QObject *parent = nullptr);

    /// The project's history; field labels and units come from @p describer (the open model)
    /// and @p flowUnits. Clears the plan.
    void setProject(const State &state, const ObjectDescriber &describer, int flowUnits);
    const State &state() const { return mState; }
    /// The scenarios, in lane order: the pickers' choices.
    QStringList scenarios() const;
    /// The scenario's lane, for its color; -1 for none.
    int laneOf(const QString &scenario) const;
    /// "Alt A: upsized trunk"
    QString titleOf(const QString &scenario) const;

    QString source() const { return mSource; }
    QString target() const { return mTarget; }
    /// Combine @p source into @p target. A new pair clears the plan and the answers, and asks
    /// for a new merge (checkNeeded).
    void setPair(const QString &source, const QString &target);

    /// The engine's answer to the combine of the current pair (ScenarioService::startCombine or
    /// finishCombine): replaces the rows, keeping the answers.
    void setPlan(const Result &result, const CombinePlan &plan);
    bool hasPlan() const { return mHasPlan; }
    const CombinePlan &plan() const { return mPlan; }
    const Result &result() const { return mResult; }

    QString objectKind(int row) const { return mRows[row].kind; }
    QString objectId(int row) const { return mRows[row].id; }
    int rowOf(const QString &kind, const QString &id) const;
    Outcome outcome(int row) const;
    /// The row's conflicts: indices into plan().merge.conflicts.
    QVector<int> conflictsOf(int row) const { return mRows[row].conflicts; }

    /// Answer conflict @p conflict: SWMM_SCN_KEEP_TARGET, _TAKE_PATCH or _USE_VALUE with
    /// @p value in display units.
    void setAnswer(int conflict, int choice, const QString &value);
    /// The answer to a conflict, its value in display units.
    std::optional<MergeAnswer> answer(int conflict) const;
    /// Every answer, values in stored units, for ScenarioService::finishCombine.
    QVector<MergeAnswer> answers() const;
    /// Conflicts without an answer.
    int openConflicts() const;

    /// "Conduit" for a row's object.
    QString typeOf(int row) const;
    /// "Roughness" for a conflict's field.
    QString fieldOf(int conflict) const;
    /// A conflict's three values in display units, and their units.
    QString ancestorText(int conflict) const;
    QString oursText(int conflict) const;
    QString theirsText(int conflict) const;
    QString unitsOf(int conflict) const;

    /// Rows with @p outcome; Clean counts the rows both kept too.
    int count(Outcome outcome) const;
    /// Every conflict has an answer and nothing stops the commit.
    bool canCombine() const;
    /// "Combine Alt A into Baseline"
    QString titleText() const;
    /// Where the two scenarios parted and what each brings (rich text); empty before a plan.
    QString subtitleText() const;
    /// "Common revision R1"; empty before a plan.
    QString commonText() const;
    /// The selected row's plain summary, shown when it has no conflict.
    QString summaryOf(int row) const;
    /// The merge's warnings, as sentences: edits one link apart, a second common ancestor.
    QStringList adjacentEdits() const;
    QString methodText() const;
    /// The footer's note, and whether it reports a refusal.
    QString note() const;
    bool noteIsError() const;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;

signals:
    /// The pair changed: start a new combine of source() into target().
    void checkNeeded();
    /// An answer changed: results, counts and the note follow.
    void planChanged();

private:
    struct Row {
        QString kind;
        QString id;
        QVector<Change> theirs;
        QVector<Change> ours;
        QVector<int> conflicts;
        bool mergedByLine = false;
        bool adjacent = false;
    };
    /// An answer, kept by conflict: the value in display units.
    struct Answer {
        int choice = 0;
        QString value;
    };
    QString answerKey(const MergeConflict &c) const;
    Change asChange(const MergeConflict &c) const;
    QString valueText(const MergeConflict &c, bool has, const QString &stored) const;
    /// What one side changed of an object: "Depth 3 to 3.5 ft; roughness 0.05 to 0.04".
    QString sideText(const QVector<Change> &changes) const;
    QString outcomeText(int row) const;
    QString headLabel(const QString &scenario) const;

    State mState;
    QHash<QString, int> mLanes; ///< Scenario name to its lane.
    QString mSource;
    QString mTarget;
    bool mHasPlan = false;
    Result mResult;
    CombinePlan mPlan;
    QVector<Row> mRows;
    QHash<QString, Answer> mAnswers;
    ChangeSetModel *mFormat = nullptr; ///< Field labels and display values.
};

} // namespace openswmmvis::history

#endif // COMBINEPLANMODEL_H
