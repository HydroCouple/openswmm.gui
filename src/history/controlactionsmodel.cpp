/**
 * @file      controlactionsmodel.cpp
 * @brief     What a run's controls did (screens 21 and 22c, G23): one row per action, with filters.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/controlactionsmodel.h"

#include "history/changesetmodel.h"
#include "history/revisiongraphmodel.h"

#include <QCollator>
#include <QLocale>
#include <QSet>

#include <algorithm>

namespace openswmmvis::history
{

namespace
{

QString valueText(const ControlAction &a, double value, int digits = 6)
{
    if (a.kind == QLatin1String("status"))
        return value != 0.0 ? ControlActionsModel::tr("Open") : ControlActionsModel::tr("Closed");
    return QString::number(value, 'g', digits);
}

bool isApi(const ControlAction &a)
{
    return a.source == QLatin1String("api");
}

bool isModulated(const ControlAction &a)
{
    return a.kind == QLatin1String("curve") || a.kind == QLatin1String("timeseries") ||
           a.kind == QLatin1String("pid");
}

QString sourceName(const ControlAction &a)
{
    return isApi(a) ? ControlActionsModel::tr("API") : ControlActionsModel::tr("Rule");
}

QString kindName(const ControlAction &a)
{
    if (a.kind == QLatin1String("curve"))
        return ControlActionsModel::tr("Curve");
    if (a.kind == QLatin1String("timeseries"))
        return ControlActionsModel::tr("Time series");
    if (a.kind == QLatin1String("pid"))
        return ControlActionsModel::tr("PID");
    if (a.kind == QLatin1String("target_setting"))
        return ControlActionsModel::tr("Target setting");
    if (a.kind == QLatin1String("status"))
        return ControlActionsModel::tr("Status");
    return ControlActionsModel::tr("Setting"); // "numeric" from a rule, "setting" from the API
}

/// @p at to the nearest second: a routing step can end a millisecond off.
QDateTime wholeSecond(const QDateTime &at)
{
    const QDateTime t = at.addMSecs(500);
    return t.addMSecs(-t.time().msec());
}

QStringList naturallySorted(const QSet<QString> &names)
{
    QStringList list(names.cbegin(), names.cend());
    QCollator order;
    order.setNumericMode(true);
    order.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(list.begin(), list.end(), order);
    return list;
}

/// "Alt A, R5"; "Alt A, R5, edited" for a run of uncommitted changes, whose own revision is on no
/// scenario's line.
QString revisionText(const State &state, const Run &run)
{
    QString revision = run.revisionId;
    QString text = state.revisionLabel(revision);
    if (text.isEmpty() && !run.parentRevisionId.isEmpty()) {
        revision = run.parentRevisionId;
        text = ControlActionsModel::tr("%1, edited").arg(state.revisionLabel(revision));
    }
    const int lane = revisionLanes(state).value(revision, -1);
    const QVector<ScenarioRef> scenarios = scenariosInLaneOrder(state);
    return lane >= 0 && lane < scenarios.size()
               ? QStringLiteral("%1, %2").arg(scenarios[lane].name, text)
               : text;
}

} // namespace

ControlActionsModel::ControlActionsModel(QObject *parent) : QAbstractTableModel(parent) {}

void ControlActionsModel::setRecord(const State &state, const QString &runId,
                                    const ControlRecord &record)
{
    beginResetModel();
    mRecord = record;
    mRunId = runId;
    const Run *run = state.run(runId);
    mRunLabel = run ? run->label : runId;
    QStringList parts{mRunLabel};
    if (run) {
        parts << revisionText(state, *run);
        const QDateTime when = run->createdAt.toLocalTime();
        if (when.isValid())
            parts << QLocale().toString(when, QStringLiteral("MMM d HH:mm"));
        parts.removeAll(QString());
    }
    mHeading = parts.join(QStringLiteral(" · "));

    QSet<QString> links, rules;
    QSet<QDate> days;
    mModulated = false;
    for (const ControlAction &a : mRecord.actions) {
        links << a.link;
        rules << a.rule;
        days << wholeSecond(a.at).date();
        mModulated = mModulated || isModulated(a);
    }
    for (const RuleChange &c : mRecord.ruleChanges)
        days << wholeSecond(c.at).date();
    links.remove(QString());
    rules.remove(QString());
    mLinks = naturallySorted(links);
    mRules = naturallySorted(rules);
    mManyDays = days.size() > 1;
    mLink.clear();
    mSource.clear();
    mRule.clear();
    mSearch.clear();
    filter();
    endResetModel();
    emit recordChanged();
}

void ControlActionsModel::clear()
{
    if (!mRunId.isEmpty())
        setRecord({}, {}, {});
}

bool ControlActionsModel::shows(const ControlAction &a) const
{
    if ((!mLink.isEmpty() && a.link != mLink) || (!mSource.isEmpty() && a.source != mSource) ||
        (!mRule.isEmpty() && a.rule != mRule))
        return false;
    if (mSearch.isEmpty())
        return true;
    const QString texts[] = {a.link, a.rule, sourceName(a), kindName(a), timeText(a.at)};
    return std::any_of(std::begin(texts), std::end(texts), [this](const QString &t) {
        return t.contains(mSearch, Qt::CaseInsensitive);
    });
}

void ControlActionsModel::filter()
{
    mShown.clear();
    mApiShown = 0;
    for (int i = 0; i < mRecord.actions.size(); ++i)
        if (shows(mRecord.actions[i])) {
            mShown << i;
            mApiShown += isApi(mRecord.actions[i]) ? 1 : 0;
        }
}

void ControlActionsModel::setLinkFilter(const QString &link)
{
    if (mLink == link)
        return;
    beginResetModel();
    mLink = link;
    filter();
    endResetModel();
}

void ControlActionsModel::setSourceFilter(const QString &source)
{
    if (mSource == source)
        return;
    beginResetModel();
    mSource = source;
    filter();
    endResetModel();
}

void ControlActionsModel::setRuleFilter(const QString &rule)
{
    if (mRule == rule)
        return;
    beginResetModel();
    mRule = rule;
    filter();
    endResetModel();
}

void ControlActionsModel::setSearch(const QString &text)
{
    if (mSearch == text.trimmed())
        return;
    beginResetModel();
    mSearch = text.trimmed();
    filter();
    endResetModel();
}

int ControlActionsModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(mShown.size());
}

int ControlActionsModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant ControlActionsModel::data(const QModelIndex &index, int role) const
{
    if (!checkIndex(index, CheckIndexOption::IndexIsValid))
        return {};
    const ControlAction &a = mRecord.actions[mShown[index.row()]];
    switch (role) {
    case LinkRole:
        return a.link;
    case TimeRole:
        return a.at;
    case ApiRole:
        return isApi(a);
    case BeforeRole:
        return valueText(a, a.before);
    case AfterRole:
        return valueText(a, a.after);
    case Qt::ToolTipRole:
        if (index.column() == Time)
            return wholeSecond(a.at).toString(QStringLiteral("MM/dd/yyyy hh:mm:ss"));
        [[fallthrough]]; // a name the column cuts off
    case Qt::DisplayRole:
        switch (index.column()) {
        case Time:
            return timeText(a.at);
        case Link:
            return a.link.isEmpty() ? QStringLiteral("—") : a.link;
        case Source:
            return sourceName(a);
        case Rule:
            return a.rule.isEmpty() ? QStringLiteral("—") : a.rule;
        case Action:
            return kindName(a);
        case Change:
            return QStringLiteral("%1 → %2").arg(valueText(a, a.before), valueText(a, a.after));
        }
        return {};
    default:
        return {};
    }
}

QVariant ControlActionsModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return QAbstractTableModel::headerData(section, orientation, role);
    switch (section) {
    case Time:
        return tr("Time");
    case Link:
        return tr("Link");
    case Source:
        return tr("Source");
    case Rule:
        return tr("Rule");
    case Action:
        return tr("Action");
    case Change:
        return tr("Before → after");
    }
    return {};
}

QString ControlActionsModel::countText() const
{
    const int total = totalCount();
    if (mShown.size() < total)
        return tr("%1 of %2 actions").arg(mShown.size()).arg(total);
    return total == 1 ? tr("1 action") : tr("%1 actions").arg(total);
}

QString ControlActionsModel::sourceText() const
{
    return tr("rules %1 · API %2").arg(mShown.size() - mApiShown).arg(mApiShown);
}

QVector<QDateTime> ControlActionsModel::times() const
{
    QVector<QDateTime> out;
    out.reserve(mShown.size());
    for (const int i : mShown)
        if (out.isEmpty() || out.constLast() != mRecord.actions[i].at)
            out << mRecord.actions[i].at;
    return out;
}

QString ControlActionsModel::ruleChangesTitle() const
{
    if (mRecord.ruleChanges.isEmpty())
        return {};
    // A rule changed twice counts once; one without a name counts each time.
    QSet<QString> names;
    int unnamed = 0;
    for (const RuleChange &c : mRecord.ruleChanges)
        c.rule.isEmpty() ? void(++unnamed) : void(names << c.rule);
    const int n = int(names.size()) + unnamed;
    return n == 1 ? tr("1 rule was changed during this run")
                  : tr("%1 rules were changed during this run").arg(n);
}

QString ControlActionsModel::ruleChangeText(const RuleChange &change) const
{
    const QString rule = change.rule.isEmpty() ? tr("A rule") : change.rule;
    const QString what = change.before.isEmpty()  ? tr("%1 added %2")
                         : change.after.isEmpty() ? tr("%1 removed %2")
                                                  : tr("%1 changed %2");
    return what.arg(rule, timeText(change.at));
}

QString ControlActionsModel::timeText(const QDateTime &at) const
{
    return wholeSecond(at).toString(mManyDays ? QStringLiteral("MM/dd hh:mm:ss")
                                              : QStringLiteral("hh:mm:ss"));
}

QString ControlActionsModel::toCsv() const
{
    QStringList lines{QStringLiteral("Date and time,Link,Source,Rule,Action,Before,After")};
    lines.reserve(mShown.size() + 1);
    for (const int i : mShown) {
        const ControlAction &a = mRecord.actions[i];
        lines << QStringList{wholeSecond(a.at).toString(QStringLiteral("yyyy-MM-dd hh:mm:ss")),
                             csvField(a.link),
                             sourceName(a),
                             csvField(a.rule),
                             kindName(a),
                             valueText(a, a.before, 10),
                             valueText(a, a.after, 10)}
                     .join(QLatin1Char(','));
    }
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

} // namespace openswmmvis::history
