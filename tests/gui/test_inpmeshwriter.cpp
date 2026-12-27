/**
 * @file      test_inpmeshwriter.cpp
 * @brief     Tests for inpmeshwriter.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Slice AU — QtTest coverage for InpMeshWriter. Verifies external + inline
 * modes, [2D_MESH_FILE] reference patching, idempotent rewrites, and
 * tag-vs-index emission in the coupling maps.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include <cmath>
#include <QtTest>
#include <QDir>
#include <QFile>
#include <QPointF>
#include <QString>
#include <QTemporaryDir>

#include "mesh/inpmeshreader.h"
#include "mesh/inpmeshwriter.h"
#include "mesh/meshbctype.h"
#include "mesh/meshcellgeom.h"
#include "mesh/meshresult.h"

using namespace mesh;

namespace
{
// Keep fixtures and failure outputs under a reviewable repository/build path.
// Unique case directories permit repeat runs without consuming prior evidence.
class ReviewableTestDir : public QTemporaryDir
{
public:
    /**
     *
     * @brief Create a uniquely named fixture directory and disable automatic deletion so outputs
     * remain reviewable.
     * Callers must check isValid(); failure does not throw or create a usable directory.
     *
     */
    ReviewableTestDir() : QTemporaryDir(outputTemplate()) { setAutoRemove(false); }

private:
    /**
     *
     * @brief Request the mesh-writer evidence root and build the per-case unique directory
     * template.
     * @return Owned current-test-name plus six-X template beneath
     * SWMMVIS_MESH_WRITER_TEST_OUTPUT or relative test_inpmeshwriter_output. Root
     * creation is unchecked; QTemporaryDir handles unique allocation in the constructor.
     *
     */
    static QString outputTemplate()
    {
        const QString root = qEnvironmentVariable("SWMMVIS_MESH_WRITER_TEST_OUTPUT",
                                                  QStringLiteral("test_inpmeshwriter_output"));
        QDir().mkpath(root);
        return QDir(root).filePath(QString::fromLatin1(QTest::currentTestFunction()) +
                                   QStringLiteral("-XXXXXX"));
    }
};
}

class TestInpMeshWriter : public QObject
{
    Q_OBJECT

private:
    /*! Build a tiny mesh — 4 vertices, 2 triangles forming a square split
     *  along one diagonal. Vertex 0 carries a tag "J1" so it can act as a
     *  coupling vertex via tag form; vertex 1 stays untagged so it tests
     *  the index form. */
    /**
     *
     * @brief Build the detached four-vertex/two-triangle square fixture.
     * @return Owned valid mesh spanning zero..100 in local horizontal units, vertex
     * zero tag J1, first cell tag subcatch_S1 and unset cell roughness. Does not load
     * a model, assign couplings or create files.
     *
     */
    static MeshResult sampleMesh()
    {
        MeshResult m;
        m.ok = true;
        m.vertices.append({QPointF(0, 0), 1.0, 1, "J1"});
        m.vertices.append({QPointF(100, 0), 1.5, 0, ""});
        m.vertices.append({QPointF(100, 100), 2.0, 0, ""});
        m.vertices.append({QPointF(0, 100), 1.2, 0, ""});
        // v3 sits between v2 and tag since the tri-quad model landed —
        // designate it (-1 = triangle) rather than relying on position.
        m.triangles.append({0, 1, 2, -1, "subcatch_S1"});
        m.triangles.append({0, 2, 3, -1, ""});
        return m;
    }

    /*! Mixed mesh — a 2x1 strip of unit squares: the left square split
     *  into two triangles, the right square a single quad (cell 2, the
     *  engine's triangles-first order). Quad (1,2,5,4): edge 0 = (2,5),
     *  edge 1 = (5,4), edge 2 = (4,1) shared with triangle 0's edge 0,
     *  edge 3 = (1,2) on the bottom boundary. */
    /**
     *
     * @brief Build the detached six-vertex mixed strip with triangles before its quad.
     * @return Owned valid two-by-one local-coordinate mesh, left/street tags and
     * quad initial depth 0.25 in authored depth units. No engine ownership or IO.
     *
     */
    static MeshResult mixedMesh()
    {
        MeshResult m;
        m.ok = true;
        m.vertices.append({QPointF(0, 0), 1.0, 0, ""});
        m.vertices.append({QPointF(1, 0), 1.1, 0, ""});
        m.vertices.append({QPointF(2, 0), 1.2, 0, ""});
        m.vertices.append({QPointF(0, 1), 1.3, 0, ""});
        m.vertices.append({QPointF(1, 1), 1.4, 0, ""});
        m.vertices.append({QPointF(2, 1), 1.5, 0, ""});
        m.triangles.append({0, 1, 4, -1, "left"});
        m.triangles.append({0, 4, 3, -1, ""});
        m.triangles.append({1, 2, 5, 4, "street"});
        m.triangles[2].initDepth = 0.25;
        return m;
    }

    /*! Two quads (0,1,4,3) and (1,2,5,4) sharing edge (1,4): quad 0's edge 0
     *  and quad 1's edge 2. */
    /**
     *
     * @brief Build the detached two-quad strip sharing vertex pair one/four.
     * @return Owned mesh reusing mixedMesh vertices with cell edge-zero/edge-two
     * neighbor slots; no triangles or coupling assignments.
     *
     */
    static MeshResult quadPairMesh()
    {
        MeshResult m = mixedMesh();
        m.triangles.clear();
        m.triangles.append({0, 1, 4, 3, ""});
        m.triangles.append({1, 2, 5, 4, ""});
        return m;
    }

    /**
     *
     * @brief Build vertex/cell coupling identities and a first-cell roughness override.
     * @return Owned maps: vertices zero/one to J1/J2, cell zero to S1 and roughness
     * 0.025. Names are fixture strings without validating model existence; no writes.
     *
     */
    static CouplingMap sampleCoupling()
    {
        CouplingMap c;
        c.vertexToNode.insert(0, "J1"); // by tag (vertex 0 has tag "J1")
        c.vertexToNode.insert(1, "J2"); // by index (vertex 1 untagged)
        c.triangleToNode.insert(0, "S1");
        c.triangleMannings.insert(0, 0.025); // override default
        // triangle 1 uses the writer's default Manning's n
        return c;
    }

    /*! Minimum-viable .inp body — just a TITLE + OPTIONS block. */
    /**
     *
     * @brief Build the minimal existing project text used by writer fixtures.
     * @return Owned TITLE/OPTIONS deck declaring CFS; not a complete runnable model
     * and not saved by this helper.
     *
     */
    static QString sampleInpText()
    {
        return QStringLiteral("[TITLE]\nDemo\n\n[OPTIONS]\nFLOW_UNITS  CFS\n\n");
    }

private slots:
    /**
     *
     * @brief Register fourteen numeric persistence fields against external-write,
     * sequential-patch and combined-patch modes.
     *
     */
    void numericPrecision_data()
    {
        QTest::addColumn<int>("field");
        QTest::addColumn<int>("mode");
        const char *fields[] = {"close-vertices",    "elevation",          "roughness",
                                "initial-depth",     "vertex-coefficient", "vertex-area",
                                "cell-coefficient",  "cell-area",          "infiltration-rate",
                                "infiltration-step", "boundary-stage",     "boundary-slope",
                                "boundary-flow",     "conveyance"};
        for (int i = 0; i < int(std::size(fields)); ++i) {
            QTest::newRow(qPrintable(QString::fromLatin1(fields[i]) + "-write")) << i << 0;
            QTest::newRow(qPrintable(QString::fromLatin1(fields[i]) + "-patch")) << i << 1;
            QTest::newRow(qPrintable(QString::fromLatin1(fields[i]) + "-combined")) << i << 2;
        }
    }

