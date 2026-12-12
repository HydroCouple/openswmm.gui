/**
 * @file      test_mapsurface_tools.cpp
 * @brief     Every map tool runs on an IMapSurface, and MapCanvas is one (3D globe viewer, P1).
 *
 * Plan section 7, P1: tools reach a map view only through IMapSurface, so a second view (the
 * globe, P2) can host them unchanged. These cases construct each concrete tool on a fake surface
 * with a fixed affine transform and drive the base coordinate helpers through it, and check that
 * MapCanvas relays its signals through IMapSurface::notifier(). P4.5 (P4 sub-plan): every tool
 * also constructs on a GlobeView and round-trips its target pixel within 1 mm in plan view, and
 * the tools that place or move geometry say so (editsGeometry(): they offer the plan lock).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest>

#include "fakemapsurface.h"
#include "layers/featurelayer.h" // maptoolfeaturedraw.h needs the complete type
#include "layers/openswmmvislayer.h"
#include "map/mapcanvas.h"
#include "map/mapextent.h"
#include "map/mapsurfacenotifier.h"
#include "map/spatialreferencesystem.h"
#include "map/tools/maptool.h"
#include "map/tools/maptooladdgage.h"
#include "map/tools/maptooladdinletnode.h"
#include "map/tools/maptooladdlink.h"
#include "map/tools/maptooladdnode.h"
#include "map/tools/maptooladdsubcatchment.h"
#include "map/tools/maptooladdtext.h"
#include "map/tools/maptooladdvirtualnode.h"
#include "map/tools/maptoolfeaturedraw.h"
#include "map/tools/maptoolfeatureedit.h"
#include "map/tools/maptoolidentify.h"
#include "map/tools/maptoolmeasure.h"
#include "map/tools/maptoolmeshprofile.h"
#include "map/tools/maptoolmeshselectedge.h"
#include "map/tools/maptoolmeshselectvertex.h"
#include "map/tools/maptoolpan.h"
#include "map/tools/maptoolpick2dcells.h"
#include "map/tools/maptoolpicknode.h"
#include "map/tools/maptoolplotpick.h"
#include "map/tools/maptoolprofilemarker.h"
#include "map/tools/maptoolselect.h"
#include "map/tools/maptoolselectpolygon.h"
#include "map/tools/maptoolselectprofile.h"
#include "map/tools/maptoolzoom.h"
#include "scene/geoframe.h"
#include "scene/globeview.h"
#include "scene/scenecameramodel.h"

#include <cmath>
#include <functional>
#include <memory>
#include <vector>

namespace
{
using ToolFactory = std::function<OpenSWMMVisMapTool *(IMapSurface *)>;

struct ToolCase {
    const char *name;
    ToolFactory make;
    bool edits = false; ///< Places or moves geometry (P4.5: offers the plan lock in 3D).
};

/** @brief Every concrete tool class the app builds, on \p surface with neutral extra arguments.
 *  The move-node and edit-vertex tools are left out: no target compiles their sources. */
