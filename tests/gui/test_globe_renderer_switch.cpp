/**
 * @file      test_globe_renderer_switch.cpp
 * @brief     3D globe viewer P2.4: View ▸ Map Renderer swaps the 3D Scene and the 2D Canvas of one
 *            document (P2 sub-plan, section 4, `test_globe_renderer_switch`).
 * @details   - The swap keeps one layer list, one undo stack and one CRS: the GlobeView forwards to
 *              the canvas.
 *            - The canvas's floating widgets (wheel, legend, time overlay) stay where they are,
 *              above the 3D Scene, through every swap.
 *            - R4: the active tool is pointed at the view shown, and back at the canvas when the
 *              2D Canvas returns; a tool's pixels and map points go through the camera.
 *            - The cursor's map position reaches the canvas's listeners (the status bar).
 *            - The 3D Scene opens in plan view on the canvas's extent (R6 as answered); a model
 *              without an Earth CRS gets the flat frame (R5).
 *            - The model marker appears at globe scale and "Fly to model" frames the model.
 *            - SWMMVIS_MAP_RENDERER=2d pins the 2D Canvas; anything else opens the 3D Scene.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapsurfacenotifier.h"
#include "map/tools/maptool.h"
#include "map/tools/maptoolpan.h"
#include "map/tools/maptoolselect.h"
#include "project/openswmmvisworkspace.h"
#include "scene/geoframe.h"
#include "scene/globeview.h"
#include "scene/modelmarker.h"
#include "scene/scenecameramodel.h"
#include "scene/scenenavigationcontroller.h"
#include "scene/sceneoverlaywidget.h"
#include "swmmvisprojectwindow.h"
#include "ui/widgets/timeoverlay.h"

#include <QDir>
#include <QPointer>
#include <QSignalSpy>
#include <QTest>

#include <cmath>
#include <memory>

using openswmmvis::scene::GeoFrame;
using openswmmvis::scene::GlobeView;
using openswmmvis::scene::SceneCameraModel;

namespace
{

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."))).filePath(name);
}

/*! \brief A loaded, shown project window (the suite pins the 2D Canvas). */
struct Harness {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    MapCanvas *canvas = nullptr;

    bool open(const QString &inp)
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window = new SWMMVisProjectWindow(ws, fixture(inp), nullptr);
        QList<QString> warnings, errors;
        if (!window->loadModel(warnings, errors))
            return false;
        window->resize(900, 700);
        window->show();
        if (!QTest::qWaitForWindowExposed(window))
            return false;
        QTest::qWait(150);
        canvas = window->canvas();
        if (!canvas)
            return false;
        canvas->zoomToFullExtent();
        QTest::qWait(50);
        return true;
    }
    ~Harness()
    {
        delete window;
        delete ws;
    }
    template <class Tool> Tool *tool() const
    {
        const auto keys = window->toolActionKeys();
        for (auto it = keys.cbegin(); it != keys.cend(); ++it)
            if (auto *t = qobject_cast<Tool *>(it.key()))
                return t;
        return nullptr;
    }
};

int stackIndex(const QWidget *parent, const QWidget *child)
{
    int i = 0;
    for (const QObject *o : parent->children()) {
        if (o == child)
            return i;
        if (o->isWidgetType())
            ++i;
    }
    return -1;
}

} // namespace

class TestGlobeRendererSwitch : public QObject
{
    Q_OBJECT

private slots:
    void environmentChoosesTheRenderer();
    void swapKeepsOneDocument();
    void overlaysStayAboveTheScene();
    void toolsFollowTheViewShown();
    void cursorPositionReachesTheCanvas();
    void opensInPlanViewOnTheExtent();
    void flatFrameWithoutAnEarthCrs();
    void markerAndFlyToModel();
    void markerWhenTheSceneIsBuiltBeforeTheModel();
};

