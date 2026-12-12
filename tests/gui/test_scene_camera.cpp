/**
 * @file      test_scene_camera.cpp
 * @brief     3D globe viewer P2.1: the one camera model.
 * @details   P2 sub-plan section 4: an orbit keeps its pivot within 0.5 px; a wheel notch keeps the
 *            point under the cursor within 1 px; pixel to world to pixel and world to pixel to world
 *            round trip within 1 mm; the mode table and plan-lock rules of plan section 4.4; the
 *            orthographic scale matches the range. Each runs on the globe (Bellinge, UTM 32N) and in
 *            the flat frame. A report goes to SCENE_TEST_OUTPUT.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/spatialreferencesystem.h"
#include "scene/geoframe.h"
#include "scene/scenecameramodel.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <memory>

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

namespace
{

double distance(const QPointF &a, const QPointF &b)
{
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

/*! \brief Smallest difference of two headings, degrees. */
double headingDifference(double a, double b)
{
    double d = std::fmod(std::abs(a - b), 360.0);
    return d > 180.0 ? 360.0 - d : d;
}

QString outputDir()
{
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT);
    QDir().mkpath(dir);
    return dir;
}

/*! \brief Pixels the tests probe: center, corners' insides, off-center points. */
const QPointF kProbePixels[] = {{600.0, 400.0},  {150.0, 120.0},  {1050.0, 130.0}, {140.0, 700.0},
                                {1080.0, 690.0}, {823.5, 411.25}, {377.0, 555.0}};

} // namespace

class TestSceneCamera : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<SpatialReferenceSystem> m_utm;
    std::unique_ptr<GeoFrame> m_globe;
    std::unique_ptr<GeoFrame> m_flat;
    QJsonObject m_report;

    /*! \brief A camera on \p frame over Bellinge (globe) or the origin (flat). */
    std::unique_ptr<SceneCameraModel> camera(const GeoFrame *frame, double range, double heading,
                                             double tilt, Mode mode)
    {
        auto c = std::make_unique<SceneCameraModel>();
        c->setFrame(frame);
        c->setViewportSize(QSize(1200, 800));
        c->setMode(mode);
        const Vec3d target = frame->isGlobe() ? GeoFrame::ecefFromGeodetic(10.43, 55.32, 0.0)
                                              : Vec3d{580000.0, 6135000.0, 0.0};
        c->lookAt(target, range, heading, tilt);
        return c;
    }

private slots:
    void initTestCase();
    void lookAtRoundTrips_data();
    void lookAtRoundTrips();
    void orbitKeepsThePivot_data();
    void orbitKeepsThePivot();
    void wheelKeepsTheCursorPoint_data();
    void wheelKeepsTheCursorPoint();
    void pixelWorldRoundTrips_data();
    void pixelWorldRoundTrips();
    void grabPutsTheAnchorUnderTheCursor_data();
    void grabPutsTheAnchorUnderTheCursor();
    void modeTable();
    void planLockRules();
    void orthoScaleMatchesRange();
    void rangeIsClamped();
    void stateRoundTrips();
    void reversedDepthRunsOneToZero();
    void cleanupTestCase();
};

void TestSceneCamera::initTestCase()
{
    m_utm = std::make_unique<SpatialReferenceSystem>(QStringLiteral("EPSG"), 25832);
    m_globe = std::make_unique<GeoFrame>(m_utm.get());
    QVERIFY(m_globe->isGlobe());
    m_flat = std::make_unique<GeoFrame>();
}

void TestSceneCamera::lookAtRoundTrips_data()
{
    QTest::addColumn<bool>("globe");
    QTest::addColumn<double>("range");
    QTest::addColumn<double>("heading");
    QTest::addColumn<double>("tilt");
    QTest::newRow("globe site") << true << 800.0 << 30.0 << 45.0;
    QTest::newRow("globe regional") << true << 60000.0 << 300.0 << 70.0;
    QTest::newRow("globe orbit") << true << 1.5e7 << 0.0 << 0.0;
    QTest::newRow("globe horizon") << true << 2000.0 << 135.0 << 89.0;
    QTest::newRow("flat site") << false << 800.0 << 200.0 << 30.0;
}

