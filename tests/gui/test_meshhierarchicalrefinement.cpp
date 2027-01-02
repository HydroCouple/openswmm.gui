/**
 * @file      test_meshhierarchicalrefinement.cpp
 * @brief     2D AMR release 1 (G′1): the hierarchical refinement helper over the engine's
 *            refinement forest. A synthetic base mesh over an analytic terrain is refined level
 *            by level; the closure must be conforming, inherit its base cells' attributes, take
 *            every midpoint elevation from the terrain, carry the tree as [2D_REFINEMENT] rows,
 *            and the written model must validate in the engine, while a tampered tree must not.
 *
 * Outputs land under $SWMMVIS_AMR_MESHER_OUTPUT (tests/output/amr_mesher_2026-12-19 when run
 * through ctest), one folder per case, so every file can be reviewed.
 */
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QHash>
#include <QPair>
#include <QSet>
#include <QString>

#include <cmath>
#include <limits>

#include "mesh/inpmeshreader.h"
#include "mesh/inpmeshwriter.h"
#include "mesh/meshhierarchicalrefinement.h"
#include "mesh/meshresult.h"

#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_engine.h>

namespace
{
constexpr double kSide = 32.0; ///< The square domain's side, meters.

/*! A gentle plane with one sharp bump in the middle: the bump asks for levels, the plane none. */
double terrainAt(double x, double y)
{
    const double dx = x - 16.0, dy = y - 16.0;
    return 10.0 + 0.02 * x + 0.01 * y + 3.0 * std::exp(-(dx * dx + dy * dy) / 18.0);
}

/*! Largest distance between the plane through the corners and the terrain, sampled on a
 *  barycentric grid: the quantity the mesher's TerrainErrorField measures from a DEM. */
double residualOf(const QPointF *xy, const double *z)
{
    double worst = 0.0;
    constexpr int n = 16;
    for (int i = 0; i <= n; ++i)
        for (int j = 0; i + j <= n; ++j) {
            const double a = double(i) / n, b = double(j) / n, c = 1.0 - a - b;
            const double px = a * xy[0].x() + b * xy[1].x() + c * xy[2].x();
            const double py = a * xy[0].y() + b * xy[1].y() + c * xy[2].y();
            const double pz = a * z[0] + b * z[1] + c * z[2];
            worst = std::max(worst, std::fabs(pz - terrainAt(px, py)));
        }
    return worst;
}

QString quadrantTag(double x, double y)
{
    return QStringLiteral("%1%2").arg(y < kSide / 2 ? "S" : "N").arg(x < kSide / 2 ? "W" : "E");
}

/*! n × n cells over the square, two counterclockwise triangles each, tagged by quadrant, the
 *  perimeter as boundary edges tagged "domain". */
mesh::MeshResult squareBase(int n, const std::function<double(double, double)> &zOf = terrainAt)
{
    mesh::MeshResult m;
    const double h = kSide / n;
    auto id = [n](int i, int j) { return j * (n + 1) + i; };
    for (int j = 0; j <= n; ++j)
        for (int i = 0; i <= n; ++i) {
            mesh::MeshVertex v;
            v.xy = QPointF(i * h, j * h);
            v.z = zOf(v.xy.x(), v.xy.y());
            m.vertices.append(v);
        }
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const QString tag = quadrantTag((i + .5) * h, (j + .5) * h);
            mesh::MeshTriangle a, b;
            a.v0 = id(i, j);
            a.v1 = id(i + 1, j);
            a.v2 = id(i + 1, j + 1);
            a.tag = tag;
            b.v0 = id(i, j);
            b.v1 = id(i + 1, j + 1);
            b.v2 = id(i, j + 1);
            b.tag = tag;
            m.triangles.append(a);
            m.triangles.append(b);
        }
    auto edge = [&](int p, int q) {
        mesh::MeshEdge e;
        e.v0 = p;
        e.v1 = q;
        e.marker = 1;
        e.tag = QStringLiteral("domain");
        m.boundaryEdges.append(e);
    };
    for (int i = 0; i < n; ++i) {
        edge(id(i, 0), id(i + 1, 0));
        edge(id(i, n), id(i + 1, n));
        edge(id(0, i), id(0, i + 1));
        edge(id(n, i), id(n, i + 1));
    }
    m.ok = true;
    return m;
}

