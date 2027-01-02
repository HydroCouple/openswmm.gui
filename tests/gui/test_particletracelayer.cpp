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
#include "ui/dialogs/particletracereportdialog.h"
#include "ui/dialogs/particletracestylepanel.h"
#include "ui/panels/layertreepanel.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QGraphicsItem>
#include <QImage>
#include <QJsonArray>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QSortFilterProxyModel>
#include <QTableWidget>
#include <QTest>
#include <QTimer>
#include <QTreeView>
#include <QUndoStack>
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
    QString m_results, m_trace, m_twoSources;

    /** Two point sources 6.5 m apart (ids 0 and 1) releasing 2 kg over the first 200 s, so the
     *  particles' ages differ; written once, for the attribute cases. */
    QString twoSourceTrace()
    {
        if (!m_twoSources.isEmpty())
            return m_twoSources;
        ParticleTraceRequest request;
        request.resultsPath = m_results;
        request.schedule.mode = ReleaseMode::Constant;
        request.schedule.duration = 200;
        request.schedule.rate = .01;
        request.schedule.particleCount = 200;
        request.settings.dispersion.longitudinal = .01;
        request.settings.dispersion.transverse = .002;
        ReleaseSource upstream, downstream;
        upstream.points[0] = {3.5, 2.};
        downstream.points[0] = {10., 2.};
        downstream.sourceId = 1;
        request.sources = {upstream, downstream};
        std::atomic_bool cancel{false};
        const auto reply = runParticleTrace(request, cancel);
        if (reply.error.isEmpty())
            m_twoSources = reply.outputPath;
        else
            qWarning() << reply.error;
        return m_twoSources;
    }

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
        QCOMPARE(layer.sublayers().size(), 3); // concentration, release geometry, particles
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

        // With the release geometry and the concentration hidden, hiding the particles sublayer
        // empties the picture.
        layer->releaseSublayer()->setVisible(false);
        layer->concentrationSublayer()->setVisible(false);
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
                     (QList<OpenSWMM::Render::ISublayer *>{layer->concentrationSublayer(), release,
                                                           layer->particleSublayer()}));
            LayerTreePanel panel(canvas, &window);
            QVERIFY(panel.model()->indexForSublayer(layer, release).isValid());

            // Model (x, y) lands on pixel (2x, 2(4 - y)) of paintedPixels' image.
            layer->particleSublayer()->setVisible(false);
            layer->concentrationSublayer()->setVisible(false);
            const QString png = QDir(outputDir()).filePath("release_geometry.png");
            QVERIFY(paintedPixels(layer, png) > 0);
            const QImage image(png);
            const auto inked = [&](double x, double y) {
                return image.pixel(int(2 * x), int(2 * (4 - y))) != qRgb(255, 255, 255);
            };
            QVERIFY(inked(6.1, 2));     // the point marker's outline, 11 px across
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
     *  saved project; on the trace's row, its particles row or its concentration row it takes the
     *  trace off the map and out of the saved project. Undo puts each back. */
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
        auto *concentration = layer->concentrationSublayer();
        QVERIFY(release);
        particles->setVisible(false);
        concentration->setVisible(false);
        QVERIFY(paintedPixels(layer, {}) > 0); // the release geometry alone
        window.setHasChanges(false);
        QString missing = removeFrom(panel.model()->indexForSublayer(layer, release));
        QVERIFY2(missing.isEmpty(), qPrintable(missing));
        QVERIFY(canvas->layers().contains(layer.data()));
        QVERIFY(!layer->releaseSublayer());
        QCOMPARE(layer->sublayers(), (Rows{concentration, particles}));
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
            QCOMPARE(restored->sublayers(),
                     (Rows{restored->concentrationSublayer(), restored->particleSublayer()}));
        }

        window.setHasChanges(false);
        canvas->undoStack()->undo();
        QCOMPARE(layer->releaseSublayer(), release);
        QCOMPARE(layer->sublayers(), (Rows{concentration, release, particles}));
        QVERIFY(panel.model()->indexForSublayer(layer, release).isValid());
        QVERIFY(window.hasChanges());

        // A row put back returns to its place in the paint order.
        QVERIFY(layer->moveSublayer(1, 2));
        layer->setReleaseRemoved(true);
        layer->setReleaseRemoved(false);
        QCOMPARE(layer->sublayers(), (Rows{concentration, particles, release}));
        QVERIFY(layer->moveSublayer(2, 1));

        window.setHasChanges(false);
        missing = removeFrom(panel.model()->indexForSublayer(layer, particles));
        QVERIFY2(missing.isEmpty(), qPrintable(missing));
        QVERIFY(!canvas->layers().contains(layer.data()));
        QVERIFY(window.hasChanges());
        canvas->undoStack()->undo();
        QVERIFY(layer);
        QVERIFY(canvas->layers().contains(layer.data()));

        window.setHasChanges(false);
        missing = removeFrom(panel.model()->indexForSublayer(layer, concentration));
        QVERIFY2(missing.isEmpty(), qPrintable(missing));
        QVERIFY(!canvas->layers().contains(layer.data()));
        QVERIFY(window.hasChanges());
        canvas->undoStack()->undo();
        QVERIFY(layer);
        QVERIFY(canvas->layers().contains(layer.data()));
        QCOMPARE(layer->sublayers(), (Rows{concentration, release, particles}));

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

    /** The style dialog's Symbology tab lists the trace's rows beside the selected row's tabs,
     *  as the 2D mesh rows: Color by swaps in the classes of a numeric attribute or the
     *  categories of a categorical one, the marker, line and size editors reach the styles, the
     *  concentration row has the class editor alone, the dialog opens on the row it was asked
     *  for, and Cancel puts every style back. */
    void theSymbologyTabEditsTheParticles()
    {
        ParticleTraceLayer layer(m_trace);
        ParticleStyle *particles = layer.particleStyle();
        ReleaseStyle *release = layer.releaseStyle();
        ConcentrationStyle *concentration = layer.concentrationStyle();
        const double before = particles->sizePx();
        QUndoStack undo;
        openswmmvis::ui::LayerStyleDialog dialog(&layer, QStringLiteral("particles"), nullptr,
                                                 &undo);
        for (auto *label : dialog.findChildren<QLabel *>())
            QVERIFY2(!label->text().contains("No single-symbol editor"), qPrintable(label->text()));
        auto *panel = dialog.findChild<openswmmvis::ui::ParticleTraceStylePanel *>();
        QVERIFY(panel);
        auto *rows = panel->findChild<QListWidget *>("particleTraceRows");
        QVERIFY(rows);
        QCOMPARE(rows->count(), 3); // top of the paint stack first
        QCOMPARE(rows->item(0)->text(), QString("Particles"));
        QCOMPARE(rows->item(1)->text(), QString("Release geometry"));
        QCOMPARE(rows->item(2)->text(), QString("Concentration"));
        const auto child = [&](const char *name) { return panel->findChild<QWidget *>(name); };
        for (const char *name :
             {"particleSymbologyTab", "particleSizeTab", "particle3DTab", "particleColorBy",
              "particleColor", "particleShape", "particleSize", "particleOutlineColor",
              "particleOutlineWidth", "particleShowStranded", "particleSurface3D",
              "particleHeightOffset3D", "particleSizeChannel"})
            QVERIFY2(child(name), name);
        QVERIFY(!child("particleClassEditor"));
        QVERIFY(!child("particleCategoryEditor"));

        auto *size = panel->findChild<QDoubleSpinBox *>("particleSize");
        size->setValue(before + 5);
        QCOMPARE(particles->sizePx(), before + 5);
        auto *outline = panel->findChild<QDoubleSpinBox *>("particleOutlineWidth");
        outline->setValue(1.5);
        QCOMPARE(particles->outlineWidthPx(), 1.5);

        // A numeric attribute: graduated classes over the run's range.
        auto *colorBy = panel->findChild<QComboBox *>("particleColorBy");
        colorBy->setCurrentIndex(colorBy->findData(QByteArray("age")));
        QCOMPARE(particles->colorByAttributeKey(), QByteArray("age"));
        QTRY_VERIFY(child("particleClassEditor"));
        QVERIFY(child("particleNoDataColor"));
        QVERIFY(!child("particleColor"));
        QVERIFY(!child("particleCategoryEditor"));
        // A categorical one: a class per release source.
        colorBy = panel->findChild<QComboBox *>("particleColorBy");
        colorBy->setCurrentIndex(colorBy->findData(QByteArray("source")));
        QCOMPARE(particles->colorByAttributeKey(), QByteArray("source"));
        QTRY_VERIFY(child("particleCategoryEditor"));
        QVERIFY(!child("particleClassEditor"));

        auto *sizeChannel = panel->findChild<QWidget *>("particleSizeChannel");
        auto *sizeByValue = sizeChannel->findChild<QCheckBox *>("sizeChannelEnabled");
        QVERIFY(sizeByValue);
        sizeByValue->setChecked(true);
        QVERIFY(particles->sizeChannel().enabled);
        QVERIFY(!particles->sizeChannel().attribute.isEmpty());

        // The release geometry row has its own tabs.
        QVERIFY(panel->focusSublayer("release"));
        QTRY_VERIFY(child("releaseColorBy"));
        QVERIFY(!child("particleColorBy"));
        for (const char *name :
             {"releaseSymbologyTab", "releaseSizeTab", "releaseColor", "releaseLineWidth",
              "releaseLineStyle", "releaseHalo", "releaseAreaOpacity", "releasePointShape",
              "releasePointSize", "releasePointFill", "releasePointSizeChannel",
              "releaseLineWidthChannel"})
            QVERIFY2(child(name), name);
        auto *width = panel->findChild<QDoubleSpinBox *>("releaseLineWidth");
        width->setValue(4);
        QCOMPARE(release->lineWidthPx(), 4.);
        auto *tint = panel->findChild<QDoubleSpinBox *>("releaseAreaOpacity");
        tint->setValue(50);
        QCOMPARE(release->areaOpacity(), .5);
        auto *releaseBy = panel->findChild<QComboBox *>("releaseColorBy");
        releaseBy->setCurrentIndex(releaseBy->findData(QByteArray("kind")));
        QCOMPARE(release->colorByAttributeKey(), QByteArray("kind"));
        QTRY_VERIFY(child("releaseCategoryEditor"));
        releaseBy = panel->findChild<QComboBox *>("releaseColorBy");
        releaseBy->setCurrentIndex(releaseBy->findData(QByteArray("particlesReleased")));
        QTRY_VERIFY(child("releaseClassEditor"));
        QVERIFY(!child("releaseCategoryEditor"));

        // The concentration row: graduated classes, no attribute to pick.
        QVERIFY(panel->focusSublayer("concentration"));
        QTRY_VERIFY(child("concentrationClassEditor"));
        for (const char *name : {"concentrationSymbologyTab", "concentrationHideZero"})
            QVERIFY2(child(name), name);
        for (const char *name : {"releaseColorBy", "particleColorBy", "concentrationColorBy",
                                 "concentrationCategoryEditor"})
            QVERIFY2(!child(name), name);
        auto *hideZero = panel->findChild<QCheckBox *>("concentrationHideZero");
        QVERIFY(hideZero->isChecked());
        hideZero->setChecked(false);
        QVERIFY(!concentration->hideZero());
        // A particle style signal leaves the concentration page in place.
        const QPointer<QCheckBox> kept = hideZero;
        particles->setSizePx(before + 1);
        QTest::qWait(50);
        QVERIFY(kept);
        QCOMPARE(panel->findChild<QCheckBox *>("concentrationHideZero"), kept.data());

        dialog.reject();
        QCOMPARE(particles->sizePx(), before);
        QCOMPARE(particles->outlineWidthPx(), 0.);
        QVERIFY(particles->colorByAttributeKey().isEmpty());
        QVERIFY(!particles->sizeChannel().enabled);
        QCOMPARE(release->lineWidthPx(), 2.);
        QCOMPARE(release->areaOpacity(), .2);
        QVERIFY(release->colorByAttributeKey().isEmpty());
        QVERIFY(concentration->hideZero());

        // Opened from the release geometry row, the dialog shows that row.
        openswmmvis::ui::LayerStyleDialog fromRelease(&layer, QStringLiteral("release"), nullptr,
                                                      &undo);
        auto *releasePanel = fromRelease.findChild<openswmmvis::ui::ParticleTraceStylePanel *>();
        QVERIFY(releasePanel);
        QVERIFY(releasePanel->findChild<QWidget *>("releaseColorBy"));
        QVERIFY(!releasePanel->findChild<QWidget *>("particleColorBy"));
        openswmmvis::ui::LayerStyleDialog fromConcentration(&layer, QStringLiteral("concentration"),
                                                            nullptr, &undo);
        auto *cellsPanel =
            fromConcentration.findChild<openswmmvis::ui::ParticleTraceStylePanel *>();
        QVERIFY(cellsPanel);
        QVERIFY(cellsPanel->findChild<QWidget *>("concentrationClassEditor"));
        QVERIFY(!cellsPanel->findChild<QWidget *>("particleColorBy"));
    }

    /** Every row's style saves every look (attribute colors, marker, lines, size channels,
     *  cells without mass) and restores it; a style saved before those looks existed opens with
     *  the defaults; no row loads an attribute of another's catalog. */
    void theStylesRoundTripThroughJson()
    {
        using OpenSWMM::Render::MarkerShape;
        using OpenSWMM::Render::SizeChannel;
        ParticleStyle particles;
        particles.setColorByAttributeKey("state");
        particles.setCategoryColor(2, QColor("#ff102030"));
        particles.setCategoryHidden(1, true);
        particles.setNoDataColor(QColor("#ff123456"));
        particles.setShape(MarkerShape::Square);
        particles.setOutlineColor(QColor("#ffff0000"));
        particles.setOutlineWidthPx(1.5);
        SizeChannel channel = particles.sizeChannel();
        channel.enabled = true;
        channel.attribute = "mass";
        channel.minPx = 2;
        channel.maxPx = 20;
        particles.setSizeChannel(channel);
        ParticleStyle particlesCopy;
        particlesCopy.fromJson(particles.toJson());
        QCOMPARE(particlesCopy.colorByAttributeKey(), QByteArray("state"));
        QCOMPARE(particlesCopy.categoryColorOverride(2), QColor("#ff102030"));
        QVERIFY(!particlesCopy.categoryVisible(1));
        QCOMPARE(particlesCopy.noDataColor(), QColor("#ff123456"));
        QCOMPARE(int(particlesCopy.shape()), int(MarkerShape::Square));
        QCOMPARE(particlesCopy.outlineColor(), QColor("#ffff0000"));
        QCOMPARE(particlesCopy.outlineWidthPx(), 1.5);
        QVERIFY(particlesCopy.sizeChannel() == channel);

        ReleaseStyle release;
        release.setColorByAttributeKey("source");
        release.setCategoryColor(1, QColor("#ff00ff00"));
        release.setLineWidthPx(3);
        release.setLineStyle(Qt::DashLine);
        release.setHalo(false);
        release.setAreaOpacity(.4);
        release.setPointSizePx(15);
        release.setPointShape(MarkerShape::Diamond);
        release.setPointFill(QColor("#80ffff00"));
        SizeChannel width = release.widthChannel();
        width.enabled = true;
        width.attribute = "massReleased";
        width.maxPx = 9;
        release.setWidthChannel(width);
        SizeChannel points = release.sizeChannel();
        points.enabled = true;
        points.attribute = "particlesReleased";
        release.setSizeChannel(points);
        ReleaseStyle releaseCopy;
        releaseCopy.fromJson(release.toJson());
        QCOMPARE(releaseCopy.colorByAttributeKey(), QByteArray("source"));
        QCOMPARE(releaseCopy.categoryColorOverride(1), QColor("#ff00ff00"));
        QCOMPARE(releaseCopy.lineWidthPx(), 3.);
        QCOMPARE(releaseCopy.lineStyle(), Qt::DashLine);
        QVERIFY(!releaseCopy.halo());
        QCOMPARE(releaseCopy.areaOpacity(), .4);
        QCOMPARE(releaseCopy.pointSizePx(), 15.);
        QCOMPARE(int(releaseCopy.pointShape()), int(MarkerShape::Diamond));
        QCOMPARE(releaseCopy.pointFill(), QColor("#80ffff00"));
        QVERIFY(releaseCopy.widthChannel() == width);
        QVERIFY(releaseCopy.sizeChannel() == points);

        // Saved before the attribute looks: the old keys only.
        ParticleStyle older;
        older.fromJson(
            QJsonObject{{"color", "#ff00aa00"}, {"sizePx", 7.}, {"showStranded", false}});
        const ParticleStyle defaults;
        QCOMPARE(older.color(), QColor("#ff00aa00"));
        QCOMPARE(older.sizePx(), 7.);
        QVERIFY(!older.showStranded());
        QVERIFY(older.colorByAttributeKey().isEmpty());
        QCOMPARE(int(older.shape()), int(defaults.shape()));
        QCOMPARE(older.outlineWidthPx(), defaults.outlineWidthPx());
        QVERIFY(older.sizeChannel() == defaults.sizeChannel());

        // A saved attribute of the other row's catalog loads as no attribute.
        ParticleStyle wrongRow;
        wrongRow.fromJson(QJsonObject{{"colorByAttribute", "massReleased"}});
        QVERIFY(wrongRow.colorByAttributeKey().isEmpty());
        ReleaseStyle wrongRelease;
        wrongRelease.fromJson(QJsonObject{{"colorByAttribute", "age"}});
        QVERIFY(wrongRelease.colorByAttributeKey().isEmpty());

        ConcentrationStyle cells;
        QCOMPARE(cells.colorByAttributeKey(), QByteArray("concentration"));
        QVERIFY(cells.hideZero());
        cells.setHideZero(false);
        cells.setNoDataColor(QColor("#ff654321"));
        ConcentrationStyle cellsCopy;
        cellsCopy.fromJson(cells.toJson());
        QVERIFY(!cellsCopy.hideZero());
        QCOMPARE(cellsCopy.noDataColor(), QColor("#ff654321"));
        QCOMPARE(cellsCopy.colorByAttributeKey(), QByteArray("concentration"));
        // The cells color by concentration whatever the saved key says.
        ConcentrationStyle wrongCells;
        wrongCells.fromJson(QJsonObject{{"colorByAttribute", "age"}});
        QCOMPARE(wrongCells.colorByAttributeKey(), QByteArray("concentration"));
        QVERIFY(wrongCells.hideZero());
    }

    /** Each particle takes the color its attribute gives it (graduated classes over the run's
     *  range, or its category's color; none for a hidden category) and the size its size
     *  channel gives it; the legend lists the classes. */
    void particleLooksFollowTheirAttribute()
    {
        using OpenSWMM::Render::RangeMode;
        using OpenSWMM::Render::SizeChannel;
        ParticleTraceLayer layer(twoSourceTrace());
        QVERIFY2(layer.isOpen(), qPrintable(layer.error()));
        layer.setCurrentFrame(layer.frameCount() - 1);
        const int n = layer.frame().size();
        QCOMPARE(n, 200);
        ParticleStyle *style = layer.particleStyle();
        auto looks = layer.particleLooks();
        QCOMPARE(looks.colors.size(), n);
        QCOMPARE(looks.sizes.size(), n);
        for (int i = 0; i < n; ++i) {
            QCOMPARE(looks.colors[i], style->color());
            QCOMPARE(looks.sizes[i], style->sizePx());
        }

        // Graduated by age, in hours.
        style->setColorByAttributeKey("age");
        double lo = 0, hi = 0;
        QVERIFY(layer.particleRange("age", &lo, &hi));
        QVERIFY(hi > lo);
        const QVector<double> edges =
            style->scheme().levelEdges(lo, hi, layer.particleSamples("age"));
        looks = layer.particleLooks();
        int youngest = 0, oldest = 0;
        for (int i = 0; i < n; ++i) {
            const double age = layer.particleValue("age", i);
            QCOMPARE(age, layer.frame().age[size_t(i)] / 3600.);
            youngest = age < layer.particleValue("age", youngest) ? i : youngest;
            oldest = age > layer.particleValue("age", oldest) ? i : oldest;
            QCOMPARE(looks.colors[i], style->scheme().colorForClassified(age, edges));
        }
        QVERIFY(looks.colors[youngest] != looks.colors[oldest]);
        auto legend = layer.particleSublayer()->legendSymbolItems();
        int classes = 0;
        for (const auto &item : legend)
            classes += std::isfinite(item.range.first) && std::isfinite(item.range.second);
        QVERIFY2(classes >= 2, qPrintable(QString::number(classes)));

        // By release source: each source's own color; a hidden source draws nothing.
        style->setColorByAttributeKey("source");
        style->setCategoryColor(0, Qt::red);
        style->setCategoryColor(1, Qt::blue);
        looks = layer.particleLooks();
        int fromEach[2] = {0, 0};
        for (int i = 0; i < n; ++i) {
            const int source = layer.frame().source[size_t(i)];
            QVERIFY(source == 0 || source == 1);
            ++fromEach[source];
            QCOMPARE(looks.colors[i], QColor(source == 0 ? Qt::red : Qt::blue));
        }
        QVERIFY(fromEach[0] > 0 && fromEach[1] > 0);
        QStringList labels;
        for (const auto &item : layer.particleSublayer()->legendSymbolItems())
            labels.append(item.label);
        QVERIFY2(labels.contains("Source 0") && labels.contains("Source 1"),
                 qPrintable(labels.join(", ")));
        style->setCategoryHidden(1, true);
        looks = layer.particleLooks();
        for (int i = 0; i < n; ++i)
            QCOMPARE(looks.colors[i].isValid(), layer.frame().source[size_t(i)] == 0);
        style->setCategoryHidden(1, false);

        // By state: the moving and the stranded.
        style->setColorByAttributeKey("state");
        labels.clear();
        for (const auto &item : layer.particleSublayer()->legendSymbolItems())
            labels.append(item.label);
        QVERIFY2(labels.contains("Moving") && labels.contains("Stranded"),
                 qPrintable(labels.join(", ")));

        // Sized by age over the run: the oldest the largest.
        SizeChannel channel = style->sizeChannel();
        channel.enabled = true;
        channel.attribute = "age";
        channel.rangeMode = RangeMode::FixedOverRun;
        style->setSizeChannel(channel);
        looks = layer.particleLooks();
        for (int i = 0; i < n; ++i) {
            QCOMPARE(looks.sizes[i], channel.pixels(layer.particleValue("age", i), lo, hi));
            QVERIFY(looks.sizes[i] >= channel.minPx - 1e-9 &&
                    looks.sizes[i] <= channel.maxPx + 1e-9);
        }
        QVERIFY(looks.sizes[youngest] < looks.sizes[oldest]);
        // Or over the user's range.
        channel.rangeMode = RangeMode::FixedUser;
        channel.userMin = 0;
        channel.userMax = 1;
        style->setSizeChannel(channel);
        looks = layer.particleLooks();
        for (int i = 0; i < n; ++i)
            QCOMPARE(looks.sizes[i], channel.pixels(layer.particleValue("age", i), 0, 1));
    }

    /** Each release source takes its color by source, kind or the totals it released, its
     *  line width and point size by a numeric total; the totals are the ones the run stored. */
    void releaseLooksFollowTheirAttribute()
    {
        using OpenSWMM::Render::RangeMode;
        using OpenSWMM::Render::SizeChannel;
        ParticleTraceLayer layer(twoSourceTrace());
        QVERIFY2(layer.isOpen(), qPrintable(layer.error()));
        const auto &shapes = layer.releaseShapes();
        QCOMPARE(shapes.size(), 2);
        double particles = 0, mass = 0;
        for (int i = 0; i < shapes.size(); ++i) {
            QCOMPARE(layer.releaseValue("source", i), double(shapes[i].sourceId));
            QCOMPARE(layer.releaseValue("kind", i), double(int(ReleaseSource::Kind::Point)));
            QVERIFY(layer.releaseValue("particlesReleased", i) > 0);
            particles += layer.releaseValue("particlesReleased", i);
            mass += layer.releaseValue("massReleased", i);
        }
        QCOMPARE(particles, 200.);
        QVERIFY2(std::abs(mass - 2.) < 1e-9, qPrintable(QString::number(mass)));

        ReleaseStyle *style = layer.releaseStyle();
        auto looks = layer.releaseLooks();
        QCOMPARE(looks.colors.size(), 2);
        for (int i = 0; i < 2; ++i) {
            QCOMPARE(looks.colors[i], style->color());
            QCOMPARE(looks.sizes[i], style->lineWidthPx());
            QCOMPARE(looks.pointSizes[i], style->pointSizePx());
        }
        style->setColorByAttributeKey("source");
        style->setCategoryColor(0, Qt::red);
        style->setCategoryColor(1, Qt::blue);
        looks = layer.releaseLooks();
        for (int i = 0; i < 2; ++i)
            QCOMPARE(looks.colors[i], QColor(shapes[i].sourceId == 0 ? Qt::red : Qt::blue));
        style->setColorByAttributeKey("kind");
        QStringList labels;
        for (const auto &item : layer.releaseSublayer()->legendSymbolItems())
            labels.append(item.label);
        QVERIFY2(labels.contains("Point"), qPrintable(labels.join(", ")));

        SizeChannel width = style->widthChannel();
        width.enabled = true;
        width.attribute = "particlesReleased";
        width.rangeMode = RangeMode::FixedUser;
        width.userMin = 0;
        width.userMax = 200;
        style->setWidthChannel(width);
        SizeChannel points = style->sizeChannel();
        points.enabled = true;
        points.attribute = "massReleased";
        style->setSizeChannel(points);
        double lo = 0, hi = 0;
        QVERIFY(layer.releaseRange("massReleased", &lo, &hi));
        looks = layer.releaseLooks();
        for (int i = 0; i < 2; ++i) {
            QCOMPARE(looks.sizes[i],
                     width.pixels(layer.releaseValue("particlesReleased", i), 0, 200));
            QCOMPARE(looks.pointSizes[i],
                     points.pixels(layer.releaseValue("massReleased", i), lo, hi));
        }
    }

    /** The map draws each feature in its look: the particles in their source's color (neither
     *  is the particles' default red), each release point's outline in its source's color. */
    void theMapDrawsEachFeatureInItsLook()
    {
        ParticleTraceLayer layer(twoSourceTrace());
        QVERIFY2(layer.isOpen(), qPrintable(layer.error()));
        layer.setCurrentFrame(layer.frameCount() - 1);
        layer.particleStyle()->setColorByAttributeKey("source");
        layer.particleStyle()->setCategoryColor(0, Qt::green);
        layer.particleStyle()->setCategoryColor(1, Qt::blue);
        layer.particleStyle()->setShape(OpenSWMM::Render::MarkerShape::Square);
        layer.releaseSublayer()->setVisible(false);
        const QString particlesPng = QDir(outputDir()).filePath("particles_by_source.png");
        QVERIFY(paintedPixels(&layer, particlesPng) > 0);
        const auto countColors = [](const QString &png, const QString &what) {
            int greens = 0, blues = 0, reds = 0;
            const QImage image(png);
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x) {
                    const QColor c = image.pixelColor(x, y);
                    greens += c.green() > 200 && c.red() < 80 && c.blue() < 80;
                    blues += c.blue() > 200 && c.red() < 80 && c.green() < 80;
                    reds += c.red() > 200 && c.green() < 80 && c.blue() < 80;
                }
            return greens > 0 && blues > 0 && reds == 0
                       ? QString()
                       : QStringLiteral("%1: %2 green, %3 blue, %4 red")
                             .arg(what)
                             .arg(greens)
                             .arg(blues)
                             .arg(reds);
        };
        QString wrong = countColors(particlesPng, "squares");
        QVERIFY2(wrong.isEmpty(), qPrintable(wrong));
        // Round markers without an outline take the map's fast path; the same colors.
        layer.particleStyle()->setShape(OpenSWMM::Render::MarkerShape::Circle);
        const QString roundPng = QDir(outputDir()).filePath("particles_by_source_round.png");
        QVERIFY(paintedPixels(&layer, roundPng) > 0);
        wrong = countColors(roundPng, "circles");
        QVERIFY2(wrong.isEmpty(), qPrintable(wrong));

        layer.particleSublayer()->setVisible(false);
        layer.releaseSublayer()->setVisible(true);
        layer.releaseStyle()->setColorByAttributeKey("source");
        layer.releaseStyle()->setCategoryColor(0, Qt::red);
        layer.releaseStyle()->setCategoryColor(1, Qt::blue);
        const QString releasePng = QDir(outputDir()).filePath("release_by_source.png");
        QVERIFY(paintedPixels(&layer, releasePng) > 0);
        const QImage release(releasePng);
        // Model (x, y) lands on pixel (2x, 2(4 - y)); the 11 px outline 5 px off each point.
        const QColor upstream = release.pixelColor(int(2 * 3.5) + 5, 4);
        const QColor downstream = release.pixelColor(int(2 * 10.) + 5, 4);
        QVERIFY2(upstream.red() > 200 && upstream.blue() < 80, qPrintable(upstream.name()));
        QVERIFY2(downstream.blue() > 200 && downstream.red() < 80, qPrintable(downstream.name()));
    }

    /** The concentration row colors each cell by the mass its moving particles hold per m³ of
     *  its water at the frame on show: graduated classes over the run's stored range, cells
     *  without mass left out unless asked for, a legend of the classes. It paints beneath the
     *  other rows, saves its look and place with the project, and a project saved before the
     *  row opens with it beneath the others. */
    void concentrationColorsTheCells()
    {
        const QString oswp = QDir(outputDir()).filePath("particle_layer_concentration.oswp");
        {
            std::unique_ptr<OpenSWMMVisWorkspace> workspace(
                OpenSWMMVisWorkspace::newInstance({}, nullptr));
            SWMMVisProjectWindow window(workspace.get(), {});
            auto *canvas = window.canvas();
            auto *layer = new ParticleTraceLayer(m_trace);
            canvas->addLayer(layer, false);
            QVERIFY(addResultsLayer(canvas, m_results)); // the cells' outlines
            auto *row = layer->concentrationSublayer();
            QCOMPARE(row->id(), QString("concentration"));
            QCOMPARE(row->displayName(), QString("Concentration"));
            QVERIFY(row->isDynamic());
            QCOMPARE(layer->sublayers().front(), row); // bottom of the paint stack
            ConcentrationStyle *style = layer->concentrationStyle();
            QCOMPARE(style->colorByAttributeKey(), QByteArray("concentration"));
            QVERIFY(style->hideZero());

            ParticleTraceReader reader;
            QString error;
            QVERIFY2(reader.open(m_trace, &error), qPrintable(error));
            const int last = layer->frameCount() - 1;
            std::vector<float> first, expected;
            QVERIFY(reader.readConcentration(0, first));
            QVERIFY(reader.readConcentration(last, expected));
            QVERIFY(first != expected);
            layer->setCurrentFrame(0);
            QCOMPARE(layer->cellConcentration(), first);
            layer->setCurrentFrame(last);
            QCOMPARE(layer->cellConcentration(), expected);
            const int cells = int(expected.size());
            QCOMPARE(cells, 800);
            // Unit cells 1 m deep: the cells hold the moving particles' mass.
            double held = 0, moving = 0;
            int maxCell = 0;
            for (int c = 0; c < cells; ++c) {
                held += expected[size_t(c)];
                maxCell = expected[size_t(c)] > expected[size_t(maxCell)] ? c : maxCell;
            }
            for (int i = 0; i < layer->frame().size(); ++i)
                if (layer->frame().state[size_t(i)] == quint8(ParticleState::Active))
                    moving += layer->frame().mass[size_t(i)];
            QVERIFY2(moving > .5 && std::abs(held - moving) < 1e-4,
                     qPrintable(QStringLiteral("%1 vs %2").arg(held).arg(moving)));

            double lo = 0, hi = 0;
            QVERIFY(layer->concentrationRange(&lo, &hi));
            const auto stored = reader.ranges().at("concentration");
            QCOMPARE(lo, double(stored.first));
            QCOMPARE(hi, double(stored.second));
            QVERIFY(hi >= expected[size_t(maxCell)]);
            const QVector<double> edges =
                style->scheme().levelEdges(lo, hi, layer->concentrationSamples());
            auto looks = layer->concentrationLooks();
            QCOMPARE(looks.size(), cells);
            int shown = 0;
            for (int c = 0; c < cells; ++c) {
                const double v = expected[size_t(c)];
                if (v == 0) {
                    QVERIFY(!looks[c].isValid());
                    continue;
                }
                ++shown;
                QCOMPARE(looks[c], style->scheme().colorForClassified(v, edges));
            }
            QVERIFY(shown > 0 && shown < cells);
            int classes = 0;
            for (const auto &item : row->legendSymbolItems())
                classes += std::isfinite(item.range.first) && std::isfinite(item.range.second);
            QVERIFY2(classes >= 2, qPrintable(QString::number(classes)));

            // On the map: the fullest cell in its class's color; an empty one left white.
            layer->particleSublayer()->setVisible(false);
            layer->releaseSublayer()->setVisible(false);
            const QString png = QDir(outputDir()).filePath("concentration_cells.png");
            QVERIFY(paintedPixels(layer, png) > 0);
            const QImage image(png);
            // Cell c is column c % 200, row c / 200; its center lands on pixel (2x, 2(4 - y)).
            const auto pixel = [&](int c) {
                return image.pixelColor(2 * (c % 200) + 1, 7 - 2 * (c / 200));
            };
            const QColor look = looks[maxCell];
            const double a = look.alphaF();
            const QColor painted = pixel(maxCell);
            const auto near = [&](int ink, int got) {
                return std::abs(ink * a + 255 * (1 - a) - got) <= 2;
            };
            QVERIFY2(near(look.red(), painted.red()) && near(look.green(), painted.green()) &&
                         near(look.blue(), painted.blue()),
                     qPrintable(look.name(QColor::HexArgb) + " vs " + painted.name()));
            int empty = cells - 1;
            while (expected[size_t(empty)] != 0)
                --empty;
            QCOMPARE(pixel(empty), QColor(Qt::white));
            // At half the row's opacity, half the ink.
            row->setOpacity(.5);
            const QString faded = QDir(outputDir()).filePath("concentration_cells_half.png");
            QVERIFY(paintedPixels(layer, faded) > 0);
            const QColor half =
                QImage(faded).pixelColor(2 * (maxCell % 200) + 1, 7 - 2 * (maxCell / 200));
            const auto halfNear = [&](int ink, int got) {
                return std::abs(ink * a / 2 + 255 * (1 - a / 2) - got) <= 2;
            };
            QVERIFY2(halfNear(look.red(), half.red()) && halfNear(look.green(), half.green()) &&
                         halfNear(look.blue(), half.blue()),
                     qPrintable(look.name(QColor::HexArgb) + " at half: " + half.name()));
            row->setOpacity(1);
            style->setHideZero(false);
            looks = layer->concentrationLooks();
            QCOMPARE(looks[empty], style->scheme().colorForClassified(0, edges));
            const QString all = QDir(outputDir()).filePath("concentration_cells_with_empty.png");
            QCOMPARE(paintedPixels(layer, all), 400 * 8);
            row->setVisible(false);
            QCOMPARE(paintedPixels(layer, {}), 0);

            // Saved with the project: look, visibility, opacity and place in the paint order.
            row->setOpacity(.5);
            QVERIFY(layer->moveSublayer(0, 2));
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
        auto *row = restored->concentrationSublayer();
        QVERIFY(!row->isVisible());
        QCOMPARE(row->opacity(), .5);
        QVERIFY(!restored->concentrationStyle()->hideZero());
        QCOMPARE(restored->sublayers().back(), row);

        // Saved before the row: it goes beneath the rows the project lists.
        using Rows = QList<OpenSWMM::Render::ISublayer *>;
        ParticleTraceLayer older(m_trace);
        older.restoreStyle(QJsonObject{
            {"sublayers", QJsonArray{QJsonObject{{"id", "particles"}, {"visible", true}},
                                     QJsonObject{{"id", "release"}, {"visible", true}}}}});
        QCOMPARE(older.sublayers(), (Rows{older.concentrationSublayer(), older.particleSublayer(),
                                          older.releaseSublayer()}));
    }

    /** "Particle Trace Report…" on the trace's row opens its report: the balance the file stored
     *  at every output frame, what the source placed, and the arrivals at a target with their
     *  decayed mass and travel times from the release. */
    void theReportShowsTheBalanceAndArrivals()
    {
        // A decaying pulse at x = 3.5 that crosses the cells at x = 60 within the first 120 s.
        ParticleTraceRequest request;
        request.resultsPath = m_results;
        request.outputPath = QDir(outputDir()).filePath("channel_results.ptrace-8.h5");
        request.schedule.mass = 1;
        request.schedule.particleCount = 100;
        request.settings.decayRate = 1e-4; // 1/s
        request.settings.dispersion.longitudinal = .01;
        request.settings.dispersion.transverse = .002;
        ReleaseSource point;
        point.points[0] = {3.5, 2.};
        request.sources = {point};
        request.targets = {{"x = 60", {60, 260, 460, 660}}};
        std::atomic_bool cancel{false};
        const auto reply = runParticleTrace(request, cancel);
        QVERIFY2(reply.error.isEmpty(), qPrintable(reply.error));

        std::unique_ptr<OpenSWMMVisWorkspace> workspace(
            OpenSWMMVisWorkspace::newInstance({}, nullptr));
        SWMMVisProjectWindow window(workspace.get(), {});
        auto *canvas = window.canvas();
        auto *layer = new ParticleTraceLayer(reply.outputPath);
        canvas->addLayer(layer, false);
        LayerTreePanel panel(canvas, &window);
        panel.resize(650, 500);
        panel.show();
        auto *view = panel.findChild<QTreeView *>();
        QVERIFY(view);
        auto *proxy = qobject_cast<QSortFilterProxyModel *>(view->model());
        QVERIFY(proxy);
        view->expandAll();
        const auto index = proxy->mapFromSource(panel.model()->indexForLayer(layer));
        QVERIFY(index.isValid());
        view->scrollTo(index);
        bool offered = false;
        QTimer::singleShot(0, &panel, [&] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (!menu)
                return;
            auto *report = menu->findChild<QAction *>("particleTraceReportAction");
            offered = report && report->isEnabled();
            if (!offered) {
                menu->close();
                return;
            }
            menu->setActiveAction(report);
            QTest::keyClick(menu, Qt::Key_Return);
        });
        QMetaObject::invokeMethod(&panel, "onContextMenuRequested", Qt::DirectConnection,
                                  Q_ARG(QPoint, view->visualRect(index).center()));
        QVERIFY(offered);
        auto *dialog = panel.findChild<openswmmvis::ui::ParticleTraceReportDialog *>(
            "particleTraceReportDialog");
        QVERIFY(dialog);

        ParticleTraceReader reader;
        QString error;
        QVERIFY2(reader.open(reply.outputPath, &error), qPrintable(error));
        const auto number = [](double v) { return QString::number(v, 'g', 6); };
        std::vector<double> rows;
        QStringList terms;
        QVERIFY(reader.readBalance(rows, terms, &error));
        auto *balance = dialog->findChild<QTableWidget *>("particleTraceBalanceTable");
        QVERIFY(balance);
        QCOMPARE(balance->rowCount(), reader.frameCount());
        for (int f = 0; f < reader.frameCount(); ++f)
            for (int term = 0; term < BalanceTermCount; ++term)
                QCOMPARE(balance->item(f, 1 + term)->text(),
                         number(rows[size_t(f * BalanceTermCount + term)]));
        const int last = reader.frameCount() - 1;
        QVERIFY(rows[size_t(last * BalanceTermCount + DecayedMass)] > 0);

        auto *sources = dialog->findChild<QTableWidget *>("particleTraceSourcesTable");
        QVERIFY(sources);
        QCOMPARE(sources->rowCount(), 1);
        QCOMPARE(sources->item(0, 1)->text(), QString("Point"));
        QCOMPARE(sources->item(0, 2)->text(), QString("100"));
        QCOMPARE(sources->item(0, 3)->text(), QString("1"));

        // Released at the start: travel time is the arrival time; the mass decayed on the way.
        std::vector<float> arrival, mass;
        QVERIFY(reader.readArrivals(0, arrival, &error));
        QVERIFY(reader.readArrivalMass(0, mass, &error));
        int arrived = 0;
        double first = 1e300, massArrived = 0;
        for (size_t k = 0; k < arrival.size(); ++k)
            if (std::isfinite(arrival[k])) {
                ++arrived;
                first = std::min(first, double(arrival[k]));
                massArrived += mass[k];
            }
        QVERIFY2(arrived > 90, qPrintable(QString::number(arrived)));
        QVERIFY(massArrived < arrived / 100. && massArrived > .9 * arrived / 100.);
        auto *arrivals = dialog->findChild<QTableWidget *>("particleTraceArrivalsTable");
        QVERIFY(arrivals);
        QCOMPARE(arrivals->rowCount(), 1);
        QCOMPARE(arrivals->item(0, 0)->text(), QString("x = 60"));
        QCOMPARE(arrivals->item(0, 1)->text(), QString("4"));
        QCOMPARE(arrivals->item(0, 2)->text(), QString::number(arrived));
        QCOMPARE(arrivals->item(0, 3)->text(), number(100. * arrived / 100));
        QCOMPARE(arrivals->item(0, 4)->text(), number(massArrived));
        QCOMPARE(arrivals->item(0, 5)->text(), number(first / 3600));
        auto *summary = dialog->findChild<QLabel *>("particleTraceReportSummary");
        QVERIFY(summary);
        QVERIFY2(summary->text().contains("100 particles released as a pulse of mass 1"),
                 qPrintable(summary->text()));
        QVERIFY(!summary->text().contains(QStringLiteral("—")));
        dialog->close();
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
