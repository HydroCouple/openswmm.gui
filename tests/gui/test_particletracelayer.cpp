// GPL-3.0-or-later

/**
 * @file      test_particletracelayer.cpp
 * @brief     Particle trace layer: 2D Results group, frame sync with the results layer,
 *            scene markers, project save and restore (PARTICLE_TRACER_PLAN phase 5).
 *
 * The synthetic results file, the trace computed from it and the saved project are written
 * under PARTICLE_TRACE_LAYER_TEST_OUTPUT so a reviewer can open them.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/particletracelayer.h"
#include "layers/swmm2dresultslayer.h"
#include "map/mapcanvas.h"
#include "map/openswmmvisscene.h"
#include "output/particletracejob.h"
#include "particletrace_fixture.h"
#include "project/openswmmvisworkspace.h"
#include "project/projectserializer.h"
#include "swmmvisprojectwindow.h"
#include "ui/panels/layertreecategories.h"
#include <QDir>
#include <QGraphicsItem>
#include <QImage>
#include <QPainter>
#include <QTest>
#include <cmath>

using namespace openswmmvis::particles;

namespace
{
QString outputDir()
{
    const QString dir = QStringLiteral(PARTICLE_TRACE_LAYER_TEST_OUTPUT);
    QDir().mkpath(dir);
    return dir;
}

ParticleTraceLayer *findTrace(MapCanvas *canvas)
{
    ParticleTraceLayer *found = nullptr;
    int count = 0;
    for (auto *layer : canvas->layers())
        if (auto *trace = qobject_cast<ParticleTraceLayer *>(layer)) {
            found = trace;
            ++count;
        }
    return count == 1 ? found : nullptr;
}

QGraphicsItem *sceneItemOf(MapCanvas *canvas, const OpenSWMMVisLayer *layer)
{
    for (auto *item : canvas->mapScene()->items())
        if (item->data(0).value<quintptr>() == reinterpret_cast<quintptr>(layer))
            return item;
    return nullptr;
}

/** @brief Pixels that are not white when the layer paints its mesh area at 2 px per meter. */
int paintedPixels(const ParticleTraceLayer *layer, const QString &savePath)
{
    QImage image(400, 8, QImage::Format_ARGB32);
    image.fill(Qt::white);
    QPainter p(&image);
    p.scale(2, 2);
    p.translate(0, 4); // scene y runs -4..0 over the channel
    layer->paint(&p);
    p.end();
    if (!savePath.isEmpty())
        image.save(savePath);
    int n = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (image.pixel(x, y) != qRgb(255, 255, 255))
                ++n;
    return n;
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
} // namespace

class ParticleTraceLayerTest : public QObject
{
    Q_OBJECT
    QString m_results, m_trace;

private slots:
    void initTestCase()
    {
        QDir dir(outputDir());
        for (const auto &entry : dir.entryList({"*.h5", "*.oswp", "*.png"}, QDir::Files))
            dir.remove(entry);
        // 200 m x 4 m channel, 0.5 m/s, five frames 60 s apart.
        const auto fixture = particletrace_fixture::writeResults(outputDir(), "channel_results.h5",
                                                                 200, 4, {.5, 0}, 5, 60);
        m_results = fixture.path;
        ParticleTraceRequest request;
        request.resultsPath = m_results;
        request.schedule.mass = 1;
        request.schedule.particleCount = 100;
        request.settings.dispersion.longitudinal = .01;
        request.settings.dispersion.transverse = .002;
        ReleaseSource point;
        point.points[0] = {3.5, 2.};
        request.sources = {point};
        std::atomic_bool cancel{false};
        const auto reply = runParticleTrace(request, cancel);
        QVERIFY2(reply.error.isEmpty(), qPrintable(reply.error));
        m_trace = reply.outputPath;
        QCOMPARE(m_trace, QDir(outputDir()).filePath("channel_results.ptrace-1.h5"));
    }