mesh::HierarchicalRefinementInputs inputs(int levels, double tolerance)
{
    mesh::HierarchicalRefinementInputs in;
    in.levels = levels;
    in.tolerance = tolerance;
    in.residualOf = residualOf;
    in.elevationAt = terrainAt;
    return in;
}

QDir caseDir(const QString &name)
{
    QString root = qEnvironmentVariable("SWMMVIS_AMR_MESHER_OUTPUT");
    if (root.isEmpty())
        root = QDir::current().filePath(QStringLiteral("amr_mesher_output"));
    QDir dir(root + QStringLiteral("/unit/") + name);
    dir.mkpath(QStringLiteral("."));
    return dir;
}

bool writeText(const QString &path, const QByteArray &bytes)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(bytes) == bytes.size();
}

/*! The engine test's deck: a tiny 1D network so the model is complete, a 2D surface, no run. */
QByteArray deckText()
{
    return QByteArray("[OPTIONS]\n"
                      "FLOW_UNITS           CMS\n"
                      "FLOW_ROUTING         DYNWAVE\n"
                      "START_DATE           01/01/2026\n"
                      "START_TIME           00:00:00\n"
                      "END_DATE             01/01/2026\n"
                      "END_TIME             00:03:00\n"
                      "REPORT_STEP          00:01:00\n"
                      "WET_STEP             00:01:00\n"
                      "DRY_STEP             00:01:00\n"
                      "ROUTING_STEP         1\n"
                      "\n[JUNCTIONS]\nJ1      0.0   1.0       0          0         0\n"
                      "\n[OUTFALLS]\nO1     -0.5    FREE  NO\n"
                      "\n[CONDUITS]\nC1      J1    O1  30.0    0.013      0         0          0\n"
                      "\n[XSECTIONS]\nC1      CIRCULAR  0.3    0      0      0      1\n"
                      "\n[2D_OPTIONS]\n"
                      "MOMENTUM_EQUATION FULL_SWE\n"
                      "REPORT_2D        NO\n\n");
}

struct EngineCheck {
    int openRc = -1;
    int valid = -1;
    QString message;
    QStringList errors;
};

/*! Open the model in the engine and ask whether its tree matches its cells. */
EngineCheck checkInEngine(const QDir &dir, const QString &inpPath)
{
    EngineCheck c;
    SWMM_Engine e = swmm_engine_create();
    if (!e)
        return c;
    const QByteArray inp = inpPath.toUtf8();
    const QByteArray rpt = dir.filePath(QFileInfo(inpPath).completeBaseName() + ".rpt").toUtf8();
    const QByteArray out = dir.filePath(QFileInfo(inpPath).completeBaseName() + ".out").toUtf8();
    c.openRc = swmm_engine_open(e, inp.constData(), rpt.constData(), out.constData(), nullptr);
    for (int i = 0; i < swmm_get_error_count(e); ++i)
        c.errors << QString::fromUtf8(swmm_get_error_at(e, i));
    if (c.openRc == SWMM_OK) {
        char msg[1024] = {0};
        swmm_2d_refinement_check(e, &c.valid, msg, int(sizeof msg));
        c.message = QString::fromUtf8(msg);
    }
    swmm_engine_close(e);
    swmm_engine_destroy(e);
    return c;
}
} // namespace

class TestMeshHierarchicalRefinement : public QObject
{
    Q_OBJECT
private slots:
    void refinesWhereTheTerrainBends();
    void midpointWithoutTerrainKeepsTheMeanOfItsEdge();
    void refusesWhatItCannotRefine();
    void writtenTreeValidatesInTheEngineAndATamperedOneDoesNot();
};

