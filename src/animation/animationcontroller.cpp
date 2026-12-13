/**
 * @file      animationcontroller.cpp
 * @brief     AnimationController drives playback of one or more SWMMResultsLayers using a
 *            primary/secondary model.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "animation/animationcontroller.h"
#include "layers/swmmresultslayer.h"
#include "layers/swmm2dresultslayer.h"

// Slice S2.5a (RENDERING_OUTPUT_SUBLAYERS_PLAN.md §2 Decision 3) — per-tick
// dispatch to ISublayerHost so only DYNAMIC sublayers invalidate on
// animation ticks. The dynamic_cast in the slot bodies activates this only
// when the layer actually inherits the host (1D layer adopted in S2.4;
// 2D layer adopts in S5).
#include "render/isublayerhost.h"

#include <QTimer>

AnimationController::AnimationController(QObject *parent)
    : QObject(parent), m_timer(new QTimer(this))
{
    m_timer->setSingleShot(false);
    connect(m_timer, &QTimer::timeout, this, &AnimationController::onTimerTick);
}

AnimationController::~AnimationController()
{
    // m_timer is a child QObject — deleted automatically
}

// ---------------------------------------------------------------------------
// Primary layer
// ---------------------------------------------------------------------------

void AnimationController::setPrimaryLayer(SWMMResultsLayer *layer)
{
    if (m_primaryLayer == layer)
        return;

    if (m_playing)
        pause();
    disconnectPrimary();

    m_primaryLayer = layer;
    connectPrimary();

    if (primaryDrives()) {
        emit currentPeriodChanged(m_primaryLayer->currentTimeStep());
        emit currentTimeChanged(m_primaryLayer->currentDateTime());
        emit totalPeriodsChanged(m_primaryLayer->totalTimeSteps());
    } else if (m_fallback2D) {
        // Demoting the 1D primary back to "no primary" — let the 2D fallback
        // continue driving by re-emitting its current state.
        emit currentPeriodChanged(m_fallback2D->currentTimeIndex());
        if (auto *src = m_fallback2D->source()) {
            emit currentTimeChanged(src->simTimeAt(m_fallback2D->currentTimeIndex()));
            emit totalPeriodsChanged(src->timeCount());
        }
    }

    emit primaryLayerChanged(m_primaryLayer);
    syncFallbackToPrimary();
    setLiveHeld(false); // A new driver, such as a new run's results, is not held.
    followLatestLiveFrame();
}

SWMMResultsLayer *AnimationController::primaryLayer() const
{
    return m_primaryLayer;
}

void AnimationController::connectPrimary()
{
    if (!m_primaryLayer)
        return;
    // Slice §Y.1 — only one wire from the primary into the cascade.
    // onPrimaryPeriodChanged derives the wall-clock time from the layer and
    // emits currentTimeChanged itself, so the second
    // currentDateTimeChanged → onPrimaryTimeChanged bridge is gone. The
    // layer still emits currentDateTimeChanged for direct Q_PROPERTY / UI
    // consumers (DateTime edit widget binding).
    connect(m_primaryLayer, &SWMMResultsLayer::currentTimeStepChanged, this,
            &AnimationController::onPrimaryPeriodChanged);
    connect(m_primaryLayer, &SWMMResultsLayer::totalTimeStepsChanged, this,
            &AnimationController::onPrimaryTotalStepsChanged);
    // Slice Z.13-controller — refresh the timer interval whenever the
    // primary's TemporalSpec changes (Temporal tab edit, project load,
    // programmatic setter). The lambda gates on m_playing so we don't
    // restart a stopped timer; updateTimerInterval is idempotent when
    // the timer is idle.
    connect(m_primaryLayer, &OpenSWMMVisLayer::temporalSpecChanged, this,
            [this]() { updateTimerInterval(); });
    // Reset direction when the primary switches — pingPong state is
    // not preserved across layer swaps.
    m_direction = 1;
}

void AnimationController::disconnectPrimary()
{
    if (!m_primaryLayer)
        return;
    disconnect(m_primaryLayer, &SWMMResultsLayer::currentTimeStepChanged, this,
               &AnimationController::onPrimaryPeriodChanged);
    disconnect(m_primaryLayer, &SWMMResultsLayer::totalTimeStepsChanged, this,
               &AnimationController::onPrimaryTotalStepsChanged);
    // Slice Z.13-controller — drop the spec observer; the lambda we
    // installed in connectPrimary captured `this` so disconnect needs
    // the sender + receiver pair to undo it.
    disconnect(m_primaryLayer, &OpenSWMMVisLayer::temporalSpecChanged, this, nullptr);
}

// ---------------------------------------------------------------------------
// 2D fallback layer (Slice CF.MVP-fix.1)
// ---------------------------------------------------------------------------

void AnimationController::setFallback2DLayer(SWMM2DResultsLayer *layer)
{
    if (m_fallback2D == layer)
        return;

    if (m_playing)
        pause();
    disconnectFallback2D();
    if (m_fallback2D) {
        // Released: its gate opens again, like any layer the controller does not drive.
        m_fallback2D->setLiveRenderEnabled(true);
        m_fallback2D->setFollowLive(false);
    }
    m_fallback2D = layer;
    if (m_fallback2D) {
        // The controller owns the clock for both selected outputs. A layer
        // must not independently jump ahead of the shared cursor on ingestion.
        m_fallback2D->setLiveRenderEnabled(m_liveRendering);
        m_fallback2D->setFollowLive(false);
    }
    connectFallback2D();

    // If no 1D primary is driving, refresh state off the fallback so the
    // slider + DateTime widget pick up the right range / current frame.
    if (!primaryDrives() && m_fallback2D) {
        if (auto *src = m_fallback2D->source()) {
            emit totalPeriodsChanged(src->timeCount());
            emit currentPeriodChanged(m_fallback2D->currentTimeIndex());
            emit currentTimeChanged(src->simTimeAt(m_fallback2D->currentTimeIndex()));
        }
    }
    syncFallbackToPrimary();
    if (!primaryDrives())
        setLiveHeld(false); // A new driver, such as a new run's results, is not held.
    followLatestLiveFrame();
}

void AnimationController::connectFallback2D()
{
    if (!m_fallback2D)
        return;
    connect(m_fallback2D, &SWMM2DResultsLayer::currentTimeChanged, this,
            &AnimationController::onFallback2DPeriodChanged);
    connect(m_fallback2D, &SWMM2DResultsLayer::currentDateTimeChanged, this,
            &AnimationController::onFallback2DTimeChanged);
    connect(m_fallback2D, &SWMM2DResultsLayer::timeRangeChanged, this,
            &AnimationController::onFallback2DRangeChanged);
    // Slice Z.13-controller-2d-fallback — refresh tick interval when the
    // 2D layer's TemporalSpec changes (mirrors the 1D primary path in
    // connectPrimary). Only meaningful when no 1D primary is set; when
    // a 1D primary takes over, updateTimerInterval ignores this layer's
    // spec.
    connect(m_fallback2D, &OpenSWMMVisLayer::temporalSpecChanged, this,
            [this]() { updateTimerInterval(); });
}

void AnimationController::disconnectFallback2D()
{
    if (!m_fallback2D)
        return;
    disconnect(m_fallback2D, &SWMM2DResultsLayer::currentTimeChanged, this,
               &AnimationController::onFallback2DPeriodChanged);
    disconnect(m_fallback2D, &SWMM2DResultsLayer::currentDateTimeChanged, this,
               &AnimationController::onFallback2DTimeChanged);
    disconnect(m_fallback2D, &SWMM2DResultsLayer::timeRangeChanged, this,
               &AnimationController::onFallback2DRangeChanged);
    disconnect(m_fallback2D, &OpenSWMMVisLayer::temporalSpecChanged, this, nullptr);
}

// ---------------------------------------------------------------------------
// Driver-agnostic accessors (1D primary preferred, then 2D fallback)
// ---------------------------------------------------------------------------

bool AnimationController::hasDriver() const
{
    return m_primaryLayer != nullptr || m_fallback2D != nullptr;
}

bool AnimationController::primaryDrives() const
{
    return m_primaryLayer && m_primaryLayer->totalTimeSteps() > 0;
}

int AnimationController::driverTotalSteps() const
{
    if (primaryDrives())
        return m_primaryLayer->totalTimeSteps();
    if (m_fallback2D)
        return m_fallback2D->source() ? m_fallback2D->source()->timeCount() : 0;
    return 0;
}

int AnimationController::driverCurrentStep() const
{
    if (primaryDrives())
        return m_primaryLayer->currentTimeStep();
    if (m_fallback2D)
        // Advance from the requested cursor while the last fit is in flight.
        // Reusing the displayed cursor repeats the same request on fast ticks
        // and makes the speed control stall at the reconstruction rate.
        return std::max(0, m_fallback2D->requestedTimeIndex());
    return 0;
}

void AnimationController::driverSetStep(int step)
{
    if (primaryDrives()) {
        const bool unchanged = m_primaryLayer->currentTimeStep() == step;
        m_primaryLayer->setCurrentTimeStep(step);
        if (unchanged)
            onPrimaryPeriodChanged(step); // Also synchronize a newly selected 2D output.
    } else if (m_fallback2D) {
        m_fallback2D->setFollowLive(false);
        m_fallback2D->setCurrentTimeIndex(step);
    }
}

bool AnimationController::driverIsLive() const
{
    if (primaryDrives())
        return m_primaryLayer->isLive();
    if (m_fallback2D)
        return m_fallback2D->source() && m_fallback2D->source()->isLive();
    return false;
}

QDateTime AnimationController::driverStartTime() const
{
    // 2026-07-19 — use the REPORTED start (period 0's time), not the
    // simulation start. endDateTime() is the last frame's time, so the
    // span must open at the first frame's time too; anchoring on
    // START_DATE left a dead zone at the left of the global slider
    // whenever REPORT_START != START_DATE (frame 0 normalized to > 0).
    if (primaryDrives())
        return m_primaryLayer->reportedStartDateTime();
    if (m_fallback2D && m_fallback2D->source())
        return m_fallback2D->source()->simTimeAt(0);
    return {};
}

QDateTime AnimationController::driverEndTime() const
{
    if (primaryDrives())
        return m_primaryLayer->endDateTime();
    if (m_fallback2D && m_fallback2D->source()) {
        const int n = m_fallback2D->source()->timeCount();
        if (n > 0)
            return m_fallback2D->source()->simTimeAt(n - 1);
    }
    return {};
}

QDateTime AnimationController::currentDateTime() const
{
    if (primaryDrives())
        return m_primaryLayer->currentDateTime();
    if (m_fallback2D && m_fallback2D->source())
        return m_fallback2D->source()->simTimeAt(m_fallback2D->currentTimeIndex());
    return {};
}

void AnimationController::setWindowMs(qint64 ms)
{
    if (ms < 0)
        ms = 0;
    if (ms == m_windowMs)
        return;
    m_windowMs = ms;
    emit windowChanged(m_windowMs);
}

// ---------------------------------------------------------------------------
// Secondary layers
// ---------------------------------------------------------------------------

void AnimationController::addSecondaryLayer(SWMMResultsLayer *layer)
{
    if (!layer || m_secondaryLayers.contains(layer))
        return;
    m_secondaryLayers.append(layer);
}

void AnimationController::removeSecondaryLayer(SWMMResultsLayer *layer)
{
    m_secondaryLayers.removeAll(layer);
}

void AnimationController::clearSecondaryLayers()
{
    m_secondaryLayers.clear();
}

QList<SWMMResultsLayer *> AnimationController::allLayers() const
{
    QList<SWMMResultsLayer *> result;
    if (m_primaryLayer)
        result.append(m_primaryLayer);
    for (auto &ptr : m_secondaryLayers)
        if (ptr)
            result.append(ptr);
    return result;
}

// ---------------------------------------------------------------------------
// Speed
// ---------------------------------------------------------------------------

void AnimationController::setSpeed(double speed)
{
    if (qFuzzyCompare(m_speed, speed))
        return;

    m_speed = speed;
    if (m_playing)
        updateTimerInterval();
}

void AnimationController::updateTimerInterval()
{
    // Slice Z.13-controller — when the active driver's TemporalSpec is
    // enabled, the spec's `frameRateFps` overrides the global step-rate
    // calculation so the user gets the playback speed they set in the
    // Temporal tab. The global `m_speed` multiplier still composes on
    // top so the toolbar's 0.5×/2× buttons keep working.
    //
    // Active driver: 1D primary if set, else the 2D fallback (Slice
    // Z.13-controller-2d-fallback — when no 1D primary is present, the
    // 2D layer drives playback so its TemporalSpec should govern). Falls
    // back to the legacy formula (kDefaultStepMs / speed) when no spec
    // is enabled, preserving every existing project's animation
    // behavior unchanged.
    int ms = static_cast<int>(kDefaultStepMs / m_speed);
    const OpenSWMM::Render::TemporalSpec *activeSpec = nullptr;
    if (primaryDrives())
        activeSpec = &m_primaryLayer->temporalSpec();
    else if (m_fallback2D)
        activeSpec = &m_fallback2D->temporalSpec();
    if (activeSpec && activeSpec->enabled && activeSpec->frameRateFps > 0.0) {
        const double effectiveFps = activeSpec->frameRateFps * m_speed;
        ms = static_cast<int>(1000.0 / qMax(0.1, effectiveFps));
    }
    // When the requested interval falls below the floor, keep the timer at the
    // floor and advance several frames per tick so the effective playback rate
    // still scales with speed (otherwise 8× and 4× both clamp to ~20 Hz).
    m_stepsPerTick =
        (ms >= kMinIntervalMs || ms <= 0) ? 1 : qMax(1, (kMinIntervalMs + ms / 2) / ms);
    m_timer->setInterval(qMax(kMinIntervalMs, ms));
}

// ---------------------------------------------------------------------------
// Playback control slots
// ---------------------------------------------------------------------------

void AnimationController::setLiveHeld(bool held)
{
    if (m_liveHeld == held)
        return;
    m_liveHeld = held;
    emit liveHeldChanged(held);
}

void AnimationController::setLiveRenderingEnabled(bool enabled)
{
    setLiveHeld(false); // Any Live rendering choice ends a timeline drag's hold.
    if (m_liveRendering == enabled)
        return;
    m_liveRendering = enabled;
    if (m_fallback2D) {
        // Off also closes the layer's own gate: no live refits, streaks or regional surfaces.
        // The controller still owns the clock, so the layer never follows on its own.
        m_fallback2D->setLiveRenderEnabled(enabled);
        m_fallback2D->setFollowLive(false);
    }
    if (enabled) {
        m_timer->stop();
        m_playing = false;
        m_stopped = true;
        emit playStateChanged(false);
    }
    emit liveRenderingChanged(enabled);
    if (enabled)
        followLatestLiveFrame();
}

void AnimationController::followLatestLiveFrame()
{
    if (m_liveRendering && !m_liveHeld && driverIsLive() && driverTotalSteps() > 0)
        driverSetStep(driverTotalSteps() - 1);
}

void AnimationController::syncFallbackToPrimary()
{
    if (primaryDrives() && m_fallback2D) {
        m_fallback2D->setCurrentSimTimeAsOf(m_primaryLayer->currentDateTime());
        m_fallback2D->setFollowLive(false);
    }
}

void AnimationController::play()
{
    if (!hasDriver() || driverTotalSteps() <= 0)
        return;

    if (m_playing)
        return;

    // Play during a live run follows it again, as after a timeline drag held the map.
    if (m_liveRendering && driverIsLive()) {
        setLiveHeld(false);
        followLatestLiveFrame();
        return;
    }

    setLiveRenderingEnabled(false);

    // Parked at the end: rewind so Play restarts the animation. Not while
    // live — there the tail is a "waiting for the next frame" position, so
    // Play should resume following the stream, not jump back to the start.
    if (driverCurrentStep() >= driverTotalSteps() - 1 && !driverIsLive())
        driverSetStep(0);

    // Slice Z.13-controller — reset direction at the start of every
    // play so pingPong always begins forward. Otherwise a previous
    // ping-pong cycle could have left m_direction at -1 and the user
    // would press Play and watch the layer rewind.
    m_direction = 1;
    m_stopped = false;
    m_playing = true;
    updateTimerInterval();
    m_timer->start();
    emit playStateChanged(true);
}

void AnimationController::pause()
{
    const bool active = m_playing || m_liveRendering;
    setLiveRenderingEnabled(false);
    if (!active)
        return;

    m_stopped = false;
    m_playing = false;
    m_timer->stop();
    emit playStateChanged(false);
}

void AnimationController::stop()
{
    setLiveRenderingEnabled(false);
    m_stopped = true;
    m_playing = false;
    m_timer->stop();
    emit playStateChanged(false); // Clear transport toggles before requesting frame zero.
    driverSetStep(0);
    if (m_fallback2D) {
        m_fallback2D->setFollowLive(false);
        m_fallback2D->setCurrentTimeIndex(0);
    }
    // A 2D fit can complete asynchronously; acknowledge the transport request
    // immediately so the slider does not appear stuck while frame zero loads.
    emit currentPeriodChanged(0);
    if (const auto start = driverStartTime(); start.isValid())
        emit currentTimeChanged(start);
}

void AnimationController::stepForward()
{
    setLiveRenderingEnabled(false);
    // Slice Z.13-controller-range — single path through the driver
    // abstractions so the temporal-spec clamp applies uniformly to both
    // 1D primary and 2D fallback drivers. The layer's own
    // stepForward(loop=false) ignores the spec; doing the math here
    // honors startTime/endTime.
    int rMin = 0, rMax = 0;
    effectiveStepRange(rMin, rMax);
    if (rMax < rMin)
        return;
    driverSetStep(std::min(driverCurrentStep() + 1, rMax));
}

void AnimationController::stepBackward()
{
    setLiveRenderingEnabled(false);
    int rMin = 0, rMax = 0;
    effectiveStepRange(rMin, rMax);
    if (rMax < rMin)
        return;
    driverSetStep(std::max(driverCurrentStep() - 1, rMin));
}

void AnimationController::seekToFirst()
{
    setLiveRenderingEnabled(false);
    int rMin = 0, rMax = 0;
    effectiveStepRange(rMin, rMax);
    driverSetStep(rMin);
}

void AnimationController::seekToLast()
{
    setLiveRenderingEnabled(false);
    int rMin = 0, rMax = 0;
    effectiveStepRange(rMin, rMax);
    if (rMax >= rMin)
        driverSetStep(rMax);
}

void AnimationController::seekToPeriod(int period)
{
    setLiveRenderingEnabled(false);
    int rMin = 0, rMax = 0;
    effectiveStepRange(rMin, rMax);
    driverSetStep(std::clamp(period, rMin, rMax));
}

void AnimationController::seekToTime(const QDateTime &dt)
{
    if (!dt.isValid())
        return;
    setLiveRenderingEnabled(false);
    if (primaryDrives()) {
        seekToPeriod(m_primaryLayer->periodIndexForDateTime(dt));
    } else if (m_fallback2D) {
        m_fallback2D->setCurrentSimTime(dt); // nearest frame; re-emits via fallback slots
        m_fallback2D->setFollowLive(false);
    }
}

void AnimationController::beginScrub()
{
    // A live run keeps live rendering on, so results keep streaming during the drag.
    if (m_liveRendering && driverIsLive())
        setLiveHeld(true);
    else
        pause();
}

void AnimationController::scrubToTime(const QDateTime &dt)
{
    if (!dt.isValid())
        return;
    if (!m_liveRendering || !driverIsLive()) {
        pause();
        seekToTime(dt);
        return;
    }
    if (primaryDrives()) {
        int rMin = 0, rMax = 0;
        effectiveStepRange(rMin, rMax);
        driverSetStep(std::clamp(m_primaryLayer->periodIndexForDateTime(dt), rMin, rMax));
    } else if (m_fallback2D) {
        m_fallback2D->setCurrentSimTime(dt); // nearest frame; re-emits via fallback slots
        m_fallback2D->setFollowLive(false);
    }
    // Landing on the newest frame follows live again.
    setLiveHeld(driverCurrentStep() < driverTotalSteps() - 1);
}

void AnimationController::effectiveStepRange(int &outMin, int &outMax) const
{
    const int total = driverTotalSteps();
    outMin = 0;
    outMax = total > 0 ? total - 1 : 0;

    // Only the 1D primary exposes a datetime → index converter. For the
    // 2D fallback, range clamping by datetime is the named
    // Z.13-controller-2d-range follow-up; for now the 2D path uses the
    // full [0, total-1] interval.
    if (!primaryDrives())
        return;
    const auto &spec = m_primaryLayer->temporalSpec();
    if (!spec.enabled)
        return;

    if (spec.startTime.isValid()) {
        const int idx = m_primaryLayer->periodIndexForDateTime(spec.startTime);
        outMin = std::clamp(idx, 0, outMax);
    }
    if (spec.endTime.isValid()) {
        const int idx = m_primaryLayer->periodIndexForDateTime(spec.endTime);
        outMax = std::clamp(idx, outMin, outMax);
    }
}

// ---------------------------------------------------------------------------
// Private slots
// ---------------------------------------------------------------------------

void AnimationController::onTimerTick()
{
    if (!hasDriver()) {
        pause();
        return;
    }

    const int total = driverTotalSteps();
    if (total <= 0) {
        pause();
        return;
    }

    // Slice Z.13-controller — end-of-range behavior comes from the
    // toolbar Cycle checkbox (m_loop, default on) OR the primary's
    // TemporalSpec when enabled. Three behaviors:
    //   - m_loop=false AND (spec disabled OR loop=false, pingPong=false):
    //     pause on reaching the end. Preserves the legacy UX.
    //   - loop: wrap to rangeMin and keep playing.
    //   - pingPong=true (implies loop=true per the spec doc): reverse
    //     direction and step backwards until hitting rangeMin, then
    //     reverse again. Forward-and-back forever.
    bool loop = m_loop;
    bool pingPong = false;
    if (primaryDrives()) {
        const auto &spec = m_primaryLayer->temporalSpec();
        if (spec.enabled) {
            loop = loop || spec.loop || spec.pingPong;
            pingPong = spec.pingPong;
        }
    } else if (m_fallback2D) {
        // Slice Z.13-controller-2d-fallback — 2D layer's spec drives end-of-
        // range behavior when no 1D primary is set. The frame-rate path is
        // handled in updateTimerInterval below.
        const auto &spec = m_fallback2D->temporalSpec();
        if (spec.enabled) {
            loop = loop || spec.loop || spec.pingPong;
            pingPong = spec.pingPong;
        }
    }

    // Slice Z.13-controller-range — use the effective range, not the
    // raw [0, total) bounds, so the end-of-range logic respects
    // startTime / endTime when set.
    int rMin = 0, rMax = total - 1;
    effectiveStepRange(rMin, rMax);

    const int cur = driverCurrentStep();
    int next = cur + m_direction * m_stepsPerTick;

    if (pingPong) {
        if (next > rMax) {
            m_direction = -1;
            next = qMax(rMin, cur - 1);
        } else if (next < rMin) {
            m_direction = 1;
            next = qMin(rMax, cur + 1);
        }
        driverSetStep(next);
        return;
    }

    if (next > rMax) {
        if (loop) {
            driverSetStep(rMin);
        } else if (driverIsLive()) {
            // Live rendering, Cycle off — frames are still streaming in, so
            // reaching the end just means we caught up with the writer, not
            // that playback is over. Park on the newest available frame and
            // leave the timer running: the next tick picks up automatically
            // once the range grows. Applies to both the 1D live tail and a
            // live 2D mesh source (driverIsLive covers both). When the run
            // ends the driver stops reporting live and the pause below takes
            // over on the following tick.
            if (cur != rMax)
                driverSetStep(rMax);
        } else {
            pause();
        }
        return;
    }
    if (next < rMin) {
        // Shouldn't happen in forward-only playback but guard anyway.
        driverSetStep(rMin);
        return;
    }

    driverSetStep(next);
}

void AnimationController::onPrimaryPeriodChanged(int step)
{
    if (!primaryDrives())
        return;
    // Slice S2.5a — give the primary layer a chance to invalidate its
    // dynamic sublayers BEFORE we fan out the public signal. Consumers
    // that observe currentPeriodChanged (renderers, comparison plot
    // dialog, status bar) then see a layer whose sublayer state is
    // already marked stale for the new period. Static sublayers stay
    // untouched — the perf-relevant cut from Decision 3.
    if (auto *host = dynamic_cast<OpenSWMM::Render::ISublayerHost *>(m_primaryLayer.data()))
        host->dispatchAnimationTick(step);

    // Slice §Y.1 — derive wall-clock time once, fan it out to secondaries +
    // the 2D fallback, and emit currentTimeChanged ourselves. Previously
    // currentTimeChanged was emitted by onPrimaryTimeChanged via a separate
    // signal bridge (currentDateTimeChanged), which meant one timestep
    // produced two independent cascades from the layer into the controller.
    QDateTime now;
    if (m_primaryLayer) {
        now = m_primaryLayer->currentDateTime();
        if (now.isValid()) {
            // Causal "as-of" sync: each non-driver output shows its latest
            // frame at or before the cursor, so a coarser-stepped output never
            // jumps ahead of the primary clock.
            for (auto &sec : m_secondaryLayers) {
                if (sec && sec.data() != m_primaryLayer.data())
                    sec->setCurrentTimeStep(sec->periodIndexForDateTimeAsOf(now));
            }
            syncFallbackToPrimary();
        }
    }

    emit currentPeriodChanged(step);
    if (now.isValid())
        emit currentTimeChanged(now);
}

void AnimationController::onPrimaryTotalStepsChanged(int /*total*/)
{
    emit totalPeriodsChanged(driverTotalSteps());
    followLatestLiveFrame();
}

