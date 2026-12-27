/**
 * @file      groundwaterzones.h
 * @brief     [2D_AQUIFER] rows as zones of the mesh, and the edits the Groundwater panel makes.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_GROUNDWATERZONES_H
#define OPENSWMMVIS_GROUNDWATERZONES_H
#include "assignment/groundwaterassignment.h"
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

namespace openswmmvis::assignment
{
/*! One set of cells that take the same aquifer record: the all-cells row, a tag's row, or the
 *  CELL rows that hold equal values. */
struct AquiferZone {
    enum Scope { NoRow = -1, AllCells = 0, Tag = 1, Cells = 2 };
    int scope = AllCells;
    QString name;      ///< the tag, "All cells", "Cell 12", "Cells 3, 7, 9 +11", …
    QVector<int> rows; ///< the rows in effect, in file order; empty for NoRow
    int cells = 0;     ///< cells the zone governs after precedence (cell, then tag, then all)
};
struct AquiferZoneMap {
    QVector<AquiferZone> zones;
    QVector<int> zoneOfCell; ///< index into zones, per engine cell
    bool operator==(const AquiferZoneMap &o) const;
};
/*! CELL rows with more distinct records than this are listed as one zone. */
inline constexpr int kMaxCellZones = 40;
/**
 * @brief Group the authored rows into zones.
 * @param[in] rows Every [2D_AQUIFER] row in file order.
 * @param[in] rowOfCell The engine's resolved row per cell (swmm_infil2d_get_ownership_bulk), -1
 *   where no row applies.
 * @return Zones in the order all cells, tags, cells, no row. A tag on no cell is listed with
 *   zero cells; rows another row of the same scope replaces are not. No rows gives no zones.
 */
[[nodiscard]] AquiferZoneMap aquiferZones(const QVector<AquiferRow> &rows,
                                          const QVector<int> &rowOfCell);
/** @brief The value every row of @p zone shares for @p key, or NaN when they differ. */
[[nodiscard]] double zoneValue(const QVector<AquiferRow> &rows, const AquiferZone &zone,
                               const QString &key);

/*! A change of the authored rows (and cell tags), ready for applyAquiferRows(). */
struct AquiferRowsEdit {
    QVector<AquiferRow> before, after;
    QStringList tagsBefore, tagsAfter; ///< every cell; both empty when no tag changes
    QString text;                      ///< undo text
    QString note;                      ///< what was written, for the status line
    QString error;                     ///< why the edit is refused; empty when it can be applied
};
/*! @brief Set the values of every row of @p zone. Keys are aquiferTargets() keys plus SOIL_CHAR,
 *  CLOSURE and M_LAYERS; NaN returns one of those three, or HG0, to the model's default. */
[[nodiscard]] AquiferRowsEdit editZone(const QVector<AquiferRow> &rows, const AquiferZone &zone,
                                       const QMap<QString, double> &values);
/*! The tag a new zone on @p cells can use without changing anything else. */
struct ZoneTagAdvice {
    bool byTag = false; ///< false: write one row per cell
    QString tag;        ///< the tag the cells already share; empty when they have none
    QString reason;     ///< why the cells keep their tags
};
[[nodiscard]] ZoneTagAdvice adviseZoneTag(const QVector<AquiferRow> &rows, const QStringList &tags,
                                          const QVector<int> &cells);
/**
 * @brief Give @p cells a record of their own.
 * @param[in] tags Engine tag of every cell.
 * @param[in] record Values the zone starts from.
 * @param[in] tag Tag to write one TAG row for (spaces become underscores); empty writes one CELL
 *   row per cell and leaves the tags alone.
 * @param[in] usage tagReferences(): a tag another table needs is never left on no cell.
 */
[[nodiscard]] AquiferRowsEdit newZone(const QVector<AquiferRow> &rows, const QStringList &tags,
                                      const QVector<int> &cells, const AquiferRow &record,
                                      const QString &tag, const QMap<QString, QStringList> &usage);
/*! @brief Move @p cells to @p zone. The cells are retagged only when nothing else uses the tags
 *  they carry; otherwise they get CELL rows with the zone's values. The note says which. */
[[nodiscard]] AquiferRowsEdit moveCellsToZone(const QVector<AquiferRow> &rows,
                                              const QStringList &tags, const QVector<int> &cells,
                                              const AquiferZone &zone,
                                              const QMap<QString, QStringList> &usage);
/*! @brief Delete the zone's rows; its cells fall back to their tag's row or the all-cells row. */
[[nodiscard]] AquiferRowsEdit removeZone(const QVector<AquiferRow> &rows, const AquiferZone &zone);
} // namespace openswmmvis::assignment
#endif
