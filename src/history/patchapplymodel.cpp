/**
 * @file      patchapplymodel.cpp
 * @brief     A patch checked against the working copy (screen 04, G10).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/patchapplymodel.h"

#include <openswmm/engine/openswmm_scenario.h>

#include <QLineF>

#include <cmath>

namespace openswmmvis::history
{

namespace
{

QString changeOf(const PatchChange &c)
{
    if (c.table.isEmpty())
        return c.change == QLatin1String("add") ? QStringLiteral("added")
                                                : QStringLiteral("removed");
    if (c.column == QLatin1String("geom") && c.change == QLatin1String("move"))
        return QStringLiteral("moved");
    if (c.column == QLatin1String("id") && c.change == QLatin1String("rename"))
        return QStringLiteral("renamed");
    return QStringLiteral("modified");
}

/// "Roughness" after the first field reads "roughness"; "FLOW_ROUTING" stays as it is.
QString inSentence(QString label)
{
    if (label.size() > 1 && label[0].isUpper() && label[1].isLower())
        label[0] = label[0].toLower();
    return label;
}

QString humanized(QString name)
{
    name.replace(QLatin1Char('_'), QLatin1Char(' '));
    return name.toLower();
}

QString markdownField(QString s)
{
    s.replace(QLatin1Char('|'), QLatin1String("\\|"));
    s.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return s;
}

/// "J4", "J4 and C6", "J4, C6 and 2 more".
QString idList(const QStringList &ids)
{
    if (ids.size() == 1)
        return ids.front();
    if (ids.size() == 2)
        return PatchApplyModel::tr("%1 and %2").arg(ids[0], ids[1]);
    return PatchApplyModel::tr("%1, %2 and %3 more").arg(ids[0], ids[1]).arg(ids.size() - 2);
}

} // namespace

PatchApplyModel::PatchApplyModel(QObject *parent)
    : QAbstractListModel(parent), mFormat(new ChangeSetModel(this))
{
}

void PatchApplyModel::setPatch(const PatchInfo &info, const PatchReport &report,
                               const QString &patchText, const QString &targetName,
                               const ObjectDescriber &describer, int flowUnits,
                               const QString &mapUnits)
{
    beginResetModel();
    mInfo = info;
    mStrict = report;
    mReport = report;
    mThreeWay = PatchReport{};
    mHasThreeWay = false;
    mThreeWayRefusal.clear();
    mDigest = PatchDigest::read(patchText);
    mTarget = targetName;
    mDescriber = describer;
    mMapUnits = mapUnits;
    mFormat->setDescriber(describer);
    mFormat->setFlowUnits(flowUnits);
    mFormat->setMapUnits(mapUnits);
    mAnswers.clear();
    rebuildBlocks();
    mMode = conflicts().isEmpty() ? Mode::Strict : Mode::Interactive;
    endResetModel();
    emit answersChanged();
}

void PatchApplyModel::setThreeWay(const PatchReport &report)
{
    mThreeWay = report;
    mHasThreeWay = true;
    mThreeWayRefusal.clear();
    emit answersChanged();
}

void PatchApplyModel::recheck(const PatchReport &strict, const PatchReport *threeWay)
{
    // The answers by what they answer: the new check numbers its changes afresh.
    QHash<QString, PatchResolution> kept;
    for (auto at = mAnswers.cbegin(); at != mAnswers.cend(); ++at)
        if (at.key() >= 0 && at.key() < mReport.changes.size())
            kept.insert(identityOf(mReport.changes[at.key()]), *at);
    beginResetModel();
    mStrict = strict;
    if (threeWay) {
        mThreeWay = *threeWay;
        mHasThreeWay = true;
        mThreeWayRefusal.clear();
    }
    if (mMode == Mode::ThreeWay && !mHasThreeWay)
        mMode = Mode::Interactive;
    mReport = mMode == Mode::ThreeWay ? mThreeWay : mStrict;
    mAnswers.clear();
    for (const PatchChange &c : mReport.changes) {
        if (c.status != QLatin1String("conflict"))
            continue;
        const auto at = kept.constFind(identityOf(c));
        if (at != kept.cend()) {
            PatchResolution r = *at;
            r.change = c.index;
            mAnswers.insert(c.index, r);
        }
    }
    rebuildBlocks();
    endResetModel();
    emit answersChanged();
}

QString PatchApplyModel::identityOf(const PatchChange &c)
{
    return QStringList{c.objectKind, c.objectId, c.table, c.column, c.key}.join(QLatin1Char('\n'));
}

void PatchApplyModel::setThreeWayRefused(const QString &reason)
{
    mThreeWay = PatchReport{};
    mHasThreeWay = false;
    mThreeWayRefusal = reason;
    emit answersChanged();
}

void PatchApplyModel::rebuildBlocks()
{
    mBlocks.clear();
    QHash<int, int> rowOfBlock;
    for (const PatchChange &c : mReport.changes) {
        auto at = rowOfBlock.constFind(c.block);
        if (at == rowOfBlock.cend()) {
            Block b;
            b.block = c.block;
            b.objectKind = c.objectKind;
            b.objectId = c.targetId.isEmpty() ? c.objectId : c.targetId;
            b.change = c.change;
            b.area = c.objectKind == QLatin1String("subcatchment");
            at = rowOfBlock.insert(c.block, int(mBlocks.size()));
            mBlocks.append(b);
        }
        Block &b = mBlocks[*at];
        b.changes.append(c.index);
        if (c.column == QLatin1String("geom") && c.change == QLatin1String("move")) {
            b.old = wktVertices(c.expected);
            b.now = wktVertices(c.patch);
        }
    }
    for (Block &b : mBlocks) {
        const PatchChange &first = mReport.changes[b.changes.front()];
        const PatchObject *o = mDigest.find(b.objectKind, first.objectId);
        const auto modelShape = [&] {
            return mDescriber.geometry ? mDescriber.geometry(b.objectKind, b.objectId)
                                       : QPolygonF();
        };
        if (b.change == QLatin1String("add")) {
            if (o)
                b.now = wktVertices(o->geometry);
        } else if (b.change == QLatin1String("remove")) {
            b.old = modelShape();
            if (b.old.isEmpty() && o)
                b.old = wktVertices(o->geometry);
        } else if (b.now.isEmpty()) {
            b.now = modelShape();
        }
        b.summary = summaryOf(b);
        matchOf(b);
    }
}

void PatchApplyModel::matchOf(Block &b) const
{
    const PatchChange &c = mReport.changes[b.changes.front()];
    const bool node = b.objectKind == QLatin1String("node");
    const bool link = b.objectKind == QLatin1String("link");
    // Where the patch has a node: its "# at" line, else the geometry the block carries.
    if (node) {
        QPolygonF at;
        if (const PatchObject *o = mDigest.find(b.objectKind, c.objectId)) {
            at = wktVertices(!o->at.isEmpty()            ? o->at
                             : !o->oldGeometry.isEmpty() ? o->oldGeometry
                                                         : o->geometry);
        }
        b.hasAt = !at.isEmpty();
        if (b.hasAt)
            b.at = at.front();
    }
    const auto lineTo = [&](const QString &id, MatchLine::Kind kind) {
        if (!b.hasAt || !mDescriber.position)
            return;
        if (const std::optional<QPointF> to = mDescriber.position(QStringLiteral("node"), id))
            b.lines.append({*to, kind});
    };
    const QString tolerance = distanceText(mTolerance);
    const bool far = mTolerance > 0 && c.matchDistance > mTolerance;
    if (!c.candidates.isEmpty()) {
        const int n = int(c.candidates.size());
        bool nodes = true;
        for (const MatchCandidate &m : c.candidates) {
            nodes = nodes && m.kind == QLatin1String("node");
            if (m.kind == QLatin1String("node"))
                lineTo(m.targetId, MatchLine::Candidate);
        }
        b.matched =
            nodes ? tr("%1 nodes within %2").arg(n).arg(tolerance)
                  : (n == 1 ? tr("1 link joins its ends") : tr("%1 links join its ends").arg(n));
        b.tone = MatchTone::Ambiguous;
    } else if (c.matchedBy == QLatin1String("location")) {
        b.matched = link ? tr("%1 · by its ends").arg(b.objectId)
                    : c.matchDistance >= 0
                        ? tr("%1 · %2 · by location").arg(b.objectId, distanceText(c.matchDistance))
                        : tr("%1 · by location").arg(b.objectId);
        b.tone = MatchTone::Plain;
        lineTo(b.objectId, MatchLine::Location);
    } else if (c.matchedBy == QLatin1String("map") || c.matchedBy == QLatin1String("id")) {
        const bool map = c.matchedBy == QLatin1String("map");
        const QString how = map ? tr("by ID map") : tr("by ID");
        if (far) {
            b.matched =
                tr("%1 · %2 · %3 apart").arg(b.objectId, how, distanceText(c.matchDistance));
            b.tone = MatchTone::Far;
            lineTo(b.objectId, MatchLine::Far);
        } else if (map || mTolerance > 0) {
            b.matched = tr("%1 · %2").arg(b.objectId, how);
            b.tone = MatchTone::Plain;
        }
    } else if (b.change == QLatin1String("add") && mTolerance > 0) {
        b.matched = node ? tr("New · no node within %1").arg(tolerance) : tr("New");
        b.tone = MatchTone::Plain;
    }
}

QString PatchApplyModel::distanceText(double distance) const
{
    const QString number = QString::number(distance, 'f', distance < 10 ? 1 : 0);
    return mMapUnits.isEmpty() ? number : number + QLatin1Char(' ') + mMapUnits;
}

QVector<MatchCandidate> PatchApplyModel::candidates(int change) const
{
    return change >= 0 && change < mReport.changes.size() ? mReport.changes[change].candidates
                                                          : QVector<MatchCandidate>{};
}

QVector<int> PatchApplyModel::farRows() const
{
    QVector<int> out;
    for (int row = 0; row < mBlocks.size(); ++row)
        if (mBlocks[row].tone == MatchTone::Far)
            out.append(row);
    return out;
}

QString PatchApplyModel::farText(int row) const
{
    const Block &b = mBlocks[row];
    const PatchChange &c = mReport.changes[b.changes.front()];
    const QString what = c.matchedBy == QLatin1String("map")
                             ? tr("%1 matched through the ID map to %2").arg(c.objectId, b.objectId)
                             : tr("%1 matched by its ID").arg(b.objectId);
    // The engine names no nearer object, so the card does not either.
    return tr("%1, %2 from where the patch has it. Check that %3 is the object meant, or match "
              "it to another in an ID map.")
        .arg(what, distanceText(c.matchDistance), b.objectId);
}

bool PatchApplyModel::showsMatches() const
{
    for (const Block &b : mBlocks)
        if (b.tone != MatchTone::None)
            return true;
    return false;
}

void PatchApplyModel::setMode(Mode mode)
{
    if (mode == mMode || (mode == Mode::ThreeWay && !mHasThreeWay))
        return;
    const bool otherCheck = mode == Mode::ThreeWay || mMode == Mode::ThreeWay;
    mMode = mode;
    if (!otherCheck) {
        notifyStatuses();
        return;
    }
    // The two checks number their changes apart, so the answers go with the old one.
    beginResetModel();
    mReport = mode == Mode::ThreeWay ? mThreeWay : mStrict;
    mAnswers.clear();
    rebuildBlocks();
    endResetModel();
    emit answersChanged();
}

void PatchApplyModel::setResolution(int change, int choice, const QString &value)
{
    mAnswers.insert(change, PatchResolution{change, choice, value});
    if (mMode != Mode::ThreeWay)
        mMode = Mode::Interactive;
    notifyStatuses();
}

std::optional<PatchResolution> PatchApplyModel::resolution(int change) const
{
    const auto at = mAnswers.constFind(change);
    if (at == mAnswers.cend())
        return std::nullopt;
    return *at;
}

QVector<PatchResolution> PatchApplyModel::resolutions() const
{
    QVector<PatchResolution> out;
    if (!takesAnswers())
        return out;
    for (int change : conflicts()) {
        const auto at = mAnswers.constFind(change);
        if (at == mAnswers.cend())
            continue;
        PatchResolution r = *at;
        if (r.choice == SWMM_SCN_USE_VALUE) {
            // The engine takes the value in the units the model stores.
            bool numeric = false;
            const double shown = r.value.trimmed().toDouble(&numeric);
            const PatchChange &c = mReport.changes[change];
            const double factor = mFormat->displayFactor(asChange(c, {}, {}));
            if (numeric && factor != 1.0)
                r.value = QString::number(shown / factor, 'g', 15);
            else
                r.value = r.value.trimmed();
        }
        out.append(r);
    }
    return out;
}

QVector<int> PatchApplyModel::conflicts() const
{
    QVector<int> out;
    for (const PatchChange &c : mReport.changes)
        if (c.status == QLatin1String("conflict"))
            out.append(c.index);
    return out;
}

bool PatchApplyModel::isResolved(int change) const
{
    if (mMode == Mode::Force)
        return true;
    if (!takesAnswers())
        return false;
    const auto at = mAnswers.constFind(change);
    if (at == mAnswers.cend())
        return false;
    return at->choice != SWMM_SCN_USE_VALUE || !at->value.trimmed().isEmpty();
}

bool PatchApplyModel::canTake(int change) const
{
    return mReport.changes[change].hasTarget;
}

bool PatchApplyModel::canValue(int change) const
{
    const PatchChange &c = mReport.changes[change];
    static const QStringList kNotValues = {QStringLiteral("geom"), QStringLiteral("id"),
                                           QStringLiteral("row"), QStringLiteral("rows"),
                                           QStringLiteral("sections")};
    return c.hasTarget && !c.table.isEmpty() && !kNotValues.contains(c.column);
}

PatchApplyModel::Status PatchApplyModel::status(int row) const
{
    const Block &b = mBlocks[row];
    bool conflict = false, open = false, clean = false, allAlready = true;
    for (int i : b.changes) {
        const QString &s = mReport.changes[i].status;
        if (s == QLatin1String("conflict")) {
            conflict = true;
            open = open || !isResolved(i);
        }
        clean = clean || s == QLatin1String("clean");
        allAlready = allAlready && s == QLatin1String("already");
    }
    if (conflict)
        return open ? Status::Conflict : Status::Resolved;
    if (allAlready)
        return Status::Already;
    return clean ? Status::Clean : Status::Skipped;
}

int PatchApplyModel::count(Status s) const
{
    int n = 0;
    for (int row = 0; row < mBlocks.size(); ++row)
        n += status(row) == s ? 1 : 0;
    return n;
}

int PatchApplyModel::toApply() const
{
    int n = 0;
    for (const Block &b : mBlocks) {
        bool writes = false;
        for (int i : b.changes) {
            const QString &s = mReport.changes[i].status;
            if (s == QLatin1String("clean"))
                writes = true;
            else if (s == QLatin1String("conflict") && isResolved(i))
                writes = writes || mMode == Mode::Force ||
                         mAnswers.value(i).choice != SWMM_SCN_KEEP_TARGET;
        }
        n += writes ? 1 : 0;
    }
    return n;
}

int PatchApplyModel::toSkip() const
{
    return int(mBlocks.size()) - toApply();
}

bool PatchApplyModel::canApply() const
{
    if (toApply() == 0)
        return false;
    switch (mMode) {
    case Mode::Strict:
        return conflicts().isEmpty();
    case Mode::Interactive:
    case Mode::ThreeWay:
        for (int change : conflicts())
            if (!isResolved(change))
                return false;
        return true;
    case Mode::Force:
        return true;
    }
    return false;
}

QString PatchApplyModel::footnote() const
{
    const QVector<int> open = conflicts();
    const auto applying = [this] {
        const int a = toApply();
        const int s = toSkip();
        QString text =
            a == 1 ? tr("1 change will be applied") : tr("%1 changes will be applied").arg(a);
        if (s > 0)
            text += tr(", %1 skipped").arg(s);
        return text + QLatin1Char('.');
    };
    const auto nothing = [this] {
        if (count(Status::Already) == mBlocks.size())
            return tr("Nothing to apply: %1 has every change already.")
                .arg(mTarget.isEmpty() ? tr("the working copy") : mTarget);
        return tr("Nothing to apply.");
    };
    switch (mMode) {
    case Mode::Strict:
        if (!open.isEmpty()) {
            QStringList ids;
            for (const Block &b : mBlocks)
                for (int i : b.changes)
                    if (open.contains(i) && !ids.contains(b.objectId))
                        ids.append(b.objectId);
            return ids.size() == 1
                       ? tr("Strict mode: %1 conflicts, so nothing would be written.").arg(ids[0])
                       : tr("Strict mode: %1 conflict, so nothing would be written.")
                             .arg(idList(ids));
        }
        break;
    case Mode::Interactive:
    case Mode::ThreeWay: {
        int unanswered = 0;
        for (int change : open)
            unanswered += isResolved(change) ? 0 : 1;
        if (unanswered == 1)
            return tr("Resolve 1 conflict to continue.");
        if (unanswered > 1)
            return tr("Resolve %1 conflicts to continue.").arg(unanswered);
        if (!open.isEmpty())
            return toApply() == 0 ? nothing() : tr("All conflicts resolved. ") + applying();
        break;
    }
    case Mode::Force:
        if (open.size() == 1) {
            const int change = open.front();
            const QString id = mBlocks[rowOfChange(change)].objectId;
            const QString value = patchText(change);
            if (value.isEmpty())
                return tr("%1 will take the patch's version; the report lists the overwrite.")
                    .arg(id);
            const QString units = unitsOf(change);
            return tr("%1 will take the patch value (%2); the report lists the overwrite.")
                .arg(id, units.isEmpty() ? value : value + QLatin1Char(' ') + units);
        }
        if (!open.isEmpty())
            return tr("%1 conflicts will take the patch's values; the report lists what was "
                      "overwritten.")
                .arg(open.size());
        break;
    }
    return toApply() == 0 ? nothing() : applying();
}

bool PatchApplyModel::warns() const
{
    return mMode == Mode::Strict && !conflicts().isEmpty();
}

Change PatchApplyModel::asChange(const PatchChange &c, const QString &oldValue,
                                 const QString &newValue) const
{
    Change out;
    out.objectKind = c.objectKind;
    out.objectId = c.targetId.isEmpty() ? c.objectId : c.targetId;
    out.change = changeOf(c);
    out.table = c.table;
    out.column = c.column;
    out.oldValue = oldValue;
    out.newValue = newValue;
    out.hasExtent = c.hasExtent;
    out.extent = c.extent;
    // As the engine's compare: only cross-section sizes are stored in display units.
    out.displayUnits =
        c.table == QLatin1String("links") && c.column.startsWith(QLatin1String("xsect_geom"));
    return out;
}

QString PatchApplyModel::fieldOf(int change) const
{
    const PatchChange &c = mReport.changes[change];
    QString label;
    if (c.column == QLatin1String("geom"))
        label = c.objectKind == QLatin1String("node") ? tr("Position (x, y)") : tr("Geometry");
    else if (c.column == QLatin1String("row") || c.column == QLatin1String("rows"))
        label = tr("Rows of %1").arg(humanized(c.table));
    else if (c.column == QLatin1String("sections"))
        label = tr("Section text");
    else
        label = mFormat->fieldLabel(asChange(c, {}, {}));
    if (!c.key.isEmpty() && c.column != QLatin1String("rows"))
        label += QStringLiteral(" (%1)").arg(c.key);
    return label;
}

namespace
{

QString valueText(const ChangeSetModel &format, const Change &c, const QString &stored)
{
    if (stored.isEmpty())
        return {};
    if (c.column == QLatin1String("geom")) {
        const QPolygonF v = wktVertices(stored);
        if (v.size() == 1)
            return QStringLiteral("%1, %2").arg(v[0].x(), 0, 'f', 1).arg(v[0].y(), 0, 'f', 1);
        if (!v.isEmpty())
            return PatchApplyModel::tr("%1 vertices").arg(v.size());
        return stored;
    }
    bool numeric = false;
    const double v = stored.toDouble(&numeric);
    const double factor = format.displayFactor(c);
    if (!numeric || factor == 1.0)
        return stored;
    return QString::number(v * factor, 'g', 10);
}

} // namespace

QString PatchApplyModel::expectedText(int change) const
{
    const PatchChange &c = mReport.changes[change];
    return valueText(*mFormat, asChange(c, {}, {}), c.hasExpected ? c.expected : QString());
}

QString PatchApplyModel::targetText(int change) const
{
    const PatchChange &c = mReport.changes[change];
    return valueText(*mFormat, asChange(c, {}, {}), c.hasTarget ? c.target : QString());
}

QString PatchApplyModel::patchText(int change) const
{
    const PatchChange &c = mReport.changes[change];
    if (c.table.isEmpty())
        return {}; // A whole object: "add" or "remove".
    return valueText(*mFormat, asChange(c, {}, {}), c.hasPatch ? c.patch : QString());
}

QString PatchApplyModel::unitsOf(int change) const
{
    const PatchChange &c = mReport.changes[change];
    if (c.column == QLatin1String("geom"))
        return c.objectKind == QLatin1String("node") ? mMapUnits : QString();
    return mFormat->unitsOf(asChange(c, {}, {}));
}

int PatchApplyModel::rowOf(const QString &kind, const QString &id) const
{
    for (int row = 0; row < mBlocks.size(); ++row)
        if (mBlocks[row].objectKind == kind && mBlocks[row].objectId == id)
            return row;
    return -1;
}

int PatchApplyModel::rowOfChange(int change) const
{
    for (int row = 0; row < mBlocks.size(); ++row)
        if (mBlocks[row].changes.contains(change))
            return row;
    return -1;
}

QString PatchApplyModel::summaryOf(const Block &b) const
{
    const PatchChange &first = mReport.changes[b.changes.front()];
    const QString where = mTarget.isEmpty() ? tr("the working copy") : mTarget;
    // "conduit J9 to J4", from the patch's rows (an added object is not in the model yet).
    const auto described = [&](bool withSize) {
        const PatchObject *o = mDigest.find(b.objectKind, first.objectId);
        QString type;
        if (o) {
            type = o->value(QStringLiteral("links"), QStringLiteral("link_type")) +
                   o->value(QStringLiteral("nodes"), QStringLiteral("node_type"));
            type = type == QLatin1String("STORAGE") ? tr("storage unit") : humanized(type);
        }
        if (type.isEmpty() && mDescriber.typeName)
            type = mDescriber.typeName(b.objectKind, b.objectId).toLower();
        if (type.isEmpty())
            type = humanized(b.objectKind);
        QString text = type;
        if (o) {
            const QString from = o->value(QStringLiteral("links"), QStringLiteral("from_node"));
            const QString to = o->value(QStringLiteral("links"), QStringLiteral("to_node"));
            if (!from.isEmpty() && !to.isEmpty())
                text += QLatin1Char(' ') + tr("%1 to %2").arg(from, to);
            const QString size = o->value(QStringLiteral("links"), QStringLiteral("xsect_geom1"));
            // Cross-section sizes are in the patch's display units.
            if (withSize && !size.isEmpty())
                text += QStringLiteral(", %1 %2").arg(size, mInfo.units == QLatin1String("SI")
                                                                ? QStringLiteral("m")
                                                                : QStringLiteral("ft"));
        }
        return text;
    };

    QString text;
    if (b.change == QLatin1String("add")) {
        text = tr("Add %1").arg(described(true));
    } else if (b.change == QLatin1String("remove")) {
        text = tr("Remove %1").arg(described(false));
    } else if (b.change == QLatin1String("move")) {
        if (b.old.isEmpty() || b.now.isEmpty() || b.objectKind != QLatin1String("node")) {
            text = tr("Change geometry");
        } else {
            const double d = QLineF(b.old.front(), b.now.front()).length();
            const QString shown =
                d >= 10.0 ? QString::number(qRound(d)) : QString::number(d, 'f', 1);
            text = mMapUnits.isEmpty() ? tr("Move %1").arg(shown)
                                       : tr("Move %1 %2").arg(shown, mMapUnits);
        }
    } else if (b.change == QLatin1String("rename")) {
        text = tr("Rename %1 to %2").arg(first.objectId, b.objectId);
    } else if (b.change == QLatin1String("replace")) {
        text = tr("Replace %1").arg(humanized(b.objectKind));
    }
    // Values: "Diameter 2.5 to 3.0 ft; roughness 0.013 to 0.012".
    QStringList values;
    for (int i : b.changes) {
        const PatchChange &c = mReport.changes[i];
        if (c.table.isEmpty() || c.column == QLatin1String("id") ||
            (c.column == QLatin1String("geom") && b.change == QLatin1String("move")))
            continue;
        QString field = fieldOf(i);
        if (!values.isEmpty() || !text.isEmpty())
            field = inSentence(field);
        const QString from = expectedText(i);
        const QString to = patchText(i);
        if (c.column == QLatin1String("geom") || to.isEmpty() || to.contains(QLatin1Char('\n')) ||
            to.size() > 24) {
            values.append(field);
            continue;
        }
        const QString units = unitsOf(i);
        QString piece =
            from.isEmpty() ? tr("%1 %2").arg(field, to) : tr("%1 %2 to %3").arg(field, from, to);
        if (!units.isEmpty())
            piece += QLatin1Char(' ') + units;
        values.append(piece);
    }
    if (!values.isEmpty())
        text = text.isEmpty() ? values.join(QStringLiteral("; "))
                              : text + QStringLiteral("; ") + values.join(QStringLiteral("; "));

    bool allAlready = true, anySkip = false;
    QString reason;
    for (int i : b.changes) {
        const PatchChange &c = mReport.changes[i];
        allAlready = allAlready && c.status == QLatin1String("already");
        if (c.status == QLatin1String("skip") && !anySkip) {
            anySkip = true;
            reason = c.reason;
        }
    }
    if (allAlready) {
        QString has;
        if (b.change == QLatin1String("move"))
            has = b.objectKind == QLatin1String("node")
                      ? tr("%1 already has this position").arg(where)
                      : tr("%1 already has this geometry").arg(where);
        else if (b.change == QLatin1String("add"))
            has = tr("%1 already has it").arg(where);
        else if (b.change == QLatin1String("remove"))
            has = tr("%1 no longer has it").arg(where);
        else
            has = b.changes.size() == 1 ? tr("%1 already has this value").arg(where)
                                        : tr("%1 already has these values").arg(where);
        text += QStringLiteral("; ") + has;
    } else if (anySkip && !reason.isEmpty()) {
        text += QStringLiteral("; ") + tr("skipped: %1").arg(reason);
    }
    return text;
}

QString PatchApplyModel::statusText(Status s) const
{
    switch (s) {
    case Status::Clean:
        return tr("Clean");
    case Status::Already:
    case Status::Skipped:
        return tr("Skip");
    case Status::Conflict:
        return tr("Conflict");
    case Status::Resolved:
        return tr("Resolved");
    }
    return {};
}

void PatchApplyModel::notifyStatuses()
{
    if (!mBlocks.isEmpty())
        emit dataChanged(index(0), index(int(mBlocks.size()) - 1),
                         {StatusRole, StatusTextRole, Qt::AccessibleTextRole});
    emit answersChanged();
}

QString PatchApplyModel::toMarkdown() const
{
    static const char *const modes[] = {"Strict", "Interactive", "Three-way", "Force"};
    QString md;
    md += tr("# Patch check: %1\n\n").arg(mInfo.title.isEmpty() ? mInfo.patchId : mInfo.title);
    md += tr("- Patch: %1 (%2)\n")
              .arg(mInfo.patchId, mInfo.verified ? tr("verified") : tr("not verified"));
    if (!mInfo.author.isEmpty())
        md += tr("- Author: %1\n").arg(mInfo.author);
    md += tr("- From: %1, %2 to %3\n")
              .arg(mInfo.source, mInfo.fromRevision.left(12),
                   mInfo.toRevision.isEmpty() ? tr("working copy") : mInfo.toRevision.left(12));
    md += tr("- Applied to: %1\n").arg(mTarget.isEmpty() ? tr("the working copy") : mTarget);
    md += tr("- Mode: %1\n").arg(QString::fromLatin1(modes[int(mMode)]));
    md += tr("- Outcome: %1\n\n").arg(footnote());
    for (const QString &w : mReport.warnings)
        md += tr("> Warning: %1\n").arg(w);
    if (!mReport.warnings.isEmpty())
        md += QLatin1Char('\n');

    // Matched, when the check matched objects other than by their IDs (screen 18).
    const bool matched = showsMatches();
    md += matched ? tr("| Object | Kind | Change | Matched | Status |\n|---|---|---|---|---|\n")
                  : tr("| Object | Kind | Change | Status |\n|---|---|---|---|\n");
    for (int row = 0; row < mBlocks.size(); ++row) {
        const Block &b = mBlocks[row];
        md += matched ? QStringLiteral("| %1 | %2 | %3 | %4 | %5 |\n")
                            .arg(markdownField(b.objectId), markdownField(b.objectKind),
                                 markdownField(b.summary), markdownField(b.matched),
                                 statusText(status(row)))
                      : QStringLiteral("| %1 | %2 | %3 | %4 |\n")
                            .arg(markdownField(b.objectId), markdownField(b.objectKind),
                                 markdownField(b.summary), statusText(status(row)));
    }
    const QVector<int> open = conflicts();
    if (!open.isEmpty()) {
        const QString where = mTarget.isEmpty() ? tr("Working copy") : mTarget;
        md += tr("\n## Conflicts\n\n| Object | Field | Patch expects | %1 has | Patch sets | "
                 "Answer |\n|---|---|---|---|---|---|\n")
                  .arg(markdownField(where));
        for (int change : open) {
            QString answer = tr("None");
            if (mMode == Mode::Force) {
                answer = tr("Take the patch's value");
            } else if (takesAnswers() && isResolved(change)) {
                const PatchResolution &r = mAnswers[change];
                answer = r.choice == SWMM_SCN_KEEP_TARGET  ? tr("Keep %1's value").arg(where)
                         : r.choice == SWMM_SCN_TAKE_PATCH ? tr("Take the patch's value")
                                                           : tr("Use %1").arg(r.value);
            }
            const QString units = unitsOf(change);
            const auto withUnits = [&](const QString &v) {
                return v.isEmpty() || units.isEmpty() ? v : v + QLatin1Char(' ') + units;
            };
            md += QStringLiteral("| %1 | %2 | %3 | %4 | %5 | %6 |\n")
                      .arg(markdownField(mBlocks[rowOfChange(change)].objectId),
                           markdownField(fieldOf(change)),
                           markdownField(withUnits(expectedText(change))),
                           markdownField(withUnits(targetText(change))),
                           markdownField(withUnits(patchText(change))), markdownField(answer));
        }
    }
    return md;
}

int PatchApplyModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(mBlocks.size());
}

QVariant PatchApplyModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= mBlocks.size())
        return {};
    const Block &b = mBlocks[index.row()];
    switch (role) {
    case Qt::DisplayRole:
    case ObjectIdRole:
        return b.objectId;
    case ObjectKindRole:
        return b.objectKind;
    case SummaryRole:
    case Qt::ToolTipRole: // the row may cut it short
        return b.summary;
    case StatusRole:
        return int(status(index.row()));
    case StatusTextRole:
        return statusText(status(index.row()));
    case Qt::AccessibleTextRole:
        return b.matched.isEmpty()
                   ? tr("%1: %2, %3").arg(b.objectId, b.summary, statusText(status(index.row())))
                   : tr("%1: %2, matched %3, %4")
                         .arg(b.objectId, b.summary, b.matched, statusText(status(index.row())));
    case MatchedRole:
        return b.matched;
    case MatchToneRole:
        return int(b.tone);
    case ConflictRole:
        for (int i : b.changes)
            if (mReport.changes[i].status == QLatin1String("conflict"))
                return true;
        return false;
    default:
        break;
    }
    return {};
}

} // namespace openswmmvis::history