void TestSceneCamera::lookAtRoundTrips()
{
    QFETCH(bool, globe);
    QFETCH(double, range);
    QFETCH(double, heading);
    QFETCH(double, tilt);
    auto c = camera(globe ? m_globe.get() : m_flat.get(), range, heading, tilt, Mode::Perspective);
    QVERIFY2(std::abs(c->range() - range) <= range * 1.0e-9,
             qPrintable(QString::number(c->range())));
    QVERIFY(std::abs(c->tilt() - tilt) <= 1.0e-7);
    QVERIFY2(headingDifference(c->heading(), heading) <= 1.0e-7,
             qPrintable(QString::number(c->heading())));
    // No roll: screen right stays level with the surface at the target.
    const Vec3d up = c->frame()->upAt(c->target());
    QVERIFY(std::abs(c->right().dot(up)) <= 1.0e-9);
}

void TestSceneCamera::orbitKeepsThePivot_data()
{
    QTest::addColumn<bool>("globe");
    QTest::addColumn<int>("mode");
    QTest::addColumn<double>("range");
    QTest::newRow("globe perspective site") << true << int(Mode::Perspective) << 900.0;
    QTest::newRow("globe perspective regional") << true << int(Mode::Perspective) << 80000.0;
    QTest::newRow("globe ortho site") << true << int(Mode::Ortho) << 900.0;
    QTest::newRow("flat perspective") << false << int(Mode::Perspective) << 900.0;
    QTest::newRow("flat ortho") << false << int(Mode::Ortho) << 900.0;
}

void TestSceneCamera::orbitKeepsThePivot()
{
    QFETCH(bool, globe);
    QFETCH(int, mode);
    QFETCH(double, range);
    auto c = camera(globe ? m_globe.get() : m_flat.get(), range, 20.0, 35.0, Mode(mode));
    double worst = 0.0;
    for (const QPointF &press : kProbePixels) {
        const auto pivot = c->worldAt(press);
        QVERIFY(pivot);
        const QPointF before = *c->pixelAt(*pivot);
        QVERIFY(distance(before, press) <= 0.5);
        // A drag's worth of small steps, then large ones, both ways; the tilt hits its limits.
        for (const auto &[dh, dt] :
             {std::pair{3.0, 2.0}, std::pair{-11.0, 7.5}, std::pair{40.0, -20.0},
              std::pair{-95.0, 60.0}, std::pair{180.0, -80.0}}) {
            c->orbitAbout(*pivot, dh, dt);
            const auto after = c->pixelAt(*pivot);
            QVERIFY(after);
            worst = std::max(worst, distance(*after, before));
            QVERIFY(c->tilt() >= -1.0e-9);
        }
    }
    m_report.insert(QStringLiteral("orbitPivotWorstPx %1").arg(QTest::currentDataTag()), worst);
    QVERIFY2(worst <= 0.5, qPrintable(QStringLiteral("pivot moved %1 px").arg(worst)));
}

void TestSceneCamera::wheelKeepsTheCursorPoint_data()
{
    QTest::addColumn<bool>("globe");
    QTest::addColumn<int>("mode");
    QTest::addColumn<double>("tilt");
    QTest::newRow("globe perspective tilted") << true << int(Mode::Perspective) << 50.0;
    QTest::newRow("globe ortho tilted") << true << int(Mode::Ortho) << 50.0;
    QTest::newRow("globe plan") << true << int(Mode::Plan) << 0.0;
    QTest::newRow("flat perspective") << false << int(Mode::Perspective) << 40.0;
    QTest::newRow("flat plan") << false << int(Mode::Plan) << 0.0;
}

