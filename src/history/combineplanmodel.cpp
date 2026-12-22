/**
 * @file      combineplanmodel.cpp
 * @brief     Combine into… (screen 13, G13).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/combineplanmodel.h"

#include "history/patchdigest.h"
#include "history/revisiongraphmodel.h"

#include <openswmm/engine/openswmm_scenario.h>

#include <QRegularExpression>
#include <QSet>

#include <algorithm>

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

QString objectKey(const QString &kind, const QString &id)
{
    return kind + QLatin1Char('\x1f') + id;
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

/// "R3, R5": the revisions @p head has that @p ancestor does not, oldest first.
QString revisionsSince(const State &state, const QString &head, const QString &ancestor)
{
    QSet<QString> mine = reachable(state, head);
    mine.subtract(reachable(state, ancestor));
    QStringList labels;
    for (auto r = state.revisions.crbegin(); r != state.revisions.crend(); ++r) // oldest first
        if (mine.contains(r->id))
            labels << state.revisionLabel(r->id);
    return labels.join(QStringLiteral(", "));
}

/// "Edited one link apart: node O1 here and link C11 in Alt A.", as the engine words it.
const QRegularExpression &adjacentWarning()
{
    static const QRegularExpression re(
        QStringLiteral("^Edited one link apart: (\\S+) (\\S+) here and (\\S+) (\\S+) in .+\\.$"));
    return re;
}

/// A text change's diff as one line: "Line 4: PRIORITY 1 to 2".
QString linesText(const QString &diff)
{
    static const QRegularExpression header(QStringLiteral("^@@ -(\\d+)"));
    int line = 1, first = 0;
    QStringList removed, added;
    for (const QString &l : diff.split(QLatin1Char('\n'))) {
        if (l.startsWith(QLatin1String("@@"))) {
            const auto m = header.match(l);
            line = m.hasMatch() ? m.captured(1).toInt() : 1;
        } else if (l.startsWith(QLatin1Char('-'))) {
            if (first == 0)
                first = line;
            removed << l.mid(1).trimmed();
            ++line;
        } else if (l.startsWith(QLatin1Char('+'))) {
            if (first == 0)
                first = line;
            added << l.mid(1).trimmed();
        } else if (l.startsWith(QLatin1Char(' '))) {
            ++line;
        }
    }
    if (removed.size() != 1 || added.size() != 1) {
        const qsizetype n = std::max(removed.size(), added.size());
        return n == 1 ? CombinePlanModel::tr("1 line changed")
                      : CombinePlanModel::tr("%1 lines changed").arg(n);
    }
    // The words both lines start with are left out, from the last word before the change.
    const QStringList was = removed.front().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const QStringList now = added.front().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    qsizetype same = 0;
    while (same < was.size() && same < now.size() && was[same] == now[same])
        ++same;
    QString from = removed.front(), to = added.front();
    if (same > 0 && same < was.size() && same < now.size()) {
        qsizetype context = same - 1;
        while (context > 0 && !was[context].contains(QRegularExpression(QStringLiteral("\\w"))))
            --context;
        from = was.mid(context).join(QLatin1Char(' '));
        to = now.mid(same).join(QLatin1Char(' '));
    }
    return CombinePlanModel::tr("Line %1: %2 to %3").arg(first).arg(from, to);
}

QString headOf(const State &state, const QString &scenario)
{
    for (const ScenarioRef &ref : state.refs)
        if (ref.isScenario() && ref.name == scenario)
            return ref.revisionId;
    return {};
}

} // namespace

CombinePlanModel::CombinePlanModel(QObject *parent)
    : QAbstractTableModel(parent), mFormat(new ChangeSetModel(this))
{
}

void CombinePlanModel::setProject(const State &state, const ObjectDescriber &describer,
                                  int flowUnits)
{
    beginResetModel();
    mState = state;
    mLanes.clear();
    const QVector<ScenarioRef> scenarios = scenariosInLaneOrder(state);
    for (int i = 0; i < scenarios.size(); ++i)
        mLanes.insert(scenarios[i].name, i);
    mFormat->setDescriber(describer);
    mFormat->setFlowUnits(flowUnits);
    mHasPlan = false;
    mResult = {};
    mPlan = {};
    mRows.clear();
    mAnswers.clear();
    endResetModel();
}

QStringList CombinePlanModel::scenarios() const
{
    QStringList out;
    for (const ScenarioRef &ref : scenariosInLaneOrder(mState))
        out << ref.name;
    return out;
}

int CombinePlanModel::laneOf(const QString &scenario) const
{
    return mLanes.value(scenario, -1);
}

QString CombinePlanModel::titleOf(const QString &scenario) const
{
    for (const ScenarioRef &ref : mState.refs)
        if (ref.isScenario() && ref.name == scenario && !ref.description.isEmpty())
            return scenario + QStringLiteral(": ") + ref.description;
    return scenario;
}

void CombinePlanModel::setPair(const QString &source, const QString &target)
{
    if (source == mSource && target == mTarget)
        return;
    beginResetModel();
    mSource = source;
    mTarget = target;
    mHasPlan = false;
    mResult = {};
    mPlan = {};
    mRows.clear();
    mAnswers.clear();
    endResetModel();
    emit checkNeeded();
}

void CombinePlanModel::setPlan(const Result &result, const CombinePlan &plan)
{
    beginResetModel();
    mHasPlan = true;
    mResult = result;
    mPlan = plan;
    if (plan.state.ok() && !plan.state.revisions.isEmpty())
        mState = plan.state; // it holds what a commit or a park before the combine made
    mRows.clear();
    QHash<QString, int> at;
    const auto rowFor = [this, &at](const QString &kind, const QString &id) -> Row & {
        const QString key = objectKey(kind, id);
        auto found = at.constFind(key);
        if (found == at.cend()) {
            found = at.insert(key, int(mRows.size()));
            mRows.push_back({kind, id, {}, {}, {}, false, false});
        }
        return mRows[*found];
    };
    for (const Change &c : plan.theirs)
        rowFor(c.objectKind, c.objectId).theirs.push_back(c);
    for (const Change &c : plan.ours)
        rowFor(c.objectKind, c.objectId).ours.push_back(c);
    for (int i = 0; i < plan.merge.conflicts.size(); ++i) {
        const MergeConflict &c = plan.merge.conflicts[i];
        rowFor(c.objectKind, c.objectId).conflicts.push_back(i);
    }
    for (const PatchChange &c : plan.merge.report.changes)
        if (c.reason == QLatin1String("merged by line"))
            rowFor(c.objectKind, c.objectId).mergedByLine = true;
    // An edit one link from the other side's: the object of the side being combined in.
    for (const QString &w : plan.merge.report.warnings) {
        const auto m = adjacentWarning().match(w);
        if (m.hasMatch())
            if (const auto found = at.constFind(objectKey(m.captured(3), m.captured(4)));
                found != at.cend())
                mRows[*found].adjacent = true;
    }
    std::stable_sort(mRows.begin(), mRows.end(), [](const Row &a, const Row &b) {
        return !a.conflicts.isEmpty() && b.conflicts.isEmpty();
    });
    endResetModel();
    emit planChanged();
}

int CombinePlanModel::rowOf(const QString &kind, const QString &id) const
{
    for (int i = 0; i < mRows.size(); ++i)
        if (mRows[i].kind == kind && mRows[i].id == id)
            return i;
    return -1;
}

CombinePlanModel::Outcome CombinePlanModel::outcome(int row) const
{
    const Row &r = mRows[row];
    if (!r.conflicts.isEmpty())
        return std::all_of(r.conflicts.cbegin(), r.conflicts.cend(),
                           [this](int c) { return answer(c).has_value(); })
                   ? Outcome::Resolved
                   : Outcome::Conflict;
    if (r.mergedByLine)
        return Outcome::MergedByLine;
    if (r.adjacent)
        return Outcome::AdjacentEdit;
    if (!r.theirs.isEmpty() && !r.ours.isEmpty())
        return Outcome::BothKept;
    return Outcome::Clean;
}

QString CombinePlanModel::answerKey(const MergeConflict &c) const
{
    return QStringList{c.objectKind, c.objectId, c.table, c.column, c.key}.join(
        QLatin1Char('\x1f'));
}

void CombinePlanModel::setAnswer(int conflict, int choice, const QString &value)
{
    if (conflict < 0 || conflict >= mPlan.merge.conflicts.size())
        return;
    mAnswers.insert(answerKey(mPlan.merge.conflicts[conflict]), {choice, value});
    if (!mRows.isEmpty())
        emit dataChanged(index(0, 0), index(int(mRows.size()) - 1, ColumnCount - 1));
    emit planChanged();
}

std::optional<MergeAnswer> CombinePlanModel::answer(int conflict) const
{
    const MergeConflict &c = mPlan.merge.conflicts[conflict];
    const auto at = mAnswers.constFind(answerKey(c));
    if (at == mAnswers.cend())
        return std::nullopt;
    return MergeAnswer{c.seq, at->choice, at->value};
}

QVector<MergeAnswer> CombinePlanModel::answers() const
{
    QVector<MergeAnswer> out;
    for (int i = 0; i < mPlan.merge.conflicts.size(); ++i) {
        auto a = answer(i);
        if (!a)
            continue;
        if (a->choice == SWMM_SCN_USE_VALUE) {
            // The engine takes the value in the units the model stores.
            bool numeric = false;
            const double shown = a->value.trimmed().toDouble(&numeric);
            const double factor = mFormat->displayFactor(asChange(mPlan.merge.conflicts[i]));
            a->value = numeric && factor != 1.0 ? QString::number(shown / factor, 'g', 15)
                                                : a->value.trimmed();
        }
        out.push_back(*a);
    }
    return out;
}

int CombinePlanModel::openConflicts() const
{
    int open = 0;
    for (int i = 0; i < mPlan.merge.conflicts.size(); ++i)
        if (!answer(i))
            ++open;
    return open;
}

Change CombinePlanModel::asChange(const MergeConflict &c) const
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

QString CombinePlanModel::typeOf(int row) const
{
    const Row &r = mRows[row];
    QString type =
        mFormat->describer().typeName ? mFormat->describer().typeName(r.kind, r.id) : QString();
    if (type.isEmpty() && r.kind == QLatin1String("rule"))
        type = tr("Control rule");
    return type.isEmpty() ? capitalized(r.kind) : type;
}

QString CombinePlanModel::fieldOf(int conflict) const
{
    const MergeConflict &c = mPlan.merge.conflicts[conflict];
    QString label;
    if (c.table.isEmpty())
        label = tr("Whole object");
    else if (c.column == QLatin1String("geom"))
        label = c.objectKind == QLatin1String("node") ? tr("Position (x, y)") : tr("Geometry");
    else if (c.column == QLatin1String("rule_text") || c.column == QLatin1String("text"))
        label = tr("Text");
    else
        label = mFormat->fieldLabel(asChange(c));
    if (!c.key.isEmpty())
        label += QStringLiteral(" (%1)").arg(c.key);
    return label;
}

QString CombinePlanModel::valueText(const MergeConflict &c, bool has, const QString &stored) const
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
    bool numeric = false;
    const double value = stored.toDouble(&numeric);
    return numeric ? QString::number(value * mFormat->displayFactor(asChange(c)), 'g', 10) : stored;
}

QString CombinePlanModel::ancestorText(int conflict) const
{
    const MergeConflict &c = mPlan.merge.conflicts[conflict];
    return valueText(c, c.hasAncestor, c.ancestor);
}

QString CombinePlanModel::oursText(int conflict) const
{
    const MergeConflict &c = mPlan.merge.conflicts[conflict];
    return valueText(c, c.hasOurs, c.ours);
}

QString CombinePlanModel::theirsText(int conflict) const
{
    const MergeConflict &c = mPlan.merge.conflicts[conflict];
    return valueText(c, c.hasTheirs, c.theirs);
}

QString CombinePlanModel::unitsOf(int conflict) const
{
    const MergeConflict &c = mPlan.merge.conflicts[conflict];
    if (c.table.isEmpty() || c.column == QLatin1String("geom"))
        return {};
    return mFormat->unitsOf(asChange(c));
}

QString CombinePlanModel::sideText(const QVector<Change> &changes) const
{
    QStringList parts;
    for (const Change &c : changes) {
        QString part;
        if (c.change == QLatin1String("added"))
            part = tr("Added");
        else if (c.change == QLatin1String("removed"))
            part = tr("Removed");
        else if (c.change == QLatin1String("renamed"))
            part = tr("Renamed from %1").arg(c.renamedFrom);
        else if (c.change == QLatin1String("moved") || c.column == QLatin1String("geom"))
            part = c.objectKind == QLatin1String("node") ? tr("Moved") : tr("Reshaped");
        else if (c.column == QLatin1String("text"))
            part = linesText(c.newValue);
        else {
            const QString units = mFormat->unitsOf(c);
            part = tr("%1 %2 to %3%4")
                       .arg(mFormat->fieldLabel(c), mFormat->baseText(c), mFormat->targetText(c),
                            units.isEmpty() ? QString() : QLatin1Char(' ') + units);
        }
        part = parts.isEmpty() ? part : inSentence(part);
        if (!parts.contains(part))
            parts << part;
    }
    return parts.isEmpty() ? QStringLiteral("—") : parts.join(QStringLiteral("; "));
}

QString CombinePlanModel::outcomeText(int row) const
{
    switch (outcome(row)) {
    case Outcome::Clean:
        return tr("Clean");
    case Outcome::BothKept:
        return tr("Clean, both kept");
    case Outcome::Conflict: {
        const qsizetype n = mRows[row].conflicts.size();
        return n == 1 ? tr("1 conflict") : tr("%1 conflicts").arg(n);
    }
    case Outcome::Resolved:
        return tr("Resolved");
    case Outcome::AdjacentEdit:
        return tr("Adjacent edit");
    case Outcome::MergedByLine:
        return tr("Merged by line");
    }
    return {};
}

QString CombinePlanModel::headLabel(const QString &scenario) const
{
    return mState.revisionLabel(headOf(mState, scenario));
}

int CombinePlanModel::count(Outcome outcome) const
{
    int n = 0;
    for (int row = 0; row < mRows.size(); ++row) {
        const Outcome o = this->outcome(row);
        if (o == outcome || (outcome == Outcome::Clean && o == Outcome::BothKept))
            ++n;
    }
    return n;
}

bool CombinePlanModel::canCombine() const
{
    if (!mHasPlan)
        return false;
    if (mResult.code == SWMM_SCN_OK)
        return mPlan.merge.written;
    // The answers are sent on commit; a model that did not load may load with others.
    if (mResult.code == SWMM_SCN_ERR_CONFLICT || mResult.code == SWMM_SCN_ERR_MODEL)
        return !mPlan.merge.conflicts.isEmpty() && openConflicts() == 0;
    return false;
}

QString CombinePlanModel::titleText() const
{
    return tr("Combine %1 into %2").arg(mSource, mTarget);
}

QString CombinePlanModel::subtitleText() const
{
    const MergeState &m = mPlan.merge;
    if (!mHasPlan || m.ancestor.isEmpty())
        return {};
    QString text = tr("%1 and %2 last shared <b>%3</b>")
                       .arg(mSource.toHtmlEscaped(), mTarget.toHtmlEscaped(),
                            mState.revisionLabel(m.ancestor).toHtmlEscaped());
    if (const Revision *a = mState.revision(m.ancestor)) {
        const QString first = a->message.section(QLatin1Char('\n'), 0, 0);
        if (!first.isEmpty())
            text += QStringLiteral(" “%1”").arg(first.toHtmlEscaped());
    }
    const QString theirs = revisionsSince(mState, m.theirs, m.ancestor);
    const QString ours = revisionsSince(mState, m.ours, m.ancestor);
    const QString head = mState.revisionLabel(m.ours);
    text += QStringLiteral(". ");
    text += ours.isEmpty()
                ? tr("%1’s changes since then (%2) are combined on top of %3’s head %4.")
                      .arg(mSource.toHtmlEscaped(), theirs, mTarget.toHtmlEscaped(), head)
                : tr("%1’s changes since then (%2) and %3’s (%4) are combined on top of %3’s "
                     "head %5.")
                      .arg(mSource.toHtmlEscaped(), theirs, mTarget.toHtmlEscaped(), ours, head);
    return text;
}

QString CombinePlanModel::commonText() const
{
    if (!mHasPlan || mPlan.merge.ancestor.isEmpty())
        return {};
    return tr("Common revision %1").arg(mState.revisionLabel(mPlan.merge.ancestor));
}

QString CombinePlanModel::summaryOf(int row) const
{
    const Row &r = mRows[row];
    switch (outcome(row)) {
    case Outcome::Clean:
        return r.ours.isEmpty()
                   ? tr("Only %1 changed it: the change is taken as it is.").arg(mSource)
                   : tr("Only %1 changed it: it stays as it is.").arg(mTarget);
    case Outcome::BothKept:
        return tr("Each side changed other fields: both are kept.");
    case Outcome::MergedByLine:
        return tr("Each side changed other lines: both are kept, line by line.");
    case Outcome::AdjacentEdit:
        return tr("Only %1 changed it, and %2 edited an object one link away: both are kept. "
                  "Check the profile after combining.")
            .arg(mSource, mTarget);
    case Outcome::Conflict:
        return tr("Both sides changed the same field: choose the value to keep.");
    case Outcome::Resolved:
        return tr("Every conflict of it has an answer.");
    }
    return {};
}

QStringList CombinePlanModel::adjacentEdits() const
{
    QStringList out;
    const auto typeOfObject = [this](const QString &kind, const QString &id) {
        const QString type =
            mFormat->describer().typeName ? mFormat->describer().typeName(kind, id) : QString();
        return inSentence(type.isEmpty() ? kind : type);
    };
    for (const QString &w : mPlan.merge.report.warnings) {
        // An object both sides changed is a row of its own; the table says how it combines.
        if (w.startsWith(QLatin1String("Edited on both sides:")))
            continue;
        const auto m = adjacentWarning().match(w);
        if (!m.hasMatch()) {
            out << w;
            continue;
        }
        out << tr("%1 changed %2 %3 and %4 changed %5 %6, one link apart. Both are kept; check "
                  "the profile after combining.")
                   .arg(mTarget, typeOfObject(m.captured(1), m.captured(2)), m.captured(2), mSource,
                        typeOfObject(m.captured(3), m.captured(4)), m.captured(4));
    }
    return out;
}

QString CombinePlanModel::methodText() const
{
    const QString ours = mHasPlan ? mState.revisionLabel(mPlan.merge.ours) : headLabel(mTarget);
    const QString theirs = mHasPlan ? mState.revisionLabel(mPlan.merge.theirs) : headLabel(mSource);
    return tr("A change made on one side only is taken as it is. A field both sides changed "
              "differently waits for your choice. %1 gains one revision with two parents, %2 "
              "and %3’s %4. %3 is not changed.")
        .arg(mTarget, ours, mSource, theirs);
}

QString CombinePlanModel::note() const
{
    if (!mHasPlan)
        return {};
    const int code = mResult.code;
    const MergeState &m = mPlan.merge;
    if (code == SWMM_SCN_NOTHING_TO_COMMIT)
        return tr("%1 already has every change of %2: there is nothing to combine.")
            .arg(mTarget, mSource);
    if (code == SWMM_SCN_ERR_MODEL) {
        const QString why =
            m.report.modelErrors.isEmpty() ? mResult.error : m.report.modelErrors.front();
        return m.conflicts.isEmpty()
                   ? tr("The combined model does not load: %1 Nothing was combined.").arg(why)
                   : tr("The combined model does not load: %1 Change an answer, or cancel.")
                         .arg(why);
    }
    if (code < 0 && code != SWMM_SCN_ERR_CONFLICT)
        return tr("%1 cannot be combined into %2: %3").arg(mSource, mTarget, mResult.error);
    const int rows = int(mRows.size());
    const int open = openConflicts();
    if (open == 0)
        return m.conflicts.isEmpty()
                   ? (rows == 1 ? tr("The changed object combines as it is, and the combined "
                                     "model loads.")
                                : tr("All %1 changed objects combine as they are, and the "
                                     "combined model loads.")
                                      .arg(rows))
                   : tr("Every conflict has an answer. The model is checked before the commit.");
    const int clean = rows - int(std::count_if(mRows.cbegin(), mRows.cend(), [](const Row &r) {
                          return !r.conflicts.isEmpty();
                      }));
    QString ask;
    if (open == 1) {
        for (int i = 0; i < m.conflicts.size() && ask.isEmpty(); ++i)
            if (!answer(i))
                ask = m.conflicts[i].table.isEmpty()
                          ? tr("Choose a version of %1 to continue").arg(m.conflicts[i].objectId)
                          : tr("Choose the %1 of %2 to continue")
                                .arg(inSentence(fieldOf(i)), m.conflicts[i].objectId);
    } else {
        ask = tr("Answer the %1 conflicts to continue").arg(open);
    }
    return tr("%1 of %2 changed objects combine as they are. %3; the model is checked before the "
              "commit.")
        .arg(clean)
        .arg(rows)
        .arg(ask);
}

bool CombinePlanModel::noteIsError() const
{
    return mHasPlan && mResult.code < 0 && mResult.code != SWMM_SCN_ERR_CONFLICT;
}

int CombinePlanModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(mRows.size());
}

int CombinePlanModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant CombinePlanModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= mRows.size())
        return {};
    const Row &r = mRows[index.row()];
    switch (role) {
    case Qt::DisplayRole:
    case Qt::ToolTipRole:
        switch (index.column()) {
        case ObjectColumn:
            return role == Qt::ToolTipRole ? QVariant(typeOf(index.row()) + QLatin1Char(' ') + r.id)
                                           : QVariant(r.id);
        case TheirsColumn:
            return sideText(r.theirs);
        case OursColumn:
            return sideText(r.ours);
        case ResultColumn:
            return outcomeText(index.row());
        default:
            break;
        }
        break;
    case Qt::AccessibleTextRole:
        if (index.column() == ObjectColumn)
            return typeOf(index.row()) + QLatin1Char(' ') + r.id;
        break;
    case TypeRole:
        return typeOf(index.row());
    case OutcomeRole:
        return int(outcome(index.row()));
    default:
        break;
    }
    return {};
}

QVariant CombinePlanModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case ObjectColumn:
        return tr("Object");
    case TheirsColumn:
        return tr("%1 changed").arg(mSource);
    case OursColumn:
        return tr("%1 changed").arg(mTarget);
    case ResultColumn:
        return tr("Result");
    default:
        return {};
    }
}

} // namespace openswmmvis::history