const std::vector<ToolCase> &toolCases()
{
    static const std::vector<ToolCase> cases = {
        {"AddGage", [](IMapSurface *s) { return new OpenSWMMVisMapToolAddGage(s); }, true},
        {"AddInletNode", [](IMapSurface *s) { return new OpenSWMMVisMapToolAddInletNode(s); },
         true},
        {"AddLink",
         [](IMapSurface *s) {
             return new OpenSWMMVisMapToolAddLink(s, 0, QStringLiteral("CONDUIT"));
         },
         true},
        {"AddNode",
         [](IMapSurface *s) {
             return new OpenSWMMVisMapToolAddNode(s, 0, QStringLiteral("JUNCTION"));
         },
         true},
        {"AddSubcatchment", [](IMapSurface *s) { return new OpenSWMMVisMapToolAddSubcatchment(s); },
         true},
        {"AddText", [](IMapSurface *s) { return new OpenSWMMVisMapToolAddText(s, nullptr); }, true},
        {"AddVirtualNode", [](IMapSurface *s) { return new OpenSWMMVisMapToolAddVirtualNode(s); },
         true},
        {"DrawPoint", [](IMapSurface *s) { return new OpenSWMMVisMapToolDrawPoint(s); }, true},
        {"DrawLine", [](IMapSurface *s) { return new OpenSWMMVisMapToolDrawLine(s); }, true},
        {"DrawPolygon", [](IMapSurface *s) { return new OpenSWMMVisMapToolDrawPolygon(s); }, true},
        {"AddHole", [](IMapSurface *s) { return new OpenSWMMVisMapToolAddHole(s); }, true},
        {"AddPart", [](IMapSurface *s) { return new OpenSWMMVisMapToolAddPart(s); }, true},
        {"EditFeatureVertex",
         [](IMapSurface *s) { return new OpenSWMMVisMapToolEditFeatureVertex(s); }, true},
        {"MoveFeature", [](IMapSurface *s) { return new OpenSWMMVisMapToolMoveFeature(s); }, true},
        {"Identify", [](IMapSurface *s) { return new OpenSWMMVisMapToolIdentify(s); }},
        {"Measure", [](IMapSurface *s) { return new OpenSWMMVisMapToolMeasure(s); }},
        {"MeshProfile", [](IMapSurface *s) { return new MapToolMeshProfile(s); }},
        {"MeshSelectEdge", [](IMapSurface *s) { return new MapToolMeshSelectEdge(s, nullptr); }},
        {"MeshSelectVertex",
         [](IMapSurface *s) { return new MapToolMeshSelectVertex(s, nullptr); }},
        {"Pan", [](IMapSurface *s) { return new OpenSWMMVisMapToolPan(s); }},
        {"Pick2DCells", [](IMapSurface *s) { return new MapToolPick2DCells(s, nullptr); }},
        {"PickNode", [](IMapSurface *s) { return new OpenSWMMVisMapToolPickNode(s); }},
        {"PlotPick", [](IMapSurface *s) { return new OpenSWMMVisMapToolPlotPick(s); }},
        {"ProfileMarker", [](IMapSurface *s) { return new MapToolProfileMarker(s); }},
        {"Select", [](IMapSurface *s) { return new OpenSWMMVisMapToolSelect(s); }},
        {"SelectPolygon", [](IMapSurface *s) { return new OpenSWMMVisMapToolSelectPolygon(s); }},
        {"SelectProfile", [](IMapSurface *s) { return new OpenSWMMVisMapToolSelectProfile(s); }},
        {"Zoom", [](IMapSurface *s) { return new OpenSWMMVisMapToolZoom(s); }},
    };
    return cases;
}
} // namespace

class TestMapSurfaceTools : public QObject
{
    Q_OBJECT

private slots:
    void toolsConstructOnASurface_data();
    void toolsConstructOnASurface();
    void toolCoordinateRoundTrip_data();
    void toolCoordinateRoundTrip();
    void canvasNotifierRelaysSignals();
    void toolsWorkOnTheGlobe_data();
    void toolsWorkOnTheGlobe();

private:
    static void addToolRows();
};

/** @brief One row per concrete tool class. */
void TestMapSurfaceTools::addToolRows()
{
    QTest::addColumn<int>("index");
    for (int i = 0; i < static_cast<int>(toolCases().size()); ++i)
        QTest::newRow(toolCases()[i].name) << i;
}

void TestMapSurfaceTools::toolsConstructOnASurface_data()
{
    addToolRows();
}

/** @brief Each tool is built on the fake surface and reports it as its view. */
void TestMapSurfaceTools::toolsConstructOnASurface()
{
    QFETCH(int, index);
    FakeMapSurface surface;
    std::unique_ptr<OpenSWMMVisMapTool> tool(toolCases()[index].make(&surface));
    QVERIFY(tool);
    QCOMPARE(tool->canvas(), static_cast<IMapSurface *>(&surface));
    QCOMPARE(tool->editsGeometry(), toolCases()[index].edits);
}

void TestMapSurfaceTools::toolCoordinateRoundTrip_data()
{
    addToolRows();
}

