/**
 * @file      test_street_section.cpp
 * @brief     Issue #15 Phase 5d-2d — a street as the section geometry canvas draws it
 *            (StreetSection): the street the engine builds, a handle on each dimension, each drag
 *            one undo step. A render with the pointer on a handle is written as a PNG to
 *            STREET_SECTION_OUT (tests/output/street_section) for review.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "street/streetprovider.h"
#include "ui/sectionview/sectiongeometrycanvas.h"
#include "ui/sectionview/streetsection.h"
#include "ui/sectionview/xsectsampler.h"

#include <QDir>
#include <QSignalSpy>
#include <QTest>
#include <QUndoCommand>
#include <QUndoStack>

#include <cmath>

namespace sg = openswmmvis::sectiongeometry;
using openswmmvis::sectionview::SectionGeometryCanvas;
using openswmmvis::sectionview::SectionPoints;
using openswmmvis::sectionview::StreetSection;
using openswmmvis::sectionview::XsectSampler;
using openswmmvis::street::StreetProvider;
using Params = StreetProvider::Params;
using Dimension = SectionPoints::Dimension;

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

bool at(const QPointF &p, double x, double y)
{
    return close(p.x(), x) && close(p.y(), y);
}

/*! A street of two sides with a backing: road 20 to the crown at 2 %, curb 0.5, gutter 2 wide
 *  and 0.1 down, backing 5 at 8 %. Curb top 0.6, gutter edge 0.14, crown 0.5, backing top 1.0. */
Params wide()
{
    Params p;
    p.crownWidth = 20.0;
    p.curbHeight = 0.5;
    p.crossSlope = 2.0;
    p.roadRoughness = 0.016;
    p.gutterDepression = 0.1;
    p.gutterWidth = 2.0;
    p.sides = 2;
    p.backingWidth = 5.0;
    p.backingSlope = 8.0;
    p.backingRoughness = 0.03;
    return p;
}

/*! A narrow street of one side, its handles well apart on a canvas: road 6 at 5 %, curb 1, gutter
 *  1.5 wide and 0.3 down, backing 2 at 20 %. Curb top 1.3, gutter edge 0.375, crown 0.6,
 *  backing top 1.7. */
Params narrow()
{
    Params p;
    p.crownWidth = 6.0;
    p.curbHeight = 1.0;
    p.crossSlope = 5.0;
    p.roadRoughness = 0.016;
    p.gutterDepression = 0.3;
    p.gutterWidth = 1.5;
    p.sides = 1;
    p.backingWidth = 2.0;
    p.backingSlope = 20.0;
    p.backingRoughness = 0.03;
    return p;
}

/*! The engine's street section from the same values, by hand. */
XsectSampler byHand(const Params &p, bool si)
{
    return XsectSampler::fromStreet(p.crownWidth, p.curbHeight, p.crossSlope, p.roadRoughness,
                                    p.gutterDepression, p.gutterWidth, p.sides, p.backingWidth,
                                    p.backingSlope, p.backingRoughness, si);
}

/*! Area inside \p b (straight elements, the open top closing it). */
double areaOf(const QVector<sg::SectionVertex> &b)
{
    double twice = 0.0;
    for (int i = 0; i < b.size(); ++i) {
        const sg::SectionVertex &p = b[i], &q = b[(i + 1) % b.size()];
        twice += p.x * q.y - q.x * p.y;
    }
    return std::abs(0.5 * twice);
}

/*! Empty when the drawing of \p street holds the engine's full area and is as wide at the top as
 *  the engine's section; else what differs, for the failure message. */
QByteArray engineMismatch(const StreetSection &street, const Params &p, bool si)
{
    const auto engine = byHand(p, si).fullProps();
    const QVector<sg::SectionVertex> b = street.boundary();
    const QRectF box = sg::boundaryBounds(b);
    QByteArray off;
    if (!close(areaOf(b), engine.aFull, 1e-6))
        off += "area " + QByteArray::number(areaOf(b), 'g', 17) + " drawn, " +
               QByteArray::number(engine.aFull, 'g', 17) + " engine; ";
    if (!close(box.width(), engine.wMax, 1e-6))
        off += "width " + QByteArray::number(box.width(), 'g', 17) + " drawn, " +
               QByteArray::number(engine.wMax, 'g', 17) + " engine; ";
    if (!close(box.height(), engine.yFull, 1e-6))
        off += "depth " + QByteArray::number(box.height(), 'g', 17) + " drawn, " +
               QByteArray::number(engine.yFull, 'g', 17) + " engine";
    return off;
}

