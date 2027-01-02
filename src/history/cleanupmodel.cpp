/**
 * @file      cleanupmodel.cpp
 * @brief     Clean up history (screen 20, G22): what a dry run of the engine's prune says would go.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/cleanupmodel.h"

#include "history/revisiongraphmodel.h"

#include <QFont>
#include <QLocale>

#include <algorithm>

namespace openswmmvis::history
{

CleanUpModel::CleanUpModel(QObject *parent) : QAbstractTableModel(parent) {}

void CleanUpModel::setSource(const State &state)
{
    mState = state;
    mLanes = revisionLanes(state);
    mScenarios = scenariosInLaneOrder(state);
}

void CleanUpModel::setReports(const PruneReport &withRuns, const PruneReport &runsKept)
{
    beginResetModel();
    mWithRuns = withRuns;
    mRunsKept = runsKept;
    mRows.clear();
    std::copy_if(withRuns.runs.cbegin(), withRuns.runs.cend(), std::back_inserter(mRows),
                 [](const PruneRun &r) { return r.removed; });
    std::stable_sort(mRows.begin(), mRows.end(),
                     [](const PruneRun &a, const PruneRun &b) { return a.bytes > b.bytes; });
    endResetModel();
    emit changed();
}

void CleanUpModel::setDiskFree(qint64 bytes)
{
    mDiskFree = bytes;
    emit changed();
}

int CleanUpModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(mRows.size());
}

int CleanUpModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant CleanUpModel::data(const QModelIndex &index, int role) const
{
    if (!checkIndex(index, CheckIndexOption::IndexIsValid))
        return {};
    const PruneRun &r = mRows[index.row()];
    if (role == Qt::TextAlignmentRole)
        return int(Qt::AlignVCenter | (index.column() == Size ? Qt::AlignRight : Qt::AlignLeft));
    if (role == Qt::FontRole && index.column() == RunName) {
        QFont font;
        font.setWeight(QFont::DemiBold);
        return font;
    }
    if (role != Qt::DisplayRole)
        return {};
    switch (index.column()) {
    case RunName: {
        const Run *run = mState.run(r.id);
        const QString label = run ? run->label : r.id;
        const QString scenario = mBaselines.value(r.id);
        return scenario.isEmpty() ? label : tr("%1 (%2's baseline run)").arg(label, scenario);
    }
    case RevisionName: {
        // A run of uncommitted changes used a revision of its own, on no scenario's line.
        QString revision = r.revisionId;
        QString text = mState.revisionLabel(revision);
        const Run *run = mState.run(r.id);
        if (text.isEmpty() && run && !run->parentRevisionId.isEmpty()) {
            revision = run->parentRevisionId;
            text = tr("%1, edited").arg(mState.revisionLabel(revision));
        }
        const int lane = mLanes.value(revision, -1);
        return lane >= 0 && lane < mScenarios.size()
                   ? tr("%1 · %2").arg(text, mScenarios[lane].name)
                   : text;
    }
    case Date:
        return RevisionGraphModel::shortDate(r.createdAt);
    case Size:
        return sizeText(r.bytes);
    }
    return {};
}

QVariant CleanUpModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return QAbstractTableModel::headerData(section, orientation, role);
    switch (section) {
    case RunName:
        return tr("Run");
    case RevisionName:
        return tr("Revision");
    case Date:
        return tr("Date");
    case Size:
        return tr("Size");
    }
    return {};
}

void CleanUpModel::setFreesModels(bool on)
{
    if (mModels == on)
        return;
    mModels = on;
    emit changed();
}

void CleanUpModel::setDeletesRuns(bool on)
{
    if (mRuns == on)
        return;
    mRuns = on;
    emit changed();
}

void CleanUpModel::setCompacts(bool on)
{
    if (mCompact == on)
        return;
    mCompact = on;
    emit changed();
}

void CleanUpModel::setRunRules(int olderThanDays, bool keepLatest)
{
    if (mOlderThanDays == olderThanDays && mKeepLatest == keepLatest)
        return;
    mOlderThanDays = olderThanDays;
    mKeepLatest = keepLatest;
    emit checkNeeded();
}

PruneOptions CleanUpModel::checkOptions() const
{
    PruneOptions o;
    o.runsOlderThanDays = std::max(0, mOlderThanDays);
    o.keepLatestRun = mKeepLatest;
    return o;
}

PruneOptions CleanUpModel::options() const
{
    PruneOptions o;
    if (mRuns)
        o = checkOptions();
    o.keepModels = !mModels;
    o.compact = compacts();
    return o;
}

int CleanUpModel::revisionCount() const
{
    return prunedRevisions() + keptRevisions() + alreadyPruned();
}

int CleanUpModel::prunedRevisions() const
{
    return report().revisions;
}

int CleanUpModel::keptRevisions() const
{
    const PruneKept &k = report().kept;
    return k.heads + k.milestones + k.runs + k.patches + k.update + k.attachments + k.merge +
           k.forks + k.shared;
}

int CleanUpModel::alreadyPruned() const
{
    return report().kept.pruned;
}

int CleanUpModel::freedWithRuns() const
{
    return mRuns ? std::max(0, mWithRuns.revisions - mRunsKept.revisions) : 0;
}

QVector<CleanUpModel::Kept> CleanUpModel::kept() const
{
    const PruneKept &k = report().kept;
    const QVector<Kept> all = {
        {tr("Scenario heads and the working copy's base"), k.heads},
        {tr("Milestones"), k.milestones},
        {tr("Kept runs' revisions"), k.runs},
        {tr("Applied patches' revisions"), k.patches},
        {tr("The last update, so Undo works"), k.update},
        {tr("Revisions with a saved map view"), k.attachments},
        {tr("The merge in progress"), k.merge},
        {tr("Where scenarios branch, for updates"), k.forks},
        {tr("Same model as a kept revision"), k.shared},
    };
    QVector<Kept> out;
    std::copy_if(all.cbegin(), all.cend(), std::back_inserter(out),
                 [](const Kept &line) { return line.count > 0; });
    return out;
}

qint64 CleanUpModel::modelBytes() const
{
    return report().modelBytes;
}

qint64 CleanUpModel::runBytes() const
{
    qint64 sum = 0;
    for (const PruneRun &r : mRows)
        sum += r.bytes;
    return sum;
}

qint64 CleanUpModel::resultFileBytes() const
{
    qint64 sum = 0;
    if (mRuns)
        for (const PruneRun &r : mRows)
            sum += r.fileBytes;
    return sum;
}

qint64 CleanUpModel::fileBytes() const
{
    return report().fileBytes;
}

qint64 CleanUpModel::unusedBytes() const
{
    return report().freeBytes;
}

qint64 CleanUpModel::freedBytes() const
{
    return (mModels ? modelBytes() : 0) + (mRuns ? runBytes() : 0);
}

qint64 CleanUpModel::fileBytesAfter() const
{
    return compacts() ? std::max<qint64>(0, fileBytes() - unusedBytes() -
                                                (freedBytes() - resultFileBytes()))
                      : fileBytes();
}

qint64 CleanUpModel::gain() const
{
    return compacts() ? fileBytes() - fileBytesAfter() + resultFileBytes() : freedBytes();
}

bool CleanUpModel::canCompact() const
{
    return mDiskFree < 0 || mDiskFree >= fileBytes();
}

bool CleanUpModel::canFree() const
{
    return (mModels && prunedRevisions() > 0) || (mRuns && !mRows.isEmpty()) ||
           (compacts() && unusedBytes() > 0);
}

QString CleanUpModel::sizeText(qint64 bytes)
{
    return QLocale::c().formattedDataSize(bytes, bytes < 1000000 ? 0 : 1,
                                          QLocale::DataSizeSIFormat);
}

} // namespace openswmmvis::history
