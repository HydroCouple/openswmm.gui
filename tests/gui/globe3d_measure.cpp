/**
 * @file      globe3d_measure.cpp
 * @brief     3D globe viewer P2.7: the gate's measurements (P2 sub-plan section 5, item 5) in the real
 *            main window: frame ms at orbit, regional and site range; the first frame of the globe
 *            and its basemap; tile requests per orbit gesture against the provider budget. P3.6
 *            adds the terrain: the first frame with every height tile, height tile requests per
 *            orbit, and the height texel ratio at the target (P3 sub-plan section 4).
 * @details   Runs on the native display (QT_QPA_PLATFORM=cocoa), with OPENSWMM_RENDER_PERF=1 and
 *            QSG_RHI_PROFILE=1 (GPU time from QRhi timestamps); labeled "capture", so the gui suite
 *            never runs it. The model is chosen by GLOBE_MEASURE_MODEL: "coupled_plaza" (EPSG:3857,
 *            the bundled basemap only) or "bellinge" (EPSG:25832, with the document's ESRI World
 *            Imagery layer, so it makes network requests; its project names the SRTM raster as the
 *            active terrain, so with P3 the scene samples height tiles too; GLOBE_MEASURE_NO_TERRAIN=1
 *            strips that for an attribution run). Each is copied first.
 *
 *            - First frame: the document opens on the 2D canvas; the clock starts when View ▸ Map
 *              Renderer switches it to the 3D Scene, which builds the scene, and stops at the first
 *              frame drawn and at the first frame with every tile's image on the GPU.
 *            - Frame ms: at each range the camera turns 1° per frame for 180 frames, after 10
 *              warm-up frames, as fast as the window presents. Reported: the interval between
 *              frames, the CPU time to record a frame, and the GPU time, as median, p95 and max.
 *            - Tile requests: a right-button orbit drag of 360 px (90° of heading) over about
 *              1.5 s at regional and site range; requests counted during the drag and until the
 *              queue drains, against kMaxInFlight.
 *
 *            - Terrain (P3.6, when the document has an active terrain): every wait for a complete
 *              frame also waits for every tile's own height tile; the first-frame and orbit rows
 *              report when that happened and how many tiles were sampled; each turn reports the
 *              height tiles drawn and the deepest height level's texel spacing against the DEM's
 *              pixel (the gate's 0.5-2) and against a device pixel.
 *
 *            Output: <GLOBE_MEASURE_OUTPUT or tests/output/globe3d/p2/measure>/<model>/measure.json.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/basemaptilesource.h"
#include "scene/globesceneitem.h"
#include "scene/globeview.h"
#include "scene/scenecameramodel.h"
#include "scene/terraintilesource.h"
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "ui/theme/thememanager.h"

#include <QDir>
#include <QGuiApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QScreen>
#include <QWheelEvent>
#include <QEvent>
#include <QSettings>
#include <QTest>

#include <algorithm>
#include <chrono>
#include <vector>

using openswmmvis::scene::BasemapTileSource;
using openswmmvis::scene::GlobeRenderer;
using openswmmvis::scene::GlobeSceneItem;
using openswmmvis::scene::GlobeView;
using openswmmvis::scene::SceneCameraModel;
using openswmmvis::scene::TerrainTileSource;
using openswmmvis::scene::Vec3d;

namespace
{

qint64 nowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

/*!
 * \class EventClock
 * \brief Times the main thread's events: the receiver and type of the event that preceded each
 *        gap over \c kGapMs between two deliveries (the event that ran long, or an idle wait).
 */
