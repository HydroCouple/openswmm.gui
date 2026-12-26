/**
 * @file      test_meshattributeproviders.cpp
 * @brief     Mesh style rows, Phase 1 (workplans/MESH_STYLE_ROWS_2026-12-03.md): the edge and
 *            vertex attribute catalogs mirror their attribute tables; the mesh layer's
 *            per-domain caches hold several keys at once; cell values average onto the vertices
 *            by area for contouring; and the edge / vertex providers read geometry, boundary
 *            conditions, tags and coupling. Reviewable output lands in
 *            tests/gui/data/output_meshattributeproviders/.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "contour/marchingtriangles.h"
#include "layers/swmm2dmeshlayer.h"
#include "mesh/meshbctype.h"
#include "mesh/meshcellgeom.h"
#include "mesh/meshedgebc.h"
#include "mesh/meshresult.h"
#include "render/meshattributes.h"
#include "ui/panels/meshattributetablemodel.h"
#include "ui/panels/swmmattributetablemodel.h"

#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QtTest>

#include <cmath>

using OpenSWMM::Render::MeshAttribute;
using OpenSWMM::Render::MeshDomain;

namespace
{

QString outputDir()
{
    QString dir = qEnvironmentVariable("SWMMVIS_MESH_ATTRIBUTE_PROVIDERS_OUTPUT");
    if (dir.isEmpty())
        dir = QDir::current().filePath(QStringLiteral("output_meshattributeproviders"));
    QDir().mkpath(dir);
    return dir;
}

/** @brief Four flat triangles over 0..2 × 0..1 with Manning's n 0.01, 0.02, 0.03, 0.10;
 *  the left pair tagged LAWN, the right pair PAD. Nine unique edges, six on the boundary. */
mesh::MeshResult stripMesh()
{
    mesh::MeshResult mesh;
    for (const QPointF &p : {QPointF(0, 0), QPointF(1, 0), QPointF(2, 0), QPointF(0, 1),
                             QPointF(1, 1), QPointF(2, 1)}) {
        mesh::MeshVertex v;
        v.xy = p;
        v.z = 5.0;
        mesh.vertices.append(v);
    }
    const int tris[4][3] = {{0, 1, 4}, {0, 4, 3}, {1, 2, 5}, {1, 5, 4}};
    const double n[4] = {.01, .02, .03, .10};
    for (int i = 0; i < 4; ++i) {
        mesh::MeshTriangle t;
        t.v0 = tris[i][0];
        t.v1 = tris[i][1];
        t.v2 = tris[i][2];
        t.mannings = n[i];
        t.tag = i < 2 ? QStringLiteral("LAWN") : QStringLiteral("PAD");
        mesh.triangles.append(t);
    }
    mesh.ok = true;
    return mesh;
}

/** @brief Three triangles: A (area 8, n 0.01) and B (area 2, n 0.03) share the edge
 *  (4,0)-(0,4); C (no Manning's n) shares (0,0) and (0,4) with A and owns (-2,2). */
mesh::MeshResult weightedMesh()
{
    mesh::MeshResult mesh;
    for (const QPointF &p :
         {QPointF(0, 0), QPointF(4, 0), QPointF(0, 4), QPointF(4, 1), QPointF(-2, 2)}) {
        mesh::MeshVertex v;
        v.xy = p;
        v.z = 1.0;
        mesh.vertices.append(v);
    }
    mesh::MeshTriangle a, b, c;
    a.v0 = 0, a.v1 = 1, a.v2 = 2;
    a.mannings = 0.01;
    b.v0 = 1, b.v1 = 3, b.v2 = 2;
    b.mannings = 0.03;
    c.v0 = 0, c.v1 = 2, c.v2 = 4; // Manning's n stays unset (NaN)
    mesh.triangles = {a, b, c};
    mesh.ok = true;
    return mesh;
}

int countEqual(const QVector<float> &vals, double value)
{
    int n = 0;
    for (float v : vals)
        if (std::isfinite(v) && std::abs(double(v) - value) < 1e-6)
            ++n;
    return n;
}

int countFinite(const QVector<float> &vals)
{
    int n = 0;
    for (float v : vals)
        if (std::isfinite(v))
            ++n;
    return n;
}

} // namespace

