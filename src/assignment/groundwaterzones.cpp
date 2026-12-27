/**
 * @file      groundwaterzones.cpp
 * @brief     [2D_AQUIFER] rows as zones of the mesh, and the edits the Groundwater panel makes.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "assignment/groundwaterzones.h"
#include "assignment/tagorphans.h"
#include <QCoreApplication>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <limits>

namespace openswmmvis::assignment
{
namespace
{
QString tr(const char *text)
{
    return QCoreApplication::translate("GroundwaterZones", text);
}

/*! The row's values without its scope: CELL rows with equal records form one zone. */
QByteArray recordKey(const AquiferRow &r)
{
    QByteArray key;
    const auto add = [&key](double v) {
        key.append(reinterpret_cast<const char *>(&v), sizeof v);
    };
    for (double v : {r.ks, r.zs, r.thetaS, r.thetaR, r.alpha})
        add(v);
    for (auto it = r.optional.cbegin(); it != r.optional.cend(); ++it)
        add(it.value());
    return key;
}

AquiferRow scoped(AquiferRow record, int scope, int cell, const QString &tag)
{
    record.scope = scope;
    record.cell = cell;
    record.tag = tag;
    return record;
}

/*! Remove the CELL rows of @p cells: they would hide whatever the cells get instead. */
void dropCellRows(QVector<AquiferRow> &rows, const QSet<int> &cells)
{
    rows.erase(std::remove_if(rows.begin(), rows.end(),
                              [&](const AquiferRow &r) {
                                  return r.scope == AquiferZone::Cells && cells.contains(r.cell);
                              }),
               rows.end());
}

QSet<QString> rowTags(const QVector<AquiferRow> &rows)
{
    QSet<QString> tags;
    for (const auto &r : rows)
        if (r.scope == AquiferZone::Tag)
            tags.insert(r.tag);
    return tags;
}

QString cellCountText(int n)
{
    return n == 1 ? tr("1 cell") : tr("%1 cells").arg(n);
}
} // namespace

bool AquiferZoneMap::operator==(const AquiferZoneMap &o) const
{
    const auto same = [](const AquiferZone &a, const AquiferZone &b) {
        return a.scope == b.scope && a.name == b.name && a.rows == b.rows && a.cells == b.cells;
    };
    return zoneOfCell == o.zoneOfCell &&
           std::equal(zones.cbegin(), zones.cend(), o.zones.cbegin(), o.zones.cend(), same);
}

AquiferZoneMap aquiferZones(const QVector<AquiferRow> &rows, const QVector<int> &rowOfCell)
{
    AquiferZoneMap out;
    if (rows.isEmpty())
        return out;
    QVector<int> zoneOfRow(rows.size(), -1);
    const auto add = [&out](int scope, const QString &name, const QVector<int> &members) {
        AquiferZone zone;
        zone.scope = scope;
        zone.name = name;
        zone.rows = members;
        out.zones.append(zone);
        return int(out.zones.size()) - 1;
    };
    // The last row of a scope is the one in effect, as the engine resolves them.
    int global = -1;
    QHash<QString, int> lastOfTag;
    for (int i = 0; i < rows.size(); ++i) {
        if (rows[i].scope == AquiferZone::AllCells)
            global = i;
        else if (rows[i].scope == AquiferZone::Tag)
            lastOfTag.insert(rows[i].tag, i);
    }
    if (global >= 0)
        zoneOfRow[global] = add(AquiferZone::AllCells, tr("All cells"), {global});
    for (int i = 0; i < rows.size(); ++i)
        if (rows[i].scope == AquiferZone::Tag && lastOfTag.value(rows[i].tag) == i)
            zoneOfRow[i] = add(AquiferZone::Tag, rows[i].tag, {i});

    QVector<int> cellRows; // CELL rows that govern their cell
    for (int row : rowOfCell)
        if (row >= 0 && row < rows.size() && rows[row].scope == AquiferZone::Cells)
            cellRows.append(row);
    std::sort(cellRows.begin(), cellRows.end());
    QVector<QVector<int>> groups;
    QHash<QByteArray, int> groupOf;
    for (int row : cellRows) {
        const QByteArray key = recordKey(rows[row]);
        auto it = groupOf.find(key);
        if (it == groupOf.end()) {
            it = groupOf.insert(key, int(groups.size()));
            groups.append(QVector<int>());
        }
        groups[it.value()].append(row);
    }
    if (groups.size() > kMaxCellZones)
        groups = {cellRows};
    for (const QVector<int> &group : groups) {
        QStringList first;
        for (int i = 0; i < std::min(3, int(group.size())); ++i)
            first << QString::number(rows[group[i]].cell + 1);
        const int more = int(group.size() - first.size());
        const QString name = group.size() == 1 ? tr("Cell %1").arg(first.front())
                             : more ? tr("Cells %1 +%2").arg(first.join(", ")).arg(more)
                                    : tr("Cells %1").arg(first.join(", "));
        const int zone = add(AquiferZone::Cells, name, group);
        for (int row : group)
            zoneOfRow[row] = zone;
    }
    int none = -1;
    out.zoneOfCell.reserve(rowOfCell.size());
    for (int row : rowOfCell) {
        int zone = row >= 0 && row < rows.size() ? zoneOfRow[row] : -1;
        if (zone < 0) {
            if (none < 0)
                none = add(AquiferZone::NoRow, tr("No aquifer row"), {});
            zone = none;
        }
        out.zoneOfCell.append(zone);
        ++out.zones[zone].cells;
    }
    return out;
}

