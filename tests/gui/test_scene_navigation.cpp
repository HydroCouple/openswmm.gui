/**
 * @file      test_scene_navigation.cpp
 * @brief     3D globe viewer P2.2: navigation gestures move the camera model as plan section 4.4 says.
 * @details   P2 sub-plan section 4: the wheel zooms about the cursor, eased over 200 ms or at once
 *            under Reduce motion; a trackpad and a pinch apply at once; middle drag, or left drag under
 *            the Pan tool, grabs; right drag or Alt + left drag orbits about the pressed point; the
 *            first orbit drag leaves Plan; while plan view is locked an orbit drag pans and heading and
 *            tilt never change; a double click flies to the point. A report goes to SCENE_TEST_OUTPUT.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/spatialreferencesystem.h"
#include "scene/geoframe.h"
#include "scene/scenecameramodel.h"
#include "scene/scenenavigationcontroller.h"
#include "ui/theme/reducedmotion.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPointingDevice>
#include <QTest>
#include <QWheelEvent>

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

/*!
 * \brief Relative tolerance on a zoom's range. A zoom scales the view about the cursor's ground point,
 *        which keeps that point exact; on the curved Earth the range at the screen center then changes
 *        by the factor to within the curvature over the cursor's offset (4e-6 here).
 */
constexpr double kRangeTolerance = 1.0e-4;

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

} // namespace

class TestSceneNavigation : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<SpatialReferenceSystem> m_utm;
    std::unique_ptr<GeoFrame> m_globe;
    std::unique_ptr<SceneCameraModel> m_camera;
    std::unique_ptr<SceneNavigationController> m_nav;
    QJsonObject m_report;

    bool send(QEvent::Type type, const QPointF &pos, Qt::MouseButton button,
              Qt::MouseButtons buttons, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        QMouseEvent e(type, pos, pos, button, buttons, modifiers);
        return m_nav->handleEvent(&e);
    }

    bool wheel(const QPointF &pos, int angleY, QPoint pixelDelta = {},
               Qt::ScrollPhase phase = Qt::NoScrollPhase)
    {
        QWheelEvent e(pos, pos, pixelDelta, QPoint(0, angleY), Qt::NoButton, Qt::NoModifier, phase,
                      false);
        return m_nav->handleEvent(&e);
    }

    /*! \brief Presses \p button at \p from, moves through \p steps, releases at the last point. */
    void drag(Qt::MouseButton button, const QPointF &from, const QList<QPointF> &steps,
              Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        QVERIFY(send(QEvent::MouseButtonPress, from, button, button, modifiers));
        for (const QPointF &p : steps)
            QVERIFY(send(QEvent::MouseMove, p, Qt::NoButton, button, modifiers));
        QVERIFY(send(QEvent::MouseButtonRelease, steps.isEmpty() ? from : steps.last(), button,
                     Qt::NoButton, modifiers));
    }

private slots:
    void initTestCase();
    void init();
    void cleanup();
    void wheelNotchZoomsAboutTheCursor_data();
    void wheelNotchZoomsAboutTheCursor();
    void notchesAddUp();
    void trackpadAndPinchApplyAtOnce();
    void leftDragGrabsOnlyUnderPan();
    void middleDragGrabs();
    void orbitDragsTurnAboutThePressedPoint_data();
    void orbitDragsTurnAboutThePressedPoint();
    void firstOrbitDragLeavesPlan();
    void lockedPlanPansInsteadOfOrbiting();
    void doubleClickFlies_data();
    void doubleClickFlies();
    void aPressStopsAnEasedMove();
    void modeChangesEaseIntoPlan_data();
    void modeChangesEaseIntoPlan();
    void northUpTurnsTheShortWayAndKeepsTilt();
    void aPressDropsAnUnfinishedPlan();
    void cleanupTestCase();
};

void TestSceneNavigation::initTestCase()
{
    m_utm = std::make_unique<SpatialReferenceSystem>(QStringLiteral("EPSG"), 25832);
    m_globe = std::make_unique<GeoFrame>(m_utm.get());
    QVERIFY(m_globe->isGlobe());
}