void TestMeshHierarchicalRefinement::refinesWhereTheTerrainBends()
{
    // Level 3 on 4 m base cells gives 0.5 m legs; over the bump's peak the plane through
    // three corners misses the terrain by (A/s)(a^2/2) = 0.021 at the hypotenuse midpoint,
    // so 0.03 is reachable within the cap and 0.02 is not.
    constexpr int n = 8, levels = 3;
    constexpr double tolerance = 0.03;
    const mesh::MeshResult base = squareBase(n);
    {
        mesh::MeshResult capped = base;
        const auto r = mesh::refineHierarchically(capped, inputs(levels, 0.02));
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.finestLevel, levels);
        QVERIFY2(r.aboveTolerance > 0, "the report says which cells the level cap left above 0.02");
    }
    mesh::MeshResult m = base;
    const auto report = mesh::refineHierarchically(m, inputs(levels, tolerance));
    QVERIFY2(report.ok, qPrintable(report.error));
    QCOMPARE(report.baseCells, 2 * n * n);
    QCOMPARE(report.baseVertices, (n + 1) * (n + 1));
    QVERIFY(report.cells > report.baseCells);
    QCOMPARE(report.cells, m.triangles.size());
    QCOMPARE(report.finestLevel, levels);
    QVERIFY2(report.aboveTolerance == 0,
             qPrintable(QStringLiteral("%1 leaves above %2 after %3 levels")
                            .arg(report.aboveTolerance)
                            .arg(tolerance)
                            .arg(levels)));
    QVERIFY(report.markedPerPass.size() > levels); // the last pass marks nothing
    QCOMPARE(report.markedPerPass.last(), 0);
    QVERIFY(report.markedPerPass.first() > 0);
    QVERIFY(report.levelsRun >= levels);

    // The base vertices keep their indices and values; every midpoint took the terrain.
    for (int i = 0; i < base.vertices.size(); ++i) {
        QCOMPARE(m.vertices[i].xy, base.vertices[i].xy);
        QCOMPARE(m.vertices[i].z, base.vertices[i].z);
    }
    QCOMPARE(m.vertices.size(), base.vertices.size() + report.verticesAdded);
    QCOMPARE(report.midpointsFromTerrain, report.verticesAdded);
    for (int i = base.vertices.size(); i < m.vertices.size(); ++i)
        QCOMPARE(m.vertices[i].z, terrainAt(m.vertices[i].xy.x(), m.vertices[i].xy.y()));

    // Conforming: every edge belongs to one cell (boundary) or two; every vertex is used; the
    // cells cover the square exactly once; the plane's cells never split.
    QHash<QPair<int, int>, int> edgeUse;
    QSet<int> used;
    double area = 0.0;
    int levelZero = 0;
    for (const mesh::MeshTriangle &t : m.triangles) {
        QVERIFY(!t.isQuad());
        const QPointF a = m.vertices[t.v0].xy, b = m.vertices[t.v1].xy, c = m.vertices[t.v2].xy;
        const double twice = (b.x() - a.x()) * (c.y() - a.y()) - (c.x() - a.x()) * (b.y() - a.y());
        QVERIFY2(twice > 0, "closure cells are counterclockwise");
        area += twice / 2;
        for (int k = 0; k < 3; ++k) {
            const int p = t.vertex(k), q = t.vertex((k + 1) % 3);
            ++edgeUse[qMakePair(std::min(p, q), std::max(p, q))];
            used.insert(p);
        }
        if (std::fabs(twice / 2 - (kSide / n) * (kSide / n) / 2) < 1e-9)
            ++levelZero;
        // Attributes come from the base cell the centroid lies in.
        const QPointF g = (a + b + c) / 3;
        QCOMPARE(t.tag, quadrantTag(g.x(), g.y()));
    }
    QVERIFY(std::fabs(area - kSide * kSide) < 1e-9 * kSide * kSide);
    QCOMPARE(used.size(), m.vertices.size());
    int boundary = 0;
    for (auto it = edgeUse.cbegin(); it != edgeUse.cend(); ++it) {
        QVERIFY2(*it == 1 || *it == 2, "an edge belongs to one or two cells");
        boundary += *it == 1;
    }
    QVERIFY2(levelZero > 0, "the flat corners stay at level 0");
    QCOMPARE(m.boundaryEdges.size(), boundary);
    QVERIFY(m.boundaryEdges.size() >= 4 * n);
    for (const mesh::MeshEdge &e : m.boundaryEdges) {
        const QPointF p = m.vertices[e.v0].xy, q = m.vertices[e.v1].xy;
        auto onSide = [](const QPointF &v) {
            return v.x() == 0 || v.x() == kSide || v.y() == 0 || v.y() == kSide;
        };
        QVERIFY2(onSide(p) && onSide(q), "closure boundary edges lie on the square");
        QCOMPARE(e.tag, QStringLiteral("domain"));
        QCOMPARE(e.marker, 1);
    }

    // The tree: one BASE row per base triangle, in base order, and one SPLIT row per red split.
    QCOMPARE(m.refineBase.size(), base.triangles.size());
    for (int i = 0; i < base.triangles.size(); ++i) {
        QCOMPARE(m.refineBase[i].v1, base.triangles[i].v0);
        QCOMPARE(m.refineBase[i].v2, base.triangles[i].v1);
        QCOMPARE(m.refineBase[i].v3, base.triangles[i].v2);
    }
    QCOMPARE(m.refineSplit.size(), report.redSplits);
    QVERIFY(report.finestEdge > 0 && report.finestEdge < kSide / n);

    const QDir dir = caseDir(QStringLiteral("refines_where_the_terrain_bends"));
    mesh::InpMeshWriter::UnitInfo units;
    units.linearUnitName = QStringLiteral("SI (m)");
    QVERIFY(writeText(dir.filePath(QStringLiteral("refined.2dm")),
                      mesh::InpMeshWriter::buildSectionText(m, {}, .035, units).toUtf8()));
    QVERIFY(writeText(dir.filePath(QStringLiteral("report.txt")),
                      QStringLiteral("base cells %1 -> cells %2; vertices added %3; red splits %4; "
                                     "finest level %5; finest edge %6; marked per level %7\n")
                          .arg(report.baseCells)
                          .arg(report.cells)
                          .arg(report.verticesAdded)
                          .arg(report.redSplits)
                          .arg(report.finestLevel)
                          .arg(report.finestEdge)
                          .arg([&] {
                              QStringList s;
                              for (int v : report.markedPerPass)
                                  s << QString::number(v);
                              return s.join(' ');
                          }())
                          .toUtf8()));
}

