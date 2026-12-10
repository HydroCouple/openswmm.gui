// GPL-3.0-or-later

/**
 * @file      particletracereport.h
 * @brief     A particle trace's report (PARTICLE_TRACER_PLAN phase 8): its mass balance over the
 *            run, what each release source placed and the arrivals at each target, read from the
 *            sidecar alone. ParticleTraceReportDialog shows it.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#pragma once
#include "output/particletracerun.h"
#include <QString>
#include <vector>

namespace openswmmvis::particles
{

class ParticleTraceReader;

struct ParticleTraceReport {
    ReleaseSchedule schedule;
    TracerSettings settings;
    QString resultsPath;
    /** Output frame times, days since 1899-12-30, and the balance at each. */
    std::vector<double> timesDays;
    std::vector<TracerBalance> balance;

    struct Source {
        int sourceId = 0;
        ReleaseSource::Kind kind = ReleaseSource::Kind::Point;
        int particles = -1; ///< -1: not stored (a trace written before the totals)
        double mass = 0;
    };
    std::vector<Source> sources; ///< by source id

    struct Arrival {
        QString name;
        int cells = 0;
        int particles = 0; ///< particles that reached the target
        double share = 0;  ///< of the particles released
        double mass = -1;  ///< their mass on arriving; -1: not stored
        double firstHours = 0, medianHours = 0, meanHours = 0, lastHours = 0; ///< travel times
    };
    std::vector<Arrival> arrivals;

    int releasedParticles = 0; ///< placed over the run (the schedule's count when not stored)
    int unplaced = -1;         ///< -1: not stored
    int heldWarnings = -1;     ///< -1: not stored

    /** @return Released mass less every other term at output frame @p frame. */
    double closure(int frame) const;
};

/** @brief Build the report of the trace @p reader has open. False with @p error when the file
 *  lacks its balance or its arrivals. */
bool buildParticleTraceReport(const ParticleTraceReader &reader, ParticleTraceReport &out,
                              QString *error = nullptr);

} // namespace openswmmvis::particles
