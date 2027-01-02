// Owner 2026-12-10 (P2..P5, workplan 3D_MESH_GEOMETRY_SELECTION_RESULTS_2026-12-10.md): picking
// the 2D mesh's edges, vertices and cells with the selection tools, without an engine or results:
// the edge tool through a progressive load (P2), then the clicked side of an interior edge (P3),
// grid-backed picks (P1) with their timing probe (P0), and the pixel footprint (P5).

/**
 * @file      test_meshpick.cpp
 * @brief     Tests for picking the 2D mesh's cells, vertices and edges with the selection tools.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest/QtTest>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QQmlEngine>
#include <QSignalSpy>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <random>

#include "core/preferencesmanager.h"
#include "layers/swmm2dmeshlayer.h"
#include "map/mapcanvas.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "map/swmm2dresultsqsgrenderer.h"
#include "map/swmmlayerqsgrenderer.h"
#include "map/tools/maptoolmeshselectedge.h"
#include "map/tools/maptoolmeshselectvertex.h"
#include "mesh/meshcellgeom.h"
#include "mesh/meshobjectref.h"
#include "selection/selectionmanager.h"
#include "ui/toolbars/mesheditingtoolbar.h"

namespace
{
/*! The selection journey's fixture: two triangles and a quad in a 30 x 10 strip, heights 0.
 *  Cell 0 {0,1,2}, cell 1 {0,2,3}, cell 2 {1,4,5,2}. Edge k of a cell joins its vertices k+1 and
 *  k+2 (mesh::edgeEndpoints): the bottom edge (0,1) is cell 0's edge 2, the top (2,3) cell 1's
 *  edge 0, the right (4,5) cell 2's edge 0 and the bottom right (1,4) cell 2's edge 3. */
mesh::MeshResult strip()
{
    mesh::MeshResult mesh;
    for (const QPointF p : {QPointF(0, 0), QPointF(10, 0), QPointF(10, 10), QPointF(0, 10),
                            QPointF(30, 0), QPointF(30, 10)})
        mesh.vertices.append({p, 0.0});
    mesh.triangles = {{0, 1, 2}, {0, 2, 3}, {1, 4, 5, 2}};
    return mesh;
}

/*! Owner 2026-12-10 (P0): a 240 x 240 grid of unit squares, each two triangles, as
 *  test_meshasyncload.cpp builds its 200 x 200: 58,081 vertices, 115,200 cells. */
mesh::MeshResult grid240()
{
    mesh::MeshResult m;
    const int n = 240;
    m.vertices.reserve((n + 1) * (n + 1));
    for (int r = 0; r <= n; ++r)
        for (int c = 0; c <= n; ++c) {
            mesh::MeshVertex v;
            v.xy = QPointF(c, r);
            v.z = 0.02 * c + 0.3 * std::sin(r * 0.2);
            m.vertices.append(v);
        }
    m.triangles.reserve(n * n * 2);
    for (int r = 0; r < n; ++r)
        for (int c = 0; c < n; ++c) {
            const int v00 = r * (n + 1) + c, v10 = v00 + 1;
            const int v01 = v00 + n + 1, v11 = v01 + 1;
            mesh::MeshTriangle t1;
            t1.v0 = v00;
            t1.v1 = v10;
            t1.v2 = v11;
            mesh::MeshTriangle t2;
            t2.v0 = v00;
            t2.v1 = v11;
            t2.v2 = v01;
            m.triangles.append(t1);
            m.triangles.append(t2);
        }
    m.ok = true;
    return m;
}

/*! A vertex's scene point: the layer draws map y negated (SWMM2DMeshLayer::rebuildSceneGeometry). */
QPointF scenePoint(const mesh::MeshResult &m, int vertex)
{
    return QPointF(m.vertices[vertex].xy.x(), -m.vertices[vertex].xy.y());
}

/*! Squared distance from (sx, sy) to the segment ab. */
double segmentDistanceSq(const QPointF &a, const QPointF &b, double sx, double sy)
{
    const double dx = b.x() - a.x();
    const double dy = b.y() - a.y();
    const double lenSq = dx * dx + dy * dy;
    double u = lenSq > 0.0 ? ((sx - a.x()) * dx + (sy - a.y()) * dy) / lenSq : 0.0;
    u = qBound(0.0, u, 1.0);
    const double ex = sx - (a.x() + u * dx);
    const double ey = sy - (a.y() + u * dy);
    return ex * ex + ey * ey;
}

/*! Owner 2026-12-10 (P1): the pick the scan over every vertex gave (the layer's before P1): the
 *  nearest within \p tolScene of scene point (sx, sy), the later index among equals, -1 for none. */
int bruteVertex(const mesh::MeshResult &m, double sx, double sy, double tolScene)
{
    int best = -1;
    double bestSq = tolScene * tolScene;
    for (int i = 0; i < m.vertices.size(); ++i) {
        const QPointF p = scenePoint(m, i);
        const double dx = p.x() - sx;
        const double dy = p.y() - sy;
        const double d2 = dx * dx + dy * dy;
        if (d2 <= bestSq) {
            bestSq = d2;
            best = i;
        }
    }
    return best;
}

/*! The nearest edges within a tolerance of a scene point: their squared distance and every
 *  (cell, local) slot at it (a tie at a shared vertex lists several edges, an interior edge
 *  both its halves). */
