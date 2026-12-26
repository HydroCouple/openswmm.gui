/**
 * @file      test_globe_persistence.cpp
 * @brief     3D globe viewer P2.6: the map renderer and the 3D camera in the project file (plan
 *            R6; P2 sub-plan, section 4, `test_globe_persistence`).
 * @details   - The camera survives save and reopen: target, range, heading, tilt, mode and plan
 *              lock.
 *            - A saved renderer wins over the default; files without one open in 3D, in plan view
 *              on their extent (D2 as answered), and a camera never moved is not saved.
 *            The .oswp files are written to tests/output/globe3d/p2/p2.6 (reviewable).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/mapcanvas.h"
#include "project/openswmmvisworkspace.h"
#include "project/projectserializer.h"
#include "scene/globeview.h"
#include "scene/scenecameramodel.h"
#include "swmmvisprojectwindow.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <cmath>

using openswmmvis::scene::GlobeView;
using openswmmvis::scene::SceneCameraModel;
using Mode = SceneCameraModel::Mode;
using Renderer = SWMMVisProjectWindow::MapRenderer;

namespace
{

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."))).filePath(name);
}

QString output(const QString &name)
{
    const QString dir = QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT);
    QDir().mkpath(dir);
    return QDir(dir).filePath(name);
}

/*! \brief A shown project window on implicit_backward_euler.inp (EPSG:3857), framed on it. */
struct Harness {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    MapCanvas *canvas = nullptr;

    bool open()
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window = new SWMMVisProjectWindow(
            ws, fixture(QStringLiteral("implicit_backward_euler.inp")), nullptr);
        QList<QString> warnings, errors;
        if (!window->loadModel(warnings, errors))
            return false;
        window->resize(900, 700);
        window->show();
        if (!QTest::qWaitForWindowExposed(window))
            return false;
        QTest::qWait(100);
        canvas = window->canvas();
        // One straight line (a zero-height extent): frame it as a user would.
        canvas->setExtent(MapExtent(-200.0, -300.0, 566.0, 300.0), false);
        QTest::qWait(20);
        return canvas != nullptr;
    }
    bool save(const QString &oswp)
    {
        QString error;
        const bool ok = ProjectSerializer::saveToFile(oswp, window, &error);
        if (!ok)
            qWarning() << error;
        return ok;
    }
    bool apply(const QString &oswp)
    {
        QString error;
        const bool ok = ProjectSerializer::applyFromFile(oswp, window, &error);
        if (!ok)
            qWarning() << error;
        QTest::qWait(20);
        return ok;
    }
    ~Harness()
    {
        delete window;
        delete ws;
    }
};

QJsonObject canvasBlock(const QString &oswp)
{
    QFile file(oswp);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll())
        .object()
        .value(QStringLiteral("canvas"))
        .toObject();
}

/*! \brief Runs \p body with SWMMVIS_MAP_RENDERER unset (the app's default, 3D), then restores it. */
template <class Body> void withDefaultRenderer(Body body)
{
    const QByteArray saved = qgetenv("SWMMVIS_MAP_RENDERER");
    qunsetenv("SWMMVIS_MAP_RENDERER");
    body();
    if (!saved.isNull())
        qputenv("SWMMVIS_MAP_RENDERER", saved);
}

} // namespace

class TestGlobePersistence : public QObject
{
    Q_OBJECT

private slots:
    void cameraSurvivesSaveAndReopen();
    void lockedPlanSurvives();
    void savedTwoDimensionalWins();
    void filesWithoutAChoiceOpenInThreeDimensions();
};

void TestGlobePersistence::cameraSurvivesSaveAndReopen()
{
    const QString oswp = output(QStringLiteral("camera_perspective.oswp"));
    SceneCameraModel::State saved;
    {
        Harness h;
        QVERIFY(h.open());
        h.window->setMapRenderer(Renderer::Scene3D);
        GlobeView *globe = h.window->globeView();
        SceneCameraModel::State s = globe->camera()->state();
        s.range = 900.0;
        s.heading = 318.0;
        s.tilt = 62.0;
        s.mode = Mode::Perspective;
        QVERIFY(globe->camera()->setState(s));
        globe->setCameraOwned();
        saved = globe->camera()->state();
        QVERIFY(h.save(oswp));
    }
    const QJsonObject block = canvasBlock(oswp);
    QCOMPARE(block.value(QStringLiteral("renderer")).toString(), QStringLiteral("3d"));
    const QJsonObject camera = block.value(QStringLiteral("camera")).toObject();
    QCOMPARE(camera.value(QStringLiteral("mode")).toString(), QStringLiteral("perspective"));
    for (const char *key : {"targetX", "targetY", "targetHeight", "range", "heading", "tilt"})
        QVERIFY2(camera.value(QLatin1String(key)).isDouble(), key);

    // Reopened with the suite's 2D pin: the saved renderer and camera win.
    Harness h;
    QVERIFY(h.open());
    QCOMPARE(h.window->mapRenderer(), Renderer::Canvas2D);
    QVERIFY(h.apply(oswp));
    QCOMPARE(h.window->mapRenderer(), Renderer::Scene3D);
    GlobeView *globe = h.window->globeView();
    QVERIFY(globe && globe->isShownOverCanvas());
    QVERIFY(globe->isCameraOwned());
    const SceneCameraModel::State s = globe->camera()->state();
    QCOMPARE(s.mode, Mode::Perspective);
    QVERIFY(!s.planLocked);
    QVERIFY2(std::abs(s.targetX - saved.targetX) < 1e-9 &&
                 std::abs(s.targetY - saved.targetY) < 1e-9,
             qPrintable(QStringLiteral("%1,%2 vs %3,%4")
                            .arg(s.targetX, 0, 'g', 17)
                            .arg(s.targetY, 0, 'g', 17)
                            .arg(saved.targetX, 0, 'g', 17)
                            .arg(saved.targetY, 0, 'g', 17)));
    QVERIFY(std::abs(s.targetHeight - saved.targetHeight) < 1e-3);
    QVERIFY(std::abs(s.range - saved.range) < 1e-3);
    QVERIFY(std::abs(s.heading - saved.heading) < 1e-6);
    QVERIFY(std::abs(s.tilt - saved.tilt) < 1e-6);
    // An owned camera no longer follows the canvas.
    const double range = globe->camera()->range();
    h.canvas->zoomOut(4.0);
    QTest::qWait(20);
    QCOMPARE(globe->camera()->range(), range);
}

