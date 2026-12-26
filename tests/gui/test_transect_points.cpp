/**
 * @file      test_transect_points.cpp
 * @brief     Issue #15 Phase 5d-2b — a transect's stations as the boundary the section geometry
 *            canvas edits (TransectPoints), and the station table's edits as undo steps.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "transect/transectprovider.h"
#include "ui/models/transectstationtablemodel.h"
#include "ui/sectionview/sectiongeometrycanvas.h"
#include "ui/sectionview/transectpoints.h"
#include "ui/sectionview/xsectsampler.h"

#include <QCursor>
#include <QSignalSpy>
#include <QTest>
#include <QUndoCommand>
#include <QUndoStack>

#include <cmath>
#include <memory>

namespace sg = openswmmvis::sectiongeometry;
using openswmmvis::sectionview::SectionGeometryCanvas;
using openswmmvis::sectionview::TransectPoints;
using openswmmvis::sectionview::XsectSampler;
using openswmmvis::transect::TransectPoint;
using openswmmvis::transect::TransectProvider;
using openswmmvis::ui::TransectStationTableModel;

namespace
{

bool close(double a, double b, double tol = 1e-9)
{
    return std::abs(a - b) <= tol * std::max({1.0, std::abs(a), std::abs(b)});
}

/*! A channel 8 wide, 2.5 deep, stations stretched 1.5 times. The banks sit on stations 2 and 8
 * (the engine splits off an overbank only at a bank on a station): a left overbank alone, so the
 * left and right roughness are told apart. */
void fill(TransectProvider &t, double multiplier = 1.5)
{
    QVERIFY(t.setAllPoints({{0, 10}, {2, 8}, {4, 7.5}, {6, 8}, {8, 10}}));
    t.setRoughness(0.03, 0.04, 0.015);
    t.setBankStations(2, 8);
    t.setModifiers(multiplier, 0.0, 0.0);
}

/*! The sampler the engine builds from the same stations, by hand. */
XsectSampler byHand(const TransectProvider &t, double m)
{
    QVector<double> s, e;
    for (const TransectPoint &p : t.points()) {
        s << p.station * m;
        e << p.elevation;
    }
    return XsectSampler::fromTransect(s, e, t.xLeftBank() * m, t.xRightBank() * m, t.nLeftBank(),
                                      t.nChannel(), t.nRightBank(), t.meanderFactor(), true);
}