/*! Each value of \p a within \p tol of \p b's (relative, absolute near zero). */
bool sameParams(const Params &a, const Params &b, double tol = 1e-9)
{
    return close(a.crownWidth, b.crownWidth, tol) && close(a.curbHeight, b.curbHeight, tol) &&
           close(a.crossSlope, b.crossSlope, tol) &&
           close(a.gutterDepression, b.gutterDepression, tol) &&
           close(a.gutterWidth, b.gutterWidth, tol) && close(a.backingWidth, b.backingWidth, tol) &&
           close(a.backingSlope, b.backingSlope, tol) && a.sides == b.sides &&
           a.roadRoughness == b.roadRoughness && a.backingRoughness == b.backingRoughness;
}

void mouse(QWidget *w, QEvent::Type type, const QPointF &pos, Qt::MouseButton button,
           Qt::MouseButtons buttons)
{
    QMouseEvent ev(type, pos, w->mapToGlobal(pos), button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &ev);
}

QString outDir()
{
#ifdef STREET_SECTION_OUT
    return QStringLiteral(STREET_SECTION_OUT);
#else
    return QDir::currentPath() + QStringLiteral("/street_section");
#endif
}

} // namespace

class TestStreetSection : public QObject
{
    Q_OBJECT

private slots:
    void drawsTheStreetTheEngineBuilds()
    {
        StreetProvider s(QStringLiteral("ST1"));
        s.setParams(wide());
        StreetSection street(&s, false);
        // From the top of the left backing, across from the left curb's face, up from its foot.
        QVector<sg::SectionVertex> b = street.boundary();
        QCOMPARE(b.size(), 9);
        QVERIFY(at(b[0], -5.0, 1.0) && at(b[1], 0.0, 0.6) && at(b[2], 0.0, 0.0));
        QVERIFY(at(b[3], 2.0, 0.14) && at(b[4], 20.0, 0.5) && at(b[5], 38.0, 0.14));
        QVERIFY(at(b[6], 40.0, 0.0) && at(b[7], 40.0, 0.6) && at(b[8], 45.0, 1.0));
        QVERIFY(street.isOpen());
        QVERIFY(street.vertices().isEmpty());
        QCOMPARE(street.editableElements(), 0);
        QCOMPARE(street.scale(), 1.0);
        QByteArray off = engineMismatch(street, s.params(), false);
        QVERIFY2(off.isEmpty(), off.constData());

        // The engine's values, as it builds the section from the same street.
        QVERIFY2(street.validation().ok(), qPrintable(street.validation().message));
        QVERIFY(street.hasSection());
        const auto expected = byHand(s.params(), false).fullProps();
        sg::SectionFullProperties full;
        QVERIFY(street.fullProperties(&full));
        QVERIFY(close(full.depth, 1.0) && close(full.depth, expected.yFull));
        QVERIFY(close(full.area, expected.aFull));
        QVERIFY(close(full.maxWidth, 50.0) && close(full.maxWidth, expected.wMax));
        QVERIFY(close(full.hydraulicRadius, expected.rFull));
        double a = 0, w = 0, r = 0;
        QVERIFY(byHand(s.params(), false).propertiesAtDepth(0.3, &a, &w, &r));
        sg::SectionDepthProperties mid;
        QVERIFY(street.propertiesAtDepth(0.3, &mid));
        QVERIFY(close(mid.area, a) && close(mid.width, w) && close(mid.hydraulicRadius, r));

        // One side, closed by a wall at the crown; the backing's top raised to the crown's height
        // when the crown is higher.
        Params p = narrow();
        s.setParams(p);
        b = street.boundary();
        QCOMPARE(b.size(), 6);
        QVERIFY(at(b[0], -2.0, 1.7) && at(b[3], 1.5, 0.375) && at(b[4], 6.0, 0.6));
        QVERIFY(at(b[5], 6.0, 1.7));
        off = engineMismatch(street, s.params(), false);
        QVERIFY2(off.isEmpty(), off.constData());
        p.backingSlope = 0.0;
        p.curbHeight = 0.1; // curb top 0.4, below the crown at 0.6
        s.setParams(p);
        b = street.boundary();
        QVERIFY(at(b[0], -2.0, 0.6) && at(b[1], 0.0, 0.4) && at(b[5], 6.0, 0.6));
        off = engineMismatch(street, s.params(), false);
        QVERIFY2(off.isEmpty(), off.constData());

        // No backing, no gutter: the engine's repeated points, and its section.
        s.setParams(Params{});
        b = street.boundary();
        QCOMPARE(b.size(), 9);
        QVERIFY(at(b[0], 0.0, 0.6) && at(b[1], 0.0, 0.5) && at(b[4], 30.0, 0.6));
        off = engineMismatch(street, s.params(), false);
        QVERIFY2(off.isEmpty(), off.constData());

        // In meters, the same drawing in the street's own lengths.
        StreetSection metric(&s, true);
        s.setParams(wide());
        QVERIFY(at(metric.boundary()[8], 45.0, 1.0));
        off = engineMismatch(metric, s.params(), true);
        QVERIFY2(off.isEmpty(), off.constData());
    }