class EventClock : public QObject
{
public:
    static constexpr double kGapMs = 30.0;
    struct Gap {
        double ms = 0.0;
        double atS = 0.0; ///< Since the clock started.
        QString before;   ///< "Class(objectName) type" of the event delivered before the gap.
    };
    std::vector<Gap> gaps;
    QHash<QString, double> msByKind; ///< Main-thread time between deliveries, by the event before.
    QHash<QString, int> countByKind;
    qint64 started = nowNs();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        const qint64 now = nowNs();
        if (m_last > 0) {
            const double ms = double(now - m_last) / 1e6;
            if (ms > kGapMs)
                gaps.push_back({ms, double(now - started) / 1e9, m_lastEvent});
            msByKind[m_lastKind] += ms;
            ++countByKind[m_lastKind];
        }
        m_last = now;
        m_lastKind = QStringLiteral("%1 type %2")
                         .arg(QLatin1String(watched->metaObject()->className()))
                         .arg(int(event->type()));
        m_lastEvent =
            QStringLiteral("%1(%2) type %3")
                .arg(QLatin1String(watched->metaObject()->className()), watched->objectName())
                .arg(int(event->type()));
        return false;
    }

private:
    qint64 m_last = -1;
    QString m_lastEvent;
    QString m_lastKind;
};

/*! \brief Median, p95 and max of \p values, in a JSON object. */
QJsonObject summary(std::vector<double> values)
{
    QJsonObject out;
    out[QStringLiteral("n")] = int(values.size());
    if (values.empty())
        return out;
    std::sort(values.begin(), values.end());
    const auto at = [&](double q) {
        return values[std::min(values.size() - 1, size_t(q * double(values.size() - 1) + 0.5))];
    };
    out[QStringLiteral("median")] = at(0.5);
    out[QStringLiteral("p95")] = at(0.95);
    out[QStringLiteral("max")] = values.back();
    return out;
}

/*! \brief The clock's gaps over 30 ms and the ten kinds of event followed by the most main-thread time. */
void addClockJson(QJsonObject &out, const EventClock &clock)
{
    QJsonArray longEvents;
    for (const EventClock::Gap &g : clock.gaps)
        longEvents.append(QJsonObject{{QStringLiteral("ms"), g.ms},
                                      {QStringLiteral("at_s"), g.atS},
                                      {QStringLiteral("eventBefore"), g.before}});
    out[QStringLiteral("eventGapsOver30ms")] = longEvents;
    QJsonArray byKind;
    QList<QString> kinds = clock.msByKind.keys();
    std::sort(kinds.begin(), kinds.end(), [&](const QString &a, const QString &b) {
        return clock.msByKind.value(a) > clock.msByKind.value(b);
    });
    for (int i = 0; i < kinds.size() && i < 10; ++i)
        byKind.append(QJsonObject{{QStringLiteral("eventBefore"), kinds[i]},
                                  {QStringLiteral("ms"), clock.msByKind.value(kinds[i])},
                                  {QStringLiteral("count"), clock.countByKind.value(kinds[i])}});
    out[QStringLiteral("mainThreadMsByEventBefore")] = byKind;
}

} // namespace

class Globe3dMeasure : public QObject
{
    Q_OBJECT

private:
    SWMMVis *m_win = nullptr;
    SWMMVisProjectWindow *m_project = nullptr;
    GlobeView *m_globe = nullptr;
    QString m_model;
    QString m_out;
    QJsonObject m_report;

    GlobeSceneItem *item() const { return m_globe->sceneItem(); }

    /*! \brief The scene's height source while the document has an active terrain (P3). */
    TerrainTileSource *terrain() const
    {
        TerrainTileSource *source = m_globe->terrain();
        return source && !source->source().path.isEmpty() ? source : nullptr;
    }

    /*!
     * \brief Waits until a frame draws every tile with its own image (no upload pending, no bare
     *        or ancestor tile) and, with a terrain, every tile with its own height tile, or
     *        \p timeoutMs passes. The item reports a frame when the next one starts, so the wait
     *        asks for a frame every 50 ms.
     * \param heightsAt The finish time of the first frame with every height tile, -1 when none came
     *        in time, 0 without a terrain.
     * \return The finish time of the first frame with every image, or -1.
     */
    qint64 waitForComplete(int timeoutMs, qint64 *heightsAt = nullptr)
    {
        qint64 found = -1;
        qint64 heights = terrain() ? -1 : 0;
        const auto conn = connect(item(), &GlobeSceneItem::frameRendered, this, [&] {
            const GlobeRenderer::Stats s = item()->lastStats();
            if (found < 0 && !s.pending && s.tilesBare == 0 && s.tilesAncestor == 0)
                found = s.finishedAtNs;
            if (heights < 0 && s.tilesSelected > 0 && s.heightTilesOwn == s.tilesSelected)
                heights = s.finishedAtNs;
        });
        const qint64 deadline = nowNs() + qint64(timeoutMs) * 1000000;
        while ((found < 0 || heights < 0) && nowNs() < deadline) {
            item()->update();
            QTest::qWait(50);
        }
        disconnect(conn);
        if (heightsAt)
            *heightsAt = heights;
        return found;
    }

