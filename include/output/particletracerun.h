// GPL-3.0-or-later

/**
 * @file      particletracerun.h
 * @brief     A particle tracer run: release schedule, particle population,
 *            fate (stranding, decay, exits, expiry), tallies, concentration
 *            binning and arrival statistics over a sequence of saved frames.
 *
 * The run is headless. Frames arrive through a provider callback and output
 * frames leave through a sink, so the same class serves the sidecar writer,
 * the GUI job and the unit tests (which feed analytic frames).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#pragma once
#include "output/particletracesolver.h"
#include <QJsonObject>
#include <QVector>
#include <atomic>
#include <functional>
#include <map>

namespace openswmmvis::particles
{

enum class ReleaseMode : quint8 { Pulse, Constant };

/** @brief One release geometry element. Lines are discretized into segments by the caller; a
 * point is itself. Cell and Polygon are user geometry that expandReleaseSources() turns into
 * Triangle sources over the mesh before the run; the solver never sees them. */
struct ReleaseSource {
    enum class Kind : quint8 { Point, Segment, Triangle, Cell, Polygon };
    Kind kind = Kind::Point;
    std::array<QPointF, 3> points{}; ///< Point, Segment, Triangle: 1, 2 or 3 used
    int cell = -1;                   ///< Cell: file cell index
    QVector<QPointF> ring;           ///< Polygon: exterior ring, closed implicitly
    int sourceId = 0;                ///< user-visible geometry id, stored on each particle
    double weight = 0;               ///< share of budget and mass; 0 = measure() (1, length, area)
    double measure() const;          ///< 1, length or area; 0 for Cell and Polygon
    double effectiveWeight() const { return weight > 0 ? weight : measure(); }
    QPointF sample(double u, double v) const;
};

/*! Replace every Cell source by Triangle sources over the cell's display triangles and every
 *  Polygon source by Triangle sources over the display triangles whose centroid lies inside the
 *  ring; the other kinds pass through. The children keep the parent's id and split a positive
 *  parent weight by area (a zero weight stays zero, so the children weigh their areas). False
 *  with \p error when a cell is out of range or a polygon covers no triangle centroid. */
bool expandReleaseSources(const std::vector<ReleaseSource> &sources, const TracerMesh &mesh,
                          std::vector<ReleaseSource> &expanded, QString *error = nullptr);

struct ReleaseSchedule {
    ReleaseMode mode = ReleaseMode::Pulse;
    double start = 0;    ///< s since the results start
    double duration = 0; ///< s; Pulse: 0 = instantaneous; Constant: release length
    double mass = 1;     ///< Pulse: total mass
    double rate = 0;     ///< Constant: mass per second, total = rate * duration
    int particleCount = 1000;
    double totalMass() const { return mode == ReleaseMode::Pulse ? mass : rate * duration; }
    /** @brief Release time of particle k: start + duration (k + 1/2) / N. */
    double releaseTime(int k) const
    {
        return start + (duration > 0 ? duration * (k + .5) / particleCount : 0.);
    }
};

struct ArrivalTarget {
    QString name;
    std::vector<int> cells;
};

struct TracerSettings {
    double dryDepth = .001;
    DispersionModel dispersion;
    TracerStepLimits limits;
    double decayRate = 0; ///< 1/s, first order
    bool decayWhileStranded = true;
    double maxLife = 0;   ///< s, 0 = unlimited
    double maxStep = 0;   ///< s, cap on the step between field rebuilds; 0 = the frame interval
    int outputStride = 1; ///< emit an output frame every n result frames
    quint64 seed = 1;
};

enum class ParticleState : quint8 {
    Pending, ///< release time not reached
    Active,
    Stranded,       ///< cell dry; position held until it rewets
    ExitedBoundary, ///< left through an outflow boundary edge
    Exited1D,       ///< removed into the coupled 1D network
    Expired,        ///< reached the maximum life
    Unplaced,       ///< release point outside the mesh; never released
};

