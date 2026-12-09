// SPDX-License-Identifier: GPL-3.0-or-later
/*! \file test_particletracecontroller.cpp
 *  \brief Particle Tracer dialog and controller: the run leaves the GUI thread and reports
 *  progress and messages, cancel removes the partial sidecar, the four release geometry sources
 *  arrive in the results file's coordinates, cell and polygon releases start inside their
 *  cells, and several traces coexist on one results layer.
 *
 *  Outputs: tests/gui/data/output_particle_trace_controller/ (never committed).
 */
#include "feature/featureroles.h"
#include "layers/featurelayer.h"
#include "layers/particletracelayer.h"
#include "layers/swmm2dresultslayer.h"
#include "map/mapcanvas.h"
#include "output/particletracecontroller.h"
#include "output/particletracefile.h"
#include "particletrace_fixture.h"
#include "project/openswmmvisworkspace.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/particletracedialog.h"
#include <QDir>
#include <QFileInfo>
#include <QLineEdit>
#include <QListWidget>
#include <QSignalSpy>
#include <QTest>
#include <algorithm>
#include <memory>

using namespace openswmmvis::particles;
using openswmmvis::feature::Feature;
using openswmmvis::feature::GeometryType;
using openswmmvis::feature::Part;

namespace
{
QString outputDir()
{
    QDir().mkpath(PARTICLE_TRACE_CONTROLLER_TEST_OUTPUT);
    return QStringLiteral(PARTICLE_TRACE_CONTROLLER_TEST_OUTPUT);
}

SWMM2DResultsLayer *addResultsLayer(MapCanvas *canvas, const QString &h5)
{
    auto source = std::make_unique<HDF5Mesh2DSource>();
    if (!source->open(h5))
        return nullptr;
    auto *results = new SWMM2DResultsLayer(QStringLiteral("2D Results"));
    results->setProperty("snoopy_h5_path", QFileInfo(h5).absoluteFilePath());
    results->setSource(std::move(source));
    canvas->addLayer(results, false);
    return results;
}

QList<ParticleTraceLayer *> traceLayers(MapCanvas *canvas)
{
    QList<ParticleTraceLayer *> traces;
    for (OpenSWMMVisLayer *layer : canvas->layers())
        if (auto *trace = qobject_cast<ParticleTraceLayer *>(layer))
            traces.append(trace);
    return traces;
}

/*! One feature of \p type on a fresh GeoPackage table. */
FeatureLayer *featureLayer(const QString &gpkg, const QString &table, GeometryType type,
                           const QVector<QPointF> &pts)
{
    QString error;
    auto *layer =
        FeatureLayer::create(gpkg, table, type, {}, {}, {}, FeatureLayerRole::General, &error);
    if (!layer) {
        qWarning() << error;
        return nullptr;
    }
    Feature feature;
    feature.geometry.setType(type);
    Part part;
    part.exterior.pts = pts;
    feature.geometry.parts().append(part);
    if (layer->addFeature(feature, &error) < 0) {
        qWarning() << error;
        delete layer;
        return nullptr;
    }
    return layer;
}

struct Bounds {
    double x0, x1, y0, y1;
    bool contains(double x, double y) const { return x >= x0 && x <= x1 && y >= y0 && y <= y1; }
};
} // namespace

class ParticleTraceControllerTest : public QObject
{
    Q_OBJECT
    QString m_results, m_still;
    std::unique_ptr<OpenSWMMVisWorkspace> m_workspace;
    std::unique_ptr<SWMMVisProjectWindow> m_window;
    SWMM2DResultsLayer *m_resultsLayer = nullptr;

private slots:
    void initTestCase()
    {
        QDir dir(outputDir());
        for (const auto &entry : dir.entryList({"*.h5", "*.gpkg"}, QDir::Files))
            dir.remove(entry);
        // 200 m x 4 m channel at 0.5 m/s (cell index = row * 200 + column), and the same
        // channel at rest for release-position checks.
        m_results = particletrace_fixture::writeResults(outputDir(), "channel_results.h5", 200, 4,
                                                        {.5, 0}, 5, 60)
                        .path;
        m_still = particletrace_fixture::writeResults(outputDir(), "still_results.h5", 200, 4,
                                                      {0, 0}, 3, 60)
                      .path;
        m_workspace.reset(OpenSWMMVisWorkspace::newInstance({}, nullptr));
        m_window = std::make_unique<SWMMVisProjectWindow>(m_workspace.get(), QString());
        QVERIFY(m_window->canvas());
        m_resultsLayer = addResultsLayer(m_window->canvas(), m_results);
        QVERIFY(m_resultsLayer);
    }