void TestGlobeRendererSwitch::environmentChoosesTheRenderer()
{
    const QByteArray saved = qgetenv("SWMMVIS_MAP_RENDERER");
    qputenv("SWMMVIS_MAP_RENDERER", "2d");
    QCOMPARE(SWMMVisProjectWindow::defaultMapRenderer(),
             SWMMVisProjectWindow::MapRenderer::Canvas2D);
    qputenv("SWMMVIS_MAP_RENDERER", "2D");
    QCOMPARE(SWMMVisProjectWindow::defaultMapRenderer(),
             SWMMVisProjectWindow::MapRenderer::Canvas2D);
    qputenv("SWMMVIS_MAP_RENDERER", "3d");
    QCOMPARE(SWMMVisProjectWindow::defaultMapRenderer(),
             SWMMVisProjectWindow::MapRenderer::Scene3D);
    qunsetenv("SWMMVIS_MAP_RENDERER");
    QCOMPARE(SWMMVisProjectWindow::defaultMapRenderer(),
             SWMMVisProjectWindow::MapRenderer::Scene3D);
    qputenv("SWMMVIS_MAP_RENDERER", saved);

    // The suite runs with the 2D Canvas pinned: no 3D Scene is built until asked for.
    Harness h;
    QVERIFY(h.open(QStringLiteral("selection_trace_fixture.inp")));
    QCOMPARE(h.window->mapRenderer(), SWMMVisProjectWindow::MapRenderer::Canvas2D);
    QVERIFY(h.window->globeView() == nullptr);
}

void TestGlobeRendererSwitch::swapKeepsOneDocument()
{
    Harness h;
    QVERIFY(h.open(QStringLiteral("implicit_backward_euler.inp")));
    QSignalSpy changed(h.window, &SWMMVisProjectWindow::mapRendererChanged);
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    QCOMPARE(changed.count(), 1);
    GlobeView *globe = h.window->globeView();
    QVERIFY(globe);
    QVERIFY(globe->isVisible());
    QCOMPARE(globe->parentWidget(), static_cast<QWidget *>(h.canvas));
    QCOMPARE(globe->geometry(), h.canvas->rect());

    // One document: the same list object, undo stack and CRS.
    QCOMPARE(&globe->layers(), &h.canvas->layers());
    QCOMPARE(globe->undoStack(), h.canvas->undoStack());
    QCOMPARE(globe->canvasSRS(), h.canvas->canvasSRS());
    QCOMPARE(globe->surfaceWidget(), static_cast<QWidget *>(h.canvas));
    QVERIFY(globe->notifier() != h.canvas->notifier());

    // Layer changes reach the 3D Scene's listeners.
    QSignalSpy added(globe->notifier(), &MapSurfaceNotifier::layerAdded);
    emit h.canvas->layerAdded(h.window->modelLayer());
    QCOMPARE(added.count(), 1);

    // The canvas resizes; the 3D Scene covers it still.
    h.window->resize(1000, 760);
    QTest::qWait(50);
    QCOMPARE(globe->geometry(), h.canvas->rect());

    // Back to 2D: the 3D Scene hides, the same one returns.
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    QCOMPARE(changed.count(), 2);
    QVERIFY(!globe->isVisible());
    QVERIFY(h.canvas->isVisible());
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    QCOMPARE(h.window->globeView(), globe);
    QVERIFY(globe->isVisible());
    QCOMPARE(changed.count(), 3);
}

void TestGlobeRendererSwitch::overlaysStayAboveTheScene()
{
    Harness h;
    QVERIFY(h.open(QStringLiteral("implicit_backward_euler.inp")));
    // The floating widgets the main window puts on a canvas exist before the 3D Scene does.
    auto *time = openswmmvis::ui::TimeOverlay::forCanvas(h.canvas);
    QVERIFY(time);
    auto *wheel = new QWidget(h.canvas);
    wheel->setObjectName(QStringLiteral("standInWheel"));
    wheel->setGeometry(10, 10, 56, 56);
    wheel->show();

    for (int round = 0; round < 2; ++round) {
        h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        GlobeView *globe = h.window->globeView();
        QVERIFY(globe);
        QTest::qWait(30);
        QCOMPARE(wheel->parentWidget(), static_cast<QWidget *>(h.canvas));
        QCOMPARE(time->parentWidget(), static_cast<QWidget *>(h.canvas));
        QVERIFY2(stackIndex(h.canvas, globe) < stackIndex(h.canvas, wheel),
                 "the wheel must stay above the 3D Scene");
        QVERIFY2(stackIndex(h.canvas, globe) < stackIndex(h.canvas, time),
                 "the time overlay must stay above the 3D Scene");
        // The canvas's own composition surface stays under it.
        if (auto *composition = h.canvas->findChild<QWidget *>(QStringLiteral("flowMapComposition"),
                                                               Qt::FindDirectChildrenOnly))
            QVERIFY(stackIndex(h.canvas, composition) < stackIndex(h.canvas, globe));
        // A floating widget made while the 3D Scene is shown lands above it too.
        auto *later = new QWidget(h.canvas);
        later->show();
        QTest::qWait(10);
        QVERIFY(stackIndex(h.canvas, globe) < stackIndex(h.canvas, later));
        delete later;
        h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    }
}