void TestSceneNavigation::init()
{
    openswmmvis::ui::setMotionReduced(false);
    m_camera = std::make_unique<SceneCameraModel>();
    m_camera->setFrame(m_globe.get());
    m_camera->setViewportSize(QSize(1200, 800));
    m_camera->setMode(Mode::Perspective);
    m_camera->lookAt(GeoFrame::ecefFromGeodetic(10.43, 55.32, 0.0), 3000.0, 20.0, 40.0);
    m_nav = std::make_unique<SceneNavigationController>(m_camera.get());
}

void TestSceneNavigation::cleanup()
{
    m_nav.reset();
    m_camera.reset();
    openswmmvis::ui::setMotionReduced(false);
}

void TestSceneNavigation::wheelNotchZoomsAboutTheCursor_data()
{
    QTest::addColumn<bool>("reduced");
    QTest::newRow("eased") << false;
    QTest::newRow("reduce motion") << true;
}

void TestSceneNavigation::wheelNotchZoomsAboutTheCursor()
{
    QFETCH(bool, reduced);
    openswmmvis::ui::setMotionReduced(reduced);
    const QPointF cursor(830.0, 290.0);
    const auto point = m_camera->worldAt(cursor);
    QVERIFY(point);
    const double r0 = m_camera->range();
    double worst = 0.0;
    connect(m_camera.get(), &SceneCameraModel::changed, this,
            [&]() { worst = std::max(worst, distance(*m_camera->pixelAt(*point), cursor)); });
    QElapsedTimer clock;
    clock.start();
    QVERIFY(wheel(cursor, 120));
    if (reduced) {
        QVERIFY(!m_nav->isAnimating());
    } else {
        // Nothing has moved yet: the move eases in over the next 200 ms.
        QVERIFY(m_nav->isAnimating());
        QVERIFY(std::abs(m_camera->range() / r0 - 1.0) <= 1.0e-12);
        QVERIFY(QTest::qWaitFor([&]() { return !m_nav->isAnimating(); }, 2000));
        const qint64 ms = clock.elapsed();
        m_report.insert(QStringLiteral("easedWheelMs"), double(ms));
        QVERIFY2(ms >= 150, qPrintable(QString::number(ms)));
    }
    QVERIFY2(std::abs(m_camera->range() / (r0 / SceneNavigationController::kZoomPerNotch) - 1.0) <=
                 kRangeTolerance,
             qPrintable(QString::number(m_camera->range())));
    m_report.insert(QStringLiteral("wheelCursorWorstPx %1").arg(QTest::currentDataTag()), worst);
    QVERIFY2(worst <= 1.0, qPrintable(QStringLiteral("%1 px").arg(worst)));
    disconnect(m_camera.get(), nullptr, this, nullptr);
}

void TestSceneNavigation::notchesAddUp()
{
    const QPointF cursor(400.0, 500.0);
    const double r0 = m_camera->range();
    QVERIFY(wheel(cursor, 120));
    QTest::qWait(40);
    QVERIFY(wheel(cursor, 120));
    QVERIFY(wheel(cursor, -120));
    QVERIFY(wheel(cursor, 240));
    QVERIFY(QTest::qWaitFor([&]() { return !m_nav->isAnimating(); }, 2000));
    QVERIFY(std::abs(m_camera->range() /
                         (r0 / std::pow(SceneNavigationController::kZoomPerNotch, 3.0)) -
                     1.0) <= kRangeTolerance);
}

void TestSceneNavigation::trackpadAndPinchApplyAtOnce()
{
    const QPointF cursor(300.0, 300.0);
    const auto point = m_camera->worldAt(cursor);
    QVERIFY(point);
    const double r0 = m_camera->range();
    QVERIFY(wheel(cursor, 60, QPoint(0, 30), Qt::ScrollUpdate));
    QVERIFY(!m_nav->isAnimating());
    QVERIFY(std::abs(m_camera->range() /
                         (r0 * std::pow(1.0 / SceneNavigationController::kZoomPerNotch, 0.5)) -
                     1.0) <= kRangeTolerance);

    const double r1 = m_camera->range();
    QNativeGestureEvent pinch(Qt::ZoomNativeGesture, QPointingDevice::primaryPointingDevice(), 2,
                              cursor, cursor, cursor, 0.25, QPointF());
    QVERIFY(m_nav->handleEvent(&pinch));
    QVERIFY(std::abs(m_camera->range() / (r1 / 1.25) - 1.0) <= kRangeTolerance);
    QVERIFY(distance(*m_camera->pixelAt(*point), cursor) <= 1.0);
}