struct EdgeHits {
    double d2 = std::numeric_limits<double>::infinity();
    QVector<int> found; ///< "slots" is Qt's keyword
};

/*! Owner 2026-12-10 (P1): the scan over every cell's edges (the layer's before P1), kept as the
 *  reference; \p wanted(slot) filters (boundary edges only). */
EdgeHits bruteEdges(const mesh::MeshResult &m, double sx, double sy, double tolScene,
                    const std::function<bool(int)> &wanted)
{
    EdgeHits hits;
    const double tolSq = tolScene * tolScene;
    for (int t = 0; t < m.triangles.size(); ++t) {
        const mesh::MeshTriangle &tri = m.triangles[t];
        const int nv = tri.vertexCount();
        for (int e = 0; e < nv; ++e) {
            const int flat = mesh::edgeSlot(t, e);
            if (!wanted(flat))
                continue;
            int va = -1, vb = -1;
            mesh::edgeEndpoints(tri, e, va, vb);
            const QPointF a = scenePoint(m, va);
            const QPointF b = scenePoint(m, vb);
            // A cheap box test first: the grid of 115,200 cells is scanned thousands of times.
            if (std::min(a.x(), b.x()) > sx + tolScene || std::max(a.x(), b.x()) < sx - tolScene ||
                std::min(a.y(), b.y()) > sy + tolScene || std::max(a.y(), b.y()) < sy - tolScene)
                continue;
            const double d2 = segmentDistanceSq(a, b, sx, sy);
            if (d2 > tolSq)
                continue;
            if (d2 < hits.d2 - 1e-12) {
                hits.d2 = d2;
                hits.found = {flat};
            } else if (std::abs(d2 - hits.d2) <= 1e-12) {
                hits.found.append(flat);
            }
        }
    }
    return hits;
}

/*! The undirected vertex pair of edge slot \p flat of \p m. */
QPair<int, int> edgePair(const mesh::MeshResult &m, int flat)
{
    int a = -1, b = -1;
    mesh::edgeEndpoints(m.triangles[mesh::slotCell(flat)], mesh::slotLocal(flat), a, b);
    return qMakePair(std::min(a, b), std::max(a, b));
}

/*! \p count scene points over \p m: 70 % pseudo-random within 3 units of its box, 15 % exactly
 *  at vertices, 15 % at edge midpoints; the same for the same \p seed. */
QVector<QPointF> samplePoints(const mesh::MeshResult &m, int count, unsigned seed)
{
    QPointF low = scenePoint(m, 0);
    QPointF high = low;
    for (int i = 1; i < m.vertices.size(); ++i) {
        const QPointF p = scenePoint(m, i);
        low = QPointF(std::min(low.x(), p.x()), std::min(low.y(), p.y()));
        high = QPointF(std::max(high.x(), p.x()), std::max(high.y(), p.y()));
    }
    const QRectF box(low - QPointF(3.0, 3.0), high + QPointF(3.0, 3.0));
    std::mt19937 gen(seed);
    std::uniform_real_distribution<double> x(box.left(), box.right());
    std::uniform_real_distribution<double> y(box.top(), box.bottom());
    QVector<QPointF> out;
    out.reserve(count);
    const int exact = count * 15 / 100;
    for (int i = 0; i < count - 2 * exact; ++i)
        out.append(QPointF(x(gen), y(gen)));
    for (int i = 0; i < exact; ++i)
        out.append(scenePoint(m, int((qint64(i) * 7919) % m.vertices.size())));
    for (int i = 0; i < exact; ++i) {
        const mesh::MeshTriangle &tri = m.triangles[int((qint64(i) * 6151) % m.triangles.size())];
        int a = -1, b = -1;
        mesh::edgeEndpoints(tri, i % tri.vertexCount(), a, b);
        out.append(0.5 * (scenePoint(m, a) + scenePoint(m, b)));
    }
    return out;
}

/*! A mesh layer alone on a 700 x 400 canvas (a Canvas) with a Tool active; events in canvas
 *  pixels, 17.5 per unit. */
