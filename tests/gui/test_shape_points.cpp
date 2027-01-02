/**
 * @file      test_shape_points.cpp
 * @brief     Issue #15 Phase 5d-2c — a SHAPE curve's points as the boundary the section geometry
 *            canvas edits (ShapePoints), checked against the engine's own CUSTOM section.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "curve/curveprovider.h"
#include "ui/sectionview/sectiongeometrycanvas.h"
#include "ui/sectionview/shapepoints.h"
#include "ui/sectionview/xsectsampler.h"

#include <QSignalSpy>
#include <QTest>
#include <QUndoCommand>
#include <QUndoStack>

#include <cmath>

namespace sg = openswmmvis::sectiongeometry;
using openswmmvis::curve::CurvePoint;
using openswmmvis::curve::CurveProvider;
using openswmmvis::curve::CurveType;
using openswmmvis::sectionview::SectionGeometryCanvas;
using openswmmvis::sectionview::SectionPoints;
using openswmmvis::sectionview::ShapePoints;
using openswmmvis::sectionview::XsectSampler;

namespace
{

bool close(double a, double b, double tol = 1e-9)
{
    return std::abs(a - b) <= tol * std::max({1.0, std::abs(a), std::abs(b)});
}

bool at(const sg::SectionVertex &v, double x, double y)
{
    return close(v.x, x) && close(v.y, y) && v.bulge == 0.0;
}

/*! An egg: flat 0.5 wide at the invert, widest (1) at mid-depth, 0.3 wide at the crown. */
void fill(CurveProvider &c)
{
    QVERIFY(c.setAllPoints({{0.0, 0.5}, {0.25, 0.9}, {0.5, 1.0}, {0.75, 0.8}, {1.0, 0.3}}));
}

/*! The engine's CUSTOM section from the same curve, by hand. */
XsectSampler byHand(const CurveProvider &c, double depth)
{
    QVector<double> d, w;
    for (const CurvePoint &p : c.points()) {
        d << p.x;
        w << p.y;
    }
    return XsectSampler::fromCurve(depth, d, w, true);
}

/*! Area inside \p b (straight elements), in the drawing's units. */
double areaOf(const QVector<sg::SectionVertex> &b)
{
    double twice = 0.0;
    for (int i = 0; i < b.size(); ++i) {
        const sg::SectionVertex &p = b[i], &q = b[(i + 1) % b.size()];
        twice += p.x * q.y - q.x * p.y;
    }
    return std::abs(0.5 * twice);
}

/*! Empty when the area inside \p b is \p engine (the engine's full area at unit depth); else
 *  both, for the failure message. */
QByteArray areaMismatch(const QVector<sg::SectionVertex> &b, double engine)
{
    const double drawn = areaOf(b);
    return close(drawn, engine, 1e-6) ? QByteArray()
                                      : QByteArray::number(drawn, 'g', 17) + " drawn, " +
                                            QByteArray::number(engine, 'g', 17) + " engine";
}

void run(QUndoCommand *command, QUndoStack &stack)
{
    QVERIFY(command);
    stack.push(command);
}

void mouse(QWidget *w, QEvent::Type type, const QPointF &pos, Qt::MouseButton button,
           Qt::MouseButtons buttons)
{
    QMouseEvent ev(type, pos, w->mapToGlobal(pos), button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &ev);
}

} // namespace