void TestGlobePersistence::lockedPlanSurvives()
{
    const QString oswp = output(QStringLiteral("camera_plan_locked.oswp"));
    {
        Harness h;
        QVERIFY(h.open());
        h.window->setMapRenderer(Renderer::Scene3D);
        GlobeView *globe = h.window->globeView();
        globe->camera()->setPlanLocked(true);
        globe->setCameraOwned();
        QVERIFY(h.save(oswp));
    }
    QVERIFY(canvasBlock(oswp)
                .value(QStringLiteral("camera"))
                .toObject()
                .value(QStringLiteral("planLocked"))
                .toBool());
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.apply(oswp));
    GlobeView *globe = h.window->globeView();
    QVERIFY(globe);
    QCOMPARE(globe->camera()->mode(), Mode::Plan);
    QVERIFY(globe->camera()->isPlanLocked());
}

void TestGlobePersistence::savedTwoDimensionalWins()
{
    withDefaultRenderer([] {
        const QString oswp = output(QStringLiteral("renderer_2d.oswp"));
        {
            Harness h;
            QVERIFY(h.open());
            QCOMPARE(h.window->mapRenderer(), Renderer::Scene3D); // the default
            h.window->setMapRenderer(Renderer::Canvas2D);
            QVERIFY(h.save(oswp));
        }
        const QJsonObject block = canvasBlock(oswp);
        QCOMPARE(block.value(QStringLiteral("renderer")).toString(), QStringLiteral("2d"));
        // The camera was never moved: none is saved.
        QVERIFY(!block.contains(QStringLiteral("camera")));
        Harness h;
        QVERIFY(h.open());
        QCOMPARE(h.window->mapRenderer(), Renderer::Scene3D);
        QVERIFY(h.apply(oswp));
        QCOMPARE(h.window->mapRenderer(), Renderer::Canvas2D);
        QVERIFY(!h.window->globeView()->isShownOverCanvas());
    });
}

void TestGlobePersistence::filesWithoutAChoiceOpenInThreeDimensions()
{
    withDefaultRenderer([] {
        // A file from before the 3D viewer: no renderer, no camera.
        const QString written = output(QStringLiteral("before_3d_written.oswp"));
        const QString old = output(QStringLiteral("before_3d.oswp"));
        {
            Harness h;
            QVERIFY(h.open());
            QVERIFY(h.save(written));
        }
        QFile in(written);
        QVERIFY(in.open(QIODevice::ReadOnly));
        QJsonObject root = QJsonDocument::fromJson(in.readAll()).object();
        QJsonObject block = root.value(QStringLiteral("canvas")).toObject();
        block.remove(QStringLiteral("renderer"));
        block.remove(QStringLiteral("camera"));
        root[QStringLiteral("canvas")] = block;
        QFile out(old);
        QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
        out.write(QJsonDocument(root).toJson());
        out.close();

        Harness h;
        QVERIFY(h.open());
        QVERIFY(h.apply(old));
        QCOMPARE(h.window->mapRenderer(), Renderer::Scene3D);
        GlobeView *globe = h.window->globeView();
        QVERIFY(globe->isShownOverCanvas());
        QVERIFY(!globe->isCameraOwned());
        QCOMPARE(globe->camera()->mode(), Mode::Plan);
        // Plan view on the saved extent: the centers agree.
        const MapExtent canvas = h.canvas->extent();
        const MapExtent scene = globe->extent();
        QVERIFY(std::abs(scene.centerX() - canvas.centerX()) <= 0.05 * canvas.width());
        QVERIFY(std::abs(scene.centerY() - canvas.centerY()) <= 0.05 * canvas.height());
    });
}

QTEST_MAIN(TestGlobePersistence)
#include "test_globe_persistence.moc"
