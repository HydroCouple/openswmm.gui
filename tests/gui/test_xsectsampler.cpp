/**
 * @file      test_xsectsampler.cpp
 * @brief     Slice SP.1 — engine cross-section sampler contract.
 *
 * Pins the three things the section-preview panels depend on:
 *   1. Every shape the GUI's picker surfaces produces a valid engine handle
 *      from its nominal geoms — a shape that fails here silently degrades to
 *      the placeholder icon and an empty preview.
 *   2. The sampled outline agrees with the engine's own full properties
 *      (max width, full depth) — i.e. the drawing is the real geometry, not a
 *      decorative approximation.
 *   3. Shape ids round-trip. openswmm_xsect.h takes SWMM_XSectShape codes from
 *      openswmm_links.h, the same numbering xsectshapegeom.h uses; this test
 *      is what fails loudly if a future engine renumbering breaks that.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest>

#include "ui/properties/xsectshapegeom.h"
#include "ui/sectionview/sectiondiagram.h"
#include "ui/sectionview/xsectsampler.h"
#include "ui/sectionview/xsecticonrenderer.h"

#include <openswmm/engine/openswmm_links.h>

#include <QtMath> // guarantees M_PI on MSVC

#include <algorithm>
#include <cmath>

using openswmmvis::sectionview::XsectFullProps;
using openswmmvis::sectionview::XsectSampler;

class TestXsectSampler : public QObject
{
    Q_OBJECT

private slots:
    /**
     * @brief Verify default/zero-depth circular samplers are invalid with empty geometry and
     * zero full properties.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void invalidSamplerIsInert();
    /**
     * @brief Verify D2 metric circle depth/width within1e-6 and full area/radius/mid-depth width
     * within1e-3.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void circularMatchesClosedForm();
    /**
     * @brief Verify area, width and hydraulic radius at a depth are the engine's: full values at
     * the crown, the width ladder's width at mid-depth, and nothing from an invalid sampler.
     */
    void propertiesAtDepthAreTheEngines();
    /**
     * @brief Verify nominal non-tabulated/non-DUMMY shapes build a valid sampler and >=3-point
     * outline; tabulated/geometry-less rows skip.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void everySurfacedShapeBuilds();
    /**
     * @brief Register every GUI shape picker ID/name as QtTest rows for standalone nominal
     * geometry checks.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void everySurfacedShapeBuilds_data();
    /**
     * @brief Verify outline depth within1e-6, width between0.999*wMax and wMax+1e-9, invert y
     * within1e-9.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void outlineMatchesFullProperties();
    /**
     * @brief Register six shape/depth/width combinations for engine/outline extent parity.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void outlineMatchesFullProperties_data();
    /**
     * @brief Verify egg outline has2*(samples+1) mirrored points with matching heights
     * within1e-9.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void outlineIsSymmetricAndClosed();
    /**
     * @brief Verify cosine ladder concentrates points near invert and samples circle mid-depth
     * exactly within1e-12.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void outlineIsDenserWhereCurvatureIsHighest();
    /**
     * @brief Verify a valid DUMMY sampler returns an empty outline; invalid DUMMY is also
     * tolerated.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void dummyHasNoGeometry();
    /**
     * @brief Verify successfully constructed standalone non-tabulated sampler reports requested
     * engine shape ID.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void shapeIdRoundTrips();
    /**
     * @brief Verify sampler move construction/assignment transfers validity and leaves sources
     * inert for safe destruction.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void moveTransfersOwnership();
    /**
     * @brief Verify rectangular open channel reports open while circular pipe reports closed.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void openChannelsReportOpen();

    // Tabulated shapes — the ones geom1..4 cannot describe.
    /**
     * @brief Verify compound raw transect builds an open sampler and outline extents agree with
     * engine depth/width.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void irregularFromTransectData();
    /**
     * @brief Verify one-station transect and zero channel roughness refuse sampler construction.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void irregularRejectsBadInput();
    /**
     * @brief Verify metric street sampler builds positive depth with engine-open true and
     * rejects zero width/invalid side count.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void streetFromParameters();
    /**
     * @brief Verify normalized custom width/depth curve yields full depth2 and refuses zero
     * depth/one-point ladder.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void customFromShapeCurve();
    /**
     * @brief Verify every non-DUMMY112x84 icon is nonnull and differs pixelwise from DUMMY
     * placeholder; DUMMY row skips.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void everyShapeGetsANonPlaceholderIcon();
    /**
     * @brief Register all surfaced engine shape IDs for icon regression rows.
     * @note Local RAII section sampler handles; numeric geometry in metric model convention, no
     * engine model/source file mutations. Icon cases require QApplication/pixmap support. Tests
     * are documented here, not run.
     */
    void everyShapeGetsANonPlaceholderIcon_data();
    /**
     * @brief Verify an open section's palette tile strokes its invert and leaves only the top
     * open: RECT_OPEN, TRAPEZOIDAL and IRREGULAR (flat inverts) drew no line along the bottom,
     * so they read as open at the bottom. RECT_CLOSED is the control (stroked top and bottom).
     */
    void openTilesDrawTheirInvert();
    /** @brief Register the open shapes with a flat invert and the closed control. */
    void openTilesDrawTheirInvert_data();
    /**
     * @brief The POLYGON tile draws a free boundary, not a section mirrored about its
     * centerline as every engine-sampled tile is, so it reads as "draw your own".
     */
    void polygonTileIsAFreeBoundary();
};

