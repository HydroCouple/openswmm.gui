/**
 * @file      meshcellattributes.cpp
 * @brief     The catalog of per-cell attributes a 2D mesh fill can color by.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "render/meshcellattributes.h"

#include "mesh/meshcellparams.h"
#include "mesh/meshinfil.h"
#include "mesh/meshresult.h"

#include <QCoreApplication>

namespace OpenSWMM::Render
{

namespace
{

QString tr(const char *text)
{
    return QCoreApplication::translate("MeshCellAttributes", text);
}

MeshCellAttribute entry(const char *key, const QString &label, MeshCellAttribute::Kind kind,
                        const QString &tooltip = {})
{
    MeshCellAttribute a;
    a.key = key;
    a.label = label;
    a.kind = kind;
    a.tooltip = tooltip;
    return a;
}

/*! The table shows these diagnostic registry keys even though the registry marks them
 *  disabled: they carry resolved ownership data, not editable parameters. Same rule as
 *  MeshAttributeTableModel::data(). */
bool diagnosticKey(const QByteArray &key)
{
    return key == "infil.owner" || key == "infil.conflict" || key.startsWith("surface.");
}

QVector<MeshCellAttribute> buildCatalog()
{
    using Kind = MeshCellAttribute::Kind;
    QVector<MeshCellAttribute> out;
    {
        MeshCellAttribute e = entry("elevation", tr("Bed elevation"), Kind::Numeric,
                                    tr("Mean bed elevation of the cell's vertices."));
        e.lengthUnit = true;
        out.append(e);
    }
    out.append(entry("Area", tr("Area (map units²)"), Kind::Numeric));
    out.append(entry("Vertices", tr("Vertices"), Kind::Category,
                     tr("Corner count: 3 for a triangle, 4 for a quad.")));
    out.append(entry("tag", tr("Tag"), Kind::Category,
                     tr("Descriptive cell tag ([2D_TRIANGLES] TAG column).")));
    out.append(entry("coupledCount", tr("Coupled node count"), Kind::Numeric,
                     tr("Number of 1D nodes directly mapped to this cell.")));
    for (const mesh::CellParamSpec &s : mesh::cellParamSpecs()) {
        MeshCellAttribute a;
        a.key = s.key;
        a.label = s.label;
        a.kind = s.kind == mesh::CellParamSpec::Kind::Enum ? Kind::Category : Kind::Numeric;
        a.lengthUnit = s.lengthUnit;
        a.live = s.enabled || diagnosticKey(s.key);
        a.tooltip = s.tooltip;
        out.append(a);
    }
    out.append(entry("ownerSource", tr("Ownership source"), Kind::Category,
                     tr("Where the cell's infiltration ownership was decided.")));
    out.append(
        entry("infilOrigin", tr("Infiltration assignment"), Kind::Category,
              tr("Whether the cell's infiltration row is its own or inherited from a tag.")));
    out.append(entry("infilDestination", tr("Infiltration destination"), Kind::Category,
                     tr("Where infiltrated water goes.")));
    return out;
}

} // namespace

const QVector<MeshCellAttribute> &meshCellAttributes()
{
    static const QVector<MeshCellAttribute> catalog = buildCatalog();
    return catalog;
}

const MeshCellAttribute *meshCellAttribute(const QByteArray &key)
{
    if (key.isEmpty())
        return nullptr;
    for (const MeshCellAttribute &a : meshCellAttributes())
        if (a.key == key)
            return &a;
    return nullptr;
}

QString cellOwnerSourceText(const mesh::MeshResult &mesh, int cell)
{
    return mesh.infiltrationSource.value(cell);
}

QString cellInfilOriginText(const mesh::MeshResult &mesh, int cell)
{
    const mesh::ResolvedInfil resolved = mesh::resolveInfil(mesh, cell);
    if (resolved.provenance == mesh::InfilProvenance::None)
        return {};
    return resolved.isOverride() ? tr("Cell override")
                                 : tr("Inherited from %1").arg(resolved.sourceTag);
}

QString cellInfilDestinationText(const mesh::MeshResult &mesh, int cell)
{
    const mesh::ResolvedInfil resolved = mesh::resolveInfil(mesh, cell);
    if (resolved.provenance == mesh::InfilProvenance::None)
        return {};
    return mesh::infilDestLabel(resolved.row.dest);
}

} // namespace OpenSWMM::Render
