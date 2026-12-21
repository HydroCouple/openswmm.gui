// GPL-3.0-or-later

/**
 * @file      particletracerun.h
 * @brief     What a particle tracer run is made of: release geometry and
 *            schedule, arrival targets, settings, particle states, balance
 *            terms and the run summary, with their JSON forms.
 *
 * The run itself is the engine's particle tracking post-processor
 * (openswmm_particle_tracking.h); particletracejob.cpp drives it.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#pragma once
#include "output/particletracesolver.h"
#include <QJsonObject>
#include <QPointF>
#include <QString>
#include <QVector>
#include <array>
#include <map>
#include <vector>

namespace openswmmvis::particles
{

enum class ReleaseMode : quint8 { Pulse, Constant };

/** @brief One release geometry element. Lines are discretized into segments by the caller; a
 * point is itself. Cell and Polygon are user geometry that the engine expands into triangle
 * sources over the mesh before the run. */
struct ReleaseSource {
    enum class Kind : quint8 { Point, Segment, Triangle, Cell, Polygon };
    Kind kind = Kind::Point;
    std::array<QPointF, 3> points{}; ///< Point, Segment, Triangle: 1, 2 or 3 used
    int cell = -1;                   ///< Cell: file cell index
    QVector<QPointF> ring;           ///< Polygon: exterior ring, closed implicitly
    int sourceId = 0;                ///< user-visible geometry id, stored on each particle
    double weight = 0;               ///< share of budget and mass; 0 = measure (1, length, area)
};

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

struct TracerRunResult {
    TracerBalance balance{};                             ///< at the last output frame
    std::map<std::pair<int, int>, double> boundaryExits; ///< (triangle, edge) -> mass
    std::map<int, double> couplingExits;                 ///< cell -> mass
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

} // namespace openswmmvis::particles