    /**
     *
     * @brief Require each finite numeric field to round-trip by exact double equality, including
     * nearby projected vertices and nextafter conveyance.
     * Consumes field/mode; patch modes repeat twice from original working values.
     * Writes persistent unique-case input/mesh fixtures; seed-deck write count is unchecked.
     *
     */
    void numericPrecision()
    {
        QFETCH(int, field);
        QFETCH(int, mode);
        const bool patch = mode != 0;
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inp = dir.filePath("project.inp");
        const QString file = dir.filePath("mesh.2dm");
        QFile deck(inp);
        QVERIFY(deck.open(QIODevice::WriteOnly));
        deck.write("[OPTIONS]\nFLOW_UNITS CMS\n");
        deck.close();
        auto m = mixedMesh();
        for (auto &v : m.vertices)
            v.xy += QPointF(1000000, 4500000);
        CouplingMap coupling;
        QVector<MeshEdgeBC> bcs(edgeSlotCount(m.triangles.size()));
        auto &bc = bcs[edgeSlot(2, 3)];
        double expected = 0.12345678901234567;
        switch (field) {
        case 0:
            expected = m.vertices[1].xy.x() + 0.0000001;
            m.vertices[2].xy.setX(expected);
            m.vertices[5].xy.setX(expected);
            break;
        case 1:
            expected = -123.12345678901234;
            m.vertices[0].z = expected;
            break;
        case 2:
            expected = 0.000012345678901234567;
            m.triangles[2].mannings = expected;
            coupling.triangleMannings.insert(2, expected);
            break;
        case 3:
            expected = 0.000012345678901234567;
            m.triangles[2].initDepth = expected;
            break;
        case 4:
        case 5:
            m.vertices[0].coupledNode = "J1";
            coupling.vertexToNode.insert(0, "J1");
            if (field == 4)
                m.vertices[0].couplingCd = expected;
            else
                m.vertices[0].couplingArea = expected;
            break;
        case 6:
        case 7:
            m.cellCouplings.append(
                {2, "J1", field == 6 ? expected : 0.65, field == 7 ? expected : 2.0});
            break;
        case 8: {
            InfilRow row;
            row.method = InfilMethod::Constant;
            row.p[0] = expected;
            m.infilOverrides.insert(2, row);
            m.infilDefaults.append({"*", row});
            break;
        }
        case 9:
            expected = 60.00000012345679;
            m.infilOptions.infilStep = expected;
            break;
        case 10:
            expected = 123.12345678901234;
            bc.type = MeshBCTypes::Type::SpecifiedStageConst;
            bc.head = expected;
            break;
        case 11:
            bc.type = MeshBCTypes::Type::NormalFlow;
            bc.slope = expected;
            break;
        case 12:
            expected = -0.12345678901234567;
            bc.type = MeshBCTypes::Type::SpecifiedFlowConst;
            bc.flow = expected;
            break;
        case 13:
            expected = std::nextafter(1.0, 0.0);
            bc.conveyance = expected;
            break;
        }
        QString err;
        QVERIFY2(InpMeshWriter::writeExternal(inp, file, m, coupling, bcs, 0.035, &err),
                 qPrintable(err));
        if (patch) {
            // Start from the serialized file, then patch the original working
            // values twice. Tests must not accept the first save's rounding.
            for (int repeat = 0; repeat < 2; ++repeat) {
                if (mode == 2) {
                    QVERIFY2(InpMeshWriter::patchMeshSections(file, m, bcs, &err), qPrintable(err));
                } else {
                    QVERIFY2(InpMeshWriter::patchAttributeSections(file, m, &err), qPrintable(err));
                    QVERIFY2(InpMeshWriter::patchBCSections(file, m, bcs, &err), qPrintable(err));
                }
            }
        }
        const auto back = InpMeshReader::read(patch ? file : inp);
        QVERIFY2(back.hasMesh, qPrintable(back.errorMsg));
        double actual = 0;
        switch (field) {
        case 0:
            actual = back.mesh.vertices[2].xy.x();
            QVERIFY(actual > back.mesh.vertices[1].xy.x());
            break;
        case 1:
            actual = back.mesh.vertices[0].z;
            break;
        case 2:
            actual = back.mesh.triangles[2].mannings;
            break;
        case 3:
            actual = back.mesh.triangles[2].initDepth;
            break;
        case 4:
            actual = back.mesh.vertices[0].couplingCd;
            break;
        case 5:
            actual = back.mesh.vertices[0].couplingArea;
            break;
        case 6:
        case 7:
            QCOMPARE(back.mesh.cellCouplings.size(), 1);
            actual = field == 6 ? back.mesh.cellCouplings[0].cd : back.mesh.cellCouplings[0].area;
            break;
        case 8:
            QCOMPARE(back.mesh.infilDefaults.size(), 1);
            QVERIFY(back.mesh.infilDefaults[0].row.p[0] == expected);
            actual = back.mesh.infilOverrides.value(2).p[0];
            break;
        case 9:
            actual = back.mesh.infilOptions.infilStep;
            break;
        case 10:
            actual = back.edgeBCs[edgeSlot(2, 3)].head;
            break;
        case 11:
            actual = back.edgeBCs[edgeSlot(2, 3)].slope;
            break;
        case 12:
            actual = back.edgeBCs[edgeSlot(2, 3)].flow;
            break;
        case 13:
            actual = back.edgeBCs[edgeSlot(2, 3)].conveyance;
            break;
        }
        // QCOMPARE(double,double) allows a fuzzy tolerance; persistence must
        // recover the original finite double, not a nearby rounded value.
        QVERIFY2(actual == expected,
                 qPrintable(QString("%1 != %2").arg(actual, 0, 'g', 17).arg(expected, 0, 'g', 17)));
    }

    /**
     *
     * @brief Require geometry and both coupling-map sections, fixture tags and roughness override
     * to appear in generated text.
     *
     */
    void buildSectionText_includesAllFour()
    {
        const QString text = InpMeshWriter::buildSectionText(sampleMesh(), sampleCoupling());
        QVERIFY(text.contains("[2D_VERTICES]"));
        QVERIFY(text.contains("[2D_TRIANGLES]"));
        QVERIFY(text.contains("[2D_VERTEX_NODE_MAP]"));
        QVERIFY(text.contains("[2D_TRIANGLE_NODE_MAP]"));
        // Vertex 0 has tag "J1"; should appear in the vertices section.
        QVERIFY(text.contains("J1"));
        // Triangle 0 has tag "subcatch_S1"; should appear in the triangles.
        QVERIFY(text.contains("subcatch_S1"));
        // Manning's override (0.025) survived.
        QVERIFY(text.contains("0.0250") || text.contains("0.025"));
    }

    /*! INIT_DEPTH sits between MANNINGS_N and TAG; the column is emitted for
     *  EVERY row whenever any triangle carries a depth or a tag, so a numeric
     *  5th token always means INIT_DEPTH on re-read. */
    /**
     *
     * @brief Require all triangle rows to emit numeric depth before tag when any row has
     * depth/tag metadata.
     *
     */
    void buildSectionText_initDepthPrecedesTag()
    {
        MeshResult m = sampleMesh();
        m.triangles[0].initDepth = 0.25;
        const QString text = InpMeshWriter::buildSectionText(m, sampleCoupling());

        const int sec = text.indexOf("[2D_TRIANGLES]");
        QVERIFY(sec >= 0);
        int end = text.indexOf("\n[", sec + 1);
        if (end < 0)
            end = text.size();
        const QString block = text.mid(sec, end - sec);
        QVERIFY(block.contains("INIT_DEPTH"));

        bool sawDepthThenTag = false, allRowsHaveDepth = true;
        for (const QString &line : block.split('\n')) {
            const QString t = line.trimmed();
            if (t.isEmpty() || t.startsWith(";;") || t.startsWith('['))
                continue;
            const QStringList tok = t.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
            if (tok.size() < 5) {
                allRowsHaveDepth = false;
                continue;
            }
            bool okd = false;
            tok[4].toDouble(&okd);
            if (!okd)
                allRowsHaveDepth = false;
            if (okd && tok[4].toDouble() == 0.25 && tok.size() >= 6 &&
                tok[5] == QStringLiteral("subcatch_S1"))
                sawDepthThenTag = true;
        }
        QVERIFY2(allRowsHaveDepth, qPrintable(block));
        QVERIFY2(sawDepthThenTag, qPrintable(block));
    }

    /**
     *
     * @brief Require vertex coupling text to retain explicit coefficient/area and materialized
     * default values for the fixture map.
     *
     */
    /*! [2D_INITIAL_HGL]: absent when no cell carries an HGL, one `*` row when
     *  every cell shares one, otherwise a row per prescribed cell — and the
     *  text reads back to the same per-cell values. */
    void buildSectionText_initialHgl()
    {
        MeshResult m = sampleMesh();
        QVERIFY(m.triangles.size() >= 2);
        const QString sec = QStringLiteral("[2D_INITIAL_HGL]");
        QVERIFY(!InpMeshWriter::buildSectionText(m, sampleCoupling()).contains(sec));

        for (MeshTriangle &t : m.triangles)
            t.initHgl = 12.5;
        const QString uniform = InpMeshWriter::buildSectionText(m, sampleCoupling());
        QVERIFY(uniform.contains(sec));
        QVERIFY2(uniform.mid(uniform.indexOf(sec)).contains(QStringLiteral("*  12.5")),
                 qPrintable(uniform));

        m.triangles[0].initHgl = std::numeric_limits<double>::quiet_NaN();
        m.triangles[1].initHgl = -0.75;
        const QString partial = InpMeshWriter::buildSectionText(m, sampleCoupling());
        const QString body = partial.mid(partial.indexOf(sec));
        QVERIFY2(!body.contains(QLatin1Char('*')), qPrintable(body));
        QVERIFY2(body.contains(QStringLiteral("1  -0.75")), qPrintable(body));

        const QString dir = QCoreApplication::applicationDirPath() + "/inpmeshwriter_hgl";
        QVERIFY(QDir().mkpath(dir));
        const QString path = dir + "/partial.inp";
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(partial.toUtf8());
        f.close();
        const auto back = InpMeshReader::read(path);
        QVERIFY2(back.errorMsg.isEmpty(), qPrintable(back.errorMsg));
        QCOMPARE(back.mesh.triangles.size(), m.triangles.size());
        for (int i = 0; i < m.triangles.size(); ++i) {
            if (std::isnan(m.triangles[i].initHgl))
                QVERIFY(std::isnan(back.mesh.triangles[i].initHgl));
            else
                QCOMPARE(back.mesh.triangles[i].initHgl, m.triangles[i].initHgl);
        }
    }

    /*! [2D_INITIAL_VELOCITY]: absent while every cell is at rest, otherwise one `CELL U V` row
     *  per moving cell. A later attribute patch replaces the file's section rather than adding
     *  a second one, and drops it once every cell is back at rest. */
    void initialVelocity_buildAndPatchRoundTrip()
    {
        MeshResult m = sampleMesh();
        QVERIFY(m.triangles.size() >= 2);
        const QString sec = QStringLiteral("[2D_INITIAL_VELOCITY]");
        QVERIFY(!InpMeshWriter::buildSectionText(m, sampleCoupling()).contains(sec));

        m.triangles[1].initU = 0.5;
        m.triangles[1].initV = -0.25;
        const QString text = InpMeshWriter::buildSectionText(m, sampleCoupling());
        const QString body = text.mid(text.indexOf(sec));
        QVERIFY2(text.contains(sec), qPrintable(text));
        QVERIFY2(body.contains(QStringLiteral("1  0.5  -0.25")), qPrintable(body));
        QVERIFY2(!body.contains(QStringLiteral("\n0  ")), qPrintable(body)); // cell 0 is at rest

        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("velocity.inp");
        const QString meshPath = dir.filePath("velocity.2dm");
        {
            QFile inp(inpPath);
            QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
            inp.write("[TITLE]\nVelocity\n\n[OPTIONS]\nFLOW_UNITS  CMS\n\n");
        }
        QVERIFY(InpMeshWriter::writeExternal(inpPath, meshPath, m, sampleCoupling(), 0.035));
        InpMeshReadResult r = InpMeshReader::read(inpPath);
        QVERIFY2(r.errorMsg.isEmpty(), qPrintable(r.errorMsg));
        QCOMPARE(r.mesh.triangles[0].initU, 0.0);
        QCOMPARE(r.mesh.triangles[1].initU, 0.5);
        QCOMPARE(r.mesh.triangles[1].initV, -0.25);

        // Move the velocity to cell 0 only: the patched file must not keep cell 1's row.
        MeshResult edited = r.mesh;
        edited.triangles[1].initU = edited.triangles[1].initV = 0.0;
        edited.triangles[0].initU = 1.0 / 3.0;
        QString err;
        QVERIFY2(InpMeshWriter::patchAttributeSections(meshPath, edited, &err), qPrintable(err));
        r = InpMeshReader::read(inpPath);
        QVERIFY2(r.errorMsg.isEmpty(), qPrintable(r.errorMsg));
        QCOMPARE(r.mesh.triangles[0].initU, 1.0 / 3.0); // full precision survives
        QCOMPARE(r.mesh.triangles[0].initV, 0.0);
        QCOMPARE(r.mesh.triangles[1].initU, 0.0);
        QCOMPARE(r.mesh.triangles[1].initV, 0.0);

        // Back at rest everywhere: the section goes.
        edited.triangles[0].initU = 0.0;
        QVERIFY2(InpMeshWriter::patchAttributeSections(meshPath, edited, &err), qPrintable(err));
        QFile f(meshPath);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        QVERIFY(!QString::fromUtf8(f.readAll()).contains(sec, Qt::CaseInsensitive));
    }