    void handlesSitOnTheDimensionsTheyDrag()
    {
        StreetProvider s(QStringLiteral("ST1"));
        s.setParams(wide());
        StreetSection street(&s, false);
        QVector<Dimension> ds = street.dimensions();
        QCOMPARE(ds.size(), 7);
        // Base dimensions first, the two that come and go last.
        QVERIFY(at(ds[0].at, -5.0, 1.0) && ds[0].axis == Qt::Horizontal && ds[0].value == 5.0);
        QCOMPARE(ds[0].label, QStringLiteral("Backing width 5 ft"));
        QVERIFY(at(ds[1].at, 0.0, 0.6) && ds[1].axis == Qt::Vertical && ds[1].value == 0.5);
        QCOMPARE(ds[1].label, QStringLiteral("Curb height 0.5 ft"));
        QVERIFY(at(ds[2].at, 2.0, 0.14) && ds[2].axis == Qt::Horizontal && ds[2].value == 2.0);
        QCOMPARE(ds[2].label, QStringLiteral("Gutter width 2 ft"));
        QVERIFY(at(ds[3].at, 2.0, 0.14) && ds[3].axis == Qt::Vertical && ds[3].value == 0.1);
        QCOMPARE(ds[3].label, QStringLiteral("Gutter depression 0.1 ft"));
        QVERIFY(at(ds[4].at, 20.0, 0.5) && ds[4].axis == Qt::Horizontal && ds[4].value == 20.0);
        QCOMPARE(ds[4].label, QStringLiteral("Road width 20 ft"));
        QVERIFY(at(ds[5].at, -5.0, 1.0) && ds[5].axis == Qt::Vertical && ds[5].value == 8.0);
        QCOMPARE(ds[5].label, QStringLiteral("Backing slope 8 %"));
        QVERIFY(at(ds[6].at, 20.0, 0.5) && ds[6].axis == Qt::Vertical && ds[6].value == 2.0);
        QCOMPARE(ds[6].label, QStringLiteral("Cross slope 2 %"));
        StreetSection metric(&s, true);
        QCOMPARE(metric.dimensions()[0].label, QStringLiteral("Backing width 5 m"));

        // A handle set where it stands leaves its street as it is.
        for (int i = 0; i < ds.size(); ++i) {
            street.setDimensionLive(i, ds[i].at);
            QVERIFY2(sameParams(s.params(), wide()), qPrintable(QString::number(i)));
        }

        // Each handle sets its dimension so that it stands where it is dragged, along its axis,
        // and stays there when moved to the same point again (no creep from the value before).
        QSignalSpy moved(&street, &SectionPoints::pointsChanged);
        const struct {
            int handle;
            QPointF to;
            double value;
        } drags[] = {{0, {-8.0, 3.0}, 8.0}, {1, {4.0, 0.9}, 0.8},   {2, {3.0, 9.0}, 3.0},
                     {3, {9.0, 0.2}, 0.16}, {4, {25.0, 9.0}, 25.0}, {5, {9.0, 1.2}, 12.0},
                     {6, {9.0, 0.68}, 2.9}};
        for (const auto &d : drags) {
            s.setParams(wide());
            moved.clear();
            street.setDimensionLive(d.handle, d.to);
            QCOMPARE(moved.count(), 1);
            const Dimension now = street.dimensions().value(d.handle);
            const bool across = now.axis == Qt::Horizontal;
            QVERIFY2(close(across ? now.at.x() : now.at.y(), across ? d.to.x() : d.to.y()),
                     qPrintable(now.label));
            QVERIFY2(close(now.value, d.value), qPrintable(now.label));
            street.setDimensionLive(d.handle, d.to);
            QVERIFY2(close(street.dimensions().value(d.handle).value, d.value),
                     qPrintable(now.label));
        }
        s.setParams(wide());
        street.setDimensionLive(7, {9.0, 9.0}); // no such handle
        street.setDimensionLive(-1, {9.0, 9.0});
        QVERIFY(s.params() == wide());

        // Held where the street stays one: lengths and slopes 0 or more, the gutter within the
        // road, a curb and a road above 0.
        street.setDimensionLive(1, {0.0, -1.0});
        QCOMPARE(s.curbHeight(), 1e-3);
        street.setDimensionLive(2, {-1.0, 0.0});
        QCOMPARE(s.gutterWidth(), 0.0);
        street.setDimensionLive(2, {99.0, 0.0});
        QCOMPARE(s.gutterWidth(), 20.0);
        QCOMPARE(street.dimensions().size(), 6); // no road beyond the gutter: no cross slope
        s.setParams(wide());
        street.setDimensionLive(3, {0.0, -1.0});
        QCOMPARE(s.gutterDepression(), 0.0);
        street.setDimensionLive(4, {-5.0, 0.0});
        QCOMPARE(s.crownWidth(), 2.0);
        s.setParams(wide());
        street.setDimensionLive(5, {0.0, -1.0});
        QCOMPARE(s.backingSlope(), 0.0);
        street.setDimensionLive(6, {0.0, -1.0});
        QCOMPARE(s.crossSlope(), 0.0);
        s.setParams(wide());
        street.setDimensionLive(0, {3.0, 0.0});
        QCOMPARE(s.backingWidth(), 0.0);
        ds = street.dimensions();
        QCOMPARE(ds.size(), 6); // no backing: no backing slope; the cross slope moves up one
        QCOMPARE(ds[5].label, QStringLiteral("Cross slope 2 %"));
        QCOMPARE(s.backingSlope(), 8.0); // kept for when the backing comes back
        // A road of no width keeps the least.
        Params p = wide();
        p.gutterWidth = 0.0;
        s.setParams(p);
        street.setDimensionLive(4, {-5.0, 0.0});
        QCOMPARE(s.crownWidth(), 1e-3);
        QVERIFY(street.validation().ok());
    }