template <class Tool, class Canvas = MapCanvas> struct Bench {
    SWMM2DMeshLayer layer;
    Canvas canvas;
    SelectionManager selection;
    Tool tool{&canvas, &selection};

    explicit Bench(bool deferHeavyGeometry)
        : layer(strip(), QStringLiteral("strip.2dm"), nullptr, deferHeavyGeometry)
    {
        canvas.resize(700, 400);
        canvas.addLayer(&layer, false);
        canvas.setExtent(MapExtent(-5, -5, 35, 15), false);
        tool.activate();
    }
    ~Bench()
    {
        tool.deactivate();
        canvas.takeLayer(0, false);
    }
    QPointF at(double x, double y) const
    {
        int px = 0;
        int py = 0;
        canvas.toPixelCoords(x, y, px, py);
        return QPointF(px, py);
    }
    void send(QEvent::Type type, const QPointF &p, Qt::MouseButton button,
              Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        const Qt::MouseButton pressed = type == QEvent::MouseMove ? Qt::NoButton : button;
        const Qt::MouseButtons held = type == QEvent::MouseButtonRelease ? Qt::NoButton : button;
        QMouseEvent event(type, p, p, pressed, held, modifiers);
        if (type == QEvent::MouseButtonPress)
            tool.mousePressEvent(&event);
        else if (type == QEvent::MouseMove)
            tool.mouseMoveEvent(&event);
        else
            tool.mouseReleaseEvent(&event);
    }
    void click(const QPointF &p, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        send(QEvent::MouseButtonPress, p, Qt::LeftButton, modifiers);
        send(QEvent::MouseButtonRelease, p, Qt::LeftButton, modifiers);
    }
    void box(const QPointF &from, const QPointF &to)
    {
        send(QEvent::MouseButtonPress, from, Qt::LeftButton);
        send(QEvent::MouseMove, to, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, to, Qt::LeftButton);
    }
    [[nodiscard]] SWMMObjectRef edge(int cell, int local) const
    {
        return mesh::MeshObjectRef::edge(layer.sourcePath(), cell, local);
    }
    [[nodiscard]] SWMMObjectRef vertex(int index) const
    {
        return mesh::MeshObjectRef::vertex(layer.sourcePath(), index);
    }
};
using EdgeBench = Bench<MapToolMeshSelectEdge>;
using VertexBench = Bench<MapToolMeshSelectVertex>;

/*! Owner 2026-12-10 (P5): a canvas whose pixels span 4x more map y than map x (about y = 0), as a
 *  tilted 3D view's do: the tools must measure their pixel tolerance along the larger footprint.
 *  Pixel positions (toPixelCoords) stay the canvas's own, so a click sent at the plain canvas's
 *  pixel for (x, y) lands on the stretched map point (x, 4 y). */
class StretchedCanvas : public MapCanvas
{
public:
    using MapCanvas::MapCanvas;
    void toMapCoords(int px, int py, double &mapX, double &mapY) const override
    {
        MapCanvas::toMapCoords(px, py, mapX, mapY);
        mapY *= 4.0;
    }
};
} // namespace

class TestMeshPick : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanup();
    void boundaryPickDuringLoadKeepsSelectionAndSaysWhy();
    void interiorEdgePickReturnsTheClickedSide();
    void boundaryEdgePickOutsideTheMesh();
    void boxCrossingAnEdgeSelectsItWithoutItsMidpoint();
    void boxOnAnInteriorEdgeSelectsBothHalves();
    void toleranceFollowsPreferences();
    void anisotropicSurfaceUsesTheLargerFootprint();
    void pickPerf();
    void selectionRoundTrip();
    void vertexPickMatchesBruteForce();
    void edgePickMatchesBruteForce();
    void picksWorkDuringProgressiveLoad();

private:
    int m_clickTolerancePx = 16; ///< The preference before the tests (P5), restored by cleanup().
};

void TestMeshPick::initTestCase()
{
    // No main.cpp here: mirror its QML registration before a canvas is constructed.
    qmlRegisterType<SWMMLayerQSGRenderer>("OpenSWMM", 1, 0, "SWMMLayerQSGRenderer");
    qmlRegisterType<SWMM2DMeshQSGRenderer>("OpenSWMM", 1, 0, "SWMM2DMeshQSGRenderer");
    qmlRegisterType<SWMM2DResultsQSGRenderer>("OpenSWMM", 1, 0, "SWMM2DResultsQSGRenderer");
    QVERIFY(QFile::exists(QStringLiteral(":/openswmm/qml/swmmlayer.qml")));
    m_clickTolerancePx = PreferencesManager::instance()->clickTolerancePx();
}

void TestMeshPick::cleanup()
{
    PreferencesManager::instance()->setClickTolerancePx(m_clickTolerancePx);
}