// ---------------------------------------------------------------------------

void TestXsectSampler::invalidSamplerIsInert()
{
    XsectSampler s;
    QVERIFY(!s.isValid());
    QCOMPARE(s.shape(), -1);
    QVERIFY(s.outline().isEmpty());
    QVERIFY(s.widthsAtDepths({0.0, 1.0}).isEmpty());

    const XsectFullProps p = s.fullProps();
    QCOMPARE(p.yFull, 0.0);
    QCOMPARE(p.aFull, 0.0);

    // A degenerate request must fail rather than produce a zero-size section.
    XsectSampler bad = XsectSampler::fromShape(SWMM_XSECT_CIRCULAR, 0.0, 0, 0, 0, true);
    QVERIFY(!bad.isValid());
}

void TestXsectSampler::circularMatchesClosedForm()
{
    constexpr double D = 2.0;
    XsectSampler s = XsectSampler::fromShape(SWMM_XSECT_CIRCULAR, D, 0, 0, 0, true);
    QVERIFY(s.isValid());

    const XsectFullProps p = s.fullProps();
    QVERIFY(qFuzzyCompare(p.yFull + 1.0, D + 1.0));
    QVERIFY(std::abs(p.wMax - D) < 1.0e-6);
    // Area of a full circle, and R = A/P = D/4.
    QVERIFY(std::abs(p.aFull - M_PI * D * D / 4.0) < 1.0e-3);
    QVERIFY(std::abs(p.rFull - D / 4.0) < 1.0e-3);

    // Width at mid-depth is the diameter; at the springline of a circle the
    // chord is widest.
    const QVector<double> w = s.widthsAtDepths({D / 2.0});
    QCOMPARE(w.size(), 1);
    QVERIFY(std::abs(w.at(0) - D) < 1.0e-3);
}

void TestXsectSampler::everySurfacedShapeBuilds_data()
{
    QTest::addColumn<int>("shape");
    QTest::addColumn<QString>("name");
    for (const auto &row : openswmmvis::kXsectShapes)
        QTest::newRow(row.name) << row.engineId << QString::fromLatin1(row.name);
}