    void eachChangeIsOneStepUndoneExactly()
    {
        StreetProvider s(QStringLiteral("ST1"));
        s.setParams(wide());
        StreetSection street(&s, false);
        QUndoStack stack;
        QVERIFY(!street.dimensionCommand(2, 2.0)); // unchanged: no step
        QVERIFY(!street.dimensionCommand(9, 2.0)); // no such handle
        QVERIFY(!street.dimensionCommand(-1, 2.0));

        street.setDimensionLive(2, {3.25, 0.0});
        QUndoCommand *change = street.dimensionCommand(2, 2.0);
        QVERIFY(change);
        QCOMPARE(change->text(), QStringLiteral("Change gutter width"));
        stack.push(change);
        QCOMPARE(s.gutterWidth(), 3.25);
        stack.undo();
        QVERIFY(s.params() == wide());
        stack.redo();
        QCOMPARE(s.gutterWidth(), 3.25);
        stack.undo();

        // Esc gives back the value exactly.
        street.setDimensionLive(3, {0.0, 0.123});
        street.restoreDimension(3, 0.1);
        QVERIFY(s.params() == wide());
        street.restoreDimension(9, 0.1); // no such handle
        QVERIFY(s.params() == wide());

        // The step held when the handle's neighbor goes: road down to the gutter.
        street.setDimensionLive(4, {1.0, 0.0});
        QCOMPARE(street.dimensions().size(), 6);
        change = street.dimensionCommand(4, 20.0);
        QVERIFY(change);
        QCOMPARE(change->text(), QStringLiteral("Change road width"));
        stack.push(change);
        stack.undo();
        QVERIFY(s.params() == wide());
        QCOMPARE(street.dimensions().size(), 7);

        // A street the engine refuses (no road roughness) has no section and no handles.
        QSignalSpy section(&street, &sg::SectionSource::sectionChanged);
        Params p = wide();
        p.roadRoughness = 0.0;
        s.setParams(p);
        QCOMPARE(section.count(), 1);
        QVERIFY(!street.validation().ok());
        QVERIFY(street.validation().message.contains(QStringLiteral("engine")));
        QVERIFY(street.dimensions().isEmpty());
        sg::SectionFullProperties full;
        QVERIFY(!street.fullProperties(&full));
        sg::SectionDepthProperties mid;
        QVERIFY(!street.propertiesAtDepth(0.3, &mid));
        s.setParams(wide());
        QVERIFY(street.validation().ok());
        QCOMPARE(street.dimensions().size(), 7);
    }