    void buildSectionText_vertexMapCarriesCdArea()
    {
        MeshResult m = sampleMesh();
        m.vertices[1].couplingCd = 0.7;
        m.vertices[1].couplingArea = 2.0;
        const QString text = InpMeshWriter::buildSectionText(m, sampleCoupling());

        // Extract the vertex-node-map block.
        const int sec = text.indexOf("[2D_VERTEX_NODE_MAP]");
        QVERIFY(sec >= 0);
        int end = text.indexOf("\n[", sec + 1);
        if (end < 0)
            end = text.size();
        const QString block = text.mid(sec, end - sec);

        bool v1HasCdArea = false, v0HasDefaults = false;
        const QStringList lines = block.split('\n');
        for (const QString &line : lines) {
            const QString t = line.trimmed();
            if (t.isEmpty() || t.startsWith(";;") || t.startsWith('['))
                continue;
            const QStringList tok = t.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
            if (tok.size() < 4)
                continue;
            if (tok[1] == "J2" && tok[2].toDouble() == 0.7 && tok[3].toDouble() == 2.0)
                v1HasCdArea = true;
            if (tok[1] == "J1" && tok[2].toDouble() == 0.65 && tok[3].toDouble() == 1.0)
                v0HasDefaults = true;
        }
        QVERIFY2(v1HasCdArea, qPrintable(block));
        QVERIFY2(v0HasDefaults, qPrintable(block));
    }

    // 1D2D fine-scale coupling G5/G6: a row that does not author CD / AREA is
    // written without the token (the engine then applies COUPLING_CD / the
    // node's structure) and reads back unauthored; an authored AREA keeps
    // its CD column. Saves therefore stop turning defaults into overrides.
    /**
     *
     * @brief Require absent coupling coefficient/area to stay unauthored and explicit values to
     * survive external write/read.
     * The local row lookup borrows generated text and an exact node name, returning
     * the first whitespace-tokenized matching row or an empty list. Fixture files persist.
     *
     */
    void unauthoredCouplingTokensRoundTrip()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inp = dir.filePath("project.inp");
        const QString file = dir.filePath("mesh.2dm");
        QFile deck(inp);
        QVERIFY(deck.open(QIODevice::WriteOnly));
        deck.write("[OPTIONS]\nFLOW_UNITS CMS\n");
        deck.close();
        auto m = mixedMesh();
        CouplingMap coupling;
        m.vertices[0].coupledNode = "J1";
        coupling.vertexToNode.insert(0, "J1");
        m.vertices[0].couplingCdSet = m.vertices[0].couplingAreaSet = false;
        m.vertices[1].coupledNode = "J2";
        coupling.vertexToNode.insert(1, "J2");
        m.vertices[1].couplingCd = 0.7;
        m.vertices[1].couplingAreaSet = false;
        mesh::CellCoupling bare{2, "J3", 0.65, 2.0};
        bare.cdSet = bare.areaSet = false;
        mesh::CellCoupling areaOnly{2, "J4", 0.65, 3.5};
        areaOnly.cdSet = false;
        m.cellCouplings = {bare, areaOnly};

        const QString text = InpMeshWriter::buildSectionText(m, coupling);
        auto rowOf = [&](const QString &node) {
            for (const QString &line : text.split('\n')) {
                const QStringList tok =
                    line.trimmed().split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
                if (tok.size() >= 2 && tok[1] == node)
                    return tok;
            }
            return QStringList{};
        };
        QCOMPARE(rowOf("J1").size(), 2);
        QCOMPARE(rowOf("J2").size(), 3);
        QCOMPARE(rowOf("J2")[2].toDouble(), 0.7);
        QCOMPARE(rowOf("J3").size(), 2);
        QCOMPARE(rowOf("J4").size(), 4);
        QCOMPARE(rowOf("J4")[2], QStringLiteral("*"));