void TestSceneCamera::wheelKeepsTheCursorPoint()
{
    QFETCH(bool, globe);
    QFETCH(int, mode);
    QFETCH(double, tilt);
    auto c = camera(globe ? m_globe.get() : m_flat.get(), 3000.0, 15.0, tilt, Mode(mode));
    double worst = 0.0;
    // One notch is a factor of 1.25 either way; 24 notches in then 24 out per probe.
    for (const QPointF &cursor : kProbePixels) {
        auto point = c->worldAt(cursor);
        QVERIFY(point);
        for (int notch = 0; notch < 48; ++notch) {
            c->zoomAbout(cursor, notch < 24 ? 0.8 : 1.25);
            const auto at = c->pixelAt(*point);
            QVERIFY(at);
            worst = std::max(worst, distance(*at, cursor));
        }
    }
    m_report.insert(QStringLiteral("wheelCursorWorstPx %1").arg(QTest::currentDataTag()), worst);
    QVERIFY2(worst <= 1.0, qPrintable(QStringLiteral("cursor point moved %1 px").arg(worst)));
    if (Mode(mode) == Mode::Plan)
        QVERIFY(c->tilt() <= 1.0e-7);
}

void TestSceneCamera::pixelWorldRoundTrips_data()
{
    QTest::addColumn<bool>("globe");
    QTest::addColumn<int>("mode");
    QTest::addColumn<double>("range");
    QTest::addColumn<double>("tilt");
    QTest::newRow("globe perspective site") << true << int(Mode::Perspective) << 500.0 << 40.0;
    QTest::newRow("globe perspective regional")
        << true << int(Mode::Perspective) << 50000.0 << 60.0;
    QTest::newRow("globe perspective orbit") << true << int(Mode::Perspective) << 1.2e7 << 0.0;
    QTest::newRow("globe ortho site") << true << int(Mode::Ortho) << 500.0 << 40.0;
    QTest::newRow("globe plan regional") << true << int(Mode::Plan) << 50000.0 << 0.0;
    QTest::newRow("flat perspective") << false << int(Mode::Perspective) << 500.0 << 40.0;
}

void TestSceneCamera::pixelWorldRoundTrips()
{
    QFETCH(bool, globe);
    QFETCH(int, mode);
    QFETCH(double, range);
    QFETCH(double, tilt);
    auto c = camera(globe ? m_globe.get() : m_flat.get(), range, 70.0, tilt, Mode(mode));
    double worstMm = 0.0;
    for (const QPointF &px : kProbePixels) {
        const auto world = c->worldAt(px);
        if (!world)
            continue; // Sky at the orbit range.
        // Pixel -> world -> pixel, in meters on the ground at that pixel's scale.
        const auto back = c->pixelAt(*world);
        QVERIFY(back);
        const auto neighbor = c->worldAt(px + QPointF(1.0, 0.0));
        if (!neighbor)
            continue; // On the limb.
        const double metersPerPixel = (*neighbor - *world).length();
        worstMm = std::max(worstMm, distance(*back, px) * metersPerPixel * 1000.0);
        // World -> pixel -> world.
        const auto again = c->worldAt(*back);
        QVERIFY(again);
        worstMm = std::max(worstMm, (*again - *world).length() * 1000.0);
    }
    m_report.insert(QStringLiteral("roundTripWorstMm %1").arg(QTest::currentDataTag()), worstMm);
    QVERIFY2(worstMm <= 1.0, qPrintable(QStringLiteral("%1 mm").arg(worstMm)));
}

void TestSceneCamera::grabPutsTheAnchorUnderTheCursor_data()
{
    QTest::addColumn<bool>("globe");
    QTest::addColumn<int>("mode");
    QTest::newRow("globe perspective") << true << int(Mode::Perspective);
    QTest::newRow("globe plan") << true << int(Mode::Plan);
    QTest::newRow("flat perspective") << false << int(Mode::Perspective);
}