    void canvasDragsTheDimensions()
    {
        StreetProvider s(QStringLiteral("ST1"));
        s.setParams(narrow());
        StreetSection street(&s, false);
        QUndoStack stack;
        SectionGeometryCanvas canvas;
        canvas.resize(500, 400);
        canvas.setPoints(&street);
        canvas.setUndoStack(&stack);
        canvas.setUnitsSuffix(QStringLiteral("ft"));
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
        const auto hover = [&canvas](const QPointF &model) {
            mouse(&canvas, QEvent::MouseMove, canvas.mapFromModel(model), Qt::NoButton,
                  Qt::NoButton);
            return canvas.cursor().shape();
        };

        // Handles at one point move either way; one alone moves the way it measures.
        QCOMPARE(hover({1.5, 0.375}), Qt::SizeAllCursor);
        QDir().mkpath(outDir());
        const QPixmap shot = canvas.grab();
        QVERIFY(shot.save(outDir() + QStringLiteral("/street_gutter_hover.png")));
        // A diamond on each handle: those under the pointer filled with the highlight, the rest
        // with the base (on the wall's line, which would show without one).
        const QImage image = shot.toImage();
        const auto centerOf = [&](const QPointF &model) {
            return image.pixelColor(
                (canvas.mapFromModel(model) * shot.devicePixelRatio()).toPoint());
        };
        QCOMPARE(centerOf({1.5, 0.375}), canvas.palette().color(QPalette::Highlight));
        QCOMPARE(centerOf({0.0, 1.3}), canvas.palette().color(QPalette::Base));
        QCOMPARE(hover({0.0, 1.3}), Qt::SizeVerCursor);
        QCOMPARE(hover({3.0, 1.0}), Qt::ArrowCursor);

        // The gutter's handle dragged across sets its width, one step; undo gives back the street
        // exactly.
        drag({1.5, 0.375}, {2.5, 0.375}, false);
        QVERIFY2(close(s.gutterWidth(), 2.5, 1e-6), qPrintable(QString::number(s.gutterWidth())));
        QCOMPARE(s.gutterDepression(), 0.3);
        QCOMPARE(stack.count(), 1);
        QCOMPARE(stack.text(0), QStringLiteral("Change gutter width"));
        stack.undo();
        QVERIFY(s.params() == narrow());

        // Up and down, its depression.
        drag({1.5, 0.375}, {1.5, 0.775}, false);
        QVERIFY2(close(s.gutterDepression(), 0.7, 1e-6),
                 qPrintable(QString::number(s.gutterDepression())));
        QCOMPARE(s.gutterWidth(), 1.5);
        QCOMPARE(stack.count(), 1);
        QCOMPARE(stack.text(0), QStringLiteral("Change gutter depression"));
        stack.undo();
        QVERIFY(s.params() == narrow());

        // The curb's handle, up.
        drag({0.0, 1.3}, {0.5, 1.6}, false);
        QVERIFY2(close(s.curbHeight(), 1.3, 1e-6), qPrintable(QString::number(s.curbHeight())));
        stack.undo();
        QVERIFY(s.params() == narrow());

        // The crown's handle, up: its cross slope, the crown under the pointer.
        drag({6.0, 0.6}, {6.0, 0.9}, false);
        QVERIFY2(close(s.crossSlope(), 10.0, 1e-6), qPrintable(QString::number(s.crossSlope())));
        QCOMPARE(stack.text(0), QStringLiteral("Change cross slope"));
        stack.undo();
        QVERIFY(s.params() == narrow());

        // Esc puts it back exactly, with no step.
        const int count = stack.count();
        drag({6.0, 0.6}, {7.0, 0.65}, true);
        QVERIFY(s.params() == narrow());
        QCOMPARE(stack.count(), count);
        QCOMPARE(stack.index(), 0);

        // The water stands from the foot of the curb.
        canvas.setWaterDepth(0.5);
        QVERIFY(close(canvas.waterLevel(), 0.5));

        // A street as streets are (60 across, 0.6 deep) is drawn 25 times taller, so the backing's
        // and the curb's handles on the curb's face, 0.1 apart, can each be taken.
        s.setParams(Params{});
        canvas.zoomToExtents();
        QCOMPARE(canvas.verticalExaggeration(), 25.0);
        const QVector<Dimension> ds = street.dimensions();
        QVERIFY(at(ds[0].at, 0.0, 0.6) && at(ds[1].at, 0.0, 0.5));
        const double apart = canvas.mapFromModel(ds[1].at).y() - canvas.mapFromModel(ds[0].at).y();
        QVERIFY2(apart >= 16.0, qPrintable(QString::number(apart)));
        QCOMPARE(hover(ds[0].at), Qt::SizeHorCursor);
        QCOMPARE(hover(ds[1].at), Qt::SizeVerCursor);
        QVERIFY(canvas.grab().save(outDir() + QStringLiteral("/street_default_exaggerated.png")));
    }
};

QTEST_MAIN(TestStreetSection)
#include "test_street_section.moc"