/** @brief The base coordinate helpers of each tool reach the surface and round-trip pixels. */
void TestMapSurfaceTools::toolCoordinateRoundTrip()
{
    QFETCH(int, index);
    FakeMapSurface surface;
    std::unique_ptr<OpenSWMMVisMapTool> tool(toolCases()[index].make(&surface));
    QVERIFY(tool);

    const int toMapBefore = surface.calls().count(QStringLiteral("toMapCoords"));
    const int toPixelBefore = surface.calls().count(QStringLiteral("toPixelCoords"));
    const QList<QPoint> pixels = {
        {0, 0},
        {FakeMapSurface::WidthPx - 1, 0},
        {0, FakeMapSurface::HeightPx - 1},
        {FakeMapSurface::WidthPx - 1, FakeMapSurface::HeightPx - 1},
        {FakeMapSurface::WidthPx / 2, FakeMapSurface::HeightPx / 2},
    };
    for (const QPoint &pixel : pixels) {
        double mapX = 0.0;
        double mapY = 0.0;
        tool->toMapCoords(pixel.x(), pixel.y(), mapX, mapY);
        const double expectedX = FakeMapSurface::XMin + pixel.x() * FakeMapSurface::MetersPerPixel;
        const double expectedY = FakeMapSurface::YMin + FakeMapSurface::HeightPx -
                                 pixel.y() * FakeMapSurface::MetersPerPixel;
        QVERIFY2(qAbs(mapX - expectedX) <= 1e-9 && qAbs(mapY - expectedY) <= 1e-9,
                 qPrintable(QStringLiteral("pixel (%1, %2) -> (%3, %4), expected (%5, %6)")
                                .arg(pixel.x())
                                .arg(pixel.y())
                                .arg(mapX, 0, 'f', 9)
                                .arg(mapY, 0, 'f', 9)
                                .arg(expectedX, 0, 'f', 9)
                                .arg(expectedY, 0, 'f', 9)));
        int px = -1;
        int py = -1;
        tool->toPixelCoords(mapX, mapY, px, py);
        QCOMPARE(QPoint(px, py), pixel);
    }
    QCOMPARE(surface.calls().count(QStringLiteral("toMapCoords")) - toMapBefore, pixels.size());
    QCOMPARE(surface.calls().count(QStringLiteral("toPixelCoords")) - toPixelBefore, pixels.size());
}

/** @brief MapCanvas is an IMapSurface whose notifier re-emits each of its ten signals. */
void TestMapSurfaceTools::canvasNotifierRelaysSignals()
{
    MapCanvas canvas;
    IMapSurface *surface = &canvas;
    QCOMPARE(surface->surfaceWidget(), static_cast<QWidget *>(&canvas));
    MapSurfaceNotifier *notifier = surface->notifier();
    QVERIFY(notifier);
    QCOMPARE(notifier->parent(), static_cast<QObject *>(&canvas));
    QCOMPARE(int(MapCanvas::Overlay), int(IMapSurface::Overlay));
    QCOMPARE(int(MapCanvas::Scene), int(IMapSurface::Scene));

    qRegisterMetaType<MapExtent>();
    qRegisterMetaType<OpenSWMMVisLayer *>();
    qRegisterMetaType<SpatialReferenceSystem *>();
    qRegisterMetaType<OpenSWMMVisMapTool *>();

    // The pointers are identities only: nothing connected to a bare canvas dereferences them
    // (MapCanvas does not connect to its own signals), and the spies only copy them.
    QObject style;
    auto *layer = reinterpret_cast<OpenSWMMVisLayer *>(quintptr(0x10));
    auto *srs = reinterpret_cast<SpatialReferenceSystem *>(quintptr(0x20));
    auto *tool = reinterpret_cast<OpenSWMMVisMapTool *>(quintptr(0x30));
    const MapExtent extent(1.0, 2.0, 3.0, 4.0);

    QSignalSpy styleSpy(notifier, &MapSurfaceNotifier::overlayStyleSelected);
    QSignalSpy extentSpy(notifier, &MapSurfaceNotifier::extentChanged);
    QSignalSpy scaleSpy(notifier, &MapSurfaceNotifier::scaleChanged);
    QSignalSpy srsSpy(notifier, &MapSurfaceNotifier::canvasSRSChanged);
    QSignalSpy addedSpy(notifier, &MapSurfaceNotifier::layerAdded);
    QSignalSpy removedSpy(notifier, &MapSurfaceNotifier::layerRemoved);
    QSignalSpy orderSpy(notifier, &MapSurfaceNotifier::layerOrderChanged);
    QSignalSpy sublayerSpy(notifier, &MapSurfaceNotifier::sublayerOrderChanged);
    QSignalSpy toolSpy(notifier, &MapSurfaceNotifier::activeToolChanged);
    QSignalSpy cursorSpy(notifier, &MapSurfaceNotifier::cursorPositionChanged);

    emit canvas.overlayStyleSelected(&style, QStringLiteral("Scale bar"));
    emit canvas.extentChanged(extent);
    emit canvas.scaleChanged(2500.0);
    emit canvas.canvasSRSChanged(srs);
    emit canvas.layerAdded(layer);
    emit canvas.layerRemoved(layer);
    emit canvas.layerOrderChanged();
    emit canvas.sublayerOrderChanged(layer);
    emit canvas.activeToolChanged(tool);
    emit canvas.cursorPositionChanged(500100.5, 6100200.25);

    QCOMPARE(styleSpy.count(), 1);
    QCOMPARE(styleSpy.at(0).at(0).value<QObject *>(), &style);
    QCOMPARE(styleSpy.at(0).at(1).toString(), QStringLiteral("Scale bar"));
    QCOMPARE(extentSpy.count(), 1);
    QCOMPARE(extentSpy.at(0).at(0).value<MapExtent>(), extent);
    QCOMPARE(scaleSpy.count(), 1);
    QCOMPARE(scaleSpy.at(0).at(0).toDouble(), 2500.0);
    QCOMPARE(srsSpy.count(), 1);
    QCOMPARE(srsSpy.at(0).at(0).value<SpatialReferenceSystem *>(), srs);
    QCOMPARE(addedSpy.count(), 1);
    QCOMPARE(addedSpy.at(0).at(0).value<OpenSWMMVisLayer *>(), layer);
    QCOMPARE(removedSpy.count(), 1);
    QCOMPARE(removedSpy.at(0).at(0).value<OpenSWMMVisLayer *>(), layer);
    QCOMPARE(orderSpy.count(), 1);
    QCOMPARE(sublayerSpy.count(), 1);
    QCOMPARE(sublayerSpy.at(0).at(0).value<OpenSWMMVisLayer *>(), layer);
    QCOMPARE(toolSpy.count(), 1);
    QCOMPARE(toolSpy.at(0).at(0).value<OpenSWMMVisMapTool *>(), tool);
    QCOMPARE(cursorSpy.count(), 1);
    QCOMPARE(cursorSpy.at(0).at(0).toDouble(), 500100.5);
    QCOMPARE(cursorSpy.at(0).at(1).toDouble(), 6100200.25);
}