void TestMeshPick::boundaryPickDuringLoadKeepsSelectionAndSaysWhy()
{
    // Owner 2026-12-10 (P2, "does not even select sometimes"): a progressive load has no
    // boundary flags until its heavy geometry lands, so a boundary-only pick found nothing and,
    // in Replace mode, cleared the selection. It now keeps the selection and says why; the same
    // picks select once the load is complete.
    EdgeBench b(/*deferHeavyGeometry=*/true);
    QVERIFY(!b.layer.sceneGeometryComplete());
    b.tool.setBoundaryOnly(true);
    QSignalSpy status(&b.tool, &MapToolMeshSelectEdge::statusMessageChanged);
    const auto lastMessage = [&] {
        return status.isEmpty() ? QString() : status.last().at(0).toString();
    };
    const auto saysLoading = [&] {
        return lastMessage().contains(QStringLiteral("finishes loading"));
    };
    const auto said = [&](const char *when) {
        return QStringLiteral("after the %1: \"%2\"").arg(QLatin1String(when), lastMessage());
    };
    const SWMMObjectRef top = b.edge(1, 0);
    b.selection.select(top, SelectionManager::Replace);
    const QSet<SWMMObjectRef> kept{top};
    const QPointF bottom = b.at(5.0, 0.0);
    const QPointF right = b.at(30.0, 5.0);

    // A click on the bottom boundary edge: the selection stays, the status bar says why.
    b.click(bottom);
    QVERIFY2(b.selection.selection() == kept,
             "the boundary click during the load changed the selection");
    QVERIFY2(saysLoading(), qPrintable(said("click")));
    // A box over the mesh: the same.
    status.clear();
    b.box(b.at(-2.0, -2.0), b.at(32.0, 12.0));
    QVERIFY2(b.selection.selection() == kept, "the box during the load changed the selection");
    QVERIFY2(saysLoading(), qPrintable(said("box")));
    // A Ctrl-click (a boundary path): the same, not "requires boundary edges".
    status.clear();
    b.click(bottom, Qt::ControlModifier);
    QVERIFY2(b.selection.selection() == kept,
             "the path click during the load changed the selection");
    QVERIFY2(saysLoading(), qPrintable(said("path click")));
    // A right click (the edge menu): the same, and no menu.
    status.clear();
    b.send(QEvent::MouseButtonPress, bottom, Qt::RightButton);
    QVERIFY2(b.selection.selection() == kept,
             "the right click during the load changed the selection");
    QVERIFY2(saysLoading(), qPrintable(said("right click")));
    // Interior edges wait for no flags: with every edge pickable (A), the diagonal is selected.
    b.tool.setBoundaryOnly(false);
    status.clear();
    b.click(b.at(5.0, 5.0));
    QCOMPARE(b.selection.selection().size(), 1);
    QString key;
    int cell = -1;
    int local = -1;
    QVERIFY(mesh::MeshObjectRef::parseEdge(*b.selection.selection().cbegin(), &key, &cell, &local));
    QVERIFY2(cell == 0 || cell == 1,
             qPrintable(QStringLiteral("the diagonal is in cell 0 or 1, not %1").arg(cell)));
    QVERIFY(status.isEmpty());
    b.tool.setBoundaryOnly(true);
    b.selection.select(top, SelectionManager::Replace);

    // The load finishes: the same picks select.
    QSignalSpy ready(&b.layer, &SWMM2DMeshLayer::sceneGeometryReady);
    b.layer.finishSceneGeometryAsync();
    QVERIFY2(ready.wait(20000), "the deferred geometry did not finish in 20 s");
    QVERIFY(b.layer.sceneGeometryComplete());
    status.clear();
    b.click(bottom);
    QVERIFY2(b.selection.selection() == QSet<SWMMObjectRef>{b.edge(0, 2)},
             "the click after the load did not select the bottom edge");
    QVERIFY(status.isEmpty());
    // Ctrl-click the right edge: the boundary path along the bottom joins them.
    b.click(right, Qt::ControlModifier);
    QVERIFY2(b.selection.selection().contains(b.edge(2, 3)) &&
                 b.selection.selection().contains(b.edge(2, 0)),
             qPrintable(QStringLiteral("the path: %1 edges, %2")
                            .arg(b.selection.selection().size())
                            .arg(said("path click"))));
    QVERIFY(!saysLoading());
    // A box over the mesh: its six boundary edges.
    b.box(b.at(-2.0, -2.0), b.at(32.0, 12.0));
    QCOMPARE(b.selection.selection().size(), 6);
}

void TestMeshPick::interiorEdgePickReturnsTheClickedSide()
{
    // Owner 2026-12-10 (P3): the diagonal (0,2) is cell 0's edge 1 and cell 1's edge 2; the half in
    // the clicked cell is the one a boundary condition or a flux plot means. The layer's scene is
    // the canvas CRS with y down: scene y is map y negated.
    EdgeBench b(/*deferHeavyGeometry=*/false);
    QVERIFY(b.layer.sceneGeometryComplete());
    QCOMPARE(b.layer.pickCellAt(QPointF(5.05, -4.95)), 0);
    QCOMPARE(b.layer.pickCellAt(QPointF(4.95, -5.05)), 1);
    const double pixelsPerUnit = 17.5; // 8 px of tolerance = 0.46 units
    // 0.05 inside cell 0 (below the diagonal), then inside cell 1.
    QCOMPARE(b.layer.pickEdgeAt(5.05, -4.95, 8.0, pixelsPerUnit, false), mesh::edgeSlot(0, 1));
    QCOMPARE(b.layer.pickEdgeAt(4.95, -5.05, 8.0, pixelsPerUnit, false), mesh::edgeSlot(1, 2));
    // Through the tool, in canvas pixels: the side the click is on.
    b.click(b.at(5.2, 4.8));
    QCOMPARE(b.selection.selection(), QSet<SWMMObjectRef>{b.edge(0, 1)});
    b.click(b.at(4.8, 5.2));
    QCOMPARE(b.selection.selection(), QSet<SWMMObjectRef>{b.edge(1, 2)});
}

void TestMeshPick::boundaryEdgePickOutsideTheMesh()
{
    // A click just outside the mesh within tolerance of a boundary edge picks that edge: no cell
    // under the click, so no side to prefer; far from every edge, nothing.
    EdgeBench b(/*deferHeavyGeometry=*/false);
    const double pixelsPerUnit = 17.5;
    QCOMPARE(b.layer.pickCellAt(QPointF(5.0, 0.2)), -1);
    QCOMPARE(b.layer.pickEdgeAt(5.0, 0.2, 8.0, pixelsPerUnit, false), mesh::edgeSlot(0, 2));
    QCOMPARE(b.layer.pickEdgeAt(5.0, 0.2, 8.0, pixelsPerUnit, true), mesh::edgeSlot(0, 2));
    QCOMPARE(b.layer.pickEdgeAt(5.0, 3.0, 8.0, pixelsPerUnit, false), -1);
    b.click(b.at(5.0, -0.2));
    QCOMPARE(b.selection.selection(), QSet<SWMMObjectRef>{b.edge(0, 2)});
}