void TestXsectSampler::everySurfacedShapeBuilds()
{
    QFETCH(int, shape);
    QFETCH(QString, name);

    // IRREGULAR / CUSTOM / STREET are tabulated — they have no standalone
    // geometry and are drawn from their tables, not from geom1..4. DUMMY has
    // no geometry by definition.
    if (shape == SWMM_XSECT_IRREGULAR || shape == SWMM_XSECT_CUSTOM || shape == SWMM_XSECT_STREET ||
        shape == SWMM_XSECT_POLYGON || shape == SWMM_XSECT_DUMMY)
        QSKIP("tabulated or geometry-less shape");

    double g1 = 0, g2 = 0, g3 = 0, g4 = 0;
    openswmmvis::sectionview::nominalGeomsFor(shape, g1, g2, g3, g4);

    XsectSampler s = XsectSampler::fromShape(shape, g1, g2, g3, g4, true);
    QVERIFY2(s.isValid(), qPrintable(QStringLiteral("%1 rejected its nominal geoms").arg(name)));

    const QPolygonF outline = s.outline(64);
    QVERIFY2(outline.size() >= 3, qPrintable(QStringLiteral("%1 produced no outline").arg(name)));
}

void TestXsectSampler::outlineMatchesFullProperties_data()
{
    QTest::addColumn<int>("shape");
    QTest::addColumn<double>("g1");
    QTest::addColumn<double>("g2");

    QTest::newRow("circular") << int(SWMM_XSECT_CIRCULAR) << 1.5 << 0.0;
    QTest::newRow("rect_closed") << int(SWMM_XSECT_RECT_CLOSED) << 2.0 << 1.2;
    QTest::newRow("egg") << int(SWMM_XSECT_EGGSHAPED) << 1.8 << 0.0;
    QTest::newRow("horseshoe") << int(SWMM_XSECT_HORSESHOE) << 1.4 << 0.0;
    QTest::newRow("triangular") << int(SWMM_XSECT_TRIANGULAR) << 1.0 << 2.0;
    QTest::newRow("horiz_ell") << int(SWMM_XSECT_HORIZ_ELLIPSE) << 1.0 << 1.6;
}

void TestXsectSampler::outlineMatchesFullProperties()
{
    QFETCH(int, shape);
    QFETCH(double, g1);
    QFETCH(double, g2);

    XsectSampler s = XsectSampler::fromShape(shape, g1, g2, 0, 0, true);
    QVERIFY(s.isValid());

    const XsectFullProps p = s.fullProps();
    const QPolygonF outline = s.outline(256);
    QVERIFY(outline.size() >= 3);

    const QRectF b = outline.boundingRect();

    // The outline's own extents must reproduce what the engine reports, which
    // is the whole point of sampling rather than approximating.
    QVERIFY2(std::abs(b.height() - p.yFull) < 1.0e-6,
             qPrintable(QStringLiteral("height %1 vs yFull %2").arg(b.height()).arg(p.yFull)));
    // Width gets a RELATIVE tolerance because the two numbers do not come from
    // the same place in the engine. wMax is reported from the shape parameter;
    // the widths come from swmm_xsect_width_of_depth, which for the shapes
    // SWMM stores as normalized tables (HORSESHOE, HORIZ_ELLIPSE, …) peaks at
    // exactly 0.9992 of it — the table's own peak entry. Measured with
    // tests/scratch/sp_wmax_probe.c: the shortfall is bit-identical at 64,
    // 256, 512 and 4096 rungs, so it is the table, not the depth ladder.
    // Analytic shapes (CIRCULAR) hit wMax exactly.
    QVERIFY2(b.width() <= p.wMax + 1.0e-9 && b.width() >= 0.999 * p.wMax,
             qPrintable(QStringLiteral("width %1 vs wMax %2 (ratio %3)")
                            .arg(b.width())
                            .arg(p.wMax)
                            .arg(p.wMax > 0 ? b.width() / p.wMax : 0.0)));

    // y is measured up from the invert, so the ring starts on y = 0.
    QVERIFY(std::abs(b.top()) < 1.0e-9);
}