    void cleanupTestCase()
    {
        m_window.reset();
        m_workspace.reset();
    }

    /** The run leaves the GUI thread, reports progress and a summary, and adds a bound layer. */
    void runsOffTheGuiThreadAndAddsALayer()
    {
        auto *controller = ParticleTraceController::forProject(m_window.get());
        QVERIFY(controller);
        QCOMPARE(ParticleTraceController::forProject(m_window.get(), false), controller);
        QSignalSpy started(controller, &ParticleTraceController::started);
        QSignalSpy progress(controller, &ParticleTraceController::progress);
        QSignalSpy messages(controller, &ParticleTraceController::message);
        QSignalSpy finished(controller, &ParticleTraceController::finished);

        ParticleTraceRequest request;
        request.resultsPath = m_results;
        request.schedule.particleCount = 200;
        request.settings.dispersion.longitudinal = .01;
        request.settings.dispersion.transverse = .002;
        ReleaseSource point;
        point.points[0] = {3.5, 2.};
        request.sources = {point};
        QString error;
        QVERIFY(!controller->start({}, m_resultsLayer, &error)); // no results path
        QVERIFY(!error.isEmpty());
        QVERIFY2(controller->start(request, m_resultsLayer, &error), qPrintable(error));
        QVERIFY(controller->busy());
        QVERIFY(!controller->start(request, m_resultsLayer, &error)); // one run at a time
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 60000);
        QVERIFY(!controller->busy());
        QCOMPARE(finished.first().at(1).toBool(), false);

        auto *layer = controller->lastLayer();
        QVERIFY(layer);
        QVERIFY(traceLayers(m_window->canvas()).contains(layer));
        QCOMPARE(layer->followedResults(), m_resultsLayer);
        QCOMPARE(layer->frameCount(), 5);
        QCOMPARE(layer->tracePath(), QDir(outputDir()).filePath("channel_results.ptrace-1.h5"));
        QVERIFY(m_window->hasChanges());