class TestShapePoints : public QObject
{
    Q_OBJECT

private slots:
    void drawsTheCurveAtTheConduitsDepth()
    {
        CurveProvider c(QStringLiteral("SH1"), CurveType::Shape);
        fill(c);
        ShapePoints points(&c, 2.0, true);
        // Point i stands at (width / 2, depth) on the right wall, in the curve's own units.
        const QVector<sg::SectionVertex> vs = points.vertices();
        QCOMPARE(vs.size(), 5);
        QVERIFY(at(vs[0], 0.25, 0.0) && at(vs[1], 0.45, 0.25) && at(vs[4], 0.15, 1.0));
        QVERIFY(!points.isOpen());
        QVERIFY(!points.hasArcs());
        QCOMPARE(points.editableElements(), 4);
        QCOMPARE(points.scale(), 2.0);
        // The outline mirrors the wall: up the right, down the left.
        const QVector<sg::SectionVertex> b = points.boundary();
        QCOMPARE(b.size(), 10);
        QVERIFY(at(b[4], 0.15, 1.0) && at(b[5], -0.15, 1.0) && at(b[9], -0.25, 0.0));

        // The engine's values, as it builds the section from the same curve.
        QVERIFY2(points.validation().ok(), qPrintable(points.validation().message));
        QVERIFY(points.hasSection());
        const auto expected = byHand(c, 2.0).fullProps();
        sg::SectionFullProperties full;
        QVERIFY(points.fullProperties(&full));
        QVERIFY(close(full.depth, 2.0) && close(full.depth, expected.yFull));
        QVERIFY(close(full.area, expected.aFull));
        QVERIFY(close(full.maxWidth, 2.0) && close(full.maxWidth, expected.wMax));
        QVERIFY(close(full.hydraulicRadius, expected.rFull));
        // The outline is what the engine reads: its area is the engine's at unit depth.
        const QByteArray off = areaMismatch(b, expected.aFull / 4.0);
        QVERIFY2(off.isEmpty(), off.constData());
        double a = 0, w = 0, r = 0;
        QVERIFY(byHand(c, 2.0).propertiesAtDepth(1.0, &a, &w, &r));
        sg::SectionDepthProperties mid;
        QVERIFY(points.propertiesAtDepth(1.0, &mid));
        QVERIFY(close(mid.area, a) && close(mid.width, w) && close(mid.hydraulicRadius, r));

        // A deeper conduit: the same drawing at another scale.
        QSignalSpy section(&points, &sg::SectionSource::sectionChanged);
        points.setFullDepth(3.0);
        QCOMPARE(section.count(), 1);
        QCOMPARE(points.scale(), 3.0);
        QVERIFY(points.fullProperties(&full));
        QVERIFY(close(full.depth, 3.0) && close(full.area, byHand(c, 3.0).fullProps().aFull));
        QVERIFY(at(points.vertices()[1], 0.45, 0.25));
    }

    void outlineIsTheSectionTheEngineReads()
    {
        CurveProvider c(QStringLiteral("SH1"), CurveType::Shape);
        ShapePoints points(&c, 1.0, true);

        QByteArray off;
        // Starting above the invert: the engine adds a point of width 0 there; ending below the
        // crown: it holds the last width up to it.
        QVERIFY(c.setAllPoints({{0.2, 0.6}, {0.6, 1.0}, {0.9, 0.4}}));
        QVector<sg::SectionVertex> b = points.boundary();
        QCOMPARE(b.size(), 9);
        QVERIFY(at(b[0], 0.0, 0.0) && at(b[1], 0.3, 0.2) && at(b[3], 0.2, 0.9));
        QVERIFY(at(b[4], 0.2, 1.0) && at(b[5], -0.2, 1.0) && at(b[8], -0.3, 0.2));
        off = areaMismatch(points.boundary(), byHand(c, 1.0).fullProps().aFull);
        QVERIFY2(off.isEmpty(), off.constData());

        // Past the crown: the first point at or above it is read at depth 1, the rest not at all.
        QVERIFY(c.setAllPoints({{0.0, 0.4}, {0.5, 1.0}, {1.3, 0.6}, {1.6, 0.2}}));
        b = points.boundary();
        QCOMPARE(b.size(), 6);
        QVERIFY(at(b[2], 0.3, 1.0) && at(b[3], -0.3, 1.0));
        off = areaMismatch(points.boundary(), byHand(c, 1.0).fullProps().aFull);
        QVERIFY2(off.isEmpty(), off.constData());

        // Pinched to width 0 halfway up: both walls touch the axis there.
        QVERIFY(c.setAllPoints({{0.0, 0.6}, {0.5, 0.0}, {1.0, 0.6}}));
        b = points.boundary();
        QCOMPARE(b.size(), 6);
        QVERIFY(at(b[1], 0.0, 0.5) && at(b[4], 0.0, 0.5));
        off = areaMismatch(points.boundary(), byHand(c, 1.0).fullProps().aFull);
        QVERIFY2(off.isEmpty(), off.constData());

        // Closed to a point at the crown: no doubled point on the axis.
        QVERIFY(c.setAllPoints({{0.0, 0.5}, {0.5, 1.0}, {1.0, 0.0}}));
        b = points.boundary();
        QCOMPARE(b.size(), 5);
        QVERIFY(at(b[2], 0.0, 1.0) && at(b[3], -0.5, 0.5) && at(b[4], -0.25, 0.0));
        off = areaMismatch(points.boundary(), byHand(c, 1.0).fullProps().aFull);
        QVERIFY2(off.isEmpty(), off.constData());
    }

