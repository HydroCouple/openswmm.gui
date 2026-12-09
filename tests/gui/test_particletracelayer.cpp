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
#include "map/mapundostack.h"
#include "map/openswmmvisscene.h"
#include "output/particletracejob.h"
#include "particletrace_fixture.h"
#include "project/openswmmvisworkspace.h"
#include "project/projectserializer.h"
#include "swmmvisprojectwindow.h"
#include "ui/panels/layertreecategories.h"
#include "ui/dialogs/layerstyledialog.h"
#include "ui/panels/layertreepanel.h"
#include <QApplication>
#include <QDir>
#include <QGraphicsItem>
#include <QImage>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QSortFilterProxyModel>
#include <QTest>
#include <QTimer>
#include <QTreeView>
#include <QUndoStack>
#include <cmath>
#include <functional>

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
        QCOMPARE(layer.sublayers().size(), 2); // the release geometry, then the particles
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

        // With the release geometry hidden, hiding the particles sublayer empties the picture.
        layer->releaseSublayer()->setVisible(false);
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

    /** The release sources the sidecar records draw beneath the particles as their own tree
     *  row, which shows and hides them and is saved with the project. */
    void theReleaseGeometryIsARowUnderTheTrace()
    {
        ParticleTraceRequest request;
        request.resultsPath = m_results;
        request.schedule.particleCount = 10;
        ReleaseSource point, segment, polygon, cell;
        point.points[0] = {3.5, 2.};
        segment.kind = ReleaseSource::Kind::Segment;
        segment.points[0] = {20, 1};
        segment.points[1] = {40, 3};
        segment.sourceId = 1;
        polygon.kind = ReleaseSource::Kind::Polygon;
        polygon.ring = {{100, 1}, {110, 1}, {110, 3}, {100, 3}};
        polygon.sourceId = 2;
        cell.kind = ReleaseSource::Kind::Cell;
        cell.cell = 350; // row 1, column 150: centroid (150.5, 1.5)
        cell.sourceId = 3;
        request.sources = {point, segment, polygon, cell};
        std::atomic_bool cancel{false};
        const auto reply = runParticleTrace(request, cancel);
        QVERIFY2(reply.error.isEmpty(), qPrintable(reply.error));

        const QString oswp = QDir(outputDir()).filePath("particle_layer_release.oswp");
        {
            std::unique_ptr<OpenSWMMVisWorkspace> workspace(
                OpenSWMMVisWorkspace::newInstance({}, nullptr));
            SWMMVisProjectWindow window(workspace.get(), {});
            auto *canvas = window.canvas();
            auto *layer = new ParticleTraceLayer(reply.outputPath);
            canvas->addLayer(layer, false);
            QVERIFY(addResultsLayer(canvas, m_results)); // the cell outline needs its mesh
            auto *release = layer->releaseSublayer();
            QVERIFY(release);
            QCOMPARE(release->displayName(), QString("Release geometry"));
            QCOMPARE(layer->sublayers(),
                     (QList<OpenSWMM::Render::ISublayer *>{release, layer->particleSublayer()}));
            LayerTreePanel panel(canvas, &window);
            QVERIFY(panel.model()->indexForSublayer(layer, release).isValid());

            // Model (x, y) lands on pixel (2x, 2(4 - y)) of paintedPixels' image.
            layer->particleSublayer()->setVisible(false);
            const QString png = QDir(outputDir()).filePath("release_geometry.png");
            QVERIFY(paintedPixels(layer, png) > 0);
            const QImage image(png);
            const auto inked = [&](double x, double y) {
                return image.pixel(int(2 * x), int(2 * (4 - y))) != qRgb(255, 255, 255);
            };
            QVERIFY(inked(3.5, 2));     // the point's ring
            QVERIFY(inked(30, 2));      // the segment's middle
            QVERIFY(inked(105, 2));     // inside the polygon
            QVERIFY(inked(150.5, 1.5)); // inside the cell
            QVERIFY(!inked(180, 2));    // nothing released there

            window.setHasChanges(false);
            release->setVisible(false);
            QVERIFY(window.hasChanges());
            QCOMPARE(paintedPixels(layer, {}), 0);
            layer->particleSublayer()->setVisible(true);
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
        auto *restored = findTrace(window.canvas());
        QVERIFY(restored);
        QVERIFY(!restored->releaseSublayer()->isVisible());
        QVERIFY(restored->particleSublayer()->isVisible());
    }

    /** Remove Layer on the release geometry row takes only that row out of the trace and the
     *  saved project; on the trace's row or its particles row it takes the trace off the map and
     *  out of the saved project. Undo puts each back. */
    void theLayerTreeRemovesATrace()
    {
        std::unique_ptr<OpenSWMMVisWorkspace> workspace(
            OpenSWMMVisWorkspace::newInstance({}, nullptr));
        SWMMVisProjectWindow window(workspace.get(), {});
        auto *canvas = window.canvas();
        auto *results = addResultsLayer(canvas, m_results);
        QVERIFY(results);
        QPointer<ParticleTraceLayer> layer(new ParticleTraceLayer(m_trace));
        canvas->addLayer(layer, false);
        QCOMPARE(layer->followedResults(), results);

        LayerTreePanel panel(canvas, &window);
        panel.resize(650, 500);
        panel.show();
        auto *view = panel.findChild<QTreeView *>();
        QVERIFY(view);
        auto *proxy = qobject_cast<QSortFilterProxyModel *>(view->model());
        QVERIFY(proxy);
        // Right-click the row and press Return on an enabled Remove Layer; the menu's
        // entries when there is none.
        const auto removeFrom = [&](const QModelIndex &source) -> QString {
            view->expandAll();
            const auto index = proxy->mapFromSource(source);
            if (!index.isValid())
                return "no row";
            view->scrollTo(index);
            QStringList names;
            bool removed = false;
            QTimer::singleShot(0, &panel, [&] {
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!menu)
                    return;
                QAction *remove = nullptr;
                for (auto *action : menu->actions()) {
                    names.append(action->text());
                    if (action->text() == "Remove Layer" && action->isEnabled())
                        remove = action;
                }
                if (!remove) {
                    menu->close();
                    return;
                }
                removed = true;
                menu->setActiveAction(remove);
                QTest::keyClick(menu, Qt::Key_Return);
            });
            QMetaObject::invokeMethod(&panel, "onContextMenuRequested", Qt::DirectConnection,
                                      Q_ARG(QPoint, view->visualRect(index).center()));
            return removed ? QString() : names.join(" | ");
        };

        using Rows = QList<OpenSWMM::Render::ISublayer *>;
        auto *release = layer->releaseSublayer();
        auto *particles = layer->particleSublayer();
        QVERIFY(release);
        particles->setVisible(false);
        QVERIFY(paintedPixels(layer, {}) > 0); // the release geometry alone
        window.setHasChanges(false);
        QString missing = removeFrom(panel.model()->indexForSublayer(layer, release));
        QVERIFY2(missing.isEmpty(), qPrintable(missing));
        QVERIFY(canvas->layers().contains(layer.data()));
        QVERIFY(!layer->releaseSublayer());
        QCOMPARE(layer->sublayers(), Rows{particles});
        QVERIFY(!panel.model()->indexForSublayer(layer, release).isValid());
        QVERIFY(panel.model()->indexForSublayer(layer, particles).isValid());
        QVERIFY(window.hasChanges());
        QCOMPARE(paintedPixels(layer, {}), 0);
        particles->setVisible(true);
        QVERIFY(paintedPixels(layer, {}) > 0);

        const QString releaseGone =
            QDir(outputDir()).filePath("particle_layer_release_removed.oswp");
        QString error;
        QVERIFY2(ProjectSerializer::saveToFile(releaseGone, &window, &error), qPrintable(error));
        {
            std::unique_ptr<OpenSWMMVisWorkspace> other(
                OpenSWMMVisWorkspace::newInstance({}, nullptr));
            SWMMVisProjectWindow reopened(other.get(), {});
            QStringList warnings;
            QVERIFY2(ProjectSerializer::applyFromFile(releaseGone, &reopened, &error, &warnings),
                     qPrintable(error));
            auto *restored = findTrace(reopened.canvas());
            QVERIFY(restored);
            QVERIFY(!restored->releaseSublayer());
            QCOMPARE(restored->sublayers(), Rows{restored->particleSublayer()});
        }

        window.setHasChanges(false);
        canvas->undoStack()->undo();
        QCOMPARE(layer->releaseSublayer(), release);
        QCOMPARE(layer->sublayers(), (Rows{release, particles}));
        QVERIFY(panel.model()->indexForSublayer(layer, release).isValid());
        QVERIFY(window.hasChanges());

        // A row put back returns to its place in the paint order.
        QVERIFY(layer->moveSublayer(0, 1));
        layer->setReleaseRemoved(true);
        layer->setReleaseRemoved(false);
        QCOMPARE(layer->sublayers(), (Rows{particles, release}));
        QVERIFY(layer->moveSublayer(1, 0));

        window.setHasChanges(false);
        missing = removeFrom(panel.model()->indexForSublayer(layer, particles));
        QVERIFY2(missing.isEmpty(), qPrintable(missing));
        QVERIFY(!canvas->layers().contains(layer.data()));
        QVERIFY(window.hasChanges());
        canvas->undoStack()->undo();
        QVERIFY(layer);
        QVERIFY(canvas->layers().contains(layer.data()));

        window.setHasChanges(false);
        missing = removeFrom(panel.model()->indexForLayer(layer));
        QVERIFY2(missing.isEmpty(), qPrintable(missing));
        QVERIFY(!canvas->layers().contains(layer.data()));
        QVERIFY(!panel.model()->indexForLayer(layer).isValid());
        QVERIFY(window.hasChanges());

        const QString oswp = QDir(outputDir()).filePath("particle_layer_removed.oswp");
        QVERIFY2(ProjectSerializer::saveToFile(oswp, &window, &error), qPrintable(error));
        QFile saved(oswp);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QVERIFY(!saved.readAll().contains("ptrace-1.h5"));

        canvas->undoStack()->undo();
        QVERIFY(layer);
        QVERIFY(canvas->layers().contains(layer.data()));
        QVERIFY(panel.model()->indexForLayer(layer).isValid());
    }

    /** The style dialog's Symbology tab edits the particles' style by its named properties, and
     *  Cancel puts it back. */
    void theSymbologyTabEditsTheParticles()
    {
        ParticleTraceLayer layer(m_trace);
        const double before = layer.particleStyle()->sizePx();
        QUndoStack undo;
        openswmmvis::ui::LayerStyleDialog dialog(&layer, QStringLiteral("particles"), nullptr,
                                                 &undo);
        for (auto *label : dialog.findChildren<QLabel *>())
            QVERIFY2(!label->text().contains("No single-symbol editor"), qPrintable(label->text()));

        QStringList names;
        QModelIndex size;
        const std::function<void(const QAbstractItemModel *, const QModelIndex &)> walk =
            [&](const QAbstractItemModel *model, const QModelIndex &parent) {
                for (int r = 0; r < model->rowCount(parent); ++r) {
                    const QModelIndex index = model->index(r, 0, parent);
                    names.append(index.data().toString());
                    if (index.data().toString() == "Size (px)")
                        size = index;
                    walk(model, index);
                }
            };
        for (auto *view : dialog.findChildren<QTreeView *>())
            walk(view->model(), {});
        for (const char *name :
             {"Color", "Size (px)", "Show stranded", "Stands on", "Height offset (m)"})
            QVERIFY2(names.contains(name), qPrintable(names.join(", ")));
        QVERIFY(size.isValid());
        QVERIFY(const_cast<QAbstractItemModel *>(size.model())
                    ->setData(size.siblingAtColumn(1), before + 5, Qt::EditRole));
        QCOMPARE(layer.particleStyle()->sizePx(), before + 5);
        dialog.reject();
        QCOMPARE(layer.particleStyle()->sizePx(), before);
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