    /** The layer opens the sidecar, lands in the 2D Results group and knows its results file. */
    void layerOpensAsA2DOutput()
    {
        ParticleTraceLayer layer(m_trace);
        QVERIFY2(layer.isOpen(), qPrintable(layer.error()));
        QCOMPARE(layer.layerType(), OpenSWMMVisLayer::SWMMParticleTraceLayer);
        QCOMPARE(openswmmvis::ui::categoryForLayerType(layer.layerType()),
                 openswmmvis::ui::CatSwmm2DOutputs);
        QCOMPARE(layer.frameCount(), 5);
        QCOMPARE(layer.currentFrame(), 0);
        QCOMPARE(layer.frame().resultFrame, 0);
        QCOMPARE(layer.extent().xMin(), 0.);
        QCOMPARE(layer.extent().xMax(), 200.);
        QCOMPARE(layer.extent().yMax(), 4.);
        QCOMPARE(layer.sublayers().size(), 1);
        QCOMPARE(layer.particleSublayer()->legendSymbolItems().size(), 1);
        QCOMPARE(layer.sourceDescription(), m_trace);
        QVERIFY(layer.name().contains("pulse"));
        QVERIFY(layer.belongsTo(m_results));
        QVERIFY(!layer.belongsTo(QDir(outputDir()).filePath("other.h5")));
        QVERIFY(!layer.followedResults());

        ParticleTraceLayer missing(QDir(outputDir()).filePath("missing.ptrace-1.h5"));
        QVERIFY(!missing.isOpen());
        QVERIFY(!missing.error().isEmpty());
        QCOMPARE(missing.frameCount(), 0);
    }

    /** The layer binds to the 2D results layer of its file and shows the frame at its cursor. */
    void framesFollowTheResultsLayer()
    {
        std::unique_ptr<OpenSWMMVisWorkspace> workspace(
            OpenSWMMVisWorkspace::newInstance({}, nullptr));
        SWMMVisProjectWindow window(workspace.get(), {});
        auto *canvas = window.canvas();
        QVERIFY(canvas);
        auto *layer = new ParticleTraceLayer(m_trace);
        canvas->addLayer(layer, false);
        QVERIFY(!layer->followedResults());

        auto *results = addResultsLayer(canvas, m_results);
        QVERIFY(results);
        QCOMPARE(layer->followedResults(), results);

        results->setCurrentTimeIndex(3);
        QTRY_COMPARE(layer->currentFrame(), 3);
        QCOMPARE(layer->frame().resultFrame, 3);
        QCOMPARE(layer->frame().size(), 100);
        double meanX = 0;
        for (double x : layer->frame().x)
            meanX += x;
        meanX /= layer->frame().size();
        // 180 s at 0.5 m/s from x = 3.5.
        QVERIFY2(std::abs(meanX - 93.5) < 1, qPrintable(QString::number(meanX)));

        // The scene item covers the mesh and the markers sit at the stored positions
        // (no CRS on either layer: scene x = x, scene y = -y).
        if (!sceneItemOf(canvas, layer))
            layer->populateScene(canvas->mapScene(), {}, canvas->canvasSRS());
        auto *item = sceneItemOf(canvas, layer);
        QVERIFY(item);
        QVERIFY(item->boundingRect().contains(QRectF(0, -4, 200, 4)));
        QCOMPARE(layer->scenePoints().size(), 100);
        QCOMPARE(layer->scenePoints().first(), QPointF(layer->frame().x[0], -layer->frame().y[0]));
        const int painted = paintedPixels(layer, QDir(outputDir()).filePath("frame3.png"));
        QVERIFY(painted > 0);

        // A frame change does not dirty the project; a style edit does.
        window.setHasChanges(false);
        results->setCurrentTimeIndex(1);
        QTRY_COMPARE(layer->currentFrame(), 1);
        QVERIFY(!window.hasChanges());
        layer->particleStyle()->setSizePx(7);
        QVERIFY(window.hasChanges());

        // Hiding the particles sublayer empties the picture.
        layer->particleSublayer()->setVisible(false);
        QCOMPARE(paintedPixels(layer, {}), 0);
        layer->particleSublayer()->setVisible(true);
        QVERIFY(paintedPixels(layer, {}) > 0);

        // Removing the results layer leaves the trace on its last frame.
        const int index = canvas->layers().indexOf(results);
        QVERIFY(index >= 0);
        delete canvas->takeLayer(index, false);
        QVERIFY(!layer->followedResults());
        QCOMPARE(layer->currentFrame(), 1);
    }