void TestMapSurfaceTools::toolsWorkOnTheGlobe_data()
{
    addToolRows();
}

/** @brief P4.5: each tool runs on a GlobeView: its target pixel round-trips within 1 mm. */
void TestMapSurfaceTools::toolsWorkOnTheGlobe()
{
    QFETCH(int, index);
    MapCanvas canvas;
    canvas.setCanvasSRS(SpatialReferenceSystem::fromAuthCode(QStringLiteral("EPSG"), 3857), true);
    openswmmvis::scene::GlobeView globe(&canvas);
    QVERIFY(globe.frame() && globe.frame()->isGlobe());
    constexpr double kX = 1161400.0; // EPSG:3857, Denmark
    constexpr double kY = 7430000.0;
    openswmmvis::scene::Vec3d target;
    QVERIFY(globe.frame()->canvasToWorld(kX, kY, 0.0, target));
    openswmmvis::scene::SceneCameraModel *camera = globe.camera();
    camera->setViewportSize({400, 300});
    camera->setMode(openswmmvis::scene::SceneCameraModel::Mode::Plan);
    camera->lookAt(target, 600.0, 0.0, 0.0);

    std::unique_ptr<OpenSWMMVisMapTool> tool(toolCases()[index].make(&globe));
    QVERIFY(tool);
    QCOMPARE(tool->canvas(), static_cast<IMapSurface *>(&globe));
    double mapX = 0.0;
    double mapY = 0.0;
    tool->toMapCoords(200, 150, mapX, mapY);
    QVERIFY2(std::hypot(mapX - kX, mapY - kY) < 1e-3,
             qPrintable(QStringLiteral("the target pixel is (%1, %2)")
                            .arg(mapX, 0, 'f', 4)
                            .arg(mapY, 0, 'f', 4)));
    int px = -1;
    int py = -1;
    tool->toPixelCoords(kX, kY, px, py);
    QVERIFY2(std::abs(px - 200) <= 1 && std::abs(py - 150) <= 1,
             qPrintable(QStringLiteral("the target maps to %1,%2").arg(px).arg(py)));
}

QTEST_MAIN(TestMapSurfaceTools)
#include "test_mapsurface_tools.moc"