void TestSceneCamera::grabPutsTheAnchorUnderTheCursor()
{
    QFETCH(bool, globe);
    QFETCH(int, mode);
    auto c = camera(globe ? m_globe.get() : m_flat.get(), 5000.0, 10.0,
                    Mode(mode) == Mode::Plan ? 0.0 : 30.0, Mode(mode));
    const QPointF press(500.0, 380.0);
    const auto anchor = c->worldAt(press);
    QVERIFY(anchor);
    double worst = 0.0;
    QPointF cursor = press;
    for (const QPointF step :
         {QPointF(12.0, 3.0), QPointF(40.0, -25.0), QPointF(-90.0, 60.0), QPointF(150.0, 110.0)}) {
        cursor += step;
        c->grab(*anchor, cursor);
        const auto at = c->pixelAt(*anchor);
        QVERIFY(at);
        worst = std::max(worst, distance(*at, cursor));
    }
    m_report.insert(QStringLiteral("grabWorstPx %1").arg(QTest::currentDataTag()), worst);
    QVERIFY2(worst <= 0.5, qPrintable(QStringLiteral("%1 px").arg(worst)));
    if (Mode(mode) == Mode::Plan) {
        QVERIFY(c->tilt() <= 1.0e-7);
        QVERIFY(headingDifference(c->heading(), c->planHeading()) <= 1.0e-6);
    }
}

void TestSceneCamera::modeTable()
{
    auto c = camera(m_globe.get(), 2000.0, 75.0, 50.0, Mode::Perspective);
    QSignalSpy modes(c.get(), &SceneCameraModel::modeChanged);
    QVERIFY(!c->isOrthographic());
    const Vec3d target = c->target();

    // Ortho keeps heading, tilt, target and range.
    c->setMode(Mode::Ortho);
    QVERIFY(c->isOrthographic());
    QCOMPARE(modes.count(), 1);
    QVERIFY(headingDifference(c->heading(), 75.0) <= 1.0e-7);
    QVERIFY(std::abs(c->tilt() - 50.0) <= 1.0e-7);
    QVERIFY((c->target() - target).length() <= 1.0e-3);
    QVERIFY(std::abs(c->range() - 2000.0) <= 1.0e-6);

    // Plan: tilt 0, heading grid north (UTM 32N at Bellinge is 1.18 degrees east of true north).
    c->setMode(Mode::Plan);
    QVERIFY(c->isOrthographic());
    QVERIFY(c->tilt() <= 1.0e-7);
    QVERIFY(headingDifference(c->heading(), c->planHeading()) <= 1.0e-6);
    QVERIFY(c->planHeading() > 1.1 && c->planHeading() < 1.25);
    QVERIFY((c->target() - target).length() <= 1.0e-3);

    // Orbiting out of Plan goes to Ortho (an orthographic view keeps its projection).
    c->orbitAbout(c->target(), 10.0, 20.0);
    QCOMPARE(c->mode(), Mode::Ortho);
    QVERIFY(std::abs(c->tilt() - 20.0) <= 1.0e-6);

    // Perspective keeps the view.
    const double heading = c->heading();
    c->setMode(Mode::Perspective);
    QVERIFY(!c->isOrthographic());
    QVERIFY(headingDifference(c->heading(), heading) <= 1.0e-7);
    QVERIFY(std::abs(c->tilt() - 20.0) <= 1.0e-6);

    // Tilt stays in [0, 89].
    c->orbitAbout(c->target(), 0.0, 500.0);
    QVERIFY(std::abs(c->tilt() - SceneCameraModel::kMaxTilt) <= 1.0e-6);
    c->orbitAbout(c->target(), 0.0, -500.0);
    QVERIFY(c->tilt() <= 1.0e-6);

    // The flat frame's plan heading is +Y.
    auto f = camera(m_flat.get(), 2000.0, 75.0, 50.0, Mode::Plan);
    QVERIFY(headingDifference(f->heading(), 0.0) <= 1.0e-7);
}