void TestGlobeRendererSwitch::toolsFollowTheViewShown()
{
    Harness h;
    QVERIFY(h.open(QStringLiteral("implicit_backward_euler.inp")));
    auto *select = h.tool<OpenSWMMVisMapToolSelect>();
    auto *pan = h.tool<OpenSWMMVisMapToolPan>();
    QVERIFY(select && pan);
    h.canvas->setActiveTool(select);
    QCOMPARE(select->canvas(), static_cast<IMapSurface *>(h.canvas));

    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    GlobeView *globe = h.window->globeView();
    QVERIFY(globe);
    // The active tool now reaches the map through the 3D Scene.
    QCOMPARE(select->canvas(), static_cast<IMapSurface *>(globe));
    QCOMPARE(globe->activeTool(), select);

    // A tool chosen while the 3D Scene is shown is pointed at it; the navigation knows Pan.
    h.canvas->setActiveTool(pan);
    QCOMPARE(pan->canvas(), static_cast<IMapSurface *>(globe));
    QVERIFY(globe->navigation()->isPanToolActive());
    globe->setActiveTool(select); // through the surface, as a tool would
    QCOMPARE(h.canvas->activeTool(), select);
    QVERIFY(!globe->navigation()->isPanToolActive());

    // The tool's pixels go through the camera: a round trip at the center within 1 px.
    const QPoint center(globe->width() / 2, globe->height() / 2);
    double mapX = 0.0;
    double mapY = 0.0;
    select->toMapCoords(center.x(), center.y(), mapX, mapY);
    double gx = 0.0;
    double gy = 0.0;
    globe->toMapCoords(center.x(), center.y(), gx, gy);
    QCOMPARE(mapX, gx);
    int px = 0;
    int py = 0;
    select->toPixelCoords(mapX, mapY, px, py);
    QVERIFY2(std::abs(px - center.x()) <= 1 && std::abs(py - center.y()) <= 1,
             qPrintable(QStringLiteral("round trip landed at %1,%2").arg(px).arg(py)));

    // Back on the 2D Canvas every tool reaches the canvas again.
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    QCOMPARE(select->canvas(), static_cast<IMapSurface *>(h.canvas));
    QCOMPARE(pan->canvas(), static_cast<IMapSurface *>(h.canvas));
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    QCOMPARE(select->canvas(), static_cast<IMapSurface *>(globe));
    QCOMPARE(pan->canvas(), static_cast<IMapSurface *>(h.canvas)); // not active: untouched
}

void TestGlobeRendererSwitch::cursorPositionReachesTheCanvas()
{
    Harness h;
    QVERIFY(h.open(QStringLiteral("implicit_backward_euler.inp")));
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    GlobeView *globe = h.window->globeView();
    QVERIFY(globe);
    QSignalSpy spy(h.canvas, &MapCanvas::cursorPositionChanged);
    const QPoint center(globe->width() / 2, globe->height() / 2);
    QTest::mouseMove(globe, center);
    QTRY_VERIFY(spy.count() >= 1);
    double gx = 0.0;
    double gy = 0.0;
    globe->toMapCoords(center.x(), center.y(), gx, gy);
    QCOMPARE(spy.last().at(0).toDouble(), gx);
    QCOMPARE(spy.last().at(1).toDouble(), gy);
}

