/**
 * @file      test_importfeaturelayer.cpp
 * @brief     Import Feature Layer → SWMM Objects: timing and end-to-end checks against a real
 *            project window (workplans/IMPORT_FEATURE_LAYER_SPEED_AND_DEFAULTS_PLAN_2026-12-07.md).
 *
 * Writes a synthetic GeoPackage (N junction points, N-1 conduit polylines that chain them) under
 * tests/output/import_feature_layer_2026-12-07/, then times each import stage (source read, plan,
 * execute, undo, redo) through the production FeatureLayerImporter against a loaded
 * SWMMVisProjectWindow, so every listener of the model layer's signals is connected as in the app.
 * Timings append to timings.csv in the same folder. N comes from IMPORT_PERF_N (default 5000) and
 * the CSV label from IMPORT_PERF_LABEL.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "core/preferencesmanager.h"
#include "core/unitsystem.h"
#include "layers/swmmmodellayer.h"
#include "map/importcommands.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "project/openswmmvisworkspace.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/import/featurelayerimporter.h"
#include "ui/dialogs/import/importdefaults.h"
#include "ui/dialogs/import/importplanning.h"

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_tables.h>

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTest>
#include <QTextStream>
#include <QUndoStack>

#ifndef IMPORT_FEATURE_LAYER_OUT_DIR
#define IMPORT_FEATURE_LAYER_OUT_DIR "import_feature_layer_output"
#endif

using namespace openswmmvis::import;

namespace
{

/** @brief Locate a GUI fixture input.
 * @param[in] name Required Latin-1 filename under SWMMVIS_GUI_TEST_DATA or ".".
 * @return Joined path without checking existence. */
QString fixture(const char *name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
        .filePath(QLatin1String(name));
}

/** @brief Retained output folder for this test, created on demand.
 * @return Absolute folder path; creation failure surfaces on the first write. */
QDir outDir()
{
    QDir().mkpath(QStringLiteral(IMPORT_FEATURE_LAYER_OUT_DIR));
    return QDir(QStringLiteral(IMPORT_FEATURE_LAYER_OUT_DIR));
}

/** @brief Synthetic grid position of junction \p i: 100 per row, 10 map units apart, far from the
 *  fixture's own nodes (all within ±3000) so no endpoint snaps to them.
 * @param[in] i Zero-based junction ordinal.
 * @return Model-CRS coordinate. */
QPointF gridPoint(int i)
{
    return {1.0e6 + double(i % 100) * 10.0, 1.0e6 + double(i / 100) * 10.0};
}

/** @brief Write the synthetic source GeoPackage, replacing any previous copy.
 * @param[in] path Destination .gpkg path.
 * @param[in] n Junction count; the conduit layer holds n-1 polylines from junction i to i+1, each
 *   with one interior vertex. Both layers carry twenty extra text fields like a wide GIS export.
 * @return True when both layers were written in full. */
bool writeSource(const QString &path, int n)
{
    QFile::remove(path);
    GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("GPKG");
    if (!drv)
        return false;
    GDALDataset *ds = drv->Create(path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr);
    if (!ds)
        return false;
    const std::unique_ptr<GDALDataset> closer(ds);

    auto addFields = [](OGRLayer *layer, const char *numeric) {
        OGRFieldDefn id("ID", OFTString);
        OGRFieldDefn value(numeric, OFTReal);
        if (layer->CreateField(&id) != OGRERR_NONE || layer->CreateField(&value) != OGRERR_NONE)
            return false;
        for (int k = 0; k < 20; ++k) {
            OGRFieldDefn extra(QStringLiteral("EXTRA_%1").arg(k).toUtf8().constData(), OFTString);
            if (layer->CreateField(&extra) != OGRERR_NONE)
                return false;
        }
        return true;
    };
    auto fillExtras = [](OGRFeature &f, int i) {
        for (int k = 0; k < 20; ++k)
            f.SetField(QStringLiteral("EXTRA_%1").arg(k).toUtf8().constData(),
                       QStringLiteral("value %1-%2").arg(i).arg(k).toUtf8().constData());
    };

    OGRLayer *points = ds->CreateLayer("junctions", nullptr, wkbPoint, nullptr);
    OGRLayer *lines = ds->CreateLayer("conduits", nullptr, wkbLineString, nullptr);
    if (!points || !lines || !addFields(points, "INVERT") || !addFields(lines, "ROUGH"))
        return false;

    if (ds->StartTransaction() != OGRERR_NONE)
        return false;
    for (int i = 0; i < n; ++i) {
        OGRFeature f(points->GetLayerDefn());
        f.SetField("ID", QStringLiteral("IMPJ%1").arg(i).toUtf8().constData());
        f.SetField("INVERT", 100.0 - double(i) * 0.001);
        fillExtras(f, i);
        const QPointF p = gridPoint(i);
        OGRPoint g(p.x(), p.y());
        f.SetGeometry(&g);
        if (points->CreateFeature(&f) != OGRERR_NONE)
            return false;
    }
    for (int i = 0; i + 1 < n; ++i) {
        OGRFeature f(lines->GetLayerDefn());
        f.SetField("ID", QStringLiteral("IMPC%1").arg(i).toUtf8().constData());
        f.SetField("ROUGH", 0.015);
        fillExtras(f, i);
        const QPointF a = gridPoint(i), b = gridPoint(i + 1);
        OGRLineString g;
        g.addPoint(a.x(), a.y());
        g.addPoint((a.x() + b.x()) / 2.0, (a.y() + b.y()) / 2.0 + 1.0);
        g.addPoint(b.x(), b.y());
        f.SetGeometry(&g);
        if (lines->CreateFeature(&f) != OGRERR_NONE)
            return false;
    }
    return ds->CommitTransaction() == OGRERR_NONE;
}

