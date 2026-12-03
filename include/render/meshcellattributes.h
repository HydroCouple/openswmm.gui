/**
 * @file      meshcellattributes.h
 * @brief     The per-cell attributes a 2D mesh can be styled by: every value column of the cell
 *            attribute table, in table order, with the kind (numeric or category) that decides
 *            how the fill classifies it.
 *
 *         The table (MeshAttributeTableModel) keeps its own column specs; this catalog mirrors
 *         them by key and label, which a test enforces, so the "Color by" list and the table
 *         always speak the same names. Registry parameters come straight from
 *         mesh::cellParamSpecs(), so a new parameter appears in both at once.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMM_RENDER_MESHCELLATTRIBUTES_H
#define OPENSWMM_RENDER_MESHCELLATTRIBUTES_H

#include <QByteArray>
#include <QString>
#include <QVector>

namespace mesh
{
struct MeshResult;
}

namespace OpenSWMM::Render
{

struct MeshCellAttribute {
    /*! How the fill colors the attribute: a numeric value runs through the
     *  ClassificationScheme; a category gets one color per distinct value. */
    enum class Kind { Numeric, Category };

    QByteArray key; ///< Table column key ("Area", "tag", "mannings", "infil.method", …).
    QString label;  ///< The table's header label, translated.
    Kind kind = Kind::Numeric;
    bool lengthUnit = false; ///< True: values are in the project depth unit (legend suffix).
    bool live = true;        ///< False: the registry has no stored value yet (renders no-data).
    QString tooltip;         ///< Translated help text; may be empty.
};

/*! The catalog in cell-table column order. "elevation" (bed elevation, the historic fill) comes
 *  first and is the one entry that is not a cell-table column. Stable for the process lifetime. */
[[nodiscard]] const QVector<MeshCellAttribute> &meshCellAttributes();

/*! Look up one attribute by key; nullptr when unknown. */
[[nodiscard]] const MeshCellAttribute *meshCellAttribute(const QByteArray &key);

/*! The cell table's string columns, shared with the mesh layer so a category index and the
 *  table cell always carry the same text. Empty means "none" (the table shows a tooltip). */
[[nodiscard]] QString cellOwnerSourceText(const mesh::MeshResult &mesh, int cell);
[[nodiscard]] QString cellInfilOriginText(const mesh::MeshResult &mesh, int cell);
[[nodiscard]] QString cellInfilDestinationText(const mesh::MeshResult &mesh, int cell);

} // namespace OpenSWMM::Render

#endif // OPENSWMM_RENDER_MESHCELLATTRIBUTES_H