void TestSceneNavigation::leftDragGrabsOnlyUnderPan()
{
    const Vec3d eye = m_camera->eye();
    // Without the Pan tool a left press belongs to the tool.
    QVERIFY(!send(QEvent::MouseButtonPress, QPointF(500, 400), Qt::LeftButton, Qt::LeftButton));
    QVERIFY(!send(QEvent::MouseMove, QPointF(560, 420), Qt::NoButton, Qt::LeftButton));
    QVERIFY(!send(QEvent::MouseButtonRelease, QPointF(560, 420), Qt::LeftButton, Qt::NoButton));
    QVERIFY((m_camera->eye() - eye).length() == 0.0);

    m_nav->setPanToolActive(true);
    const QPointF press(500.0, 400.0);
    const auto anchor = m_camera->worldAt(press);
    QVERIFY(anchor);
    drag(Qt::LeftButton, press, {QPointF(530, 410), QPointF(610, 470), QPointF(700, 520)});
    QVERIFY(distance(*m_camera->pixelAt(*anchor), QPointF(700, 520)) <= 0.5);
    QVERIFY(!m_nav->isDragging());
}

void TestSceneNavigation::middleDragGrabs()
{
    const QPointF press(700.0, 300.0);
    const auto anchor = m_camera->worldAt(press);
    QVERIFY(anchor);
    const double heading = m_camera->heading();
    drag(Qt::MiddleButton, press, {QPointF(650, 330), QPointF(420, 460)});
    QVERIFY(distance(*m_camera->pixelAt(*anchor), QPointF(420, 460)) <= 0.5);
    QVERIFY(headingDifference(m_camera->heading(), heading) < 0.5);
}

void TestSceneNavigation::orbitDragsTurnAboutThePressedPoint_data()
{
    QTest::addColumn<int>("button");
    QTest::addColumn<int>("modifiers");
    QTest::newRow("right drag") << int(Qt::RightButton) << int(Qt::NoModifier);
    QTest::newRow("alt left drag") << int(Qt::LeftButton) << int(Qt::AltModifier);
}

void TestSceneNavigation::orbitDragsTurnAboutThePressedPoint()
{
    QFETCH(int, button);
    QFETCH(int, modifiers);
    const QPointF press(600.0, 400.0); // The view center: the pivot is the target.
    const auto pivot = m_camera->worldAt(press);
    QVERIFY(pivot);
    const double heading = m_camera->heading();
    const double tilt = m_camera->tilt();
    // Right 40 px turns the scene right (heading +10 degrees); up 20 px tilts toward the horizon (+5).
    drag(Qt::MouseButton(button), press, {QPointF(620, 390), QPointF(640, 380)},
         Qt::KeyboardModifiers(modifiers));
    QVERIFY2(std::abs(headingDifference(m_camera->heading(), heading) - 10.0) < 1.0e-6,
             qPrintable(QString::number(m_camera->heading())));
    QVERIFY(std::abs(m_camera->heading() - std::fmod(heading + 10.0, 360.0)) < 1.0e-6);
    QVERIFY2(std::abs(m_camera->tilt() - (tilt + 5.0)) < 1.0e-6,
             qPrintable(QString::number(m_camera->tilt())));
    QVERIFY(distance(*m_camera->pixelAt(*pivot), press) <= 0.5);

    // An off-center pivot stays put too.
    const QPointF off(250.0, 600.0);
    const auto offPivot = m_camera->worldAt(off);
    QVERIFY(offPivot);
    drag(Qt::MouseButton(button), off, {QPointF(300, 560), QPointF(180, 640)},
         Qt::KeyboardModifiers(modifiers));
    QVERIFY(distance(*m_camera->pixelAt(*offPivot), off) <= 0.5);
}

void TestSceneNavigation::firstOrbitDragLeavesPlan()
{
    m_camera->setMode(Mode::Plan);
    drag(Qt::RightButton, QPointF(600, 400), {QPointF(600, 360)});
    QCOMPARE(m_camera->mode(), Mode::Ortho);
    QVERIFY(std::abs(m_camera->tilt() - 10.0) < 1.0e-6);
}