void TestXsectSampler::outlineIsSymmetricAndClosed()
{
    XsectSampler s = XsectSampler::fromShape(SWMM_XSECT_EGGSHAPED, 1.5, 0, 0, 0, true);
    QVERIFY(s.isValid());

    constexpr int kSamples = 32;
    const QPolygonF outline = s.outline(kSamples);
    // Right half (kSamples+1 points) followed by the mirrored left half.
    QCOMPARE(outline.size(), 2 * (kSamples + 1));

    for (int i = 0; i <= kSamples; ++i) {
        const QPointF r = outline.at(i);
        const QPointF l = outline.at(outline.size() - 1 - i);
        QVERIFY(std::abs(r.x() + l.x()) < 1.0e-9); // mirrored in x
        QVERIFY(std::abs(r.y() - l.y()) < 1.0e-9); // at the same depth
    }
}

void TestXsectSampler::outlineIsDenserWhereCurvatureIsHighest()
{
    // The depth ladder is cosine-spaced, not uniform: a circular pipe's width
    // changes fastest at the invert and the crown, so a uniform ladder leaves
    // those visibly faceted. Assert the distribution rather than the look —
    // the outer tenth of the depth range must hold more points than the
    // middle tenth, which is exactly backwards for a uniform ladder.
    XsectSampler s = XsectSampler::fromShape(SWMM_XSECT_CIRCULAR, 1.0, 0, 0, 0, true);
    QVERIFY(s.isValid());

    const int kSamples = 64;
    const QPolygonF outline = s.outline(kSamples);
    const double yFull = s.fullProps().yFull;

    int nearInvert = 0, nearMid = 0;
    for (int i = 0; i <= kSamples; ++i) { // right half only
        const double y = outline.at(i).y();
        if (y < 0.10 * yFull)
            ++nearInvert;
        if (y > 0.45 * yFull && y < 0.55 * yFull)
            ++nearMid;
    }
    QVERIFY2(nearInvert > nearMid,
             qPrintable(QStringLiteral("invert %1 vs mid %2 — ladder looks uniform")
                            .arg(nearInvert)
                            .arg(nearMid)));

    // Mid-depth must still be sampled EXACTLY for even sample counts: that is
    // where a circle's widest chord lies, and the outline's bounding box is
    // checked against the engine's own wMax.
    QVERIFY(std::abs(outline.at(kSamples / 2).y() - 0.5 * yFull) < 1.0e-12);
}

void TestXsectSampler::dummyHasNoGeometry()
{
    XsectSampler s = XsectSampler::fromShape(SWMM_XSECT_DUMMY, 1.0, 0, 0, 0, true);
    // DUMMY constructs successfully but every query returns 0, so there is
    // nothing to draw — the builders rely on the empty outline to show their
    // "no geometry" message rather than a zero-size blob.
    if (s.isValid())
        QVERIFY(s.outline().isEmpty());
}

void TestXsectSampler::shapeIdRoundTrips()
{
    for (const auto &row : openswmmvis::kXsectShapes) {
        if (row.engineId == SWMM_XSECT_IRREGULAR || row.engineId == SWMM_XSECT_CUSTOM ||
            row.engineId == SWMM_XSECT_STREET)
            continue;

        double g1 = 0, g2 = 0, g3 = 0, g4 = 0;
        openswmmvis::sectionview::nominalGeomsFor(row.engineId, g1, g2, g3, g4);
        XsectSampler s = XsectSampler::fromShape(row.engineId, g1, g2, g3, g4, true);
        if (!s.isValid())
            continue;

        QVERIFY2(s.shape() == row.engineId,
                 qPrintable(QStringLiteral("%1: asked %2, engine reports %3")
                                .arg(row.name)
                                .arg(row.engineId)
                                .arg(s.shape())));
    }
}

void TestXsectSampler::moveTransfersOwnership()
{
    XsectSampler a = XsectSampler::fromShape(SWMM_XSECT_CIRCULAR, 1.0, 0, 0, 0, true);
    QVERIFY(a.isValid());

    XsectSampler b = std::move(a);
    QVERIFY(b.isValid());
    QVERIFY(!a.isValid()); // NOLINT(bugprone-use-after-move) — checked

    XsectSampler c;
    c = std::move(b);
    QVERIFY(c.isValid());
    QVERIFY(!b.isValid()); // NOLINT(bugprone-use-after-move) — checked
    // Destruction of all three must not double-free the handle; the test
    // passing under ASan is the assertion.
}

