/**
 * @file      patchdigest.h
 * @brief     What the change views read from a patch's text: whole rows, geometry and journal notes.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * A compare names what changed; the patch between the same two states (swmm_scn_patch_text) also
 * holds a removed object's whole rows and geometry, which the working copy no longer has, and the
 * journal entries that changed each object. The format is the engine's SWMMPATCH 1 (blocks
 * "@ kind id change", indented lines; see the engine's ScenarioPatch.hpp).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef PATCHDIGEST_H
#define PATCHDIGEST_H

#include <QHash>
#include <QPolygonF>
#include <QString>
#include <QStringList>

namespace openswmmvis::history
{

/// One object's block.
struct PatchObject {
    QString change; ///< add, remove, modify, rename, move or replace.
    /// The whole rows of an added or removed object: table, then column to value (quotes removed).
    QHash<QString, QHash<QString, QString>> rows;
    QString geometry;    ///< WKT of the object's first row; empty when it has none.
    QString oldGeometry; ///< A moved object's geometry before ("table.geom old -> new").
    QString newGeometry; ///< A moved object's geometry after.
    /// Where the patch has the object, from its "# at <WKT>" line (engine E19): its geometry in
    /// the patch's from state, for matching by location. Empty when the block has none.
    QString at;
    QStringList notes; ///< Journal entries that changed the object, oldest first.

    QString value(const QString &table, const QString &column) const
    {
        return rows.value(table).value(column);
    }
};

/// Every block of a patch, by object kind and ID ("link\nC3"); a rename is filed under its new ID.
class PatchDigest
{
public:
    static PatchDigest read(const QString &patchText);

    const PatchObject *find(const QString &kind, const QString &id) const;
    bool isEmpty() const { return mObjects.isEmpty(); }

private:
    QHash<QString, PatchObject> mObjects;
};

/// The vertices of a WKT point, line string or polygon's outer ring (the first part of a multi
/// geometry), in the file's coordinates; empty for anything else.
QPolygonF wktVertices(const QString &wkt);

} // namespace openswmmvis::history

#endif // PATCHDIGEST_H
