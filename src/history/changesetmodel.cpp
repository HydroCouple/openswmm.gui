/**
 * @file      changesetmodel.cpp
 * @brief     The current compare as a table: one row per change, filtered by change kind.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/changesetmodel.h"

#include "layers/roofdelivery.h"
#include "core/swmmunits.h"
#include "core/unitsystem.h"

#include <QHash>
#include <QSet>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <utility>

namespace openswmmvis::history
{

namespace units = openswmmvis::core::units;

ChangeKind changeKindOf(const Change &c)
{
    if (c.change == QLatin1String("added"))
        return ChangeKind::Added;
    if (c.change == QLatin1String("removed"))
        return ChangeKind::Removed;
    if (c.change == QLatin1String("moved"))
        return ChangeKind::Moved;
    return ChangeKind::Modified; // modified and renamed
}

QString changeKindName(ChangeKind kind)
{
    switch (kind) {
    case ChangeKind::Added:
        return ChangeSetModel::tr("Added");
    case ChangeKind::Removed:
        return ChangeSetModel::tr("Removed");
    case ChangeKind::Modified:
        return ChangeSetModel::tr("Modified");
    case ChangeKind::Moved:
        return ChangeSetModel::tr("Moved");
    }
    return {};
}

namespace
{

const QString kDash = QStringLiteral("—");

struct FieldSpec {
    const char *table;
    const char *column;
    const char *label;
    int quantity; // ChangeSetModel::Quantity
};

// Quantity: 0 none, 1 length, 2 land area, 3 area, 4 flow.
const FieldSpec kFields[] = {
    {"nodes", "invert_elev", QT_TRANSLATE_NOOP("ChangeSetModel", "Invert elevation"), 1},
    {"nodes", "max_depth", QT_TRANSLATE_NOOP("ChangeSetModel", "Maximum depth"), 1},
    {"nodes", "init_depth", QT_TRANSLATE_NOOP("ChangeSetModel", "Initial depth"), 1},
    {"nodes", "surcharge_depth", QT_TRANSLATE_NOOP("ChangeSetModel", "Surcharge depth"), 1},
    {"nodes", "ponded_area", QT_TRANSLATE_NOOP("ChangeSetModel", "Ponded area"), 3},
    {"nodes", "node_type", QT_TRANSLATE_NOOP("ChangeSetModel", "Type"), 0},
    {"links", "link_type", QT_TRANSLATE_NOOP("ChangeSetModel", "Type"), 0},
    {"links", "from_node", QT_TRANSLATE_NOOP("ChangeSetModel", "Inlet node"), 0},
    {"links", "to_node", QT_TRANSLATE_NOOP("ChangeSetModel", "Outlet node"), 0},
    {"links", "offset1", QT_TRANSLATE_NOOP("ChangeSetModel", "Inlet offset"), 1},
    {"links", "offset2", QT_TRANSLATE_NOOP("ChangeSetModel", "Outlet offset"), 1},
    {"links", "q0", QT_TRANSLATE_NOOP("ChangeSetModel", "Initial flow"), 4},
    {"links", "q_limit", QT_TRANSLATE_NOOP("ChangeSetModel", "Maximum flow"), 4},
    {"links", "xsect_shape", QT_TRANSLATE_NOOP("ChangeSetModel", "Shape"), 0},
    {"conduits", "roughness", QT_TRANSLATE_NOOP("ChangeSetModel", "Roughness"), 0},
    {"conduits", "length", QT_TRANSLATE_NOOP("ChangeSetModel", "Length"), 1},
    {"conduits", "xsect_barrels", QT_TRANSLATE_NOOP("ChangeSetModel", "Barrels"), 0},
    {"conduits", "loss_inlet", QT_TRANSLATE_NOOP("ChangeSetModel", "Entry loss"), 0},
    {"conduits", "loss_outlet", QT_TRANSLATE_NOOP("ChangeSetModel", "Exit loss"), 0},
    {"conduits", "loss_avg", QT_TRANSLATE_NOOP("ChangeSetModel", "Average loss"), 0},
    {"subcatchments", "area", QT_TRANSLATE_NOOP("ChangeSetModel", "Area"), 2},
    {"subcatchments", "width", QT_TRANSLATE_NOOP("ChangeSetModel", "Width"), 1},
    {"subcatchments", "slope", QT_TRANSLATE_NOOP("ChangeSetModel", "Slope"), 0},
    {"subcatchments", "outlet_node", QT_TRANSLATE_NOOP("ChangeSetModel", "Outlet"), 0},
    {"subcatchments", "rain_gage", QT_TRANSLATE_NOOP("ChangeSetModel", "Rain gage"), 0},
    {"outfalls", "outfall_type", QT_TRANSLATE_NOOP("ChangeSetModel", "Outfall type"), 0},
};

const FieldSpec *fieldSpec(const Change &c)
{
    for (const FieldSpec &f : kFields)
        if (c.table == QLatin1String(f.table) && c.column == QLatin1String(f.column))
            return &f;
    return nullptr;
}

bool roundShape(const QString &shape)
{
    return shape == QLatin1String("CIRCULAR") || shape == QLatin1String("FORCE_MAIN") ||
           shape == QLatin1String("FILLED_CIRCULAR");
}

QString humanized(QString column)
{
    column.replace(QLatin1Char('_'), QLatin1Char(' '));
    if (!column.isEmpty() && column.front().isLetter())
        column[0] = column[0].toUpper();
    return column;
}

QString markdownField(QString s)
{
    s.replace(QLatin1Char('|'), QLatin1String("\\|"));
    s.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return s;
}

QString point(const QPointF &p)
{
    return QStringLiteral("%1, %2").arg(p.x(), 0, 'f', 1).arg(p.y(), 0, 'f', 1);
}

bool isNode(const Change &c)
{
    return c.objectKind == QLatin1String("node");
}

/// A section's text change is a unified diff: count its added and removed lines.
QString diffSummary(const QString &diff)
{
    int added = 0, removed = 0;
    for (const QStringView line : QStringView(diff).split(QLatin1Char('\n'))) {
        if (line.startsWith(QLatin1String("+++")) || line.startsWith(QLatin1String("---")))
            continue;
        if (line.startsWith(QLatin1Char('+')))
            ++added;
        else if (line.startsWith(QLatin1Char('-')))
            ++removed;
    }
    const QString a = added == 1 ? ChangeSetModel::tr("1 line added")
                                 : ChangeSetModel::tr("%1 lines added").arg(added);
    const QString r = removed == 1 ? ChangeSetModel::tr("1 line removed")
                                   : ChangeSetModel::tr("%1 lines removed").arg(removed);
    if (added && removed)
        return ChangeSetModel::tr("%1, %2").arg(a, r);
    if (added)
        return a;
    if (removed)
        return r;
    return ChangeSetModel::tr("Edited");
}

/// The 16-point compass direction of @p d, with y pointing north ("east-northeast").
QString compassDirection(const QPointF &d)
{
    static const char *const kNames[16] = {
        QT_TRANSLATE_NOOP("ChangeSetModel", "north"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "north-northeast"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "northeast"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "east-northeast"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "east"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "east-southeast"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "southeast"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "south-southeast"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "south"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "south-southwest"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "southwest"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "west-southwest"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "west"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "west-northwest"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "northwest"),
        QT_TRANSLATE_NOOP("ChangeSetModel", "north-northwest"),
    };
    const double bearing = qRadiansToDegrees(std::atan2(d.x(), d.y())); // clockwise from north
    const int sector = int(std::lround((bearing < 0 ? bearing + 360.0 : bearing) / 22.5)) % 16;
    return ChangeSetModel::tr(kNames[sector]);
}

} // namespace

QString csvField(const QString &s)
{
    if (!s.contains(QLatin1Char(',')) && !s.contains(QLatin1Char('"')) &&
        !s.contains(QLatin1Char('\n')))
        return s;
    QString q = s;
    q.replace(QLatin1Char('"'), QLatin1String("\"\""));
    return QLatin1Char('"') + q + QLatin1Char('"');
}

ChangeSetModel::ChangeSetModel(QObject *parent) : QAbstractTableModel(parent) {}

void ChangeSetModel::setChanges(const QVector<Change> &changes, const QString &baseLabel,
                                const QString &targetLabel, const QString &patch)
{
    beginResetModel();
    mPatch = PatchDigest::read(patch);
    mAll = changes;
    // Added, removed, modified, moved; the engine's order within each.
    std::stable_sort(mAll.begin(), mAll.end(), [](const Change &a, const Change &b) {
        return int(changeKindOf(a)) < int(changeKindOf(b));
    });
    mBaseLabel = baseLabel;
    mTargetLabel = targetLabel;
    rebuildRows();
    endResetModel();
    emit headerDataChanged(Qt::Horizontal, BaseColumn, TargetColumn);
    emit filtersChanged();
}

void ChangeSetModel::setDescriber(const ObjectDescriber &describer)
{
    beginResetModel();
    mDescriber = describer;
    endResetModel();
}

void ChangeSetModel::setFlowUnits(int flowUnits)
{
    beginResetModel();
    mFlowUnits = std::clamp(flowUnits, 0, 5);
    endResetModel();
}

void ChangeSetModel::setMapUnits(const QString &units)
{
    beginResetModel();
    mMapUnits = units;
    endResetModel();
}

void ChangeSetModel::rebuildRows()
{
    mRows.clear();
    for (const Change &c : std::as_const(mAll))
        if (mVisible[int(changeKindOf(c))])
            mRows.push_back(c);
}

void ChangeSetModel::setKindVisible(ChangeKind kind, bool visible)
{
    if (mVisible[int(kind)] == visible)
        return;
    beginResetModel();
    mVisible[int(kind)] = visible;
    rebuildRows();
    endResetModel();
    emit filtersChanged();
}

int ChangeSetModel::objectCount(ChangeKind kind) const
{
    QSet<QString> objects;
    for (const Change &c : mAll)
        if (changeKindOf(c) == kind)
            objects.insert(c.objectKind + QLatin1Char('\n') + c.objectId);
    return int(objects.size());
}

QVector<Change> ChangeSetModel::changesOf(const QString &kind, const QString &id) const
{
    QVector<Change> out;
    for (const Change &c : mAll)
        if (c.objectKind == kind && c.objectId == id)
            out.push_back(c);
    return out;
}

void ChangeSetModel::setSelectedObject(const QString &kind, const QString &id)
{
    if (kind == mSelectedKind && id == mSelectedId)
        return;
    mSelectedKind = kind;
    mSelectedId = id;
    if (!mRows.isEmpty())
        emit dataChanged(index(0, 0), index(int(mRows.size()) - 1, ColumnCount - 1),
                         {SelectedRole, Qt::BackgroundRole});
    emit selectedObjectChanged(kind, id);
}

ChangeSetModel::Quantity ChangeSetModel::quantityOf(const Change &c) const
{
    if (c.table == QLatin1String("links") && c.column.startsWith(QLatin1String("xsect_geom"))) {
        // geom1 is always a length; geom2 too, except a force main's roughness.
        const QString shape = mDescriber.linkShape ? mDescriber.linkShape(c.objectId) : QString();
        if (c.column == QLatin1String("xsect_geom1"))
            return Quantity::Length;
        if (c.column == QLatin1String("xsect_geom2") && shape != QLatin1String("FORCE_MAIN"))
            return Quantity::Length;
        return Quantity::None;
    }
    const FieldSpec *f = fieldSpec(c);
    return f ? Quantity(f->quantity) : Quantity::None;
}

QString ChangeSetModel::fieldLabel(const Change &c) const
{
    switch (changeKindOf(c)) {
    case ChangeKind::Added:
        return tr("New object");
    case ChangeKind::Removed:
        return tr("Whole object");
    case ChangeKind::Moved:
        return isNode(c) ? tr("Position (x, y)") : tr("Geometry");
    case ChangeKind::Modified:
        break;
    }
    if (c.change == QLatin1String("renamed"))
        return tr("ID");
    if (c.table == QLatin1String("options"))
        return c.objectId;
    if (c.table == QLatin1String("links") && c.column.startsWith(QLatin1String("xsect_geom"))) {
        const QString shape = mDescriber.linkShape ? mDescriber.linkShape(c.objectId) : QString();
        if (c.column == QLatin1String("xsect_geom1"))
            return roundShape(shape) ? tr("Diameter") : tr("Depth");
        if (c.column == QLatin1String("xsect_geom2"))
            return shape == QLatin1String("FORCE_MAIN") ? tr("Roughness coefficient") : tr("Width");
        return tr("Cross-section parameter %1").arg(c.column.right(1));
    }
    if (const FieldSpec *f = fieldSpec(c))
        return tr(f->label);
    return humanized(c.column);
}

QString ChangeSetModel::unitsOf(const Change &c) const
{
    if (changeKindOf(c) == ChangeKind::Moved)
        return isNode(c) ? mMapUnits : QString();
    UnitSystem units;
    units.setFlowUnits(swmm_FlowUnitsProperty(mFlowUnits));
    switch (quantityOf(c)) {
    case Quantity::Length:
        return units.lengthLabel();
    case Quantity::LandArea:
        return units.areaLabel();
    case Quantity::Area:
        return units.surfaceAreaLabel();
    case Quantity::Flow:
        return units.flowUnitLabel();
    case Quantity::None:
        break;
    }
    return {};
}

double ChangeSetModel::displayFactor(const Change &c) const
{
    const bool si = mFlowUnits >= 3;
    switch (quantityOf(c)) {
    case Quantity::Length:
        // Cross-section sizes are stored in display units already.
        return (c.displayUnits || !si) ? 1.0 : units::kFtToM;
    case Quantity::LandArea:
        return si ? units::kUcfLandArea[1] : units::kUcfLandArea[0];
    case Quantity::Area:
        return si ? units::kFtToM * units::kFtToM : 1.0;
    case Quantity::Flow:
        return units::kQcf[mFlowUnits];
    case Quantity::None:
        break;
    }
    return 1.0;
}

QString ChangeSetModel::displayValue(const Change &c, const QString &stored) const
{
    if (stored.isEmpty())
        return kDash;
    if (stored == QLatin1String("*") && c.column == QLatin1String("outlet_node"))
        return openswmmvis::roof::cellsLabel();
    bool numeric = false;
    const double v = stored.toDouble(&numeric);
    if (!numeric)
        return stored;
    const double factor = displayFactor(c);
    if (factor == 1.0)
        return stored;
    return QString::number(v * factor, 'g', 10);
}

std::optional<QPointF> ChangeSetModel::oldPosition(const Change &c) const
{
    if (!c.hasExtent || !mDescriber.position)
        return std::nullopt;
    const std::optional<QPointF> now = mDescriber.position(c.objectKind, c.objectId);
    if (!now)
        return std::nullopt;
    // The extent spans both positions; the old one is the corner the object is not at.
    const QRectF &e = c.extent;
    const auto other = [](double at, double lo, double hi) {
        return std::abs(at - lo) <= std::abs(at - hi) ? hi : lo;
    };
    return QPointF(other(now->x(), e.left(), e.right()), other(now->y(), e.top(), e.bottom()));
}

QString ChangeSetModel::kindText(const Change &c) const
{
    if (mDescriber.typeName) {
        const QString t = mDescriber.typeName(c.objectKind, c.objectId);
        if (!t.isEmpty())
            return t;
    }
    // An object the open model does not hold: its type as the patch's row names it.
    if (const PatchObject *o = mPatch.find(c.objectKind, c.objectId)) {
        const QString type = o->value(QStringLiteral("links"), QStringLiteral("link_type")) +
                             o->value(QStringLiteral("nodes"), QStringLiteral("node_type"));
        if (type == QLatin1String("STORAGE"))
            return tr("Storage unit");
        if (!type.isEmpty())
            return humanized(type.toLower()); // "Conduit", "Junction"
    }
    return humanized(c.objectKind);
}

QStringList ChangeSetModel::notesOf(const QString &kind, const QString &id) const
{
    const PatchObject *o = mPatch.find(kind, id);
    return o ? o->notes : QStringList();
}

QString ChangeSetModel::removedSummary(const Change &c) const
{
    if (mDescriber.removedSummary) {
        const QString s = mDescriber.removedSummary(c);
        if (!s.isEmpty())
            return s;
    }
    const PatchObject *o = mPatch.find(c.objectKind, c.objectId);
    if (!o || c.objectKind != QLatin1String("link"))
        return {};
    const QString links = QStringLiteral("links");
    const QString from = o->value(links, QStringLiteral("from_node"));
    const QString to = o->value(links, QStringLiteral("to_node"));
    if (from.isEmpty() || to.isEmpty())
        return {};
    const QString ends = tr("%1 to %2").arg(from, to);
    const QString shape = o->value(links, QStringLiteral("xsect_shape"));
    bool ok = false;
    const double size = o->value(links, QStringLiteral("xsect_geom1")).toDouble(&ok);
    if (o->value(links, QStringLiteral("link_type")) != QLatin1String("CONDUIT") ||
        shape.isEmpty() || !ok)
        return ends;
    // As the working copy's describer words it; these shapes' first value is not a size.
    const QString name = shape.toLower().replace(QLatin1Char('_'), QLatin1Char(' '));
    if (shape == QLatin1String("IRREGULAR") || shape == QLatin1String("STREET") ||
        shape == QLatin1String("POLYGON"))
        return tr("%1, %2").arg(ends, name);
    UnitSystem units;
    units.setFlowUnits(swmm_FlowUnitsProperty(mFlowUnits));
    return tr("%1, %2 %3 %4").arg(ends, QString::number(size, 'g', 6), units.lengthLabel(), name);
}

QVector<ObjectChange> ChangeSetModel::objectChanges() const
{
    QVector<ObjectChange> out;
    QHash<QString, qsizetype> at; // object key -> index in out
    QVector<QStringList> fields;  // field labels of each modified object
    QVector<Change> shown;        // the change that gave each object its kind
    for (const Change &c : mAll) {
        const QString key = c.objectKind + QLatin1Char('\n') + c.objectId;
        auto found = at.constFind(key);
        if (found == at.constEnd()) {
            found = at.insert(key, out.size());
            out.push_back({changeKindOf(c), c.objectKind, c.objectId, {}});
            fields.push_back({});
            shown.push_back(c);
        }
        ObjectChange &o = out[*found];
        const ChangeKind kind = changeKindOf(c);
        // An object that was added or removed is listed as that; one both modified and moved (a
        // conduit whose end node moved) as modified, its geometry among its fields.
        const auto rank = [](ChangeKind k) {
            return k == ChangeKind::Moved ? 0 : k == ChangeKind::Modified ? 1 : 2;
        };
        if (rank(kind) > rank(o.kind)) {
            o.kind = kind;
            shown[*found] = c;
        }
        if (kind == ChangeKind::Modified || kind == ChangeKind::Moved) {
            const QString label = fieldLabel(c);
            if (!fields[*found].contains(label))
                fields[*found] << label;
        }
    }
    for (qsizetype i = 0; i < out.size(); ++i) {
        ObjectChange &o = out[i];
        const Change &first = shown[i];
        // The describer's summary reads "J9 to J4, 1.5 ft circular": the list keeps the ends.
        const auto withEnds = [this, &first](const QString &summary) {
            const QString ends = summary.section(QStringLiteral(", "), 0, 0);
            return ends.isEmpty() ? kindText(first) : tr("%1, %2").arg(kindText(first), ends);
        };
        switch (o.kind) {
        case ChangeKind::Added:
            o.summary = withEnds(mDescriber.summary ? mDescriber.summary(o.objectKind, o.objectId)
                                                    : QString());
            break;
        case ChangeKind::Removed:
            o.summary = withEnds(removedSummary(first));
            break;
        case ChangeKind::Moved: {
            const std::optional<QPointF> old = oldPosition(first);
            const std::optional<QPointF> now =
                mDescriber.position ? mDescriber.position(o.objectKind, o.objectId) : std::nullopt;
            if (!old || !now) {
                o.summary = fieldLabel(first);
                break;
            }
            const QPointF d = *now - *old;
            const double distance = std::hypot(d.x(), d.y());
            const QString amount = QString::number(distance, 'f', distance < 10.0 ? 1 : 0);
            o.summary = mMapUnits.isEmpty()
                            ? tr("%1 %2").arg(amount, compassDirection(d))
                            : tr("%1 %2 %3").arg(amount, mMapUnits, compassDirection(d));
            break;
        }
        case ChangeKind::Modified: {
            QStringList labels = fields[i];
            for (qsizetype j = 1; j < labels.size(); ++j)
                if (labels[j].size() > 1 && labels[j].at(1).isLower())
                    labels[j][0] = labels[j][0].toLower(); // keep "ID", "CRS" as they are
            o.summary = labels.join(QStringLiteral(", "));
            break;
        }
        }
    }
    return out;
}

QString ChangeSetModel::baseText(const Change &c) const
{
    switch (changeKindOf(c)) {
    case ChangeKind::Added:
        return kDash;
    case ChangeKind::Removed: {
        const QString s = removedSummary(c);
        return s.isEmpty() ? kDash : s;
    }
    case ChangeKind::Moved: {
        const std::optional<QPointF> old = oldPosition(c);
        return old ? point(*old) : kDash;
    }
    case ChangeKind::Modified:
        break;
    }
    if (c.change == QLatin1String("renamed"))
        return c.renamedFrom;
    if (c.column == QLatin1String("text"))
        return kDash;
    return displayValue(c, c.oldValue);
}

QString ChangeSetModel::targetText(const Change &c) const
{
    switch (changeKindOf(c)) {
    case ChangeKind::Added: {
        const QString s =
            mDescriber.summary ? mDescriber.summary(c.objectKind, c.objectId) : QString();
        return s.isEmpty() ? kDash : s;
    }
    case ChangeKind::Removed:
        return kDash;
    case ChangeKind::Moved: {
        const std::optional<QPointF> now =
            mDescriber.position ? mDescriber.position(c.objectKind, c.objectId) : std::nullopt;
        return now ? point(*now) : kDash;
    }
    case ChangeKind::Modified:
        break;
    }
    if (c.change == QLatin1String("renamed"))
        return c.objectId;
    if (c.column == QLatin1String("text"))
        return diffSummary(c.newValue);
    return displayValue(c, c.newValue);
}

int ChangeSetModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(mRows.size());
}

int ChangeSetModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant ChangeSetModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= mRows.size())
        return {};
    const Change &c = mRows[index.row()];
    switch (role) {
    case Qt::DisplayRole:
        switch (index.column()) {
        case ChangeColumn:
            return changeKindName(changeKindOf(c));
        case ObjectColumn:
            return c.objectId;
        case KindColumn:
            return kindText(c);
        case FieldColumn:
            return fieldLabel(c);
        case BaseColumn:
            return baseText(c);
        case TargetColumn:
            return targetText(c);
        case UnitsColumn:
            return unitsOf(c);
        }
        return {};
    case ChangeKindRole:
        return int(changeKindOf(c));
    case ObjectKindRole:
        return c.objectKind;
    case ObjectIdRole:
        return c.objectId;
    case HasExtentRole:
        return c.hasExtent;
    case ExtentRole:
        return c.extent;
    case SelectedRole:
        return c.objectKind == mSelectedKind && c.objectId == mSelectedId;
    default:
        return {};
    }
}

QVariant ChangeSetModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return QAbstractTableModel::headerData(section, orientation, role);
    switch (section) {
    case ChangeColumn:
        return tr("Change");
    case ObjectColumn:
        return tr("Object");
    case KindColumn:
        return tr("Kind");
    case FieldColumn:
        return tr("Field");
    case BaseColumn:
        return mBaseLabel;
    case TargetColumn:
        return mTargetLabel;
    case UnitsColumn:
        return tr("Units");
    }
    return {};
}

QString ChangeSetModel::toCsv() const
{
    QStringList lines;
    QStringList head;
    for (int col = 0; col < ColumnCount; ++col)
        head << csvField(headerData(col, Qt::Horizontal).toString());
    lines << head.join(QLatin1Char(','));
    for (int row = 0; row < mRows.size(); ++row) {
        QStringList fields;
        for (int col = 0; col < ColumnCount; ++col)
            fields << csvField(data(index(row, col)).toString());
        lines << fields.join(QLatin1Char(','));
    }
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString ChangeSetModel::toMarkdown() const
{
    QStringList lines;
    QStringList head, rule;
    for (int col = 0; col < ColumnCount; ++col) {
        head << markdownField(headerData(col, Qt::Horizontal).toString());
        rule << QStringLiteral("---");
    }
    lines << QStringLiteral("| ") + head.join(QStringLiteral(" | ")) + QStringLiteral(" |");
    lines << QStringLiteral("| ") + rule.join(QStringLiteral(" | ")) + QStringLiteral(" |");
    for (int row = 0; row < mRows.size(); ++row) {
        QStringList fields;
        for (int col = 0; col < ColumnCount; ++col)
            fields << markdownField(data(index(row, col)).toString());
        lines << QStringLiteral("| ") + fields.join(QStringLiteral(" | ")) + QStringLiteral(" |");
    }
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

} // namespace openswmmvis::history
