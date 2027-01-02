/**
 * @file      scenarioservice.cpp
 * @brief     One project's history: the engine calls and the models the views share.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/scenarioservice.h"

#include "history/changesetmodel.h"
#include "history/revisiongraphmodel.h"
#include "history/scenariolistmodel.h"
#include "version.h"

#include <openswmm/engine/openswmm_scenario.h>

#include <QFileInfo>
#include <QFutureWatcher>
#include <QSet>
#include <QSettings>
#include <QTemporaryDir>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <memory>
#include <utility>

namespace openswmmvis::history
{

namespace
{

/// Settings key of the kept baseline runs: project file -> (scenario -> run ID).
const QString kBaselineRuns = QStringLiteral("history/baselineRuns");

Actor defaultActor()
{
    Actor a;
    a.author = qEnvironmentVariable("OPENSWMM_AUTHOR");
    if (a.author.isEmpty())
        a.author = qEnvironmentVariable("USER");
    if (a.author.isEmpty())
        a.author = qEnvironmentVariable("USERNAME");
    // The full version, as the status bar shows it: an alpha build is not its release.
    a.app = QStringLiteral("SWMMVis " SWMM_VERSION_FULL);
    return a;
}

} // namespace

ScenarioService::ScenarioService(QObject *parent)
    : QObject(parent),
      mSession(
          QStringLiteral("swmmvis-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))),
      mActor(defaultActor()), mScenarios(new ScenarioListModel(this)),
      mRevisions(new RevisionGraphModel(this)), mChanges(new ChangeSetModel(this))
{
    // One worker: history calls on one file run in the order they were made.
    mWorker.setMaxThreadCount(1);
}

ScenarioService::~ScenarioService()
{
    mWorker.waitForDone();
}

void ScenarioService::setProjectPath(const QString &path)
{
    if (path == mPath)
        return;
    mPath = path;
    mCompareFrom.clear();
    mCompareTo.clear();
    setState(State{});
    mOpen.reset();
    if (isHdf5() && isAvailable()) {
        auto open = std::make_shared<std::shared_ptr<void>>();
        enqueue(
            [path, open] {
                *open = engine::keepOpen(path);
                return Result{}; // the refresh reports a project that cannot be opened
            },
            [this, path, open](const Result &) {
                if (path == mPath)
                    mOpen = *open;
            });
    }
    refresh();
}

bool ScenarioService::isHdf5() const
{
    return mPath.endsWith(QLatin1String(".h5")); // as the engine names one
}

bool ScenarioService::isAvailable() const
{
    return unavailableReason().isEmpty();
}

QString ScenarioService::unavailableReason() const
{
    const QFileInfo file(mPath);
    if (mPath.isEmpty() ||
        !(file.suffix().compare(QLatin1String("gpkg"), Qt::CaseInsensitive) == 0 || isHdf5()))
        return tr("History is kept in a GeoPackage or HDF5 project. Save the model as a .gpkg or "
                  ".h5 file to use scenarios and revisions.");
    if (!file.exists())
        return tr("Save the project to start its history.");
    return {};
}

void ScenarioService::enqueue(std::function<Result()> work,
                              std::function<void(const Result &)> then)
{
    if (++mPending == 1)
        emit busyChanged(true);
    auto *watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, then] {
        const Result r = watcher->result();
        watcher->deleteLater();
        if (r.follow) {
            for (const UpdateScenario &s : r.follow->scenarios) {
                const int n =
                    int(std::count_if(s.changes.cbegin(), s.changes.cend(),
                                      [](const UpdateChange &c) { return c.isConflict(); }));
                if (n > 0 && s.outcome == SWMM_SCN_UPDATE_CONFLICT)
                    mFollowConflicts.insert(s.name, n);
                else
                    mFollowConflicts.remove(s.name);
            }
            QHash<QString, QString> heads;
            for (const ScenarioRef &ref : std::as_const(mState.refs))
                if (ref.isScenario())
                    heads.insert(ref.name, ref.revisionId);
            emit followed(*r.follow, heads);
        }
        if (then)
            then(r);
        if (--mPending == 0)
            emit busyChanged(false);
    });
    watcher->setFuture(QtConcurrent::run(&mWorker, std::move(work)));
}

QString ScenarioService::statusText() const
{
    if (!isAvailable() || mState.path.isEmpty() || !mState.ok())
        return {};
    const Status &st = mState.status;
    if (st.baseRevisionId.isEmpty() && mState.revisions.isEmpty())
        return tr("No revisions yet");
    QStringList parts;
    parts << (st.scenario.isEmpty() ? tr("No scenario") : st.scenario);
    if (st.dirty) {
        const int n = mState.changedObjects();
        parts << (n == 1 ? tr("1 uncommitted change") : tr("%1 uncommitted changes").arg(n));
    }
    const QString base = mState.revisionLabel(st.baseRevisionId);
    if (!base.isEmpty())
        parts << tr("base %1").arg(base);
    if (mChangedOutside)
        parts << tr("changed outside SWMMVis");
    return parts.join(QStringLiteral(" · "));
}

void ScenarioService::refresh()
{
    if (!isAvailable()) {
        setState(State{});
        return;
    }
    ++mRefreshes;
    // A refresh still waiting for the worker reads the file late enough; one already reading
    // may miss what was written since, so queue another.
    if (mQueuedRefresh && !mQueuedRefresh->load())
        return;
    auto started = std::make_shared<std::atomic_bool>(false);
    mQueuedRefresh = started;
    auto state = std::make_shared<State>();
    const QString path = mPath;
    enqueue(
        [path, state, started] {
            started->store(true);
            *state = engine::readState(path);
            return Result{};
        },
        [this, state, started](const Result &) {
            if (mQueuedRefresh == started)
                mQueuedRefresh.reset();
            if (!state->ok())
                emit operationFailed(tr("Read history"), state->error);
            setState(*state);
        });
}

void ScenarioService::refreshAfterSave()
{
    mFindOutside = false;
    mChangedOutside = false;
    mOutside.clear();
    refresh();
}

void ScenarioService::checkFile()
{
    // Not before the first read, and not while a call of this service is about to change it.
    if (!isAvailable() || mState.path.isEmpty() || !mState.ok() || isBusy())
        return;
    auto mark = std::make_shared<FileMark>();
    const QString path = mPath;
    const int refreshes = mRefreshes;
    enqueue([path, mark] { return engine::readMark(path, mark.get()); },
            [this, mark, path, refreshes](const Result &r) {
                // A refresh asked for since reads whatever was written here: a save, a run.
                if (!r.ok() || path != mPath || refreshes != mRefreshes)
                    return;
                const FileMark known = engine::markOf(mState);
                if (*mark == known)
                    return;
                mFindOutside = mark->status.modelHash != known.status.modelHash ||
                               mark->status.scenario != known.status.scenario;
                refresh();
            });
}

namespace
{
/// Each changed object's changes as one text, to tell two reads of the working copy apart.
QHash<QPair<QString, QString>, QStringList> changesByObject(const State &state)
{
    QHash<QPair<QString, QString>, QStringList> out;
    for (const Change &c : state.changes)
        out[{c.objectKind, c.objectId}]
            << QStringList{c.change, c.table, c.column, c.oldValue, c.newValue}.join(
                   QLatin1Char('\x1f'));
    return out;
}
} // namespace

void ScenarioService::setState(const State &state)
{
    const bool outside = std::exchange(mFindOutside, false);
    if (outside) {
        mChangedOutside = true;
        const auto before = changesByObject(mState), after = changesByObject(state);
        for (auto it = before.cbegin(); it != before.cend(); ++it)
            if (after.value(it.key()) != it.value())
                mOutside.insert(it.key());
        for (auto it = after.cbegin(); it != after.cend(); ++it)
            if (!before.contains(it.key()))
                mOutside.insert(it.key());
    } else if (state.path.isEmpty()) {
        mChangedOutside = false;
        mOutside.clear();
    }
    mState = state;
    mState.followConflicts = mFollowConflicts;
    mScenarios->setState(mState);
    mRevisions->setState(mState);
    if (mCompareFrom.isEmpty() && mCompareTo.isEmpty()) {
        const QString base = mState.revisionLabel(mState.status.baseRevisionId);
        mChanges->setChanges(mState.changes,
                             base.isEmpty() ? tr("Base") : tr("%1 (base)").arg(base),
                             tr("Working copy"), mState.patch);
        emit compareChanged();
    } else {
        compare(mCompareFrom, mCompareTo);
    }
    emit stateChanged();
    if (outside)
        emit changedOutside();
}

void ScenarioService::write(const QString &operation, std::function<Result()> work, Done done,
                            bool replacesWorkingCopy)
{
    if (!isAvailable()) {
        Result r;
        r.code = -1;
        r.error = unavailableReason();
        emit operationFailed(operation, r.error);
        if (done)
            done(r);
        return;
    }
    enqueue(std::move(work), [this, operation, done, replacesWorkingCopy](const Result &r) {
        if (!r.ok())
            emit operationFailed(operation, r.error);
        else if (replacesWorkingCopy)
            emit workingCopyReplaced();
        if (done)
            done(r);
        if (r.ok())
            refresh();
    });
}

void ScenarioService::commit(const QString &message, Done done)
{
    const QString path = mPath;
    const Actor who = mActor;
    write(
        tr("Commit"), [path, message, who] { return engine::commit(path, message, who); },
        [this, done](const Result &r) {
            if (r.ok() && r.code != SWMM_SCN_NOTHING_TO_COMMIT)
                emit committed(r.value);
            if (done)
                done(r);
        });
}

void ScenarioService::switchTo(const QString &ref, int onDirty, Done done)
{
    const QString path = mPath;
    const Actor who = mActor;
    write(
        tr("Switch"),
        [path, ref, onDirty, who] { return engine::switchTo(path, ref, onDirty, who); },
        std::move(done), true);
}

void ScenarioService::createScenario(const QString &name, const QString &fromRef,
                                     const QString &description, Done done)
{
    const QString path = mPath;
    write(
        tr("New scenario"),
        [path, name, fromRef, description] {
            return engine::createScenario(path, name, fromRef, description);
        },
        std::move(done));
}

void ScenarioService::renameScenario(const QString &name, const QString &newName, Done done)
{
    const QString path = mPath;
    write(
        tr("Rename"), [path, name, newName] { return engine::renameScenario(path, name, newName); },
        [this, name, newName, done](const Result &r) {
            if (r.ok()) {
                setBaselineRun(newName, baselineRun(name));
                setBaselineRun(name, {});
                if (const int n = mFollowConflicts.take(name))
                    mFollowConflicts.insert(newName, n);
            }
            if (done)
                done(r);
        });
}

void ScenarioService::deleteScenario(const QString &name, Done done)
{
    const QString path = mPath;
    write(
        tr("Delete"), [path, name] { return engine::deleteScenario(path, name); },
        [this, name, done](const Result &r) {
            if (r.ok()) {
                setBaselineRun(name, {});
                mFollowConflicts.remove(name);
            }
            if (done)
                done(r);
        });
}

void ScenarioService::adoptHistory(Done done)
{
    const QString path = mPath;
    write(tr("Adopt history"), [path] { return engine::adoptHistory(path); }, std::move(done));
}

QString ScenarioService::baselineRun(const QString &scenario) const
{
    const QVariantMap projects = QSettings().value(kBaselineRuns).toMap();
    return projects.value(QFileInfo(mPath).absoluteFilePath()).toMap().value(scenario).toString();
}

void ScenarioService::setBaselineRun(const QString &scenario, const QString &runId)
{
    QSettings settings;
    QVariantMap projects = settings.value(kBaselineRuns).toMap();
    const QString project = QFileInfo(mPath).absoluteFilePath();
    QVariantMap runs = projects.value(project).toMap();
    if (runId.isEmpty())
        runs.remove(scenario);
    else
        runs.insert(scenario, runId);
    if (runs.isEmpty())
        projects.remove(project);
    else
        projects.insert(project, runs);
    settings.setValue(kBaselineRuns, projects);
}

namespace
{
/// Runs of @p revisionId, newest first; with @p snapshots also the runs of uncommitted changes
/// that started from it (their own revisions are on no scenario's line).
QStringList runsAt(const State &state, const QString &revisionId, bool snapshots)
{
    QStringList ids;
    for (auto it = state.runs.crbegin(); it != state.runs.crend(); ++it)
        if (it->revisionId == revisionId ||
            (snapshots && it->parentRevisionId == revisionId && !state.revision(it->revisionId)))
            ids << it->id;
    return ids;
}
} // namespace

QString ScenarioService::baselineFor(const QString &runId) const
{
    const Run *run = mState.run(runId);
    if (!run || run->revisionId.isEmpty())
        return {};
    const QString kept = baselineRun(mState.status.scenario);
    if (!kept.isEmpty() && kept != runId && mState.run(kept))
        return kept;
    QSet<QString> seen;
    for (QString at = run->parentRevisionId; !at.isEmpty() && !seen.contains(at);) {
        seen.insert(at);
        QStringList runs = runsAt(mState, at, false);
        runs.removeAll(runId);
        if (!runs.isEmpty())
            return runs.first();
        const Revision *r = mState.revision(at);
        at = r ? r->parents.value(0) : QString();
    }
    return {};
}

QString ScenarioService::latestRun() const
{
    QSet<QString> seen;
    for (QString at = mState.status.baseRevisionId; !at.isEmpty() && !seen.contains(at);) {
        seen.insert(at);
        const QStringList runs = runsAt(mState, at, true);
        if (!runs.isEmpty())
            return runs.first();
        const Revision *r = mState.revision(at);
        at = r ? r->parents.value(0) : QString();
    }
    return {};
}

void ScenarioService::readRunSummaries(
    const QString &baselineRun, const QString &comparedRun, const QString &objectType,
    const QString &variable, const QStringList &ids,
    std::function<void(const Result &, const QHash<QString, double> &,
                       const QHash<QString, double> &)>
        done)
{
    if (!isAvailable()) {
        if (done)
            done(Result{SWMM_SCN_ERR, {}, unavailableReason()}, {}, {});
        return;
    }
    const QString path = mPath;
    auto baseline = std::make_shared<QHash<QString, double>>();
    auto compared = std::make_shared<QHash<QString, double>>();
    enqueue(
        [path, baselineRun, comparedRun, objectType, variable, ids, baseline, compared] {
            const Result r = engine::readRunSummary(path, baselineRun, objectType, variable, ids,
                                                    baseline.get());
            return r.ok() ? engine::readRunSummary(path, comparedRun, objectType, variable, ids,
                                                   compared.get())
                          : r;
        },
        [baseline, compared, done](const Result &r) {
            if (done)
                done(r, *baseline, *compared);
        });
}

void ScenarioService::readControlRecord(
    const QString &runId, std::function<void(const Result &, const ControlRecord &)> done)
{
    const QString path = mPath;
    auto record = std::make_shared<ControlRecord>();
    enqueue([path, runId, record] { return engine::readControlRecord(path, runId, record.get()); },
            [record, done](const Result &r) { done(r, *record); });
}

void ScenarioService::revert(const QString &ref, const QString &message, Done done)
{
    const QString path = mPath;
    const Actor who = mActor;
    write(
        tr("Undo revision"),
        [path, ref, message, who] { return engine::revert(path, ref, message, who); },
        [this, done](const Result &r) {
            if (r.ok() && r.code != SWMM_SCN_NOTHING_TO_COMMIT)
                emit workingCopyReplaced();
            if (done)
                done(r);
        });
}

void ScenarioService::tagMilestone(const QString &name, const QString &ref, const QString &note,
                                   Done done)
{
    const QString path = mPath;
    write(
        tr("Milestone"),
        [path, name, ref, note] { return engine::tagMilestone(path, name, ref, note); },
        std::move(done));
}

void ScenarioService::attach(const QString &revisionId, const QString &kind, const QString &content,
                             Done done)
{
    const QString path = mPath;
    const Actor who = mActor;
    write(
        tr("Saving the view"),
        [path, revisionId, kind, content, who] {
            return engine::attach(path, revisionId, kind, content, who);
        },
        std::move(done));
}

void ScenarioService::attachmentsOf(const QStringList &revisions, const QString &kind,
                                    std::function<void(const QHash<QString, Attachment> &)> done)
{
    if (!isAvailable() || revisions.isEmpty()) {
        if (done)
            done({});
        return;
    }
    const QString path = mPath;
    auto out = std::make_shared<QHash<QString, Attachment>>();
    enqueue(
        [path, revisions, kind, out] {
            for (const QString &revision : revisions) {
                QVector<Attachment> found;
                const Result r = engine::attachments(path, revision, kind, &found);
                if (!r.ok())
                    return r;
                if (!found.isEmpty())
                    out->insert(revision, found.first());
            }
            return Result{};
        },
        [out, done](const Result &) {
            if (done)
                done(*out);
        });
}

void ScenarioService::compare(const QString &fromRef, const QString &toRef, Done done)
{
    mCompareFrom = fromRef;
    mCompareTo = toRef;
    if (!isAvailable())
        return;
    const QString path = mPath;
    auto changes = std::make_shared<QVector<Change>>();
    auto patch = std::make_shared<QString>();
    enqueue([path, fromRef, toRef, changes,
             patch] { return engine::compare(path, fromRef, toRef, changes.get(), patch.get()); },
            [this, fromRef, toRef, changes, patch, done](const Result &r) {
                if (!r.ok()) {
                    emit operationFailed(tr("Compare"), r.error);
                } else {
                    const auto label = [this](const QString &ref, const QString &none) {
                        if (ref.isEmpty())
                            return none;
                        const QString rev = mState.revisionLabel(ref);
                        return rev.isEmpty() ? ref : rev;
                    };
                    const QString base = mState.revisionLabel(mState.status.baseRevisionId);
                    mChanges->setChanges(*changes, label(fromRef, tr("%1 (base)").arg(base)),
                                         label(toRef, tr("Working copy")), *patch);
                    emit compareChanged();
                }
                if (done)
                    done(r);
            });
}

void ScenarioService::readChanges(
    const QString &fromRef, const QString &toRef,
    std::function<void(const Result &, const QVector<Change> &, const QString &)> done)
{
    if (!isAvailable())
        return;
    const QString path = mPath;
    auto changes = std::make_shared<QVector<Change>>();
    auto patch = std::make_shared<QString>();
    enqueue([path, fromRef, toRef, changes,
             patch] { return engine::compare(path, fromRef, toRef, changes.get(), patch.get()); },
            [this, changes, patch, done](const Result &r) {
                if (!r.ok())
                    emit operationFailed(tr("Compare"), r.error);
                if (done)
                    done(r, *changes, *patch);
            });
}

QString ScenarioService::compareFromRevision() const
{
    if (mCompareFrom.isEmpty())
        return mState.status.baseRevisionId;
    for (const ScenarioRef &ref : mState.refs)
        if (ref.name == mCompareFrom)
            return ref.revisionId;
    for (const Revision &r : mState.revisions)
        if (r.id.startsWith(mCompareFrom))
            return r.id;
    return {};
}

void ScenarioService::objectHistory(
    const QString &kind, const QString &id, const QString &revisionId,
    std::function<void(const QVector<QPair<QString, QString>> &)> done,
    const QVector<QPair<QString, QString>> &connected)
{
    if (!isAvailable() || revisionId.isEmpty()) {
        if (done)
            done({});
        return;
    }
    // The first-parent line, newest first, from what the state already holds.
    QVector<QPair<QString, QString>> chain;
    QSet<QString> seen;
    for (QString at = revisionId; !at.isEmpty() && !seen.contains(at);) {
        seen.insert(at);
        const Revision *r = mState.revision(at);
        if (!r)
            break;
        const QString parent = r->parents.value(0);
        chain.push_back({at, parent});
        at = parent;
    }
    const QString path = mPath;
    auto out = std::make_shared<QVector<QPair<QString, QString>>>();
    enqueue(
        [path, chain, kind, id, out, connected] {
            return engine::objectHistory(path, chain, kind, id, out.get(), connected);
        },
        [this, out, done](const Result &r) {
            if (!r.ok())
                emit operationFailed(tr("Read history"), r.error);
            if (done)
                done(r.ok() ? *out : QVector<QPair<QString, QString>>());
        });
}

void ScenarioService::revertObject(const QString &kind, const QString &id, Done done)
{
    const QString path = mPath;
    write(
        tr("Revert change"),
        [path, kind, id] {
            // The one-object patch is a step of the call: it goes when the call ends.
            QTemporaryDir scratch;
            if (!scratch.isValid()) {
                Result r;
                r.code = SWMM_SCN_ERR;
                r.error = QStringLiteral("No folder for the patch: %1").arg(scratch.errorString());
                return r;
            }
            return engine::revertObject(path, kind, id, scratch.path());
        },
        std::move(done), true);
}

void ScenarioService::inspectPatch(const QString &patchPath,
                                   std::function<void(const Result &, const PatchInfo &)> done)
{
    auto info = std::make_shared<PatchInfo>();
    enqueue([patchPath, info] { return engine::inspectPatch(patchPath, info.get()); },
            [done, info](const Result &r) {
                if (done)
                    done(r, *info);
            });
}

void ScenarioService::checkPatch(const QString &patchPath, int mode,
                                 const QVector<PatchResolution> &resolutions, PatchDone done,
                                 const MatchOptions &match)
{
    auto report = std::make_shared<PatchReport>();
    const QString path = mPath;
    if (!isAvailable()) {
        Result r;
        r.code = -1;
        r.error = unavailableReason();
        if (done)
            done(r, *report);
        return;
    }
    enqueue(
        [path, patchPath, mode, resolutions, report, match] {
            return engine::checkPatch(path, patchPath, mode, resolutions, report.get(), match);
        },
        [done, report](const Result &r) {
            if (done)
                done(r, *report);
        });
}

void ScenarioService::applyPatch(const QString &patchPath, int mode,
                                 const QVector<PatchResolution> &resolutions,
                                 const QString &message, PatchDone done, const MatchOptions &match)
{
    auto report = std::make_shared<PatchReport>();
    const QString path = mPath;
    const Actor who = mActor;
    write(
        tr("Apply patch"),
        [path, patchPath, mode, resolutions, message, who, report, match] {
            return engine::applyPatch(path, patchPath, mode, resolutions, message, who,
                                      report.get(), match);
        },
        [this, done, report](const Result &r) {
            if (r.ok() && report->written > 0)
                emit workingCopyReplaced();
            if (done)
                done(r, *report);
        });
}

void ScenarioService::checkPatchSeries(const QStringList &patchPaths, int mode,
                                       const QVector<PatchResolution> &resolutions,
                                       const MatchOptions &match, SeriesDone done)
{
    auto report = std::make_shared<SeriesReport>();
    const QString path = mPath;
    if (!isAvailable()) {
        Result r;
        r.code = -1;
        r.error = unavailableReason();
        if (done)
            done(r, *report);
        return;
    }
    enqueue(
        [path, patchPaths, mode, resolutions, match, report] {
            return engine::checkPatchSeries(path, patchPaths, mode, resolutions, match,
                                            report.get());
        },
        [done, report](const Result &r) {
            if (done)
                done(r, *report);
        });
}

void ScenarioService::applyPatchSeries(const QStringList &patchPaths, int mode,
                                       const QVector<PatchResolution> &resolutions,
                                       const MatchOptions &match, SeriesDone done)
{
    auto report = std::make_shared<SeriesReport>();
    const QString path = mPath;
    const Actor who = mActor;
    write(
        tr("Apply patch series"),
        [path, patchPaths, mode, resolutions, match, who, report] {
            return engine::applyPatchSeries(path, patchPaths, mode, resolutions, match, who,
                                            report.get());
        },
        [this, done, report](const Result &r) {
            if (r.ok() && report->written > 0)
                emit workingCopyReplaced();
            if (done)
                done(r, *report);
        });
}

void ScenarioService::exportPatchSeries(const QString &fromRef, const QString &toRef,
                                        const QString &folder, SeriesDone done)
{
    auto report = std::make_shared<SeriesReport>();
    const QString path = mPath;
    if (!isAvailable()) {
        Result r;
        r.code = -1;
        r.error = unavailableReason();
        emit operationFailed(tr("Export patch series"), r.error);
        if (done)
            done(r, *report);
        return;
    }
    enqueue(
        [path, fromRef, toRef, folder, report] {
            return engine::createPatchSeries(path, fromRef, toRef, folder, report.get());
        },
        [this, done, report](const Result &r) {
            if (!r.ok())
                emit operationFailed(tr("Export patch series"), r.error);
            if (done)
                done(r, *report);
        });
}

void ScenarioService::exportPatch(const QString &fromRef, const QString &toRef,
                                  const QString &title, const QString &outPath, Done done)
{
    const QString path = mPath;
    const Actor who = mActor;
    if (!isAvailable()) {
        Result r;
        r.code = -1;
        r.error = unavailableReason();
        emit operationFailed(tr("Export patch"), r.error);
        if (done)
            done(r);
        return;
    }
    enqueue([path, fromRef, toRef, title, who,
             outPath] { return engine::exportPatch(path, fromRef, toRef, title, who, outPath); },
            [this, done](const Result &r) {
                if (!r.ok())
                    emit operationFailed(tr("Export patch"), r.error);
                if (done)
                    done(r);
            });
}

void ScenarioService::checkUpdate(const QString &source, const QStringList &targets,
                                  UpdateOptions options, UpdateDone done)
{
    auto report = std::make_shared<UpdateReport>();
    if (!isAvailable()) {
        Result r;
        r.code = -1;
        r.error = unavailableReason();
        if (done)
            done(r, *report);
        return;
    }
    const QString path = mPath;
    const Actor who = mActor;
    options.dryRun = true;
    enqueue(
        [path, source, targets, options, who, report] {
            return engine::updateFrom(path, source, targets, options, who, report.get());
        },
        [done, report](const Result &r) {
            if (done)
                done(r, *report);
        });
}

void ScenarioService::updateFrom(const QString &source, const QStringList &targets,
                                 UpdateOptions options, UpdateDone done)
{
    auto report = std::make_shared<UpdateReport>();
    if (!isAvailable()) {
        Result r;
        r.code = -1;
        r.error = unavailableReason();
        emit operationFailed(tr("Update scenarios"), r.error);
        if (done)
            done(r, *report);
        return;
    }
    const QString path = mPath, open = mState.status.scenario;
    const Actor who = mActor;
    options.dryRun = false;
    enqueue(
        [path, source, targets, options, who, report] {
            return engine::updateFrom(path, source, targets, options, who, report.get());
        },
        [this, done, report, open](const Result &r) {
            const bool moved = r.ok() || r.code == SWMM_SCN_ERR_CONFLICT;
            // The open scenario can also move as a follower of an updated one.
            const auto movesOpen = [&open](const UpdateScenario &s) {
                return s.name == open && !s.revisionId.isEmpty();
            };
            if (!moved)
                emit operationFailed(tr("Update scenarios"), r.error);
            else if (std::any_of(report->scenarios.cbegin(), report->scenarios.cend(), movesOpen) ||
                     (r.follow && std::any_of(r.follow->scenarios.cbegin(),
                                              r.follow->scenarios.cend(), movesOpen)))
                emit workingCopyReplaced();
            if (done)
                done(r, *report);
            if (moved)
                refresh();
        });
}

void ScenarioService::undoUpdate(const QString &batch, bool movesOpenScenario, Done done)
{
    const QString path = mPath;
    write(
        tr("Undo update"), [path, batch] { return engine::undoUpdate(path, batch); },
        std::move(done), movesOpenScenario);
}

void ScenarioService::setFollow(const QString &scenario, const QString &source, Done done)
{
    const QString path = mPath;
    write(
        tr("Follow"),
        [path, scenario, source] { return engine::setFollow(path, scenario, source); },
        std::move(done));
}

void ScenarioService::checkPrune(
    const PruneOptions &options,
    std::function<void(const Result &, const PruneReport &, const PruneReport &)> done)
{
    const QString path = mPath;
    auto reports = std::make_shared<std::pair<PruneReport, PruneReport>>();
    enqueue(
        [path, options, reports] {
            const Result r = engine::checkPrune(path, options, &reports->first);
            return r.ok() ? engine::checkPrune(path, {}, &reports->second) : r;
        },
        [done, reports](const Result &r) { done(r, reports->first, reports->second); });
}

void ScenarioService::prune(const PruneOptions &options, PruneDone done)
{
    const QString path = mPath;
    auto report = std::make_shared<PruneReport>();
    enqueue([path, options, report] { return engine::prune(path, options, report.get()); },
            [this, done, report](const Result &r) {
                if (!r.ok())
                    emit operationFailed(tr("Clean up history"), r.error);
                done(r, *report);
                refresh();
            });
}

void ScenarioService::checkExport(std::function<void(const Result &, const ExportReport &)> done)
{
    const QString path = mPath;
    auto report = std::make_shared<ExportReport>();
    enqueue([path, report] { return engine::checkExport(path, report.get()); },
            [done, report](const Result &r) { done(r, *report); });
}

void ScenarioService::exportProject(const QString &outPath, const ExportOptions &options, Done done)
{
    const QString path = mPath;
    enqueue([path, outPath, options] { return engine::exportProject(path, outPath, options); },
            std::move(done));
}

void ScenarioService::startCombine(const QString &source, const QString &target, int onDirty,
                                   CombineDone done)
{
    auto plan = std::make_shared<CombinePlan>();
    if (!isAvailable()) {
        Result r;
        r.code = -1;
        r.error = unavailableReason();
        if (done)
            done(r, *plan);
        return;
    }
    const QString path = mPath;
    const Actor who = mActor;
    enqueue(
        [path, source, target, onDirty, who, plan] {
            Result r = engine::switchTo(path, target, onDirty, who);
            if (!r.ok())
                return r;
            plan->switched = true;
            r = engine::merge(path, source, &plan->merge);
            const MergeState &m = plan->merge;
            if (!m.ancestor.isEmpty()) {
                engine::compare(path, m.ancestor, m.theirs, &plan->theirs);
                engine::compare(path, m.ancestor, m.ours, &plan->ours);
            }
            plan->state = engine::readState(path);
            return r;
        },
        [done, plan](const Result &r) {
            if (done)
                done(r, *plan);
        });
}

void ScenarioService::finishCombine(const QVector<MergeAnswer> &answers, CombineDone done)
{
    auto plan = std::make_shared<CombinePlan>();
    if (!isAvailable()) {
        Result r;
        r.code = -1;
        r.error = unavailableReason();
        if (done)
            done(r, *plan);
        return;
    }
    const QString path = mPath;
    const Actor who = mActor;
    enqueue(
        [path, answers, who, plan] {
            for (const MergeAnswer &a : answers) {
                const Result r = engine::resolve(path, a.seq, a.choice, a.value);
                if (!r.ok() && r.code != SWMM_SCN_ERR_CONFLICT && r.code != SWMM_SCN_ERR_MODEL)
                    return r;
            }
            // Checked again; written once every conflict has an answer.
            Result r = engine::merge(path, {}, &plan->merge);
            if (r.code != SWMM_SCN_OK)
                return r;
            r = engine::commit(path, {}, who); // "Combine <theirs> into <scenario>"
            plan->revisionId = r.value;
            return r;
        },
        [this, done, plan](const Result &r) {
            if (r.ok())
                emit workingCopyReplaced();
            if (done)
                done(r, *plan);
            if (r.ok())
                refresh();
        });
}

void ScenarioService::journalAppend(const QString &description, const QString &objectRefsJson)
{
    if (!isAvailable() || mActor.author.isEmpty())
        return;
    const QString path = mPath, session = mSession;
    const Actor who = mActor;
    enqueue(
        [path, session, description, objectRefsJson, who] {
            return engine::journalAppend(path, session, description, objectRefsJson, who);
        },
        [this](const Result &r) {
            if (!r.ok())
                emit operationFailed(tr("Journal"), r.error);
        });
}

void ScenarioService::journalUndo(const QString &description)
{
    if (!isAvailable() || mActor.author.isEmpty())
        return;
    const QString path = mPath, session = mSession, undo = tr("Undo %1").arg(description);
    const Actor who = mActor;
    enqueue(
        [path, session, undo, who] {
            const Result r = engine::journalUndo(path, session);
            // Nothing uncommitted stands: the undo is an edit of its own.
            if (r.ok() && r.value == QLatin1String("0"))
                return engine::journalAppend(path, session, undo, {}, who);
            return r;
        },
        [this](const Result &r) {
            if (!r.ok())
                emit operationFailed(tr("Journal"), r.error);
        });
}

void ScenarioService::journalRedo(const QString &description)
{
    if (!isAvailable() || mActor.author.isEmpty())
        return;
    const QString path = mPath, session = mSession;
    const Actor who = mActor;
    enqueue(
        [path, session, description, who] {
            const Result r = engine::journalRedo(path, session);
            // No undone entry is left (a commit stamped it): record the redo anew.
            if (r.ok() && r.value == QLatin1String("0"))
                return engine::journalAppend(path, session, description, {}, who);
            return r;
        },
        [this](const Result &r) {
            if (!r.ok())
                emit operationFailed(tr("Journal"), r.error);
        });
}

void ScenarioService::exportModel(const QString &revisionId, const QString &inpPath, Done done)
{
    if (!isAvailable()) {
        if (done)
            done({SWMM_SCN_ERR_NOT_FOUND, {}, tr("The project has no history.")});
        return;
    }
    const QString path = mPath;
    enqueue([path, revisionId, inpPath] { return engine::exportInp(path, revisionId, inpPath); },
            std::move(done));
}

void ScenarioService::journalDraft(Done done)
{
    if (!isAvailable()) {
        if (done)
            done(Result{});
        return;
    }
    const QString path = mPath;
    enqueue([path] { return engine::journalDraft(path); }, std::move(done));
}

void ScenarioService::journalEntries(
    std::function<void(const Result &, const QVector<JournalEntry> &)> done)
{
    if (!isAvailable()) {
        if (done)
            done(Result{}, {});
        return;
    }
    const QString path = mPath;
    auto out = std::make_shared<QVector<JournalEntry>>();
    enqueue([path, out] { return engine::journalEntries(path, {}, out.get()); },
            [out, done](const Result &r) {
                if (done)
                    done(r, r.ok() ? *out : QVector<JournalEntry>());
            });
}

} // namespace openswmmvis::history