/** @brief The mapping the dialog starts from for \p kind: Preferences → Object Defaults and
 *  derived values (no terrain), as ImportFeatureLayerDialog pre-fills it.
 * @param[in] kind Target kind.
 * @return Mapping holding only the pre-filled bindings. */
ImportMapping startMapping(TargetKind kind)
{
    ImportMapping m;
    m.kind = kind;
    const bool si = UnitSystem::instance()->isSI();
    m.bindings =
        prefilledBindings(kind, PreferencesManager::instance()->objectDefaults(si), si, false, {});
    return m;
}

} // namespace

class TestImportFeatureLayer : public QObject
{
    Q_OBJECT

private slots:
    /** @brief Register GDAL, write the synthetic source and load the fixture into a project
     *  window whose model layer is the import target. */
    void initTestCase()
    {
        GDALAllRegister();
        m_n = qEnvironmentVariableIntValue("IMPORT_PERF_N");
        if (m_n < 2)
            m_n = 5000;
        m_source = outDir().absoluteFilePath(QStringLiteral("synthetic_%1.gpkg").arg(m_n));
        QVERIFY2(writeSource(m_source, m_n), qPrintable(m_source));

        m_workspace = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        QVERIFY(m_workspace);
        m_window =
            new SWMMVisProjectWindow(m_workspace, fixture("typed_selection_fixture.inp"), nullptr);
        QList<QString> warnings, errors;
        QVERIFY2(m_window->loadModel(warnings, errors), qPrintable(errors.join('\n')));
        QTest::qWait(50);
    }

    /** @brief Delete the project window before its workspace. */
    void cleanupTestCase()
    {
        delete m_window;
        delete m_workspace;
    }