void TestSceneNavigation::lockedPlanPansInsteadOfOrbiting()
{
    m_camera->setPlanLocked(true);
    const double heading = m_camera->heading();
    for (const auto &[button, modifiers] :
         {std::pair{Qt::RightButton, Qt::KeyboardModifiers(Qt::NoModifier)},
          std::pair{Qt::LeftButton, Qt::KeyboardModifiers(Qt::AltModifier)}}) {
        const QPointF press(450.0, 350.0);
        const auto anchor = m_camera->worldAt(press);
        QVERIFY(anchor);
        const Vec3d eye = m_camera->eye();
        drag(button, press, {QPointF(500, 380), QPointF(620, 470)}, modifiers);
        QCOMPARE(m_camera->mode(), Mode::Plan);
        QVERIFY(m_camera->isPlanLocked());
        QVERIFY(m_camera->tilt() < 1.0e-7);
        // Level and grid-north up at the new target (grid north turns with the projection).
        QVERIFY(headingDifference(m_camera->heading(), m_camera->planHeading()) < 1.0e-6);
        QVERIFY(headingDifference(m_camera->heading(), heading) < 0.05);
        QVERIFY((m_camera->eye() - eye).length() > 1.0);
        QVERIFY(distance(*m_camera->pixelAt(*anchor), QPointF(620, 470)) <= 0.5);
    }
    // The wheel still zooms, and stays level.
    openswmmvis::ui::setMotionReduced(true);
    const double r0 = m_camera->range();
    QVERIFY(wheel(QPointF(300, 200), 120));
    QVERIFY(m_camera->range() < r0);
    QVERIFY(m_camera->tilt() < 1.0e-7);
}

void TestSceneNavigation::doubleClickFlies_data()
{
    QTest::addColumn<bool>("reduced");
    QTest::newRow("eased") << false;
    QTest::newRow("reduce motion") << true;
}

void TestSceneNavigation::doubleClickFlies()
{
    QFETCH(bool, reduced);
    openswmmvis::ui::setMotionReduced(reduced);
    const QPointF click(900.0, 250.0);
    const auto point = m_camera->worldAt(click);
    QVERIFY(point);
    const double r0 = m_camera->range();
    const double heading = m_camera->heading();
    const double tilt = m_camera->tilt();
    QVERIFY(m_nav->handleEvent(std::make_unique<QMouseEvent>(QEvent::MouseButtonDblClick, click,
                                                             click, Qt::LeftButton, Qt::LeftButton,
                                                             Qt::NoModifier)
                                   .get()));
    if (!reduced) {
        QVERIFY(m_nav->isAnimating());
        QVERIFY(QTest::qWaitFor([&]() { return !m_nav->isAnimating(); }, 2000));
    } else {
        QVERIFY(!m_nav->isAnimating());
    }
    QVERIFY2((m_camera->target() - *point).length() < 1.0e-3,
             qPrintable(QString::number((m_camera->target() - *point).length())));
    QVERIFY(std::abs(m_camera->range() / (r0 * SceneNavigationController::kFlyRangeFactor) - 1.0) <
            1.0e-6);
    QVERIFY(headingDifference(m_camera->heading(), heading) < 0.05);
    QVERIFY(std::abs(m_camera->tilt() - tilt) < 0.05);
    // A right double click is not a flight.
    QVERIFY(!m_nav->handleEvent(std::make_unique<QMouseEvent>(QEvent::MouseButtonDblClick, click,
                                                              click, Qt::RightButton,
                                                              Qt::RightButton, Qt::NoModifier)
                                    .get()));
}

void TestSceneNavigation::aPressStopsAnEasedMove()
{
    const double r0 = m_camera->range();
    QVERIFY(wheel(QPointF(600, 400), 360));
    QTest::qWait(60);
    QVERIFY(send(QEvent::MouseButtonPress, QPointF(600, 400), Qt::MiddleButton, Qt::MiddleButton));
    QVERIFY(!m_nav->isAnimating());
    const double stopped = m_camera->range();
    QVERIFY(stopped < r0 && stopped > r0 / std::pow(SceneNavigationController::kZoomPerNotch, 3.0));
    QTest::qWait(300);
    QCOMPARE(m_camera->range(), stopped);
    QVERIFY(send(QEvent::MouseButtonRelease, QPointF(600, 400), Qt::MiddleButton, Qt::NoButton));
}