    /*!
     * \brief P3.6: the last frame's height tiles and the deepest height level's texel spacing, against
     *        the DEM's pixel (the gate's reading of "0.5-2 texels per pixel") and a device pixel.
     */
    void addHeightStats(QJsonObject &out) const
    {
        TerrainTileSource *source = terrain();
        out[QStringLiteral("terrain")] = source != nullptr;
        if (!source)
            return;
        const GlobeRenderer::Stats s = item()->lastStats();
        const TerrainTileSource::Probe probe = source->probe();
        out[QStringLiteral("heightTilesOwnLastFrame")] = s.heightTilesOwn;
        out[QStringLiteral("heightTilesAncestorLastFrame")] = s.heightTilesAncestor;
        out[QStringLiteral("maxDataZoom")] = probe.maxDataZoom;
        out[QStringLiteral("demPixelMeters")] = probe.pixelMeters;
        out[QStringLiteral("heightTexelMeters")] = s.heightTexelMeters;
        out[QStringLiteral("demPixelsPerHeightTexel")] =
            s.heightTexelMeters > 0.0 ? probe.pixelMeters / s.heightTexelMeters : 0.0;
        out[QStringLiteral("heightTexelsPerPixelAtTarget")] = s.heightTexelsPerPixel;
    }

    void aim(double range, double heading, double tilt)
    {
        SceneCameraModel *camera = m_globe->camera();
        SceneCameraModel::State s = camera->state();
        s.mode = SceneCameraModel::Mode::Perspective;
        s.planLocked = false;
        QVERIFY(camera->setState(s));
        camera->lookAt(m_target, range, heading, tilt);
        m_globe->setCameraOwned();
    }

    /*! \brief Turns the camera 1° per frame; records what each frame cost. */
    QJsonObject turn(double range, double tilt)
    {
        aim(range, 0.0, tilt);
        qint64 heightsSettled = 0;
        const qint64 settled = waitForComplete(8000, &heightsSettled);
        std::vector<double> interval, record, gpu;
        int frames = 0;
        int pending = 0;
        qint64 previous = -1;
        double heading = 0.0;
        constexpr int kWarmUp = 10;
        constexpr int kMeasured = 180;
        bool done = false;
        SceneCameraModel *camera = m_globe->camera();
        const auto conn = connect(item(), &GlobeSceneItem::frameRendered, this, [&] {
            const GlobeRenderer::Stats s = item()->lastStats();
            ++frames;
            if (frames > kWarmUp) {
                if (previous > 0)
                    interval.push_back(double(s.finishedAtNs - previous) / 1e6);
                record.push_back(s.recordMs);
                if (s.gpuMs > 0.0)
                    gpu.push_back(s.gpuMs);
                pending += s.pending ? 1 : 0;
            }
            previous = s.finishedAtNs;
            if (frames >= kWarmUp + kMeasured) {
                done = true;
                return;
            }
            heading += 1.0;
            camera->lookAt(camera->target(), range, heading, tilt);
        });
        EventClock clock; // P3.6: the main thread's time by the event before it, during the turn
        qApp->installEventFilter(&clock);
        camera->lookAt(camera->target(), range, heading, tilt); // the first frame of the chain
        const qint64 deadline = nowNs() + 30000LL * 1000000;
        while (!done && nowNs() < deadline)
            QTest::qWait(5);
        disconnect(conn);
        qApp->removeEventFilter(&clock);
        QJsonObject out;
        addClockJson(out, clock);
        out[QStringLiteral("range_m")] = range;
        out[QStringLiteral("tilt_deg")] = tilt;
        out[QStringLiteral("tilesCompleteBeforeTurn")] = settled > 0;
        out[QStringLiteral("frames")] = frames;
        out[QStringLiteral("framesWithUploadsPending")] = pending;
        out[QStringLiteral("frameIntervalMs")] = summary(interval);
        out[QStringLiteral("recordCpuMs")] = summary(record);
        out[QStringLiteral("gpuMs")] = summary(gpu);
        const GlobeRenderer::Stats last = item()->lastStats();
        out[QStringLiteral("tilesSelectedLastFrame")] = last.tilesSelected;
        addHeightStats(out);
        if (terrain())
            out[QStringLiteral("heightsCompleteBeforeTurn")] = heightsSettled > 0;
        return out;
    }