void TestXsectSampler::openChannelsReportOpen()
{
    XsectSampler open = XsectSampler::fromShape(SWMM_XSECT_RECT_OPEN, 1.0, 1.0, 0, 0, true);
    QVERIFY(open.isValid());
    QVERIFY(open.fullProps().open);

    XsectSampler closed = XsectSampler::fromShape(SWMM_XSECT_CIRCULAR, 1.0, 0, 0, 0, true);
    QVERIFY(closed.isValid());
    QVERIFY(!closed.fullProps().open);
}

// ---------------------------------------------------------------------------
// Tabulated shapes
// ---------------------------------------------------------------------------

void TestXsectSampler::irregularFromTransectData()
{
    // Symmetric compound channel: overbanks at elevation 1.0, main channel
    // invert at 0.0 → 1.0 deep, 12.0 wide at the top of bank.
    const QVector<double> stations{0.0, 2.0, 4.0, 5.0, 7.0, 8.0, 10.0, 12.0};
    const QVector<double> elevations{1.0, 0.7, 0.55, 0.0, 0.0, 0.55, 0.7, 1.0};

    XsectSampler s =
        XsectSampler::fromTransect(stations, elevations, 4.0, 8.0, 0.05, 0.03, 0.05, 1.0, true);
    QVERIFY2(s.isValid(), "engine rejected a well-formed transect");

    const XsectFullProps p = s.fullProps();
    QVERIFY(p.yFull > 0.0);
    QVERIFY(p.wMax > 0.0);
    QVERIFY(p.open); // a natural channel is open at the top

    const QPolygonF outline = s.outline(128);
    QVERIFY(outline.size() >= 3);
    // The drawn extents must still agree with what the engine reports, exactly
    // as for the parametric shapes — that equivalence is the whole reason the
    // panels can treat tabulated and parametric sections identically.
    QVERIFY(std::abs(outline.boundingRect().height() - p.yFull) < 1.0e-6);
    QVERIFY(std::abs(outline.boundingRect().width() - p.wMax) < 1.0e-3);
}

void TestXsectSampler::irregularRejectsBadInput()
{
    // Fewer than two stations, and a zero channel roughness (which would make
    // the conveyance-weighted hydraulic-radius table meaningless), must both
    // fail rather than produce a bogus section.
    QVERIFY(
        !XsectSampler::fromTransect({0.0}, {1.0}, 0.0, 0.0, 0.03, 0.03, 0.03, 1.0, true).isValid());
    QVERIFY(!XsectSampler::fromTransect({0.0, 1.0}, {1.0, 0.0}, 0.0, 1.0, 0.03, /*nChannel=*/0.0,
                                        0.03, 1.0, true)
                 .isValid());
}

void TestXsectSampler::streetFromParameters()
{
    XsectSampler s = XsectSampler::fromStreet(
        /*width=*/6.0, /*curbHeight=*/0.15, /*slope=*/2.0, /*roughness=*/0.016,
        /*gutterDepression=*/0.05, /*gutterWidth=*/0.5, /*sides=*/2,
        /*backWidth=*/0.0, /*backSlope=*/0.0, /*backRoughness=*/0.016, true);
    QVERIFY2(s.isValid(), "engine rejected well-formed street parameters");

    const XsectFullProps p = s.fullProps();
    QVERIFY(p.yFull > 0.0);
    // A street is an open section to the engine: since engine d08a4348 its
    // isOpen() covers STREET_XSECT, as legacy xsect_isOpen() (Amax = 1.0)
    // does. The profile and preview draw it open-topped from this flag —
    // pinned here so a future engine change is noticed.
    QVERIFY(p.open);
    QVERIFY(s.outline(128).size() >= 3);

    // A street with no width is not a street.
    QVERIFY(!XsectSampler::fromStreet(0.0, 0.15, 2.0, 0.016, 0.0, 0.0, 2, 0.0, 0.0, 0.016, true)
                 .isValid());
    // sides must be 1 or 2.
    QVERIFY(!XsectSampler::fromStreet(6.0, 0.15, 2.0, 0.016, 0.0, 0.0, 3, 0.0, 0.0, 0.016, true)
                 .isValid());
}

