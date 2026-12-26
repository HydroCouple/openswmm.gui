/**
 * @file      test_meshhierarchicalpipeline.cpp
 * @brief     2D AMR release 1 (G′1): the "Hierarchical (refinable)" terrain method through the
 *            mesh dialog's pipeline on a real DEM. The base mesh must be the plain mesher's mesh
 *            at the same size, every midpoint must take the DEM's own sample, the result must
 *            carry its tree, and the model written from it must validate in the engine.
 *
 * Outputs land under $SWMMVIS_AMR_MESHER_OUTPUT/pipeline (tests/output/amr_mesher_2026-12-19
 * through ctest).
 */
#include "ui/dialogs/meshgenerationdialog.h"
#include "layers/swmmmodellayer.h"
#include "project/openswmmvisworkspace.h"
#include "swmmvisprojectwindow.h"

#include "mesh/inpmeshwriter.h"
#include "mesh/meshresolution.h"
#include "mesh/meshresult.h"
#include "mesh/terrainerrorfield.h"

#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_engine.h>

#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QPromise>
#include <QtTest>

#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include <cmath>
#include <memory>
#include <vector>

namespace
{
double terrainAt(double x, double y)
{
    const double dx = x - 16.0, dy = y - 16.0;
    return 10.0 + 0.02 * x + 0.01 * y + 3.0 * std::exp(-(dx * dx + dy * dy) / 18.0);
}

bool writeText(const QString &path, const QByteArray &bytes)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(bytes) == bytes.size();
}

