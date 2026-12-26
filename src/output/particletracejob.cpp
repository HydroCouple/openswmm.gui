// GPL-3.0-or-later

/**
 * @file      particletracejob.cpp
 * @brief     One particle tracer job: results file in, sidecar file out,
 *            through the engine's particle tracking API.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "output/particletracejob.h"
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_particle_tracking.h>
#include <QCoreApplication>
#include <QFile>

namespace openswmmvis::particles
{

namespace
{
QString tr(const char *text)
{
    return QCoreApplication::translate("ParticleTraceJob", text);
}

QString engineError()
{
    return QString::fromUtf8(swmm_ptrack_error());
}

struct Relay {
    const std::atomic_bool *cancel;
    const ParticleTraceProgress *progress;
};

/** @brief The engine's progress callback: forwards the stage, answers the cancel flag. */
int relay(double fraction, const char *stage, void *user)
{
    const auto *r = static_cast<const Relay *>(user);
    if (*r->progress)
        (*r->progress)(fraction, tr(stage));
    return r->cancel->load() ? 1 : 0;
}

struct TrackerHandle {
    SWMM_ParticleTracker tracker = nullptr;
    ~TrackerHandle() { swmm_ptrack_close(tracker); }
};
} // namespace

QString defaultParticleTracePath(const QString &resultsPath)
{
    const QByteArray encoded = QFile::encodeName(resultsPath);
    size_t required = 0;
    if (swmm_ptrack_default_path(encoded.constData(), nullptr, 0, &required) != SWMM_OK)
        return {};
    std::string buffer(required, '\0');
    if (swmm_ptrack_default_path(encoded.constData(), buffer.data(), required, &required) !=
        SWMM_OK)
        return {};
    return QFile::decodeName(QByteArray(buffer.c_str()));
}

ParticleTraceReply runParticleTrace(const ParticleTraceRequest &request,
                                    const std::atomic_bool &cancel,
                                    const ParticleTraceProgress &progress)
{
    ParticleTraceReply reply;
    reply.outputPath = request.outputPath.isEmpty() ? defaultParticleTracePath(request.resultsPath)
                                                    : request.outputPath;
    TrackerHandle handle;
    const QByteArray results = QFile::encodeName(request.resultsPath);
    if (swmm_ptrack_open(results.constData(), &handle.tracker) != SWMM_OK) {
        reply.error = tr("Could not open %1: %2").arg(request.resultsPath, engineError());
        return reply;
    }
    const SWMM_ParticleTracker tracker = handle.tracker;
    const auto failed = [&](int status) {
        if (status == SWMM_OK)
            return false;
        reply.error = engineError();
        return true;
    };
    const SWMM_ParticleSettings settings = toEngine(request.settings);
    const SWMM_ParticleSchedule schedule = toEngine(request.schedule);
    if (failed(swmm_ptrack_set_settings(tracker, &settings)) ||
        failed(swmm_ptrack_set_schedule(tracker, &schedule)))
        return reply;
    for (const ReleaseSource &source : request.sources) {
        std::vector<double> ring;
        const SWMM_ParticleSource c = toEngine(source, ring);
        if (failed(swmm_ptrack_add_source(tracker, &c, ring.empty() ? nullptr : ring.data(),
                                          int(ring.size() / 2))))
            return reply;
    }
    for (const ArrivalTarget &target : request.targets) {
        const QByteArray name = target.name.toUtf8();
        if (failed(swmm_ptrack_add_target(tracker, name.constData(), target.cells.data(),
                                          int(target.cells.size()))))
            return reply;
    }

    const Relay context{&cancel, &progress};
    const QByteArray output = QFile::encodeName(reply.outputPath);
    const int status = swmm_ptrack_run(tracker, output.constData(), &relay,
                                       const_cast<Relay *>(&context));
    if (status == SWMM_ERR_CANCELLED) {
        reply.cancelled = true;
        return reply;
    }
    if (failed(status))
        return reply;

    // The run summary, then the header as the file stores it.
    SWMM_ParticleRunInfo info{};
    if (failed(swmm_ptrack_get_run_info(tracker, &info)))
        return reply;
    TracerRunResult &result = reply.result;
    for (int term = 0; term < BalanceTermCount; ++term)
        result.balance[size_t(term)] = info.balance[term];
    result.unplaced = info.unplaced;
    result.heldWarnings = info.held_warnings;
    result.outputFrames = info.output_frames;
    {
        std::vector<int> triangle(size_t(info.boundary_exit_count)),
            edge(size_t(info.boundary_exit_count));
        std::vector<double> mass(size_t(info.boundary_exit_count));
        if (info.boundary_exit_count &&
            failed(swmm_ptrack_get_boundary_exits(tracker, triangle.data(), edge.data(),
                                                  mass.data(), info.boundary_exit_count)))
            return reply;
        for (size_t i = 0; i < mass.size(); ++i)
            result.boundaryExits[{triangle[i], edge[i]}] = mass[i];
    }
    {
        std::vector<int> cell(size_t(info.coupling_exit_count));
        std::vector<double> mass(size_t(info.coupling_exit_count));
        if (info.coupling_exit_count &&
            failed(swmm_ptrack_get_coupling_exits(tracker, cell.data(), mass.data(),
                                                  info.coupling_exit_count)))
            return reply;
        for (size_t i = 0; i < mass.size(); ++i)
            result.couplingExits[cell[i]] = mass[i];
    }
    {
        std::vector<int> id(size_t(info.released_count)), particles(size_t(info.released_count));
        std::vector<double> mass(size_t(info.released_count));
        if (info.released_count &&
            failed(swmm_ptrack_get_released(tracker, id.data(), particles.data(), mass.data(),
                                            info.released_count)))
            return reply;
        for (size_t i = 0; i < mass.size(); ++i)
            result.released[id[i]] = {particles[i], mass[i]};
    }
    ParticleTraceReader reader;
    if (!reader.open(reply.outputPath, &reply.error))
        return reply;
    reply.header = reader.header();
    return reply;
}

} // namespace openswmmvis::particles