    /*! \brief A right-button orbit drag of 360 px; the requests it causes. */
    QJsonObject orbitGesture(double range, double tilt)
    {
        aim(range, 0.0, tilt);
        waitForComplete(15000);
        BasemapTileSource *source = m_globe->imagery();
        const int before = source->counters().networkRequests;
        TerrainTileSource *heights = terrain();
        const int heightsBefore = heights ? heights->sampledTiles() : 0;
        const QPoint start = m_globe->rect().center();
        const auto send = [&](QEvent::Type type, const QPoint &p, Qt::MouseButton button,
                              Qt::MouseButtons buttons) {
            QMouseEvent event(type, QPointF(p), QPointF(m_globe->mapToGlobal(p)), button, buttons,
                              Qt::NoModifier);
            QCoreApplication::sendEvent(m_globe, &event);
        };
        const qint64 t0 = nowNs();
        send(QEvent::MouseButtonPress, start, Qt::RightButton, Qt::RightButton);
        for (int i = 1; i <= 90; ++i) {
            send(QEvent::MouseMove, start + QPoint(4 * i, 0), Qt::NoButton, Qt::RightButton);
            QTest::qWait(16);
        }
        send(QEvent::MouseButtonRelease, start + QPoint(360, 0), Qt::RightButton, Qt::NoButton);
        const double gestureMs = double(nowNs() - t0) / 1e6;
        const int duringGesture = source->counters().networkRequests - before;
        const int heightsDuringGesture = heights ? heights->sampledTiles() - heightsBefore : 0;
        qint64 heightsComplete = 0;
        const qint64 complete = waitForComplete(20000, &heightsComplete);
        const int total = source->counters().networkRequests - before;
        QJsonObject out;
        out[QStringLiteral("range_m")] = range;
        out[QStringLiteral("tilt_deg")] = tilt;
        out[QStringLiteral("gestureMs")] = gestureMs;
        out[QStringLiteral("headingAfter_deg")] = m_globe->camera()->heading();
        out[QStringLiteral("requestsDuringGesture")] = duringGesture;
        out[QStringLiteral("requestsUntilComplete")] = total;
        out[QStringLiteral("completeAfterGestureMs")] =
            complete > 0 ? double(complete - t0) / 1e6 - gestureMs : -1.0;
        out[QStringLiteral("budgetInFlight")] = BasemapTileSource::kMaxInFlight;
        out[QStringLiteral("failures")] = source->counters().networkFailures;
        if (heights) {
            out[QStringLiteral("heightRequestsDuringGesture")] = heightsDuringGesture;
            out[QStringLiteral("heightRequestsUntilComplete")] =
                heights->sampledTiles() - heightsBefore;
            out[QStringLiteral("heightsCompleteAfterGestureMs")] =
                heightsComplete > 0 ? double(heightsComplete - t0) / 1e6 - gestureMs : -1.0;
            out[QStringLiteral("heightBudgetInFlight")] = TerrainTileSource::kMaxInFlight;
        }
        return out;
    }