class TestMeshAttributeProviders : public QObject
{
    Q_OBJECT

private:
    /*! Every catalog key of \p domain, except those in \p exempt, is a column of the table of
     *  that kind with the same header (\p prefixOnly keys compare the label as a prefix). */
    void catalogMirrorsTable(MeshDomain domain, MeshAttributeTableModel::Kind kind,
                             const QSet<QByteArray> &exempt, const QSet<QByteArray> &prefixOnly)
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("catalog.2dm"));
        MeshAttributeTableModel model;
        model.setSource(&layer, kind);
        const QList<openswmmvis::ColumnSpec> columns = model.columnSpecs();
        QVERIFY(!columns.isEmpty());
        int matched = 0;
        for (const MeshAttribute &a : OpenSWMM::Render::meshAttributes(domain)) {
            if (exempt.contains(a.key))
                continue;
            const QString key = QString::fromUtf8(a.key);
            const auto it =
                std::find_if(columns.begin(), columns.end(),
                             [&key](const openswmmvis::ColumnSpec &c) { return c.key == key; });
            QVERIFY2(it != columns.end(), qPrintable("not a table column: " + key));
            if (prefixOnly.contains(a.key))
                QVERIFY2(it->label.startsWith(a.label), qPrintable(it->label + " vs " + a.label));
            else
                QCOMPARE(it->label, a.label);
            ++matched;
        }
        QVERIFY(matched >= 5);
    }

