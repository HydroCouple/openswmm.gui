/**
 * @file      test_groundwaterpanel_large.cpp
 * @brief     Opt-in: time of the Groundwater dock on a real mesh, recorded in a JSON file.
 *
 * Set SWMMVIS_GROUNDWATER_LARGE_MODEL to an .inp to run it, with nothing else running. The model
 * is copied beside the results first; the original is only read.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "groundwaterpanelfixture.h"

#include "mesh/inpmeshreader.h"
#include "scene/globeview.h"
#include "scene/sceneoverlaywidget.h"
#include "ui/panels/groundwaterfeaturespage.h"
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cstdlib>
#include <ctime>

class TestGroundwaterPanelLarge : public QObject
{
    Q_OBJECT
private slots:
    void recolor()
    {
        const QString source = qEnvironmentVariable("SWMMVIS_GROUNDWATER_LARGE_MODEL");
        if (source.isEmpty())
            QSKIP("Set SWMMVIS_GROUNDWATER_LARGE_MODEL to the .inp of a large mesh.");
        const QString dir = qEnvironmentVariable("SWMMVIS_GROUNDWATER_PANEL_OUTPUT") + "/large";
        QVERIFY(QDir().mkpath(dir));
        const QFileInfo info(source);
        for (const QString &name : {info.fileName(), info.completeBaseName() + ".2dm"}) {
            QFile::remove(dir + "/" + name);
            QVERIFY2(QFile::copy(info.absolutePath() + "/" + name, dir + "/" + name),
                     qPrintable(name));
        }
        const QString path = dir + "/" + info.fileName();

        SWMMModelLayer model{QString()};
        model.setModelFilePath(path);
        QList<QString> warnings, errors;
        QVERIFY2(model.loadModel(warnings, errors), qPrintable(errors.join("; ")));
        auto read = mesh::InpMeshReader::read(path);
        QVERIFY2(read.hasMesh, qPrintable(read.errorMsg));
        auto *layer = new SWMM2DMeshLayer(std::move(read.mesh), read.sourcePath);
        const int cells = int(layer->mesh().triangles.size());
        QVERIFY(cells > 1000);
        // Zones of every scope: all cells, 20 tags, and 200 cells with rows of their own.
        SWMM_Engine e = model.engine();
        QCOMPARE(swmm_gw2d_row_add(e, 0, nullptr, -1, 10, 5, .45, .1, 2), SWMM_OK);
        for (int t = 0; t < 20; ++t)
            QCOMPARE(swmm_gw2d_row_add(e, 1, qPrintable(QString("Z%1").arg(t)), -1, 1 + t, 5, .45,
                                       .1, 2),
                     SWMM_OK);
        for (int c = 0; c < cells; ++c)
            if (c % 25 < 20)
                QCOMPARE(swmm_2d_set_triangle_tag(e, c, qPrintable(QString("Z%1").arg(c % 25))),
                         SWMM_OK);
        for (int c = 0; c < 200; ++c)
            QCOMPARE(swmm_gw2d_row_add(e, 2, nullptr, c * (cells / 200), 50 + c % 3, 5, .45, .1, 2),
                     SWMM_OK);

        MapCanvas canvas;
        canvas.resize(1600, 1000);
        SelectionManager selection;
        UnitSystem units;
        layer->setInfiltrationModel(&model);
        layer->setActiveMesh(true);
        canvas.addLayer(layer, false);
        canvas.show();
        canvas.zoomToFullExtent();
        GroundwaterPanel panel;
        panel.setProject(&model, &canvas, &selection, &units);

        QImage image;
        const auto paint = [&] { image = canvas.grab().toImage(); };
        const auto shows = [&](const QColor &color) {
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (image.pixelColor(x, y) == color)
                        return true;
            return false;
        };
        QJsonArray rows;
        double slowest = 0;
        const auto time = [&](const QString &step, const std::function<void(int)> &run) {
            QVector<double> wall, cpu;
            for (int i = 0; i < 5; ++i) {
                QElapsedTimer timer;
                timer.start();
                const std::clock_t start = std::clock();
                run(i);
                QCoreApplication::processEvents();
                cpu << 1000. * (std::clock() - start) / CLOCKS_PER_SEC;
                wall << timer.nsecsElapsed() / 1e6;
            }
            std::sort(wall.begin(), wall.end());
            std::sort(cpu.begin(), cpu.end());
            rows.append(QJsonObject{{"step", step},
                                    {"wall_ms_median", wall[2]},
                                    {"wall_ms_max", wall[4]},
                                    {"cpu_ms_median", cpu[2]}});
            slowest = std::max(slowest, wall[2]);
            qInfo().noquote() << step << "wall" << wall[2] << "ms, max" << wall[4] << "ms, cpu"
                              << cpu[2] << "ms";
        };
        paint(); // the first paint builds the scene geometry, with or without the dock
        time("paint without groundwater colors", [&](int) { paint(); });
        panel.show();
        QCOMPARE(panel.mesh(), layer);
        QVERIFY(panel.findChild<QTreeWidget *>("gwPanelZones")->topLevelItemCount() >= 21);
        paint();
        QVERIFY(shows(panel.zoneColor(1))); // what is timed is a map with the zones on it
        time("paint with zone colors", [&](int) { paint(); });
        auto *by = panel.findChild<QComboBox *>("gwPanelColorBy");
        QVERIFY(by->count() > 1);
        time("switch the property and recolor", [&](int i) {
            by->setCurrentIndex(i % 2);
            emit by->activated(i % 2);
            paint();
        });
        time("choose a zone and outline it", [&](int i) { panel.setCurrentZone(1 + i); });
        panel.setCurrentZone(2);
        bool edited = true;
        time("edit a value and recolor", [&](int i) {
            edited = panel.setZoneValue("KS", 60 + i) && edited;
            paint();
        });
        QVERIFY(edited);
        QVERIFY(shows(panel.zoneColor(1)));
        time("read everything again", [&](int) { panel.refresh(); });
        panel.showPart(GroundwaterPanel::Part::Features);
        time("read the features again", [&](int) { panel.features()->refresh({}); });
        panel.showPart(GroundwaterPanel::Part::Chemistry);
        time("choose another zone in Chemistry", [&](int i) { panel.setCurrentZone(1 + i); });
        QVERIFY(image.save(dir + "/zones.png"));
        // The 3D view paints the outline and the markers at every camera move.
        panel.showPart(GroundwaterPanel::Part::Zones);
        QVERIFY(canvas.setCanvasSRSByCode("EPSG", 25832));
        openswmmvis::scene::GlobeView globe(&canvas);
        globe.setShownOverCanvas(true);
        QVERIFY(globe.frame() && globe.frame()->isGlobe());
        QImage marks;
        for (int zone : {0, 1}) {
            panel.setCurrentZone(zone);
            const int edges = int(layer->groundwaterZoneOutline(zone).size());
            time(QString("outline of %1 edges in the 3D view").arg(edges),
                 [&](int) { marks = globe.sceneOverlay()->grab().toImage(); });
        }
        QVERIFY(marks.save(dir + "/overlay_3d.png"));
        double load[3]{};
#ifdef Q_OS_UNIX
        getloadavg(load, 3);
#endif
        QFile out(dir + "/timing.json");
        QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
        out.write(QJsonDocument(QJsonObject{{"model", info.fileName()},
                                            {"cells", cells},
                                            {"rows", 221},
                                            {"load_average_1min", load[0]},
                                            {"steps", rows}})
                      .toJson());
        panel.setProject(nullptr, nullptr, nullptr, nullptr);
    }
};

QTEST_MAIN(TestGroundwaterPanelLarge)
#include "test_groundwaterpanel_large.moc"