    /*!
     * \brief A wheel zoom at the center: \p notches steps in, a pause, the same steps out, 16 ms
     *        apart, from \p range at 45 degrees. The owner's first look (2026-12-07) froze for
     *        400 ms at a time while zooming; the gaps between frames are the measurement.
     * \param trackpad Phased events with pixel deltas, as a trackpad or Magic Mouse sends them (the
     *        camera moves at once); otherwise classic notches, which animate.
     */
    QJsonObject wheelGesture(double range, bool trackpad, int notches)
    {
        aim(range, 0.0, 45.0);
        waitForComplete(15000);
        BasemapTileSource *source = m_globe->imagery();
        const int before = source->counters().networkRequests;
        std::vector<double> interval;
        std::vector<double> gapAt; // seconds since the gesture began, of every gap over 100 ms
        qint64 previous = -1;
        int frames = 0;
        int pending = 0;
        qint64 t0 = 0;
        const auto conn = connect(item(), &GlobeSceneItem::frameRendered, this, [&] {
            const GlobeRenderer::Stats s = item()->lastStats();
            ++frames;
            if (previous > 0) {
                const double ms = double(s.finishedAtNs - previous) / 1e6;
                interval.push_back(ms);
                if (ms > 100.0)
                    gapAt.push_back(double(s.finishedAtNs - t0) / 1e9);
            }
            previous = s.finishedAtNs;
            pending += s.pending ? 1 : 0;
        });
        const QPoint p = m_globe->rect().center();
        const auto send = [&](int deltaY, Qt::ScrollPhase phase) {
            QWheelEvent event(QPointF(p), QPointF(m_globe->mapToGlobal(p)),
                              trackpad ? QPoint(0, deltaY / 8) : QPoint(), QPoint(0, deltaY),
                              Qt::NoButton, Qt::NoModifier, phase, false,
                              trackpad ? Qt::MouseEventSynthesizedBySystem
                                       : Qt::MouseEventNotSynthesized);
            QCoreApplication::sendEvent(m_globe, &event);
        };
        qInfo("wheelZoom: start range=%g trackpad=%d notches=%d", range, trackpad ? 1 : 0, notches);
        EventClock clock;
        qApp->installEventFilter(&clock);
        t0 = nowNs();
        for (int pass = 0; pass < 2; ++pass) {
            const int delta = pass == 0 ? 120 : -120;
            if (trackpad)
                send(0, Qt::ScrollBegin);
            for (int i = 0; i < notches; ++i) {
                send(delta, trackpad ? Qt::ScrollUpdate : Qt::NoScrollPhase);
                QTest::qWait(16);
            }
            if (trackpad)
                send(0, Qt::ScrollEnd);
            QTest::qWait(600);
        }
        const double gestureMs = double(nowNs() - t0) / 1e6;
        const qint64 complete = waitForComplete(20000);
        disconnect(conn);
        qApp->removeEventFilter(&clock);
        qInfo("wheelZoom: end");
        QJsonObject out;
        out[QStringLiteral("range_m")] = range;
        out[QStringLiteral("trackpad")] = trackpad;
        out[QStringLiteral("notches")] = notches;
        out[QStringLiteral("gestureMs")] = gestureMs;
        out[QStringLiteral("frames")] = frames;
        out[QStringLiteral("framesWithUploadsPending")] = pending;
        out[QStringLiteral("frameIntervalMs")] = summary(interval);
        out[QStringLiteral("gapsOver100ms")] = int(gapAt.size());
        QJsonArray gaps;
        for (double s : gapAt)
            gaps.append(s);
        out[QStringLiteral("gapsOver100msAt_s")] = gaps;
        out[QStringLiteral("rangeAfter_m")] = m_globe->camera()->range();
        out[QStringLiteral("requestsUntilComplete")] = source->counters().networkRequests - before;
        out[QStringLiteral("completeAfterGestureMs")] =
            complete > 0 ? double(complete - t0) / 1e6 - gestureMs : -1.0;
        out[QStringLiteral("failures")] = source->counters().networkFailures;
        addClockJson(out, clock);
        return out;
    }

