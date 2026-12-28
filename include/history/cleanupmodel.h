/**
 * @file      cleanupmodel.h
 * @brief     Clean up history (screen 20, G22): what a dry run of the engine's prune says would
 *            go, by part, with the runs that would be deleted as the model's rows.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Three parts can be left out: the model data of old revisions, the runs off a scenario head or
 * milestone, and compacting the file. A dry run with the run rules says which runs go and which
 * revisions' model data then goes too; one without them says what goes when the runs stay, so
 * leaving the runs out needs no new dry run. A change of the rules does (checkNeeded).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef CLEANUPMODEL_H
#define CLEANUPMODEL_H

#include "history/scenariohistory.h"

#include <QAbstractTableModel>
#include <QHash>

namespace openswmmvis::history
{

class CleanUpModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column { RunName, RevisionName, Date, Size, ColumnCount };
    /// One line of what is kept: how many revisions, and why.
    struct Kept {
        QString reason;
        int count = 0;
    };

    explicit CleanUpModel(QObject *parent = nullptr);

    /// The project whose names (Run D, R7, Alt C) the rows take.
    void setSource(const State &state);
    /// The runs scenarios are compared with (ScenarioService::baselineRun): run ID to scenario. A
    /// row says so, as deleting one makes the comparison fall back to another run.
    void setBaselineRuns(const QHash<QString, QString> &runs) { mBaselines = runs; }
    /// The dry runs with the run rules of options() and with every run kept.
    void setReports(const PruneReport &withRuns, const PruneReport &runsKept);
    /// Free space on the project's disk, in bytes; negative when unknown.
    void setDiskFree(qint64 bytes);

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    bool freesModels() const { return mModels; }
    bool deletesRuns() const { return mRuns; }
    /// Compacting is asked for and the disk has room for it.
    bool compacts() const { return mCompact && canCompact(); }
    void setFreesModels(bool on);
    void setDeletesRuns(bool on);
    void setCompacts(bool on);
    /// The run rules; days below 0 mean runs of any age.
    void setRunRules(int olderThanDays, bool keepLatest);

    /// What the engine is asked for: the parts that are on.
    PruneOptions options() const;
    /// The dry run setReports() needs: the run rules, whatever parts are on.
    PruneOptions checkOptions() const;

    int revisionCount() const;     ///< Every revision of the project.
    int prunedRevisions() const;   ///< Revisions whose model data would go.
    int keptRevisions() const;     ///< Revisions that keep their model data.
    int alreadyPruned() const;     ///< Revisions an earlier clean up took it from.
    int freedWithRuns() const;     ///< Of prunedRevisions(), those only the runs keep.
    QVector<Kept> kept() const;    ///< Why revisions keep it, each counted once.
    qint64 modelBytes() const;     ///< About what part 1 frees.
    qint64 runBytes() const;       ///< About what part 2 frees.
    /// Of runBytes(), the HDF5 files beside the project that go when the runs are deleted.
    qint64 resultFileBytes() const;
    qint64 fileBytes() const;      ///< The file now.
    qint64 unusedBytes() const;    ///< Free space inside the file now.
    qint64 freedBytes() const;     ///< About what the parts that are on free inside the file.
    qint64 fileBytesAfter() const; ///< About the file's size afterwards.
    /// What the button promises: what the file loses when it is compacted, else freedBytes().
    qint64 gain() const;
    qint64 diskFree() const { return mDiskFree; }
    bool canCompact() const;
    /// A part that is on has something to do.
    bool canFree() const;

    /// "2.4 GB".
    static QString sizeText(qint64 bytes);

signals:
    /// Any number, part or row changed.
    void changed();
    /// The run rules changed: the dry run no longer answers them.
    void checkNeeded();

private:
    const PruneReport &report() const { return mRuns ? mWithRuns : mRunsKept; }

    State mState;
    QHash<QString, int> mLanes;
    QVector<ScenarioRef> mScenarios;
    QHash<QString, QString> mBaselines;
    PruneReport mWithRuns, mRunsKept;
    QVector<PruneRun> mRows; ///< The runs that would go, largest first.
    qint64 mDiskFree = -1;
    bool mModels = true, mRuns = true, mCompact = true;
    int mOlderThanDays = 30;
    bool mKeepLatest = true;
};

} // namespace openswmmvis::history

#endif // CLEANUPMODEL_H