QByteArray deckText()
{
    return QByteArray("[TITLE]\nHierarchical mesher mode fixture\n\n"
                      "[OPTIONS]\n"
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
} // namespace

namespace
{
/*! Open the written model in the engine and ask whether its tree matches its cells.
 *  Returns the engine's verdict (1 valid, 0 invalid, -1 not opened); `why` collects the
 *  open errors or the check's message. */
int engineRefinementVerdict(const QDir &dir, const QString &inpPath, QString *why)
{
    SWMM_Engine e = swmm_engine_create();
    if (!e)
        return -1;
    const QString base = QFileInfo(inpPath).completeBaseName();
    const QByteArray inp = inpPath.toUtf8();
    const QByteArray rpt = dir.absoluteFilePath(base + QStringLiteral(".rpt")).toUtf8();
    const QByteArray out = dir.absoluteFilePath(base + QStringLiteral(".out")).toUtf8();
    const int rc = swmm_engine_open(e, inp.constData(), rpt.constData(), out.constData(), nullptr);
    int valid = -1;
    if (rc == SWMM_OK) {
        char msg[1024] = {0};
        swmm_2d_refinement_check(e, &valid, msg, int(sizeof msg));
        *why = QString::fromUtf8(msg);
    } else {
        QStringList errors;
        for (int i = 0; i < swmm_get_error_count(e); ++i)
            errors << QString::fromUtf8(swmm_get_error_at(e, i));
        *why = errors.join('\n');
    }
    swmm_engine_close(e);
    swmm_engine_destroy(e);
    return valid;
}
} // namespace

class TestMeshHierarchicalPipeline : public QObject
{
    Q_OBJECT
    using Inputs = MeshGenerationDialog::PipelineInputs;
    using Result = MeshGenerationDialog::PipelineResult;

    static Result run(Inputs inputs)
    {
        QPromise<Result> promise;
        auto future = promise.future();
        promise.start();
        MeshGenerationDialog::runMeshPipeline(promise, inputs);
        promise.finish();
        Result result;
        if (future.resultCount())
            result = future.result();
        return result;
    }

    /*! A 40 × 40 m DEM at 1 m over (-4..36)², the bump terrain sampled at pixel centers, and
     *  the pipeline inputs for a 32 × 32 m domain meshed at 4 m. */
    static bool prepareFixture(const QDir &dir, Inputs &in)
    {
        if (!QDir().mkpath(dir.path()))
            return false;
        in.inpPath = dir.absoluteFilePath(QStringLiteral("model.inp"));
        in.dtmPath = dir.absoluteFilePath(QStringLiteral("terrain.tif"));
        if (!writeText(in.inpPath, deckText()))
            return false;
        GDALAllRegister();
        auto *driver = GetGDALDriverManager()->GetDriverByName("GTiff");
        if (!driver)
            return false;
        auto *dataset =
            driver->Create(in.dtmPath.toUtf8().constData(), 40, 40, 1, GDT_Float32, nullptr);
        if (!dataset)
            return false;
        OGRSpatialReference projected;
        projected.importFromEPSG(3857);
        char *wkt = nullptr;
        projected.exportToWkt(&wkt);
        in.meshCRSWkt = QString::fromUtf8(wkt);
        dataset->SetProjection(wkt);
        CPLFree(wkt);
        double transform[] = {-4, 1, 0, 36, 0, -1};
        const auto geoResult = dataset->SetGeoTransform(transform);
        std::vector<float> values(1600);
        for (int row = 0; row < 40; ++row)
            for (int col = 0; col < 40; ++col)
                values[std::size_t(row) * 40 + col] =
                    float(terrainAt(-4 + col + 0.5, 36 - row - 0.5));
        const auto writeResult = dataset->GetRasterBand(1)->RasterIO(
            GF_Write, 0, 0, 40, 40, values.data(), 40, 40, GDT_Float32, 0, 0);
        GDALClose(dataset);
        if (geoResult != CE_None || writeResult != CE_None)
            return false;
        in.modelExtent = MapExtent(0, 0, 32, 32);
        in.domains = {QPolygonF(QVector<QPointF>{{0, 0}, {32, 0}, {32, 32}, {0, 32}})};
        in.meshLinearUnitName = QStringLiteral("metre");
        in.mapNodesAfterGen = false;
        in.quadMode = 0;
        in.outputMode = mesh::MeshOutputMode::External;
        mesh::ResolutionSettings r;
        r.minimumM = 4.0;
        r.maximumM = 4.0;
        r.toleranceM = 0.02;
        r.alignTerrain = false;
        r.terrain = mesh::ResolutionSettings::Terrain::Hierarchical;
        r.hierarchyLevels = 2;
        in.resolution = r;
        return true;
    }

private slots:
    void hierarchicalModeRefinesTheDemAndValidatesInTheEngine()
    {
        QString root = qEnvironmentVariable("SWMMVIS_AMR_MESHER_OUTPUT");
        if (root.isEmpty())
            root = QDir::current().filePath(QStringLiteral("amr_mesher_output"));
        const QDir dir(root + QStringLiteral("/pipeline"));
        Inputs in;
        QVERIFY(prepareFixture(dir, in));

        // The plain mesh at the same size: the hierarchical mesh's level 0 must be exactly it.
        // Both read the same terrain reference: a hierarchy averages the DEM at its finest
        // cell size (4 m / 2^2 = 1 m) by default, so the plain run asks for that scale.
        Inputs plainIn = in;
        plainIn.resolution->terrain = mesh::ResolutionSettings::Terrain::Off;
        plainIn.resolution->toleranceM.reset();
        plainIn.resolution->averagingM = 1.0;
        const Result plain = run(plainIn);
        QVERIFY2(plain.ok, qPrintable(plain.errorMsg));
        QVERIFY(!plain.meshResult.hasRefinement());

        const Result result = run(in);
        QVERIFY2(result.ok, qPrintable(result.errorMsg));
        const QJsonObject h = result.metrics[QStringLiteral("hierarchy")].toObject();
        QVERIFY2(!h.isEmpty(), "the hierarchy metrics are reported");
        const int baseCells = h[QStringLiteral("baseCells")].toInt();
        const int baseVertices = h[QStringLiteral("baseVertices")].toInt();
        QCOMPARE(baseCells, plain.meshResult.triangles.size());
        QCOMPARE(baseVertices, plain.meshResult.vertices.size());
        QVERIFY2(h[QStringLiteral("cells")].toInt() > baseCells, "the bump asked for levels");
        QVERIFY(h[QStringLiteral("finestLevel")].toInt() >= 1);
        QVERIFY(h[QStringLiteral("finestLevel")].toInt() <= 2);
        QCOMPARE(h[QStringLiteral("cells")].toInt(), result.meshResult.triangles.size());
        QVERIFY(result.summary.contains(QStringLiteral("Hierarchical refinement")));

        const mesh::MeshResult &m = result.meshResult;
        QVERIFY(m.hasRefinement());
        QCOMPARE(m.refineBase.size(), baseCells);
        for (int i = 0; i < baseCells; ++i) {
            const mesh::MeshTriangle &p = plain.meshResult.triangles[i];
            QCOMPARE(m.refineBase[i].v1, p.v0);
            QCOMPARE(m.refineBase[i].v2, p.v1);
            QCOMPARE(m.refineBase[i].v3, p.v2);
        }
        for (int i = 0; i < baseVertices; ++i) {
            QCOMPARE(m.vertices[i].xy, plain.meshResult.vertices[i].xy);
            QCOMPARE(m.vertices[i].z, plain.meshResult.vertices[i].z);
        }

        // Every midpoint is the DEM's own bilinear sample at that point: the composite terrain
        // reference with no rim, feature or flattening override in this fixture.
        mesh::TerrainErrorField field;
        QVERIFY2(field.open(in.dtmPath, in.meshCRSWkt, QRectF(0, 0, 32, 32), 1.0, 16),
                 qPrintable(field.errorMsg()));
        int compared = 0;
        for (int i = baseVertices; i < m.vertices.size(); ++i) {
            const double sample = field.sampleAt(m.vertices[i].xy.x(), m.vertices[i].xy.y());
            if (!std::isfinite(sample))
                continue;
            QCOMPARE(m.vertices[i].z, sample);
            ++compared;
        }
        QVERIFY2(compared > 0, "midpoints inside the DEM were compared");
        QCOMPARE(h[QStringLiteral("midpointsFromTerrain")].toInt(),
                 m.vertices.size() - baseVertices);

        // Written as Project Save would write it, the model's tree validates in the engine.
        QString error;
        mesh::InpMeshWriter::UnitInfo units;
        units.linearUnitName = QStringLiteral("SI (m)");
        QVERIFY(!result.meshPath.isEmpty());
        QVERIFY2(mesh::InpMeshWriter::writeExternal(in.inpPath, result.meshPath, m, result.coupling,
                                                    .035, &error, units),
                 qPrintable(error));
        QString why;
        QVERIFY2(engineRefinementVerdict(dir, in.inpPath, &why) == 1, qPrintable(why));
        QVERIFY(writeText(dir.absoluteFilePath(QStringLiteral("summary.txt")),
                          (result.summary + QStringLiteral("\n\nmetrics.hierarchy: ") +
                           QString::fromUtf8(QJsonDocument(h).toJson()))
                              .toUtf8()));
    }

    /*! Strict sizing on a hierarchy. Red-green levels can step the nominal size by 2 across a
     *  level boundary: the green half of a coarser cell beside the green half of the next finer
     *  one is 4:1 in area, and the 2:1 balance bounds it there. So Strict holds the base mesh
     *  to the transition and the delivered mesh to the transition times 2. At the default
     *  transition 2.0 and a 0.05 m tolerance this fixture delivers two faces above 2.0 (the
     *  owner's refusal); at 1.45 some faces also exceed 1.45 times sqrt(2). */
    void strictSizingAllowsTheTreesLevelStep()
    {
        QString root = qEnvironmentVariable("SWMMVIS_AMR_MESHER_OUTPUT");
        if (root.isEmpty())
            root = QDir::current().filePath(QStringLiteral("amr_mesher_output"));
        const struct {
            double transition, tolerance;
        } cases[] = {{2.0, 0.05}, {1.45, 0.02}};
        for (const auto &c : cases) {
            const QString label =
                QStringLiteral("transition %1, tolerance %2 m").arg(c.transition).arg(c.tolerance);
            const QDir dir(root + QStringLiteral("/strict_level_step_%1").arg(c.transition));
            Inputs in;
            QVERIFY(prepareFixture(dir, in));
            in.resolution->sizing = mesh::ResolutionSettings::Sizing::Strict;
            in.resolution->transition = c.transition;
            in.resolution->toleranceM = c.tolerance;

            const Result result = run(in);
            QVERIFY2(result.ok, qPrintable(label + QStringLiteral(": ") + result.errorMsg));
            QVERIFY(result.meshResult.hasRefinement());
            const QJsonObject s = result.metrics[QStringLiteral("sizingAudit")].toObject();
            QVERIFY2(s[QStringLiteral("limitsSatisfied")].toBool(), qPrintable(label));
            QCOMPARE(s[QStringLiteral("allowedAdjacentRatio")].toDouble(), 2.0 * c.transition);
            QCOMPARE(s[QStringLiteral("baseTransitionFaces")].toInt(-1), 0);
            QVERIFY2(s[QStringLiteral("largestAdjacentRatio")].toDouble() > c.transition,
                     qPrintable(label + QStringLiteral(": a level step above the transition "
                                                       "itself was delivered")));
        }
    }

    /*! Allowing the level step does not loosen the base mesh: a transition no unstructured
     *  base mesh meets is still refused under Strict, and the refusal names the base mesh. */
    void strictSizingStillHoldsTheBaseMeshToTheTransition()
    {
        QString root = qEnvironmentVariable("SWMMVIS_AMR_MESHER_OUTPUT");
        if (root.isEmpty())
            root = QDir::current().filePath(QStringLiteral("amr_mesher_output"));
        const QDir dir(root + QStringLiteral("/strict_base_transition"));
        Inputs in;
        QVERIFY(prepareFixture(dir, in));
        in.resolution->sizing = mesh::ResolutionSettings::Sizing::Strict;
        in.resolution->transition = 1.05;

        const Result result = run(in);
        QVERIFY(!result.ok);
        QVERIFY2(result.errorMsg.contains(QStringLiteral("base mesh")),
                 qPrintable(result.errorMsg));
    }

    /*! The plan's G'1 gate on the real model: Bellinge remeshed in hierarchical mode through
     *  the dialog's own collector, its junctions constrained and mapped onto the refined cells,
     *  written as Project Save writes it, opens in the engine with a valid tree. Minutes on a
     *  713-subcatchment model, so it runs only with SWMMVIS_AMR_BELLINGE=1; the staged copies
     *  and the result stay under the output folder and the example is never written. */
    void bellingeRemeshValidatesInTheEngine()
    {
        if (qEnvironmentVariable("SWMMVIS_AMR_BELLINGE") != "1")
            QSKIP("Set SWMMVIS_AMR_BELLINGE=1 to remesh Bellinge hierarchically (minutes).");
        const QString repo = qEnvironmentVariable("SWMMVIS_AMR_REPO_DIR");
        QVERIFY2(!repo.isEmpty(), "SWMMVIS_AMR_REPO_DIR names the GUI checkout");
        const QDir source(repo + QStringLiteral("/examples/bellinge_2d"));
        QString root = qEnvironmentVariable("SWMMVIS_AMR_MESHER_OUTPUT");
        if (root.isEmpty())
            root = QDir::current().filePath(QStringLiteral("amr_mesher_output"));
        const QDir dir(root + QStringLiteral("/bellinge"));
        QVERIFY(dir.mkpath(QStringLiteral(".")));
        const QString name = QStringLiteral("BellingeSWMM_v021_nopervious");
        for (const QString &file : {name + QStringLiteral(".inp"), name + QStringLiteral(".2dm"),
                                    QStringLiteral("rg_bellinge_Jun2010_Aug2021.dat")}) {
            const QString to = dir.filePath(file);
            if (QFileInfo::exists(to))
                QVERIFY(QFile::remove(to));
            QVERIFY2(QFile::copy(source.filePath(file), to), qPrintable(file));
        }
        const QString inpPath = dir.filePath(name + QStringLiteral(".inp"));
        const QString demPath = source.filePath(QStringLiteral("output_SRTMGL1.tif"));
        QVERIFY(QFileInfo::exists(demPath));

        // Faithful inputs: the real model through the dialog's own collector.
        std::unique_ptr<OpenSWMMVisWorkspace> workspace(
            OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
        auto window = std::make_unique<SWMMVisProjectWindow>(workspace.get(), inpPath, nullptr);
        QList<QString> warnings, errors;
        QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join('\n')));
        Inputs in;
        {
            MeshGenerationDialog dialog(window.get(), nullptr);
            QString error;
            QVERIFY2(dialog.collectInputs(&in, &error), qPrintable(error));
            dialog.reject();
        }
        // The dissolved subcatchments bound the domain, as they bound the shipped mesh.
        in.boundaryKind = Inputs::BoundaryKind::Subcatchments;
        if (in.subcatchPolys.isEmpty()) {
            SWMMModelLayer *layer = window->modelLayer();
            for (int i = 0; i < layer->cachedSubcatchCount(); ++i) {
                auto verts = layer->cachedSubcatchVertices(i);
                if (verts.size() >= 3)
                    in.subcatchPolys.append(std::move(verts));
            }
        }
        QVERIFY(!in.subcatchPolys.isEmpty());
        in.includeJunctions = true;
        in.includeConduits = false;
        in.candidateLinks.clear();
        in.includeSubcatch = false; // tagged cells would name a SUBCATCHMENT in the node map
        in.quadRegions.clear();
        in.patches.clear();
        in.quadMode = 0;
        in.dtmPath = demPath;
        in.mapNodesAfterGen = true;
        in.outputMode = mesh::MeshOutputMode::External;
        in.meshOutputPath = dir.filePath(name + QStringLiteral("_hierarchical.2dm"));
        mesh::ResolutionSettings r;
        r.minimumM = 30.0;
        r.maximumM = 30.0;
        r.toleranceM = 0.3;
        r.alignTerrain = false;
        r.terrain = mesh::ResolutionSettings::Terrain::Hierarchical;
        r.hierarchyLevels = 2;
        in.resolution = r;

        const Result result = run(in);
        QVERIFY2(result.ok, qPrintable(result.errorMsg));
        const mesh::MeshResult &m = result.meshResult;
        QVERIFY(m.hasRefinement());
        QVERIFY(!m.hasQuads());
        const QJsonObject h = result.metrics[QStringLiteral("hierarchy")].toObject();
        QVERIFY2(h[QStringLiteral("cells")].toInt() > h[QStringLiteral("baseCells")].toInt(),
                 "the terrain asked for levels");
        QCOMPARE(h[QStringLiteral("cells")].toInt(), m.triangles.size());
        QCOMPARE(m.refineBase.size(), h[QStringLiteral("baseCells")].toInt());
        QVERIFY2(!result.coupling.vertexToNode.isEmpty() ||
                     !result.coupling.triangleToNode.isEmpty(),
                 "the junctions were mapped onto the refined mesh");
        for (auto it = result.coupling.triangleToNode.cbegin();
             it != result.coupling.triangleToNode.cend(); ++it)
            QVERIFY(it.key() >= 0 && it.key() < m.triangles.size());

        QString error;
        mesh::InpMeshWriter::UnitInfo units;
        units.linearUnitName = in.meshLinearUnitName;
        units.sourceCrsTag = in.meshCRSTag;
        QVERIFY(!result.meshPath.isEmpty());
        QVERIFY2(mesh::InpMeshWriter::writeExternal(inpPath, result.meshPath, m, result.coupling,
                                                    .035, &error, units),
                 qPrintable(error));
        QString why;
        QVERIFY2(engineRefinementVerdict(dir, inpPath, &why) == 1, qPrintable(why));
        QVERIFY(writeText(dir.absoluteFilePath(QStringLiteral("summary.txt")),
                          (result.summary + QStringLiteral("\n\nmetrics.hierarchy: ") +
                           QString::fromUtf8(QJsonDocument(h).toJson()))
                              .toUtf8()));
    }
};

QTEST_MAIN(TestMeshHierarchicalPipeline)
#include "test_meshhierarchicalpipeline.moc"