void TestGlobeRendererSwitch::opensInPlanViewOnTheExtent()
{
    Harness h;
    QVERIFY(h.open(QStringLiteral("implicit_backward_euler.inp")));
    // The model is one straight line (a zero-height extent), so the canvas opens on the whole
    // world; frame it on the model first, as a user would.
    h.canvas->setExtent(MapExtent(-200.0, -300.0, 566.0, 300.0), false);
    const MapExtent canvasExtent = h.canvas->extent();
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    GlobeView *globe = h.window->globeView();
    QVERIFY(globe);
    QVERIFY(globe->frame()->isGlobe());
    QCOMPARE(globe->camera()->mode(), SceneCameraModel::Mode::Plan);
    QVERIFY(!globe->camera()->isPlanLocked());
    QVERIFY(!globe->isCameraOwned());
    // Plan view on the canvas's extent: the same center, and the extent fits.
    const MapExtent e = globe->extent();
    const double tolX = 0.05 * canvasExtent.width();
    const double tolY = 0.05 * canvasExtent.height();
    QVERIFY2(std::abs(e.centerX() - canvasExtent.centerX()) <= tolX &&
                 std::abs(e.centerY() - canvasExtent.centerY()) <= tolY,
             qPrintable(QStringLiteral("3D center %1,%2 vs 2D %3,%4")
                            .arg(e.centerX())
                            .arg(e.centerY())
                            .arg(canvasExtent.centerX())
                            .arg(canvasExtent.centerY())));
    QVERIFY(e.width() >= 0.95 * canvasExtent.width() || e.height() >= 0.95 * canvasExtent.height());
    QVERIFY(e.width() <= 1.6 * canvasExtent.width() && e.height() <= 1.6 * canvasExtent.height());

    // Until the camera is moved by hand it follows the canvas's extent.
    h.canvas->zoomOut(4.0);
    QTest::qWait(20);
    QVERIFY(globe->extent().width() > 2.0 * e.width());
    // Once moved, it is the user's.
    globe->zoomAroundCursor(2.0, QPoint(globe->width() / 2, globe->height() / 2));
    globe->navigation()->finishAnimation();
    QVERIFY(globe->isCameraOwned());
    const double owned = globe->camera()->range();
    h.canvas->zoomOut(4.0);
    QTest::qWait(20);
    QCOMPARE(globe->camera()->range(), owned);
}

void TestGlobeRendererSwitch::flatFrameWithoutAnEarthCrs()
{
    Harness h;
    QVERIFY(h.open(QStringLiteral("selection_trace_fixture.inp"))); // Local CRS
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    GlobeView *globe = h.window->globeView();
    QVERIFY(globe);
    QVERIFY(!globe->frame()->isGlobe());
    // The grid at the scale bar's step: 1, 2 or 5 x 10^k canvas units, about 100 px apart.
    const double step = globe->gridStep();
    QVERIFY(step > 0.0);
    const double mantissa = step / std::pow(10.0, std::floor(std::log10(step) + 1e-9));
    QVERIFY2(std::abs(mantissa - 1.0) < 1e-6 || std::abs(mantissa - 2.0) < 1e-6 ||
                 std::abs(mantissa - 5.0) < 1e-6,
             qPrintable(QString::number(step)));
    const double pixels = step * globe->pixelsPerCanvasUnit();
    QVERIFY2(pixels >= 99.0 && pixels <= 500.0, qPrintable(QString::number(pixels)));
    // No basemap and no marker in the flat frame.
    QVERIFY(globe->imageryNames().isEmpty());
    QString name;
    QPointF lonLat;
    QPointF pixel;
    globe->camera()->lookAt(globe->camera()->target(), globe->camera()->maxRange(), 0.0, 0.0);
    QVERIFY(!globe->modelMarker(name, lonLat, pixel));
    QVERIFY(!globe->markerCard()->isVisible());
    // A tool round trip works on the flat frame too.
    double x = 0.0;
    double y = 0.0;
    globe->camera()->lookAt(globe->camera()->target(), 2000.0, 0.0, 0.0);
    globe->toMapCoords(300, 200, x, y);
    int px = 0;
    int py = 0;
    globe->toPixelCoords(x, y, px, py);
    QVERIFY(std::abs(px - 300) <= 1 && std::abs(py - 200) <= 1);
}

