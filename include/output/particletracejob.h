// GPL-3.0-or-later

/**
 * @file      particletracejob.h
 * @brief     One particle tracer job: read a saved 2D results file, run the
 *            tracer, write the sidecar file. Self-contained, so it can run on
 *            a worker thread (QtConcurrent::run) or directly in a test.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#pragma once
#include "output/particletracefile.h"
#include <atomic>
#include <functional>

namespace openswmmvis::particles
{

struct ParticleTraceRequest {
    QString resultsPath; ///< the saved 2D results .h5
    QString outputPath;  ///< sidecar path; empty = defaultParticleTracePath(resultsPath)
    TracerSettings settings;
    ReleaseSchedule schedule;
    std::vector<ReleaseSource> sources;
    std::vector<ArrivalTarget> targets;
};

struct ParticleTraceReply {
    QString outputPath, error;
    bool cancelled = false;
    TracerRunResult result;
    TraceFileHeader header;
};

/** @brief First unused `<results stem>.ptrace-<n>.h5` beside the results file. */
QString defaultParticleTracePath(const QString &resultsPath);

using ParticleTraceProgress = std::function<void(double fraction, const QString &stage)>;

/** @brief Run the job. The job owns its own results reader (one HDF5 call at a time under the
 * shared lock), refuses a file without `Mesh2_edge_flux`, and leaves no file behind on error
 * or cancellation. */
ParticleTraceReply runParticleTrace(const ParticleTraceRequest &request,
                                    const std::atomic_bool &cancel,
                                    const ParticleTraceProgress &progress = {});

} // namespace openswmmvis::particles