void TestSceneCamera::planLockRules()
{
    auto c = camera(m_globe.get(), 2000.0, 40.0, 30.0, Mode::Perspective);
    QSignalSpy locks(c.get(), &SceneCameraModel::planLockedChanged);
    c->setPlanLocked(true);
    QCOMPARE(locks.count(), 1);
    QCOMPARE(c->mode(), Mode::Plan);
    QVERIFY(c->tilt() <= 1.0e-7);

    // Locked: an orbit does nothing.
    const Vec3d eye = c->eye();
    c->orbitAbout(c->target(), 30.0, 25.0);
    QCOMPARE(c->mode(), Mode::Plan);
    QVERIFY((c->eye() - eye).length() == 0.0);

    // Locked: pan and zoom still move it, and it stays level and grid-north up.
    const auto anchor = c->worldAt(QPointF(600.0, 400.0));
    QVERIFY(anchor);
    c->grab(*anchor, QPointF(700.0, 450.0));
    c->zoomAbout(QPointF(300.0, 200.0), 0.5);
    QVERIFY((c->eye() - eye).length() > 1.0);
    QVERIFY(c->tilt() <= 1.0e-7);
    QVERIFY(headingDifference(c->heading(), c->planHeading()) <= 1.0e-6);
    QVERIFY(c->isPlanLocked());

    // Choosing Perspective or Ortho unlocks.
    c->setMode(Mode::Ortho);
    QVERIFY(!c->isPlanLocked());
    QCOMPARE(locks.count(), 2);
    c->setPlanLocked(true);
    c->setMode(Mode::Perspective);
    QVERIFY(!c->isPlanLocked());
    // Choosing Plan does not lock.
    c->setMode(Mode::Plan);
    QVERIFY(!c->isPlanLocked());
}

void TestSceneCamera::orthoScaleMatchesRange()
{
    for (const double range : {300.0, 20000.0, 5.0e6}) {
        auto c = camera(m_globe.get(), range, 0.0, 0.0, Mode::Perspective);
        const double perspective = c->pixelsPerUnitAtTarget();
        c->setMode(Mode::Ortho);
        QVERIFY(std::abs(c->orthoHalfHeight() - range * std::tan(20.0 * kDegree)) <=
                range * 1.0e-12);
        const double ortho = c->pixelsPerUnitAtTarget();
        QVERIFY2(std::abs(ortho / perspective - 1.0) <= 1.0e-9,
                 qPrintable(QStringLiteral("%1 vs %2").arg(ortho).arg(perspective)));
        // And measured on screen: a 1 m step at the target spans the same pixels in both.
        const Vec3d t = c->target();
        const Vec3d east = c->frame()->eastAt(t);
        const double orthoPx = distance(*c->pixelAt(t + east), *c->pixelAt(t));
        c->setMode(Mode::Perspective);
        const double perspectivePx = distance(*c->pixelAt(t + east), *c->pixelAt(t));
        QVERIFY(std::abs(orthoPx / perspectivePx - 1.0) <= 1.0e-6);
    }
}

void TestSceneCamera::rangeIsClamped()
{
    auto c = camera(m_globe.get(), 1000.0, 0.0, 0.0, Mode::Perspective);
    for (int i = 0; i < 200; ++i)
        c->zoomAbout(QPointF(600.0, 400.0), 0.5);
    QVERIFY(std::abs(c->range() - SceneCameraModel::kMinRangeMeters) <= 1.0e-6);
    for (int i = 0; i < 200; ++i)
        c->zoomAbout(QPointF(600.0, 400.0), 2.0);
    QVERIFY(std::abs(c->range() / SceneCameraModel::kMaxRangeMeters - 1.0) <= 1.0e-6);

    // The flat frame clamps in meters too: a foot canvas allows 0.5 m = 1.64 ft.
    std::unique_ptr<SpatialReferenceSystem> feet(
        SpatialReferenceSystem::localFromMapUnits(QStringLiteral("FEET")));
    GeoFrame flatFeet(feet.get());
    QVERIFY(!flatFeet.isGlobe());
    auto f = camera(&flatFeet, 1000.0, 0.0, 0.0, Mode::Plan);
    for (int i = 0; i < 200; ++i)
        f->zoomAbout(QPointF(600.0, 400.0), 0.5);
    QVERIFY2(std::abs(f->range() - 0.5 / flatFeet.metersPerUnit()) <= 1.0e-6,
             qPrintable(QString::number(f->range())));
}