    /** @brief Import N junctions then N-1 snapped conduits, undo both, redo both. Each stage is
     *  timed and appended to timings.csv; counts are checked after every stage. */
    void importUndoRedoTimings()
    {
        SWMMModelLayer *model = m_window->modelLayer();
        MapCanvas *canvas = m_window->canvas();
        QVERIFY(model && canvas && canvas->undoStack());
        SWMM_Engine eng = model->engine();
        const int nodes0 = swmm_node_count(eng);
        const int links0 = swmm_link_count(eng);
        const int stack0 = canvas->undoStack()->count();

        // Mimic the dialog's modal QProgressDialog, whose setValue() runs the event loop.
        const auto progress = [](int, int) {
            QCoreApplication::processEvents();
            return true;
        };

        ImportMapping junctions = startMapping(TargetKind::Junction);
        junctions.ensureBinding(QStringLiteral("name")).sourceField = QStringLiteral("ID");
        junctions.ensureBinding(QStringLiteral("invertElev")).sourceField =
            QStringLiteral("INVERT");

        ImportMapping conduits = startMapping(TargetKind::Conduit);
        conduits.ensureBinding(QStringLiteral("name")).sourceField = QStringLiteral("ID");
        conduits.ensureBinding(QStringLiteral("roughness")).sourceField = QStringLiteral("ROUGH");
        conduits.endpointsSnap = true;
        conduits.snapToleranceMapUnits = 0.5;

        QElapsedTimer t;
        const auto runImport = [&](const ImportMapping &mapping, const char *layer, const char *tag,
                                   int expected) {
            FeatureLayerImporter importer(nullptr, model, canvas, mapping);
            SourceSpec spec;
            spec.filePath = m_source;
            spec.layerName = QLatin1String(layer);

            t.start();
            QString error;
            const QVector<SourceFeature> features =
                FeatureLayerImporter::readSourceFeatures(spec, &error);
            record(QStringLiteral("%1_read").arg(QLatin1String(tag)), t.elapsed());
            QVERIFY2(error.isEmpty(), qPrintable(error));

            t.start();
            const ModelSnapshot snapshot = importer.captureModelSnapshot();
            const ImportPlan plan = buildImportPlan(mapping, snapshot, features);
            record(QStringLiteral("%1_plan").arg(QLatin1String(tag)), t.elapsed());
            QCOMPARE(plan.errorCount, 0);
            QCOMPARE(plan.createCount, expected);

            t.start();
            const ImportPlan result = importer.execute(plan, progress);
            record(QStringLiteral("%1_execute").arg(QLatin1String(tag)), t.elapsed());
            QCOMPARE(result.errorCount, 0);
            QCOMPARE(result.createCount, expected);
        };

        runImport(junctions, "junctions", "junctions", m_n);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(swmm_node_count(eng), nodes0 + m_n);

        runImport(conduits, "conduits", "conduits", m_n - 1);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(swmm_link_count(eng), links0 + m_n - 1);
        QCOMPARE(canvas->undoStack()->count(), stack0 + 2);

        // Spot-check one conduit: snapped to the junctions created by the first import.
        const int c0 = swmm_link_index(eng, "IMPC0");
        QVERIFY(c0 >= 0);
        int from = -1, to = -1;
        QCOMPARE(swmm_link_get_from_node(eng, c0, &from), 0);
        QCOMPARE(swmm_link_get_to_node(eng, c0, &to), 0);
        QCOMPARE(QString::fromUtf8(swmm_node_id(eng, from)), QStringLiteral("IMPJ0"));
        QCOMPARE(QString::fromUtf8(swmm_node_id(eng, to)), QStringLiteral("IMPJ1"));

        // Derived length = the model's own measure of the drawn polyline; mapped roughness.
        double length = 0.0, roughness = 0.0;
        QCOMPARE(swmm_link_get_length(eng, c0, &length), 0);
        QCOMPARE(swmm_link_get_roughness(eng, c0, &roughness), 0);
        const QVector<QPointF> drawn = {gridPoint(0), (gridPoint(0) + gridPoint(1)) / 2.0 +
                                                          QPointF(0.0, 1.0),
                                        gridPoint(1)};
        QVERIFY(length > 10.0);
        QCOMPARE(length, model->polylineLengthInModelUnits(drawn));
        QCOMPARE(roughness, 0.015);
        // Required max depth from Preferences → Object Defaults.
        double maxDepth = -1.0;
        QCOMPARE(swmm_node_get_max_depth(eng, from, &maxDepth), 0);
        const bool si = UnitSystem::instance()->isSI();
        QCOMPARE(maxDepth, PreferencesManager::instance()->objectDefaults(si).junctionMaxDepth);

        t.start();
        canvas->undoStack()->undo();
        canvas->undoStack()->undo();
        QCoreApplication::processEvents();
        record(QStringLiteral("undo_both"), t.elapsed());
        QCOMPARE(swmm_node_count(eng), nodes0);
        QCOMPARE(swmm_link_count(eng), links0);

        t.start();
        canvas->undoStack()->redo();
        canvas->undoStack()->redo();
        QCoreApplication::processEvents();
        record(QStringLiteral("redo_both"), t.elapsed());
        QCOMPARE(swmm_node_count(eng), nodes0 + m_n);
        QCOMPARE(swmm_link_count(eng), links0 + m_n - 1);
        QCOMPARE(model->nodeIndex(QStringLiteral("IMPJ%1").arg(m_n - 1)) >= 0, true);
        QCOMPARE(model->linkIndex(QStringLiteral("IMPC%1").arg(m_n - 2)) >= 0, true);
    }

