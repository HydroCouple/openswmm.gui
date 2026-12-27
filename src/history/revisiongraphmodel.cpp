/**
 * @file      revisiongraphmodel.cpp
 * @brief     A project's revisions as rows of a graph with one lane per scenario.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/revisiongraphmodel.h"

#include <QDate>
#include <QLocale>

#include <algorithm>
#include <utility>

namespace openswmmvis::history
{

QVector<ScenarioRef> scenariosInLaneOrder(const State &state)
{
    QVector<ScenarioRef> scenarios;
    for (const ScenarioRef &r : state.refs)
        if (r.isScenario())
            scenarios.push_back(r);
    std::stable_sort(scenarios.begin(), scenarios.end(),
                     [](const ScenarioRef &a, const ScenarioRef &b) {
                         const bool aBase = a.name == QLatin1String("Baseline");
                         const bool bBase = b.name == QLatin1String("Baseline");
                         if (aBase != bBase)
                             return aBase;
                         return a.createdAt < b.createdAt;
                     });
    return scenarios;
}

QHash<QString, int> revisionLanes(const State &state, int *laneCount)
{
    QHash<QString, const Revision *> byId;
    for (const Revision &r : state.revisions)
        byId.insert(r.id, &r);

    QHash<QString, int> lanes;
    int lane = 0;
    // Walk a line first-parent from @p head and give its unplaced revisions @p to.
    const auto walk = [&](QString id, int to) {
        bool placed = false;
        while (!id.isEmpty() && !lanes.contains(id)) {
            const Revision *r = byId.value(id);
            if (!r)
                break;
            lanes.insert(id, to);
            placed = true;
            id = r->parents.isEmpty() ? QString() : r->parents.first();
        }
        return placed;
    };
    for (const ScenarioRef &s : scenariosInLaneOrder(state)) {
        walk(s.revisionId, lane);
        ++lane; // a scenario keeps its lane even when its head is on an earlier one
    }
    for (const Revision &r : state.revisions) // newest first
        if (!lanes.contains(r.id) && walk(r.id, lane))
            ++lane;
    if (laneCount)
        *laneCount = std::max(lane, 1);
    return lanes;
}

RevisionGraphModel::RevisionGraphModel(QObject *parent) : QAbstractListModel(parent) {}

void RevisionGraphModel::setState(const State &state)
{
    beginResetModel();
    mState = state;
    mRows.clear();
    const QHash<QString, int> lanes = revisionLanes(mState, &mLaneCount);

    QHash<QString, int> rowOfId;
    if (mState.status.hasWorkingCopy && mState.status.dirty) {
        Row wc;
        // The working copy continues the current scenario's lane, else its base's.
        wc.lane = lanes.value(mState.status.baseRevisionId, 0);
        const QVector<ScenarioRef> scenarios = scenariosInLaneOrder(mState);
        for (int i = 0; i < scenarios.size(); ++i)
            if (scenarios[i].name == mState.status.scenario)
                wc.lane = i;
        mRows.push_back(wc);
    }
    for (const Revision &r : std::as_const(mState.revisions)) {
        Row row;
        row.revisionId = r.id;
        row.lane = lanes.value(r.id, 0);
        rowOfId.insert(r.id, int(mRows.size()));
        mRows.push_back(row);
    }
    for (Row &row : mRows) {
        if (row.revisionId.isEmpty()) {
            const int base = rowOfId.value(mState.status.baseRevisionId, -1);
            if (base >= 0)
                row.parentRows << base;
            continue;
        }
        if (const Revision *r = mState.revision(row.revisionId))
            for (const QString &p : r->parents)
                if (rowOfId.contains(p))
                    row.parentRows << rowOfId.value(p);
    }
    endResetModel();
}

int RevisionGraphModel::rowOf(const QString &revisionId) const
{
    for (int i = 0; i < mRows.size(); ++i)
        if (mRows[i].revisionId == revisionId)
            return i;
    return -1;
}

int RevisionGraphModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(mRows.size());
}

QString RevisionGraphModel::shortDate(const QDateTime &utc)
{
    if (!utc.isValid())
        return {};
    const QDateTime local = utc.toLocalTime();
    const QLocale c(QLocale::English);
    return local.date().year() == QDate::currentDate().year()
               ? c.toString(local.date(), QStringLiteral("MMM d"))
               : c.toString(local.date(), QStringLiteral("MMM d, yyyy"));
}

QVariant RevisionGraphModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= mRows.size())
        return {};
    const Row &row = mRows[index.row()];
    const bool wc = row.revisionId.isEmpty();
    const Revision *r = wc ? nullptr : mState.revision(row.revisionId);

    switch (role) {
    case RevisionIdRole:
        return row.revisionId;
    case LabelRole:
        return wc ? tr("Working copy") : mState.revisionLabel(row.revisionId);
    case Qt::DisplayRole:
    case TitleRole: {
        if (wc) {
            const int n = mState.changedObjects();
            const QString changes =
                n == 1 ? tr("1 uncommitted change") : tr("%1 uncommitted changes").arg(n);
            return mState.status.scenario.isEmpty()
                       ? changes
                       : tr("%1 on %2").arg(changes, mState.status.scenario);
        }
        if (!r)
            return {};
        const QString first = r->message.section(QLatin1Char('\n'), 0, 0).trimmed();
        return first.isEmpty() ? r->kind : first;
    }
    case SubtitleRole: {
        if (wc || !r)
            return {};
        const QString date = shortDate(r->createdAt);
        if (!r->milestones.isEmpty())
            return tr("Milestone: %1 · %2").arg(r->milestones.join(QStringLiteral(", ")), date);
        const QString who =
            r->agentSession.isEmpty() ? r->author : tr("%1 for %2").arg(r->agentSession, r->author);
        return QStringLiteral("%1 · %2").arg(who, date);
    }
    case LaneRole:
        return row.lane;
    case ParentRowsRole:
        return QVariant::fromValue(row.parentRows);
    case WorkingCopyRole:
        return wc;
    case HeadRole:
        return r && !r->scenarios.isEmpty();
    case CurrentBaseRole:
        return !wc && row.revisionId == mState.status.baseRevisionId;
    case RunIdsRole:
        return r ? r->runs : QStringList();
    case RunLabelsRole: {
        QStringList labels;
        if (r)
            for (const QString &id : r->runs)
                if (const Run *run = mState.run(id))
                    labels << run->label;
        return labels;
    }
    case MilestonesRole:
        return r ? r->milestones : QStringList();
    case KindRole:
        return r ? r->kind : QString();
    case Qt::ToolTipRole:
        return wc ? QVariant() : QVariant(row.revisionId);
    default:
        return {};
    }
}

QHash<int, QByteArray> RevisionGraphModel::roleNames() const
{
    QHash<int, QByteArray> names = QAbstractListModel::roleNames();
    names.insert(RevisionIdRole, "revisionId");
    names.insert(LabelRole, "label");
    names.insert(TitleRole, "title");
    names.insert(SubtitleRole, "subtitle");
    names.insert(LaneRole, "lane");
    names.insert(ParentRowsRole, "parentRows");
    names.insert(WorkingCopyRole, "workingCopy");
    names.insert(HeadRole, "head");
    names.insert(CurrentBaseRole, "currentBase");
    names.insert(RunIdsRole, "runIds");
    names.insert(RunLabelsRole, "runLabels");
    names.insert(MilestonesRole, "milestones");
    names.insert(KindRole, "kind");
    return names;
}

} // namespace openswmmvis::history