double zoneValue(const QVector<AquiferRow> &rows, const AquiferZone &zone, const QString &key)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    if (zone.rows.isEmpty())
        return nan;
    const double first = aquiferValue(rows[zone.rows.front()], key);
    for (int row : zone.rows)
        if (aquiferValue(rows[row], key) != first)
            return nan;
    return first;
}

AquiferRowsEdit editZone(const QVector<AquiferRow> &rows, const AquiferZone &zone,
                         const QMap<QString, double> &values)
{
    AquiferRowsEdit edit;
    edit.before = edit.after = rows;
    edit.text = tr("Edit groundwater zone %1").arg(zone.name);
    for (int row : zone.rows) {
        AquiferRow &r = edit.after[row];
        for (auto it = values.cbegin(); it != values.cend(); ++it) {
            const QString &key = it.key();
            const bool choice = key == "SOIL_CHAR" || key == "CLOSURE";
            if (std::isnan(it.value())) { // back to the model's default, as a new row has it
                if (key == "SOIL_CHAR")
                    setAquiferValue(r, key, 0);
                else if (key == "CLOSURE" || key == "M_LAYERS" || key == "HG0")
                    setAquiferValue(r, key, -1);
                else {
                    edit.error = tr("Enter a number.");
                    return edit;
                }
            } else
                setAquiferValue(r, key, it.value());
            if (choice)
                setAquiferValue(r, key + "_SET", std::isnan(it.value()) ? 0 : 1);
        }
        edit.error = aquiferRowError(r);
        if (!edit.error.isEmpty())
            return edit;
    }
    return edit;
}

ZoneTagAdvice adviseZoneTag(const QVector<AquiferRow> &rows, const QStringList &tags,
                            const QVector<int> &cells)
{
    ZoneTagAdvice advice;
    const QSet<int> chosen(cells.cbegin(), cells.cend());
    QSet<QString> carried;
    for (int c : cells)
        carried.insert(tags.value(c));
    if (carried.size() > 1) {
        advice.reason = tr("The cells carry different tags.");
        return advice;
    }
    const QString tag = carried.isEmpty() ? QString() : *carried.cbegin();
    if (!tag.isEmpty()) {
        if (rowTags(rows).contains(tag)) {
            advice.reason = tr("Tag %1 already has a zone.").arg(tag);
            return advice;
        }
        for (int c = 0; c < tags.size(); ++c)
            if (tags[c] == tag && !chosen.contains(c)) {
                advice.reason = tr("Other cells carry tag %1 too.").arg(tag);
                return advice;
            }
    }
    advice.byTag = true;
    advice.tag = tag;
    return advice;
}

AquiferRowsEdit newZone(const QVector<AquiferRow> &rows, const QStringList &tags,
                        const QVector<int> &cells, const AquiferRow &record, const QString &name,
                        const QMap<QString, QStringList> &usage)
{
    AquiferRowsEdit edit;
    edit.before = edit.after = rows;
    const QString count = cellCountText(int(cells.size()));
    if (cells.isEmpty()) {
        edit.error = tr("Select cells on the map first.");
        return edit;
    }
    const QSet<int> chosen(cells.cbegin(), cells.cend());
    dropCellRows(edit.after, chosen);
    const QString tag = name.simplified().replace(' ', '_');
    if (tag.isEmpty()) {
        for (int c : cells)
            edit.after.append(scoped(record, AquiferZone::Cells, c, {}));
        edit.text = tr("New groundwater zone on %1").arg(count);
        edit.note = tr("One row per cell written for %1.").arg(count);
        return edit;
    }
    edit.text = tr("New groundwater zone %1").arg(tag);
    static const QRegularExpression unusable(QStringLiteral("[\";\\[\\]*]"));
    if (tag.contains(unusable) || tag.size() > 60)
        edit.error = tr("\"%1\" cannot be used as a tag.").arg(tag);
    else if (rowTags(rows).contains(tag))
        edit.error = tr("Zone %1 exists. Choose it and press Add Cells, or use another name.")
                         .arg(tag);
    else {
        int outside = 0;
        for (int c = 0; c < tags.size(); ++c)
            outside += tags[c] == tag && !chosen.contains(c);
        if (outside)
            edit.error = tr("%1 outside the selection already carry tag %2. Use another name.")
                             .arg(cellCountText(outside), tag);
        else
            edit.error = orphanedTagReason(tags, cells, tag, usage);
    }
    if (!edit.error.isEmpty())
        return edit;
    edit.after.append(scoped(record, AquiferZone::Tag, -1, tag));
    QStringList after = tags;
    for (int c : cells)
        after[c] = tag;
    if (after != tags) {
        edit.tagsBefore = tags;
        edit.tagsAfter = after;
    }
    edit.note = tr("One row written for tag %1, carried by %2.").arg(tag, count);
    return edit;
}