    /** @brief The import's attribute command writes references by name, keeps a cross-section's
     *  geometry when it changes the shape, keeps a weir's shape in step with its type, and undoes
     *  all of it. */
    void adapterWritesFollowRowSemantics()
    {
        SWMMModelLayer *model = m_window->modelLayer();
        MapCanvas *canvas = m_window->canvas();
        QVERIFY(model && canvas && canvas->undoStack());
        SWMM_Engine eng = model->engine();
        QUndoStack *stack = canvas->undoStack();
        const auto push = [&](quint8 kind, const QString &name, const QVariantMap &values) {
            stack->push(new SetAdapterPropertiesCommand(
                model, kind, name, values,
                SetAdapterPropertiesCommand::readValues(model, kind, name, values), canvas));
        };

        // Outfall O1: a stage time series named by a string, then the TIMESERIES type; the map's
        // key order ("outfallTimeseries" < "outfallType") is not the write order that matters.
        const int o1 = swmm_node_index(eng, "O1");
        QVERIFY(o1 >= 0);
        push(SWMMModelLayer::kKindNode, QStringLiteral("O1"),
             {{QStringLiteral("outfallType"), 4},
              {QStringLiteral("outfallTimeseries"), QStringLiteral("TS1")}});
        int type = -1, series = -1;
        QCOMPARE(swmm_node_get_outfall_type(eng, o1, &type), 0);
        QCOMPARE(swmm_node_get_outfall_timeseries(eng, o1, &series), 0);
        QCOMPARE(type, 4);
        QCOMPARE(series, swmm_table_index(eng, "TS1"));
        stack->undo();
        QCOMPARE(swmm_node_get_outfall_type(eng, o1, &type), 0);
        QCOMPARE(type, 0); // FREE again

        // Conduit C1: shape RECT_CLOSED with its two dimensions.
        const int c1 = swmm_link_index(eng, "C1");
        QVERIFY(c1 >= 0);
        push(SWMMModelLayer::kKindLink, QStringLiteral("C1"),
             {{QStringLiteral("geom1"), 3.0},
              {QStringLiteral("geom2"), 4.0},
              {QStringLiteral("xsectShape"), 2}});
        int shape = -1;
        double g1 = 0.0, g2 = 0.0;
        QCOMPARE(swmm_link_get_xsect(eng, c1, &shape, &g1, &g2, nullptr, nullptr), 0);
        QCOMPARE(shape, 2);
        QCOMPARE(g1, 3.0);
        QCOMPARE(g2, 4.0);
        stack->undo();
        QCOMPARE(swmm_link_get_xsect(eng, c1, &shape, &g1, nullptr, nullptr, nullptr), 0);
        QCOMPARE(shape, 0);
        QCOMPARE(g1, 1.0);

        // A V-notch weir takes the triangular shape, as the Attribute Table sets it.
        stack->push(new AddLinkCommand(model, QStringLiteral("W_IMPORT"), /*Weir*/ 3,
                                       QStringLiteral("J1"), QStringLiteral("O1"), {}, canvas));
        const int w = swmm_link_index(eng, "W_IMPORT");
        QVERIFY(w >= 0);
        push(SWMMModelLayer::kKindLink, QStringLiteral("W_IMPORT"), {{QStringLiteral("weirType"), 2}});
        QCOMPARE(swmm_link_get_weir_type(eng, w, &type), 0);
        QCOMPARE(type, 2);
        QCOMPARE(swmm_link_get_xsect(eng, w, &shape, nullptr, nullptr, nullptr, nullptr), 0);
        QCOMPARE(shape, 5); // TRIANGULAR
        stack->undo();
        QCOMPARE(swmm_link_get_xsect(eng, w, &shape, nullptr, nullptr, nullptr, nullptr), 0);
        QCOMPARE(shape, 3); // RECT_OPEN, the TRANSVERSE weir's shape
        stack->undo();
        QVERIFY(swmm_link_index(eng, "W_IMPORT") < 0);
    }

private:
    /** @brief Log one stage timing and append it to timings.csv.
     * @param[in] stage Stage key, e.g. "junctions_execute".
     * @param[in] ms Elapsed milliseconds. */
    void record(const QString &stage, qint64 ms)
    {
        qInfo().noquote()
            << QStringLiteral("[import-timing] n=%1 %2 %3 ms").arg(m_n).arg(stage).arg(ms);
        QFile csv(outDir().absoluteFilePath(QStringLiteral("timings.csv")));
        const bool fresh = !csv.exists();
        if (!csv.open(QIODevice::Append | QIODevice::Text))
            return;
        QTextStream out(&csv);
        if (fresh)
            out << "timestamp,label,n,stage,ms\n";
        out << QDateTime::currentDateTimeUtc().toString(Qt::ISODate) << ','
            << qEnvironmentVariable("IMPORT_PERF_LABEL", QStringLiteral("unlabeled")) << ',' << m_n
            << ',' << stage << ',' << ms << '\n';
    }

    int m_n = 5000;
    QString m_source;
    OpenSWMMVisWorkspace *m_workspace = nullptr;
    SWMMVisProjectWindow *m_window = nullptr;
};

QTEST_MAIN(TestImportFeatureLayer)
#include "test_importfeaturelayer.moc"