void TestMeshPick::boxCrossingAnEdgeSelectsItWithoutItsMidpoint()
{
    // Owner 2026-12-10 (P4): the box takes every edge it meets, not the edges whose midpoint it
    // holds: a box across the bottom edge (0,1) away from its midpoint (5,0).
    EdgeBench b(/*deferHeavyGeometry=*/false);
    b.box(b.at(2.0, -0.5), b.at(3.0, 0.5));
    QCOMPARE(b.selection.selection(), QSet<SWMMObjectRef>{b.edge(0, 2)});
    // Boundary edges only: the same edge; a box on no edge clears.
    b.tool.setBoundaryOnly(true);
    b.box(b.at(2.0, -0.5), b.at(3.0, 0.5));
    QCOMPARE(b.selection.selection(), QSet<SWMMObjectRef>{b.edge(0, 2)});
    b.box(b.at(12.0, 2.0), b.at(14.0, 4.0));
    QVERIFY(b.selection.selection().isEmpty());
}

void TestMeshPick::boxOnAnInteriorEdgeSelectsBothHalves()
{
    // The diagonal (0,2) is cell 0's edge 1 and cell 1's edge 2: a box across it takes both halves,
    // as the midpoint rule did; boundary edges only, neither.
    EdgeBench b(/*deferHeavyGeometry=*/false);
    b.box(b.at(4.0, 4.5), b.at(6.0, 5.5));
    QCOMPARE(b.selection.selection(), (QSet<SWMMObjectRef>{b.edge(0, 1), b.edge(1, 2)}));
    b.tool.setBoundaryOnly(true);
    b.box(b.at(4.0, 4.5), b.at(6.0, 5.5));
    QVERIFY(b.selection.selection().isEmpty());
}

void TestMeshPick::toleranceFollowsPreferences()
{
    // Owner 2026-12-10 (P5): the mesh tools pick within the Selection preference's click tolerance
    // (Tools > Preferences, default 16 px) like the network tools, floored at their own 12 px
    // (vertex) and 8 px (edge); not within those constants alone. 17.5 px per unit here; a miss in
    // Replace mode clears the selection.
    auto *prefs = PreferencesManager::instance();
    {
        VertexBench b(/*deferHeavyGeometry=*/false);
        prefs->setClickTolerancePx(40); // 2.29 units
        b.click(b.at(0.0, 2.0));        // 35 px from vertex 0
        QCOMPARE(b.selection.selection(), QSet<SWMMObjectRef>{b.vertex(0)});
        prefs->setClickTolerancePx(4); // under the 12 px floor
        b.click(b.at(0.0, 0.8));       // 14 px: outside the floor
        QVERIFY2(b.selection.selection().isEmpty(),
                 "a click 14 px from vertex 0 selected it under a 4 px preference (12 px floor)");
        b.click(b.at(0.0, 0.5)); // 8.75 px: inside the floor
        QCOMPARE(b.selection.selection(), QSet<SWMMObjectRef>{b.vertex(0)});
    }
    {
        EdgeBench b(/*deferHeavyGeometry=*/false);
        prefs->setClickTolerancePx(40);
        b.click(b.at(20.0, 2.0)); // 35 px above the bottom right edge (1,4): cell 2's edge 3
        QCOMPARE(b.selection.selection(), QSet<SWMMObjectRef>{b.edge(2, 3)});
        prefs->setClickTolerancePx(4); // under the 8 px floor
        b.click(b.at(20.0, 0.6));      // 10.5 px: outside the floor
        QVERIFY2(b.selection.selection().isEmpty(),
                 "a click 10.5 px from the bottom edge selected it under a 4 px preference");
        b.click(b.at(20.0, 0.3)); // 5.25 px: inside the floor
        QCOMPARE(b.selection.selection(), QSet<SWMMObjectRef>{b.edge(2, 3)});
    }
}

void TestMeshPick::anisotropicSurfaceUsesTheLargerFootprint()
{
    // Owner 2026-12-10 (P5): a pixel's scene footprint differs along x and y under a tilted 3D
    // view; the tolerance is in pixels, so the tools convert it with the larger footprint (as the
    // network select tool does), not with the x footprint alone. Here a pixel spans 4x more map y
    // than map x: 16 px reach 3.66 units up from vertex 0 and from the bottom edge, not 0.91.
    PreferencesManager::instance()->setClickTolerancePx(16);
    {
        Bench<MapToolMeshSelectVertex, StretchedCanvas> b(/*deferHeavyGeometry=*/false);
        b.click(b.at(0.0, 0.8)); // 14 px up: 3.2 stretched units from vertex 0
        QCOMPARE(b.selection.selection(), QSet<SWMMObjectRef>{b.vertex(0)});
        b.click(b.at(0.0, 1.2)); // 21 px: 4.8 units, outside 16 px either way
        QVERIFY2(b.selection.selection().isEmpty(), "21 px from vertex 0 is within 16 px");
    }
    {
        Bench<MapToolMeshSelectEdge, StretchedCanvas> b(/*deferHeavyGeometry=*/false);
        b.click(b.at(20.0, 0.8)); // 3.2 stretched units above the bottom right edge, in cell 2
        QCOMPARE(b.selection.selection(), QSet<SWMMObjectRef>{b.edge(2, 3)});
        b.click(b.at(20.0, 1.2));
        QVERIFY2(b.selection.selection().isEmpty(), "21 px from the bottom edge is within 16 px");
    }
}