        QCOMPARE(started.count(), 1);
        QVERIFY(started.first().at(0).toString().contains("channel_results.h5"));
        QVERIFY2(progress.count() >= 2, qPrintable(QString::number(progress.count())));
        QCOMPARE(progress.last().at(0).toDouble(), 1.);
        QCOMPARE(progress.last().at(1).toString(), QStringLiteral("Done"));
        QCOMPARE(messages.count(), 1);
        QVERIFY2(messages.first().at(0).toString().contains("200 particles released"),
                 qPrintable(messages.first().at(0).toString()));
        QCOMPARE(messages.first().at(1).value<OpenSWMMVisLogMessage::LogMessageType>(),
                 OpenSWMMVisLogMessage::Information);
    }

    /** Cancel ends the run without a layer and removes the partial sidecar. */
    void cancelLeavesNoLayerAndNoFile()
    {
        auto *controller = ParticleTraceController::forProject(m_window.get());
        QSignalSpy finished(controller, &ParticleTraceController::finished);
        QSignalSpy messages(controller, &ParticleTraceController::message);
        ParticleTraceRequest request;
        request.resultsPath = m_results;
        request.outputPath = QDir(outputDir()).filePath("cancelled.ptrace.h5");
        request.schedule.particleCount = 200000;
        ReleaseSource point;
        point.points[0] = {3.5, 2.};
        request.sources = {point};
        const int before = traceLayers(m_window->canvas()).size();
        QVERIFY(controller->start(request, m_resultsLayer));
        controller->cancel();
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 60000);
        QVERIFY(!finished.first().at(0).value<ParticleTraceLayer *>());
        QCOMPARE(finished.first().at(1).toBool(), true);
        QVERIFY(!controller->lastLayer());
        QCOMPARE(traceLayers(m_window->canvas()).size(), before);
        QVERIFY(!QFileInfo::exists(request.outputPath));
        QCOMPARE(messages.count(), 1);
        QVERIFY(messages.first().at(0).toString().contains("cancelled"));
    }

    /** The dialog turns map shapes, selected cells and layer features into results-file
     *  coordinates, and a run from it adds a second trace beside the first. */
    void dialogCollectsAllFourGeometrySources()
    {
        auto *dialog = ParticleTraceDialog::showFor(m_window.get(), m_resultsLayer);
        QVERIFY(dialog);
        QCOMPARE(ParticleTraceDialog::showFor(m_window.get()), dialog);
        QCOMPARE(dialog->results(), m_resultsLayer);
        QCOMPARE(dialog->outputPath(), QDir(outputDir()).filePath("channel_results.ptrace-2.h5"));

        // Scene coordinates are (x, -y) of the canvas CRS; the file holds (x, y).
        dialog->addSceneShape(MapToolParticleRelease::Shape::Points, {{3.5, -2.}, {4.5, -2.}});
        dialog->addSceneShape(MapToolParticleRelease::Shape::Line, {{10., -1.}, {10., -3.}});
        dialog->addSceneShape(MapToolParticleRelease::Shape::Polygon,
                              {{20., 0.}, {22., 0.}, {22., -4.}, {20., -4.}});
        QVERIFY(!dialog->addSelectedCells());
        m_resultsLayer->highlightCells({41, 40});
        QVERIFY(dialog->addSelectedCells());

        const QString gpkg = QDir(outputDir()).filePath("release_features.gpkg");
        auto *points = featureLayer(gpkg, "points", GeometryType::Point, {{50., 2.}});
        auto *lines = featureLayer(gpkg, "lines", GeometryType::LineString, {{60., 1.}, {60., 3.}});
        auto *polygons = featureLayer(gpkg, "polygons", GeometryType::Polygon,
                                      {{70., 0.}, {72., 0.}, {72., 4.}, {70., 4.}});
        QVERIFY(points && lines && polygons);
        for (auto *layer : {points, lines, polygons})
            m_window->canvas()->addLayer(layer, false);
        QCOMPARE(dialog->addLayerFeatures(points), 1);
        QCOMPARE(dialog->addLayerFeatures(lines), 1);
        QCOMPARE(dialog->addLayerFeatures(polygons), 1);
        QCOMPARE(dialog->findChild<QListWidget *>()->count(), 7);

        const auto request = dialog->request();
        QCOMPARE(request.resultsPath, QFileInfo(m_results).absoluteFilePath());
        QCOMPARE(int(request.sources.size()), 9);
        using Kind = ReleaseSource::Kind;
        const std::vector<Kind> kinds{Kind::Point,   Kind::Point,   Kind::Segment,
                                      Kind::Polygon, Kind::Cell,    Kind::Cell,
                                      Kind::Point,   Kind::Segment, Kind::Polygon};
        for (size_t k = 0; k < kinds.size(); ++k)
            QCOMPARE(int(request.sources[k].kind), int(kinds[k]));
        QCOMPARE(request.sources[0].points[0], QPointF(3.5, 2.));
        QCOMPARE(request.sources[1].points[0], QPointF(4.5, 2.));
        QCOMPARE(request.sources[0].sourceId, request.sources[1].sourceId);
        QCOMPARE(request.sources[2].points[0], QPointF(10., 1.));
        QCOMPARE(request.sources[2].points[1], QPointF(10., 3.));
        QCOMPARE(request.sources[3].ring,
                 (QVector<QPointF>{{20., 0.}, {22., 0.}, {22., 4.}, {20., 4.}}));
        QCOMPARE(request.sources[4].cell, 40);
        QCOMPARE(request.sources[5].cell, 41);
        QCOMPARE(request.sources[4].sourceId, request.sources[5].sourceId);
        QCOMPARE(request.sources[6].points[0], QPointF(50., 2.));
        QCOMPARE(request.sources[7].points[0], QPointF(60., 1.));
        QCOMPARE(request.sources[8].ring.size(), 4);
        QVERIFY(request.sources[7].sourceId > request.sources[6].sourceId);
        QVERIFY(request.sources[8].sourceId > request.sources[7].sourceId);

        // Arrival targets come from the selection too.
        m_resultsLayer->highlightCells({150, 151, 152, 153});
        QVERIFY(dialog->addSelectedCellsAsTarget("Downstream"));
        QCOMPARE(int(dialog->request().targets.size()), 1);
        QCOMPARE(dialog->request().targets[0].name, QStringLiteral("Downstream"));
        QCOMPARE(int(dialog->request().targets[0].cells.size()), 4);
        m_resultsLayer->clearHighlights();

        // Run from the dialog: a second trace joins the first on the same results layer.
        auto *controller = dialog->controller();
        QSignalSpy finished(controller, &ParticleTraceController::finished);
        dialog->run();
        QVERIFY(controller->busy());
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 60000);
        auto *layer = finished.first().at(0).value<ParticleTraceLayer *>();
        QVERIFY(layer);
        QCOMPARE(layer->tracePath(), QDir(outputDir()).filePath("channel_results.ptrace-2.h5"));
        QCOMPARE(layer->header().sources.size(), 9);
        QCOMPARE(layer->header().sources.at(3).toObject().value("kind").toString(),
                 QStringLiteral("polygon"));
        QCOMPARE(layer->header().sources.at(4).toObject().value("cell").toInt(), 40);
        QCOMPARE(layer->header().targets.size(), 1);
        const auto traces = traceLayers(m_window->canvas());
        QCOMPARE(traces.size(), 2);
        for (auto *trace : traces)
            QCOMPARE(trace->followedResults(), m_resultsLayer);
        QVERIFY(traces[0]->tracePath() != traces[1]->tracePath());
        QVERIFY(traces[0]->name() != traces[1]->name());
        // The next run would go to the next free number.
        QCOMPARE(dialog->outputPath(), QDir(outputDir()).filePath("channel_results.ptrace-3.h5"));
        dialog->close();
    }

    /** Cell and polygon releases start inside their cells; a polygon off the mesh is an error. */
    void cellAndPolygonReleasesStartInsideTheirCells()
    {
        const auto positions = [&](const ReleaseSource &source, const QString &name,
                                   QString *error) {
            ParticleTraceRequest request;
            request.resultsPath = m_still;
            request.outputPath = QDir(outputDir()).filePath(name);
            request.schedule.particleCount = 60;
            request.sources = {source};
            std::atomic_bool cancel{false};
            const auto reply = runParticleTrace(request, cancel);
            *error = reply.error;
            ParticleFrameData frame;
            if (reply.error.isEmpty()) {
                ParticleTraceReader reader;
                reader.open(reply.outputPath, error);
                reader.readFrame(1, frame, error);
            }
            return frame;
        };
        QString error;
        ReleaseSource cell;
        cell.kind = ReleaseSource::Kind::Cell;
        cell.cell = 2 * 200 + 10; // row 2, column 10
        auto frame = positions(cell, "cell_release.h5", &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(frame.size(), 60);
        const Bounds cellBounds{10, 11, 2, 3};
        for (int i = 0; i < frame.size(); ++i)
            QVERIFY2(cellBounds.contains(frame.x[size_t(i)], frame.y[size_t(i)]),
                     qPrintable(
                         QStringLiteral("%1, %2").arg(frame.x[size_t(i)]).arg(frame.y[size_t(i)])));

        ReleaseSource polygon;
        polygon.kind = ReleaseSource::Kind::Polygon;
        polygon.ring = {{20., 0.}, {22., 0.}, {22., 4.}, {20., 4.}};
        frame = positions(polygon, "polygon_release.h5", &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(frame.size(), 60);
        const Bounds polygonBounds{20, 22, 0, 4};
        int rows[4] = {0, 0, 0, 0};
        for (int i = 0; i < frame.size(); ++i) {
            QVERIFY(polygonBounds.contains(frame.x[size_t(i)], frame.y[size_t(i)]));
            ++rows[std::min(3, int(frame.y[size_t(i)]))];
        }
        for (int r : rows)
            QVERIFY2(r > 0, "every row of the polygon received particles");

        polygon.ring = {{300., 0.}, {302., 0.}, {302., 4.}, {300., 4.}};
        positions(polygon, "off_mesh.h5", &error);
        QVERIFY2(error.contains("contains no cell center"), qPrintable(error));
        QVERIFY(!QFileInfo::exists(QDir(outputDir()).filePath("off_mesh.h5")));
    }
};

QTEST_MAIN(ParticleTraceControllerTest)
#include "test_particletracecontroller.moc"