void TestXsectSampler::customFromShapeCurve()
{
    // Normalized SHAPE curve: y/yFull against w/wMax.
    const QVector<double> depths{0.0, 0.25, 0.50, 0.75, 1.0};
    const QVector<double> widths{0.35, 0.85, 1.0, 0.85, 0.30};

    XsectSampler s = XsectSampler::fromCurve(2.0, depths, widths, true);
    QVERIFY2(s.isValid(), "engine rejected a well-formed shape curve");
    QVERIFY(std::abs(s.fullProps().yFull - 2.0) < 1.0e-6);
    QVERIFY(s.outline(128).size() >= 3);

    QVERIFY(!XsectSampler::fromCurve(0.0, depths, widths, true).isValid());
    QVERIFY(!XsectSampler::fromCurve(2.0, {0.0}, {1.0}, true).isValid());
}

void TestXsectSampler::everyShapeGetsANonPlaceholderIcon_data()
{
    QTest::addColumn<int>("shape");
    for (const auto &row : openswmmvis::kXsectShapes)
        QTest::newRow(row.name) << row.engineId;
}

void TestXsectSampler::everyShapeGetsANonPlaceholderIcon()
{
    QFETCH(int, shape);

    // DUMMY has no geometry by definition and correctly renders the dashed
    // placeholder; every other surfaced shape — including the tabulated ones,
    // which use canned representative tables — must produce a real outline.
    if (shape == SWMM_XSECT_DUMMY)
        QSKIP("DUMMY has no geometry");

    const QSize sz(112, 84);
    const QPalette pal;

    const QImage rendered =
        openswmmvis::sectionview::xsectShapeIcon(shape, sz, pal).pixmap(sz).toImage();
    QVERIFY(!rendered.isNull());

    // DUMMY is the only shape that legitimately renders the dashed placeholder,
    // so its tile doubles as the reference: any other shape whose tile is
    // pixel-identical to it has silently fallen back, which is exactly the
    // regression this test exists to catch (a bare !isNull() cannot see it —
    // the placeholder isn't null either).
    const QImage placeholder =
        openswmmvis::sectionview::xsectShapeIcon(SWMM_XSECT_DUMMY, sz, pal).pixmap(sz).toImage();
    QVERIFY2(rendered != placeholder,
             "shape fell back to the placeholder tile instead of drawing its section");
}

void TestXsectSampler::openTilesDrawTheirInvert_data()
{
    QTest::addColumn<int>("shape");
    QTest::addColumn<bool>("openTop");
    QTest::newRow("RECT_OPEN") << int(SWMM_XSECT_RECT_OPEN) << true;
    QTest::newRow("TRAPEZOIDAL") << int(SWMM_XSECT_TRAPEZOIDAL) << true;
    QTest::newRow("IRREGULAR") << int(SWMM_XSECT_IRREGULAR) << true;
    QTest::newRow("RECT_CLOSED") << int(SWMM_XSECT_RECT_CLOSED) << false;
}