void TestMeshPick::pickPerf()
{
    // Owner 2026-12-10 (P0): on the 240 x 240 grid a vertex, cell or edge pick takes at most
    // 30 us on average (10,000 vertex and cell picks, 2,000 edge picks, pseudo-random points
    // inside the mesh, 12 px of tolerance at 20 px per unit). The scans over every vertex and
    // every cell's edges took far longer (P1 moves them onto the paint grids); the cell pick was
    // already grid-backed. The means go to tests/output/globe3d/p10/p0/pick-timing.json.
    const mesh::MeshResult m = grid240();
    SWMM2DMeshLayer layer(m, QStringLiteral("grid.2dm"));
    QVERIFY(layer.sceneGeometryComplete());
    constexpr double kPxPerUnit = 20.0;
    constexpr double kTolPx = 12.0;
    constexpr int kVertexPicks = 10000;
    constexpr int kCellPicks = 10000;
    constexpr int kEdgePicks = 2000;
    // GitHub's shared machines set CI and take about twice as long; the scans miss 60 us too.
    const double kMaxMicros = qEnvironmentVariableIsSet("CI") ? 60.0 : 30.0;
    std::mt19937 gen(2026u);
    std::uniform_real_distribution<double> inside(0.5, 239.5);
    const auto points = [&](int count) {
        QVector<QPointF> out;
        out.reserve(count);
        for (int i = 0; i < count; ++i)
            out.append(QPointF(inside(gen), -inside(gen)));
        return out;
    };
    // The fastest of five passes over the same points: another program can only slow a pass.
    const auto meanMicros = [](const QVector<QPointF> &at, const auto &pick) {
        qint64 fastest = std::numeric_limits<qint64>::max();
        for (int pass = 0; pass < 5; ++pass) {
            QElapsedTimer timer;
            timer.start();
            for (const QPointF &p : at)
                pick(p);
            fastest = std::min(fastest, timer.nsecsElapsed());
        }
        return double(fastest) / 1000.0 / double(at.size());
    };
    qint64 hits = 0;
    const double vertexMicros = meanMicros(points(kVertexPicks), [&](const QPointF &p) {
        hits += layer.pickVertexAt(p.x(), p.y(), kTolPx, kPxPerUnit) >= 0;
    });
    const double cellMicros = meanMicros(
        points(kCellPicks), [&](const QPointF &p) { hits += layer.pickCellAt(p) >= 0; });
    const double edgeMicros = meanMicros(points(kEdgePicks), [&](const QPointF &p) {
        hits += layer.pickEdgeAt(p.x(), p.y(), kTolPx, kPxPerUnit, false) >= 0;
    });
    QVERIFY(hits > 0);

    const QJsonObject timing{{QStringLiteral("mesh"), QStringLiteral("240 x 240 grid")},
                             {QStringLiteral("vertices"), m.vertices.size()},
                             {QStringLiteral("cells"), m.triangles.size()},
                             {QStringLiteral("tolerancePx"), kTolPx},
                             {QStringLiteral("pxPerUnit"), kPxPerUnit},
                             {QStringLiteral("limitMicros"), kMaxMicros},
                             {QStringLiteral("vertexPicks"), kVertexPicks},
                             {QStringLiteral("cellPicks"), kCellPicks},
                             {QStringLiteral("edgePicks"), kEdgePicks},
                             {QStringLiteral("vertexPickMicros"), vertexMicros},
                             {QStringLiteral("cellPickMicros"), cellMicros},
                             {QStringLiteral("edgePickMicros"), edgeMicros}};
    const QString folder =
        QDir::cleanPath(QFileInfo(QString::fromUtf8(__FILE__))
                            .dir()
                            .filePath(QStringLiteral("../output/globe3d/p10/p0")));
    QVERIFY(QDir().mkpath(folder));
    QFile json(folder + QStringLiteral("/pick-timing.json"));
    QVERIFY2(json.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(json.fileName()));
    json.write(QJsonDocument(timing).toJson());
    json.close();

    const auto within = [&](const char *kind, double micros) {
        return QStringLiteral("a %1 pick takes %2 us on average, over %3 (%4)")
            .arg(QLatin1String(kind))
            .arg(micros, 0, 'f', 1)
            .arg(kMaxMicros)
            .arg(json.fileName());
    };
    QVERIFY2(vertexMicros <= kMaxMicros, qPrintable(within("vertex", vertexMicros)));
    QVERIFY2(edgeMicros <= kMaxMicros, qPrintable(within("edge", edgeMicros)));
    QVERIFY2(cellMicros <= kMaxMicros, qPrintable(within("cell", cellMicros)));
}