void TestMeshHierarchicalRefinement::midpointWithoutTerrainKeepsTheMeanOfItsEdge()
{
    // A plane: the mean of an edge's ends IS the plane at the midpoint, so a midpoint the terrain
    // cannot place (NaN) still lands on the surface, through the engine's default.
    auto plane = [](double x, double y) { return 10.0 + 0.1 * x + 0.05 * y; };
    mesh::MeshResult m = squareBase(2, plane);
    auto in = inputs(1, 0.0);
    in.residualOf = [](const QPointF *, const double *) { return 1.0; }; // split everything
    in.elevationAt = [](double, double) { return std::numeric_limits<double>::quiet_NaN(); };
    const auto report = mesh::refineHierarchically(m, in);
    QVERIFY2(report.ok, qPrintable(report.error));
    QCOMPARE(report.midpointsFromTerrain, 0);
    QVERIFY(report.verticesAdded > 0);
    QCOMPARE(report.cells, 4 * report.baseCells);
    for (int i = report.baseVertices; i < m.vertices.size(); ++i)
        QVERIFY(std::fabs(m.vertices[i].z - plane(m.vertices[i].xy.x(), m.vertices[i].xy.y())) <
                1e-12);
}

void TestMeshHierarchicalRefinement::refusesWhatItCannotRefine()
{
    {
        mesh::MeshResult m = squareBase(2);
        const auto r = mesh::refineHierarchically(m, inputs(5, 0.1));
        QVERIFY(!r.ok);
        QVERIFY(r.error.contains(QStringLiteral("between 1 and 4")));
        QCOMPARE(m.triangles.size(), 8); // unchanged
    }
    {
        mesh::MeshResult m = squareBase(2);
        m.triangles[0].v3 = m.triangles[1].v2; // a quad
        const auto r = mesh::refineHierarchically(m, inputs(1, 0.1));
        QVERIFY(!r.ok);
        QVERIFY(r.error.contains(QStringLiteral("all-triangle")));
    }
    {
        mesh::MeshResult m = squareBase(2);
        mesh::CellCoupling c;
        c.tri = 0;
        c.nodeId = QStringLiteral("J1");
        m.cellCouplings.append(c);
        const auto r = mesh::refineHierarchically(m, inputs(1, 0.1));
        QVERIFY(!r.ok);
        QVERIFY(r.error.contains(QStringLiteral("cell-indexed")));
    }
    {
        mesh::MeshResult m = squareBase(2);
        auto in = inputs(1, 0.1);
        in.cancelled = [] { return true; };
        const auto r = mesh::refineHierarchically(m, in);
        QVERIFY(!r.ok);
        QCOMPARE(m.triangles.size(), 8);
    }
}