void TestXsectSampler::openTilesDrawTheirInvert()
{
    QFETCH(int, shape);
    QFETCH(bool, openTop);
    namespace sv = openswmmvis::sectionview;

    const QSize sz(112, 84);
    const QPalette pal;
    const QImage tile =
        sv::xsectShapeIcon(shape, sz, pal).pixmap(sz).toImage().convertToFormat(QImage::Format_ARGB32);
    QVERIFY(!tile.isNull());
    const QColor stroke = sv::diagramStrokeColor(sv::DiagramRole::Conduit, pal);
    const QColor fill = sv::diagramFillColor(sv::DiagramRole::Conduit, pal);
    const auto distance = [](const QColor &a, const QColor &b) {
        return qAbs(a.red() - b.red()) + qAbs(a.green() - b.green()) + qAbs(a.blue() - b.blue());
    };
    QVERIFY2(distance(stroke, fill) > 60, "stroke and fill cannot be told apart");

    // Down the middle of the tile: the first and last painted rows are the top and the invert.
    const int x = tile.width() / 2;
    int top = -1, bottom = -1;
    for (int y = 0; y < tile.height(); ++y)
        if (qAlpha(tile.pixel(x, y)) > 0) {
            if (top < 0)
                top = y;
            bottom = y;
        }
    QVERIFY2(top >= 0 && bottom - top > 6, "nothing drawn down the middle of the tile");
    // A row is stroked when one of the outermost three painted pixels there is the line's
    // color, not the fill's (edges are antialiased, so compare color, not alpha).
    const auto stroked = [&](int from, int step) {
        for (int i = 0; i < 3; ++i) {
            const QColor c = tile.pixelColor(x, from + i * step);
            if (c.alpha() >= 40 && distance(c, stroke) < distance(c, fill))
                return true;
        }
        return false;
    };
    QVERIFY2(stroked(bottom, -1), "no line along the invert");
    QCOMPARE(!stroked(top, 1), openTop);
}

void TestXsectSampler::polygonTileIsAFreeBoundary()
{
    const QSize sz(112, 84);
    const QPalette pal;
    // Pixels that differ clearly from their mirror image (antialiasing alone differs slightly).
    const auto asymmetry = [&](int shape) {
        const QImage tile = openswmmvis::sectionview::xsectShapeIcon(shape, sz, pal)
                                .pixmap(sz)
                                .toImage()
                                .convertToFormat(QImage::Format_ARGB32);
        const QImage mirror = tile.mirrored(true, false);
        int count = 0;
        for (int y = 0; y < tile.height(); ++y)
            for (int x = 0; x < tile.width(); ++x) {
                const QRgb a = tile.pixel(x, y), b = mirror.pixel(x, y);
                count +=
                    std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                              std::abs(qBlue(a) - qBlue(b)), std::abs(qAlpha(a) - qAlpha(b))}) > 96;
            }
        return count;
    };
    const int polygon = asymmetry(SWMM_XSECT_POLYGON);
    const int circle = asymmetry(SWMM_XSECT_CIRCULAR); // the control: mirrored by construction
    QVERIFY2(polygon > 20 * (circle + 1),
             qPrintable(QStringLiteral("POLYGON %1, CIRCULAR %2 pixels").arg(polygon).arg(circle)));
}

void TestXsectSampler::propertiesAtDepthAreTheEngines()
{
    constexpr double D = 2.0;
    XsectSampler s = XsectSampler::fromShape(SWMM_XSECT_CIRCULAR, D, 0, 0, 0, true);
    QVERIFY(s.isValid());
    const XsectFullProps p = s.fullProps();
    double a = -1.0, w = -1.0, r = -1.0;
    QVERIFY(s.propertiesAtDepth(D, &a, &w, &r));
    QCOMPARE(a, p.aFull);
    QCOMPARE(r, p.rFull);
    QVERIFY(s.propertiesAtDepth(D / 2.0, &a, &w, &r));
    QCOMPARE(w, s.widthsAtDepths({D / 2.0}).at(0));
    QVERIFY(std::abs(a - M_PI * D * D / 8.0) < 1.0e-3); // half full

    XsectSampler none;
    a = 7.0;
    QVERIFY(!none.propertiesAtDepth(1.0, &a, &w, &r));
    QCOMPARE(a, 7.0);
}

QTEST_MAIN(TestXsectSampler)
#include "test_xsectsampler.moc"