    /** A saved project restores the layer, its identity, name, visibility, opacity and style. */
    void projectRoundTripRestoresTheLayer()
    {
        const QString oswp = QDir(outputDir()).filePath("particle_layer.oswp");
        QString id;
        {
            std::unique_ptr<OpenSWMMVisWorkspace> workspace(
                OpenSWMMVisWorkspace::newInstance({}, nullptr));
            SWMMVisProjectWindow window(workspace.get(), {});
            auto *layer = new ParticleTraceLayer(m_trace);
            layer->setName("Release A");
            layer->setOpacity(.5);
            layer->setVisible(false);
            layer->particleStyle()->setColor(QColor("#ff00aa00"));
            layer->particleStyle()->setSizePx(9);
            layer->particleStyle()->setShowStranded(false);
            layer->particleSublayer()->setOpacity(.75);
            window.canvas()->addLayer(layer, false);
            id = layer->layerId();
            QString error;
            QVERIFY2(ProjectSerializer::saveToFile(oswp, &window, &error), qPrintable(error));
        }
        std::unique_ptr<OpenSWMMVisWorkspace> workspace(
            OpenSWMMVisWorkspace::newInstance({}, nullptr));
        SWMMVisProjectWindow window(workspace.get(), {});
        QString error;
        QStringList warnings;
        QVERIFY2(ProjectSerializer::applyFromFile(oswp, &window, &error, &warnings),
                 qPrintable(error));
        QVERIFY2(!warnings.join("; ").contains("particle trace"), qPrintable(warnings.join("; ")));
        auto *restored = findTrace(window.canvas());
        QVERIFY(restored);
        QCOMPARE(restored->layerId(), id);
        QCOMPARE(restored->tracePath(), m_trace);
        QCOMPARE(restored->name(), QString("Release A"));
        QCOMPARE(restored->opacity(), .5);
        QVERIFY(!restored->isVisible());
        QCOMPARE(restored->particleStyle()->color(), QColor("#ff00aa00"));
        QCOMPARE(restored->particleStyle()->sizePx(), 9.);
        QVERIFY(!restored->particleStyle()->showStranded());
        QCOMPARE(restored->particleSublayer()->opacity(), .75);
        QVERIFY(!restored->followedResults());

        // The results layer arrives after the session (the 2D auto-load is asynchronous).
        auto *results = addResultsLayer(window.canvas(), m_results);
        QVERIFY(results);
        QCOMPARE(restored->followedResults(), results);
    }

    /** A project whose sidecar is gone reports it and keeps loading. */
    void missingSidecarIsAWarning()
    {
        const QString oswp = QDir(outputDir()).filePath("particle_layer_missing.oswp");
        {
            std::unique_ptr<OpenSWMMVisWorkspace> workspace(
                OpenSWMMVisWorkspace::newInstance({}, nullptr));
            SWMMVisProjectWindow window(workspace.get(), {});
            const QString copy = QDir(outputDir()).filePath("channel_results.ptrace-9.h5");
            QVERIFY(QFile::copy(m_trace, copy));
            window.canvas()->addLayer(new ParticleTraceLayer(copy), false);
            QString error;
            QVERIFY2(ProjectSerializer::saveToFile(oswp, &window, &error), qPrintable(error));
            QVERIFY(QFile::remove(copy));
        }
        std::unique_ptr<OpenSWMMVisWorkspace> workspace(
            OpenSWMMVisWorkspace::newInstance({}, nullptr));
        SWMMVisProjectWindow window(workspace.get(), {});
        QString error;
        QStringList warnings;
        QVERIFY2(ProjectSerializer::applyFromFile(oswp, &window, &error, &warnings),
                 qPrintable(error));
        QVERIFY2(warnings.join("; ").contains("Cannot restore particle trace"),
                 qPrintable(warnings.join("; ")));
        QVERIFY(!findTrace(window.canvas()));
    }
};

QTEST_MAIN(ParticleTraceLayerTest)
#include "test_particletracelayer.moc"