// ---------------------------------------------------------------------------
// 2D fallback re-emit slots — only emit when no 1D primary is driving so we
// don't fire duplicate signals on mixed-mode runs (1D + 2D both open).
// ---------------------------------------------------------------------------

void AnimationController::onFallback2DPeriodChanged(int step)
{
    if (primaryDrives())
        return;

    // Slice S2.5a — same dispatch pattern as the 1D primary path. The
    // dynamic_cast is a no-op today because SWMM2DResultsLayer does NOT
    // yet inherit ISublayerHost (that's Slice S5). Wired here in advance
    // so when S5 lands, no AnimationController change is needed —
    // adoption alone activates the dispatch path.
    if (auto *host = dynamic_cast<OpenSWMM::Render::ISublayerHost *>(m_fallback2D.data()))
        host->dispatchAnimationTick(step);

    emit currentPeriodChanged(step);
}

void AnimationController::onFallback2DTimeChanged(const QDateTime &dt)
{
    if (primaryDrives())
        return;
    emit currentTimeChanged(dt);
}

void AnimationController::onFallback2DRangeChanged(int lo, int hi)
{
    if (primaryDrives()) {
        // The 2D packet may arrive after the corresponding 1D progress tick.
        syncFallbackToPrimary();
        return;
    }
    (void)lo;                         // range always starts at 0
    emit totalPeriodsChanged(hi + 1); // total = (hi - lo + 1) with lo == 0
    followLatestLiveFrame();
}