        QVector<MeshEdgeBC> bcs(edgeSlotCount(m.triangles.size()));
        QString err;
        QVERIFY2(InpMeshWriter::writeExternal(inp, file, m, coupling, bcs, 0.035, &err),
                 qPrintable(err));
        const auto back = InpMeshReader::read(inp);
        QVERIFY2(back.hasMesh, qPrintable(back.errorMsg));
        QVERIFY(!back.mesh.vertices[0].couplingCdSet && !back.mesh.vertices[0].couplingAreaSet);
        QVERIFY(back.mesh.vertices[1].couplingCdSet && !back.mesh.vertices[1].couplingAreaSet);
        QCOMPARE(back.mesh.vertices[1].couplingCd, 0.7);
        QCOMPARE(back.mesh.cellCouplings.size(), 2);
        QVERIFY(!back.mesh.cellCouplings[0].cdSet && !back.mesh.cellCouplings[0].areaSet);
        QVERIFY(!back.mesh.cellCouplings[1].cdSet);
        QVERIFY(back.mesh.cellCouplings[1].areaSet);
        QCOMPARE(back.mesh.cellCouplings[1].area, 3.5);
    }

    /**
     *
     * @brief Require an empty coupling map to omit both map sections while retaining
     * vertex/triangle geometry.
     *
     */
    void buildSectionText_emptyVertexMap_omitsSection()
    {
        CouplingMap c; // no entries at all
        const QString text = InpMeshWriter::buildSectionText(sampleMesh(), c);
        QVERIFY(text.contains("[2D_VERTICES]"));
        QVERIFY(text.contains("[2D_TRIANGLES]"));
        QVERIFY(!text.contains("[2D_VERTEX_NODE_MAP]"));
        QVERIFY(!text.contains("[2D_TRIANGLE_NODE_MAP]"));
    }

    /*! External mode: writes .2dm next to .inp + injects [2D_MESH_FILE]. */
    /**
     *
     * @brief Require external mode to write a sibling project.2dm and replace inline geometry
     * with a mesh-file reference while retaining OPTIONS.
     * Uses a persistent unique-case directory and does not run the model.
     *
     */
    void writeExternal_basic()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("project.inp");
        QFile inp(inpPath);
        QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
        inp.write(sampleInpText().toUtf8());
        inp.close();

        QString err;
        const bool ok = InpMeshWriter::writeExternal(inpPath, /*meshFilePath=*/"", sampleMesh(),
                                                     sampleCoupling(), 0.035, &err);
        QVERIFY2(ok, qPrintable(err));

        // Sibling .2dm exists and contains the four sections.
        const QString meshPath = dir.filePath("project.2dm");
        QVERIFY(QFile::exists(meshPath));
        QFile mf(meshPath);
        QVERIFY(mf.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString meshText = QString::fromUtf8(mf.readAll());
        QVERIFY(meshText.contains("[2D_VERTICES]"));
        QVERIFY(meshText.contains("[2D_TRIANGLES]"));

        // .inp now has [2D_MESH_FILE] FILE project.2dm; original [OPTIONS]
        // preserved.
        QFile in2(inpPath);
        QVERIFY(in2.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString inpText = QString::fromUtf8(in2.readAll());
        QVERIFY(inpText.contains("[OPTIONS]"));
        QVERIFY(inpText.contains("[2D_MESH_FILE]"));
        QVERIFY(inpText.contains("FILE"));
        QVERIFY(inpText.contains("project.2dm"));
        // No inlined 2D-data sections in the .inp.
        QVERIFY(!inpText.contains("[2D_VERTICES]"));
        QVERIFY(!inpText.contains("[2D_TRIANGLES]"));
    }

    /*! External writes the path relative to the .inp directory when both
     *  are siblings (portable when copied as a unit). */
    /**
     *
     * @brief Require sibling external mesh references to use project.2dm without leaking the
     * absolute fixture-directory path.
     *
     */
    void writeExternal_relativePath()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("project.inp");
        QFile inp(inpPath);
        QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
        inp.write(sampleInpText().toUtf8());
        inp.close();

        QString err;
        QVERIFY(InpMeshWriter::writeExternal(inpPath, /*meshFilePath=*/"", sampleMesh(),
                                             sampleCoupling(), 0.035, &err));

        QFile in2(inpPath);
        QVERIFY(in2.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString inpText = QString::fromUtf8(in2.readAll());
        // No absolute path leaked.
        QVERIFY(!inpText.contains(dir.path()));
        // Plain "project.2dm" is the relative reference.
        QVERIFY(inpText.contains("FILE  project.2dm"));
    }

    /**
     *
     * @brief Register single/repeated-space and semicolon names for ordinary, rewritten and
     * prepared-reference modes.
     *
     */
    void writeExternal_spacesReloadMesh_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<int>("mode");
        for (const QString &name : {QStringLiteral("My Model"), QStringLiteral("My  Model"),
                                    QStringLiteral("My; Model")}) {
            for (int mode = 0; mode < 3; ++mode)
                QTest::newRow(qPrintable(name + QString::number(mode))) << name << mode;
        }
    }

    /**
     *
     * @brief Require name/spacing/semicolon references to reload the exact mesh rather than a
     * collapsed-path decoy.
     * Consumes name/mode; writes persistent project, mesh and deliberately different
     * decoy files, then checks resolved path and geometry.
     *
     */
    void writeExternal_spacesReloadMesh()
    {
        QFETCH(QString, name);
        QFETCH(int, mode);
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath(name + ".inp");
        const QString folder = dir.filePath("Mesh  Folder");
        QVERIFY(QDir().mkpath(folder));
        const QString meshPath = QDir(folder).filePath(name + ".2dm");
        QFile inp(inpPath);
        QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
        inp.write(sampleInpText().toUtf8());
        inp.close();

        // A collapsed reference must not succeed by loading a different mesh.
        const QString decoyFolder = dir.filePath("Mesh Folder");
        QVERIFY(QDir().mkpath(decoyFolder));
        QFile decoy(QDir(decoyFolder).filePath("My Model.2dm"));
        QVERIFY(decoy.open(QIODevice::WriteOnly));
        decoy.write("[2D_VERTICES]\n0 0 99\n1 0 99\n0 1 99\n[2D_TRIANGLES]\n0 1 2\n");
        decoy.close();
        QString err;
        QVERIFY2(InpMeshWriter::writeExternal(inpPath, meshPath, sampleMesh(), sampleCoupling(),
                                              0.035, &err),
                 qPrintable(err));
        if (mode == 1)
            QVERIFY2(InpMeshWriter::writeMeshFileRef(inpPath, meshPath, &err), qPrintable(err));
        if (mode == 2)
            QVERIFY2(InpMeshWriter::writePreparedMeshFileRef(inpPath, meshPath, meshPath, &err),
                     qPrintable(err));
        const auto loaded = InpMeshReader::read(inpPath);
        QVERIFY2(loaded.errorMsg.isEmpty(), qPrintable(loaded.errorMsg));
        QVERIFY(loaded.hasMesh);
        QVERIFY(loaded.isExternal);
        QCOMPARE(QFileInfo(loaded.sourcePath).absoluteFilePath(),
                 QFileInfo(meshPath).absoluteFilePath());
        QCOMPARE(loaded.mesh.vertices.size(), sampleMesh().vertices.size());
        QCOMPARE(loaded.mesh.vertices[0].z, sampleMesh().vertices[0].z);
        QCOMPARE(loaded.mesh.triangles.size(), sampleMesh().triangles.size());
    }

    /*! Re-running external write should fully replace any prior 2D data
     *  + a stale [2D_MESH_FILE] block (idempotent). */
    /**
     *
     * @brief Require external writing to replace stale inline geometry/reference blocks and
     * retain exactly one current mesh-file reference.
     *
     */
    void writeExternal_replacesPriorBlocks()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("project.inp");
        QFile inp(inpPath);
        QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
        // Pre-existing inline sections + a stale [2D_MESH_FILE] block.
        inp.write(QStringLiteral("[TITLE]\nDemo\n\n[OPTIONS]\nFLOW_UNITS CFS\n\n"
                                 "[2D_VERTICES]\nstale\n\n"
                                 "[2D_TRIANGLES]\nstale\n\n"
                                 "[2D_MESH_FILE]\nFILE old.2dm\n\n")
                      .toUtf8());
        inp.close();

        QString err;
        QVERIFY(InpMeshWriter::writeExternal(inpPath, /*meshFilePath=*/"", sampleMesh(),
                                             sampleCoupling(), 0.035, &err));

        QFile in2(inpPath);
        QVERIFY(in2.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString inpText = QString::fromUtf8(in2.readAll());
        QVERIFY(!inpText.contains("stale"));
        QVERIFY(!inpText.contains("old.2dm"));
        QVERIFY(inpText.contains("project.2dm"));
        // Exactly one [2D_MESH_FILE] block.
        QCOMPARE(inpText.count(QStringLiteral("[2D_MESH_FILE]")), 1);
    }

    /*! Inline mode: sections in-place, no [2D_MESH_FILE]. */
    /**
     *
     * @brief Require inline mode to retain OPTIONS and geometry, omit the external reference and
     * create no sibling mesh file.
     *
     */
    void writeInline_basic()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("project.inp");
        QFile inp(inpPath);
        QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
        inp.write(sampleInpText().toUtf8());
        inp.close();

        QString err;
        QVERIFY(InpMeshWriter::writeInline(inpPath, sampleMesh(), sampleCoupling(), 0.035, &err));

        QFile in2(inpPath);
        QVERIFY(in2.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString inpText = QString::fromUtf8(in2.readAll());
        QVERIFY(inpText.contains("[OPTIONS]"));
        QVERIFY(inpText.contains("[2D_VERTICES]"));
        QVERIFY(inpText.contains("[2D_TRIANGLES]"));
        QVERIFY(!inpText.contains("[2D_MESH_FILE]")); // inline mode strips it

        // No sibling .2dm should be created.
        const QString meshPath = dir.filePath("project.2dm");
        QVERIFY(!QFile::exists(meshPath));
    }

    /*! clearMeshFileRef strips an external [2D_MESH_FILE] reference while
     *  preserving inline [2D_*] mesh data — the "switch to inline" path. */
    /**
     *
     * @brief Require clearing a mesh-file reference to retain inline mesh and unrelated OPTIONS
     * text.
     *
     */
    void clearMeshFileRef_dropsRefKeepsInline()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("project.inp");
        QFile inp(inpPath);
        QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
        // Inline mesh data AND an external reference both present.
        inp.write(QStringLiteral("[TITLE]\nDemo\n\n[OPTIONS]\nFLOW_UNITS CFS\n\n"
                                 "[2D_VERTICES]\n0 0 1.0\n\n"
                                 "[2D_TRIANGLES]\n0 1 2 0.03\n\n"
                                 "[2D_MESH_FILE]\nFILE other.2dm\n\n")
                      .toUtf8());
        inp.close();

        QString err;
        QVERIFY2(InpMeshWriter::clearMeshFileRef(inpPath, &err), qPrintable(err));

        QFile in2(inpPath);
        QVERIFY(in2.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString inpText = QString::fromUtf8(in2.readAll());
        // Reference gone; inline mesh + other sections preserved.
        QVERIFY(!inpText.contains("[2D_MESH_FILE]"));
        QVERIFY(!inpText.contains("other.2dm"));
        QVERIFY(inpText.contains("[2D_VERTICES]"));
        QVERIFY(inpText.contains("[2D_TRIANGLES]"));
        QVERIFY(inpText.contains("[OPTIONS]"));
    }

    /*! clearMeshFileRef is a no-op-safe when no [2D_MESH_FILE] is present. */
    /**
     *
     * @brief Require clearing an absent mesh-file reference to succeed while retaining OPTIONS.
     *
     */
    void clearMeshFileRef_noRef_isHarmless()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("project.inp");
        QFile inp(inpPath);
        QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
        inp.write(sampleInpText().toUtf8());
        inp.close();

        QString err;
        QVERIFY2(InpMeshWriter::clearMeshFileRef(inpPath, &err), qPrintable(err));

        QFile in2(inpPath);
        QVERIFY(in2.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString inpText = QString::fromUtf8(in2.readAll());
        QVERIFY(inpText.contains("[OPTIONS]"));
        QVERIFY(!inpText.contains("[2D_MESH_FILE]"));
    }

    /*! Empty mesh → fail gracefully with errorOut set, .inp untouched. */
    /**
     *
     * @brief Require an invalid empty mesh to refuse external writing with a diagnostic and leave
     * the input text unchanged.
     *
     */
    void emptyMesh_fails()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("project.inp");
        QFile inp(inpPath);
        QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
        inp.write(sampleInpText().toUtf8());
        inp.close();

        MeshResult empty; // ok=false by default
        CouplingMap c;
        QString err;
        QVERIFY(!InpMeshWriter::writeExternal(inpPath, "", empty, c, 0.035, &err));
        QVERIFY(!err.isEmpty());

        // .inp not touched.
        QFile in2(inpPath);
        QVERIFY(in2.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString inpText = QString::fromUtf8(in2.readAll());
        QCOMPARE(inpText, sampleInpText());
    }

    /*! Save-path regression: the post-save external-mesh restore rolls the
     *  sidecar back to its pre-edit snapshot, then patchAttributeSections
     *  re-emits the layer's attribute state. Vertex Z / tag / coupling and
     *  triangle Manning / tag / cell couplings must all survive; a triangle
     *  whose layer Manning is unset (NaN) must keep the generation-time
     *  token from the file. */
    /**
     *
     * @brief Register units/CRS metadata located at file level or immediately inside the vertex
     * section.
     *
     */
    void patchAttributeSections_preservesMetadata_data()
    {
        QTest::addColumn<bool>("insideSection");
        QTest::newRow("file-header") << false;
        QTest::newRow("engine-vertex-header") << true;
    }

    /**
     *
     * @brief Require repeated attribute patching to retain one units/CRS header and the edited
     * elevation for either header location.
     * Consumes insideSection and checks parsed metadata plus raw header counts.
     *
     */
    void patchAttributeSections_preservesMetadata()
    {
        QFETCH(bool, insideSection);
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("mesh.2dm");
        auto mesh = sampleMesh();
        QString text = InpMeshWriter::buildSectionText(mesh, {});
        const QString header = ";; UNITS: SI (m)\n;; SOURCE_CRS: EPSG:32616\n";
        if (insideSection)
            text.replace("[2D_VERTICES]\n", "[2D_VERTICES]\n" + header);
        else
            text.prepend(header);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(text.toUtf8());
        file.close();
        mesh.vertices[0].z = 23.25;
        QString err;
        for (int i = 0; i < 2; ++i) {
            QVERIFY2(InpMeshWriter::patchAttributeSections(path, mesh, &err), qPrintable(err));
            const auto back = InpMeshReader::read(path);
            QVERIFY(back.hasMesh);
            QCOMPARE(back.unitsHeader, QStringLiteral("SI (m)"));
            QCOMPARE(back.sourceCrsTag, QStringLiteral("EPSG:32616"));
            QCOMPARE(back.mesh.vertices[0].z, 23.25);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QByteArray bytes = file.readAll();
            file.close();
            QCOMPARE(bytes.count(";; UNITS:"), 1);
            QCOMPARE(bytes.count(";; SOURCE_CRS:"), 1);
        }
    }

    /**
     *
     * @brief Require attribute patching to persist vertex elevation/tag/couplings, cell tags and
     * cell coupling while retaining file roughness for unset layer values.
     * A later explicit roughness edit must replace the prior token; uses CMS fixtures
     * so authored linear values do not require unit conversion.
     *
     */
    void patchAttributeSections_reemitsEditedState()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("project.inp");
        const QString meshPath = dir.filePath("project.2dm");
        {
            QFile inp(inpPath);
            QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
            // CMS keeps every unit factor at 1 so values round-trip verbatim.
            inp.write("[TITLE]\nDemo\n\n[OPTIONS]\nFLOW_UNITS  CMS\n\n");
            inp.close();
        }

        // Generation-time write — triangle 0 has an explicit Manning
        // (0.025), triangle 1 gets the writer default (0.035).
        QVERIFY(
            InpMeshWriter::writeExternal(inpPath, meshPath, sampleMesh(), sampleCoupling(), 0.035));

        // The layer's editable state after the user edits: Z + vertex tag +
        // vertex coupling + triangle tag + one cell coupling. Triangle
        // Mannings stay NaN (the layer only fills them on an explicit edit).
        // The layer's coupledNode fields carry the generation-time coupling —
        // both real flows fold it in (meshgenerationdialog folds the
        // CouplingMap; InpMeshReader parses [2D_VERTEX_NODE_MAP]).
        MeshResult edited = sampleMesh();
        edited.vertices[0].coupledNode = QStringLiteral("J1");
        edited.vertices[1].coupledNode = QStringLiteral("J2");
        edited.vertices[1].z = 9.75;
        edited.vertices[2].tag = QStringLiteral("VTAG");
        edited.vertices[3].coupledNode = QStringLiteral("J9");
        edited.vertices[3].couplingCd = 0.5;
        edited.vertices[3].couplingArea = 2.5;
        edited.triangles[1].tag = QStringLiteral("subcatch_S2");
        CellCoupling cc;
        cc.tri = 1;
        cc.nodeId = QStringLiteral("J7");
        cc.cd = 0.6;
        cc.area = 3.0;
        edited.cellCouplings.append(cc);

        QString err;
        QVERIFY2(InpMeshWriter::patchAttributeSections(meshPath, edited, &err), qPrintable(err));

        const InpMeshReadResult r = InpMeshReader::read(inpPath);
        QVERIFY2(r.errorMsg.isEmpty(), qPrintable(r.errorMsg));
        QVERIFY(r.hasMesh);
        QCOMPARE(r.mesh.vertices.size(), 4);
        QCOMPARE(r.mesh.triangles.size(), 2);
        QCOMPARE(r.mesh.vertices[1].z, 9.75);
        QCOMPARE(r.mesh.vertices[2].tag, QStringLiteral("VTAG"));
        QCOMPARE(r.mesh.vertices[3].coupledNode, QStringLiteral("J9"));
        QCOMPARE(r.mesh.vertices[3].couplingCd, 0.5);
        QCOMPARE(r.mesh.vertices[3].couplingArea, 2.5);
        // Untouched fields survive the rewrite.
        QCOMPARE(r.mesh.vertices[0].z, 1.0);
        QCOMPARE(r.mesh.vertices[0].tag, QStringLiteral("J1"));
        QCOMPARE(r.mesh.vertices[0].coupledNode, QStringLiteral("J1"));
        // Layer NaN Mannings keep the file's generation-time tokens.
        QCOMPARE(r.mesh.triangles[0].mannings, 0.025);
        QCOMPARE(r.mesh.triangles[1].mannings, 0.035);
        QCOMPARE(r.mesh.triangles[0].tag, QStringLiteral("subcatch_S1"));
        QCOMPARE(r.mesh.triangles[1].tag, QStringLiteral("subcatch_S2"));
        QCOMPARE(r.mesh.cellCouplings.size(), 1);
        QCOMPARE(r.mesh.cellCouplings[0].tri, 1);
        QCOMPARE(r.mesh.cellCouplings[0].nodeId, QStringLiteral("J7"));

        // An explicit layer-side Manning edit wins over the file token.
        MeshResult edited2 = r.mesh;
        edited2.triangles[1].mannings = 0.077;
        QVERIFY2(InpMeshWriter::patchAttributeSections(meshPath, edited2, &err), qPrintable(err));
        const InpMeshReadResult r2 = InpMeshReader::read(inpPath);
        QVERIFY(r2.hasMesh);
        QCOMPARE(r2.mesh.triangles[1].mannings, 0.077);
        QCOMPARE(r2.mesh.triangles[1].tag, QStringLiteral("subcatch_S2"));
    }

    /*! Topology guard: a row-count mismatch means the file holds a
     *  different mesh — the patch must fail and leave the file untouched. */
    /**
     *
     * @brief Require a vertex-count mismatch to refuse attribute patching with a diagnostic and
     * preserve exact file bytes.
     *
     */
    void patchAttributeSections_countMismatchFailsUntouched()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("project.inp");
        const QString meshPath = dir.filePath("project.2dm");
        {
            QFile inp(inpPath);
            QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
            inp.write("[TITLE]\nDemo\n\n[OPTIONS]\nFLOW_UNITS  CMS\n\n");
            inp.close();
        }
        QVERIFY(
            InpMeshWriter::writeExternal(inpPath, meshPath, sampleMesh(), sampleCoupling(), 0.035));
        QFile before(meshPath);
        QVERIFY(before.open(QIODevice::ReadOnly));
        const QByteArray snapshot = before.readAll();
        before.close();

        MeshResult bigger = sampleMesh();
        bigger.vertices.append({QPointF(50, 50), 3.0, 0, ""});
        QString err;
        QVERIFY(!InpMeshWriter::patchAttributeSections(meshPath, bigger, &err));
        QVERIFY(!err.isEmpty());

        QFile after(meshPath);
        QVERIFY(after.open(QIODevice::ReadOnly));
        QCOMPARE(after.readAll(), snapshot);
    }

    /*! An edited INIT_DEPTH must survive the patch even when the row carries
     *  no Manning's value on either side. Columns are positional, so the
     *  patcher materializes the default n rather than dropping the later
     *  columns — before the fix the depth (and tag) vanished silently. */
    /**
     *
     * @brief Require editing depth/tag on connectivity-only rows to materialize positive
     * roughness and retain positional fields.
     *
     */
    void patchAttributeSections_depthSurvivesMissingMannings()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString meshPath = dir.filePath("bare.2dm");

        // Hand-authored 3-token rows: connectivity only, no MANNINGS_N.
        {
            QFile f(meshPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write("[2D_VERTICES]\n"
                    "0   0   1.0\n"
                    "10  0   1.5\n"
                    "10  10  2.0\n"
                    "0   10  2.5\n"
                    "\n"
                    "[2D_TRIANGLES]\n"
                    "0  1  2\n"
                    "0  2  3\n");
            f.close();
        }

        MeshResult edited = sampleMesh();
        edited.triangles[0].initDepth = 0.4;
        edited.triangles[0].tag = QStringLiteral("pond");
        // triangles[*].mannings stay NaN — the layer only fills them on an
        // explicit edit, and the file has no token to preserve either.

        QString err;
        QVERIFY2(InpMeshWriter::patchAttributeSections(meshPath, edited, &err), qPrintable(err));

        const InpMeshReadResult r = InpMeshReader::read(meshPath);
        QVERIFY2(r.errorMsg.isEmpty(), qPrintable(r.errorMsg));
        QVERIFY(r.hasMesh);
        QCOMPARE(r.mesh.triangles.size(), 2);
        QCOMPARE(r.mesh.triangles[0].initDepth, 0.4);
        QCOMPARE(r.mesh.triangles[0].tag, QStringLiteral("pond"));
        // The materialized Manning's keeps the columns positional.
        QVERIFY(std::isfinite(r.mesh.triangles[0].mannings));
        QVERIFY(r.mesh.triangles[0].mannings > 0.0);
    }

    /*! A depth edit must not disturb a Manning's value the file already
     *  carried — the patcher preserves the original token when the layer's
     *  own value is unset. */
    /**
     *
     * @brief Require a depth-only patch with unset layer roughness to preserve both original file
     * roughness values.
     *
     */
    void patchAttributeSections_depthEditKeepsFileMannings()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("project.inp");
        const QString meshPath = dir.filePath("project.2dm");
        {
            QFile inp(inpPath);
            QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
            inp.write("[TITLE]\nDemo\n\n[OPTIONS]\nFLOW_UNITS  CMS\n\n");
            inp.close();
        }
        // Triangle 0 carries an explicit 0.025; triangle 1 the 0.035 default.
        QVERIFY(
            InpMeshWriter::writeExternal(inpPath, meshPath, sampleMesh(), sampleCoupling(), 0.035));

        MeshResult edited = sampleMesh();
        edited.triangles[1].initDepth = 0.15; // depth only, mannings NaN

        QString err;
        QVERIFY2(InpMeshWriter::patchAttributeSections(meshPath, edited, &err), qPrintable(err));

        const InpMeshReadResult r = InpMeshReader::read(inpPath);
        QVERIFY2(r.errorMsg.isEmpty(), qPrintable(r.errorMsg));
        QCOMPARE(r.mesh.triangles.size(), 2);
        QCOMPARE(r.mesh.triangles[1].initDepth, 0.15);
        QCOMPARE(r.mesh.triangles[0].mannings, 0.025);
        QCOMPARE(r.mesh.triangles[1].mannings, 0.035);
    }

    // ── TRI_QUAD_MESHING_PLAN phase G1 — [2D_QUADS] ─────────────────────────

    /*! Pin the canonical full-precision text and historical column layout.
     *  Phase 14 deliberately replaces the lossy fixed-decimal representation;
     *  repeated writes in the new format remain byte-stable. */
    /**
     *
     * @brief Require exact canonical full-precision triangle text and absence of an unused quad
     * section.
     *
     */
    void buildSectionText_allTrianglePinnedText()
    {
        CouplingMap none;
        const QString text = InpMeshWriter::buildSectionText(sampleMesh(), none);
        const QString expected = QStringLiteral("[2D_VERTICES]\n"
                                                ";; X            Y            Z            TAG\n"
                                                "0  0  1  J1\n"
                                                "100  0  1.5\n"
                                                "100  100  2\n"
                                                "0  100  1.2\n"
                                                "\n"
                                                "[2D_TRIANGLES]\n"
                                                ";; V1   V2   V3   MANNINGS_N   INIT_DEPTH   TAG\n"
                                                "0  1  2  0.035000000000000003  0  subcatch_S1\n"
                                                "0  2  3  0.035000000000000003  0\n"
                                                "\n");
        QCOMPARE(text, expected);
        QVERIFY(!text.contains("[2D_QUADS]"));
    }

    /*! A mixed mesh writes [2D_TRIANGLES] (triangle cells only) then
     *  [2D_QUADS] (`V1 V2 V3 V4 MANNINGS_N INIT_DEPTH TAG`), and the text
     *  survives reader -> writer byte-for-byte. */
    /**
     *
     * @brief Require triangles-first mixed text, precise quad metadata and reader-to-writer byte
     * identity.
     *
     */
    void quadRow_roundTripsByteIdentical()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("mixed.inp");
        {
            QFile inp(inpPath);
            QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
            inp.write(sampleInpText().toUtf8());
            inp.close();
        }
        CouplingMap c;
        c.triangleMannings.insert(0, 0.025);
        c.triangleMannings.insert(2, 0.018); // the quad
        const QString first = InpMeshWriter::buildSectionText(mixedMesh(), c);

        const int tSec = first.indexOf("[2D_TRIANGLES]");
        const int qSec = first.indexOf("[2D_QUADS]");
        QVERIFY(tSec >= 0 && qSec > tSec);
        const QString triBlock = first.mid(tSec, qSec - tSec);
        QVERIFY(triBlock.contains("0  1  4  0.025000000000000001  0  left\n"));
        QVERIFY(triBlock.contains("0  4  3  0.035000000000000003  0\n"));
        QVERIFY(!triBlock.contains("1  2  5  4"));
        QVERIFY(first.contains(";; V1   V2   V3   V4   MANNINGS_N   INIT_DEPTH   TAG\n"
                               "1  2  5  4  0.017999999999999999  0.25  street\n"));

        QString err;
        QVERIFY2(InpMeshWriter::writeInline(inpPath, mixedMesh(), c, 0.035, &err), qPrintable(err));
        const InpMeshReadResult r = InpMeshReader::read(inpPath);
        QVERIFY2(r.errorMsg.isEmpty(), qPrintable(r.errorMsg));
        QVERIFY(r.hasMesh);
        QCOMPARE(r.mesh.triangles.size(), 3);
        QCOMPARE(r.mesh.quadCount(), 1);
        QVERIFY(r.mesh.triangles[2].isQuad());
        QCOMPARE(r.mesh.triangles[2].v3, 4);
        QCOMPARE(r.mesh.triangles[2].mannings, 0.018);
        QCOMPARE(r.mesh.triangles[2].initDepth, 0.25);
        QCOMPARE(r.mesh.triangles[2].tag, QStringLiteral("street"));

        // Re-emit from the parsed mesh with its own Manning values.
        CouplingMap c2;
        for (int i = 0; i < r.mesh.triangles.size(); ++i)
            c2.triangleMannings.insert(i, r.mesh.triangles[i].mannings);
        const QString second = InpMeshWriter::buildSectionText(r.mesh, c2);
        QCOMPARE(second, first);
    }

    /*! A BC on a quad's edge 3 (its (V1,V2) side) is written as `TRI EDGE`
     *  = (cell, 3) and read back into the same stride-4 slot. */
    /**
     *
     * @brief Require a quad edge-three NormalFlow slope to round-trip into its four-slot edge
     * position while all other slots remain Wall.
     *
     */
    void bcRow_onQuadEdge3()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("bc.inp");
        {
            QFile inp(inpPath);
            QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
            inp.write(sampleInpText().toUtf8());
            inp.close();
        }
        const MeshResult m = mixedMesh();
        QVector<MeshEdgeBC> bcs(mesh::edgeSlotCount(m.triangles.size()));
        MeshEdgeBC nf;
        nf.type = MeshBCTypes::Type::NormalFlow;
        nf.slope = 0.002;
        bcs[mesh::edgeSlot(2, 3)] = nf;

        const QString bcText = InpMeshWriter::buildBCSectionText(bcs);
        QVERIFY2(bcText.contains("     2    3 NORMAL_FLOW"), qPrintable(bcText));

        QString err;
        QVERIFY2(InpMeshWriter::writeInline(inpPath, m, CouplingMap{}, bcs, 0.035, &err),
                 qPrintable(err));
        const InpMeshReadResult r = InpMeshReader::read(inpPath);
        QVERIFY2(r.errorMsg.isEmpty(), qPrintable(r.errorMsg));
        QCOMPARE(r.edgeBCs.size(), mesh::edgeSlotCount(3));
        QCOMPARE(r.edgeBCs[mesh::edgeSlot(2, 3)].type, MeshBCTypes::Type::NormalFlow);
        QCOMPARE(r.edgeBCs[mesh::edgeSlot(2, 3)].slope, 0.002);
        // Every other slot (padding included) stays Wall.
        int nonWall = 0;
        for (const auto &b : r.edgeBCs)
            if (b.type != MeshBCTypes::Type::Wall)
                ++nonWall;
        QCOMPARE(nonWall, 1);
    }

    /*! Conveyance on a quad-quad edge: the two neighbor slots collapse to
     *  ONE vertex-pair row and both slots are repopulated on read. */
    /**
     *
     * @brief Require shared quad-edge conveyance to serialize once by vertex pair and restore
     * into both neighbor slots only.
     *
     */
    void conveyanceRow_onQuadQuadEdge()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("conv.inp");
        {
            QFile inp(inpPath);
            QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
            inp.write(sampleInpText().toUtf8());
            inp.close();
        }
        const MeshResult m = quadPairMesh();
        QVector<MeshEdgeBC> bcs(mesh::edgeSlotCount(m.triangles.size()));
        bcs[mesh::edgeSlot(0, 0)].conveyance = 0.5; // (1,4) seen from quad 0
        bcs[mesh::edgeSlot(1, 2)].conveyance = 0.5; // (4,1) seen from quad 1

        const QString convText = InpMeshWriter::buildConveyanceSectionText(m, bcs);
        QCOMPARE(convText.count(QStringLiteral(" 0.5\n")), 1);
        QVERIFY2(convText.contains("     1      4 0.5\n"), qPrintable(convText));

        QString err;
        QVERIFY2(InpMeshWriter::writeInline(inpPath, m, CouplingMap{}, bcs, 0.035, &err),
                 qPrintable(err));
        const InpMeshReadResult r = InpMeshReader::read(inpPath);
        QVERIFY2(r.errorMsg.isEmpty(), qPrintable(r.errorMsg));
        QCOMPARE(r.mesh.quadCount(), 2);
        QCOMPARE(r.edgeBCs[mesh::edgeSlot(0, 0)].conveyance, 0.5);
        QCOMPARE(r.edgeBCs[mesh::edgeSlot(1, 2)].conveyance, 0.5);
        int nonDefault = 0;
        for (const auto &b : r.edgeBCs)
            if (b.conveyance != 1.0)
                ++nonDefault;
        QCOMPARE(nonDefault, 2);
    }

    /*! patchAttributeSections on a mixed mesh: [2D_QUADS] rows are rebuilt
     *  from the quad cells (row j <-> cell n_tri + j), a file-side Manning
     *  token survives a NaN layer value, and the count guard sees quads. */
    /**
     *
     * @brief Require mixed-cell patches to preserve quad kind/depth/file roughness while updating
     * tag, and refuse quad-count mismatch without byte changes.
     *
     */
    void patchAttributeSections_mixedMesh()
    {
        ReviewableTestDir dir;
        QVERIFY(dir.isValid());
        const QString inpPath = dir.filePath("project.inp");
        const QString meshPath = dir.filePath("project.2dm");
        {
            QFile inp(inpPath);
            QVERIFY(inp.open(QIODevice::WriteOnly | QIODevice::Text));
            inp.write("[TITLE]\nDemo\n\n[OPTIONS]\nFLOW_UNITS  CMS\n\n");
            inp.close();
        }
        CouplingMap c;
        c.triangleMannings.insert(2, 0.018);
        QVERIFY(InpMeshWriter::writeExternal(inpPath, meshPath, mixedMesh(), c, 0.035));

        MeshResult edited = mixedMesh();
        edited.triangles[2].tag = QStringLiteral("avenue"); // mannings stay NaN
        QString err;
        QVERIFY2(InpMeshWriter::patchAttributeSections(meshPath, edited, &err), qPrintable(err));
        const InpMeshReadResult r = InpMeshReader::read(inpPath);
        QVERIFY2(r.errorMsg.isEmpty(), qPrintable(r.errorMsg));
        QCOMPARE(r.mesh.triangles.size(), 3);
        QVERIFY(r.mesh.triangles[2].isQuad());
        QCOMPARE(r.mesh.triangles[2].v3, 4);
        QCOMPARE(r.mesh.triangles[2].mannings, 0.018);
        QCOMPARE(r.mesh.triangles[2].initDepth, 0.25);
        QCOMPARE(r.mesh.triangles[2].tag, QStringLiteral("avenue"));
        QCOMPARE(r.mesh.triangles[0].mannings, 0.035);

        // A quad-count mismatch is a different mesh: fail, file untouched.
        QFile before(meshPath);
        QVERIFY(before.open(QIODevice::ReadOnly));
        const QByteArray snapshot = before.readAll();
        before.close();
        QVERIFY(!InpMeshWriter::patchAttributeSections(meshPath, quadPairMesh(), &err));
        QFile after(meshPath);
        QVERIFY(after.open(QIODevice::ReadOnly));
        QCOMPARE(after.readAll(), snapshot);
    }
    /**
     *
     * @brief Register all-triangle, mixed and all-quad geometries for combined-versus-sequential
     * patch equivalence.
     *
     */
    void combinedPatch_preservesPayload_data()
    {
        QTest::addColumn<int>("shape");
        QTest::newRow("triangles") << 0;
        QTest::newRow("mixed") << 1;
        QTest::newRow("quads") << 2;
    }

    /**
     *
     * @brief Require repeated combined patches to match sequential attribute/BC output
     * byte-for-byte and retain unrelated payload plus metadata.
     * Consumes shape; verifies selected coupling/infiltration/boundary values and
     * requires resetting boundaries to remove both boundary/conveyance sections.
     *
     */
    void combinedPatch_preservesPayload()
    {
        QFETCH(int, shape);
        ReviewableTestDir dir;
        auto m = shape == 0 ? sampleMesh() : shape == 1 ? mixedMesh() : quadPairMesh();
        const QString combined = dir.filePath("combined.inp");
        const QString sequential = dir.filePath("sequential.inp");
        QFile f(combined);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("[TITLE]\nAuthored title\n[UNOWNED_SECTION]\nkeep this payload\n");
        f.close();
        QVERIFY(InpMeshWriter::writeInline(combined, m, {}));
        QVERIFY(QFile::copy(combined, sequential));
        InpMeshWriter::UnitInfo units;
        units.linearUnitName = "SI (m)";
        units.sourceCrsTag = "EPSG:3857";
        m.vertices[0].z = 123.12345678901234;
        m.vertices[0].coupledNode = "J1";
        m.cellCouplings.append({0, "J2", 0.65, 2.0});
        m.triangles[0].initDepth = 0.25;
        InfilRow row;
        row.method = InfilMethod::Constant;
        row.p[0] = 0.12345678901234567;
        m.infilOverrides.insert(0, row);
        m.infilDefaults.append({"*", row});
        QVector<MeshEdgeBC> bcs(edgeSlotCount(m.triangles.size()));
        bcs[edgeSlot(0, 2)].type = MeshBCTypes::Type::SpecifiedFlowConst;
        bcs[edgeSlot(0, 2)].flow = -0.125;
        bcs[edgeSlot(0, 2)].group = "corridor_outlet";
        bcs[edgeSlot(0, 2)].conveyance = 0.42;
        QString err;
        for (int repeat = 0; repeat < 2; ++repeat) {
            QVERIFY2(InpMeshWriter::patchMeshSections(combined, m, bcs, &err, .035, &units),
                     qPrintable(err));
            QVERIFY(InpMeshWriter::patchAttributeSections(sequential, m, &err, .035, &units));
            QVERIFY(InpMeshWriter::patchBCSections(sequential, m, bcs, &err));
            QVERIFY(f.open(QIODevice::ReadOnly));
            const auto bytes = f.readAll();
            f.close();
            QFile expected(sequential);
            QVERIFY(expected.open(QIODevice::ReadOnly));
            QCOMPARE(bytes, expected.readAll());
            QVERIFY(bytes.contains("[UNOWNED_SECTION]\nkeep this payload"));
            QVERIFY(bytes.contains(";; UNITS: SI (m)"));
            QVERIFY(bytes.contains(";; SOURCE_CRS: EPSG:3857"));
            const auto back = InpMeshReader::read(combined);
            QVERIFY2(back.hasMesh, qPrintable(back.errorMsg));
            QCOMPARE(back.mesh.vertices[0].z, m.vertices[0].z);
            QCOMPARE(back.mesh.vertices[0].coupledNode, QStringLiteral("J1"));
            QCOMPARE(back.mesh.cellCouplings.size(), 1);
            QCOMPARE(back.mesh.infilOverrides.value(0).p[0], row.p[0]);
            QCOMPARE(back.edgeBCs[edgeSlot(0, 2)].group, QStringLiteral("corridor_outlet"));
            QCOMPARE(back.edgeBCs[edgeSlot(0, 2)].conveyance, 0.42);
        }
        // Reset removes the previously persisted boundary/conveyance sections.
        bcs.fill(MeshEdgeBC{});
        QVERIFY(InpMeshWriter::patchMeshSections(combined, m, bcs, &err));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const auto reset = f.readAll();
        QVERIFY(!reset.contains("[2D_BOUNDARY_CONDITIONS]"));
        QVERIFY(!reset.contains("[2D_EDGE_CONVEYANCE]"));
    }

    /**
     *
     * @brief Register vertex-count, cell-kind and boundary-slot-count mismatches.
     *
     */
    void combinedPatch_rejectsMismatch_data()
    {
        QTest::addColumn<int>("failure");
        QTest::newRow("vertices") << 0;
        QTest::newRow("cell-kind") << 1;
        QTest::newRow("boundary-slots") << 2;
    }

    /**
     *
     * @brief Require each combined-patch mismatch to refuse with a diagnostic and retain exact
     * original bytes.
     * Consumes failure; persistent case files remain available for inspection.
     *
     */
    void combinedPatch_rejectsMismatch()
    {
        QFETCH(int, failure);
        ReviewableTestDir dir;
        const QString path = dir.filePath("mesh.inp");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.close();
        auto m = mixedMesh();
        QVERIFY(InpMeshWriter::writeInline(path, m, {}));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const auto before = f.readAll();
        f.close();
        QVector<MeshEdgeBC> bcs(edgeSlotCount(m.triangles.size()));
        if (failure == 0)
            m.vertices.removeLast();
        if (failure == 1)
            m.triangles[2].v3 = -1;
        if (failure == 2)
            bcs.removeLast();
        QString err;
        QVERIFY(!InpMeshWriter::patchMeshSections(path, m, bcs, &err));
        QVERIFY(!err.isEmpty());
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), before);
    }

    /**
     *
     * @brief Require repeated full mesh replacement to change topology and rebuild coupling,
     * roughness, depth, infiltration and boundary payload.
     * Checks selected exact values, retained solver text/units metadata and removal of
     * the stale external mesh reference; does not initialize or simulate the deck.
     *
     */
    void replacement_changesTopologyAndRebuildsFullPayload()
    {
        ReviewableTestDir dir;
        const QString path = dir.filePath("replacement.inp");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("[TITLE]\nReplacement fixture\n[2D_OPTIONS]\nSOLVER EXPLICIT\n");
        f.close();
        QVERIFY(InpMeshWriter::writeInline(path, sampleMesh(), sampleCoupling()));
        QVERIFY(f.open(QIODevice::Append));
        f.write("\n[2D_MESH_FILE]\nFILE old.2dm\n");
        f.close();
        auto mesh = mixedMesh();
        mesh.vertices[0].coupledNode = "NewNode";
        mesh.vertices[0].couplingCd = 0.61;
        mesh.vertices[0].couplingArea = 2.125;
        mesh.cellCouplings.append({2, "CellNode", 0.72, 1.375});
        mesh.triangles[0].mannings = 0.067;
        mesh.triangles[0].initDepth = 0.125;
        InfilRow row;
        row.method = InfilMethod::Constant;
        row.p[0] = 0.12345678901234567;
        mesh.infilDefaults.append({"*", row});
        mesh.infilOverrides.insert(2, row);
        QVector<MeshEdgeBC> bcs(edgeSlotCount(mesh.triangles.size()));
        bcs[edgeSlot(2, 3)].type = MeshBCTypes::Type::SpecifiedFlowConst;
        bcs[edgeSlot(2, 3)].flow = -0.625;
        bcs[edgeSlot(2, 3)].group = "NewOutlet";
        bcs[edgeSlot(2, 3)].conveyance = 0.375;
        InpMeshWriter::UnitInfo units;
        units.linearUnitName = "SI (m)";
        units.sourceCrsTag = "EPSG:3857";
        QString error;
        for (int repeat = 0; repeat < 2; ++repeat) {
            QVERIFY2(InpMeshWriter::replaceMeshSections(path, mesh, bcs, &error, 0.035, &units),
                     qPrintable(error));
            const auto loaded = InpMeshReader::read(path);
            QVERIFY2(loaded.hasMesh, qPrintable(loaded.errorMsg));
            QCOMPARE(loaded.mesh.vertices.size(), mesh.vertices.size());
            QCOMPARE(loaded.mesh.quadCount(), 1);
            QCOMPARE(loaded.mesh.vertices[0].coupledNode, QStringLiteral("NewNode"));
            QCOMPARE(loaded.mesh.vertices[0].couplingCd, 0.61);
            QCOMPARE(loaded.mesh.vertices[0].couplingArea, 2.125);
            QCOMPARE(loaded.mesh.cellCouplings.size(), 1);
            QCOMPARE(loaded.mesh.cellCouplings[0].tri, 2);
            QCOMPARE(loaded.mesh.cellCouplings[0].cd, 0.72);
            QCOMPARE(loaded.mesh.cellCouplings[0].area, 1.375);
            QCOMPARE(loaded.mesh.triangles[0].mannings, 0.067);
            QCOMPARE(loaded.mesh.triangles[0].initDepth, 0.125);
            QCOMPARE(loaded.mesh.infilOverrides.value(2).p[0], row.p[0]);
            QCOMPARE(loaded.edgeBCs[edgeSlot(2, 3)].flow, -0.625);
            QCOMPARE(loaded.edgeBCs[edgeSlot(2, 3)].conveyance, 0.375);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const auto bytes = f.readAll();
            f.close();
            QVERIFY(bytes.contains("[2D_OPTIONS]\nSOLVER EXPLICIT"));
            QVERIFY(bytes.contains(";; UNITS: SI (m)"));
            QVERIFY(!bytes.contains("[2D_MESH_FILE]"));
            QVERIFY(!bytes.contains("old.2dm"));
        }
    }

    /**
     *
     * @brief Register topology-addressed quality/coverage/aquifer/source/snow assignments,
     * including tag/file forms and a lowercase commented header.
     *
     */
    void topologyGuard_refusesUnsupportedAssignments_data()
    {
        QTest::addColumn<QString>("section");
        QTest::addColumn<QString>("row");
        for (const QString &section :
             {"2D_INITIAL_QUALITY", "2D_COVERAGES", "2D_LOADINGS", "2D_CURB_LENGTH", "2D_AQUIFER",
              "GW_TRANSPORT_PARAMS", "GW_SORPTION", "GW_INITIAL_QUALITY"}) {
            QTest::newRow(qPrintable(section + "-cell"))
                << section << QString("CELL 1 authored payload");
            QTest::newRow(qPrintable(section + "-tag"))
                << section << QString("TAG bank authored payload");
        }
        QTest::newRow("velocity") << QString("2D_INITIAL_VELOCITY") << QString("0 1 2");
        QTest::newRow("boundary-quality")
            << QString("2D_BOUNDARY_QUALITY") << QString("0 1 Lead 0.5");
        QTest::newRow("gw-boundary")
            << QString("GW_BOUNDARY_QUALITY") << QString("1 0 Lead CONC 0.5");
        QTest::newRow("aquifer-node")
            << QString("2D_AQUIFER_NODE") << QString("J1 1 KC 0.01 DC 0.5");
        QTest::newRow("gw-source-cell") << QString("GW_SOURCES") << QString("Well CELL 1 FLOW 1");
        QTest::newRow("gw-source-tag") << QString("GW_SOURCES") << QString("Well TAG bank FLOW 1");
        QTest::newRow("gw-file") << QString("GW_INITIAL_QUALITY") << QString("FILE external.csv");
        QTest::newRow("snow-cell") << QString("2D_SNOW_CELLS") << QString("1 SNOWPACK Winter");
        QTest::newRow("snow-cell-prefix")
            << QString("2D_SNOW_CELLS") << QString("CELL 1 SNOWPACK Winter");
        QTest::newRow("snow-tag") << QString("2D_SNOW_DEFAULTS") << QString("bank SNOWPACK Winter");
        QTest::newRow("snow-tag-prefix")
            << QString("2D_SNOW_DEFAULTS") << QString("TAG bank SNOWPACK Winter");
        QTest::newRow("roof-cell") << QString("2D_SUBCATCHMENT_CELL_MAP") << QString("R1 4 1");
        QTest::newRow("roof-tag") << QString("2D_SUBCATCHMENT_CELL_MAP") << QString("R1 bank");
        QTest::newRow("lowercase-header-with-comment")
            << QString("2d_initial_velocity") << QString("0 1 2");
    }

    /**
     *
     * @brief Require validation and replacement to refuse every unsupported addressed assignment
     * with remap guidance and untouched bytes.
     * Consumes section/row; the payload tests structural ownership guards rather
     * than engine grammar acceptance.
     *
     */
    void topologyGuard_refusesUnsupportedAssignments()
    {
        QFETCH(QString, section);
        QFETCH(QString, row);
        ReviewableTestDir dir;
        const QString path = dir.filePath("unsupported.inp");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        const QString headerComment = section == "2d_initial_velocity" ? " ; header comment" : "";
        const QByteArray before =
            (sampleInpText() + "\n[" + section + "]" + headerComment + "\n" + row + " ; comment\n")
                .toUtf8();
        QCOMPARE(f.write(before), before.size());
        f.close();
        QString error;
        QVERIFY(!InpMeshWriter::validateTopologyReplacement(path, &error));
        QVERIFY2(error.contains("remap", Qt::CaseInsensitive), qPrintable(error));
        const auto mesh = sampleMesh();
        QVERIFY(!InpMeshWriter::replaceMeshSections(
            path, mesh, QVector<MeshEdgeBC>(edgeSlotCount(mesh.triangles.size())), &error));
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), before);
    }

    /**
     *
     * @brief Require uniform and location-based configuration to pass topology replacement and
     * remain as an exact contiguous payload.
     * The fixture is not initialized or simulated.
     *
     */
    void topologyGuard_preservesUniformAndLocationConfiguration()
    {
        ReviewableTestDir dir;
        const QString path = dir.filePath("uniform.inp");
        const QByteArray config = "[2D_OPTIONS]\nGROUNDWATER AUTO\n"
                                  "[2D_SNOW_DEFAULTS]\n* SNOWPACK Winter\n"
                                  "[2D_AQUIFER_OPTIONS]\nMODE MESH\n"
                                  "[2D_AQUIFER]\n* 0.5 5 0.45 0.1 2\n"
                                  "[2D_AQUIFER_NODE]\n\"Node one\" AUTO KC 0.01 DC 0.5\n"
                                  "[2D_AQUIFER_LINKS]\nC1 KC 0.01 DC 0.5 EXCHANGE YES\n"
                                  "[GW_TRANSPORT_OPTIONS]\nTRANSPORT_POLLUTANTS YES\n"
                                  "[GW_TRANSPORT_PARAMS]\n* 2600 800 2 0 0 0 0 0 0\n"
                                  "[GW_SORPTION]\n* Lead 1 -\n"
                                  "[GW_INITIAL_QUALITY]\n* SAT Lead 1\n"
                                  "[GW_SOURCES]\n\"Well one\" XY 5 5 FLOW 1\n"
                                  "[2D_INITIAL_QUALITY]\n* Lead 1\n"
                                  "[2D_COVERAGES]\n* Residential 100\n"
                                  "[2D_LOADINGS]\n* Lead 1\n"
                                  "[2D_CURB_LENGTH]\n* 0\n"
                                  "[2D_SUBCATCHMENT_CELL_MAP]\n\"Roof one\"\n";
        // An empty velocity section must not block the replacement either. The mesh owns that
        // section, so the replacement rewrites it from the new cells (all at rest: no section).
        const QByteArray emptyVelocity = "[2D_INITIAL_VELOCITY]\n; no authored rows\n";
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(config + emptyVelocity);
        f.close();
        QString error;
        QVERIFY2(InpMeshWriter::validateTopologyReplacement(path, &error), qPrintable(error));
        auto mesh = sampleMesh();
        QVERIFY2(InpMeshWriter::replaceMeshSections(
                     path, mesh, QVector<MeshEdgeBC>(edgeSlotCount(mesh.triangles.size())), &error),
                 qPrintable(error));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray written = f.readAll();
        QVERIFY(written.contains(config));
        QVERIFY(!written.contains("[2D_INITIAL_VELOCITY]"));
    }

    /**
     *
     * @brief Require prepared reference writing to name the eventual logical mesh path while
     * validating a separate physical stage file.
     * Checks no logical mesh is created or stage filename leaked into the input.
     *
     */
    void preparedReference_usesLogicalPath()
    {
        ReviewableTestDir dir;
        const QString model = dir.filePath(".stage-model");
        const QString physical = dir.filePath(".stage-mesh");
        const QString logical = dir.filePath("new-final.2dm");
        QFile f(model);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(sampleInpText().toUtf8());
        f.close();
        QFile mesh(physical);
        QVERIFY(mesh.open(QIODevice::WriteOnly));
        mesh.write("prepared mesh\n");
        mesh.close();
        QVERIFY(!QFile::exists(logical));
        QString error;
        QVERIFY2(InpMeshWriter::writePreparedMeshFileRef(model, logical, physical, &error),
                 qPrintable(error));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const auto bytes = f.readAll();
        QVERIFY(bytes.contains("FILE  new-final.2dm"));
        QVERIFY(!bytes.contains(".stage-mesh"));
        QVERIFY(!QFile::exists(logical));
    }

    /**
     *
     * @brief Register missing, empty-file and directory stage paths.
     *
     */
    void preparedReference_invalidStage_data()
    {
        QTest::addColumn<int>("kind");
        QTest::newRow("missing") << 0;
        QTest::newRow("empty") << 1;
        QTest::newRow("directory") << 2;
    }

    /**
     *
     * @brief Require an invalid prepared stage to refuse with a diagnostic and retain original
     * input bytes.
     * Consumes kind; an existing logical mesh is seeded but its contents are not
     * explicitly compared by this case.
     *
     */
    void preparedReference_invalidStage()
    {
        QFETCH(int, kind);
        ReviewableTestDir dir;
        const QString model = dir.filePath("model.inp");
        const QString physical = dir.filePath("stage");
        const QString logical = dir.filePath("existing.2dm");
        QFile f(model);
        QVERIFY(f.open(QIODevice::WriteOnly));
        const auto before = sampleInpText().toUtf8();
        f.write(before);
        f.close();
        QFile target(logical);
        QVERIFY(target.open(QIODevice::WriteOnly));
        target.write("existing mesh\n");
        target.close();
        if (kind == 1) {
            QFile stage(physical);
            QVERIFY(stage.open(QIODevice::WriteOnly));
        }
        if (kind == 2)
            QVERIFY(QDir().mkpath(physical));
        QString error;
        QVERIFY(!InpMeshWriter::writePreparedMeshFileRef(model, logical, physical, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), before);
    }
};

QTEST_MAIN(TestInpMeshWriter)
#include "test_inpmeshwriter.moc"