void TestSceneNavigation::modeChangesEaseIntoPlan_data()
{
    QTest::addColumn<bool>("reduced");
    QTest::newRow("eased") << false;
    QTest::newRow("reduce motion") << true;
}

void TestSceneNavigation::modeChangesEaseIntoPlan()
{
    // Design spec section 2: a mode switch eases the camera over 200 ms; with Reduce motion it is
    // instant. Pressing Lock in another mode switches to plan view and locks.
    QFETCH(bool, reduced);
    openswmmvis::ui::setMotionReduced(reduced);
    const Vec3d target = m_camera->target();
    const double range = m_camera->range();
    m_nav->changeMode(Mode::Plan, true);
    if (!reduced) {
        QVERIFY(m_nav->isAnimating());
        QCOMPARE(m_camera->mode(), Mode::Perspective); // the projection switches on arrival
        QVERIFY(QTest::qWaitFor([&]() { return !m_nav->isAnimating(); }, 2000));
    } else {
        QVERIFY(!m_nav->isAnimating());
    }
    QCOMPARE(m_camera->mode(), Mode::Plan);
    QVERIFY(m_camera->isPlanLocked());
    QVERIFY(m_camera->tilt() < 1.0e-6);
    QVERIFY(headingDifference(m_camera->heading(), m_camera->planHeading()) < 0.05);
    QVERIFY2((m_camera->target() - target).length() < 1.0e-3,
             qPrintable(QString::number((m_camera->target() - target).length())));
    QVERIFY(std::abs(m_camera->range() / range - 1.0) < 1.0e-6);
    // Perspective and Ortho switch at once and unlock.
    m_nav->changeMode(Mode::Ortho);
    QVERIFY(!m_nav->isAnimating());
    QCOMPARE(m_camera->mode(), Mode::Ortho);
    QVERIFY(!m_camera->isPlanLocked());
}

void TestSceneNavigation::northUpTurnsTheShortWayAndKeepsTilt()
{
    const Vec3d target = m_camera->target();
    QVERIFY(std::abs(m_camera->heading() - 20.0) < 0.05);
    m_nav->faceNorth();
    QVERIFY(m_nav->isAnimating());
    QTest::qWait(60);
    const double midway = m_camera->heading();
    QVERIFY2(midway > -0.05 && midway < 20.05, qPrintable(QString::number(midway)));
    QVERIFY(QTest::qWaitFor([&]() { return !m_nav->isAnimating(); }, 2000));
    QVERIFY(headingDifference(m_camera->heading(), 0.0) < 0.05);
    QVERIFY(std::abs(m_camera->tilt() - 40.0) < 0.05);
    QVERIFY((m_camera->target() - target).length() < 1.0e-3);
    // Nothing in plan view, locked or not.
    m_camera->setPlanLocked(true);
    const double locked = m_camera->heading();
    m_nav->faceNorth();
    QVERIFY(!m_nav->isAnimating());
    QCOMPARE(m_camera->heading(), locked);
}

void TestSceneNavigation::aPressDropsAnUnfinishedPlan()
{
    m_nav->changeMode(Mode::Plan);
    QVERIFY(m_nav->isAnimating());
    QTest::qWait(60);
    QVERIFY(send(QEvent::MouseButtonPress, QPointF(600, 400), Qt::MiddleButton, Qt::MiddleButton));
    QVERIFY(!m_nav->isAnimating());
    QTest::qWait(300);
    QCOMPARE(m_camera->mode(), Mode::Perspective);
    QVERIFY(send(QEvent::MouseButtonRelease, QPointF(600, 400), Qt::MiddleButton, Qt::NoButton));
}

void TestSceneNavigation::cleanupTestCase()
{
    QFile file(outputDir() + QStringLiteral("/test_scene_navigation.json"));
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        file.write(QJsonDocument(m_report).toJson());
}

QTEST_MAIN(TestSceneNavigation)
#include "test_scene_navigation.moc"