    Vec3d m_target;

private slots:
    void initTestCase()
    {
        m_model = qEnvironmentVariable("GLOBE_MEASURE_MODEL", QStringLiteral("coupled_plaza"));
        // GLOBE_MEASURE_OUTPUT keeps an ad-hoc run (the wheel-zoom repro) out of the gate's folder.
        m_out = qEnvironmentVariable("GLOBE_MEASURE_OUTPUT",
                                     QStringLiteral(SWMMVIS_GLOBE_MEASURE_OUTPUT) +
                                         QLatin1Char('/') + m_model);
        QDir().mkpath(m_out);
        QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMGlobeMeasure"));
        QCoreApplication::setApplicationName(QStringLiteral("GlobeMeasure"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           m_out + QStringLiteral("/settings"));
        QSettings().clear();
        // Animations run, as for a user (the turn is driven frame by frame, not animated).
        openswmmvis::ui::ThemeManager::instance()->setMotionPreference(
            openswmmvis::ui::ThemeManager::Preference::Off);

        QString fixture;
        const QString dir = m_out + QStringLiteral("/fixture");
        QDir(dir).removeRecursively();
        QDir().mkpath(dir);
        if (m_model == QLatin1String("bellinge")) {
            // The P0 fixture: the .inp, its .oswp (ESRI World Imagery) and the mesh.
            const QDir source(QStringLiteral(SWMMVIS_SOURCE_DIR) +
                              QStringLiteral("/tests/output/globe3d/p0/metal/fixture/bellinge_2d"));
            for (const QString &name : source.entryList(QDir::Files))
                QVERIFY(QFile::copy(source.filePath(name), dir + QLatin1Char('/') + name));
            fixture = dir + QStringLiteral("/BellingeSWMM_v021_nopervious.oswp");
            if (qEnvironmentVariableIntValue("GLOBE_MEASURE_NO_TERRAIN") == 1) {
                // P3.6 attribution: the same project without its active terrain or raster.
                QFile file(fixture);
                QVERIFY(file.open(QIODevice::ReadOnly));
                QJsonObject project = QJsonDocument::fromJson(file.readAll()).object();
                file.close();
                QJsonArray sessions = project.value(QStringLiteral("sessions")).toArray();
                for (int i = 0; i < sessions.size(); ++i) {
                    QJsonObject session = sessions.at(i).toObject();
                    session.remove(QStringLiteral("terrain"));
                    sessions[i] = session;
                }
                project[QStringLiteral("sessions")] = sessions;
                // Without the raster layer too: the project window otherwise makes the first
                // raster the active terrain.
                project[QStringLiteral("gisLayers")] = QJsonArray();
                QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
                file.write(QJsonDocument(project).toJson());
                file.close();
            }
        } else {
            fixture = dir + QStringLiteral("/coupled_plaza.inp");
            QVERIFY(
                QFile::copy(QStringLiteral(SWMMVIS_SOURCE_DIR) +
                                QStringLiteral("/docs/manual/tutorials/models/coupled_plaza.inp"),
                            fixture));
        }
        qputenv("SWMMVIS_MAP_RENDERER", "2d"); // the clock starts at the switch to 3D
        qputenv("SWMMVIS_OPEN_ON_STARTUP", fixture.toUtf8());

        m_win = new SWMMVis(nullptr);
        m_win->resize(1440, 900);
        // On the densest screen (the built-in Retina one), wherever macOS would put the window.
        QScreen *screen = QGuiApplication::primaryScreen();
        for (QScreen *s : QGuiApplication::screens())
            if (s->devicePixelRatio() > screen->devicePixelRatio())
                screen = s;
        m_win->move(screen->availableGeometry().topLeft() + QPoint(20, 20));
        m_report[QStringLiteral("screen")] =
            QJsonObject{{QStringLiteral("name"), screen->name()},
                        {QStringLiteral("devicePixelRatio"), screen->devicePixelRatio()},
                        {QStringLiteral("refreshRate"), screen->refreshRate()}};
        m_win->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_win));
        QTRY_COMPARE_WITH_TIMEOUT(m_win->findChildren<SWMMVisProjectWindow *>().size(), 1, 120000);
        m_project = m_win->findChildren<SWMMVisProjectWindow *>().first();
        m_project->showMaximized();
        QTest::qWait(3000); // the model, its layers and the 2D canvas settle
        QVERIFY(!m_project->globeView() || !m_project->globeView()->isShownOverCanvas());
    }

    void firstFrame()
    {
        const qint64 t0 = nowNs();
        m_project->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        m_globe = m_project->globeView();
        QVERIFY(m_globe && m_globe->isShownOverCanvas());
        const qint64 built = nowNs();
        qint64 first = -1;
        const auto conn = connect(item(), &GlobeSceneItem::frameRendered, this, [&] {
            if (first < 0)
                first = item()->lastStats().finishedAtNs;
        });
        const qint64 deadline = nowNs() + 10000LL * 1000000;
        while (first < 0 && nowNs() < deadline) {
            item()->update();
            QTest::qWait(5);
        }
        disconnect(conn);
        QVERIFY(first > 0);
        qint64 heightsComplete = 0;
        const qint64 complete = waitForComplete(30000, &heightsComplete);
        QJsonObject out;
        out[QStringLiteral("switchCallMs")] = double(built - t0) / 1e6;
        out[QStringLiteral("firstFrameMs")] = double(first - t0) / 1e6;
        out[QStringLiteral("tilesCompleteMs")] = complete > 0 ? double(complete - t0) / 1e6 : -1.0;
        out[QStringLiteral("targetMs")] = 1000;
        out[QStringLiteral("networkRequests")] = m_globe->imagery()->counters().networkRequests;
        out[QStringLiteral("rangeAtOpen_m")] = m_globe->camera()->range();
        if (TerrainTileSource *heights = terrain()) {
            out[QStringLiteral("terrainName")] = heights->source().name;
            out[QStringLiteral("heightsCompleteMs")] =
                heightsComplete > 0 ? double(heightsComplete - t0) / 1e6 : -1.0;
            out[QStringLiteral("heightRequests")] = heights->sampledTiles();
        }
        addHeightStats(out);
        m_report[QStringLiteral("firstFrame")] = out;
        m_target = m_globe->camera()->target();
    }

    void frameTimes()
    {
        QVERIFY(m_globe);
        QJsonArray rows;
        rows.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("orbit")},
                                {QStringLiteral("result"), turn(1.42e7, 0.0)}});
        rows.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("regional")},
                                {QStringLiteral("result"), turn(2.0e5, 45.0)}});
        rows.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("site")},
                                {QStringLiteral("result"), turn(1.0e3, 60.0)}});
        m_report[QStringLiteral("frameTimes")] = rows;
    }

    void tileRequestsPerOrbit()
    {
        QVERIFY(m_globe);
        QJsonArray rows;
        rows.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("regional")},
                                {QStringLiteral("result"), orbitGesture(2.0e5, 45.0)}});
        rows.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("site")},
                                {QStringLiteral("result"), orbitGesture(1.0e3, 60.0)}});
        m_report[QStringLiteral("tileRequestsPerOrbit")] = rows;
    }

    void wheelZoom()
    {
        QVERIFY(m_globe);
        QJsonArray rows;
        rows.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("regional-wheel")},
                                {QStringLiteral("result"), wheelGesture(2.0e5, false, 30)}});
        rows.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("regional-trackpad")},
                                {QStringLiteral("result"), wheelGesture(2.0e5, true, 30)}});
        m_report[QStringLiteral("wheelZoom")] = rows;
    }

    void cleanupTestCase()
    {
        m_report[QStringLiteral("model")] = m_model;
        m_report[QStringLiteral("rhiProfile")] = qEnvironmentVariable("QSG_RHI_PROFILE");
        QFile file(m_out + QStringLiteral("/measure.json"));
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            file.write(QJsonDocument(m_report).toJson());
        if (m_project)
            m_project->setHasChanges(false);
        m_win->close();
        delete m_win;
        m_win = nullptr;
    }
};

QTEST_MAIN(Globe3dMeasure)
#include "globe3d_measure.moc"