    void followsTheCurveAndRefusesWhatTheEngineCannotBuild()
    {
        CurveProvider c(QStringLiteral("SH1"), CurveType::Shape);
        fill(c);
        ShapePoints points(&c, 2.0, true);
        QSignalSpy section(&points, &sg::SectionSource::sectionChanged);
        QSignalSpy moved(&points, &SectionPoints::pointsChanged);
        QSignalSpy restructured(&points, &SectionPoints::pointsRestructured);
        QVERIFY(c.setYAt(2, 1.2));
        QCOMPARE(moved.count(), 1);
        QCOMPARE(section.count(), 1);
        QVERIFY(c.insertPoint(0.6, 1.1) >= 0);
        QCOMPARE(restructured.count(), 1);
        c.removePointsAt({3});
        QCOMPARE(restructured.count(), 2);

        // A single point, no depth, or a curve the engine refuses (a negative width) has no section.
        QVERIFY(c.setAllPoints({{0.0, 0.5}}));
        QVERIFY(!points.validation().ok());
        QVERIFY(points.validation().message.contains(QStringLiteral("two")));
        sg::SectionFullProperties full;
        QVERIFY(!points.fullProperties(&full));
        fill(c);
        QVERIFY(points.validation().ok());
        points.setFullDepth(0.0);
        QVERIFY(!points.validation().ok());
        QVERIFY(points.validation().message.contains(QStringLiteral("depth")));
        QVERIFY(!points.hasSection());
        points.setFullDepth(2.0);
        QVERIFY(c.setAllPoints({{0.0, -0.5}, {1.0, 0.5}}));
        QVERIFY(!points.validation().ok());
        QVERIFY(points.validation().message.contains(QStringLiteral("engine")));
    }

    void pointsStayInOrder()
    {
        CurveProvider c(QStringLiteral("SH1"), CurveType::Shape);
        fill(c);
        ShapePoints points(&c, 2.0, true);
        QUndoStack stack;

        // A dragged point is held between its neighbors' depths, within [0, 1], at width 0 or more.
        points.setVertexLive(1, {5.0, 0.9});
        QVERIFY(c.pointAt(1).x < 0.5 && c.pointAt(1).x > 0.4999);
        QCOMPARE(c.pointAt(1).y, 10.0);
        points.setVertexLive(1, {-1.0, 0.3});
        QCOMPARE(c.pointAt(1).x, 0.3);
        QCOMPARE(c.pointAt(1).y, 0.0);
        points.setVertexLive(2, {0.5, 0.1}); // below point 1
        QVERIFY(c.pointAt(2).x > 0.3 && c.pointAt(2).x < 0.3001);
        points.setVertexLive(2, {0.5, 0.5});
        points.setVertexLive(4, {0.2, 1.5});
        QCOMPARE(c.pointAt(4).x, 1.0);
        points.setVertexLive(0, {0.25, -0.5});
        QCOMPARE(c.pointAt(0).x, 0.0);
        points.setVertexLive(9, {0.2, 0.5}); // no such point
        // Across is half the width; the move is one step, and its undo gives the point back
        // exactly.
        points.setVertexLive(1, {0.3, 0.3});
        QVERIFY(c.pointAt(1).x == 0.3 && c.pointAt(1).y == 0.6);
        run(points.moveCommand(1, {0.45, 0.25}, {0.3, 0.3}), stack);
        stack.undo();
        QVERIFY(c.pointAt(1).x == 0.25 && c.pointAt(1).y == 0.9);
        stack.redo();
        QVERIFY(c.pointAt(1).x == 0.3 && c.pointAt(1).y == 0.6);
        stack.undo();

        // Added only on the wall between two points, where the pointer is nearest it.
        // Element 1 runs (0.45, 0.25) to (0.5, 0.5).
        run(points.insertCommand(1, {0.5, 0.4}), stack);
        QCOMPARE(c.pointCount(), 6);
        QVERIFY(c.pointAt(2).x > 0.25 && c.pointAt(2).x < 0.5);
        QVERIFY(close(c.pointAt(2).y, 0.9 + (c.pointAt(2).x - 0.25) / 0.25 * 0.1, 1e-6));
        stack.undo();
        QCOMPARE(c.pointCount(), 5);
        QVERIFY(!points.insertCommand(1, {0.3, -2.0})); // beyond the element's start
        QVERIFY(!points.insertCommand(9, {0.5, 0.4}));  // no such element

        // Arrow keys move points as long as depths stay in order and in [0, 1], widths at 0 or
        // more.
        QVERIFY(!points.nudgeCommand({1}, {0.0, 0.3}));  // past point 2
        QVERIFY(!points.nudgeCommand({4}, {0.0, 0.1}));  // above the crown
        QVERIFY(!points.nudgeCommand({0}, {-0.3, 0.0})); // a negative width
        QVERIFY(!points.nudgeCommand({7}, {0.1, 0.0}));  // no such point
        run(points.nudgeCommand({1, 2}, {0.05, 0.1}), stack);
        QVERIFY(close(c.pointAt(1).x, 0.35) && close(c.pointAt(1).y, 1.0));
        QVERIFY(close(c.pointAt(2).x, 0.6) && close(c.pointAt(2).y, 1.1));
        stack.undo();
        QVERIFY(c.pointAt(1).x == 0.25 && c.pointAt(2).y == 1.0);

        // A curve keeps two points.
        QVERIFY(!points.deleteCommand({0, 1, 2, 3}));
        QVERIFY(!points.deleteCommand({9})); // nothing to remove
        run(points.deleteCommand({1, 3}), stack);
        QCOMPARE(c.pointCount(), 3);
        stack.undo();
        QCOMPARE(c.pointCount(), 5);
        QVERIFY(c.pointAt(3).x == 0.75 && c.pointAt(3).y == 0.8);
    }

