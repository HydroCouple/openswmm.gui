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

#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "project/openswmmvisworkspace.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/import/featurelayerimporter.h"
#include "ui/dialogs/import/importplanning.h"

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>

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

        ImportMapping junctions;
        junctions.kind = TargetKind::Junction;
        junctions.ensureBinding(QStringLiteral("name")).sourceField = QStringLiteral("ID");
        junctions.ensureBinding(QStringLiteral("invertElev")).sourceField =
            QStringLiteral("INVERT");

        ImportMapping conduits;
        conduits.kind = TargetKind::Conduit;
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