AquiferRowsEdit moveCellsToZone(const QVector<AquiferRow> &rows, const QStringList &tags,
                                const QVector<int> &cells, const AquiferZone &zone,
                                const QMap<QString, QStringList> &usage)
{
    AquiferRowsEdit edit;
    edit.before = edit.after = rows;
    const QString count = cellCountText(int(cells.size()));
    edit.text = tr("Move %1 to groundwater zone %2").arg(count, zone.name);
    if (cells.isEmpty()) {
        edit.error = tr("Select cells on the map first.");
        return edit;
    }
    if (zone.rows.isEmpty()) {
        edit.error = tr("Choose a zone that has an aquifer row.");
        return edit;
    }
    const AquiferRow record = rows[zone.rows.front()];
    if (zone.scope == AquiferZone::Cells)
        for (int row : zone.rows)
            if (recordKey(rows[row]) != recordKey(record)) {
                edit.error = tr("The cells of this zone have different values. Choose a zone with "
                                "one set of values.");
                return edit;
            }
    const QSet<int> chosen(cells.cbegin(), cells.cend());
    dropCellRows(edit.after, chosen);
    // The tag that gives the zone to a cell: the zone's own, or for the all-cells zone any tag
    // without an aquifer row.
    const QSet<QString> withRow = rowTags(rows);
    QStringList after = tags;
    QVector<int> retagged;
    const QString target = zone.scope == AquiferZone::Tag ? zone.name : QString();
    if (zone.scope != AquiferZone::Cells)
        for (int c : cells) {
            const QString old = tags.value(c);
            if (zone.scope == AquiferZone::Tag ? old == target : !withRow.contains(old))
                continue;
            after[c] = target;
            retagged.append(c);
        }
    QStringList users; // other tables that would lose these cells
    for (int c : retagged)
        for (const QString &section : usage.value(tags[c]))
            if (section != "[2D_AQUIFER]" && !users.contains(section))
                users << section;
    for (const QString &section : retagged.isEmpty() ? QStringList() : usage.value(target))
        if (section != "[2D_AQUIFER]" && !users.contains(section))
            users << section;
    if (zone.scope == AquiferZone::Cells || !users.isEmpty()) {
        const QVector<int> &own = zone.scope == AquiferZone::Cells ? cells : retagged;
        for (int c : own)
            edit.after.append(scoped(record, AquiferZone::Cells, c, {}));
        edit.note = users.isEmpty()
                        ? tr("One row per cell written for %1.").arg(count)
                        : tr("One row per cell written for %1, because %2 use the cells' tags.")
                              .arg(count, users.join(", "));
        return edit;
    }
    if (!retagged.isEmpty()) {
        edit.tagsBefore = tags;
        edit.tagsAfter = after;
    }
    edit.note = target.isEmpty() ? tr("%1 now use the all-cells row.").arg(count)
                                 : tr("%1 now carry tag %2.").arg(count, target);
    return edit;
}

AquiferRowsEdit removeZone(const QVector<AquiferRow> &rows, const AquiferZone &zone)
{
    AquiferRowsEdit edit;
    edit.before = rows;
    edit.text = tr("Delete groundwater zone %1").arg(zone.name);
    // Earlier rows of the same scope and target were hidden by the zone's row; keeping them
    // would bring old values back.
    QSet<int> cells;
    for (int row : zone.rows)
        cells.insert(rows[row].cell);
    for (const AquiferRow &r : rows)
        if (!(r.scope == zone.scope &&
              (zone.scope == AquiferZone::AllCells ||
               (zone.scope == AquiferZone::Tag && r.tag == zone.name) ||
               (zone.scope == AquiferZone::Cells && cells.contains(r.cell)))))
            edit.after.append(r);
    edit.note = tr("Zone %1 deleted.").arg(zone.name);
    return edit;
}
} // namespace openswmmvis::assignment