    void canvasEditsTheShape()
    {
        CurveProvider c(QStringLiteral("SH1"), CurveType::Shape);
        fill(c);
        ShapePoints points(&c, 2.0, true);
        QUndoStack stack;
        SectionGeometryCanvas canvas;
        canvas.resize(500, 400);
        canvas.setPoints(&points);
        canvas.setUndoStack(&stack);
        canvas.setSnapToGrid(false);
        canvas.setSnapToVertices(false);
        canvas.setSnapToAngles(false);
        canvas.show();
        canvas.zoomToExtents();
        const auto drag = [&canvas](const QPointF &from, const QPointF &to, bool escape) {
            const QPointF a = canvas.mapFromModel(from), b = canvas.mapFromModel(to);
            mouse(&canvas, QEvent::MouseButtonPress, a, Qt::LeftButton, Qt::LeftButton);
            mouse(&canvas, QEvent::MouseMove, (a + b) / 2.0, Qt::NoButton, Qt::LeftButton);
            mouse(&canvas, QEvent::MouseMove, b, Qt::NoButton, Qt::LeftButton);
            if (escape)
                QTest::keyClick(&canvas, Qt::Key_Escape);
            mouse(&canvas, QEvent::MouseButtonRelease, b, Qt::LeftButton, Qt::NoButton);
        };

        // The widest point dragged out: 1.2 wide, one step on the curve; undo gives back 1.
        drag({0.5, 0.5}, {0.6, 0.5}, false);
        QVERIFY2(std::abs(c.pointAt(2).y - 1.2) < 4.0 / canvas.pixelsPerUnit(),
                 qPrintable(QString::number(c.pointAt(2).y)));
        QCOMPARE(stack.count(), 1);
        stack.undo();
        QVERIFY(c.pointAt(2).x == 0.5 && c.pointAt(2).y == 1.0);
        // Esc puts it back exactly, with no step.
        drag({0.5, 0.5}, {0.6, 0.55}, true);
        QVERIFY(c.pointAt(2).x == 0.5 && c.pointAt(2).y == 1.0);
        QCOMPARE(stack.index(), 0);

        // The water stands from the invert, depth over the conduit's full depth.
        canvas.setWaterDepth(1.0);
        QVERIFY(close(canvas.waterLevel(), 0.5));
        // From the engine's invert even when the curve starts above it.
        QVERIFY(c.setAllPoints({{0.2, 0.6}, {0.6, 1.0}, {0.9, 0.4}}));
        canvas.setWaterDepth(0.5);
        QVERIFY(close(canvas.waterLevel(), 0.25));
    }
};

QTEST_MAIN(TestShapePoints)
#include "test_shape_points.moc"