private slots:
    void edgeCatalog_mirrorsTableColumns()
    {
        catalogMirrorsTable(MeshDomain::Edge, MeshAttributeTableModel::Kind::Edge, {"terrainSlope"},
                            {});
        using OpenSWMM::Render::meshAttribute;
        QVERIFY(meshAttribute(MeshDomain::Edge, "bcType") &&
                meshAttribute(MeshDomain::Edge, "bcType")->kind == MeshAttribute::Kind::Category);
        QVERIFY(meshAttribute(MeshDomain::Edge, "head") &&
                meshAttribute(MeshDomain::Edge, "head")->lengthUnit);
        QVERIFY(meshAttribute(MeshDomain::Edge, "terrainSlope"));
        QVERIFY(!meshAttribute(MeshDomain::Edge, "mannings"));
        QCOMPARE(&OpenSWMM::Render::meshAttributes(MeshDomain::Cell),
                 &OpenSWMM::Render::meshCellAttributes());
    }

    void vertexCatalog_mirrorsTableColumns()
    {
        catalogMirrorsTable(MeshDomain::Vertex, MeshAttributeTableModel::Kind::Vertex, {},
                            {"couplingArea"});
        using OpenSWMM::Render::meshAttribute;
        QVERIFY(meshAttribute(MeshDomain::Vertex, "z") &&
                meshAttribute(MeshDomain::Vertex, "z")->lengthUnit);
        QVERIFY(meshAttribute(MeshDomain::Vertex, "tag")->kind == MeshAttribute::Kind::Category);
        QVERIFY(meshAttribute(MeshDomain::Vertex, "Marker")->kind == MeshAttribute::Kind::Category);
    }

    /*! Two cell keys, an edge key and a vertex key read in one frame all keep their values. */
    void cellCache_holdsSeveralKeysAtOnce()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("cache.2dm"));
        const QVector<float> &mannings = layer.cellAttributeValues("mannings");
        const QVector<float> &tags = layer.cellAttributeValues("tag");
        const QVector<float> &lengths = layer.edgeAttributeValues("Length");
        const QVector<float> &z = layer.vertexAttributeValues("z");
        QCOMPARE(mannings.size(), 4);
        QCOMPARE(tags.size(), 4);
        QCOMPARE(lengths.size(), 9);
        QCOMPARE(z.size(), 6);
        QCOMPARE(mannings[0], 0.01f);
        QCOMPARE(mannings[3], 0.10f);
        QCOMPARE(tags[0], 0.f); // LAWN
        QCOMPARE(tags[3], 1.f); // PAD
        QCOMPARE(z[0], 5.f);
        double lo = 0, hi = 0;
        QVERIFY(layer.cellAttributeRange("mannings", &lo, &hi));
        QCOMPARE(float(lo), 0.01f);
        QCOMPARE(float(hi), 0.10f);
        QVERIFY(layer.cellAttributeValues("no.such.key").isEmpty());
        QVERIFY(layer.edgeAttributeValues("no.such.key").isEmpty());
        QVERIFY(!layer.vertexAttributeRange("no.such.key", &lo, &hi));
        // An attribute edit invalidates every domain's entries.
        QVERIFY(layer.applyMeshTriangleMannings(0, 0.05));
        QCOMPARE(layer.cellAttributeValues("mannings")[0], 0.05f);
    }

    /*! A shared vertex averages its cells' values by area; a cell without a value is skipped;
     *  a vertex no finite cell touches is NaN. */
    void cornerValues_areaWeighted_nanWhereNoData()
    {
        SWMM2DMeshLayer layer(weightedMesh(), QStringLiteral("corners.2dm"));
        const QVector<float> &corners = layer.cellAttributeCornerValues("mannings");
        QCOMPARE(corners.size(), 9);
        // Cell A = vertices 0, 1, 2: its own vertex 0 is 0.01; the shared vertices 1 and 2 are
        // (0.01 * 8 + 0.03 * 2) / 10 = 0.014.
        QCOMPARE(corners[0], 0.01f);
        QCOMPARE(corners[1], 0.014f);
        QCOMPARE(corners[2], 0.014f);
        // Cell B = vertices 1, 3, 2: vertex 3 is B's alone.
        QCOMPARE(corners[3], 0.014f);
        QCOMPARE(corners[4], 0.03f);
        QCOMPARE(corners[5], 0.014f);
        // Cell C = vertices 0, 2, 4: vertex 4 touches no finite cell.
        QCOMPARE(corners[6], 0.01f);
        QCOMPARE(corners[7], 0.014f);
        QVERIFY(std::isnan(corners[8]));
        const QVector<double> samples = layer.cellAttributeCornerSamples("mannings");
        QCOMPARE(samples.size(), 4); // five vertices, one without data
        QVERIFY(layer.cellAttributeCornerValues("no.such.key").isEmpty());
        // A quad splits into two scene triangles that share the cell's corner values.
        mesh::MeshResult quad = stripMesh();
        mesh::MeshTriangle q;
        q.v0 = 0, q.v1 = 1, q.v2 = 4, q.v3 = 3;
        q.mannings = 0.02;
        quad.triangles = {q, quad.triangles[2], quad.triangles[3]};
        SWMM2DMeshLayer quadLayer(quad, QStringLiteral("quad.2dm"));
        const QVector<float> &qc = quadLayer.cellAttributeCornerValues("mannings");
        QCOMPARE(quadLayer.cellAttributeValues("mannings").size(), 4);
        QCOMPARE(qc.size(), 12);
        // Vertices 0 and 3 belong to the quad alone, so 0.02 appears among its six corners
        // whichever diagonal splits it; vertices 1 and 4 average with the right triangles.
        QVERIFY(countEqual(qc.mid(0, 6), 0.02) >= 2);
        QVERIFY(countEqual(qc.mid(0, 6), 0.02) <= 4);
    }

    /*! Lengths, the boundary flag, the terrain slope and the BC fields per unique edge. */
    void edgeValues_bcFieldsAndGeometry()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("edges.2dm"));
        const QVector<float> &lengths = layer.edgeAttributeValues("Length");
        QCOMPARE(lengths.size(), 9);
        QCOMPARE(countEqual(lengths, 1.0), 7);
        QCOMPARE(countEqual(lengths, std::sqrt(2.0)), 2);
        const QVector<float> &boundary = layer.edgeAttributeValues("Boundary");
        QCOMPARE(boundary.size(), 9);
        QCOMPARE(countEqual(boundary, 1.0), 6);
        QCOMPARE(layer.edgeAttributeCategoryNames("Boundary").size(), 2);
        QCOMPARE(countEqual(layer.edgeAttributeValues("terrainSlope"), 0.0), 9);
        QCOMPARE(countEqual(layer.edgeAttributeValues("conveyance"), 1.0), 9);
        // Before any boundary condition: every edge is a wall; the stage reads no value.
        QCOMPARE(countEqual(layer.edgeAttributeValues("bcType"), 0.0), 9);
        QCOMPARE(countFinite(layer.edgeAttributeValues("head")), 0);
        // Cell 2 = {1, 2, 5}: its local edge 0 joins v1 and v2 of the cell (vertices 2 and 5),
        // the right boundary, so the scene edge resolves to this one slot.
        QVector<mesh::MeshEdgeBC> &bcs = layer.edgeBCsMutable();
        QVERIFY(bcs.size() >= mesh::edgeSlot(2, 0) + 1);
        mesh::MeshEdgeBC &bc = bcs[mesh::edgeSlot(2, 0)];
        bc.type = mesh::MeshBCTypes::Type::SpecifiedStageConst;
        bc.head = 12.5;
        bc.group = QStringLiteral("G1");
        const QVector<float> &types = layer.edgeAttributeValues("bcType");
        QCOMPARE(countEqual(types, 2.0), 1);
        QCOMPARE(countEqual(types, 0.0), 8);
        const QStringList typeNames = layer.edgeAttributeCategoryNames("bcType");
        QCOMPARE(typeNames.size(), 7);
        QCOMPARE(typeNames[2],
                 mesh::MeshBCTypes::label(mesh::MeshBCTypes::Type::SpecifiedStageConst));
        const QVector<float> &heads = layer.edgeAttributeValues("head");
        QCOMPARE(countFinite(heads), 1);
        QCOMPARE(countEqual(heads, 12.5), 1);
        double lo = 0, hi = 0;
        QVERIFY(layer.edgeAttributeRange("head", &lo, &hi));
        QCOMPARE(lo, 12.5);
        QCOMPARE(hi, 12.5);
        QCOMPARE(layer.edgeAttributeCategoryNames("group"), QStringList{QStringLiteral("G1")});
        QCOMPARE(countEqual(layer.edgeAttributeValues("group"), 0.0), 1);
        QCOMPARE(countFinite(layer.edgeAttributeValues("group")), 1);
        QCOMPARE(countFinite(layer.edgeAttributeValues("tseries")), 0); // not a TS type
        QVERIFY(layer.edgeAttributeSamples("Length").size() == 9);

        // Reviewable dump of every edge key.
        QFile csv(QDir(outputDir()).filePath(QStringLiteral("strip_edge_values.csv")));
        QVERIFY(csv.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&csv);
        out << "key";
        for (int i = 0; i < 9; ++i)
            out << ",e" << i;
        out << "\n";
        for (const MeshAttribute &a : OpenSWMM::Render::meshEdgeAttributes()) {
            out << QString::fromUtf8(a.key);
            for (float v : layer.edgeAttributeValues(a.key))
                out << "," << v;
            out << "\n";
        }
    }

    /*! Elevation, markers, tags, coupled nodes and coupling coefficients per vertex. */
    void vertexValues_categories()
    {
        mesh::MeshResult m = stripMesh();
        m.vertices[0].tag = QStringLiteral("A");
        m.vertices[3].tag = QStringLiteral("A");
        m.vertices[5].tag = QStringLiteral("B");
        m.vertices[2].marker = 7;
        m.vertices[4].coupledNode = QStringLiteral("J1");
        m.vertices[4].couplingCd = 0.5;
        m.vertices[4].couplingArea = 2.5;
        SWMM2DMeshLayer layer(m, QStringLiteral("vertices.2dm"));
        QCOMPARE(countEqual(layer.vertexAttributeValues("z"), 5.0), 6);
        const QVector<float> &tags = layer.vertexAttributeValues("tag");
        QCOMPARE(layer.vertexAttributeCategoryNames("tag"),
                 (QStringList{QStringLiteral("A"), QStringLiteral("B")}));
        QCOMPARE(tags.size(), 6);
        QCOMPARE(tags[0], 0.f);
        QCOMPARE(tags[3], 0.f);
        QCOMPARE(tags[5], 1.f);
        QVERIFY(std::isnan(tags[1]));
        QCOMPARE(layer.vertexAttributeCategoryNames("Marker"),
                 (QStringList{QStringLiteral("0"), QStringLiteral("7")}));
        QCOMPARE(layer.vertexAttributeValues("Marker")[2], 1.f);
        QCOMPARE(layer.vertexAttributeCategoryNames("coupledNode"),
                 QStringList{QStringLiteral("J1")});
        QCOMPARE(countFinite(layer.vertexAttributeValues("coupledNode")), 1);
        const QVector<float> &cd = layer.vertexAttributeValues("couplingCd");
        QCOMPARE(countFinite(cd), 1);
        QCOMPARE(cd[4], 0.5f);
        QCOMPARE(layer.vertexAttributeValues("couplingArea")[4], 2.5f);
        // A vertex tag edit reaches the cache.
        QVERIFY(layer.applyMeshVertexTag(1, QStringLiteral("B")));
        QCOMPARE(layer.vertexAttributeValues("tag")[1], 1.f);
        double lo = 0, hi = 0;
        QVERIFY(layer.vertexAttributeRange("couplingCd", &lo, &hi));
        QCOMPARE(lo, 0.5);
    }

    /*! The contour builders skip a triangle with a NaN corner instead of drawing through it. */
    void marchingTriangles_skipsNaNCorners()
    {
        struct Tri {
            QPointF a, b, c;
            double v0, v1, v2;
        };
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const std::vector<Tri> tris{{{0, 0}, {1, 0}, {0, 1}, 0.0, 1.0, nan},
                                    {{1, 0}, {1, 1}, {0, 1}, 0.0, 1.0, 2.0}};
        const auto extract = [](const Tri &t, QPointF &p0, QPointF &p1, QPointF &p2, double &v0,
                                double &v1, double &v2) {
            p0 = t.a, p1 = t.b, p2 = t.c;
            v0 = t.v0, v1 = t.v1, v2 = t.v2;
        };
        const std::vector<double> levels{0.5, 1.5};
        const auto segments = OpenSWMM::Contour::marchingTriangles(tris, levels, extract);
        QCOMPARE(int(segments.size()), 2); // both levels cross the finite triangle only
        const auto bands = OpenSWMM::Contour::marchingTrianglesIsobands(tris, levels, extract);
        for (const auto &band : bands)
            for (const QPointF &p : band.verts)
                QVERIFY(p.x() >= 0.0 && p.y() >= 0.0);
        QVERIFY(!bands.empty());
        const auto flat = OpenSWMM::Contour::flatTriangleBands(tris, levels, extract);
        QCOMPARE(int(flat.size()), 1);
    }
};

QTEST_MAIN(TestMeshAttributeProviders)
#include "test_meshattributeproviders.moc"