void TestMeshPick::selectionRoundTrip()
{
    // Owner 2026-12-10 (P0): 5,000 cells selected at once reach the mesh's highlight through the
    // Mesh 2D ribbon (its SelectionManager bridge) in under 50 ms and at most three repaints (one
    // per highlight set): the 2D listeners need no change for the grid-backed picks.
    MapCanvas canvas;
    auto *layer = new SWMM2DMeshLayer(grid240(), QStringLiteral("grid.2dm")); // the canvas's
    canvas.addLayer(layer, false);
    SelectionManager selection;
    MeshEditingToolbar toolbar(QStringLiteral("Mesh 2D"));
    toolbar.rebindCanvas(&canvas);
    toolbar.rebindSelectionManager(&selection);
    QSet<SWMMObjectRef> cells;
    for (int i = 0; i < 5000; ++i)
        cells.insert(mesh::MeshObjectRef::cell(layer->sourcePath(), i * 23));
    QSignalSpy repaints(layer, &SWMM2DMeshLayer::repaintRequested);
    QElapsedTimer timer;
    timer.start();
    selection.select(cells, SelectionManager::Replace);
    const double millis = double(timer.nsecsElapsed()) / 1.0e6;
    QCOMPARE(int(layer->highlightedTriangles().size()), 5000);
    QVERIFY2(millis < 50.0,
             qPrintable(QStringLiteral("5,000 cells took %1 ms to reach the mesh").arg(millis)));
    QVERIFY2(repaints.count() <= 3,
             qPrintable(QStringLiteral("%1 repaints for one selection").arg(repaints.count())));
}

void TestMeshPick::vertexPickMatchesBruteForce()
{
    // Owner 2026-12-10 (P1): the grid-backed vertex pick returns what the scan over every vertex
    // did (the nearest within the tolerance, the later index among equals): 1,000 points over the
    // 240 x 240 grid and 1,000 over the strip, up to 3 units beyond their edges, at vertices and at
    // edge midpoints, with tolerances from a third of a cell to three cells.
    for (const bool big : {true, false}) {
        const mesh::MeshResult m = big ? grid240() : strip();
        SWMM2DMeshLayer layer(m, QStringLiteral("brute.2dm"));
        QVERIFY(layer.sceneGeometryComplete());
        const QVector<QPointF> points = samplePoints(m, 1000, big ? 2026u : 2027u);
        int hits = 0;
        for (const QPointF &p : points)
            for (const double tol : {0.3, 0.6, 1.5, 3.0}) {
                const int expected = bruteVertex(m, p.x(), p.y(), tol);
                const int picked = layer.pickVertexAt(p.x(), p.y(), tol, 1.0);
                hits += expected >= 0;
                QVERIFY2(picked == expected,
                         qPrintable(QStringLiteral("%1 at (%2, %3) within %4: vertex %5, not %6")
                                        .arg(QLatin1String(big ? "grid" : "strip"))
                                        .arg(p.x())
                                        .arg(p.y())
                                        .arg(tol)
                                        .arg(picked)
                                        .arg(expected)));
            }
        QVERIFY2(hits > 400, qPrintable(QStringLiteral("only %1 picks met a vertex").arg(hits)));
    }
}

void TestMeshPick::edgePickMatchesBruteForce()
{
    // Owner 2026-12-10 (P1): the grid-backed edge pick returns a nearest edge within the tolerance,
    // as the scan over every cell's edges did (300 points over the 240 x 240 grid, 1,000 over the
    // strip; the reference scans 345,600 edges per point). The two keep different halves of an
    // interior edge (the grid one entry per edge under the first cell's slot, the scan the later
    // slot), so a unique nearest edge is compared by its vertex pair, and by its slot where P3
    // settles it: the half in the cell under the point. Equal distances (a shared vertex) accept
    // any of the tied edges. With and without boundary edges only.
    for (const bool big : {true, false}) {
        const mesh::MeshResult m = big ? grid240() : strip();
        SWMM2DMeshLayer layer(m, QStringLiteral("brute.2dm"));
        QVERIFY(layer.sceneGeometryComplete());
        QVector<bool> boundary(mesh::edgeSlotCount(m.triangles.size()), false);
        for (int t = 0; t < m.triangles.size(); ++t)
            for (int e = 0; e < m.triangles[t].vertexCount(); ++e)
                boundary[mesh::edgeSlot(t, e)] = layer.isBoundaryEdge(t, e);
        QVERIFY(boundary.contains(true));
        const QVector<QPointF> points = samplePoints(m, big ? 300 : 1000, big ? 2028u : 2029u);
        int hits = 0;
        for (const QPointF &p : points)
            for (const double tol : {0.6, 3.0})
                for (const bool boundaryOnly : {false, true}) {
                    const EdgeHits expected = bruteEdges(m, p.x(), p.y(), tol, [&](int flat) {
                        return !boundaryOnly || boundary[flat];
                    });
                    const int picked = layer.pickEdgeAt(p.x(), p.y(), tol, 1.0, boundaryOnly);
                    const QString where =
                        QStringLiteral("%1 at (%2, %3) within %4%5")
                            .arg(QLatin1String(big ? "grid" : "strip"))
                            .arg(p.x())
                            .arg(p.y())
                            .arg(tol)
                            .arg(QLatin1String(boundaryOnly ? ", boundary only" : ""));
                    if (expected.found.isEmpty()) {
                        QVERIFY2(picked == -1,
                                 qPrintable(QStringLiteral("%1: slot %2 for no edge in reach")
                                                .arg(where)
                                                .arg(picked)));
                        continue;
                    }
                    ++hits;
                    QVERIFY2(picked >= 0, qPrintable(QStringLiteral("%1: nothing for edge slot %2")
                                                         .arg(where)
                                                         .arg(expected.found.first())));
                    QSet<QPair<int, int>> pairs;
                    for (const int slot : expected.found)
                        pairs.insert(edgePair(m, slot));
                    const QString tied = QStringLiteral("%1: slot %2 (cell %3) for %4 at %5")
                                             .arg(where)
                                             .arg(picked)
                                             .arg(mesh::slotCell(picked))
                                             .arg(expected.found.first())
                                             .arg(std::sqrt(expected.d2));
                    if (pairs.size() > 1) {
                        QVERIFY2(pairs.contains(edgePair(m, picked)), qPrintable(tied));
                        continue;
                    }
                    const int clicked = layer.pickCellAt(p);
                    int clickedHalf = -1;
                    for (const int slot : expected.found)
                        if (mesh::slotCell(slot) == clicked)
                            clickedHalf = slot;
                    if (clickedHalf >= 0)
                        QVERIFY2(picked == clickedHalf,
                                 qPrintable(tied + QStringLiteral(", the clicked cell's half is %1")
                                                       .arg(clickedHalf)));
                    else
                        QVERIFY2(expected.found.contains(picked), qPrintable(tied));
                }
        QVERIFY2(hits > 200, qPrintable(QStringLiteral("only %1 picks met an edge").arg(hits)));
    }
}