void TestMeshHierarchicalRefinement::writtenTreeValidatesInTheEngineAndATamperedOneDoesNot()
{
    mesh::MeshResult m = squareBase(6);
    const auto report = mesh::refineHierarchically(m, inputs(2, 0.05));
    QVERIFY2(report.ok, qPrintable(report.error));
    QVERIFY2(!m.refineSplit.isEmpty(), "the bump must ask for at least one split");
    const QDir dir = caseDir(QStringLiteral("engine_validation"));
    mesh::InpMeshWriter::UnitInfo units;
    units.linearUnitName = QStringLiteral("SI (m)");

    // Inline: the section rides in the .inp with the cells.
    const QString inlinePath = dir.filePath(QStringLiteral("tree_inline.inp"));
    QVERIFY(
        writeText(inlinePath,
                  deckText() + mesh::InpMeshWriter::buildSectionText(m, {}, .035, units).toUtf8()));
    const EngineCheck inlineCheck = checkInEngine(dir, inlinePath);
    QVERIFY2(inlineCheck.openRc == SWMM_OK, qPrintable(inlineCheck.errors.join('\n')));
    QVERIFY2(inlineCheck.valid == 1, qPrintable(inlineCheck.message));

    // External: the sidecar .2dm carries the section; the .inp points at it.
    const QString externalPath = dir.filePath(QStringLiteral("tree_external.inp"));
    QVERIFY(writeText(externalPath, deckText()));
    QString error;
    QVERIFY2(mesh::InpMeshWriter::writeExternal(externalPath,
                                                dir.filePath(QStringLiteral("tree_external.2dm")),
                                                m, {}, .035, &error, units),
             qPrintable(error));
    const auto readBack = mesh::InpMeshReader::read(externalPath);
    QVERIFY2(readBack.hasMesh, qPrintable(readBack.errorMsg));
    QVERIFY(readBack.isExternal);
    QCOMPARE(readBack.mesh.refineBase.size(), m.refineBase.size());
    QCOMPARE(readBack.mesh.refineSplit.size(), m.refineSplit.size());
    QCOMPARE(readBack.mesh.refineSplit.last().m31, m.refineSplit.last().m31);
    const EngineCheck externalCheck = checkInEngine(dir, externalPath);
    QVERIFY2(externalCheck.openRc == SWMM_OK, qPrintable(externalCheck.errors.join('\n')));
    QVERIFY2(externalCheck.valid == 1, qPrintable(externalCheck.message));

    // Tampered: two midpoints of one split exchanged no longer describe these cells.
    mesh::MeshResult tampered = m;
    std::swap(tampered.refineSplit[0].m12, tampered.refineSplit[0].m23);
    const QString tamperedPath = dir.filePath(QStringLiteral("tree_tampered.inp"));
    QVERIFY(writeText(
        tamperedPath,
        deckText() + mesh::InpMeshWriter::buildSectionText(tampered, {}, .035, units).toUtf8()));
    const EngineCheck tamperedCheck = checkInEngine(dir, tamperedPath);
    QVERIFY2(tamperedCheck.openRc == SWMM_OK, qPrintable(tamperedCheck.errors.join('\n')));
    QCOMPARE(tamperedCheck.valid, 0);
    QVERIFY(!tamperedCheck.message.isEmpty());
    QVERIFY(writeText(dir.filePath(QStringLiteral("engine_check.txt")),
                      QStringLiteral("inline valid=%1\nexternal valid=%2\ntampered valid=%3: %4\n")
                          .arg(inlineCheck.valid)
                          .arg(externalCheck.valid)
                          .arg(tamperedCheck.valid)
                          .arg(tamperedCheck.message)
                          .toUtf8()));
}

QTEST_GUILESS_MAIN(TestMeshHierarchicalRefinement)
#include "test_meshhierarchicalrefinement.moc"