struct TracerParticle {
    quint32 id = 0;
    quint16 source = 0;
    ParticleState state = ParticleState::Pending;
    QPointF position;
    int triangle = -1;
    double releaseTime = 0, age = 0, mass = 0;
    float speed = 0, depth = 0; ///< at the last output time
    quint64 draws = 0;          ///< random stream counter
};

enum BalanceTerm {
    Released,
    ActiveMass,
    StrandedMass,
    ExitedBoundaryMass,
    Exited1DMass,
    DecayedMass,
    ExpiredMass,
    BalanceTermCount
};
extern const char *const kBalanceTermNames[BalanceTermCount];
using TracerBalance = std::array<double, BalanceTermCount>;

struct TracerOutputFrame {
    double time = 0;                                        ///< s since the results start
    int resultFrame = -1;                                   ///< index into the frame times
    const std::vector<TracerParticle> *particles = nullptr; ///< every particle; filter by state
    std::vector<float> concentration; ///< [cellCount], mass per m3 of water; 0 in dry cells
    TracerBalance balance{};
};

struct TracerRunResult {
    TracerBalance balance{};
    std::map<std::pair<int, int>, double> boundaryExits; ///< (triangle, edge) -> mass
    std::map<int, double> couplingExits;                 ///< cell -> mass
    std::vector<std::vector<float>> firstArrival;        ///< [target][particle], NaN = never
    std::vector<std::vector<float>> arrivalMass; ///< [target][particle] mass then, NaN = never
    std::map<int, std::pair<int, double>> released;      ///< source id -> particles and mass placed
    int unplaced = 0, heldWarnings = 0, outputFrames = 0;
    bool cancelled = false;
    QString error;
};

// JSON forms, used by the sidecar header and the project file. Unknown keys are
// ignored and missing keys keep the defaults.
QJsonObject toJson(const DispersionModel &model);
DispersionModel dispersionFromJson(const QJsonObject &json);
QJsonObject toJson(const TracerSettings &settings);
TracerSettings settingsFromJson(const QJsonObject &json);
QJsonObject toJson(const ReleaseSchedule &schedule);
ReleaseSchedule scheduleFromJson(const QJsonObject &json);
QJsonObject toJson(const ReleaseSource &source);
ReleaseSource sourceFromJson(const QJsonObject &json);
QJsonObject toJson(const ArrivalTarget &target);
ArrivalTarget targetFromJson(const QJsonObject &json);

class TracerRun
{
public:
    using FrameProvider = std::function<bool(int index, TracerFrame &frame)>;
    using OutputSink = std::function<void(const TracerOutputFrame &)>;
    using Progress = std::function<void(double fraction)>;

    /** @param frameTimes Seconds since the results start, strictly increasing, at least two. */
    TracerRun(const TracerMesh &mesh, std::vector<double> frameTimes, TracerSettings settings,
              ReleaseSchedule schedule, std::vector<ReleaseSource> sources,
              std::vector<ArrivalTarget> targets = {});

    /** @brief Step from the first frame to the last. Emits an output frame at the first frame
     * and after every outputStride-th frame. Returns early with cancelled set when @p cancel
     * becomes true. Transport runs in parallel over particles; every random draw is keyed by
     * particle, so the result does not depend on the thread count. */
    TracerRunResult run(const FrameProvider &frames, const OutputSink &sink,
                        const std::atomic_bool &cancel, const Progress &progress = {});

    const std::vector<TracerParticle> &particles() const { return particles_; }
    const std::vector<ArrivalTarget> &targets() const { return targets_; }

private:
    const TracerMesh &mesh_;
    std::vector<double> times_;
    TracerSettings settings_;
    ReleaseSchedule schedule_;
    std::vector<ReleaseSource> sources_;
    std::vector<ArrivalTarget> targets_;
    std::vector<TracerParticle> particles_;
};

} // namespace openswmmvis::particles