void TestMeshPick::picksWorkDuringProgressiveLoad()
{
    // Owner 2026-12-10 (P1): a progressive load has no paint grids until its heavy geometry lands:
    // the picks scan the whole mesh then, the grids after, with the same answers, the tie rules
    // included: at the strip's center (5, 5) its four corners are 7.07 units away and the later
    // wins; at vertex 1 (10, 0) every edge touching it is at 0 and the later slot wins (cell 2's
    // edge 3, the bottom right edge). The diagonal from its midpoint is cell 1's half during the
    // load (the later slot; P3's swap to the clicked cell 0 needs the adjacency, which lands with
    // the heavy geometry) and cell 0's after. A bare layer: on a canvas the CRS it is given
    // (MapCanvas::addLayer, onCanvasCRSChanged) rebuilds the geometry whole, grids included,
    // before the heavy build lands.
    SWMM2DMeshLayer layer(strip(), QStringLiteral("strip.2dm"), nullptr,
                          /*deferHeavyGeometry=*/true);
    QVERIFY(!layer.sceneGeometryComplete());
    const auto mismatch = [&](const char *when, bool loaded) {
        const struct {
            const char *what;
            int got;
            int expected;
        } checks[] = {
            {"the vertex near (0.3, 0.2)", layer.pickVertexAt(0.3, -0.2, 1.0, 1.0), 0},
            {"the vertex at the center", layer.pickVertexAt(5.0, -5.0, 8.0, 1.0), 3},
            {"a vertex 5 units from any", layer.pickVertexAt(20.0, -5.0, 2.0, 1.0), -1},
            {"the diagonal from its midpoint", layer.pickEdgeAt(5.0, -5.0, 1.0, 1.0, false),
             loaded ? mesh::edgeSlot(0, 1) : mesh::edgeSlot(1, 2)},
            {"the edges at vertex 1", layer.pickEdgeAt(10.0, 0.0, 1.0, 1.0, false),
             mesh::edgeSlot(2, 3)},
            {"the bottom right edge", layer.pickEdgeAt(20.0, -0.5, 1.0, 1.0, false),
             mesh::edgeSlot(2, 3)},
            {"an edge 5 units from any", layer.pickEdgeAt(15.0, -5.0, 1.0, 1.0, false), -1},
        };
        QStringList out;
        for (const auto &c : checks)
            if (c.got != c.expected)
                out << QStringLiteral("%1 %2: %3, not %4")
                           .arg(QLatin1String(c.what), QLatin1String(when))
                           .arg(c.got)
                           .arg(c.expected);
        return out.join(QStringLiteral("; "));
    };
    QString problems = mismatch("during the load", false);
    QVERIFY2(problems.isEmpty(), qPrintable(problems));
    QSignalSpy ready(&layer, &SWMM2DMeshLayer::sceneGeometryReady);
    layer.finishSceneGeometryAsync();
    QVERIFY2(ready.wait(20000), "the deferred geometry did not finish in 20 s");
    QVERIFY(layer.sceneGeometryComplete());
    problems = mismatch("after the load", true);
    QVERIFY2(problems.isEmpty(), qPrintable(problems));
    // Boundary edges only through the grid: the diagonal is interior, the bottom edge is not.
    QCOMPARE(layer.pickEdgeAt(5.0, -5.0, 1.0, 1.0, true), -1);
    QCOMPARE(layer.pickEdgeAt(5.0, -0.5, 1.0, 1.0, true), mesh::edgeSlot(0, 2));
}

QTEST_MAIN(TestMeshPick)
#include "test_meshpick.moc"
