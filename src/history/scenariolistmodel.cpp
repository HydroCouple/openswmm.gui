/**
 * @file      scenariolistmodel.cpp
 * @brief     A project's scenarios as cards: head, latest run and uncommitted changes.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/scenariolistmodel.h"

#include "history/revisiongraphmodel.h"

#include <algorithm>
#include <utility>

namespace openswmmvis::history
{

ScenarioListModel::ScenarioListModel(QObject *parent) : QAbstractListModel(parent) {}

void ScenarioListModel::setState(const State &state)
{
    QVector<Row> rows;
    const QHash<QString, int> lanes = revisionLanes(state);
    const QVector<ScenarioRef> scenarios = scenariosInLaneOrder(state);
    for (int lane = 0; lane < scenarios.size(); ++lane) {
        Row row;
        row.ref = scenarios[lane];
        row.lane = lane;
        row.behind = state.isBehind(scenarios[lane]);
        // Runs are oldest first: the last one on this lane is the latest.
        for (const Run &run : std::as_const(state.runs))
            if (!run.revisionId.isEmpty() && lanes.value(run.revisionId, -1) == lane)
                row.latestRun = run.id;
        rows.push_back(row);
    }
    // The same scenarios in the same order (a run kept, a commit, an edit): the cards change in
    // place, so views keep their current card. Otherwise the list is built again.
    const bool same =
        std::equal(rows.cbegin(), rows.cend(), mRows.cbegin(), mRows.cend(),
                   [](const Row &a, const Row &b) { return a.ref.name == b.ref.name; });
    if (!same)
        beginResetModel();
    mState = state;
    mRows = rows;
    if (!same)
        endResetModel();
    else if (!mRows.isEmpty())
        emit dataChanged(index(0), index(int(mRows.size()) - 1));
}

int ScenarioListModel::rowOf(const QString &name) const
{
    for (int i = 0; i < mRows.size(); ++i)
        if (mRows[i].ref.name == name)
            return i;
    return -1;
}

int ScenarioListModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(mRows.size());
}

QVariant ScenarioListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= mRows.size())
        return {};
    const Row &row = mRows[index.row()];
    const bool current = row.ref.name == mState.status.scenario;
    const Run *latest = mState.run(row.latestRun);
    const QString head = mState.revisionLabel(row.ref.revisionId);

    switch (role) {
    case Qt::DisplayRole:
    case NameRole:
        return row.ref.name;
    case CurrentRole:
        return current;
    case LaneRole:
        return row.lane;
    case HeadRevisionRole:
        return row.ref.revisionId;
    case HeadLabelRole:
        return head;
    case DetailRole: {
        QString detail = tr("Head %1").arg(head);
        const Revision *r = mState.revision(row.ref.revisionId);
        if (row.behind) {
            const ScenarioRef *source = mState.scenario(row.ref.follows);
            const QString to = mState.revisionLabel(source ? source->revisionId : QString());
            const int n = mState.followConflicts.value(row.ref.name);
            return detail + (n == 0 ? tr(" · behind %1 %2").arg(row.ref.follows, to)
                             : n == 1
                                 ? tr(" · did not follow: 1 conflict with %1").arg(to)
                                 : tr(" · did not follow: %1 conflicts with %2").arg(n).arg(to));
        }
        if (current && mState.status.dirty) {
            const int n = mState.changedObjects();
            detail +=
                n == 1 ? tr(" · 1 uncommitted change") : tr(" · %1 uncommitted changes").arg(n);
        } else if (r && !r->milestones.isEmpty())
            detail += tr(" · milestone %1").arg(r->milestones.first());
        else if (!latest)
            detail += tr(" · not run yet");
        return detail;
    }
    case LatestRunIdRole:
        return row.latestRun;
    case LatestRunLabelRole:
        return latest ? latest->label : QString();
    case FollowsRole:
        return row.ref.follows;
    case BehindRole:
        return row.behind;
    case DescriptionRole:
    case Qt::ToolTipRole:
        return row.ref.description;
    default:
        return {};
    }
}

QHash<int, QByteArray> ScenarioListModel::roleNames() const
{
    QHash<int, QByteArray> names = QAbstractListModel::roleNames();
    names.insert(NameRole, "name");
    names.insert(CurrentRole, "current");
    names.insert(LaneRole, "lane");
    names.insert(HeadRevisionRole, "headRevision");
    names.insert(HeadLabelRole, "headLabel");
    names.insert(DetailRole, "detail");
    names.insert(LatestRunIdRole, "latestRunId");
    names.insert(LatestRunLabelRole, "latestRunLabel");
    names.insert(DescriptionRole, "description");
    names.insert(FollowsRole, "follows");
    names.insert(BehindRole, "behind");
    return names;
}

} // namespace openswmmvis::history
