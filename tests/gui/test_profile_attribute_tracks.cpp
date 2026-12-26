// Profile attribute tracks — the synced attribute-chart pane below the
// profile plot (workplans/PROFILE_ATTRIBUTE_TRACKS_PLAN_2026-08-16.md).
//
// Covers the pieces that run without an engine .out file or a results
// layer:
//   - ProfileAttributeTrackOptions: generic accessors ↔ Q_PROPERTY parity,
//     one changed() per edit, QSettings round-trip;
//   - ProfileAttributeTracksWidget: the pixel↔virtual-x mapping (the
//     alignment contract with ProfilePlotWidget — same margins, same
//     linear map), track sizing, and gap handling in painting inputs;
//   - ProfileAttributeSampler::isNodeAttribute/isTrackableAttribute.
//
// The sampler's engine path and the real pixel alignment against a live
// profile plot need a .out file + display — covered by the manual steps in
// workplans/PROFILE_ATTRIBUTE_TRACKS_VERIFICATION.md.

/**
 * @file      test_profile_attribute_tracks.cpp
 * @brief     Tests for profile attribute tracks.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest/QtTest>

#include <QAccessible>
#include <QLocale>
#include <QPen>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>

#include "plot/profileattributesampler.h"
#include "plot/profileattributetrackoptions.h"
#include "plot/profileattributetrackswidget.h"

using openswmmvis::plot::PlotAttribute;

class TestProfileAttributeTracks : public QObject
{
    Q_OBJECT

private slots:
    /**
     * @brief Redirect process-wide test QSettings organization/application, INI format and user
     * path to the fixture-owned temporary directory.
     * @note QtTest fixture uses GUI-thread local options/widgets; settings cases write only the
     * redirected fixture INI directory. No engine/results file is opened. Process-wide QSettings
     * configuration is intentionally test-owned.
     */
    void initTestCase();
    /**
     * @brief Clear isolated default QSettings before each case so track edits cannot leak
     * between assertions.
     * @note QtTest fixture uses GUI-thread local options/widgets; settings cases write only the
     * redirected fixture INI directory. No engine/results file is opened. Process-wide QSettings
     * configuration is intentionally test-owned.
     */
    void init();

    // Options
    /**
     * @brief Verify generic, named and Qt property accessors share visibility/pen state for
     * node/link attributes.
     * @note QtTest fixture uses GUI-thread local options/widgets; settings cases write only the
     * redirected fixture INI directory. No engine/results file is opened. Process-wide QSettings
     * configuration is intentionally test-owned.
     */
    void genericAndPropertyAccessorsAgree();
    /**
     * @brief Verify real visibility/height/opacity edits emit once while repeated or identically
     * clamped values emit nothing.
     * @note QtTest fixture uses GUI-thread local options/widgets; settings cases write only the
     * redirected fixture INI directory. No engine/results file is opened. Process-wide QSettings
     * configuration is intentionally test-owned.
     */
    void oneChangedSignalPerEdit();
    /**
     * @brief Verify track visibility, custom pen, height and envelope flag restore with exactly
     * one batched changed signal.
     * @note QtTest fixture uses GUI-thread local options/widgets; settings cases write only the
     * redirected fixture INI directory. No engine/results file is opened. Process-wide QSettings
     * configuration is intentionally test-owned.
     */
    void settingsRoundTrip();
    /**
     * @brief Verify scrambled activation returns node attributes first in canonical presentation
     * order, then link attributes.
     * @note QtTest fixture uses GUI-thread local options/widgets; settings cases write only the
     * redirected fixture INI directory. No engine/results file is opened. Process-wide QSettings
     * configuration is intentionally test-owned.
     */
    void visibleAttributesCanonicalOrder();

    // Options — species tracks (Y2b-2 follow-up, amendment D-Y4)
    /**
     * @brief Verify species visibility/pen state is independent by node/link scope,
     * deterministic ordering and inactive style retention.
     * @note QtTest fixture uses GUI-thread local options/widgets; settings cases write only the
     * redirected fixture INI directory. No engine/results file is opened. Process-wide QSettings
     * configuration is intentionally test-owned.
     */
    void speciesTrackStateAndOrder();
    /**
     * @brief Verify active water-age/TSS and inactive Ghost style persist separately with one
     * restore notification.
     * @note QtTest fixture uses GUI-thread local options/widgets; settings cases write only the
     * redirected fixture INI directory. No engine/results file is opened. Process-wide QSettings
     * configuration is intentionally test-owned.
     */
    void speciesSettingsRoundTrip();

    // Sampler classification
    /**
     * @brief Verify node-versus-link and trackable-versus-subcatchment/mesh/system/unknown
     * attribute categories.
     * @note QtTest fixture uses GUI-thread local options/widgets; settings cases write only the
     * redirected fixture INI directory. No engine/results file is opened. Process-wide QSettings
     * configuration is intentionally test-owned.
     */
    void attributeClassification();

    // Widget mapping / sizing
    /**
     * @brief Verify track-pane horizontal mapping uses profile margins and linear visible-range
     * formula before/after zoom.
     * @note QtTest fixture uses GUI-thread local options/widgets; settings cases write only the
     * redirected fixture INI directory. No engine/results file is opened. Process-wide QSettings
     * configuration is intentionally test-owned.
     */
    void pixelMappingMatchesProfileFormula();
    /**
     * @brief Verify virtual/pixel coordinate inversion across negative and large station range
     * within1e-6.
     * @note QtTest fixture uses GUI-thread local options/widgets; settings cases write only the
     * redirected fixture INI directory. No engine/results file is opened. Process-wide QSettings
     * configuration is intentionally test-owned.
     */
    void pixelMappingRoundTrips();
    /**
     * @brief Verify empty pane collapses to height0 and two100px tracks require additional
     * gaps/axis space.
     * @note QtTest fixture uses GUI-thread local options/widgets; settings cases write only the
     * redirected fixture INI directory. No engine/results file is opened. Process-wide QSettings
     * configuration is intentionally test-owned.
     */
    void minimumHeightTracksCount();
    /**
     * @brief Verify programmatic follow-range updates emit no visibleXRangeChanged echo.
     * @note QtTest fixture uses GUI-thread local options/widgets; settings cases write only the
     * redirected fixture INI directory. No engine/results file is opened. Process-wide QSettings
     * configuration is intentionally test-owned.
     */
    void followRangeDoesNotEcho();
    /**
     * @brief A-01: the values at a node for the current period, per track and source, as the
     * profile's node cursor reads them; link tracks use the link leaving the node (entering the
     * last one); the pane is a named chart described by its track titles.
     */
    void valuesAtNodeForScreenReaders();
    /** @brief P4: a click on a track names it (its row in the Display panel); a drag does not. */
    void trackAtNamesTheTrack();

