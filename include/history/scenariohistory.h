/**
 * @file      scenariohistory.h
 * @brief     A project's scenarios, revisions, runs and changes, read through the engine.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The values here are copies of what the engine's history API (openswmm_scenario.h) reports
 * for a GeoPackage project. The functions in openswmmvis::history::engine are the only GUI code
 * that calls swmm_scn_*: each opens the project, makes its calls and closes it again, so no
 * handle stays open between calls. Run them one at a time, off the GUI thread
 * (ScenarioService does both).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef SCENARIOHISTORY_H
#define SCENARIOHISTORY_H

#include <QDateTime>
#include <QHash>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

namespace openswmmvis::history
{

/// The scenario the others are updated from and follow (C3-38).
inline const QString kBaselineScenario = QStringLiteral("Baseline");

/// Who makes a change: the person responsible, and the script, agent or app acting for them.
struct Actor {
    QString author;       ///< Required for anything that writes history.
    QString agentSession; ///< Script or AI agent acting for the author; empty for none.
    QString app;          ///< "SWMMVis 6.0.0", for example.
};

/// The working copy and what it is based on (swmm_scn_status).
struct Status {
    QString scenario;       ///< Current scenario; empty when on none.
    QString baseRevisionId; ///< Revision the working copy started from; empty before a commit.
    QString baseModelHash;
    QString modelHash;
    bool hasWorkingCopy = false;
    bool dirty = false; ///< The saved working copy differs from its base.
    int objects = 0;
    int added = 0;
    int removed = 0;
    int modified = 0;
    int moved = 0;
    int renamed = 0;
};

/// A scenario or a milestone (swmm_scn_refs).
struct ScenarioRef {
    QString name;
    QString kind; ///< "scenario" or "milestone".
    QString revisionId;
    QString description;
    QString follows; ///< The scenario it follows (Follow Baseline); empty for none.
    QDateTime createdAt;
    QDateTime updatedAt;

    bool isScenario() const { return kind == QLatin1String("scenario"); }
};

/// One revision (swmm_scn_log).
struct Revision {
    QString id;
    QString modelHash;
    QString kind; ///< import, edit, merge, revert, patch, rebase or run-snapshot.
    QString message;
    QString author;
    QString agentSession;
    QString app;
    QString rebasedFrom;
    QDateTime createdAt;
    QStringList parents;    ///< In order; the first is the line the revision continues.
    QStringList scenarios;  ///< Scenarios whose head this is.
    QStringList milestones; ///< Milestones on this revision.
    QStringList runs;       ///< Runs that used this revision.
};

/// One change between two model states (swmm_scn_compare).
struct Change {
    QString objectKind; ///< node, link, subcatchment, curve, option, section, ...
    QString objectId;   ///< The new ID for a rename.
    QString change;     ///< added, removed, modified, moved or renamed.
    QString table;      ///< Table of a modified value; empty for a whole-object change.
    QString column;     ///< Column, "[key] column", "points", "rows" or "text".
    QString oldValue;
    QString newValue;
    QString renamedFrom;
    bool hasExtent = false;
    QRectF extent; ///< Over both sides, in the model's coordinates.
    bool displayUnits = false;

    bool wholeObject() const { return table.isEmpty(); }
};

/// A run kept in the project.
struct Run {
    QString id;
    QString label;      ///< "Run A" for the oldest, then B, C, ...
    QString revisionId; ///< Revision the run used; empty for a run older than the history.
    /// The revision before it on its line: for a run of uncommitted changes (a run-snapshot
    /// revision, on no scenario's line) the working copy's base when it ran.
    QString parentRevisionId;
    QDateTime createdAt;
    QDateTime finishedAt;
    QString engineVersion; ///< Engine that ran it, "6.0.0-alpha.4"; empty when not recorded.
    bool hasContinuity = false;
    double runoffError = 0.0; ///< Continuity error, percent.
    double flowError = 0.0;   ///< Continuity error, percent.
};

/// One setting a run's rules or API calls made (swmm_gpkg_control_actions).
struct ControlAction {
    QDateTime at;   ///< Simulation wall clock, UTC-labeled.
    QString link;   ///< Empty when unknown.
    QString source; ///< "rule" or "api".
    QString rule;   ///< Empty for the API.
    QString kind;   ///< numeric, curve, timeseries, pid; setting, target_setting or status.
    double before = 0.0;
    double after = 0.0;
};

/// A rule added, replaced or removed while a run was going (swmm_gpkg_run_events).
struct RuleChange {
    QDateTime at;   ///< Simulation wall clock, UTC-labeled.
    QString call;   ///< The API call.
    QString rule;   ///< Empty when it has no name.
    QString before; ///< The rule's text; empty for a new rule.
    QString after;  ///< The rule's text; empty for a removed rule.
};

/// What a run's controls did.
struct ControlRecord {
    QVector<ControlAction> actions; ///< In the order they were taken.
    QVector<RuleChange> ruleChanges;
};

/// One entry of the edit journal (swmm_scn_journal).
struct JournalEntry {
    QString session; ///< Editing session that wrote it.
    int seq = 0;     ///< Position in the session, from 1.
    QDateTime at;    ///< UTC.
    QString actor;
    QString agentSession;
    QString description;
    QString objectRefs; ///< JSON array of {kind, id, renamed_from}; empty when none.
    bool undone = false;
    QString revisionId; ///< Revision that committed it; empty while uncommitted.

    /// The entry names object @p kind / @p id, as its ID or the ID it was renamed from.
    bool names(const QString &kind, const QString &id) const;
};

/// The descriptions of the entries that stand (not undone), in order: the commit draft's edits.
QStringList draftEdits(const QVector<JournalEntry> &entries);

/// Everything the history views show, read in one pass.
struct State {
    QString path;
    QString error; ///< Why the read failed; empty on success.
    Status status;
    QVector<ScenarioRef> refs;
    QVector<Revision>
        revisions;     ///< Every revision a scenario, milestone or the base reaches, newest first.
    QVector<Run> runs; ///< Oldest first.
    QVector<Change> changes; ///< The base against the saved working copy.
    /// The patch from the base to the saved working copy (swmm_scn_patch_text): removed objects'
    /// rows and geometry and the journal's notes, for the change views. Empty when it cannot be read.
    QString patch;
    QVector<JournalEntry> journal; ///< The uncommitted entries, oldest first, undone ones too.
    /// Conflicts that kept a follower from its last follow, by scenario (ScenarioService).
    QHash<QString, int> followConflicts;

    bool ok() const { return error.isEmpty(); }
    const Revision *revision(const QString &id) const;
    const Run *run(const QString &id) const;
    /// "R1" for the oldest revision, counting up; empty for an unknown ID.
    QString revisionLabel(const QString &id) const;
    /// Objects and sections that differ from the base, each counted once (the status's counts
    /// count an object both moved and modified in both).
    int changedObjects() const;
    /// The scenario named @p name; nullptr for none.
    const ScenarioRef *scenario(const QString &name) const;
    /// How many revisions only scenario @p name reaches: no other scenario, no milestone and not
    /// the working copy's base. They leave the state when it is deleted.
    int ownRevisions(const QString &name) const;
    /// @p ref follows a scenario whose head it is not built on: it stayed at the last follow, or
    /// it has not been updated since it was made to follow.
    bool isBehind(const ScenarioRef &ref) const;
    /// The newest uncommitted entry that stands and names @p kind / @p id; nullptr for none.
    const JournalEntry *journalEntryFor(const QString &kind, const QString &id) const;
};

/// A patch file's header and what its blocks do (swmm_scn_patch_inspect).
struct PatchInfo {
    QString patchId;
    bool verified = false; ///< The patch-id is the SHA-256 of the body.
    QString title;
    QString author;
    QString agent;
    QDateTime created;
    QString source; ///< File name of the project it came from.
    QString fromRevision;
    QString fromModel;
    QString toRevision; ///< Empty for a working copy.
    QString toModel;
    QString schema;
    int hashVersion = 0;
    QString units; ///< "US" or "SI".
    QString crs;   ///< "EPSG:2229"; empty when undefined.
    QString omitted;
    int blocks = 0; ///< One per object.
    int added = 0;
    int removed = 0;
    int modified = 0;
    int renamed = 0;
    int moved = 0;
    int replaced = 0;
};

/// One candidate of an ambiguous match by location, as the ID map entry that picks it
/// (swmm_scn_apply_candidate). The engine never picks one.
struct MatchCandidate {
    QString kind;        ///< "node" or "link".
    QString source;      ///< The ID the patch gives the node or link.
    QString targetId;    ///< The model's node or link.
    double distance = 0; ///< From the patch's location, in the model's CRS units.
};

/// One change of a patch against the working copy (swmm_scn_apply_get).
struct PatchChange {
    int index = -1; ///< Its index in the report; an answer names the change by it.
    int block = 0;  ///< The patch block (one object) it belongs to.
    QString objectKind;
    QString objectId; ///< As the patch names it.
    QString targetId; ///< In the model, after an ID map or a rename.
    QString change;   ///< The block's change: add, remove, modify, rename, move or replace.
    QString table;    ///< Empty for a whole object.
    QString column;   ///< "geom", "id" for a rename, "row", "rows", "sections", ...
    QString key;
    QString expected; ///< The value the patch expects; see hasExpected.
    QString target;   ///< What the model holds; see hasTarget.
    QString patch;    ///< The value the patch writes; see hasPatch.
    bool hasExpected = false;
    bool hasTarget = false;
    bool hasPatch = false;
    QString status; ///< clean, already, conflict or skip.
    QString reason; ///< Why it conflicts or is skipped.
    QString action; ///< write, keep, take, value or none.
    QString written;
    bool hasExtent = false;
    QRectF extent;             ///< In the model's coordinates.
    QString matchedBy;         ///< id, map or location; empty when the model has no such object.
    double matchDistance = -1; ///< From the patch's location, when it was measured; else -1.
    QVector<MatchCandidate> candidates; ///< An ambiguous match's, nearest first.
};

/// How a patch's objects are found in the model besides their IDs (swmm_scn_patch_check).
struct MatchOptions {
    QString idMapPath;    ///< CSV of source and target IDs; empty for none.
    double tolerance = 0; ///< Match nodes and links by location within this distance, in the
                          ///< model's CRS units; 0 does not.
};

/// An answer to one conflict of an interactive apply.
struct PatchResolution {
    int change = -1; ///< PatchChange::index.
    int choice = 0;  ///< SWMM_SCN_KEEP_TARGET, SWMM_SCN_TAKE_PATCH or SWMM_SCN_USE_VALUE.
    QString value;   ///< SWMM_SCN_USE_VALUE: the value as text.
};

/// What a check or an apply found and did.
struct PatchReport {
    QString patchId;
    QString title;
    int clean = 0;
    int already = 0;
    int conflicts = 0;
    int skipped = 0;
    int resolved = 0;
    int overwritten = 0;
    int written = 0;
    bool applied = false;
    QString refused;    ///< "conflict" or "model" when nothing was written.
    QString appliedIn;  ///< A revision that applied this patch before.
    QString revisionId; ///< The patch revision, when one was committed.
    QVector<PatchChange> changes;
    QStringList warnings; ///< CRS or units differ, applied before, ...
    QStringList modelErrors;
    QStringList modelWarnings;
};

/// One patch of a series (swmm_scn_series_get), with its check's or apply's report.
struct SeriesPatch {
    int index = 0;      ///< Its place in the series, from 1; 0 for a revision create skipped.
    QString path;       ///< Its file; empty for a revision skipped.
    QString revisionId; ///< Create: the revision it was made from. Apply: the one it wrote.
    QString patchId;
    QString title;  ///< Its revision's message.
    QString author; ///< The patch's author.
    /// Create: written or skipped. Check: clean, already, conflict, model or "not checked".
    /// Apply: applied, already, conflict, model or "not applied".
    QString status;
    QString reason;         ///< Why it was skipped, or why it stopped the series.
    bool hasReport = false; ///< A check or apply report is in @c report.
    PatchReport report;
};

/// A series' counts and patches (swmm_scn_series_summary).
struct SeriesReport {
    int written = 0;   ///< Create: files written. Apply: revisions written.
    int skipped = 0;   ///< Create: revisions skipped.
    int stoppedAt = 0; ///< The patch that stopped the series, from 1; 0 when none did.
    QString refused;   ///< "conflict" or "model" when nothing was written.
    QVector<SeriesPatch> patches;
};

/// One change of a scenario's update, with the three values it is decided between
/// (swmm_scn_update_change_get). Under a rebase the changes are the scenario's own; under a
/// merge, or with only some revisions, the source's.
struct UpdateChange {
    int index = -1; ///< Its index in the scenario's changes; an answer names the change by it.
    QString objectKind;
    QString objectId;
    QString table;  ///< Empty for a whole object.
    QString column; ///< Empty for a whole object.
    QString key;
    QString ancestor; ///< The value both started from; see hasAncestor.
    QString source;   ///< The source's value; see hasSource.
    QString scenario; ///< The scenario's value; see hasScenario.
    bool hasAncestor = false;
    bool hasSource = false;
    bool hasScenario = false;
    QString status; ///< clean, already, conflict or skip.
    QString reason;
    int choice = -1; ///< -1 for no answer; SWMM_SCN_KEEP_SCENARIO, _TAKE_SOURCE or _USE_VALUE.
    QString value;   ///< The value of a SWMM_SCN_USE_VALUE answer.
    bool canKeep = false;
    bool canTake = false;
    bool canValue = false;

    bool isConflict() const { return status == QLatin1String("conflict"); }
};

/// One scenario of an update (swmm_scn_update_get).
struct UpdateScenario {
    QString name;
    /// The scenario it is updated onto when that one is in the update too; else the source's
    /// revision it is built on.
    QString builtOn;
    int outcome = 0;    ///< SWMM_SCN_UPDATE_UP_TO_DATE, _CLEAN, _CONFLICT or _COMMIT_FIRST.
    QString revisionId; ///< Its new head; empty when it did not move or in a dry run.
    QString reason;     ///< Why it is a conflict or must commit first.
    QVector<UpdateChange> changes;
};

/// An answer to one conflict of an update.
struct UpdateResolution {
    QString scenario;
    int change = -1; ///< UpdateChange::index, as a dry run with the same method reports it.
    int choice = 0;  ///< SWMM_SCN_KEEP_SCENARIO, SWMM_SCN_TAKE_SOURCE or SWMM_SCN_USE_VALUE.
    QString value;   ///< SWMM_SCN_USE_VALUE: the value as text.
};

/// How to update (SWMM_ScnUpdateOptions).
struct UpdateOptions {
    int method = 0;        ///< SWMM_SCN_UPDATE_REBASE or SWMM_SCN_UPDATE_MERGE.
    QStringList revisions; ///< Only these revisions of the source; empty for all a scenario lacks.
    bool includeChildren = false;
    bool dryRun = false;
    QString message; ///< Every new revision's message; empty for the engine's.
    QVector<UpdateResolution> resolutions;
};

/// What an update did, or in a dry run would do, parents first.
struct UpdateReport {
    QVector<UpdateScenario> scenarios;
    QString batch; ///< `update:<n>` for swmm_scn_update_undo(); empty when nothing moved.
};

/// One conflict of a merge (swmm_scn_merge_conflict_get): ours is the working copy's base, theirs
/// the revision combined into it.
struct MergeConflict {
    int seq = 0; ///< Names the conflict to engine::resolve().
    QString objectKind;
    QString objectId;
    QString table;  ///< Empty for a whole object.
    QString column; ///< Empty for a whole object.
    QString key;
    QString ancestor; ///< The common ancestor's value; see hasAncestor.
    QString ours;     ///< See hasOurs.
    QString theirs;   ///< See hasTheirs.
    bool hasAncestor = false;
    bool hasOurs = false;
    bool hasTheirs = false;
    QString reason;
    int choice = -1; ///< -1 while open; SWMM_SCN_KEEP_TARGET (ours), _TAKE_PATCH or _USE_VALUE.
    QString value;   ///< The value of a SWMM_SCN_USE_VALUE answer.
    bool canTake = false;
    bool canValue = false;
};

/// A merge in progress (swmm_scn_merge_summary, _report and _conflict_get).
struct MergeState {
    QString ours;         ///< The revision the working copy is based on.
    QString theirs;       ///< The revision combined into it.
    QString ancestor;     ///< Their nearest common ancestor.
    int open = 0;         ///< Conflicts without an answer.
    bool written = false; ///< The combined model is in the working copy and loads.
    /// The check or the write of theirs' changes: its warnings name edits one link apart, and
    /// its model errors say why the combined model does not load.
    PatchReport report;
    QVector<MergeConflict> conflicts; ///< Answered ones included, in seq order.
};

/// An answer to one conflict of a merge.
struct MergeAnswer {
    int seq = 0;    ///< MergeConflict::seq.
    int choice = 0; ///< SWMM_SCN_KEEP_TARGET, SWMM_SCN_TAKE_PATCH or SWMM_SCN_USE_VALUE.
    QString value;  ///< SWMM_SCN_USE_VALUE: the value as text, in stored units.
};

/// What Combine into… shows: the merge, and what each side changed since their common ancestor.
struct CombinePlan {
    MergeState merge;
    QVector<Change> theirs; ///< The ancestor against theirs.
    QVector<Change> ours;   ///< The ancestor against ours.
    /// The history once the combine started: with what a commit or a park before it made.
    State state;
    /// The working copy was switched to the target: giving up switches back, discarding.
    bool switched = false;
    QString revisionId; ///< The merge revision, once committed.
};

/// Content kept with a revision under a kind (engine #409), such as the saved map view.
struct Attachment {
    QString revisionId;
    QString kind;
    QString content;
    QString createdAt; ///< UTC, ISO 8601.
    QString actor;     ///< Who attached it.
};

/// What an engine call returned.
struct Result {
    int code = 0;  ///< SWMM_SCN_OK, SWMM_SCN_NOTHING_TO_COMMIT, or a negative error code.
    QString value; ///< A revision ID, a draft, ... as the call says.
    QString error; ///< The engine's message for a negative code.
    /// What the scenarios following this one did, when the call moved its head; null for none.
    std::shared_ptr<const UpdateReport> follow;

    bool ok() const { return code >= 0; }
};

/// What tells one state of the file from another without reading the history: the working
/// copy's status, the heads and the number of runs. Cheap on a file with a live edit record.
struct FileMark {
    Status status;
    QStringList heads; ///< "name revision follows" of each scenario and milestone.
    int runs = 0;

    bool operator==(const FileMark &o) const;
};

/// What a clean up may take (swmm_scn_prune): the engine's defaults delete no run.
struct PruneOptions {
    double runsOlderThanDays = -1.0; ///< Delete runs at least this old; negative keeps every run.
    bool keepLatestRun = false;      ///< Keep the newest run of each revision.
    bool compact = false;            ///< Rewrite the file without its free space.
    bool keepModels = false;         ///< Free no revision's model data.
};

/// A run whose revision is not a scenario head or a milestone.
struct PruneRun {
    QString id;
    QString revisionId; ///< Empty when it has none.
    QDateTime createdAt;
    bool removed = false; ///< Deleted, or to be deleted under the options.
    qint64 bytes = 0;     ///< About how much it takes, its result files included.
    qint64 fileBytes = 0; ///< Of that, its HDF5 result files beside the project.
};

/// How many revisions keep their model data, each under its first reason in this order.
struct PruneKept {
    int heads = 0; ///< Scenario heads and the working copy's base.
    int milestones = 0;
    int runs = 0;        ///< Revisions of kept runs.
    int patches = 0;     ///< Revisions applied patches made.
    int update = 0;      ///< The latest update's, so it can be undone.
    int attachments = 0; ///< Revisions with a saved map view.
    int merge = 0;       ///< The merge in progress.
    int forks = 0;       ///< Where two scenarios branch.
    int shared = 0;      ///< The same model as a kept revision or run.
    int pruned = 0;      ///< An earlier clean up freed theirs already.
};

/// What a clean up frees, or would free. Byte counts of models and runs are estimates.
struct PruneReport {
    int revisions = 0;     ///< Revisions whose model data goes.
    qint64 modelBytes = 0; ///< About how much of the file it takes.
    PruneKept kept;
    QVector<PruneRun> runs;
    qint64 fileBytes = 0;       ///< The file before.
    qint64 freeBytes = 0;       ///< Unused space inside it: now for a check, else afterwards.
    qint64 compactedBytes = -1; ///< The file after compacting; -1 when it was not.
};

/// Which runs an exported project keeps, in the engine's order (SWMM_SCN_EXPORT_RUNS_*).
enum class ExportRuns { All, Newest, None };

/// What an exported project holds besides the model and its input files.
struct ExportOptions {
    bool history = true;               ///< False: the working copy alone, without any run.
    ExportRuns runs = ExportRuns::All; ///< Not read without the history.
    bool resultFiles = true; ///< Copy the runs' HDF5 files. False: those runs have no results.
};

/// An input file the working copy names.
struct ExportFile {
    QString name;        ///< Its name; the stored path when the project holds no copy of it.
    bool stored = false; ///< The project holds a copy, so every export does.
    qint64 bytes = 0;    ///< The copy's size.
};

/// What a project holds, by the parts an export can leave out. Byte counts are estimates.
struct ExportReport {
    int scenarios = 0;
    int milestones = 0;
    int revisions = 0;
    int runs = 0;
    int newestRuns = 0;        ///< The runs ExportRuns::Newest keeps.
    qint64 modelBytes = 0;     ///< The model, its input files and what else always goes.
    qint64 historyBytes = 0;   ///< The revisions and their records.
    qint64 runBytes = 0;       ///< Every run.
    qint64 newestRunBytes = 0; ///< The runs ExportRuns::Newest keeps.
    QVector<ExportFile> files;
    qint64 resultFileBytes = 0;       ///< Of runBytes, the HDF5 files beside the project.
    qint64 newestResultFileBytes = 0; ///< Of newestRunBytes, the same.
};

/// Synchronous calls into the engine. Each opens @p path, works and closes it again.
namespace engine
{
/// The 2D results a run keeps beside its HDF5 results; empty when it has none.
QString runSurfaceFile(const QString &path, const QString &runId);

State readState(const QString &path);
/// The mark of a state that was read.
FileMark markOf(const State &state);
Result readMark(const QString &path, FileMark *mark);
Result commit(const QString &path, const QString &message, const Actor &who);
/// @p onDirty: SWMM_SCN_REFUSE, SWMM_SCN_PARK or SWMM_SCN_DISCARD. Parked changes are by @p who.
Result switchTo(const QString &path, const QString &ref, int onDirty, const Actor &who);
/// Undo revision @p ref as a new revision of kind revert; an empty @p message takes the engine's
/// Revert "<first line>". The value is the new revision, or the base when nothing changed.
Result revert(const QString &path, const QString &ref, const QString &message, const Actor &who);
Result createScenario(const QString &path, const QString &name, const QString &fromRef,
                      const QString &description = {});
/// Give a scenario another name; its followers and its updates take it (swmm_scn_rename).
Result renameScenario(const QString &path, const QString &name, const QString &newName);
/// Delete a scenario's name; its revisions and runs stay in the file (swmm_scn_delete).
Result deleteScenario(const QString &path, const QString &name);
/// Give a project written before history existed a history: its runs and saved model become
/// import revisions (swmm_scn_adopt_history). The value is the number of revisions made; a
/// project that has a revision is left as it is.
Result adoptHistory(const QString &path);
Result tagMilestone(const QString &path, const QString &name, const QString &ref,
                    const QString &note);
/// Empty refs mean the working copy's base and the working copy. @p patch, when given, receives
/// the patch text between the same two states (empty when it cannot be read).
Result compare(const QString &path, const QString &fromRef, const QString &toRef,
               QVector<Change> *changes, QString *patch = nullptr);
/// Put one object of the working copy back as its base has it: the patch of that object from the
/// base to the working copy, written in @p scratchDir and applied in reverse, strictly and without
/// a commit. SWMM_SCN_ERR_CONFLICT or SWMM_SCN_ERR_MODEL leave the working copy as it was.
Result revertObject(const QString &path, const QString &kind, const QString &id,
                    const QString &scratchDir);
/// Which revisions of @p chain changed object @p kind / @p id: @p chain lists revisions newest
/// first, each with its first parent (empty for the first revision). Each entry of @p out is a
/// revision and its change ("added", "modified", ...; "imported" for the first revision), or
/// "untouched" for a revision that left the object alone but changed one of @p connected (each
/// kind, ID). The walk stops at the revision that added the object.
Result objectHistory(const QString &path, const QVector<QPair<QString, QString>> &chain,
                     const QString &kind, const QString &id, QVector<QPair<QString, QString>> *out,
                     const QVector<QPair<QString, QString>> &connected = {});
/// Read a patch file's header (no project needed).
Result inspectPatch(const QString &patchPath, PatchInfo *info);
/// Classify every change of a patch against the working copy; nothing is written. @p mode is
/// SWMM_SCN_APPLY_STRICT, _INTERACTIVE or _FORCE.
Result checkPatch(const QString &path, const QString &patchPath, int mode,
                  const QVector<PatchResolution> &resolutions, PatchReport *report,
                  const MatchOptions &match = {});
/// Apply a patch to the working copy and commit it as a revision of kind patch (an empty
/// @p message takes the engine's "Apply patch: <title>"). @p report is filled also when the
/// apply is refused (SWMM_SCN_ERR_CONFLICT, SWMM_SCN_ERR_MODEL).
Result applyPatch(const QString &path, const QString &patchPath, int mode,
                  const QVector<PatchResolution> &resolutions, const QString &message,
                  const Actor &who, PatchReport *report, const MatchOptions &match = {});
/// Write the patch from @p fromRef to @p toRef (empty: the working copy's base and the working
/// copy) to @p outPath, titled @p title (empty: the newest revision's message) and from @p who.
Result exportPatch(const QString &path, const QString &fromRef, const QString &toRef,
                   const QString &title, const Actor &who, const QString &outPath);
/// Write one patch per revision on @p toRef's first-parent line after @p fromRef (empty
/// @p toRef: the working copy's base) into @p folder, numbered from 0001, each titled with its
/// revision's message and keeping its author. Uncommitted changes are never in a series.
Result createPatchSeries(const QString &path, const QString &fromRef, const QString &toRef,
                         const QString &folder, SeriesReport *report);
/// Check a series (@p patchPaths: files, or one folder) against the working copy, each patch
/// on the result of the ones before it; nothing is written. Answers number the series' changes
/// as one list, in the order the patches apply.
Result checkPatchSeries(const QString &path, const QStringList &patchPaths, int mode,
                        const QVector<PatchResolution> &resolutions, const MatchOptions &match,
                        SeriesReport *report);
/// Apply a series as one revision of kind patch per patch, all or nothing; @p report is filled
/// also when it is refused (SWMM_SCN_ERR_CONFLICT, SWMM_SCN_ERR_MODEL).
Result applyPatchSeries(const QString &path, const QStringList &patchPaths, int mode,
                        const QVector<PatchResolution> &resolutions, const MatchOptions &match,
                        const Actor &who, SeriesReport *report);
/// Update scenarios @p targets (empty: every one built on @p source) with what @p source has
/// that they lack. SWMM_SCN_ERR_CONFLICT means a scenario keeps a conflict or must commit
/// first, the others being updated (or, in a dry run, able to be); @p report is filled then
/// too. The open scenario's working copy follows it when it moves.
Result updateFrom(const QString &path, const QString &source, const QStringList &targets,
                  const UpdateOptions &options, const Actor &who, UpdateReport *report);
/// Move every scenario of update @p batch (empty: the newest not undone) back to the head it
/// had before. SWMM_SCN_ERR_DIRTY when the open scenario would move with uncommitted changes.
Result undoUpdate(const QString &path, const QString &batch);
/// Make @p scenario follow @p source, or none when it is empty (swmm_scn_set_follow).
Result setFollow(const QString &path, const QString &scenario, const QString &source);
/// What prune() would free with @p options; nothing is written.
Result checkPrune(const QString &path, const PruneOptions &options, PruneReport *report);
/// Free the model data of revisions nothing needs, delete runs and compact as @p options says.
/// The revisions' messages, authors and recorded changes stay.
Result prune(const QString &path, const PruneOptions &options, PruneReport *report);
/// What exportProject() would write; nothing is written.
Result checkExport(const QString &path, ExportReport *report);
/// Keep the project at @p path open until the last copy of the result goes; null when it cannot be
/// opened. The calls above open it each time, which for an HDF5 project reads the whole history.
std::shared_ptr<void> keepOpen(const QString &path);
/// Write a copy of the project to @p outPath, an HDF5 project when it ends in .h5 and a GeoPackage
/// otherwise, replacing it once the copy is whole.
/// The project is only read.
Result exportProject(const QString &path, const QString &outPath, const ExportOptions &options);
/// Combine @p theirs (a scenario, revision, milestone or run) into the working copy; an empty
/// @p theirs checks the merge in progress again, which writes the combined model once every
/// conflict has an answer. @p merge is filled whenever there is a merge: also on
/// SWMM_SCN_ERR_CONFLICT (a conflict has no answer) and SWMM_SCN_ERR_MODEL (the combined model
/// does not load).
Result merge(const QString &path, const QString &theirs, MergeState *merge);
/// Answer conflict @p seq of the merge in progress: SWMM_SCN_KEEP_TARGET keeps ours,
/// SWMM_SCN_TAKE_PATCH takes theirs, SWMM_SCN_USE_VALUE writes @p value (stored units).
Result resolve(const QString &path, int seq, int choice, const QString &value);
/// Keep @p content with revision @p ref under @p kind, replacing what it had under that kind.
Result attach(const QString &path, const QString &ref, const QString &kind, const QString &content,
              const Actor &who);
/// The attachments of revision @p ref, by kind; an empty @p kind lists every kind.
Result attachments(const QString &path, const QString &ref, const QString &kind,
                   QVector<Attachment> *out);
/// Write revision @p ref's model to @p inpPath as an .inp file, without switching (G15).
Result exportInp(const QString &path, const QString &ref, const QString &inpPath);
Result journalAppend(const QString &path, const QString &session, const QString &description,
                     const QString &objectRefsJson, const Actor &who);
Result journalUndo(const QString &path, const QString &session);
Result journalRedo(const QString &path, const QString &session);
/// The value is the draft: uncommitted journal entries joined with "; ".
Result journalDraft(const QString &path);
/// The journal entries revision @p revisionId committed, oldest first; an empty ID reads the
/// uncommitted entries, undone ones included.
Result journalEntries(const QString &path, const QString &revisionId, QVector<JournalEntry> *out);
/// One summary value of one run for each of @p ids (result_summary: object type NODE, LINK or
/// SUBCATCH and a variable such as max_flow), in the units the run's report stored: the
/// engine's internal US units (ft, cfs, ft3, seconds). IDs without a value are left out.
Result readRunSummary(const QString &path, const QString &runId, const QString &objectType,
                      const QString &variable, const QStringList &ids,
                      QHash<QString, double> *values);
/// What run @p runId's controls did; empty for a run older than the record.
Result readControlRecord(const QString &path, const QString &runId, ControlRecord *record);
} // namespace engine

} // namespace openswmmvis::history

#endif // SCENARIOHISTORY_H
