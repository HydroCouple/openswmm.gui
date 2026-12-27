/**
 * @file      updateplanmodel.cpp
 * @brief     Update scenarios from Baseline (screen 05, G14).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/updateplanmodel.h"

#include "history/patchdigest.h"
#include "history/revisiongraphmodel.h"

#include <openswmm/engine/openswmm_scenario.h>

namespace openswmmvis::history
{

namespace
{

/// "Invert elevation" after the first word reads "invert elevation"; "FLOW_ROUTING" stays.
QString inSentence(QString label)
{
    if (label.size() > 1 && label[0].isUpper() && label[1].isLower())
        label[0] = label[0].toLower();
    return label;
}

/// "Outfall" for "outfall", "Subcatchment" for "subcatchment".
QString capitalized(QString word)
{
    word.replace(QLatin1Char('_'), QLatin1Char(' '));
    if (!word.isEmpty())
        word[0] = word[0].toUpper();
    return word;
}

/// Every revision @p id reaches through its parents, itself included.
QSet<QString> reachable(const State &state, const QString &id)
{
    QSet<QString> seen;
    QStringList todo{id};
    while (!todo.isEmpty()) {
        const QString at = todo.takeLast();
        if (at.isEmpty() || seen.contains(at))
            continue;
        seen.insert(at);
        if (const Revision *r = state.revision(at))
            todo << r->parents;
    }
    return seen;
}

QString headOf(const State &state, const QString &scenario)
{
    for (const ScenarioRef &ref : state.refs)
        if (ref.isScenario() && ref.name == scenario)
            return ref.revisionId;
    return {};
}

} // namespace

UpdatePlanModel::UpdatePlanModel(QObject *parent)
    : QAbstractTableModel(parent), mFormat(new ChangeSetModel(this))
{
}

void UpdatePlanModel::setSource(const State &state, const QString &source,
                                const ObjectDescriber &describer, int flowUnits)
{
    beginResetModel();
    mState = state;
    mSource = source;
    mSourceHead = headOf(state, source);
    mLanes.clear();
    const QVector<ScenarioRef> scenarios = scenariosInLaneOrder(state);
    for (int i = 0; i < scenarios.size(); ++i)
        mLanes.insert(scenarios[i].name, i);
    mFormat->setDescriber(describer);
    mFormat->setFlowUnits(flowUnits);
    mReport = {};
    mExcluded.clear();
    mAnswers.clear();
    endResetModel();
}

QString UpdatePlanModel::sourceHeadLabel() const
{
    return mState.revisionLabel(mSourceHead);
}

void UpdatePlanModel::setSourceChanges(const QVector<Change> &changes)
{
    mSourceChanges = changes;
}

QString UpdatePlanModel::sourceSummary() const
{
    if (mSourceChanges.isEmpty())
        return {};
    if (mSourceChanges.size() == 1 && !mSourceChanges.front().wholeObject()) {
        const Change &c = mSourceChanges.front();
        QString type = mFormat->describer().typeName
                           ? mFormat->describer().typeName(c.objectKind, c.objectId)
                           : QString();
        if (type.isEmpty())
            type = capitalized(c.objectKind);
        const QString units = mFormat->unitsOf(c);
        return tr("%1 %2 %3 %4 to %5%6")
            .arg(type, c.objectId, inSentence(mFormat->fieldLabel(c)), mFormat->baseText(c),
                 mFormat->targetText(c), units.isEmpty() ? QString() : QLatin1Char(' ') + units);
    }
    QSet<QString> objects;
    for (const Change &c : mSourceChanges)
        objects.insert(c.objectKind + QLatin1Char('\x1f') + c.objectId);
    return objects.size() == 1 ? tr("1 object changed")
                               : tr("%1 objects changed").arg(objects.size());
}

void UpdatePlanModel::setReport(const UpdateReport &report)
{
    beginResetModel();
    mReport = report;
    endResetModel();
    emit planChanged();
}

void UpdatePlanModel::setMethod(int method)
{
    if (method == mMethod)
        return;
    mMethod = method;
    emit checkNeeded();
}

bool UpdatePlanModel::canSendOnlyHead() const
{
    const Revision *r = mState.revision(mSourceHead);
    return r && !r->parents.isEmpty();
}

void UpdatePlanModel::setSendOnlyHead(bool only)
{
    if (only == mOnlyHead || (only && !canSendOnlyHead()))
        return;
    mOnlyHead = only;
    emit checkNeeded();
}

void UpdatePlanModel::setIncludeChildren(bool children)
{
    if (children == mChildren)
        return;
    mChildren = children;
    emit checkNeeded();
}

QString UpdatePlanModel::childExample() const
{
    for (int row = 0; row < mReport.scenarios.size(); ++row)
        if (const int parent = parentRow(row); parent >= 0)
            return tr("%1 after %2")
                .arg(mReport.scenarios[row].name, mReport.scenarios[parent].name);
    return {};
}

UpdateOptions UpdatePlanModel::dryRunOptions() const
{
    UpdateOptions o;
    o.method = mMethod;
    if (mOnlyHead)
        o.revisions = {mSourceHead};
    o.includeChildren = mChildren;
    o.dryRun = true;
    return o;
}

QStringList UpdatePlanModel::targets() const
{
    QStringList out;
    for (int row = 0; row < mReport.scenarios.size(); ++row)
        if (updatesNow(row))
            out << mReport.scenarios[row].name;
    return out;
}

UpdateOptions UpdatePlanModel::options() const
{
    UpdateOptions o = dryRunOptions();
    o.dryRun = false;
    // The targets are named one by one, children with their parents: a left-out child stays.
    o.includeChildren = false;
    for (int row = 0; row < mReport.scenarios.size(); ++row) {
        if (!updatesNow(row))
            continue;
        for (int change : conflictsOf(row)) {
            const auto a = answer(row, change);
            if (!a)
                continue;
            UpdateResolution r = *a;
            if (r.choice == SWMM_SCN_USE_VALUE) {
                // The engine takes the value in the units the model stores.
                bool numeric = false;
                const double shown = r.value.trimmed().toDouble(&numeric);
                const double factor =
                    mFormat->displayFactor(asChange(mReport.scenarios[row].changes[change]));
                r.value = numeric && factor != 1.0 ? QString::number(shown / factor, 'g', 15)
                                                   : r.value.trimmed();
            }
            o.resolutions.append(r);
        }
    }
    return o;
}

int UpdatePlanModel::rowOf(const QString &name) const
{
    for (int i = 0; i < mReport.scenarios.size(); ++i)
        if (mReport.scenarios[i].name == name)
            return i;
    return -1;
}

UpdatePlanModel::Outcome UpdatePlanModel::outcome(int row) const
{
    const UpdateScenario &s = mReport.scenarios[row];
    switch (s.outcome) {
    case SWMM_SCN_UPDATE_UP_TO_DATE:
        return Outcome::UpToDate;
    case SWMM_SCN_UPDATE_COMMIT_FIRST:
        return Outcome::CommitFirst;
    case SWMM_SCN_UPDATE_CLEAN:
        return conflictsOf(row).isEmpty() ? Outcome::Clean : Outcome::Resolved;
    default: {
        const QVector<int> conflicts = conflictsOf(row);
        if (conflicts.isEmpty())
            return Outcome::Conflict; // it cannot update here (reason)
        for (int change : conflicts)
            if (!answer(row, change))
                return Outcome::Conflict;
        return Outcome::Resolved;
    }
    }
}

int UpdatePlanModel::parentRow(int row) const
{
    const int parent = rowOf(mReport.scenarios[row].builtOn);
    return parent == row ? -1 : parent;
}

bool UpdatePlanModel::canInclude(int row) const
{
    const Outcome o = outcome(row);
    if (o == Outcome::UpToDate || o == Outcome::CommitFirst)
        return false;
    const int parent = parentRow(row);
    return parent < 0 || isIncluded(parent);
}

bool UpdatePlanModel::isIncluded(int row) const
{
    return canInclude(row) && !mExcluded.contains(mReport.scenarios[row].name);
}

void UpdatePlanModel::setIncluded(int row, bool included)
{
    if (row < 0 || row >= mReport.scenarios.size() || !canInclude(row) ||
        included == isIncluded(row))
        return;
    if (included)
        mExcluded.remove(mReport.scenarios[row].name);
    else
        mExcluded.insert(mReport.scenarios[row].name);
    notifyRows();
}

bool UpdatePlanModel::updatesNow(int row) const
{
    if (!isIncluded(row))
        return false;
    const Outcome o = outcome(row);
    if (o != Outcome::Clean && o != Outcome::Resolved)
        return false;
    const int parent = parentRow(row);
    return parent < 0 || updatesNow(parent);
}

QVector<int> UpdatePlanModel::conflictsOf(int row) const
{
    QVector<int> out;
    const UpdateScenario &s = mReport.scenarios[row];
    for (const UpdateChange &c : s.changes)
        if (c.isConflict())
            out.append(c.index);
    return out;
}

QVector<UpdatePlanModel::ConflictRef> UpdatePlanModel::conflicts() const
{
    QVector<ConflictRef> out;
    for (int row = 0; row < mReport.scenarios.size(); ++row)
        for (int change : conflictsOf(row))
            out.append({row, change});
    return out;
}

QVector<int> UpdatePlanModel::sameConflictRows(int row, int change) const
{
    QVector<int> out;
    const UpdateChange &c = mReport.scenarios[row].changes[change];
    for (int r = 0; r < mReport.scenarios.size(); ++r) {
        if (r == row)
            continue;
        for (const UpdateChange &o : mReport.scenarios[r].changes)
            if (o.isConflict() && o.objectKind == c.objectKind && o.objectId == c.objectId &&
                o.table == c.table && o.column == c.column && o.key == c.key &&
                o.hasAncestor == c.hasAncestor && o.ancestor == c.ancestor &&
                o.hasSource == c.hasSource && o.source == c.source) {
                out.append(r);
                break;
            }
    }
    return out;
}

QString UpdatePlanModel::answerKey(const QString &scenario, const UpdateChange &c) const
{
    return QStringList{scenario, c.objectKind, c.objectId, c.table, c.column, c.key}.join(
        QLatin1Char('\x1f'));
}

void UpdatePlanModel::setAnswer(int row, int change, int choice, const QString &value, bool forSame)
{
    const UpdateChange &c = mReport.scenarios[row].changes[change];
    const Answer a{choice, value};
    mAnswers.insert(answerKey(mReport.scenarios[row].name, c), a);
    if (forSame)
        for (int other : sameConflictRows(row, change))
            mAnswers.insert(answerKey(mReport.scenarios[other].name, c), a);
    notifyRows();
}

std::optional<UpdateResolution> UpdatePlanModel::answer(int row, int change) const
{
    const UpdateScenario &s = mReport.scenarios[row];
    const auto at = mAnswers.constFind(answerKey(s.name, s.changes[change]));
    if (at == mAnswers.cend())
        return std::nullopt;
    return UpdateResolution{s.name, change, at->choice, at->value};
}

Change UpdatePlanModel::asChange(const UpdateChange &c) const
{
    Change out;
    out.objectKind = c.objectKind;
    out.objectId = c.objectId;
    out.change = c.table.isEmpty() ? QStringLiteral("removed") : QStringLiteral("modified");
    out.table = c.table;
    out.column = c.column;
    // As the engine's compare: only cross-section sizes are stored in display units.
    out.displayUnits =
        c.table == QLatin1String("links") && c.column.startsWith(QLatin1String("xsect_geom"));
    return out;
}

QString UpdatePlanModel::objectTypeOf(int row, int change) const
{
    const UpdateChange &c = mReport.scenarios[row].changes[change];
    const QString type = mFormat->describer().typeName
                             ? mFormat->describer().typeName(c.objectKind, c.objectId)
                             : QString();
    return type.isEmpty() ? capitalized(c.objectKind) : type;
}

QString UpdatePlanModel::fieldOf(int row, int change) const
{
    const UpdateChange &c = mReport.scenarios[row].changes[change];
    QString label;
    if (c.table.isEmpty())
        label = !c.hasScenario ? tr("Deleted here, changed in %1").arg(source())
                : !c.hasSource ? tr("Changed here, deleted in %1").arg(source())
                               : tr("Whole object");
    else if (c.column == QLatin1String("geom"))
        label = c.objectKind == QLatin1String("node") ? tr("Position (x, y)") : tr("Geometry");
    else
        label = mFormat->fieldLabel(asChange(c));
    if (!c.key.isEmpty())
        label += QStringLiteral(" (%1)").arg(c.key);
    return label;
}

QString UpdatePlanModel::valueText(const UpdateChange &c, bool has, const QString &stored) const
{
    if (!has)
        return c.table.isEmpty() ? tr("Deleted") : tr("None");
    if (c.table.isEmpty())
        return tr("Present");
    if (c.column == QLatin1String("geom")) {
        const QPolygonF v = wktVertices(stored);
        if (v.size() == 1)
            return QStringLiteral("%1, %2").arg(v[0].x(), 0, 'f', 1).arg(v[0].y(), 0, 'f', 1);
        return v.isEmpty() ? stored : tr("%1 vertices").arg(v.size());
    }
    // Numbers as the compare shows them: the report writes 4962 as "4962.0".
    bool numeric = false;
    const double value = stored.toDouble(&numeric);
    return numeric ? QString::number(value * mFormat->displayFactor(asChange(c)), 'g', 10) : stored;
}

QString UpdatePlanModel::ancestorText(int row, int change) const
{
    const UpdateChange &c = mReport.scenarios[row].changes[change];
    return valueText(c, c.hasAncestor, c.ancestor);
}

QString UpdatePlanModel::sourceText(int row, int change) const
{
    const UpdateChange &c = mReport.scenarios[row].changes[change];
    return valueText(c, c.hasSource, c.source);
}

QString UpdatePlanModel::scenarioText(int row, int change) const
{
    const UpdateChange &c = mReport.scenarios[row].changes[change];
    return valueText(c, c.hasScenario, c.scenario);
}

QString UpdatePlanModel::unitsOf(int row, int change) const
{
    const UpdateChange &c = mReport.scenarios[row].changes[change];
    if (c.table.isEmpty() || c.column == QLatin1String("geom"))
        return {};
    return mFormat->unitsOf(asChange(c));
}

int UpdatePlanModel::count(Outcome outcome) const
{
    if (outcome == Outcome::Clean)
        return toUpdate();
    if (outcome == Outcome::Conflict)
        return waiting();
    int n = 0;
    for (int row = 0; row < mReport.scenarios.size(); ++row)
        if (this->outcome(row) == outcome)
            ++n;
    return n;
}

int UpdatePlanModel::toUpdate() const
{
    int n = 0;
    for (int row = 0; row < mReport.scenarios.size(); ++row)
        if (updatesNow(row))
            ++n;
    return n;
}

int UpdatePlanModel::waiting() const
{
    int n = 0;
    for (int row = 0; row < mReport.scenarios.size(); ++row)
        if (isIncluded(row) && !updatesNow(row))
            ++n;
    return n;
}

QString UpdatePlanModel::actionText() const
{
    const int n = toUpdate();
    return n == 1 ? tr("Update 1 scenario") : tr("Update %1 scenarios").arg(n);
}

QString UpdatePlanModel::footnote() const
{
    const int n = toUpdate(), m = waiting();
    if (n == 0 && m == 0)
        return tr("Nothing to update.");
    const QString now =
        n == 1 ? tr("1 scenario will update now.") : tr("%1 scenarios will update now.").arg(n);
    if (m > 0)
        return now + QLatin1Char(' ') +
               (m == 1 ? tr("1 with conflicts stays as it is until you decide.")
                       : tr("%1 with conflicts stay as they are until you decide.").arg(m));
    return (n == 1 ? tr("1 scenario will update.") : tr("%1 scenarios will update.").arg(n)) +
           QLatin1Char(' ') +
           tr("Each is one new revision; Undo update restores all of them at once.");
}

QString UpdatePlanModel::bringsIn(int row) const
{
    const UpdateScenario &s = mReport.scenarios[row];
    const QString head = sourceHeadLabel();
    if (outcome(row) == Outcome::UpToDate)
        return tr("Has %1 already").arg(head);
    if (const int parent = parentRow(row); parent >= 0)
        return tr("%1’s new head").arg(mReport.scenarios[parent].name);
    if (mOnlyHead)
        return head;
    // The source's revisions the scenario's head does not reach, oldest first.
    const QSet<QString> has = reachable(mState, headOf(mState, s.name));
    const QSet<QString> sends = reachable(mState, mSourceHead);
    QStringList labels;
    for (auto r = mState.revisions.crbegin(); r != mState.revisions.crend(); ++r)
        if (sends.contains(r->id) && !has.contains(r->id))
            labels << mState.revisionLabel(r->id);
    return labels.join(QStringLiteral(", "));
}

QString UpdatePlanModel::builtOnText(int row) const
{
    const QString on = mReport.scenarios[row].builtOn;
    if (parentRow(row) >= 0)
        return on;
    const QString label = mState.revisionLabel(on);
    return label.isEmpty() ? on.left(7) : label;
}

QString UpdatePlanModel::runText(int row) const
{
    const QString name = mReport.scenarios[row].name;
    const int lane = mLanes.value(name, -1);
    const QHash<QString, int> lanes = revisionLanes(mState);
    const Run *latest = nullptr;
    for (const Run &run : mState.runs) // oldest first: the last one on the lane is the latest
        if (!run.revisionId.isEmpty() && lane >= 0 && lanes.value(run.revisionId, -1) == lane)
            latest = &run;
    if (!latest)
        return tr("Not run");
    const bool current = !updatesNow(row) && latest->revisionId == headOf(mState, name);
    return current ? tr("%1 · current").arg(latest->label)
                   : tr("%1 · out of date").arg(latest->label);
}

QString UpdatePlanModel::outcomeText(int row) const
{
    switch (outcome(row)) {
    case Outcome::UpToDate:
        return tr("Up to date");
    case Outcome::Clean:
        return tr("Clean");
    case Outcome::Resolved:
        return tr("Resolved");
    case Outcome::CommitFirst:
        return tr("Commit first");
    case Outcome::Conflict: {
        int open = 0;
        for (int change : conflictsOf(row))
            if (!answer(row, change))
                ++open;
        if (open == 0)
            return tr("Conflict");
        return open == 1 ? tr("1 conflict") : tr("%1 conflicts").arg(open);
    }
    }
    return {};
}

QString UpdatePlanModel::summaryOf(int row) const
{
    const UpdateScenario &s = mReport.scenarios[row];
    const Outcome o = outcome(row);
    if (o == Outcome::UpToDate)
        return tr("%1 already has %2. Nothing to do.").arg(s.name, sourceHeadLabel());
    if (o == Outcome::CommitFirst) {
        if (s.name != mState.status.scenario)
            return s.reason;
        const int n = mState.changedObjects();
        return (n == 1 ? tr("%1 is the open working copy and has 1 uncommitted edit.").arg(s.name)
                       : tr("%1 is the open working copy and has %2 uncommitted edits.")
                             .arg(s.name)
                             .arg(n)) +
               QLatin1Char(' ') + tr("Commit or park them, then it joins this update.");
    }
    const QVector<int> conflicts = conflictsOf(row);
    if (const int parent = parentRow(row); parent >= 0) {
        const QString p = mReport.scenarios[parent].name;
        QString text =
            tr("%1 is built on %2, so it is updated after %2, onto %2’s new head.").arg(s.name, p);
        if (o == Outcome::Conflict)
            return text + QLatin1Char(' ') +
                   (conflicts.size() == 1 ? tr("It has 1 conflict.")
                                          : tr("It has %1 conflicts.").arg(conflicts.size()));
        if (isIncluded(row) && !updatesNow(row))
            return text + QLatin1Char(' ') + tr("It waits for %1.").arg(p);
        return text + QLatin1Char(' ') + tr("No conflicts.");
    }
    const QString brings = tr("Brings in %1.").arg(bringsIn(row));
    switch (o) {
    case Outcome::Clean:
        return brings + QLatin1Char(' ') +
               tr("None of the changed fields overlap this scenario’s own edits.");
    case Outcome::Resolved:
        return brings + QLatin1Char(' ') + tr("Every conflict has an answer.");
    default:
        if (conflicts.isEmpty())
            return s.reason;
        return brings + QLatin1Char(' ') +
               (conflicts.size() == 1
                    ? tr("1 changed field was edited here too: choose its value.")
                    : tr("%1 changed fields were edited here too: choose each value.")
                          .arg(conflicts.size()));
    }
}

QString UpdatePlanModel::afterText(int row) const
{
    const int parent = parentRow(row);
    const QString onto =
        parent >= 0 ? tr("%1’s new head").arg(mReport.scenarios[parent].name) : sourceHeadLabel();
    if (mOnlyHead)
        return tr("New head: one revision on this scenario’s head holding %1’s changes.")
            .arg(sourceHeadLabel());
    if (mMethod == SWMM_SCN_UPDATE_MERGE)
        return tr("New head: a merge revision with two parents, this scenario’s head and %1.")
            .arg(onto);
    return tr("New head: one revision on top of %1 holding this scenario’s own changes, linked "
              "to the head it replaces.")
        .arg(onto);
}

QString UpdatePlanModel::methodTitle() const
{
    return mMethod == SWMM_SCN_UPDATE_MERGE ? tr("Merge") : tr("Rebase (recommended)");
}

QString UpdatePlanModel::methodText() const
{
    return mMethod == SWMM_SCN_UPDATE_MERGE
               ? tr("Each scenario keeps its line and gains a merge revision with two parents "
                    "for every update.")
               : tr("Each scenario stays %1 plus its own edits. Its earlier revisions and runs "
                    "are kept and linked.")
                     .arg(mSource);
}

void UpdatePlanModel::notifyRows()
{
    if (!mReport.scenarios.isEmpty())
        emit dataChanged(index(0, 0), index(int(mReport.scenarios.size()) - 1, ColumnCount - 1));
    emit planChanged();
}

int UpdatePlanModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(mReport.scenarios.size());
}

int UpdatePlanModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant UpdatePlanModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= mReport.scenarios.size())
        return {};
    const int row = index.row();
    const UpdateScenario &s = mReport.scenarios[row];
    switch (role) {
    case NameRole:
        return s.name;
    case LaneRole:
        return mLanes.value(s.name, -1);
    case OutcomeRole:
        return int(outcome(row));
    case ConflictsRole: {
        int open = 0;
        for (int change : conflictsOf(row))
            if (!answer(row, change))
                ++open;
        return open;
    }
    default:
        break;
    }
    switch (index.column()) {
    case IncludeColumn:
        if (role == Qt::CheckStateRole)
            return isIncluded(row) ? Qt::Checked : Qt::Unchecked;
        if (role == Qt::AccessibleTextRole)
            return tr("Include %1").arg(s.name);
        if (role == Qt::ToolTipRole && !canInclude(row)) {
            const Outcome o = outcome(row);
            if (o == Outcome::UpToDate)
                return tr("%1 already has %2.").arg(s.name, sourceHeadLabel());
            if (o == Outcome::CommitFirst)
                return tr("Commit or park %1's uncommitted edits first.").arg(s.name);
            return tr("Built on %1, which is left out.")
                .arg(mReport.scenarios[parentRow(row)].name);
        }
        return {};
    case ScenarioColumn:
        if (role == Qt::DisplayRole || role == Qt::ToolTipRole) {
            for (const ScenarioRef &ref : mState.refs)
                if (ref.isScenario() && ref.name == s.name && !ref.description.isEmpty())
                    return s.name + QStringLiteral(": ") + ref.description;
            return s.name;
        }
        return {};
    case BuiltOnColumn:
        return role == Qt::DisplayRole ? builtOnText(row) : QVariant();
    case BringsColumn:
        return role == Qt::DisplayRole ? bringsIn(row) : QVariant();
    case ResultColumn:
        if (role == Qt::DisplayRole)
            return outcomeText(row);
        if (role == Qt::ToolTipRole)
            return summaryOf(row);
        return {};
    case RunColumn:
        return role == Qt::DisplayRole ? runText(row) : QVariant();
    default:
        return {};
    }
}

bool UpdatePlanModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (!index.isValid() || index.column() != IncludeColumn || role != Qt::CheckStateRole ||
        !canInclude(index.row()))
        return false;
    setIncluded(index.row(), value.toInt() == Qt::Checked);
    return true;
}

Qt::ItemFlags UpdatePlanModel::flags(const QModelIndex &index) const
{
    if (!index.isValid())
        return Qt::NoItemFlags;
    Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    if (index.column() == IncludeColumn) {
        f |= Qt::ItemIsUserCheckable;
        if (!canInclude(index.row()))
            f &= ~Qt::ItemIsEnabled;
    }
    return f;
}

QVariant UpdatePlanModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal)
        return {};
    if (role == Qt::AccessibleTextRole && section == IncludeColumn)
        return tr("Include");
    if (role != Qt::DisplayRole)
        return {};
    switch (section) {
    case ScenarioColumn:
        return tr("Scenario");
    case BuiltOnColumn:
        return tr("Built on");
    case BringsColumn:
        return tr("Brings in");
    case ResultColumn:
        return tr("Result");
    case RunColumn:
        return tr("Latest run");
    default:
        return {};
    }
}

} // namespace openswmmvis::history