private:
    QTemporaryDir mSettingsDir;
};

void TestProfileAttributeTracks::initTestCase()
{
    QVERIFY(mSettingsDir.isValid());
    QCoreApplication::setOrganizationName(QStringLiteral("openswmm-test"));
    QCoreApplication::setApplicationName(QStringLiteral("attrtracks-test"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, mSettingsDir.path());
}

void TestProfileAttributeTracks::init()
{
    QSettings s;
    s.clear();
}

void TestProfileAttributeTracks::genericAndPropertyAccessorsAgree()
{
    ProfileAttributeTrackOptions opt;
    QVERIFY(!opt.linkVelocityVisible());

    opt.setAttributeVisible(PlotAttribute::LinkVelocity, true);
    QVERIFY(opt.linkVelocityVisible()); // named getter sees it
    QVERIFY(opt.isAttributeVisible(PlotAttribute::LinkVelocity));

    const QPen pen(QColor(10, 20, 30), 3.0, Qt::DashLine);
    opt.setNodeDepthPen(pen);                            // named setter
    QCOMPARE(opt.penFor(PlotAttribute::NodeDepth), pen); // generic getter

    // And via the meta-object, the way QPropertyModel edits them.
    QVERIFY(opt.setProperty("linkFlowVisible", true));
    QVERIFY(opt.isAttributeVisible(PlotAttribute::LinkFlow));
    QCOMPARE(opt.property("nodeDepthPen").value<QPen>(), pen);
}

void TestProfileAttributeTracks::oneChangedSignalPerEdit()
{
    ProfileAttributeTrackOptions opt;
    QSignalSpy spy(&opt, &ProfileAttributeTrackOptions::changed);

    opt.setAttributeVisible(PlotAttribute::NodeDepth, true);
    QCOMPARE(spy.count(), 1);
    opt.setAttributeVisible(PlotAttribute::NodeDepth, true); // no-op
    QCOMPARE(spy.count(), 1);

    opt.setTrackHeightPx(150);
    QCOMPARE(spy.count(), 2);
    opt.setTrackHeightPx(150); // no-op
    QCOMPARE(spy.count(), 2);

    // Out-of-range values clamp; a clamp to the current value is a no-op.
    opt.setEnvelopeOpacity(2.0); // clamps to 1.0
    QCOMPARE(spy.count(), 3);
    opt.setEnvelopeOpacity(1.5); // clamps to 1.0 again — no change
    QCOMPARE(spy.count(), 3);
}

void TestProfileAttributeTracks::settingsRoundTrip()
{
    const QPen fancy(QColor(200, 100, 50), 2.5, Qt::DotLine);
    {
        ProfileAttributeTrackOptions opt;
        opt.setAttributeVisible(PlotAttribute::LinkVelocity, true);
        opt.setAttributeVisible(PlotAttribute::NodeDepth, true);
        opt.setPenFor(PlotAttribute::LinkVelocity, fancy);
        opt.setTrackHeightPx(140);
        opt.setEnvelopesVisible(false);

        QSettings s;
        s.beginGroup(QStringLiteral("Tracks"));
        opt.writeTo(s);
        s.endGroup();
    }
    {
        ProfileAttributeTrackOptions fresh;
        QSignalSpy spy(&fresh, &ProfileAttributeTrackOptions::changed);
        QSettings s;
        s.beginGroup(QStringLiteral("Tracks"));
        fresh.readFrom(s);
        s.endGroup();

        QCOMPARE(spy.count(), 1); // batched: exactly one changed() emission
        QVERIFY(fresh.isAttributeVisible(PlotAttribute::LinkVelocity));
        QVERIFY(fresh.isAttributeVisible(PlotAttribute::NodeDepth));
        QVERIFY(!fresh.isAttributeVisible(PlotAttribute::LinkFlow));
        QCOMPARE(fresh.penFor(PlotAttribute::LinkVelocity), fancy);
        QCOMPARE(fresh.trackHeightPx(), 140);
        QVERIFY(!fresh.envelopesVisible());
    }
}

void TestProfileAttributeTracks::visibleAttributesCanonicalOrder()
{
    ProfileAttributeTrackOptions opt;
    // Enable in scrambled order; the getter must report canonical order
    // (node attrs first, each list in presentation order).
    opt.setAttributeVisible(PlotAttribute::LinkCapacity, true);
    opt.setAttributeVisible(PlotAttribute::NodeOverflow, true);
    opt.setAttributeVisible(PlotAttribute::NodeDepth, true);
    opt.setAttributeVisible(PlotAttribute::LinkFlow, true);

    const auto vis = opt.visibleAttributes();
    QCOMPARE(vis.size(), 4);
    QCOMPARE(vis[0], PlotAttribute::NodeDepth);
    QCOMPARE(vis[1], PlotAttribute::NodeOverflow);
    QCOMPARE(vis[2], PlotAttribute::LinkFlow);
    QCOMPARE(vis[3], PlotAttribute::LinkCapacity);
    QVERIFY(opt.anyAttributeVisible());
}

void TestProfileAttributeTracks::speciesTrackStateAndOrder()
{
    ProfileAttributeTrackOptions opt;
    QSignalSpy spy(&opt, &ProfileAttributeTrackOptions::changed);

    // Node and link scope are independent state for the same name.
    QVERIFY(!opt.isSpeciesTrackVisible(QStringLiteral("TSS"), true));
    opt.setSpeciesTrackVisible(QStringLiteral("TSS"), /*nodeScope=*/true, true);
    QCOMPARE(spy.count(), 1);
    QVERIFY(opt.isSpeciesTrackVisible(QStringLiteral("TSS"), true));
    QVERIFY(!opt.isSpeciesTrackVisible(QStringLiteral("TSS"), false));
    opt.setSpeciesTrackVisible(QStringLiteral("TSS"), true, true); // no-op
    QCOMPARE(spy.count(), 1);

    // Species alone drive the pane, without any fixed attribute enabled.
    QVERIFY(opt.anyAttributeVisible());
    QVERIFY(opt.visibleAttributes().isEmpty());

    // Pens: per (name, scope); the seed default is deterministic.
    QCOMPARE(opt.speciesTrackPenFor(QStringLiteral("TSS"), true),
             opt.speciesTrackPenFor(QStringLiteral("TSS"), true));
    const QPen fancy(QColor(1, 2, 3), 2.0, Qt::DashLine);
    opt.setSpeciesTrackPenFor(QStringLiteral("TSS"), false, fancy);
    QCOMPARE(spy.count(), 2);
    QCOMPARE(opt.speciesTrackPenFor(QStringLiteral("TSS"), false), fancy);
    QVERIFY(opt.speciesTrackPenFor(QStringLiteral("TSS"), true) != fancy);

    // Order: sorted by name, node scope before link scope — independent
    // of toggle history.
    opt.setSpeciesTrackVisible(QStringLiteral("__WATER_AGE__"), false, true);
    opt.setSpeciesTrackVisible(QStringLiteral("Lead"), false, true);
    opt.setSpeciesTrackVisible(QStringLiteral("Lead"), true, true);
    const auto vis = opt.visibleSpeciesTracks();
    QCOMPARE(vis.size(), 4);
    QCOMPARE(vis[0], qMakePair(QStringLiteral("Lead"), true));
    QCOMPARE(vis[1], qMakePair(QStringLiteral("Lead"), false));
    QCOMPARE(vis[2], qMakePair(QStringLiteral("TSS"), true));
    QCOMPARE(vis[3], qMakePair(QStringLiteral("__WATER_AGE__"), false));

    // Toggling off removes it from the visible list but keeps the pen.
    opt.setSpeciesTrackVisible(QStringLiteral("TSS"), true, false);
    QVERIFY(!opt.visibleSpeciesTracks().contains(qMakePair(QStringLiteral("TSS"), true)));
    QCOMPARE(opt.speciesTrackPenFor(QStringLiteral("TSS"), false), fancy);
}

void TestProfileAttributeTracks::speciesSettingsRoundTrip()
{
    const QPen fancy(QColor(7, 8, 9), 3.5, Qt::DotLine);
    {
        ProfileAttributeTrackOptions opt;
        opt.setAttributeVisible(PlotAttribute::NodeDepth, true);
        opt.setSpeciesTrackVisible(QStringLiteral("__WATER_AGE__"), true, true);
        opt.setSpeciesTrackVisible(QStringLiteral("TSS"), false, true);
        // A species the CURRENT run may not carry persists verbatim
        // (Y2b-3 semantic) — toggled off, but its pen must survive.
        opt.setSpeciesTrackVisible(QStringLiteral("Ghost"), true, true);
        opt.setSpeciesTrackVisible(QStringLiteral("Ghost"), true, false);
        opt.setSpeciesTrackPenFor(QStringLiteral("Ghost"), true, fancy);

        QSettings s;
        s.beginGroup(QStringLiteral("Tracks"));
        opt.writeTo(s);
        s.endGroup();
    }
    {
        ProfileAttributeTrackOptions fresh;
        QSignalSpy spy(&fresh, &ProfileAttributeTrackOptions::changed);
        QSettings s;
        s.beginGroup(QStringLiteral("Tracks"));
        fresh.readFrom(s);
        s.endGroup();

        QCOMPARE(spy.count(), 1); // still one batched emission
        QVERIFY(fresh.isAttributeVisible(PlotAttribute::NodeDepth));
        QVERIFY(fresh.isSpeciesTrackVisible(QStringLiteral("__WATER_AGE__"), true));
        QVERIFY(fresh.isSpeciesTrackVisible(QStringLiteral("TSS"), false));
        QVERIFY(!fresh.isSpeciesTrackVisible(QStringLiteral("TSS"), true));
        QVERIFY(!fresh.isSpeciesTrackVisible(QStringLiteral("Ghost"), true));
        QCOMPARE(fresh.speciesTrackPenFor(QStringLiteral("Ghost"), true), fancy);
        const auto vis = fresh.visibleSpeciesTracks();
        QCOMPARE(vis.size(), 2);
        QCOMPARE(vis[0], qMakePair(QStringLiteral("TSS"), false));
        QCOMPARE(vis[1], qMakePair(QStringLiteral("__WATER_AGE__"), true));
    }
}

void TestProfileAttributeTracks::attributeClassification()
{
    using namespace ProfileAttributeSampler;
    QVERIFY(isNodeAttribute(PlotAttribute::NodeDepth));
    QVERIFY(isNodeAttribute(PlotAttribute::NodeOverflow));
    QVERIFY(!isNodeAttribute(PlotAttribute::LinkVelocity));
    QVERIFY(isTrackableAttribute(PlotAttribute::LinkCapacity));
    QVERIFY(!isTrackableAttribute(PlotAttribute::SubcatchRunoff));
    QVERIFY(!isTrackableAttribute(PlotAttribute::Mesh2DDepth));
    QVERIFY(!isTrackableAttribute(PlotAttribute::SystemRainfall));
    QVERIFY(!isTrackableAttribute(PlotAttribute::Unknown));
}

void TestProfileAttributeTracks::pixelMappingMatchesProfileFormula()
{
    // The alignment contract: for the same widget width, margins and
    // visible range, the tracks pane's x-mapping must equal the profile
    // plot's dataToPixel x formula:
    //   px = left + (vx - xmin) / (xmax - xmin) * (width - left - right)
    ProfileAttributeTracksWidget w;
    w.resize(800, 300);
    w.setHorizontalMargins(64, 16); // the profile's gutters
    w.setVisibleXRange(0.0, 1000.0);

    const double left = 64.0;
    const double plotW = 800.0 - 64.0 - 16.0;

    QCOMPARE(w.pixelForVirtualX(0.0), left);
    QCOMPARE(w.pixelForVirtualX(1000.0), left + plotW);
    QCOMPARE(w.pixelForVirtualX(500.0), left + plotW * 0.5);

    // A zoomed range maps proportionally.
    w.setVisibleXRange(250.0, 750.0);
    QCOMPARE(w.pixelForVirtualX(250.0), left);
    QCOMPARE(w.pixelForVirtualX(500.0), left + plotW * 0.5);
}

void TestProfileAttributeTracks::pixelMappingRoundTrips()
{
    ProfileAttributeTracksWidget w;
    w.resize(640, 200);
    w.setHorizontalMargins(64, 16);
    w.setVisibleXRange(-50.0, 4321.0);

    for (double vx : {-50.0, 0.0, 123.456, 4000.0, 4321.0}) {
        const double px = w.pixelForVirtualX(vx);
        QVERIFY2(std::abs(w.virtualXForPixel(px) - vx) < 1e-6,
                 qPrintable(QStringLiteral("round trip failed for %1").arg(vx)));
    }
}

void TestProfileAttributeTracks::minimumHeightTracksCount()
{
    ProfileAttributeTrackOptions opt;
    opt.setTrackHeightPx(100);

    ProfileAttributeTracksWidget w;
    w.setOptions(&opt);
    QCOMPARE(w.minimumHeight(), 0); // no tracks → collapses to nothing

    ProfileAttributeTracksWidget::Track t1;
    t1.attribute = PlotAttribute::NodeDepth;
    t1.title = QStringLiteral("Depth (ft)");
    ProfileAttributeTracksWidget::Track t2;
    t2.attribute = PlotAttribute::LinkVelocity;
    t2.isNodeAttribute = false;
    t2.title = QStringLiteral("Velocity (ft/s)");

    w.setTracks({t1, t2});
    QCOMPARE(w.trackCount(), 2);
    QVERIFY(w.minimumHeight() > 2 * 100); // 2 tracks + gaps + axis strip

    w.setTracks({});
    QCOMPARE(w.minimumHeight(), 0);
}

void TestProfileAttributeTracks::followRangeDoesNotEcho()
{
    // setVisibleXRange is the "follow the profile" entry point; it must
    // never re-emit visibleXRangeChanged, or the host's guard would have
    // to absorb an echo on every profile pan.
    ProfileAttributeTracksWidget w;
    QSignalSpy spy(&w, &ProfileAttributeTracksWidget::visibleXRangeChanged);
    w.setVisibleXRange(10.0, 90.0);
    w.setVisibleXRange(20.0, 80.0);
    QCOMPARE(spy.count(), 0);
}

void TestProfileAttributeTracks::valuesAtNodeForScreenReaders()
{
    QLocale::setDefault(QLocale::c());
    using Profile = ProfileAttributeSampler::AttributeProfile;
    auto depthA = std::make_shared<Profile>();
    depthA->byPath = {{1.0f, 1.5f}, {2.0f, 2.5f}, {std::nanf(""), 3.5f}}; // [node][period]
    auto depthB = std::make_shared<Profile>();
    depthB->byPath = {{4.0f, 4.5f}, {5.0f, 5.5f}, {6.0f, 6.5f}};
    auto flow = std::make_shared<Profile>();
    flow->isNodeAttribute = false;
    flow->byPath = {{10.0f, 11.0f}, {20.0f, 21.0f}}; // [link][period]

    ProfileAttributeTracksWidget::Track depth;
    depth.attribute = PlotAttribute::NodeDepth;
    depth.title = QStringLiteral("Depth (ft)");
    depth.sources = {{QStringLiteral("base"), Qt::blue, true, depthA},
                     {QStringLiteral("alt"), Qt::red, false, depthB}};
    ProfileAttributeTracksWidget::Track linkFlow;
    linkFlow.attribute = PlotAttribute::LinkFlow;
    linkFlow.isNodeAttribute = false;
    linkFlow.title = QStringLiteral("Flow (cfs)");
    linkFlow.sources = {{QStringLiteral("base"), Qt::blue, true, flow}};

    ProfileAttributeTracksWidget w;
    w.setTracks({depth, linkFlow});
    QCOMPARE(w.valuesTextAtNode(0), QString()); // no period yet
    w.setCurrentPeriod(0);
    QCOMPARE(w.valuesTextAtNode(0), QStringLiteral("Depth (ft) base 1, alt 4; Flow (cfs) 10"));
    QCOMPARE(w.valuesTextAtNode(2), QStringLiteral("Depth (ft) alt 6; Flow (cfs) 20"));
    w.setCurrentPeriod(1);
    QCOMPARE(w.valuesTextAtNode(1), QStringLiteral("Depth (ft) base 2.5, alt 5.5; Flow (cfs) 21"));

    QAccessibleInterface *iface = QAccessible::queryAccessibleInterface(&w);
    QVERIFY(iface);
    QCOMPARE(iface->role(), QAccessible::Chart);
    QCOMPARE(iface->text(QAccessible::Name), QStringLiteral("Attribute tracks"));
    QVERIFY(iface->text(QAccessible::Description)
                .startsWith(QStringLiteral("Tracks: Depth (ft), Flow (cfs).")));
    w.setTracks({});
    QCOMPARE(iface->text(QAccessible::Description), QStringLiteral("No tracks"));
}

void TestProfileAttributeTracks::trackAtNamesTheTrack()
{
    ProfileAttributeTracksWidget w;
    ProfileAttributeTrackOptions opt;
    w.setOptions(&opt);
    w.setVirtualChainage({0.0, 1.0, 2.0});
    ProfileAttributeTracksWidget::Track t1;
    t1.attribute = PlotAttribute::NodeDepth;
    t1.title = QStringLiteral("Depth (ft)");
    ProfileAttributeTracksWidget::Track t2;
    t2.attribute = PlotAttribute::LinkVelocity;
    t2.isNodeAttribute = false;
    t2.title = QStringLiteral("Velocity (ft/s)");
    w.setTracks({t1, t2});
    w.resize(600, w.minimumHeight());
    w.show();
    QVERIFY(QTest::qWaitForWindowExposed(&w));
    // Down the middle the pointer meets track 0, then track 1, and nothing else.
    QVector<int> met;
    for (int y = 0; y < w.height(); ++y) {
        const int t = w.trackAt(QPointF(w.width() / 2, y));
        if (t >= 0 && !met.contains(t))
            met << t;
    }
    QCOMPARE(met, QVector<int>({0, 1}));
    QCOMPARE(w.trackAt(QPointF(w.width() / 2, w.height() + 10)), -1);
    int y1 = -1;
    for (int y = 0; y < w.height() && y1 < 0; ++y)
        if (w.trackAt(QPointF(w.width() / 2, y)) == 1)
            y1 = y + 4;
    QSignalSpy clicked(&w, &ProfileAttributeTracksWidget::trackClicked);
    const QPoint at(w.width() / 2, y1);
    QTest::mouseClick(&w, Qt::LeftButton, Qt::NoModifier, at);
    QCOMPARE(clicked.size(), 1);
    QCOMPARE(clicked.at(0).at(0).toInt(), 1);
    QTest::mousePress(&w, Qt::LeftButton, Qt::NoModifier, at);
    QTest::mouseMove(&w, at + QPoint(40, 0));
    QTest::mouseRelease(&w, Qt::LeftButton, Qt::NoModifier, at + QPoint(40, 0));
    QCOMPARE(clicked.size(), 1); // a pan is not a click
}

QTEST_MAIN(TestProfileAttributeTracks)
#include "test_profile_attribute_tracks.moc"
