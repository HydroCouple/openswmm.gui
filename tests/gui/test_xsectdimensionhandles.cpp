/**
 * @file      test_xsectdimensionhandles.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 Phase 5d-1b — the dimension handles of every parametric cross-section,
 *            checked against the engine's own section: each handle sits on the engine's outline,
 *            gives back its value where it sits, follows the pointer along its axis, and never
 *            gives a value the engine refuses.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include <QtTest>

#include "ui/properties/xsectshapegeom.h"
#include "ui/sectionview/xsectdimensionhandles.h"
#include "ui/sectionview/xsectsampler.h"

#include <openswmm/engine/openswmm_links.h>

#include <algorithm>
#include <array>
#include <cmath>

using openswmmvis::sectionview::XsectDimensionHandle;
using openswmmvis::sectionview::xsectDimensionHandles;
using openswmmvis::sectionview::xsectDimensionRounded;
using openswmmvis::sectionview::xsectDimensionValue;
using openswmmvis::sectionview::XsectSampler;
using Geom = std::array<double, 4>;

namespace
{
struct Case {
    int shape;
    Geom geom;
    QVector<int> handled;
};

//! One section of every parametric shape, with the slots that have handles. Radii are at least
//! half the width, as the engine takes them; the trapezoid's slopes differ.
const QVector<Case> &cases()
{
    static const QVector<Case> all = {
        {SWMM_XSECT_CIRCULAR, {2.0, 0.0, 0.0, 0.0}, {1}},
        {SWMM_XSECT_FORCE_MAIN, {2.0, 130.0, 0.0, 0.0}, {1}},
        {SWMM_XSECT_FILLED_CIRCULAR, {2.0, 0.5, 0.0, 0.0}, {1, 2}},
        {SWMM_XSECT_RECT_CLOSED, {1.5, 2.5, 0.0, 0.0}, {1, 2}},
        {SWMM_XSECT_RECT_OPEN, {1.5, 2.5, 0.0, 0.0}, {1, 2}},
        {SWMM_XSECT_TRAPEZOIDAL, {1.0, 2.0, 1.0, 2.0}, {1, 2, 3, 4}},
        {SWMM_XSECT_TRIANGULAR, {1.0, 3.0, 0.0, 0.0}, {1, 2}},
        {SWMM_XSECT_PARABOLIC, {1.0, 3.0, 0.0, 0.0}, {1, 2}},
        {SWMM_XSECT_POWER, {1.0, 3.0, 2.0, 0.0}, {1, 2, 3}},
        {SWMM_XSECT_RECT_TRIANG, {2.0, 3.0, 0.6, 0.0}, {1, 2, 3}},
        {SWMM_XSECT_RECT_ROUND, {2.0, 3.0, 2.5, 0.0}, {1, 2, 3}},
        {SWMM_XSECT_MOD_BASKET, {2.0, 3.0, 2.5, 0.0}, {1, 2, 3}},
        {SWMM_XSECT_HORIZ_ELLIPSE, {1.5, 2.5, 0.0, 0.0}, {1, 2}},
        {SWMM_XSECT_VERT_ELLIPSE, {2.5, 1.5, 0.0, 0.0}, {1, 2}},
        {SWMM_XSECT_ARCH, {1.5, 2.5, 0.0, 0.0}, {1, 2}},
        {SWMM_XSECT_EGGSHAPED, {2.0, 0.0, 0.0, 0.0}, {1}},
        {SWMM_XSECT_HORSESHOE, {2.0, 0.0, 0.0, 0.0}, {1}},
        {SWMM_XSECT_GOTHIC, {2.0, 0.0, 0.0, 0.0}, {1}},
        {SWMM_XSECT_CATENARY, {2.0, 0.0, 0.0, 0.0}, {1}},
        {SWMM_XSECT_SEMIELLIPTICAL, {2.0, 0.0, 0.0, 0.0}, {1}},
        {SWMM_XSECT_BASKETHANDLE, {2.0, 0.0, 0.0, 0.0}, {1}},
        {SWMM_XSECT_SEMICIRCULAR, {2.0, 0.0, 0.0, 0.0}, {1}},
    };
    return all;
}

//! Shapes drawn from a table, a transect, a street or a curve, or not at all.
bool notParametric(int shape)
{
    return shape == SWMM_XSECT_IRREGULAR || shape == SWMM_XSECT_CUSTOM ||
           shape == SWMM_XSECT_STREET || shape == SWMM_XSECT_POLYGON || shape == SWMM_XSECT_DUMMY;
}

//! The engine tabulates where an ellipse or arch is widest: its widths there are table values.
bool tabulatedWidth(int shape)
{
    return shape == SWMM_XSECT_HORIZ_ELLIPSE || shape == SWMM_XSECT_VERT_ELLIPSE ||
           shape == SWMM_XSECT_ARCH;
}

bool close(double a, double b, double rel = 1e-9)
{
    return std::abs(a - b) <= rel * std::max({1.0, std::abs(a), std::abs(b)});
}

QString name(const Case &c, const XsectDimensionHandle &h)
{
    return QStringLiteral("%1 slot %2").arg(openswmmvis::xsectShapeName(c.shape)).arg(h.slot);
}

double along(const XsectDimensionHandle &h, const QPointF &p)
{
    return h.axis == Qt::Horizontal ? p.x() : p.y();
}

//! \p h's anchor moved by \p by along its axis, away from the centerline for a side handle.
QPointF moved(const XsectDimensionHandle &h, double by)
{
    if (h.axis == Qt::Vertical)
        return h.anchor + QPointF(0.0, by);
    return h.anchor + QPointF(h.anchor.x() < 0.0 ? -by : by, 0.0);
}

//! How many handles the cases have, so that no loop below passes by checking none.
int handleCount()
{
    int n = 0;
    for (const Case &c : cases())
        n += c.handled.size();
    return n;
}

bool engineTakes(int shape, const Geom &g)
{
    const XsectSampler s = XsectSampler::fromShape(shape, g[0], g[1], g[2], g[3], true);
    return s.isValid() && s.fullProps().yFull > 0.0;
}
} // namespace

class TestXsectDimensionHandles : public QObject
{
    Q_OBJECT

private slots:
    void everyParametricShapeHasItsHandles()
    {
        for (const auto &row : openswmmvis::kXsectShapes) {
            if (notParametric(row.engineId))
                continue;
            const auto it = std::find_if(cases().cbegin(), cases().cend(),
                                         [&](const Case &c) { return c.shape == row.engineId; });
            QVERIFY2(it != cases().cend(), row.name);
        }
        for (const Case &c : cases()) {
            QVector<int> handled;
            for (const XsectDimensionHandle &h : xsectDimensionHandles(c.shape, c.geom))
                handled << h.slot;
            QCOMPARE(handled, c.handled);
        }
    }

    void noHandleWithoutADimension()
    {
        // A standard-size ellipse or arch: a size code in geom3, or geom1 alone (SWMM 5.0).
        for (int shape : {int(SWMM_XSECT_HORIZ_ELLIPSE), int(SWMM_XSECT_ARCH)}) {
            QVERIFY(xsectDimensionHandles(shape, {1.5, 2.5, 3.0, 0.0}).isEmpty());
            QVERIFY(xsectDimensionHandles(shape, {3.0, 0.0, 0.0, 0.0}).isEmpty());
        }
        for (int shape : {int(SWMM_XSECT_IRREGULAR), int(SWMM_XSECT_CUSTOM), int(SWMM_XSECT_STREET),
                          int(SWMM_XSECT_POLYGON), int(SWMM_XSECT_DUMMY)})
            QVERIFY(xsectDimensionHandles(shape, {2.0, 1.0, 1.0, 1.0}).isEmpty());
        // A force main's roughness is no length: it keeps its value.
        QCOMPARE(xsectDimensionValue(SWMM_XSECT_FORCE_MAIN, 2, {2.0, 130.0, 0.0, 0.0},
                                     QPointF(5.0, 5.0), true),
                 130.0);
    }

    void handlesSitOnTheEngineOutline()
    {
        int checked = 0;
        for (const Case &c : cases()) {
            const XsectSampler s =
                XsectSampler::fromShape(c.shape, c.geom[0], c.geom[1], c.geom[2], c.geom[3], true);
            QVERIFY2(s.isValid(), openswmmvis::xsectShapeName(c.shape).toLatin1());
            // A filled pipe is drawn from its own invert: the engine's depths start at the fill.
            const double invert = c.shape == SWMM_XSECT_FILLED_CIRCULAR ? c.geom[1] : 0.0;
            const double rel = tabulatedWidth(c.shape) ? 2e-3 : 1e-9;
            for (const XsectDimensionHandle &h : xsectDimensionHandles(c.shape, c.geom)) {
                ++checked;
                const double depth = h.anchor.y() - invert;
                if (h.anchor.x() == 0.0) { // the crown, or the top of a filled pipe's fill
                    QVERIFY2(close(depth, h.slot == 1 ? s.fullProps().yFull : 0.0),
                             qPrintable(name(c, h)));
                    continue;
                }
                const QVector<double> width = s.widthsAtDepths({depth});
                QVERIFY2(width.size() == 1 && close(std::abs(h.anchor.x()), 0.5 * width[0], rel),
                         qPrintable(QStringLiteral("%1: x %2, half width %3 at depth %4")
                                        .arg(name(c, h))
                                        .arg(h.anchor.x())
                                        .arg(width.value(0) / 2.0)
                                        .arg(depth)));
            }
        }
        QCOMPARE(checked, handleCount());
    }

    void aHandleGivesBackItsValue()
    {
        int checked = 0;
        for (const Case &c : cases())
            for (const XsectDimensionHandle &h : xsectDimensionHandles(c.shape, c.geom)) {
                ++checked;
                const double v = xsectDimensionValue(c.shape, h.slot, c.geom, h.anchor, true);
                QVERIFY2(close(v, c.geom[h.slot - 1]), qPrintable(QStringLiteral("%1: %2 for %3")
                                                                      .arg(name(c, h))
                                                                      .arg(v)
                                                                      .arg(c.geom[h.slot - 1])));
            }
        QCOMPARE(checked, handleCount());
    }

    void aHandleFollowsThePointer()
    {
        int checked = 0;
        for (const Case &c : cases()) {
            const double size = std::max(c.geom[0], c.geom[1] < 10.0 ? c.geom[1] : 0.0);
            for (const XsectDimensionHandle &h : xsectDimensionHandles(c.shape, c.geom))
                for (double by : {0.1 * size, -0.05 * size}) {
                    ++checked;
                    const QPointF to = moved(h, by);
                    Geom after = c.geom;
                    after[h.slot - 1] = xsectDimensionValue(c.shape, h.slot, c.geom, to, true);
                    QVERIFY2(engineTakes(c.shape, after), qPrintable(name(c, h)));
                    const QVector<XsectDimensionHandle> now = xsectDimensionHandles(c.shape, after);
                    const auto it = std::find_if(now.cbegin(), now.cend(),
                                                 [&](const auto &n) { return n.slot == h.slot; });
                    QVERIFY(it != now.cend());
                    QVERIFY2(close(along(*it, it->anchor), along(h, to)),
                             qPrintable(QStringLiteral("%1 moved by %2: at %3, not %4")
                                            .arg(name(c, h))
                                            .arg(by)
                                            .arg(along(*it, it->anchor))
                                            .arg(along(h, to))));
                }
        }
        QCOMPARE(checked, 2 * handleCount());
    }

    void farDragsStayWithinTheShape()
    {
        int checked = 0;
        for (const Case &c : cases())
            for (const XsectDimensionHandle &h : xsectDimensionHandles(c.shape, c.geom))
                for (double by : {-1000.0, -1.0, 1.0, 1000.0}) {
                    ++checked;
                    Geom after = c.geom;
                    const double v =
                        xsectDimensionValue(c.shape, h.slot, c.geom, moved(h, by), true);
                    after[h.slot - 1] = v;
                    QVERIFY2(
                        std::isfinite(v) && engineTakes(c.shape, after),
                        qPrintable(
                            QStringLiteral("%1 moved by %2: %3").arg(name(c, h)).arg(by).arg(v)));
                }
        QCOMPARE(checked, 4 * handleCount());
        // The limits the shapes have, most of which the engine does not enforce itself. A depth
        // and a width shrink to a thousandth of their start in one drag at most.
        QCOMPARE(xsectDimensionValue(SWMM_XSECT_CIRCULAR, 1, {2.0, 0, 0, 0}, {0, -5}, true), 0.002);
        QCOMPARE(xsectDimensionValue(SWMM_XSECT_RECT_OPEN, 2, {1, 2, 0, 0}, {-5, 0.5}, true),
                 0.002);
        // A trapezoid's bottom closes to a triangle and its slopes stop at vertical walls.
        QCOMPARE(xsectDimensionValue(SWMM_XSECT_TRAPEZOIDAL, 2, {1, 2, 1, 2}, {-5, 0}, true), 0.0);
        QCOMPARE(xsectDimensionValue(SWMM_XSECT_TRAPEZOIDAL, 3, {1, 2, 1, 2}, {5, 1}, true), 0.0);
        QCOMPARE(xsectDimensionValue(SWMM_XSECT_TRAPEZOIDAL, 4, {1, 2, 1, 2}, {-5, 1}, true), 0.0);
        // A fill stays between the pipe's invert and a millionth of the pipe below its crown.
        QCOMPARE(xsectDimensionValue(SWMM_XSECT_FILLED_CIRCULAR, 2, {2, 0.5, 0, 0}, {0, -9}, true),
                 0.0);
        QCOMPARE(xsectDimensionValue(SWMM_XSECT_FILLED_CIRCULAR, 2, {2, 0.5, 0, 0}, {0, 9}, true),
                 2.0 * (1.0 - 1e-6));
        // A RECT_TRIANG's triangle stays below its crown, whichever of the two is dragged.
        const double triangle =
            xsectDimensionValue(SWMM_XSECT_RECT_TRIANG, 3, {2, 3, 0.6, 0}, {1.5, 9}, true);
        QVERIFY(triangle > 1.9 && triangle < 2.0);
        QVERIFY(xsectDimensionValue(SWMM_XSECT_RECT_TRIANG, 1, {2, 3, 0.6, 0}, {0, 0}, true) > 0.6);
        // A power section's mid-depth width goes toward a rectangle's outward and toward a needle's
        // inward: its exponent grows and shrinks, and never turns negative.
        const double outward =
            xsectDimensionValue(SWMM_XSECT_POWER, 3, {1, 3, 2, 0}, {9, 0.5}, true);
        const double inward =
            xsectDimensionValue(SWMM_XSECT_POWER, 3, {1, 3, 2, 0}, {-9, 0.5}, true);
        QVERIFY2(outward > 1000.0, qPrintable(QString::number(outward)));
        QVERIFY2(inward > 0.0 && inward < 0.1, qPrintable(QString::number(inward)));
        // An arc no taller than its section: RECT_ROUND 1 deep and 3 wide holds a bottom arc that
        // rises 1 at most, radius (1 + 2.25) / 2 = 1.625 at least.
        const double radius =
            xsectDimensionValue(SWMM_XSECT_RECT_ROUND, 3, {1, 3, 2.5, 0}, {1.5, 9}, true);
        QVERIFY2(close(radius, 1.625, 1e-6), qPrintable(QString::number(radius, 'g', 10)));
        // The engine takes a radius under half the width as half the width: the arcs' handles sit
        // where its half-circle meets the walls, 1.5 up from the invert or down from the crown.
        QCOMPARE(xsectDimensionHandles(SWMM_XSECT_RECT_ROUND, {2, 3, 1, 0}).at(2).anchor.y(), 1.5);
        QCOMPARE(xsectDimensionHandles(SWMM_XSECT_MOD_BASKET, {2, 3, 1, 0}).at(2).anchor.y(), 0.5);
    }

    void aValueFitsItsBox()
    {
        // The link editor's boxes hold 4 places.
        QCOMPARE(xsectDimensionRounded(SWMM_XSECT_CIRCULAR, 1, {2, 0, 0, 0}, 2.345678, 4, true),
                 2.3457);
        // A fill dragged past the crown stops a millionth of the pipe below it, which 4 places
        // round onto the crown, where the engine refuses it: one place below.
        const Geom filled{2, 0.5, 0, 0};
        QCOMPARE(xsectDimensionRounded(
                     SWMM_XSECT_FILLED_CIRCULAR, 2, filled,
                     xsectDimensionValue(SWMM_XSECT_FILLED_CIRCULAR, 2, filled, {0, 9}, true), 4,
                     true),
                 1.9999);
        // A small pipe shrunk to a thousandth of its diameter: one place, not 0.
        const Geom small{0.01, 0, 0, 0};
        const double tiny = xsectDimensionValue(SWMM_XSECT_CIRCULAR, 1, small, {0, -5}, true);
        QCOMPARE(tiny, 1e-5);
        QCOMPARE(xsectDimensionRounded(SWMM_XSECT_CIRCULAR, 1, small, tiny, 4, true), 1e-4);
        // An ellipse's span closed to 0 would make the engine read its rise of 2 as a standard
        // size code: one place, not 0.
        const Geom ellipse{2, 0.04, 0, 0};
        const double span = xsectDimensionValue(SWMM_XSECT_HORIZ_ELLIPSE, 2, ellipse, {0, 0}, true);
        QCOMPARE(span, 4e-5);
        QCOMPARE(xsectDimensionRounded(SWMM_XSECT_HORIZ_ELLIPSE, 2, ellipse, span, 4, true), 1e-4);
        // A trapezoid's bottom closed to a triangle stays 0.
        QCOMPARE(xsectDimensionRounded(SWMM_XSECT_TRAPEZOIDAL, 2, {1, 2, 1, 2}, 0.0, 4, true), 0.0);
        // RECT_ROUND 1.0001 deep and 3 wide: its smallest bottom radius, about 1.62494, rounds
        // down to 1.6249, whose arc rises past the crown; 1.625 is taken.
        const Geom round{1.0001, 3, 2.5, 0};
        const double radius = xsectDimensionValue(SWMM_XSECT_RECT_ROUND, 3, round, {1.5, 9}, true);
        QVERIFY2(radius > 1.62490 && radius < 1.62495,
                 qPrintable(QString::number(radius, 'g', 10)));
        QCOMPARE(xsectDimensionRounded(SWMM_XSECT_RECT_ROUND, 3, round, radius, 4, true), 1.625);
    }
};

QTEST_MAIN(TestXsectDimensionHandles)
#include "test_xsectdimensionhandles.moc"