/*! Station \p i of \p t in full, for a failure message. */
QByteArray stationText(const TransectProvider &t, int i)
{
    return QByteArray::number(t.pointAt(i).station, 'g', 17);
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

class TestTransectPoints : public QObject
{
    Q_OBJECT

private slots:
    void drawsTheStationsTheEngineReads()
    {
        TransectProvider t(QStringLiteral("T1"));
        fill(t);
        TransectPoints points(&t, true);
        QCOMPARE(points.stationScale(), 1.5);
        const QVector<sg::SectionVertex> vs = points.vertices();
        QCOMPARE(vs.size(), 5);
        QVERIFY(close(vs[1].x, 3.0) && close(vs[1].y, 8.0) && vs[1].bulge == 0.0);
        QVERIFY(close(vs[4].x, 12.0));
        QVERIFY(points.isOpen());
        QVERIFY(!points.hasArcs());
        QCOMPARE(points.editableElements(), 4);
        QCOMPARE(points.boundary().size(), 5);

        // The engine's values, as it builds the section from the same transect.
        QVERIFY2(points.validation().ok(), qPrintable(points.validation().message));
        const auto expected = byHand(t, 1.5).fullProps();
        sg::SectionFullProperties full;
        QVERIFY(points.fullProperties(&full));
        QVERIFY(close(full.depth, expected.yFull) && close(full.depth, 2.5));
        QVERIFY(close(full.area, expected.aFull));
        QVERIFY(close(full.maxWidth, expected.wMax));
        QVERIFY(close(full.hydraulicRadius, expected.rFull));
        double a = 0, w = 0, r = 0;
        QVERIFY(byHand(t, 1.5).propertiesAtDepth(1.0, &a, &w, &r));
        sg::SectionDepthProperties at;
        QVERIFY(points.propertiesAtDepth(1.0, &at));
        QVERIFY(close(at.area, a) && close(at.width, w) && close(at.hydraulicRadius, r));
        QVERIFY(close(openswmmvis::sectionview::transectSectionSampler(t, true).fullProps().aFull,
                      expected.aFull));

        // A multiplier of 0 is read as 1.
        t.setModifiers(0.0, 0.0, 0.0);
        QCOMPARE(points.stationScale(), 1.0);
        QVERIFY(close(points.vertices()[1].x, 2.0));
        QVERIFY(points.fullProperties(&full));
        QVERIFY(close(full.area, byHand(t, 1.0).fullProps().aFull));
    }

    void followsTheTransectAndRefusesWhatTheEngineCannotBuild()
    {
        TransectProvider t(QStringLiteral("T1"));
        fill(t);
        TransectPoints points(&t, true);
        QSignalSpy section(&points, &sg::SectionSource::sectionChanged);
        QSignalSpy moved(&points, &openswmmvis::sectionview::SectionPoints::pointsChanged);
        QSignalSpy restructured(&points,
                                &openswmmvis::sectionview::SectionPoints::pointsRestructured);
        sg::SectionFullProperties before, after;
        QVERIFY(points.fullProperties(&before));

        // Roughness, banks and the multiplier change the engine's section.
        t.setRoughness(0.03, 0.04, 0.03);
        QCOMPARE(section.count(), 1);
        t.setBankStations(1, 7);
        QCOMPARE(section.count(), 2);
        t.setModifiers(2.0, 0.0, 0.0);
        QCOMPARE(section.count(), 3);
        QVERIFY(moved.count() >= 1); // the drawing stretched
        QVERIFY(points.fullProperties(&after));
        QVERIFY(after.area > before.area);
        // A station moved, added or removed.
        QVERIFY(t.setElevationAt(2, 7.0));
        QCOMPARE(section.count(), 4);
        QVERIFY(t.insertPoint(5.0, 7.8) >= 0);
        QCOMPARE(restructured.count(), 1);
        t.removePointsAt({3});
        QCOMPARE(restructured.count(), 2);

        // A channel with no roughness, or a single station, has no section.
        t.setRoughness(0.03, 0.04, 0.0);
        QVERIFY(!points.validation().ok());
        QVERIFY(points.validation().message.contains(QStringLiteral("Manning")));
        QVERIFY(!points.fullProperties(&after));
        QVERIFY(!points.hasSection());
        t.setRoughness(0.03, 0.04, 0.015);
        QVERIFY(points.validation().ok());
        QVERIFY(t.setAllPoints({{0, 10}}));
        QVERIFY(!points.validation().ok());
        QVERIFY(points.validation().message.contains(QStringLiteral("two")));
        // A flat transect holds no water: the engine builds no section from it.
        QVERIFY(t.setAllPoints({{0, 10}, {4, 10}}));
        QVERIFY(!points.validation().ok());
        QVERIFY(points.validation().message.contains(QStringLiteral("engine")));
        QVERIFY(!points.fullProperties(&after));
    }

    void stationsStayInOrder()
    {
        TransectProvider t(QStringLiteral("T1"));
        fill(t);
        TransectPoints points(&t, true);
        QUndoStack stack;

        // A dragged station is held between its neighbors (4 * 1.5 = 6 across).
        points.setVertexLive(1, {50.0, 7.0});
        QVERIFY(t.pointAt(1).station < 4.0 && t.pointAt(1).station > 3.99);
        QVERIFY(close(t.pointAt(1).elevation, 7.0));
        // Across is divided by the multiplier; the move is one step.
        points.setVertexLive(1, {4.5, 7.0});
        QVERIFY(close(t.pointAt(1).station, 3.0));
        run(points.moveCommand(1, {3.0, 8.0}, {4.5, 7.0}), stack);
        stack.undo();
        QVERIFY(close(t.pointAt(1).station, 2.0) && close(t.pointAt(1).elevation, 8.0));
        stack.redo();
        QVERIFY(close(t.pointAt(1).station, 3.0));
        stack.undo();

        // Added only between two stations, where the pointer is nearest the element.
        run(points.insertCommand(1, {4.5, 9.0}), stack); // element 1 runs (3, 8) to (6, 7.5)
        QCOMPARE(t.pointCount(), 6);
        QVERIFY(t.pointAt(2).station > 2.0 && t.pointAt(2).station < 4.0);
        const double s = t.pointAt(2).station * 1.5;
        QVERIFY(close(t.pointAt(2).elevation, 8.0 + (s - 3.0) / 3.0 * -0.5, 1e-6));
        stack.undo();
        QCOMPARE(t.pointCount(), 5);
        QVERIFY(!points.insertCommand(1, {-20.0, 8.0})); // beyond the element's start
        QVERIFY(!points.insertCommand(9, {4.5, 8.0}));   // no such element

        // Arrow keys move stations as long as they stay in order.
        QVERIFY(!points.nudgeCommand({1}, {6.0, 0.0})); // past station 3
        QVERIFY(!points.nudgeCommand({7}, {0.1, 0.0})); // no such station
        run(points.nudgeCommand({1, 2}, {0.75, 0.5}), stack);
        QVERIFY(close(t.pointAt(1).station, 2.5) && close(t.pointAt(2).elevation, 8.0));
        stack.undo();
        QVERIFY(close(t.pointAt(1).station, 2.0) && close(t.pointAt(2).elevation, 7.5));

        // A transect keeps two stations.
        QVERIFY(!points.deleteCommand({0, 1, 2, 3}));
        QVERIFY(!points.deleteCommand({9})); // nothing to remove
        run(points.deleteCommand({1, 3}), stack);
        QCOMPARE(t.pointCount(), 3);
        stack.undo();
        QCOMPARE(t.pointCount(), 5);
    }

    void canvasEditsTheTransect()
    {
        TransectProvider t(QStringLiteral("T1"));
        fill(t);
        TransectPoints points(&t, true);
        QUndoStack stack;
        SectionGeometryCanvas c;
        c.resize(500, 400);
        c.setPoints(&points);
        c.setUndoStack(&stack);
        c.setSnapToGrid(false);
        c.setSnapToVertices(false);
        c.setSnapToAngles(false);
        c.show();
        c.zoomToExtents();

        // The lowest station dragged down a meter: one step on the transect.
        const QPointF from = c.mapFromModel({6.0, 7.5});
        const QPointF to = c.mapFromModel({6.0, 6.5});
        mouse(&c, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        mouse(&c, QEvent::MouseMove, (from + to) / 2.0, Qt::NoButton, Qt::LeftButton);
        mouse(&c, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
        mouse(&c, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        QVERIFY2(std::abs(t.pointAt(2).elevation - 6.5) < 2.0 / c.pixelsPerUnit(),
                 qPrintable(QString::number(t.pointAt(2).elevation)));
        QVERIFY(close(t.pointAt(2).station, 4.0, 1e-6));
        QCOMPARE(stack.count(), 1);

        // The water stands from the lowest station.
        c.setWaterDepth(1.0);
        QVERIFY(close(c.waterLevel(), t.pointAt(2).elevation + 1.0));
    }

    void dragGivesTheStationBackExactly()
    {
        // At a multiplier of 1.5, station 1.9 is drawn at 2.85, which divided by 1.5 is
        // 1.8999999999999997: a drag must give back the station it began at, not its drawing
        // divided by the multiplier.
        TransectProvider t(QStringLiteral("T1"));
        fill(t);
        QVERIFY(t.setAllPoints({{0, 10}, {1.9, 8}, {4, 7.5}, {6, 8}, {8, 10}}));
        const double drawn = 1.9 * 1.5;
        QVERIFY(drawn / 1.5 != 1.9);
        TransectPoints points(&t, true);
        const QPointF start(points.vertices()[1].x, points.vertices()[1].y);

        // Esc: the canvas puts the vertex back at the drawing's start.
        points.setVertexLive(1, {4.4, 7.0});
        points.setVertexLive(1, start);
        QVERIFY2(t.pointAt(1).station == 1.9, stationText(t, 1).constData());
        QCOMPARE(t.pointAt(1).elevation, 8.0);

        // The undo step gives back the station the drag began at, redo the one it ended at.
        QUndoStack stack;
        points.setVertexLive(1, {4.4, 7.0});
        const double moved = t.pointAt(1).station;
        run(points.moveCommand(1, start, {points.vertices()[1].x, 7.0}), stack);
        QVERIFY2(t.pointAt(1).station == moved, stationText(t, 1).constData());
        stack.undo();
        QVERIFY2(t.pointAt(1).station == 1.9, stationText(t, 1).constData());
        stack.redo();
        QVERIFY2(t.pointAt(1).station == moved, stationText(t, 1).constData());
        stack.undo();

        // Through the canvas: drags let go of with Esc, one after a change made elsewhere, and a
        // drag undone.
        SectionGeometryCanvas c;
        c.resize(500, 400);
        c.setPoints(&points);
        c.setUndoStack(&stack);
        c.show();
        c.zoomToExtents();
        const auto drag = [&c, &points](bool escape) {
            const QPointF from = c.mapFromModel({points.vertices()[1].x, 8.0});
            const QPointF to = c.mapFromModel({points.vertices()[1].x + 1.0, 7.0});
            mouse(&c, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            mouse(&c, QEvent::MouseMove, (from + to) / 2.0, Qt::NoButton, Qt::LeftButton);
            mouse(&c, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
            if (escape)
                QTest::keyClick(&c, Qt::Key_Escape);
            mouse(&c, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        };
        drag(true);
        QVERIFY2(t.pointAt(1).station == 1.9, stationText(t, 1).constData());
        QVERIFY(t.setPointAt(1, 1.6, 8.0)); // 2.4000000000000004 / 1.5 is 1.6000000000000003
        drag(true);
        QVERIFY2(t.pointAt(1).station == 1.6, stationText(t, 1).constData());
        drag(false);
        QVERIFY(t.pointAt(1).station > 1.6);
        stack.undo();
        QVERIFY2(t.pointAt(1).station == 1.6, stationText(t, 1).constData());
        QCOMPARE(t.pointAt(1).elevation, 8.0);
    }

    void banksAreMarkersOnStations()
    {
        TransectProvider t(QStringLiteral("T1"));
        fill(t);
        TransectPoints points(&t, true);
        // The banks, drawn where the engine reads them: stations 2 and 8, stretched 1.5 times.
        const auto ms = points.markers();
        QCOMPARE(ms.size(), 2);
        QVERIFY(close(ms[0].x, 3.0) && ms[0].value == 2.0);
        QVERIFY(close(ms[1].x, 12.0) && ms[1].value == 8.0);
        QCOMPARE(ms[0].label, QStringLiteral("Left bank"));
        QCOMPARE(ms[1].label, QStringLiteral("Right bank"));

        // A dragged bank lands on the nearest station (the engine splits off an overbank only at
        // a bank on a station), and stops at the other bank.
        points.setMarkerLive(1, 9.2); // 6.13 across the transect's own stations
        QCOMPARE(t.xRightBank(), 6.0);
        QVERIFY(close(points.markers()[1].x, 9.0));
        points.setMarkerLive(0, 100.0); // station 8, past the right bank
        QCOMPARE(t.xLeftBank(), 6.0);
        points.setMarkerLive(0, 6.0);
        QCOMPARE(t.xLeftBank(), 4.0);
        points.setMarkerLive(1, 1.0); // station 0, past the left bank
        QCOMPARE(t.xRightBank(), 4.0);
        QCOMPARE(t.xLeftBank(), 4.0);

        // Put back, a bank takes the value it had, on a station or not.
        points.restoreMarker(1, 7.3);
        QCOMPARE(t.xRightBank(), 7.3);
        points.restoreMarker(0, 2.0);
        QCOMPARE(t.xLeftBank(), 2.0);
        points.setMarkerLive(2, 3.0);
        points.restoreMarker(-1, 3.0);
        QCOMPARE(t.xLeftBank(), 2.0);
        QCOMPARE(t.xRightBank(), 7.3);
    }

    void bankMoveIsOneStep()
    {
        TransectProvider t(QStringLiteral("T1"));
        fill(t);
        TransectPoints points(&t, true);
        QUndoStack stack;
        // The canvas moves the bank while dragging, then records the move from where it began.
        points.setMarkerLive(1, 9.0);
        QCOMPARE(t.xRightBank(), 6.0);
        run(points.markerCommand(1, 8.0), stack);
        QCOMPARE(stack.count(), 1);
        QCOMPARE(t.xLeftBank(), 2.0);
        QCOMPARE(t.xRightBank(), 6.0);
        stack.undo();
        QCOMPARE(t.xLeftBank(), 2.0);
        QCOMPARE(t.xRightBank(), 8.0);
        stack.redo();
        QCOMPARE(t.xRightBank(), 6.0);
        // The left bank's step leaves the right one alone.
        points.setMarkerLive(0, 0.0);
        run(points.markerCommand(0, 2.0), stack);
        QCOMPARE(t.xLeftBank(), 0.0);
        stack.undo();
        QCOMPARE(t.xLeftBank(), 2.0);
        QCOMPARE(t.xRightBank(), 6.0);
        QVERIFY(!points.markerCommand(2, 0.0));
    }

    void canvasDragsTheBanks()
    {
        TransectProvider t(QStringLiteral("T1"));
        fill(t);
        TransectPoints points(&t, true);
        QUndoStack stack;
        SectionGeometryCanvas c;
        c.resize(500, 400);
        c.setPoints(&points);
        c.setUndoStack(&stack);
        c.show();
        c.zoomToExtents();
        const auto drag = [&c](const QPointF &from, const QPointF &to, bool escape) {
            mouse(&c, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            mouse(&c, QEvent::MouseMove, (from + to) / 2.0, Qt::NoButton, Qt::LeftButton);
            mouse(&c, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
            if (escape)
                QTest::keyClick(&c, Qt::Key_Escape);
            mouse(&c, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        };

        // The right bank's line, away from its station, shows it can be dragged sideways.
        const QPointF line = c.mapFromModel({12.0, 8.75});
        QVERIFY(c.mapFromModel({12.0, 10.0}).y() < line.y() - 20.0);
        mouse(&c, QEvent::MouseMove, line, Qt::NoButton, Qt::NoButton);
        QCOMPARE(c.cursor().shape(), Qt::SizeHorCursor);

        // Dragged to 9.2 across it lands on station 6: one step, and no station moved.
        drag(line, c.mapFromModel({9.2, 8.75}), false);
        QCOMPARE(t.xRightBank(), 6.0);
        QCOMPARE(t.xLeftBank(), 2.0);
        QCOMPARE(stack.count(), 1);
        QCOMPARE(t.pointAt(4).station, 8.0);
        stack.undo();
        QCOMPARE(t.xRightBank(), 8.0);
        // Esc puts it back, with no step; nor is a drag that ends on the station it began at.
        drag(line, c.mapFromModel({9.2, 8.75}), true);
        QCOMPARE(t.xRightBank(), 8.0);
        QCOMPARE(stack.index(), 0);
        drag(line, c.mapFromModel({11.6, 8.75}), false);
        QCOMPARE(t.xRightBank(), 8.0);
        QCOMPARE(stack.index(), 0);

        // The station on the line is taken first: the vertex moves, the bank stays.
        drag(c.mapFromModel({12.0, 10.0}), c.mapFromModel({11.0, 10.0}), false);
        QCOMPARE(t.xRightBank(), 8.0);
        QVERIFY(t.pointAt(4).station < 8.0);
        QCOMPARE(stack.count(), 1);
        stack.undo();
        QCOMPARE(t.pointAt(4).station, 8.0);

        // Banks that meet part the way the drag leads: to the right takes the right bank, to the
        // left the left one.
        t.setBankStations(4.0, 4.0);
        const QPointF met = c.mapFromModel({6.0, 9.0});
        drag(met, c.mapFromModel({9.2, 9.0}), false);
        QCOMPARE(t.xLeftBank(), 4.0);
        QCOMPARE(t.xRightBank(), 6.0);
        t.setBankStations(4.0, 4.0);
        drag(met, c.mapFromModel({2.8, 9.0}), false);
        QCOMPARE(t.xLeftBank(), 2.0);
        QCOMPARE(t.xRightBank(), 4.0);
    }

    void stationTableEditsAreUndoSteps()
    {
        TransectProvider t(QStringLiteral("T1"));
        fill(t);
        TransectStationTableModel table;
        table.setProvider(&t);
        QUndoStack stack;
        table.setUndoStack(&stack);
        QVERIFY(table.setData(table.index(1, 0), 2.5));
        QCOMPARE(stack.count(), 1);
        QVERIFY(close(t.pointAt(1).station, 2.5));
        QVERIFY(table.setData(table.index(1, 1), 7.75));
        QCOMPARE(stack.count(), 2);
        stack.undo();
        QVERIFY(close(t.pointAt(1).elevation, 8.0));
        stack.undo();
        QVERIFY(close(t.pointAt(1).station, 2.0));
        // A station out of order is refused, and nothing is pushed; nor is an edit that changes
        // nothing.
        stack.clear();
        QVERIFY(table.setData(table.index(1, 1), 8.0));
        QCOMPARE(stack.count(), 0);
        QVERIFY(!table.setData(table.index(1, 0), 5.0));
        QCOMPARE(stack.count(), 0);
        QVERIFY(close(t.pointAt(1).station, 2.0));
        // Without a stack the transect changes directly.
        table.setUndoStack(nullptr);
        QVERIFY(table.setData(table.index(1, 1), 7.9));
        QVERIFY(close(t.pointAt(1).elevation, 7.9));
        QCOMPARE(stack.count(), 0);
    }
};

QTEST_MAIN(TestTransectPoints)
#include "test_transect_points.moc"