void TestSceneCamera::stateRoundTrips()
{
    auto c = camera(m_globe.get(), 4321.0, 222.0, 33.0, Mode::Ortho);
    const SceneCameraModel::State s = c->state();
    QVERIFY(std::abs(s.targetX - 10.43) <= 1.0e-9);
    QVERIFY(std::abs(s.targetY - 55.32) <= 1.0e-9);
    auto d = camera(m_globe.get(), 100.0, 0.0, 0.0, Mode::Perspective);
    QVERIFY(d->setState(s));
    QCOMPARE(d->mode(), Mode::Ortho);
    QVERIFY((d->eye() - c->eye()).length() <= 1.0e-3);
    QVERIFY((d->forward() - c->forward()).length() <= 1.0e-9);

    // A locked plan state comes back locked and level.
    SceneCameraModel::State locked = s;
    locked.planLocked = true;
    locked.mode = Mode::Perspective;
    locked.tilt = 60.0;
    QVERIFY(d->setState(locked));
    QCOMPARE(d->mode(), Mode::Plan);
    QVERIFY(d->isPlanLocked());
    QVERIFY(d->tilt() <= 1.0e-7);

    SceneCameraModel::State bad = s;
    bad.targetY = std::nan("");
    QVERIFY(!d->setState(bad));
}

void TestSceneCamera::reversedDepthRunsOneToZero()
{
    auto c = camera(m_globe.get(), 2000.0, 0.0, 60.0, Mode::Perspective);
    const Mat4d clip =
        c->projectionMatrix(DepthConvention::Reversed, true, false) * c->viewMatrix();
    auto depthAt = [&](const Vec3d &p) {
        double w = 0.0;
        const Vec3d v = clip.map(p, w);
        return v.z / w;
    };
    const CameraView v = c->view();
    QVERIFY(std::abs(depthAt(v.eye + v.forward * v.nearPlane) - 1.0) <= 1.0e-9);
    const double mid = depthAt(v.eye + v.forward * 1000.0);
    const double far = depthAt(v.eye + v.forward * 1.0e7);
    QVERIFY(mid < 1.0 && far < mid && far > 0.0);

    // Ortho: reversed too, 1 at near and 0 at far; every surface point on screen lies in between.
    c->setMode(Mode::Ortho);
    const CameraView o = c->view();
    const Mat4d oclip = o.projectionMatrix(DepthConvention::Reversed, true, false) * o.viewMatrix();
    double w = 0.0;
    QVERIFY(std::abs(oclip.map(o.eye + o.forward * o.nearPlane, w).z - 1.0) <= 1.0e-9);
    QVERIFY(std::abs(oclip.map(o.eye + o.forward * o.farPlane, w).z) <= 1.0e-9);
    for (const double tilt : {0.0, 60.0, 89.0}) {
        c->orbitAbout(c->target(), 0.0, tilt - c->tilt());
        const CameraView t = c->view();
        const Mat4d tclip =
            t.projectionMatrix(DepthConvention::Reversed, true, false) * t.viewMatrix();
        for (const QPointF &px : kProbePixels) {
            const auto world = c->worldAt(px);
            if (!world)
                continue;
            const double depth = tclip.map(*world, w).z;
            QVERIFY2(depth > 0.0 && depth < 1.0,
                     qPrintable(QStringLiteral("tilt %1, pixel (%2, %3): depth %4")
                                    .arg(tilt)
                                    .arg(px.x())
                                    .arg(px.y())
                                    .arg(depth)));
        }
    }

    // The anchored float matrix places the target where the double one does.
    c->setMode(Mode::Perspective);
    const Vec3d target = c->target();
    const QMatrix4x4 m = c->clipFromAnchor(target, DepthConvention::Reversed, true, false);
    const QVector4D p = m.map(QVector4D(0.0f, 0.0f, 0.0f, 1.0f));
    const QPointF px((p.x() / p.w() + 1.0) * 0.5 * 1200.0, (1.0 - p.y() / p.w()) * 0.5 * 800.0);
    QVERIFY(distance(px, *c->pixelAt(target)) <= 0.01);
}

void TestSceneCamera::cleanupTestCase()
{
    QFile file(outputDir() + QStringLiteral("/test_scene_camera.json"));
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        file.write(QJsonDocument(m_report).toJson());
}

QTEST_GUILESS_MAIN(TestSceneCamera)
#include "test_scene_camera.moc"
