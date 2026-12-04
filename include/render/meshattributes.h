/**
 * @file      meshattributes.h
 * @brief     The attributes a 2D mesh can be styled by, one catalog per element domain: every
 *            value column of the cell, edge and vertex attribute tables, in table order, with
 *            the kind (numeric or category) that decides how a style row classifies it.
 *
 *         The tables (MeshAttributeTableModel) keep their own column specs; these catalogs
 *         mirror them by key and label, which a test enforces, so a style row's offer list and
 *         the table always speak the same names. Registry parameters come straight from
 *         mesh::cellParamSpecs(), so a new parameter appears in both at once. The one key
 *         without a table column is the edges' "terrainSlope" (the renderer's geometric slope).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMM_RENDER_MESHATTRIBUTES_H
#define OPENSWMM_RENDER_MESHATTRIBUTES_H

#include <QByteArray>
#include <QString>
#include <QVector>

namespace mesh
{
struct MeshResult;
}

namespace OpenSWMM::Render
{

struct MeshAttribute {
    /*! How a style row colors the attribute: a numeric value runs through the
     *  ClassificationScheme; a category gets one color per distinct value. */
    enum class Kind { Numeric, Category };

    QByteArray key; ///< Table column key ("Area", "tag", "mannings", "bcType", "couplingCd", …).
    QString label;  ///< The table's header label, translated.
    Kind kind = Kind::Numeric;
    bool lengthUnit = false; ///< True: values are in the project depth unit (legend suffix).
    bool live = true;        ///< False: the registry has no stored value yet (renders no-data).
    QString tooltip;         ///< Translated help text; may be empty.
};

/*! The mesh element a catalog (and a style row) describes. */
enum class MeshDomain { Cell, Edge, Vertex };

/*! The cell catalog in cell-table column order. "elevation" (bed elevation, the historic fill)
 *  comes first; it is the cell table's implicit value and has no column of its own. */
[[nodiscard]] const QVector<MeshAttribute> &meshCellAttributes();

/*! The edge catalog in edge-table column order: boundary flag, length, the geometric terrain
 *  slope, segment, then the boundary-condition fields. */
[[nodiscard]] const QVector<MeshAttribute> &meshEdgeAttributes();

/*! The vertex catalog in vertex-table column order: marker, elevation, tag, coupled node and
 *  the coupling coefficients. */
[[nodiscard]] const QVector<MeshAttribute> &meshVertexAttributes();

/*! The catalog of \p domain. */
[[nodiscard]] const QVector<MeshAttribute> &meshAttributes(MeshDomain domain);

/*! Look up one cell attribute by key; nullptr when unknown. */
[[nodiscard]] const MeshAttribute *meshCellAttribute(const QByteArray &key);

/*! Look up one attribute of \p domain by key; nullptr when unknown. */
[[nodiscard]] const MeshAttribute *meshAttribute(MeshDomain domain, const QByteArray &key);

/*! The cell table's string columns, shared with the mesh layer so a category index and the
 *  table cell always show the same text. Empty = none. */
[[nodiscard]] QString cellOwnerSourceText(const mesh::MeshResult &mesh, int cell);
[[nodiscard]] QString cellInfilOriginText(const mesh::MeshResult &mesh, int cell);
[[nodiscard]] QString cellInfilDestinationText(const mesh::MeshResult &mesh, int cell);

} // namespace OpenSWMM::Render

#endif // OPENSWMM_RENDER_MESHATTRIBUTES_H
