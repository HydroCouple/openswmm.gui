/**
 * @file      controlactionsmodel.h
 * @brief     What a run's controls did (screens 21 and 22c, G23): one row per action, with filters.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The rows are what the engine recorded with the run: settings made by rules and by API calls, in
 * the order they were made. Filters by link, source and rule and a search leave rows out; the
 * counts and the CSV follow them. The rules changed during the run come with it, for the banner.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef CONTROLACTIONSMODEL_H
#define CONTROLACTIONSMODEL_H

#include "history/scenariohistory.h"

#include <QAbstractTableModel>

namespace openswmmvis::history
{

class ControlActionsModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column { Time, Link, Source, Rule, Action, Change, ColumnCount };
    enum Role {
        LinkRole = Qt::UserRole + 1, ///< The link's ID.
        TimeRole,                    ///< QDateTime, a UTC-labeled simulation wall clock.
        ApiRole,                     ///< Made through the API rather than by a rule.
        BeforeRole,                  ///< The Change column's parts, as text.
        AfterRole,
    };

    explicit ControlActionsModel(QObject *parent = nullptr);

    /// Show run @p runId of @p state; the filters start over.
    void setRecord(const State &state, const QString &runId, const ControlRecord &record);
    void clear();

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    QString runId() const { return mRunId; }
    /// "Run C", and "Run C · Alt A, R5 · Dec 16 10:42"; empty without a run.
    QString runLabel() const { return mRunLabel; }
    QString heading() const { return mHeading; }

    /// The links and rules that have actions, in natural order, for the filters.
    QStringList links() const { return mLinks; }
    QStringList rules() const { return mRules; }
    /// Empty shows all; @p source is "rule" or "api".
    void setLinkFilter(const QString &link);
    void setSourceFilter(const QString &source);
    void setRuleFilter(const QString &rule);
    void setSearch(const QString &text);

    /// Every action of the run, whatever the filters.
    int totalCount() const { return int(mRecord.actions.size()); }
    /// "49 actions", or "12 of 49 actions" when rows are left out.
    QString countText() const;
    /// "rules 46 · API 3", of the rows shown.
    QString sourceText() const;
    /// The times of the rows shown, in order: the time slider's ticks.
    QVector<QDateTime> times() const;
    /// Curve, time-series or PID actions are among the run's.
    bool hasModulated() const { return mModulated; }

    const QVector<RuleChange> &ruleChanges() const { return mRecord.ruleChanges; }
    /// "2 rules were changed during this run"; empty for none.
    QString ruleChangesTitle() const;
    /// "NIGHT-THROTTLE added 01:50:00".
    QString ruleChangeText(const RuleChange &change) const;
    /// @p at as the Time column shows it: the clock, with the date when the run's actions fall on
    /// more than one day.
    QString timeText(const QDateTime &at) const;

    /// The rows shown, with full dates and Before and After in columns of their own.
    QString toCsv() const;

signals:
    /// Another record is shown, without filters.
    void recordChanged();

private:
    void filter();
    bool shows(const ControlAction &a) const;

    ControlRecord mRecord;
    QVector<int> mShown; ///< Indexes into mRecord.actions.
    QString mRunId;
    QString mRunLabel;
    QString mHeading;
    QStringList mLinks;
    QStringList mRules;
    QString mLink;
    QString mSource;
    QString mRule;
    QString mSearch;
    bool mModulated = false;
    bool mManyDays = false;
    int mApiShown = 0;
};

} // namespace openswmmvis::history

#endif // CONTROLACTIONSMODEL_H
