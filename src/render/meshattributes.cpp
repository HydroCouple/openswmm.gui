/**
 * @file      meshattributes.cpp
 * @brief     The catalogs of per-cell, per-edge and per-vertex attributes a 2D mesh can be
 *            styled by.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "render/meshattributes.h"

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

MeshAttribute entry(const char *key, const QString &label, MeshAttribute::Kind kind,
                    const QString &tooltip = {}, bool lengthUnit = false)
{
    MeshAttribute a;
    a.key = key;
    a.label = label;
    a.kind = kind;
    a.tooltip = tooltip;
    a.lengthUnit = lengthUnit;
    return a;
}

/*! The table shows these diagnostic registry keys even though the registry marks them
 *  disabled: they carry resolved ownership data, not editable parameters. Same rule as
 *  MeshAttributeTableModel::data(). */
bool diagnosticKey(const QByteArray &key)
{
    return key == "infil.owner" || key == "infil.conflict" || key.startsWith("surface.") ||
           key == "gw.Ks" || key == "gw.zs" || key == "gw.thetaS" || key == "gw.hg0";
}

QVector<MeshAttribute> buildCellCatalog()
{
    using Kind = MeshAttribute::Kind;
    QVector<MeshAttribute> out;
    out.append(entry("elevation", tr("Bed elevation"), Kind::Numeric,
                     tr("Mean bed elevation of the cell's vertices."), true));
    out.append(entry("Area", tr("Area (map units²)"), Kind::Numeric));
    out.append(entry("Vertices", tr("Vertices"), Kind::Category,
                     tr("Corner count: 3 for a triangle, 4 for a quad.")));
    out.append(entry("tag", tr("Tag"), Kind::Category,
                     tr("Descriptive cell tag ([2D_TRIANGLES] TAG column).")));
    out.append(entry("coupledCount", tr("Coupled node count"), Kind::Numeric,
                     tr("Number of 1D nodes directly mapped to this cell.")));
    for (const mesh::CellParamSpec &s : mesh::cellParamSpecs()) {
        MeshAttribute a;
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
    out.append(entry("gw.zone", tr("Groundwater zone"), Kind::Category,
                     tr("The [2D_AQUIFER] row the cell uses: its own, its tag's or the one for "
                        "all cells.")));
    return out;
}

// Labels match the edge table's headers (MeshAttributeTableModel::rebuildColumns, Kind::Edge).
// The boundary-condition fields read as "no value" on an edge whose type does not use them.
QVector<MeshAttribute> buildEdgeCatalog()
{
    using Kind = MeshAttribute::Kind;
    QVector<MeshAttribute> out;
    out.append(entry("Boundary", tr("Boundary"), Kind::Category,
                     tr("Whether the edge lies on the mesh outline (or a hole).")));
    out.append(entry("Length", tr("Length (map units)"), Kind::Numeric));
    out.append(entry("terrainSlope", tr("Terrain slope"), Kind::Numeric,
                     tr("Bed elevation difference between the edge's ends divided by its "
                        "length (the slope the wireframe's slope emphasis uses).")));
    out.append(entry("segment", tr("Segment"), Kind::Category,
                     tr("Named boundary segment the edge lies on.")));
    out.append(entry("conveyance", tr("Conveyance"), Kind::Numeric,
                     tr("Flux attenuation multiplier in [0, 1]; 1 = unrestricted.")));
    out.append(entry("bcType", tr("BC Type"), Kind::Category,
                     tr("Boundary-condition type of a boundary edge; interior edges are walls.")));
    out.append(entry("wallDrag", tr("Wall drag Cw"), Kind::Numeric,
                     tr("Tangential wall friction coefficient of a WALL edge.")));
    out.append(entry("head", tr("Stage"), Kind::Numeric,
                     tr("Fixed water-surface elevation of a Specified Stage boundary."), true));
    out.append(entry("slope", tr("Friction Slope"), Kind::Numeric,
                     tr("Friction slope of a Normal Depth boundary.")));
    out.append(entry("flow", tr("Flow"), Kind::Numeric,
                     tr("Discharge per meter of edge of a Specified Flow boundary.")));
    out.append(entry("tseries", tr("Time Series"), Kind::Category,
                     tr("Time series driving a Specified Stage / Flow (TS) boundary.")));
    out.append(entry("curve", tr("Rating Curve"), Kind::Category,
                     tr("Stage-flow curve of a Rating Curve boundary.")));
    out.append(entry("group", tr("Group"), Kind::Category, tr("Named boundary group.")));
    return out;
}

// Labels match the vertex table's headers (Kind::Vertex); the coupling area's header carries
// the mesh's length unit, which the catalog leaves out.
QVector<MeshAttribute> buildVertexCatalog()
{
    using Kind = MeshAttribute::Kind;
    QVector<MeshAttribute> out;
    out.append(entry("Marker", tr("Marker"), Kind::Category,
                     tr("Triangle input/output point marker carried through mesh generation.")));
    out.append(entry("z", tr("Elevation"), Kind::Numeric,
                     tr("Bed elevation in project vertical units ([2D_VERTICES] Z column)."),
                     true));
    out.append(entry("tag", tr("Tag"), Kind::Category,
                     tr("Descriptive vertex tag ([2D_VERTICES] TAG column).")));
    out.append(entry("coupledNode", tr("Coupled Node"), Kind::Category,
                     tr("Coupled SWMM node ([2D_VERTEX_NODE_MAP]); uncoupled vertices have no "
                        "value.")));
    out.append(entry("couplingCd", tr("Coupling Cd"), Kind::Numeric,
                     tr("Coupling discharge coefficient of a coupled vertex.")));
    out.append(entry("couplingArea", tr("Coupling Area"), Kind::Numeric,
                     tr("Coupling exchange area of a coupled vertex, in the mesh's length units "
                        "squared.")));
    return out;
}

const MeshAttribute *find(const QVector<MeshAttribute> &catalog, const QByteArray &key)
{
    if (key.isEmpty())
        return nullptr;
    for (const MeshAttribute &a : catalog)
        if (a.key == key)
            return &a;
    return nullptr;
}

} // namespace

const QVector<MeshAttribute> &meshCellAttributes()
{
    static const QVector<MeshAttribute> catalog = buildCellCatalog();
    return catalog;
}

const QVector<MeshAttribute> &meshEdgeAttributes()
{
    static const QVector<MeshAttribute> catalog = buildEdgeCatalog();
    return catalog;
}

const QVector<MeshAttribute> &meshVertexAttributes()
{
    static const QVector<MeshAttribute> catalog = buildVertexCatalog();
    return catalog;
}

const QVector<MeshAttribute> &meshAttributes(MeshDomain domain)
{
    switch (domain) {
    case MeshDomain::Edge:
        return meshEdgeAttributes();
    case MeshDomain::Vertex:
        return meshVertexAttributes();
    case MeshDomain::Cell:
        break;
    }
    return meshCellAttributes();
}

const MeshAttribute *meshCellAttribute(const QByteArray &key)
{
    return find(meshCellAttributes(), key);
}

const MeshAttribute *meshAttribute(MeshDomain domain, const QByteArray &key)
{
    return find(meshAttributes(domain), key);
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
