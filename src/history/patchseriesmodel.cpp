/**
 * @file      patchseriesmodel.cpp
 * @brief     Patches applied in order (screen 18, G17/G18).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/patchseriesmodel.h"

#include <openswmm/engine/openswmm_scenario.h>

#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTextStream>

namespace openswmmvis::history
{

namespace
{

QString csvLine(const QString &kind, const QString &source, const QString &target)
{
    return kind + QLatin1Char(',') + source + QLatin1Char(',') + target + QLatin1Char('\n');
}

/// The owner's ID map as "kind,source,target" lines (kind empty for a two-column map), read as
/// the engine reads it; @p error says why it could not be.
QStringList idMapLines(const QString &path, QString *error)
{
    QStringList out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (error)
            *error = QObject::tr("cannot read the ID map %1").arg(path);
        return out;
    }
    QTextStream in(&f);
    bool first = true, kinds = false;
    int number = 0;
    while (!in.atEnd()) {
        ++number;
        const QString line = in.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        QStringList parts = line.split(QLatin1Char(','));
        for (QString &p : parts)
            p = p.trimmed();
        if (parts.size() < 2) {
            if (error)
                *error = QObject::tr("line %1 of the ID map has no comma").arg(number);
            return {};
        }
        if (first) {
            first = false;
            if (parts.size() == 3 && parts[0] == QLatin1String("kind") &&
                parts[1] == QLatin1String("source") && parts[2] == QLatin1String("target")) {
                kinds = true;
                continue;
            }
            if ((parts[0] == QLatin1String("source") || parts[0] == QLatin1String("source_id")) &&
                (parts[1] == QLatin1String("target") || parts[1] == QLatin1String("target_id")))
                continue;
        }
        const QString kind = kinds ? parts[0] : QString();
        const QString source = kinds ? parts.value(1) : parts[0];
        const QString target = kinds ? parts.value(2) : parts.mid(1).join(QLatin1Char(','));
        if (source.isEmpty() || target.isEmpty()) {
            if (error)
                *error = QObject::tr("line %1 of the ID map names no ID").arg(number);
            return {};
        }
        out << csvLine(kind, source, target);
    }
    return out;
}

} // namespace

PatchSeriesModel::PatchSeriesModel(QObject *parent) : QAbstractListModel(parent) {}

void PatchSeriesModel::setPatches(const QVector<PatchApplyModel *> &models,
                                  const QStringList &paths)
{
    beginResetModel();
    for (const Patch &p : std::as_const(mPatches))
        if (p.model && p.model->parent() == this)
            p.model->deleteLater();
    mPatches.clear();
    bool conflicts = false;
    for (int i = 0; i < models.size(); ++i) {
        Patch p;
        p.model = models[i];
        p.path = paths.value(i);
        p.status =
            models[i]->report().changes.isEmpty() ? QStringLiteral("not checked") : QString();
        models[i]->setParent(this);
        connect(models[i], &PatchApplyModel::answersChanged, this, &PatchSeriesModel::onAnswers);
        conflicts = conflicts || !models[i]->conflicts().isEmpty();
        mPatches.append(p);
    }
    mCurrent = 0;
    endResetModel();
    // The first patch that needs a decision is the one to show.
    const int stop = stoppedAt();
    if (stop > 0 && stop < mPatches.size() && isChecked(stop))
        mCurrent = stop;
    mSyncing = true;
    mHasThreeWay = !models.isEmpty() && models.front()->canThreeWay();
    mMode = models.size() == 1 ? models.front()->mode()
            : conflicts        ? Mode::Interactive
                               : Mode::Strict;
    for (const Patch &p : std::as_const(mPatches))
        p.model->setMode(mMode);
    mSyncing = false;
    emit currentChanged(mCurrent);
    emit answersChanged();
}

void PatchSeriesModel::setCheck(const SeriesReport &report, const SeriesReport *threeWay,
                                const QString &refusal)
{
    mSyncing = true;
    mChecking = false;
    mCheckError.clear();
    mHasThreeWay = threeWay != nullptr;
    if (mMode == Mode::ThreeWay && !threeWay)
        mMode = Mode::Interactive;
    // Entries come in the series' order, which is the order the patches were given in.
    const auto entry = [](const SeriesReport *r, int k) {
        return r && k < r->patches.size() ? &r->patches[k] : nullptr;
    };
    const auto reportOf = [](const SeriesPatch *p) {
        return p && p->hasReport ? p->report : PatchReport{};
    };
    for (int k = 0; k < mPatches.size(); ++k) {
        Patch &p = mPatches[k];
        if (!p.model)
            continue;
        const SeriesPatch *shown = entry(mMode == Mode::ThreeWay ? threeWay : &report, k);
        p.status = shown ? shown->status : QStringLiteral("not checked");
        p.reason = shown ? shown->reason : QString();
        const PatchReport merged = reportOf(entry(threeWay, k));
        p.model->recheck(reportOf(entry(&report, k)), threeWay ? &merged : nullptr);
        if (!threeWay)
            p.model->setThreeWayRefused(refusal);
        p.model->setMode(mMode);
    }
    mSyncing = false;
    notifyRows();
    emit answersChanged();
}

void PatchSeriesModel::setCheckFailed(const QString &error)
{
    mChecking = false;
    mCheckError = error;
    emit answersChanged();
}

void PatchSeriesModel::askForCheck(void (PatchSeriesModel::*signal)())
{
    mChecking = true;
    mCheckError.clear();
    emit answersChanged();
    emit(this->*signal)();
}

PatchApplyModel *PatchSeriesModel::patch(int index) const
{
    return index >= 0 && index < mPatches.size() ? mPatches[index].model.data() : nullptr;
}

QString PatchSeriesModel::path(int index) const
{
    return index >= 0 && index < mPatches.size() ? mPatches[index].path : QString();
}

QStringList PatchSeriesModel::paths() const
{
    QStringList out;
    for (const Patch &p : mPatches)
        out << p.path;
    return out;
}

bool PatchSeriesModel::isChecked(int index) const
{
    if (index < 0 || index >= mPatches.size())
        return false;
    const QString &s = mPatches[index].status;
    return s != QLatin1String("not checked") && s != QLatin1String("not applied");
}

QString PatchSeriesModel::notChecked(int index) const
{
    if (isChecked(index) || index < 0 || index >= mPatches.size())
        return {};
    const int stop = stoppedAt();
    if (stop >= 0 && stop < index && isChecked(stop))
        return tr("Not checked until patch %1's conflicts are answered.").arg(stop + 1);
    return tr("Not checked yet.");
}

int PatchSeriesModel::stoppedAt() const
{
    for (int k = 0; k < mPatches.size(); ++k) {
        const PatchApplyModel *m = mPatches[k].model;
        if (!isChecked(k) || !m)
            return k;
        for (int change : m->conflicts())
            if (!m->isResolved(change))
                return k;
        if (mPatches[k].status == QLatin1String("model"))
            return k;
    }
    return -1;
}

QString PatchSeriesModel::outcome(int index) const
{
    const PatchApplyModel *m = patch(index);
    if (!m)
        return {};
    if (!isChecked(index))
        return tr("Not checked");
    const Patch &p = mPatches[index];
    if (p.status == QLatin1String("already"))
        return tr("Applied before");
    if (p.status == QLatin1String("model"))
        return tr("Model does not load");
    int ambiguous = 0, far = int(m->farRows().size()), open = 0, location = 0, links = 0, map = 0;
    QString mapped;
    for (int row = 0; row < m->rowCount(); ++row) {
        const auto &b = m->blocks()[row];
        const PatchChange &c = m->report().changes[b.changes.front()];
        if (b.tone == PatchApplyModel::MatchTone::Ambiguous)
            ambiguous += m->status(row) == PatchApplyModel::Status::Conflict ? 1 : 0;
        else if (c.matchedBy == QLatin1String("location"))
            ++(b.objectKind == QLatin1String("link") ? links : location);
        else if (c.matchedBy == QLatin1String("map")) {
            ++map;
            mapped = c.objectId;
        }
    }
    for (int change : m->conflicts())
        open += m->isResolved(change) ? 0 : 1;
    QStringList parts;
    if (ambiguous > 0)
        parts << (ambiguous == 1 ? tr("1 ambiguous match")
                                 : tr("%1 ambiguous matches").arg(ambiguous));
    const int plain = open - ambiguous;
    if (plain > 0)
        parts << (plain == 1 ? tr("1 conflict") : tr("%1 conflicts").arg(plain));
    if (far > 0)
        parts << (far == 1 ? tr("1 far match") : tr("%1 far matches").arg(far));
    if (!parts.isEmpty())
        return parts.join(QStringLiteral(" · "));
    // Clean: say how its objects were found, when not all by their IDs.
    parts << (m->conflicts().isEmpty() ? tr("Clean") : tr("Resolved"));
    if (map == 1)
        parts << tr("%1 by ID map").arg(mapped);
    else if (map > 1)
        parts << tr("%1 by ID map").arg(map);
    if (location > 0)
        parts << (location == 1 ? tr("1 node by location")
                                : tr("%1 nodes by location").arg(location));
    if (links > 0)
        parts << (links == 1 ? tr("1 link by its ends") : tr("%1 links by their ends").arg(links));
    return parts.join(QStringLiteral(" · "));
}

PatchSeriesModel::Tone PatchSeriesModel::tone(int index) const
{
    const PatchApplyModel *m = patch(index);
    if (!m || !isChecked(index))
        return Tone::NotChecked;
    if (mPatches[index].status == QLatin1String("model"))
        return Tone::Conflict;
    for (int change : m->conflicts())
        if (!m->isResolved(change))
            return Tone::Conflict;
    return m->farRows().isEmpty() ? Tone::Clean : Tone::Warning;
}

void PatchSeriesModel::setCurrent(int index)
{
    if (index < 0 || index >= mPatches.size() || index == mCurrent)
        return;
    mCurrent = index;
    notifyRows();
    emit currentChanged(index);
}

void PatchSeriesModel::setMode(Mode mode)
{
    if (mode == mMode || (mode == Mode::ThreeWay && isSeries() && !mHasThreeWay))
        return;
    mSyncing = true;
    for (const Patch &p : std::as_const(mPatches))
        if (p.model)
            p.model->setMode(mode);
    mSyncing = false;
    // A patch refuses Three-way when its history does not allow it.
    mMode = currentPatch() ? currentPatch()->mode() : mode;
    notifyRows();
    if (isSeries())
        askForCheck(&PatchSeriesModel::checkWanted);
    else
        emit answersChanged();
}

void PatchSeriesModel::onAnswers()
{
    if (mSyncing)
        return;
    auto *source = qobject_cast<PatchApplyModel *>(sender());
    // An answer switches its patch to Interactive: the series follows.
    if (source && source->mode() != mMode) {
        mMode = source->mode();
        mSyncing = true;
        for (const Patch &p : std::as_const(mPatches))
            if (p.model && p.model != source)
                p.model->setMode(mMode);
        mSyncing = false;
    }
    notifyRows();
    emit answersChanged();
    // The patch that stopped the check is answered and patches after it are not checked.
    for (int k = 0; k + 1 < mPatches.size(); ++k) {
        if (isChecked(k + 1) || mPatches[k].status != QLatin1String("conflict"))
            continue;
        if (stoppedAt() > k)
            askForCheck(&PatchSeriesModel::checkWanted);
        break;
    }
}

QVector<PatchResolution> PatchSeriesModel::resolutions() const
{
    QVector<PatchResolution> out;
    int first = 0;
    for (int k = 0; k < mPatches.size(); ++k) {
        const PatchApplyModel *m = mPatches[k].model;
        if (!m || !isChecked(k))
            break;
        for (PatchResolution r : m->resolutions()) {
            r.change += first;
            out.append(r);
        }
        first += int(m->report().changes.size());
    }
    return out;
}

bool PatchSeriesModel::canApply() const
{
    if (mPatches.isEmpty() || mChecking || !mCheckError.isEmpty() || stoppedAt() >= 0)
        return false;
    bool writes = false;
    for (const Patch &p : mPatches) {
        if (!p.model)
            return false;
        if (mMode == Mode::Strict && !p.model->conflicts().isEmpty())
            return false;
        writes = writes || p.model->toApply() > 0;
    }
    return writes;
}

QString PatchSeriesModel::footnote() const
{
    if (mChecking)
        return tr("Checking…");
    if (!mCheckError.isEmpty())
        return tr("Could not check: %1").arg(mCheckError);
    const PatchApplyModel *shown = currentPatch();
    if (!isSeries())
        return shown ? shown->footnote() : QString();
    const int stop = stoppedAt();
    if (mMode == Mode::Strict && stop >= 0 && isChecked(stop))
        return tr("Strict mode: patch %1 conflicts, so no patch would be written.").arg(stop + 1);
    if (stop >= 0 && isChecked(stop)) {
        const PatchApplyModel *m = mPatches[stop].model;
        // An ambiguous match is answered by a pick or by skipping it.
        for (int change : m->conflicts())
            if (!m->isResolved(change) && !m->candidates(change).isEmpty()) {
                const auto &c = m->report().changes[change];
                const QString before = stop == 0   ? QString()
                                       : stop == 1 ? tr(" Patch 1 applies as it is.")
                                       : stop == 2
                                           ? tr(" Patches 1 and 2 apply as they are.")
                                           : tr(" Patches 1 to %1 apply as they are.").arg(stop);
                return tr("Choose %1's %2 to continue.")
                           .arg(c.objectId,
                                c.objectKind == QLatin1String("link") ? tr("link") : tr("node")) +
                       before;
            }
        if (mPatches[stop].status == QLatin1String("model"))
            return tr("Patch %1: %2").arg(stop + 1).arg(mPatches[stop].reason);
        return tr("Answer patch %1's conflicts to continue.").arg(stop + 1);
    }
    int writes = 0;
    for (const Patch &p : mPatches)
        writes += p.model && p.model->toApply() > 0 ? 1 : 0;
    if (writes == 0)
        return tr("Nothing to apply: the target has every change already.");
    return writes == 1 ? tr("1 patch will be applied as a revision.")
                       : tr("%1 patches will be applied, a revision each.").arg(writes);
}

bool PatchSeriesModel::warns() const
{
    if (mChecking)
        return false;
    if (!mCheckError.isEmpty())
        return true;
    if (!isSeries())
        return currentPatch() && currentPatch()->warns();
    const int stop = stoppedAt();
    return mMode == Mode::Strict && stop >= 0 && isChecked(stop);
}

void PatchSeriesModel::setMatching(const Matching &matching)
{
    if (matching == mMatching)
        return;
    mMatching = matching;
    for (const Patch &p : std::as_const(mPatches))
        if (p.model)
            p.model->setTolerance(tolerance());
    askForCheck(&PatchSeriesModel::matchingChanged);
}

void PatchSeriesModel::pick(const QString &kind, const QString &source, const QString &target)
{
    const QPair<QString, QString> key(kind, source);
    if (mPicks.value(key) == target)
        return;
    if (target.isEmpty())
        mPicks.remove(key);
    else
        mPicks.insert(key, target);
    askForCheck(&PatchSeriesModel::matchingChanged);
}

QString PatchSeriesModel::picked(const QString &kind, const QString &source) const
{
    return mPicks.value({kind, source});
}

QString PatchSeriesModel::idMapText(QString *error) const
{
    QStringList lines;
    if (!mMatching.idMapPath.isEmpty())
        lines = idMapLines(mMatching.idMapPath, error);
    if (lines.isEmpty() && mPicks.isEmpty())
        return {};
    QString text = QStringLiteral("kind,source,target\n") + lines.join(QString());
    if (!mPicks.isEmpty())
        text += QStringLiteral("# picked in SWMMVis\n");
    for (auto at = mPicks.cbegin(); at != mPicks.cend(); ++at)
        text += csvLine(at.key().first, at.key().second, *at);
    return text;
}

QString PatchSeriesModel::matchesText() const
{
    QString text = idMapText();
    if (text.isEmpty())
        text = QStringLiteral("kind,source,target\n");
    QString located;
    QSet<QString> seen;
    for (const Patch &p : mPatches) {
        if (!p.model)
            continue;
        for (const PatchChange &c : p.model->report().changes) {
            if (c.matchedBy != QLatin1String("location") || c.targetId.isEmpty())
                continue;
            const QString line = csvLine(c.objectKind, c.objectId, c.targetId);
            if (!seen.contains(line)) {
                seen.insert(line);
                located += line;
            }
        }
    }
    if (!located.isEmpty()) {
        const PatchApplyModel *any = mPatches.front().model;
        text += QStringLiteral("# matched by location within %1\n")
                    .arg(any ? any->distanceText(tolerance()) : QString::number(tolerance()));
        text += located;
    }
    return text;
}

int PatchSeriesModel::locationMatches() const
{
    int n = 0;
    for (const Patch &p : mPatches)
        if (p.model)
            for (const auto &b : p.model->blocks())
                n += p.model->report().changes[b.changes.front()].matchedBy ==
                             QLatin1String("location")
                         ? 1
                         : 0;
    return n;
}

void PatchSeriesModel::notifyRows()
{
    if (!mPatches.isEmpty())
        emit dataChanged(index(0), index(int(mPatches.size()) - 1));
}

int PatchSeriesModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(mPatches.size());
}

QVariant PatchSeriesModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= mPatches.size())
        return {};
    const int k = index.row();
    const PatchApplyModel *m = mPatches[k].model;
    switch (role) {
    case Qt::DisplayRole:
    case TitleRole:
        return m ? m->info().title : QString();
    case NumberRole:
        return k + 1;
    case OutcomeRole:
        return outcome(k);
    case ToneRole:
        return int(tone(k));
    case CurrentRole:
        return k == mCurrent;
    case Qt::AccessibleTextRole:
        return tr("Patch %1: %2, %3").arg(k + 1).arg(m ? m->info().title : QString(), outcome(k));
    default:
        break;
    }
    return {};
}

} // namespace openswmmvis::history