void TestGlobeRendererSwitch::markerAndFlyToModel()
{
    Harness h;
    QVERIFY(h.open(QStringLiteral("implicit_backward_euler.inp")));      // EPSG:3857, 366 m long
    h.canvas->setExtent(MapExtent(-200.0, -300.0, 566.0, 300.0), false); // see above
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    GlobeView *globe = h.window->globeView();
    QVERIFY(globe);
    QString name;
    QPointF lonLat;
    QPointF pixel;
    // At the model's own scale there is no marker.
    QVERIFY(!globe->modelMarker(name, lonLat, pixel));
    QVERIFY(!globe->markerCard()->isVisible());

    // From orbit the model is a point: the marker and its card appear.
    SceneCameraModel::State orbit;
    orbit.targetX = 0.0;
    orbit.targetY = 0.0;
    orbit.range = 1.42e7;
    orbit.mode = SceneCameraModel::Mode::Plan;
    QVERIFY(globe->camera()->setState(orbit));
    globe->setCameraOwned();
    QVERIFY(globe->modelMarker(name, lonLat, pixel));
    QCOMPARE(name, h.window->windowTitle().remove(QStringLiteral(" *")));
    QVERIFY(std::abs(lonLat.x() - 0.0016) < 0.001 && std::abs(lonLat.y()) < 1e-6);
    QVERIFY(globe->sceneOverlay()->marker().has_value());
    QVERIFY(globe->markerCard()->isVisible());
    QCOMPARE(openswmmvis::scene::ModelMarker::formatLonLat(QPointF(-105.0, 39.74)),
             QStringLiteral("39.7400° N 105.0000° W"));
    // The card's left edge sits just past the leader's end.
    const QPointF end = openswmmvis::scene::SceneOverlayWidget::leaderEnd(pixel);
    const QRect card = globe->markerCard()->cardRect().translated(globe->markerCard()->pos());
    QVERIFY(std::abs(card.left() - (end.x() + openswmmvis::scene::ModelMarker::kLeaderGap)) <= 1);

    // The far side of the Earth hides it.
    orbit.targetX = 180.0;
    QVERIFY(globe->camera()->setState(orbit));
    QVERIFY(!globe->modelMarker(name, lonLat, pixel));
    QVERIFY(!globe->markerCard()->isVisible());

    // "Fly to model" frames the model; the marker goes.
    orbit.targetX = 0.0;
    QVERIFY(globe->camera()->setState(orbit));
    QVERIFY(globe->markerCard()->isVisible());
    globe->markerCard()->flyButton()->click();
    globe->navigation()->finishAnimation();
    QVERIFY2(globe->camera()->range() < 5000.0,
             qPrintable(QString::number(globe->camera()->range())));
    QVERIFY(!globe->modelMarker(name, lonLat, pixel));
    QVERIFY(!globe->markerCard()->isVisible());
}

void TestGlobeRendererSwitch::markerWhenTheSceneIsBuiltBeforeTheModel()
{
    // As the app opens a file: the window, and with it the 3D Scene, exists before the model
    // loads, and the model's CRS reaches the canvas before its extent does.
    const QByteArray saved = qgetenv("SWMMVIS_MAP_RENDERER");
    qunsetenv("SWMMVIS_MAP_RENDERER");
    auto *ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
    auto *window = new SWMMVisProjectWindow(
        ws, fixture(QStringLiteral("implicit_backward_euler.inp")), nullptr);
    qputenv("SWMMVIS_MAP_RENDERER", saved);
    GlobeView *globe = window->globeView();
    QVERIFY(globe); // built by the constructor, before loadModel
    window->resize(900, 700);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    // Ask for the marker before the model is there, as the first frames do.
    QString name;
    QPointF lonLat;
    QPointF pixel;
    QVERIFY(!globe->modelMarker(name, lonLat, pixel));
    QList<QString> warnings, errors;
    QVERIFY(window->loadModel(warnings, errors));
    QTest::qWait(100);
    SceneCameraModel::State orbit;
    orbit.range = 1.42e7;
    orbit.mode = SceneCameraModel::Mode::Plan;
    QVERIFY(globe->camera()->setState(orbit));
    globe->setCameraOwned();
    QVERIFY(globe->modelMarker(name, lonLat, pixel));
    QTRY_VERIFY(globe->markerCard()->isVisible());
    delete window;
    delete ws;
}

QTEST_MAIN(TestGlobeRendererSwitch)
#include "test_globe_renderer_switch.moc"
