/**
 * @file      scenarioservice.h
 * @brief     One project's history: the engine calls and the models the views share.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Each project window owns one service. It is the only GUI caller of the engine's history API
 * (through openswmmvis::history::engine): calls run one at a time, in the order they were made,
 * on a worker thread of the service's own, and their results come back on the GUI thread. A
 * call that writes history is followed by a refresh, which re-reads the state and resets the
 * scenario, revision and change models.
 *
 * History lives in a GeoPackage or HDF5 project. For any other file the service is unavailable and
 * says why.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef SCENARIOSERVICE_H
#define SCENARIOSERVICE_H

#include "history/scenariohistory.h"

#include <QObject>
#include <QSet>
#include <QThreadPool>

#include <atomic>
#include <functional>
#include <memory>

namespace openswmmvis::history
{

class ChangeSetModel;
class RevisionGraphModel;
class ScenarioListModel;

class ScenarioService : public QObject
{
    Q_OBJECT

public:
    using Done = std::function<void(const Result &)>;
    using PatchDone = std::function<void(const Result &, const PatchReport &)>;
    using UpdateDone = std::function<void(const Result &, const UpdateReport &)>;
    using CombineDone = std::function<void(const Result &, const CombinePlan &)>;
    using PruneDone = std::function<void(const Result &, const PruneReport &)>;
    using SeriesDone = std::function<void(const Result &, const SeriesReport &)>;

    explicit ScenarioService(QObject *parent = nullptr);
    ~ScenarioService() override;

    /// The project file; history is available for a .gpkg or .h5 only. Refreshes.
    void setProjectPath(const QString &path);
    QString projectPath() const { return mPath; }
    bool isAvailable() const;
    /// Why history is unavailable; empty when it is available.
    QString unavailableReason() const;

    /// Who the service writes history as. Defaults to $OPENSWMM_AUTHOR, then the account name,
    /// and the app "SWMMVis <version>".
    Actor actor() const { return mActor; }
    void setActor(const Actor &actor) { mActor = actor; }
    /// The editing session journal entries are filed under.
    QString session() const { return mSession; }

    const State &state() const { return mState; }
    /// The status bar's text: "Alt A · 5 uncommitted changes · base R5"; empty before the first
    /// read and without history.
    QString statusText() const;
    bool isBusy() const { return mPending > 0; }

    ScenarioListModel *scenarios() const { return mScenarios; }
    RevisionGraphModel *revisions() const { return mRevisions; }
    /// The compare the overlay, the Changes table and the details panel show.
    ChangeSetModel *changes() const { return mChanges; }

    void refresh();
    /// This window saved its model over the file: nothing in it was changed outside any more.
    void refreshAfterSave();
    /// Read the file's status (engine::readMark) and refresh when something else changed the file
    /// since it was read: for when the user comes back to the window. Objects of the working copy
    /// that changed count as changed outside until the project is saved or opened again here.
    void checkFile();
    /// The saved working copy was changed by something else while the project was open here.
    bool isChangedOutside() const { return mChangedOutside; }
    /// @p kind / @p id is one of the objects that were changed outside.
    bool isChangedOutside(const QString &kind, const QString &id) const
    {
        return mOutside.contains({kind, id});
    }
    int changedOutsideCount() const { return int(mOutside.size()); }
    void commit(const QString &message, Done done = {});
    void switchTo(const QString &ref, int onDirty, Done done = {});
    void createScenario(const QString &name, const QString &fromRef, const QString &description,
                        Done done = {});
    /// Give scenario @p name another name; its baseline run (baselineRun) goes with it.
    void renameScenario(const QString &name, const QString &newName, Done done = {});
    /// Delete scenario @p name, not its revisions or runs; its baseline run is forgotten.
    void deleteScenario(const QString &name, Done done = {});
    /// Give a project written before history existed a history (engine::adoptHistory).
    void adoptHistory(Done done = {});
    /// The run a scenario's results are compared with, as New scenario from this run… keeps it;
    /// empty when none is kept. The project file has no place for it: it is kept in the app's
    /// settings, per project file and scenario.
    QString baselineRun(const QString &scenario) const;
    /// Keep @p runId as @p scenario's baseline run; an empty @p runId forgets it.
    void setBaselineRun(const QString &scenario, const QString &runId);
    /// The run @p runId's results are compared with: the run kept for the working copy's
    /// scenario (baselineRun), else the newest run of the nearest earlier revision on @p runId's
    /// first-parent line that has one. Empty when there is none.
    QString baselineFor(const QString &runId) const;
    /// The newest run of the working copy's line: of its base or, walking back, of the nearest
    /// revision with one. A run of uncommitted changes counts with the revision it started from.
    QString latestRun() const;
    /// Read one summary value (engine::readRunSummary) of two runs for @p ids, on the worker.
    void readRunSummaries(const QString &baselineRun, const QString &comparedRun,
                          const QString &objectType, const QString &variable,
                          const QStringList &ids,
                          std::function<void(const Result &, const QHash<QString, double> &baseline,
                                             const QHash<QString, double> &compared)>
                              done);
    /// Read what run @p runId's controls did (engine::readControlRecord), on the worker.
    void readControlRecord(const QString &runId,
                           std::function<void(const Result &, const ControlRecord &)> done);
    /// Undo a revision as a new revision of kind revert; workingCopyReplaced() follows when it
    /// changed the working copy.
    void revert(const QString &ref, const QString &message, Done done = {});
    void tagMilestone(const QString &name, const QString &ref, const QString &note, Done done = {});
    /// Keep @p content with revision @p revisionId under @p kind (a saved map view: "view").
    void attach(const QString &revisionId, const QString &kind, const QString &content,
                Done done = {});
    /// What each of @p revisions keeps under @p kind, by revision ID; a revision with nothing
    /// is absent.
    void attachmentsOf(const QStringList &revisions, const QString &kind,
                       std::function<void(const QHash<QString, Attachment> &)> done);
    /// Write revision @p revisionId's model to @p inpPath, for a map of it beside the working
    /// copy's (G15). Nothing in the history changes.
    void exportModel(const QString &revisionId, const QString &inpPath, Done done);
    /// Compare two refs (empty: the base and the working copy) into the changes model;
    /// compareChanged() follows once it is there.
    void compare(const QString &fromRef, const QString &toRef, Done done = {});
    /// Compare two refs for a caller of its own, with the patch text between them; the changes
    /// model is left as it is.
    void readChanges(
        const QString &fromRef, const QString &toRef,
        std::function<void(const Result &, const QVector<Change> &, const QString &patch)> done);
    /// The changes model's compare: refs as given to compare(), empty for the default (the base
    /// and the working copy).
    QString compareFrom() const { return mCompareFrom; }
    QString compareTo() const { return mCompareTo; }
    /// The revision the changes model compares from; empty when it cannot be resolved.
    QString compareFromRevision() const;
    /// The changes model shows the working copy (and Revert this change can apply).
    bool comparesWorkingCopy() const { return mCompareTo.isEmpty(); }
    /// The revisions on the first-parent line up to @p revisionId that changed an object, newest
    /// first: each a revision ID and its change ("modified", "added", "imported", ...), or
    /// "untouched" for one that changed only objects of @p connected (engine::objectHistory).
    void objectHistory(const QString &kind, const QString &id, const QString &revisionId,
                       std::function<void(const QVector<QPair<QString, QString>> &)> done,
                       const QVector<QPair<QString, QString>> &connected = {});
    /// Put one object of the saved working copy back as its base has it; workingCopyReplaced()
    /// follows on success.
    void revertObject(const QString &kind, const QString &id, Done done = {});
    /// Read a patch file's header.
    void inspectPatch(const QString &patchPath,
                      std::function<void(const Result &, const PatchInfo &)> done);
    /// Check a patch against the saved working copy; nothing is written.
    void checkPatch(const QString &patchPath, int mode, const QVector<PatchResolution> &resolutions,
                    PatchDone done, const MatchOptions &match = {});
    /// Apply a patch to the saved working copy and commit it; workingCopyReplaced() follows when
    /// it wrote changes.
    void applyPatch(const QString &patchPath, int mode, const QVector<PatchResolution> &resolutions,
                    const QString &message, PatchDone done, const MatchOptions &match = {});
    /// Check a patch series against the saved working copy; nothing is written.
    void checkPatchSeries(const QStringList &patchPaths, int mode,
                          const QVector<PatchResolution> &resolutions, const MatchOptions &match,
                          SeriesDone done);
    /// Apply a patch series, one revision per patch, all or nothing; workingCopyReplaced()
    /// follows when it wrote revisions.
    void applyPatchSeries(const QStringList &patchPaths, int mode,
                          const QVector<PatchResolution> &resolutions, const MatchOptions &match,
                          SeriesDone done);
    /// Write the patch between two refs (empty: the base and the working copy) to @p outPath.
    void exportPatch(const QString &fromRef, const QString &toRef, const QString &title,
                     const QString &outPath, Done done = {});
    /// Write one patch per revision after @p fromRef up to @p toRef (empty: the base) into
    /// @p folder (engine::createPatchSeries).
    void exportPatchSeries(const QString &fromRef, const QString &toRef, const QString &folder,
                           SeriesDone done);
    /// What updating @p targets (empty: every scenario built on @p source) would do: a dry run,
    /// nothing is written. SWMM_SCN_ERR_CONFLICT is an answer here, not a failure.
    void checkUpdate(const QString &source, const QStringList &targets, UpdateOptions options,
                     UpdateDone done);
    /// Update @p targets from @p source. SWMM_SCN_ERR_CONFLICT means some scenarios kept a
    /// conflict while the others moved: it is not reported as a failure. workingCopyReplaced()
    /// follows when the open scenario moved.
    void updateFrom(const QString &source, const QStringList &targets, UpdateOptions options,
                    UpdateDone done);
    /// Move every scenario of update @p batch back; @p movesOpenScenario when the open scenario
    /// was one of them, for workingCopyReplaced().
    void undoUpdate(const QString &batch, bool movesOpenScenario, Done done = {});
    /// Make @p scenario follow @p source from its next revision on, or none when it is empty.
    /// Nothing moves now.
    void setFollow(const QString &scenario, const QString &source, Done done = {});
    /// What a clean up with @p options would free and, in @p runsKept, what it would with every
    /// run kept: a dry run, nothing is written.
    void checkPrune(
        const PruneOptions &options,
        std::function<void(const Result &, const PruneReport &, const PruneReport &runsKept)> done);
    /// Clean up the history (engine::prune). The history is read again also when it fails: a
    /// compaction without room for it leaves what was freed before it.
    void prune(const PruneOptions &options, PruneDone done);
    /// What exportProject() would write (engine::checkExport); nothing is written.
    void checkExport(std::function<void(const Result &, const ExportReport &)> done);
    /// Write a copy of the project to @p outPath. The project is only read, so nothing is
    /// refreshed; the caller reports a failure.
    void exportProject(const QString &outPath, const ExportOptions &options, Done done);
    /// Combine into…: switch the working copy to @p target (uncommitted changes: @p onDirty),
    /// combine @p source into it and compare their common ancestor with each side.
    /// SWMM_SCN_ERR_CONFLICT (a conflict waits for an answer), SWMM_SCN_ERR_MODEL (the combined
    /// model does not load) and SWMM_SCN_NOTHING_TO_COMMIT are answers, not failures. Nothing is
    /// refreshed: finishCombine() follows, or a switch with SWMM_SCN_DISCARD gives the merge up.
    void startCombine(const QString &source, const QString &target, int onDirty, CombineDone done);
    /// Answer the merge's conflicts, write the combined model and commit the merge revision (the
    /// plan's revisionId); workingCopyReplaced() follows. On SWMM_SCN_ERR_MODEL the merge keeps
    /// its answers and the plan's merge says why.
    void finishCombine(const QVector<MergeAnswer> &answers, CombineDone done);
    void journalAppend(const QString &description, const QString &objectRefsJson = {});
    /// Flag the newest entry undone; when it is committed, append "Undo <description>".
    void journalUndo(const QString &description);
    /// Clear the flag of the entry undone last; when there is none, append @p description.
    void journalRedo(const QString &description);
    void journalDraft(Done done);
    /// The uncommitted journal entries, oldest first, undone ones included.
    void journalEntries(std::function<void(const Result &, const QVector<JournalEntry> &)> done);

signals:
    /// A refresh landed: state() and the models are new.
    void stateChanged();
    void busyChanged(bool busy);
    /// A call failed; @p operation is the action's name ("Commit", "Switch", ...).
    void operationFailed(const QString &operation, const QString &message);
    /// The working copy now holds another revision: reload the model from the file.
    void workingCopyReplaced();
    /// A commit recorded revision @p revisionId; the journal's entries so far are stamped.
    void committed(const QString &revisionId);
    /// A call moved a followed scenario's head: @p report says which followers moved with it
    /// and which stayed. @p previousHeads holds every scenario's head before the call, by name.
    /// The state that shows it follows with the next stateChanged().
    void followed(const openswmmvis::history::UpdateReport &report,
                  const QHash<QString, QString> &previousHeads);
    /// checkFile() found the working copy changed by something else; state() is the new one.
    void changedOutside();
    /// The changes model holds a new compare (after a refresh or compare()).
    void compareChanged();

private:
    /// Run @p work on the worker, then @p then on the GUI thread.
    void enqueue(std::function<Result()> work, std::function<void(const Result &)> then);
    /// A call that writes history: report a failure, refresh on success.
    void write(const QString &operation, std::function<Result()> work, Done done,
               bool replacesWorkingCopy = false);
    void setState(const State &state);

    bool isHdf5() const;

    QString mPath;
    std::shared_ptr<void> mOpen; ///< Keeps an HDF5 project open while it is this one's.
    QString mSession;
    Actor mActor;
    State mState;
    QThreadPool mWorker;
    int mPending = 0;
    /// Set once the queued refresh starts reading; null when none is queued.
    std::shared_ptr<std::atomic_bool> mQueuedRefresh;
    int mRefreshes = 0;        ///< Refreshes asked for so far.
    bool mFindOutside = false; ///< The next state differs by an edit made outside.
    bool mChangedOutside = false;
    QSet<QPair<QString, QString>> mOutside; ///< Objects changed outside, by kind and ID.
    QHash<QString, int> mFollowConflicts;   ///< See State::followConflicts.
    QString mCompareFrom;
    QString mCompareTo;
    ScenarioListModel *mScenarios = nullptr;
    RevisionGraphModel *mRevisions = nullptr;
    ChangeSetModel *mChanges = nullptr;
};

} // namespace openswmmvis::history

#endif // SCENARIOSERVICE_H
