/**
 * @file      scenariohistory.cpp
 * @brief     Synchronous calls into the engine's history API.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/scenariohistory.h"

#include "core/swmmdatetime.h"

#include <openswmm/engine/openswmm_geopackage.h>
#include <openswmm/engine/openswmm_scenario.h>

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTimeZone>

#include <algorithm>
#include <utility>
#include <vector>

namespace openswmmvis::history
{

const Revision *State::revision(const QString &id) const
{
    for (const Revision &r : revisions)
        if (r.id == id)
            return &r;
    return nullptr;
}

const Run *State::run(const QString &id) const
{
    for (const Run &r : runs)
        if (r.id == id)
            return &r;
    return nullptr;
}

QString State::revisionLabel(const QString &id) const
{
    // Revisions are newest first, so the oldest is R1.
    for (int i = 0; i < revisions.size(); ++i)
        if (revisions[i].id == id)
            return QStringLiteral("R%1").arg(revisions.size() - i);
    return {};
}

int State::changedObjects() const
{
    QSet<QPair<QString, QString>> objects;
    for (const Change &c : changes)
        objects.insert({c.objectKind, c.objectId});
    return int(objects.size());
}

const ScenarioRef *State::scenario(const QString &name) const
{
    for (const ScenarioRef &r : refs)
        if (r.isScenario() && r.name == name)
            return &r;
    return nullptr;
}

int State::ownRevisions(const QString &name) const
{
    // Everything reached from @p todo that is not in @p held.
    const auto reach = [this](QStringList todo, const QSet<QString> &held) {
        QSet<QString> out;
        while (!todo.isEmpty()) {
            const QString id = todo.takeLast();
            if (id.isEmpty() || held.contains(id) || out.contains(id))
                continue;
            out.insert(id);
            if (const Revision *r = revision(id))
                todo << r->parents;
        }
        return out;
    };
    QStringList own, others{status.baseRevisionId};
    for (const ScenarioRef &r : refs)
        (r.isScenario() && r.name == name ? own : others) << r.revisionId;
    return int(reach(own, reach(others, {})).size());
}

bool State::isBehind(const ScenarioRef &ref) const
{
    const ScenarioRef *source = ref.follows.isEmpty() ? nullptr : scenario(ref.follows);
    if (!source || source->revisionId.isEmpty())
        return false;
    QSet<QString> seen;
    QStringList todo{ref.revisionId};
    while (!todo.isEmpty()) {
        const QString id = todo.takeLast();
        if (id == source->revisionId)
            return false;
        if (id.isEmpty() || seen.contains(id))
            continue;
        seen.insert(id);
        if (const Revision *r = revision(id))
            todo << r->parents;
    }
    return true;
}

const JournalEntry *State::journalEntryFor(const QString &kind, const QString &id) const
{
    for (auto it = journal.crbegin(); it != journal.crend(); ++it)
        if (!it->undone && it->names(kind, id))
            return &*it;
    return nullptr;
}

bool JournalEntry::names(const QString &kind, const QString &id) const
{
    // The rule the engine uses to put an entry's description on a patch block.
    const QJsonArray refs = QJsonDocument::fromJson(objectRefs.toUtf8()).array();
    for (const QJsonValue &v : refs) {
        const QJsonObject ref = v.toObject();
        if (ref.value(QLatin1String("kind")).toString() == kind &&
            (ref.value(QLatin1String("id")).toString() == id ||
             ref.value(QLatin1String("renamed_from")).toString() == id))
            return true;
    }
    return false;
}

QStringList draftEdits(const QVector<JournalEntry> &entries)
{
    QStringList edits;
    for (const JournalEntry &e : entries)
        if (!e.undone)
            edits << e.description;
    return edits;
}

bool FileMark::operator==(const FileMark &o) const
{
    return status.scenario == o.status.scenario &&
           status.baseRevisionId == o.status.baseRevisionId &&
           status.modelHash == o.status.modelHash && heads == o.heads && runs == o.runs;
}

namespace engine
{
namespace
{

QString text(const char *s)
{
    return s ? QString::fromUtf8(s) : QString();
}

QDateTime utc(const char *iso)
{
    if (!iso || !*iso)
        return {};
    QDateTime t = QDateTime::fromString(QString::fromUtf8(iso), Qt::ISODate);
    if (t.isValid())
        t.setTimeZone(QTimeZone::UTC);
    return t;
}

/// The project, open for the length of one call.
class Project
{
public:
    explicit Project(const QString &path) : g_(swmm_gpkg_open(path.toUtf8().constData())) {}
    ~Project() { swmm_gpkg_close(g_); }
    Project(const Project &) = delete;
    Project &operator=(const Project &) = delete;

    SWMM_Gpkg get() const { return g_; }
    explicit operator bool() const { return g_ != nullptr; }
    QString error() const { return text(swmm_gpkg_last_error(g_)); }

    /// A failed result with the handle's message.
    Result fail(int code) const
    {
        Result r;
        r.code = code;
        r.error = error();
        if (r.error.isEmpty())
            r.error = QStringLiteral("The history call failed (code %1).").arg(code);
        return r;
    }

private:
    SWMM_Gpkg g_ = nullptr;
};

Result notOpened(const QString &path)
{
    Result r;
    r.code = SWMM_SCN_ERR;
    r.error = QStringLiteral("The project %1 cannot be opened.").arg(path);
    // The engine's reason: an HDF5 project may be open in another program.
    if (const QString why = text(swmm_gpkg_last_error(nullptr)); !why.isEmpty())
        r.error += QLatin1Char(' ') + why;
    return r;
}

/// The author and agent as the C API takes them; the byte arrays outlive the call.
struct CActor {
    explicit CActor(const Actor &who)
        : author(who.author.toUtf8()), agent(who.agentSession.toUtf8()), app(who.app.toUtf8())
    {
        actor.author = author.constData();
        actor.agent_session = agent.isEmpty() ? nullptr : agent.constData();
        actor.app = app.isEmpty() ? nullptr : app.constData();
    }
    QByteArray author, agent, app;
    SWMM_ScnActor actor{};
};

/// The patch text between two states; empty when the engine cannot write it.
QString patchTextOf(SWMM_Gpkg g, const char *from, const char *to)
{
    const int length = swmm_scn_patch_text(g, from, to, nullptr, nullptr, 0);
    if (length <= 0)
        return {};
    std::vector<char> buf(std::size_t(length) + 1, '\0');
    if (swmm_scn_patch_text(g, from, to, nullptr, buf.data(), int(buf.size())) < 0)
        return {};
    return QString::fromUtf8(buf.data());
}

QByteArray utf8OrNull(const QString &s, const char **out)
{
    QByteArray b = s.toUtf8();
    *out = s.isEmpty() ? nullptr : b.constData();
    return b;
}

QString quoted(const QString &s)
{
    QString q = s;
    q.replace(QLatin1Char('\''), QLatin1String("''"));
    return QLatin1Char('\'') + q + QLatin1Char('\'');
}

/// A date column of the simulations table, read as a Julian day (the C API returns numbers).
QDateTime simulationTime(SWMM_Gpkg g, const QString &column, const QString &id)
{
    const QByteArray sql = QStringLiteral("SELECT julianday(%1) FROM simulations WHERE "
                                          "simulation_id = %2 AND %1 IS NOT NULL")
                               .arg(column, quoted(id))
                               .toUtf8();
    double day = 0.0;
    if (swmm_gpkg_query_double(g, sql.constData(), &day) != SWMM_GPKG_OK)
        return {};
    const qint64 ms = qRound64((day - 2440587.5) * 86400000.0);
    return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC);
}

bool simulationNumber(SWMM_Gpkg g, const QString &column, const QString &id, double *value)
{
    const QByteArray sql = QStringLiteral("SELECT %1 FROM simulations WHERE simulation_id = %2 "
                                          "AND %1 IS NOT NULL")
                               .arg(column, quoted(id))
                               .toUtf8();
    return swmm_gpkg_query_double(g, sql.constData(), value) == SWMM_GPKG_OK;
}

/// A text column of the simulations table; empty when NULL or absent.
QString simulationText(SWMM_Gpkg g, const QString &column, const QString &id)
{
    const QByteArray sql = QStringLiteral("SELECT %1 FROM simulations WHERE simulation_id = %2")
                               .arg(column, quoted(id))
                               .toUtf8();
    const int length = swmm_gpkg_query_text(g, sql.constData(), nullptr, 0);
    if (length <= 0)
        return {};
    std::vector<char> buf(std::size_t(length) + 1, '\0');
    if (swmm_gpkg_query_text(g, sql.constData(), buf.data(), int(buf.size())) < 0)
        return {};
    return QString::fromUtf8(buf.data());
}

QVector<Change> changesOf(SWMM_ScnChanges list)
{
    QVector<Change> out;
    const int n = swmm_scn_changes_count(list);
    out.reserve(std::max(0, n));
    for (int i = 0; i < n; ++i) {
        SWMM_ScnChange c{};
        if (swmm_scn_changes_get(list, i, &c) != SWMM_SCN_OK)
            continue;
        Change ch;
        ch.objectKind = text(c.object_kind);
        ch.objectId = text(c.object_id);
        ch.change = text(c.change);
        ch.table = text(c.table_name);
        ch.column = text(c.column_name);
        ch.oldValue = text(c.old_value);
        ch.newValue = text(c.new_value);
        ch.renamedFrom = text(c.renamed_from);
        ch.hasExtent = c.has_extent != 0;
        if (ch.hasExtent)
            ch.extent = QRectF(QPointF(c.min_x, c.min_y), QPointF(c.max_x, c.max_y));
        ch.displayUnits = c.display_units != 0;
        out.push_back(ch);
    }
    return out;
}

/// The journal entries @p revision committed; NULL reads the uncommitted ones.
int readJournal(SWMM_Gpkg g, const char *revision, QVector<JournalEntry> *out)
{
    SWMM_ScnJournal journal = nullptr;
    const int rc = swmm_scn_journal(g, revision, &journal);
    if (rc != SWMM_SCN_OK)
        return rc;
    for (int i = 0, n = swmm_scn_journal_count(journal); i < n; ++i) {
        SWMM_ScnJournalEntry e{};
        if (swmm_scn_journal_get(journal, i, &e) != SWMM_SCN_OK)
            continue;
        JournalEntry entry;
        entry.session = text(e.session_id);
        entry.seq = e.seq;
        entry.at = utc(e.at);
        entry.actor = text(e.actor);
        entry.agentSession = text(e.agent_session);
        entry.description = text(e.description);
        entry.objectRefs = text(e.object_refs);
        entry.undone = e.undone != 0;
        entry.revisionId = text(e.revision_id);
        out->push_back(entry);
    }
    swmm_scn_journal_free(journal);
    return SWMM_SCN_OK;
}

/// The revisions of one log, appended to @p out unless already there.
int appendLog(SWMM_Gpkg g, const char *ref, QVector<Revision> &out, QSet<QString> &seen)
{
    SWMM_ScnLog log = nullptr;
    const int rc = swmm_scn_log(g, ref, &log);
    if (rc != SWMM_SCN_OK)
        return rc;
    const int n = swmm_scn_log_count(log);
    for (int i = 0; i < n; ++i) {
        SWMM_ScnRevision r{};
        if (swmm_scn_log_get(log, i, &r) != SWMM_SCN_OK)
            continue;
        const QString id = text(r.revision_id);
        if (seen.contains(id))
            continue;
        seen.insert(id);
        Revision rev;
        rev.id = id;
        rev.modelHash = text(r.model_hash);
        rev.kind = text(r.kind);
        rev.message = text(r.message);
        rev.author = text(r.author);
        rev.agentSession = text(r.agent_session);
        rev.app = text(r.app);
        rev.rebasedFrom = text(r.rebased_from);
        rev.createdAt = utc(r.created_at);
        for (int k = 0; k < r.parent_count; ++k)
            rev.parents << text(swmm_scn_log_parent(log, i, k));
        for (int k = 0; k < r.scenario_count; ++k)
            rev.scenarios << text(swmm_scn_log_scenario(log, i, k));
        for (int k = 0; k < r.milestone_count; ++k)
            rev.milestones << text(swmm_scn_log_milestone(log, i, k));
        for (int k = 0; k < r.run_count; ++k)
            rev.runs << text(swmm_scn_log_run(log, i, k));
        out.push_back(rev);
    }
    swmm_scn_log_free(log);
    return SWMM_SCN_OK;
}

/// What the working copy is based on and how it differs.
Status statusOf(const SWMM_ScnStatus &st)
{
    Status s;
    s.scenario = text(st.scenario);
    s.baseRevisionId = text(st.base_revision_id);
    s.baseModelHash = text(st.base_model_hash);
    s.modelHash = text(st.model_hash);
    s.hasWorkingCopy = st.has_working_copy != 0;
    s.dirty = st.dirty != 0;
    s.objects = st.objects;
    s.added = st.added;
    s.removed = st.removed;
    s.modified = st.modified;
    s.moved = st.moved;
    s.renamed = st.renamed;
    return s;
}

QString headMark(const QString &name, const QString &revision, const QString &follows)
{
    return QStringList{name, revision, follows}.join(QLatin1Char('\n'));
}

/// The update's scenarios and their changes.
UpdateReport updateReportOf(SWMM_ScnUpdateReport report)
{
    UpdateReport out;
    const int n = swmm_scn_update_count(report);
    out.scenarios.reserve(std::max(0, n));
    for (int i = 0; i < n; ++i) {
        SWMM_ScnUpdateScenario s{};
        if (swmm_scn_update_get(report, i, &s) != SWMM_SCN_OK)
            continue;
        UpdateScenario us;
        us.name = text(s.name);
        us.builtOn = text(s.built_on);
        us.outcome = s.outcome;
        us.revisionId = text(s.revision_id);
        us.reason = text(s.reason);
        const int m = swmm_scn_update_change_count(report, i);
        for (int j = 0; j < m; ++j) {
            SWMM_ScnUpdateChange c{};
            if (swmm_scn_update_change_get(report, i, j, &c) != SWMM_SCN_OK)
                continue;
            UpdateChange uc;
            uc.index = j;
            uc.objectKind = text(c.object_kind);
            uc.objectId = text(c.object_id);
            uc.table = text(c.table_name);
            uc.column = text(c.column_name);
            uc.key = text(c.key);
            uc.hasAncestor = c.ancestor != nullptr;
            uc.ancestor = text(c.ancestor);
            uc.hasSource = c.source != nullptr;
            uc.source = text(c.source);
            uc.hasScenario = c.scenario != nullptr;
            uc.scenario = text(c.scenario);
            uc.status = text(c.status);
            uc.reason = text(c.reason);
            uc.choice = c.choice;
            uc.value = text(c.value);
            uc.canKeep = c.can_keep != 0;
            uc.canTake = c.can_take != 0;
            uc.canValue = c.can_value != 0;
            us.changes.push_back(uc);
        }
        out.scenarios.push_back(us);
    }
    out.batch = text(swmm_scn_update_batch(report));
    return out;
}

/// What the handle's last commit, revert, patch apply or update made its followers do
/// (swmm_scn_follow_report); null when it started no follow.
std::shared_ptr<const UpdateReport> followOf(SWMM_Gpkg g)
{
    SWMM_ScnUpdateReport out = nullptr;
    if (swmm_scn_follow_report(g, &out) != SWMM_SCN_OK)
        return nullptr;
    auto report = std::make_shared<UpdateReport>(updateReportOf(out));
    swmm_scn_update_free(out);
    return report->scenarios.isEmpty() ? nullptr : report;
}

} // namespace

State readState(const QString &path)
{
    State s;
    s.path = path;
    Project p(path);
    if (!p) {
        s.error = notOpened(path).error;
        return s;
    }

    SWMM_ScnStatus st{};
    if (swmm_scn_status(p.get(), &st) != SWMM_SCN_OK) {
        s.error = p.fail(SWMM_SCN_ERR).error;
        return s;
    }
    s.status = statusOf(st);

    SWMM_ScnRefs refs = nullptr;
    if (swmm_scn_refs(p.get(), &refs) == SWMM_SCN_OK) {
        for (int i = 0, n = swmm_scn_refs_count(refs); i < n; ++i) {
            SWMM_ScnRef r{};
            if (swmm_scn_refs_get(refs, i, &r) != SWMM_SCN_OK)
                continue;
            ScenarioRef ref;
            ref.name = text(r.name);
            ref.kind = text(r.kind);
            ref.revisionId = text(r.revision_id);
            ref.description = text(r.description);
            ref.follows = text(swmm_scn_refs_follows(refs, i));
            ref.createdAt = utc(r.created_at);
            ref.updatedAt = utc(r.updated_at);
            s.refs.push_back(ref);
        }
        swmm_scn_refs_free(refs);
    }

    // Every revision a scenario, a milestone or the working copy's base reaches.
    QSet<QString> seen;
    for (const ScenarioRef &ref : std::as_const(s.refs)) {
        const QByteArray name = ref.name.toUtf8();
        appendLog(p.get(), name.constData(), s.revisions, seen);
    }
    if (!s.status.baseRevisionId.isEmpty())
        appendLog(p.get(), nullptr, s.revisions, seen);
    std::stable_sort(
        s.revisions.begin(), s.revisions.end(),
        [](const Revision &a, const Revision &b) { return a.createdAt > b.createdAt; });
    // Times have whole seconds, so a child and its parent can tie: newest first, but never a
    // parent before its child.
    {
        QHash<QString, int> children;
        for (const Revision &r : std::as_const(s.revisions))
            for (const QString &p : r.parents)
                ++children[p];
        QVector<Revision> ordered;
        QVector<bool> placed(s.revisions.size(), false);
        ordered.reserve(s.revisions.size());
        while (ordered.size() < s.revisions.size()) {
            int pick = -1;
            for (int i = 0; i < s.revisions.size() && pick < 0; ++i)
                if (!placed[i] && children.value(s.revisions[i].id) == 0)
                    pick = i;
            if (pick < 0) // a cycle cannot happen; keep the time order if it does
                for (int i = 0; i < s.revisions.size() && pick < 0; ++i)
                    if (!placed[i])
                        pick = i;
            placed[pick] = true;
            ordered.push_back(s.revisions[pick]);
            for (const QString &p : s.revisions[pick].parents)
                --children[p];
        }
        s.revisions = ordered;
    }

    const int runs = swmm_gpkg_simulation_count(p.get());
    for (int i = 0; i < runs; ++i) {
        char id[512] = {};
        if (swmm_gpkg_simulation_id(p.get(), i, id, int(sizeof id)) != SWMM_GPKG_OK)
            continue;
        Run run;
        run.id = QString::fromUtf8(id);
        // A, B, ..., Z, AA, AB, ...
        QString label;
        for (int k = int(s.runs.size()); k >= 0; k = k / 26 - 1)
            label.prepend(QChar(u'A' + k % 26));
        run.label = QStringLiteral("Run %1").arg(label);
        char rev[SWMM_SCN_ID_SIZE] = {};
        if (swmm_scn_run_revision(p.get(), id, rev, int(sizeof rev)) == SWMM_SCN_OK)
            run.revisionId = QString::fromUtf8(rev);
        run.createdAt = simulationTime(p.get(), QStringLiteral("created_at"), run.id);
        run.finishedAt = simulationTime(p.get(), QStringLiteral("finished_at"), run.id);
        run.engineVersion = simulationText(p.get(), QStringLiteral("engine_version"), run.id);
        run.hasContinuity = simulationNumber(p.get(), QStringLiteral("continuity_error_runoff"),
                                             run.id, &run.runoffError) &&
                            simulationNumber(p.get(), QStringLiteral("continuity_error_flow"),
                                             run.id, &run.flowError);
        s.runs.push_back(run);
    }
    // The revision before each run's own. A run of uncommitted changes has a revision of its own
    // (run-snapshot) on no scenario's line: read its first parent from its log.
    for (Run &run : s.runs) {
        if (run.revisionId.isEmpty())
            continue;
        if (const Revision *r = s.revision(run.revisionId)) {
            run.parentRevisionId = r->parents.value(0);
            continue;
        }
        SWMM_ScnLog log = nullptr;
        if (swmm_scn_log(p.get(), run.revisionId.toUtf8().constData(), &log) != SWMM_SCN_OK)
            continue;
        if (swmm_scn_log_count(log) > 0) {
            SWMM_ScnRevision r{};
            if (swmm_scn_log_get(log, 0, &r) == SWMM_SCN_OK && r.parent_count > 0)
                run.parentRevisionId = text(swmm_scn_log_parent(log, 0, 0));
        }
        swmm_scn_log_free(log);
    }

    if (s.status.hasWorkingCopy && !s.status.baseRevisionId.isEmpty()) {
        SWMM_ScnChanges changes = nullptr;
        if (swmm_scn_compare(p.get(), nullptr, nullptr, &changes) == SWMM_SCN_OK) {
            s.changes = changesOf(changes);
            swmm_scn_changes_free(changes);
            if (!s.changes.isEmpty())
                s.patch = patchTextOf(p.get(), nullptr, nullptr);
        } else {
            s.error = p.fail(SWMM_SCN_ERR).error;
        }
    }
    readJournal(p.get(), nullptr, &s.journal);
    return s;
}

FileMark markOf(const State &state)
{
    FileMark m;
    m.status = state.status;
    for (const ScenarioRef &r : state.refs)
        m.heads << headMark(r.name, r.revisionId, r.follows);
    m.runs = int(state.runs.size());
    return m;
}

Result readMark(const QString &path, FileMark *mark)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    SWMM_ScnStatus st{};
    if (const int rc = swmm_scn_status(p.get(), &st); rc != SWMM_SCN_OK)
        return p.fail(rc);
    mark->status = statusOf(st);
    SWMM_ScnRefs refs = nullptr;
    if (const int rc = swmm_scn_refs(p.get(), &refs); rc != SWMM_SCN_OK)
        return p.fail(rc);
    for (int i = 0, n = swmm_scn_refs_count(refs); i < n; ++i) {
        SWMM_ScnRef r{};
        if (swmm_scn_refs_get(refs, i, &r) == SWMM_SCN_OK)
            mark->heads << headMark(text(r.name), text(r.revision_id),
                                    text(swmm_scn_refs_follows(refs, i)));
    }
    swmm_scn_refs_free(refs);
    mark->runs = swmm_gpkg_simulation_count(p.get());
    return {};
}

Result commit(const QString &path, const QString &message, const Actor &who)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *msg = nullptr;
    const QByteArray m = utf8OrNull(message, &msg);
    CActor actor(who);
    char id[SWMM_SCN_ID_SIZE] = {};
    const int rc = swmm_scn_commit(p.get(), msg, &actor.actor, id, int(sizeof id));
    if (rc < 0)
        return p.fail(rc);
    Result r;
    r.code = rc;
    r.value = QString::fromUtf8(id);
    r.follow = followOf(p.get());
    return r;
}

Result switchTo(const QString &path, const QString &ref, int onDirty, const Actor &who)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    // With no author known, the engine names one: the journal's newest, else itself.
    CActor actor(who);
    const int rc = swmm_scn_switch_as(p.get(), ref.toUtf8().constData(), onDirty,
                                      who.author.isEmpty() ? nullptr : &actor.actor);
    if (rc < 0)
        return p.fail(rc);
    return {};
}

Result revert(const QString &path, const QString &ref, const QString &message, const Actor &who)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *msg = nullptr;
    const QByteArray m = utf8OrNull(message, &msg);
    CActor actor(who);
    char id[SWMM_SCN_ID_SIZE] = {};
    const int rc =
        swmm_scn_revert(p.get(), ref.toUtf8().constData(), msg, &actor.actor, id, int(sizeof id));
    if (rc < 0)
        return p.fail(rc);
    Result r;
    r.code = rc;
    r.value = QString::fromUtf8(id);
    r.follow = followOf(p.get());
    return r;
}

Result createScenario(const QString &path, const QString &name, const QString &fromRef,
                      const QString &description)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *from = nullptr, *desc = nullptr;
    const QByteArray f = utf8OrNull(fromRef, &from), d = utf8OrNull(description, &desc);
    const int rc = swmm_scn_create(p.get(), name.toUtf8().constData(), from, desc);
    if (rc < 0)
        return p.fail(rc);
    return {};
}

Result renameScenario(const QString &path, const QString &name, const QString &newName)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const int rc =
        swmm_scn_rename(p.get(), name.toUtf8().constData(), newName.toUtf8().constData());
    if (rc < 0)
        return p.fail(rc);
    return {};
}

Result deleteScenario(const QString &path, const QString &name)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const int rc = swmm_scn_delete(p.get(), name.toUtf8().constData());
    if (rc < 0)
        return p.fail(rc);
    return {};
}

Result adoptHistory(const QString &path)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const int rc = swmm_scn_adopt_history(p.get());
    if (rc < 0)
        return p.fail(rc);
    Result r;
    r.value = QString::number(rc);
    return r;
}

Result tagMilestone(const QString &path, const QString &name, const QString &ref,
                    const QString &note)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *r = nullptr, *n = nullptr;
    const QByteArray rb = utf8OrNull(ref, &r), nb = utf8OrNull(note, &n);
    const int rc = swmm_scn_tag(p.get(), name.toUtf8().constData(), r, n);
    if (rc < 0)
        return p.fail(rc);
    return {};
}

Result compare(const QString &path, const QString &fromRef, const QString &toRef,
               QVector<Change> *changes, QString *patch)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *from = nullptr, *to = nullptr;
    const QByteArray fb = utf8OrNull(fromRef, &from), tb = utf8OrNull(toRef, &to);
    SWMM_ScnChanges list = nullptr;
    const int rc = swmm_scn_compare(p.get(), from, to, &list);
    if (rc < 0)
        return p.fail(rc);
    if (changes)
        *changes = changesOf(list);
    const bool any = swmm_scn_changes_count(list) > 0;
    swmm_scn_changes_free(list);
    if (patch)
        *patch = any ? patchTextOf(p.get(), from, to) : QString();
    return {};
}

Result revertObject(const QString &path, const QString &kind, const QString &id,
                    const QString &scratchDir)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const QByteArray kb = kind.toUtf8(), ib = id.toUtf8();
    const char *ids[] = {ib.constData()};
    SWMM_ScnPatchFilter filter{};
    filter.kinds = kb.constData();
    filter.ids = ids;
    filter.id_count = 1;
    const QByteArray file =
        (scratchDir + QStringLiteral("/revert-%1-%2.swmmpatch").arg(kind, id)).toUtf8();
    int rc = swmm_scn_patch_create(p.get(), nullptr, nullptr, &filter, file.constData());
    if (rc < 0)
        return p.fail(rc);
    SWMM_ScnApplyOptions options{};
    options.mode = SWMM_SCN_APPLY_STRICT;
    options.reverse = 1;
    SWMM_ScnApplyReport report = nullptr;
    rc = swmm_scn_patch_apply(p.get(), file.constData(), &options, &report);
    Result r;
    r.code = rc;
    if (rc < 0) {
        r = p.fail(rc);
        SWMM_ScnApplySummary summary{};
        if (report && swmm_scn_apply_summary(report, &summary) == SWMM_SCN_OK) {
            if (summary.conflicts > 0)
                r.error =
                    QStringLiteral("%1 was changed in a way its base does not expect.").arg(id);
            else if (summary.model_error_count > 0)
                r.error = QStringLiteral("The model would not load with %1 put back (%2 errors).")
                              .arg(id)
                              .arg(summary.model_error_count);
        }
    }
    swmm_scn_apply_free(report);
    return r;
}

namespace
{

/// The report's summary, changes and messages.
PatchReport reportOf(SWMM_ScnApplyReport report)
{
    PatchReport out;
    SWMM_ScnApplySummary s{};
    if (!report || swmm_scn_apply_summary(report, &s) != SWMM_SCN_OK)
        return out;
    out.patchId = text(s.patch_id);
    out.title = text(s.title);
    out.clean = s.clean;
    out.already = s.already;
    out.conflicts = s.conflicts;
    out.skipped = s.skipped;
    out.resolved = s.resolved;
    out.overwritten = s.overwritten;
    out.written = s.written;
    out.applied = s.applied != 0;
    out.refused = text(s.refused);
    out.appliedIn = text(s.applied_in);
    out.revisionId = text(s.revision_id);
    const int n = swmm_scn_apply_count(report);
    out.changes.reserve(std::max(0, n));
    for (int i = 0; i < n; ++i) {
        SWMM_ScnApplyChange c{};
        if (swmm_scn_apply_get(report, i, &c) != SWMM_SCN_OK)
            continue;
        PatchChange pc;
        pc.index = i;
        pc.block = c.block;
        pc.objectKind = text(c.object_kind);
        pc.objectId = text(c.object_id);
        pc.targetId = text(c.target_id);
        pc.change = text(c.change);
        pc.table = text(c.table_name);
        pc.column = text(c.column_name);
        pc.key = text(c.key);
        pc.hasExpected = c.expected != nullptr;
        pc.expected = text(c.expected);
        pc.hasTarget = c.target != nullptr;
        pc.target = text(c.target);
        pc.hasPatch = c.patch != nullptr;
        pc.patch = text(c.patch);
        pc.status = text(c.status);
        pc.reason = text(c.reason);
        pc.action = text(c.action);
        pc.written = text(c.written);
        pc.hasExtent = c.has_extent != 0;
        if (pc.hasExtent)
            pc.extent = QRectF(QPointF(c.min_x, c.min_y), QPointF(c.max_x, c.max_y));
        const char *by = nullptr;
        double distance = -1;
        if (swmm_scn_apply_match(report, i, &by, &distance) == SWMM_SCN_OK) {
            pc.matchedBy = text(by);
            pc.matchDistance = distance;
        }
        const int candidates = swmm_scn_apply_candidate_count(report, i);
        for (int k = 0; k < candidates; ++k) {
            SWMM_ScnMatchCandidate m{};
            if (swmm_scn_apply_candidate(report, i, k, &m) == SWMM_SCN_OK)
                pc.candidates.push_back(
                    {text(m.kind), text(m.source), text(m.target_id), m.distance});
        }
        out.changes.push_back(pc);
    }
    for (QStringList *list : {&out.warnings, &out.modelErrors, &out.modelWarnings}) {
        const int which = list == &out.warnings ? 0 : list == &out.modelErrors ? 1 : 2;
        for (int i = 0;; ++i) {
            const char *m = swmm_scn_apply_message(report, which, i);
            if (!m)
                break;
            list->push_back(QString::fromUtf8(m));
        }
    }
    return out;
}

/// The match options as the C API takes them; the byte array outlives the call.
struct CMatch {
    CMatch(const MatchOptions &match, SWMM_ScnApplyOptions &options)
        : idMap(match.idMapPath.toUtf8())
    {
        options.id_map_path = match.idMapPath.isEmpty() ? nullptr : idMap.constData();
        options.match_tolerance = match.tolerance;
    }
    QByteArray idMap;
};

/// The answers as the C API takes them; the byte arrays outlive the call.
struct CResolutions {
    explicit CResolutions(const QVector<PatchResolution> &resolutions)
    {
        values.reserve(resolutions.size());
        for (const PatchResolution &r : resolutions)
            values.push_back(r.value.toUtf8());
        for (int i = 0; i < resolutions.size(); ++i)
            list.push_back(
                {resolutions[i].change, resolutions[i].choice,
                 resolutions[i].choice == SWMM_SCN_USE_VALUE ? values[i].constData() : nullptr});
    }
    QVector<QByteArray> values;
    QVector<SWMM_ScnResolution> list;
};

} // namespace

Result inspectPatch(const QString &patchPath, PatchInfo *info)
{
    SWMM_ScnPatchInfo i{};
    const int rc = swmm_scn_patch_inspect(patchPath.toUtf8().constData(), &i);
    Result r;
    r.code = rc;
    if (rc < 0) {
        r.error = QString::fromUtf8(i.error);
        if (r.error.isEmpty())
            r.error = QStringLiteral("%1 cannot be read.").arg(patchPath);
        return r;
    }
    if (info) {
        info->patchId = QString::fromUtf8(i.patch_id);
        info->verified = i.verified != 0;
        info->title = QString::fromUtf8(i.title);
        info->author = QString::fromUtf8(i.author);
        info->agent = QString::fromUtf8(i.agent);
        info->created = utc(i.created);
        info->source = QString::fromUtf8(i.source);
        info->fromRevision = QString::fromUtf8(i.from_revision);
        info->fromModel = QString::fromUtf8(i.from_model);
        info->toRevision = QString::fromUtf8(i.to_revision);
        info->toModel = QString::fromUtf8(i.to_model);
        info->schema = QString::fromUtf8(i.schema);
        info->hashVersion = i.hash_version;
        info->units = QString::fromUtf8(i.units);
        info->crs = QString::fromUtf8(i.crs);
        info->omitted = QString::fromUtf8(i.omitted);
        info->blocks = i.changes;
        info->added = i.added;
        info->removed = i.removed;
        info->modified = i.modified;
        info->renamed = i.renamed;
        info->moved = i.moved;
        info->replaced = i.replaced;
    }
    return r;
}

Result checkPatch(const QString &path, const QString &patchPath, int mode,
                  const QVector<PatchResolution> &resolutions, PatchReport *report,
                  const MatchOptions &match)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    CResolutions answers(resolutions);
    SWMM_ScnApplyOptions options{};
    const CMatch matching(match, options);
    options.mode = mode;
    options.resolutions = answers.list.isEmpty() ? nullptr : answers.list.constData();
    options.resolution_count = int(answers.list.size());
    SWMM_ScnApplyReport out = nullptr;
    const int rc = swmm_scn_patch_check(p.get(), patchPath.toUtf8().constData(), &options, &out);
    Result r;
    r.code = rc;
    if (rc < 0)
        r = p.fail(rc);
    else if (report)
        *report = reportOf(out);
    swmm_scn_apply_free(out);
    return r;
}

Result applyPatch(const QString &path, const QString &patchPath, int mode,
                  const QVector<PatchResolution> &resolutions, const QString &message,
                  const Actor &who, PatchReport *report, const MatchOptions &match)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    CResolutions answers(resolutions);
    CActor actor(who);
    const char *msg = nullptr;
    const QByteArray mb = utf8OrNull(message, &msg);
    SWMM_ScnApplyOptions options{};
    const CMatch matching(match, options);
    options.mode = mode;
    options.commit = 1;
    options.message = msg;
    options.who = &actor.actor;
    options.resolutions = answers.list.isEmpty() ? nullptr : answers.list.constData();
    options.resolution_count = int(answers.list.size());
    SWMM_ScnApplyReport out = nullptr;
    const int rc = swmm_scn_patch_apply(p.get(), patchPath.toUtf8().constData(), &options, &out);
    Result r;
    r.code = rc;
    if (rc < 0)
        r = p.fail(rc);
    else
        r.follow = followOf(p.get());
    if (report)
        *report = reportOf(out);
    if (rc >= 0 && report)
        r.value = report->revisionId;
    swmm_scn_apply_free(out);
    return r;
}

Result updateFrom(const QString &path, const QString &source, const QStringList &targets,
                  const UpdateOptions &options, const Actor &who, UpdateReport *report)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    QVector<QByteArray> targetBytes, revisionBytes, answerBytes;
    QVector<const char *> targetList, revisionList;
    for (const QString &t : targets)
        targetBytes.push_back(t.toUtf8());
    for (const QByteArray &b : targetBytes)
        targetList.push_back(b.constData());
    for (const QString &r : options.revisions)
        revisionBytes.push_back(r.toUtf8());
    for (const QByteArray &b : revisionBytes)
        revisionList.push_back(b.constData());
    for (const UpdateResolution &a : options.resolutions) {
        answerBytes.push_back(a.scenario.toUtf8());
        answerBytes.push_back(a.value.toUtf8());
    }
    QVector<SWMM_ScnUpdateResolution> answers;
    for (int i = 0; i < options.resolutions.size(); ++i) {
        const UpdateResolution &a = options.resolutions[i];
        answers.push_back(
            {answerBytes[2 * i].constData(), a.change, a.choice,
             a.choice == SWMM_SCN_USE_VALUE ? answerBytes[2 * i + 1].constData() : nullptr});
    }
    CActor actor(who);
    const char *msg = nullptr;
    const QByteArray mb = utf8OrNull(options.message, &msg);
    SWMM_ScnUpdateOptions o{};
    o.method = options.method;
    o.revisions = revisionList.isEmpty() ? nullptr : revisionList.constData();
    o.revision_count = int(revisionList.size());
    o.include_children = options.includeChildren ? 1 : 0;
    o.dry_run = options.dryRun ? 1 : 0;
    o.actor = &actor.actor;
    o.batch_message = msg;
    o.resolutions = answers.isEmpty() ? nullptr : answers.constData();
    o.resolution_count = int(answers.size());
    SWMM_ScnUpdateReport out = nullptr;
    const int rc = swmm_scn_update_from(p.get(), source.toUtf8().constData(),
                                        targetList.isEmpty() ? nullptr : targetList.constData(),
                                        int(targetList.size()), &o, &out);
    Result r;
    r.code = rc;
    if (rc < 0)
        r = p.fail(rc);
    // Also when a conflict left some scenarios where they were: the others moved.
    if (!options.dryRun && (rc >= 0 || rc == SWMM_SCN_ERR_CONFLICT))
        r.follow = followOf(p.get());
    if (report)
        *report = updateReportOf(out);
    r.value = text(swmm_scn_update_batch(out)); // also when a conflict left some unmoved
    swmm_scn_update_free(out);
    return r;
}

Result undoUpdate(const QString &path, const QString &batch)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *b = nullptr;
    const QByteArray bb = utf8OrNull(batch, &b);
    const int rc = swmm_scn_update_undo(p.get(), b);
    if (rc < 0)
        return p.fail(rc);
    Result r;
    r.code = rc;
    return r;
}

Result setFollow(const QString &path, const QString &scenario, const QString &source)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *from = nullptr;
    const QByteArray sb = utf8OrNull(source, &from);
    const int rc = swmm_scn_set_follow(p.get(), scenario.toUtf8().constData(), from);
    if (rc < 0)
        return p.fail(rc);
    return {};
}

namespace
{
/// The size of the HDF5 files a run keeps in its project's results folder.
qint64 resultFileBytes(const QString &project, const QString &runId)
{
    const QFileInfo info(project);
    const QDir folder(info.dir().filePath(info.completeBaseName() + QStringLiteral(".results")));
    return QFileInfo(folder.filePath(runId + QStringLiteral(".h5"))).size() +
           QFileInfo(folder.filePath(runId + QStringLiteral(".2d.h5"))).size();
}

Result pruneWith(const QString &path, const PruneOptions &options, PruneReport *report,
                 decltype(&swmm_scn_prune) call)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    SWMM_ScnPruneOptions o{};
    o.runs_older_than_days = options.runsOlderThanDays;
    o.keep_latest_run = options.keepLatestRun ? 1 : 0;
    o.compact = options.compact ? 1 : 0;
    o.keep_models = options.keepModels ? 1 : 0;
    SWMM_ScnPruneReport out = nullptr;
    const int rc = call(p.get(), &o, &out);
    if (rc < 0)
        return p.fail(rc);
    SWMM_ScnPruneSummary s{};
    SWMM_ScnPruneKept k{};
    swmm_scn_prune_summary(out, &s);
    swmm_scn_prune_kept(out, &k);
    report->revisions = s.revisions;
    report->modelBytes = s.model_bytes;
    report->fileBytes = s.file_bytes;
    report->freeBytes = s.free_bytes;
    report->compactedBytes = s.compacted_bytes;
    report->kept = {k.heads,       k.milestones, k.runs,  k.patches, k.update,
                    k.attachments, k.merge,      k.forks, k.shared,  k.pruned};
    for (int i = 0; i < swmm_scn_prune_run_count(out); ++i) {
        SWMM_ScnPruneRun run{};
        swmm_scn_prune_run_get(out, i, &run);
        report->runs.push_back({QString::fromUtf8(run.run_id), QString::fromUtf8(run.revision_id),
                                utc(run.created_at), run.removed != 0, run.bytes,
                                resultFileBytes(path, QString::fromUtf8(run.run_id))});
    }
    swmm_scn_prune_free(out);
    return {};
}
} // namespace

QString runSurfaceFile(const QString &path, const QString &runId)
{
    Project p(path);
    if (!p)
        return {};
    const QByteArray id = runId.toUtf8();
    QByteArray file(swmm_gpkg_run_surface_file(p.get(), id.constData(), nullptr, 0) + 1, '\0');
    if (file.size() < 2)
        return {};
    swmm_gpkg_run_surface_file(p.get(), id.constData(), file.data(), int(file.size()));
    return QString::fromUtf8(file.constData());
}

Result checkPrune(const QString &path, const PruneOptions &options, PruneReport *report)
{
    return pruneWith(path, options, report, &swmm_scn_prune_check);
}

Result prune(const QString &path, const PruneOptions &options, PruneReport *report)
{
    return pruneWith(path, options, report, &swmm_scn_prune);
}

Result checkExport(const QString &path, ExportReport *report)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    SWMM_ScnExportReport out = nullptr;
    const int rc = swmm_scn_export_project_check(p.get(), &out);
    if (rc < 0)
        return p.fail(rc);
    SWMM_ScnExportSummary s{};
    swmm_scn_export_project_summary(out, &s);
    *report = {
        s.scenarios,     s.milestones, s.revisions,        s.runs, s.newest_runs, s.model_bytes,
        s.history_bytes, s.run_bytes,  s.newest_run_bytes, {}, s.result_file_bytes,
        s.newest_result_file_bytes};
    for (int i = 0; i < swmm_scn_export_project_file_count(out); ++i) {
        SWMM_ScnExportFile f{};
        swmm_scn_export_project_file_get(out, i, &f);
        report->files.push_back({QString::fromUtf8(f.name), f.stored != 0, f.bytes});
    }
    swmm_scn_export_project_free(out);
    return {};
}

std::shared_ptr<void> keepOpen(const QString &path)
{
    return {swmm_gpkg_open(path.toUtf8().constData()), swmm_gpkg_close};
}

Result exportProject(const QString &path, const QString &outPath, const ExportOptions &options)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const SWMM_ScnExportOptions o{options.history ? 0 : 1, int(options.runs),
                                  options.resultFiles ? 0 : 1};
    const int rc = swmm_scn_export_project(p.get(), outPath.toUtf8().constData(), &o);
    if (rc < 0)
        return p.fail(rc);
    return {};
}

Result merge(const QString &path, const QString &theirs, MergeState *merge)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *ref = nullptr;
    const QByteArray rb = utf8OrNull(theirs, &ref);
    SWMM_ScnMerge out = nullptr;
    const int rc = swmm_scn_merge(p.get(), ref, &out);
    Result r;
    r.code = rc;
    if (rc < 0)
        r = p.fail(rc);
    SWMM_ScnMergeSummary s{};
    if (merge && out && swmm_scn_merge_summary(out, &s) == SWMM_SCN_OK) {
        *merge = {};
        merge->ours = text(s.ours);
        merge->theirs = text(s.theirs);
        merge->ancestor = text(s.ancestor);
        merge->open = s.open;
        merge->written = s.written != 0;
        merge->report = reportOf(swmm_scn_merge_report(out));
        const int n = swmm_scn_merge_conflict_count(out);
        for (int i = 0; i < n; ++i) {
            SWMM_ScnMergeConflict c{};
            if (swmm_scn_merge_conflict_get(out, i, &c) != SWMM_SCN_OK)
                continue;
            MergeConflict mc;
            mc.seq = c.seq;
            mc.objectKind = text(c.object_kind);
            mc.objectId = text(c.object_id);
            mc.table = text(c.table_name);
            mc.column = text(c.column_name);
            mc.key = text(c.key);
            mc.hasAncestor = c.ancestor != nullptr;
            mc.ancestor = text(c.ancestor);
            mc.hasOurs = c.ours != nullptr;
            mc.ours = text(c.ours);
            mc.hasTheirs = c.theirs != nullptr;
            mc.theirs = text(c.theirs);
            mc.reason = text(c.reason);
            mc.choice = c.choice;
            mc.value = text(c.value);
            mc.canTake = c.can_take != 0;
            mc.canValue = c.can_value != 0;
            merge->conflicts.push_back(mc);
        }
    }
    swmm_scn_merge_free(out);
    return r;
}

Result resolve(const QString &path, int seq, int choice, const QString &value)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const QByteArray vb = value.toUtf8();
    const int rc = swmm_scn_resolve(p.get(), seq, choice,
                                    choice == SWMM_SCN_USE_VALUE ? vb.constData() : nullptr);
    if (rc < 0)
        return p.fail(rc);
    Result r;
    r.code = rc;
    return r;
}

Result attach(const QString &path, const QString &ref, const QString &kind, const QString &content,
              const Actor &who)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *r = nullptr;
    const QByteArray rb = utf8OrNull(ref, &r), kb = kind.toUtf8(), cb = content.toUtf8();
    CActor actor(who);
    const int rc = swmm_scn_attach(p.get(), r, kb.constData(), cb.constData(), &actor.actor);
    if (rc < 0)
        return p.fail(rc);
    return {};
}

Result attachments(const QString &path, const QString &ref, const QString &kind,
                   QVector<Attachment> *out)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *r = nullptr, *k = nullptr;
    const QByteArray rb = utf8OrNull(ref, &r), kb = utf8OrNull(kind, &k);
    SWMM_ScnAttachments list = nullptr;
    const int rc = swmm_scn_attachments(p.get(), r, k, &list);
    if (rc < 0)
        return p.fail(rc);
    for (int i = 0; i < swmm_scn_attachments_count(list); ++i) {
        SWMM_ScnAttachment a{};
        if (swmm_scn_attachments_get(list, i, &a) == SWMM_SCN_OK && out)
            out->append({text(a.revision_id), text(a.kind), text(a.content), text(a.created_at),
                         text(a.actor)});
    }
    swmm_scn_attachments_free(list);
    return {};
}

Result exportInp(const QString &path, const QString &ref, const QString &inpPath)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const int rc =
        swmm_scn_export_inp(p.get(), ref.toUtf8().constData(), inpPath.toUtf8().constData());
    if (rc < 0)
        return p.fail(rc);
    return {};
}

Result exportPatch(const QString &path, const QString &fromRef, const QString &toRef,
                   const QString &title, const Actor &who, const QString &outPath)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *from = nullptr, *to = nullptr, *t = nullptr;
    const QByteArray fb = utf8OrNull(fromRef, &from), tb = utf8OrNull(toRef, &to),
                     ttb = utf8OrNull(title, &t);
    CActor actor(who);
    SWMM_ScnPatchFilter filter{};
    filter.title = t;
    filter.who = who.author.isEmpty() ? nullptr : &actor.actor;
    const int rc = swmm_scn_patch_create(p.get(), from, to, &filter, outPath.toUtf8().constData());
    if (rc < 0)
        return p.fail(rc);
    return {};
}

namespace
{

/// A series report's counts and patches, with each patch's report when it has one.
SeriesReport seriesReportOf(SWMM_ScnSeriesReport report)
{
    SeriesReport out;
    SWMM_ScnSeriesSummary s{};
    if (!report || swmm_scn_series_summary(report, &s) != SWMM_SCN_OK)
        return out;
    out.written = s.written;
    out.skipped = s.skipped;
    out.stoppedAt = s.stopped_at;
    out.refused = text(s.refused);
    const int n = swmm_scn_series_count(report);
    for (int i = 0; i < n; ++i) {
        SWMM_ScnSeriesPatch e{};
        if (swmm_scn_series_get(report, i, &e) != SWMM_SCN_OK)
            continue;
        SeriesPatch sp;
        sp.index = e.index;
        sp.path = text(e.path);
        sp.revisionId = text(e.revision_id);
        sp.patchId = text(e.patch_id);
        sp.title = text(e.title);
        sp.author = text(e.author);
        sp.status = text(e.status);
        sp.reason = text(e.reason);
        if (SWMM_ScnApplyReport r = swmm_scn_series_report(report, i)) {
            sp.hasReport = true;
            sp.report = reportOf(r); // owned by the series: not freed here
        }
        out.patches.push_back(sp);
    }
    return out;
}

/// A series' files as the C API takes them; the byte arrays outlive the call.
struct CPaths {
    explicit CPaths(const QStringList &paths)
    {
        for (const QString &path : paths)
            bytes.push_back(path.toUtf8());
        for (const QByteArray &b : std::as_const(bytes))
            list.push_back(b.constData());
    }
    QVector<QByteArray> bytes;
    QVector<const char *> list;
};

} // namespace

Result createPatchSeries(const QString &path, const QString &fromRef, const QString &toRef,
                         const QString &folder, SeriesReport *report)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *from = nullptr, *to = nullptr;
    const QByteArray fb = utf8OrNull(fromRef, &from), tb = utf8OrNull(toRef, &to);
    SWMM_ScnSeriesReport out = nullptr;
    const int rc =
        swmm_scn_patch_create_series(p.get(), from, to, nullptr, folder.toUtf8().constData(), &out);
    Result r;
    r.code = rc;
    if (rc < 0)
        r = p.fail(rc);
    else if (report)
        *report = seriesReportOf(out);
    swmm_scn_series_free(out);
    return r;
}

Result checkPatchSeries(const QString &path, const QStringList &patchPaths, int mode,
                        const QVector<PatchResolution> &resolutions, const MatchOptions &match,
                        SeriesReport *report)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const CPaths files(patchPaths);
    CResolutions answers(resolutions);
    SWMM_ScnApplyOptions options{};
    const CMatch matching(match, options);
    options.mode = mode;
    options.resolutions = answers.list.isEmpty() ? nullptr : answers.list.constData();
    options.resolution_count = int(answers.list.size());
    SWMM_ScnSeriesReport out = nullptr;
    const int rc = swmm_scn_patch_check_series(p.get(), files.list.constData(),
                                               int(files.list.size()), &options, &out);
    Result r;
    r.code = rc;
    if (rc < 0)
        r = p.fail(rc);
    else if (report)
        *report = seriesReportOf(out);
    swmm_scn_series_free(out);
    return r;
}

Result applyPatchSeries(const QString &path, const QStringList &patchPaths, int mode,
                        const QVector<PatchResolution> &resolutions, const MatchOptions &match,
                        const Actor &who, SeriesReport *report)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const CPaths files(patchPaths);
    CResolutions answers(resolutions);
    CActor actor(who);
    SWMM_ScnApplyOptions options{};
    const CMatch matching(match, options);
    options.mode = mode;
    options.commit = 1;
    options.who = &actor.actor;
    options.resolutions = answers.list.isEmpty() ? nullptr : answers.list.constData();
    options.resolution_count = int(answers.list.size());
    SWMM_ScnSeriesReport out = nullptr;
    const int rc = swmm_scn_patch_apply_series(p.get(), files.list.constData(),
                                               int(files.list.size()), &options, &out);
    Result r;
    r.code = rc;
    if (rc < 0)
        r = p.fail(rc);
    else
        r.follow = followOf(p.get());
    if (report)
        *report = seriesReportOf(out);
    swmm_scn_series_free(out);
    return r;
}

Result objectHistory(const QString &path, const QVector<QPair<QString, QString>> &chain,
                     const QString &kind, const QString &id, QVector<QPair<QString, QString>> *out,
                     const QVector<QPair<QString, QString>> &connected)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    for (const auto &[revision, parent] : chain) {
        if (parent.isEmpty()) {
            out->push_back({revision, QStringLiteral("imported")});
            break;
        }
        SWMM_ScnChanges list = nullptr;
        // A revision against its parent reads the changes stored when it was committed.
        const int rc = swmm_scn_compare(p.get(), parent.toUtf8().constData(),
                                        revision.toUtf8().constData(), &list);
        if (rc < 0)
            return p.fail(rc);
        QString change;
        bool neighbor = false;
        for (const Change &c : changesOf(list)) {
            if (c.objectKind == kind && c.objectId == id &&
                (change.isEmpty() || c.change == QLatin1String("added")))
                change = c.change;
            neighbor = neighbor || connected.contains({c.objectKind, c.objectId});
        }
        swmm_scn_changes_free(list);
        if (change.isEmpty() && neighbor)
            change = QStringLiteral("untouched");
        if (!change.isEmpty())
            out->push_back({revision, change});
        if (change == QLatin1String("added"))
            break;
    }
    return {};
}

Result journalAppend(const QString &path, const QString &session, const QString &description,
                     const QString &objectRefsJson, const Actor &who)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *refs = nullptr;
    const QByteArray rb = utf8OrNull(objectRefsJson, &refs);
    CActor actor(who);
    const int rc = swmm_scn_journal_append(p.get(), session.toUtf8().constData(),
                                           description.toUtf8().constData(), refs, &actor.actor);
    if (rc < 0)
        return p.fail(rc);
    return {};
}

Result journalUndo(const QString &path, const QString &session)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const int rc = swmm_scn_journal_undo(p.get(), session.toUtf8().constData());
    if (rc < 0)
        return p.fail(rc);
    Result r;
    r.value = QString::number(rc);
    return r;
}

Result journalRedo(const QString &path, const QString &session)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const int rc = swmm_scn_journal_redo(p.get(), session.toUtf8().constData());
    if (rc < 0)
        return p.fail(rc);
    Result r;
    r.value = QString::number(rc);
    return r;
}

Result journalDraft(const QString &path)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const int length = swmm_scn_journal_draft(p.get(), nullptr, 0);
    if (length < 0)
        return p.fail(length);
    std::vector<char> buf(std::size_t(length) + 1, '\0');
    swmm_scn_journal_draft(p.get(), buf.data(), int(buf.size()));
    Result r;
    r.value = QString::fromUtf8(buf.data());
    return r;
}

Result journalEntries(const QString &path, const QString &revisionId, QVector<JournalEntry> *out)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const char *revision = nullptr;
    const QByteArray rb = utf8OrNull(revisionId, &revision);
    const int rc = readJournal(p.get(), revision, out);
    if (rc < 0)
        return p.fail(rc);
    return {};
}

Result readRunSummary(const QString &path, const QString &runId, const QString &objectType,
                      const QString &variable, const QStringList &ids,
                      QHash<QString, double> *values)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const QByteArray run = runId.toUtf8(), type = objectType.toUtf8(), name = variable.toUtf8();
    for (const QString &id : ids) {
        double value = 0.0;
        if (swmm_gpkg_read_summary(p.get(), run.constData(), type.constData(),
                                   id.toUtf8().constData(), name.constData(),
                                   &value) == SWMM_GPKG_OK)
            values->insert(id, value);
    }
    return {};
}

Result readControlRecord(const QString &path, const QString &runId, ControlRecord *record)
{
    Project p(path);
    if (!p)
        return notOpened(path);
    const QByteArray run = runId.toUtf8();
    SWMM_GpkgControlActions actions = nullptr;
    if (swmm_gpkg_control_actions(p.get(), run.constData(), &actions) != SWMM_GPKG_OK)
        return p.fail(SWMM_SCN_ERR);
    for (int i = 0, n = swmm_gpkg_control_action_count(actions); i < n; ++i) {
        SWMM_GpkgControlAction a{};
        if (swmm_gpkg_control_action_get(actions, i, &a) == SWMM_GPKG_OK)
            record->actions.push_back({core::swmmDateTimeToMilliseconds(a.date), text(a.link_id),
                                       text(a.source), text(a.rule_name), text(a.kind), a.before,
                                       a.after});
    }
    swmm_gpkg_control_actions_free(actions);
    SWMM_GpkgRunEvents events = nullptr;
    if (swmm_gpkg_run_events(p.get(), run.constData(), &events) != SWMM_GPKG_OK)
        return p.fail(SWMM_SCN_ERR);
    for (int i = 0, n = swmm_gpkg_run_event_count(events); i < n; ++i) {
        SWMM_GpkgRunEvent e{};
        if (swmm_gpkg_run_event_get(events, i, &e) == SWMM_GPKG_OK)
            record->ruleChanges.push_back({core::swmmDateTimeToMilliseconds(e.date), text(e.call),
                                           text(e.rule_name), text(e.rule_text_before),
                                           text(e.rule_text_after)});
    }
    swmm_gpkg_run_events_free(events);
    return {};
}

} // namespace engine
} // namespace openswmmvis::history
