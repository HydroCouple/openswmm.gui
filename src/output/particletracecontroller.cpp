// SPDX-License-Identifier: GPL-3.0-or-later
#include "output/particletracecontroller.h"
#include "layers/swmm2dresultslayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/spatialreferencesystem.h"
#include "swmmvisprojectwindow.h"
#include <QFileInfo>
#include <QtConcurrent/QtConcurrent>

namespace openswmmvis::particles
{

ParticleTraceController::ParticleTraceController(SWMMVisProjectWindow *project)
    : QObject(project), m_project(project)
{
    setObjectName(QStringLiteral("particleTraceController"));
    connect(&m_watcher, &QFutureWatcher<ParticleTraceReply>::finished, this,
            &ParticleTraceController::onWorkerFinished);
}

ParticleTraceController::~ParticleTraceController()
{
    cancel();
    m_watcher.waitForFinished();
}

ParticleTraceController *ParticleTraceController::forProject(SWMMVisProjectWindow *project,
                                                             bool create)
{
    if (!project)
        return nullptr;
    auto *c = project->findChild<ParticleTraceController *>(
        QStringLiteral("particleTraceController"), Qt::FindDirectChildrenOnly);
    return c || !create ? c : new ParticleTraceController(project);
}

bool ParticleTraceController::start(const ParticleTraceRequest &request,
                                    ::SWMM2DResultsLayer *results, QString *error)
{
    const auto fail = [&](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    if (busy())
        return fail(tr("A particle trace is already running in this project."));
    if (request.resultsPath.isEmpty())
        return fail(tr("Choose the 2D results to trace particles in."));
    if (request.sources.empty())
        return fail(tr("Add at least one release geometry."));
    m_results = results;
    m_cancel = std::make_shared<std::atomic_bool>(false);
    const auto cancel = m_cancel;
    QPointer<ParticleTraceController> guard(this);
    const QString title = tr("Particle trace: %1").arg(QFileInfo(request.resultsPath).fileName());
    emit started(title);
    emit busyChanged(true);
    m_watcher.setFuture(QtConcurrent::run([request, cancel, guard] {
        // Worker thread. The relay keeps the GUI quiet: one queued call per percent or stage.
        struct Relay {
            int percent = -1;
            QString stage;
        } last;
        const auto report = [&](double fraction, const QString &stage) {
            const int percent = int(fraction * 100);
            if (percent == last.percent && stage == last.stage)
                return;
            last.percent = percent;
            last.stage = stage;
            ParticleTraceController *controller = guard.data();
            if (!controller)
                return;
            QMetaObject::invokeMethod(
                controller,
                [guard, fraction, stage] {
                    if (guard)
                        emit guard->progress(fraction, stage);
                },
                Qt::QueuedConnection);
        };
        return runParticleTrace(request, *cancel, report);
    }));
    return true;
}

void ParticleTraceController::cancel()
{
    if (m_cancel)
        m_cancel->store(true);
}

void ParticleTraceController::onWorkerFinished()
{
    const ParticleTraceReply reply = m_watcher.result();
    ParticleTraceLayer *layer = nullptr;
    if (reply.cancelled) {
        emit message(tr("Particle trace cancelled."), OpenSWMMVisLogMessage::Information);
    } else if (!reply.error.isEmpty()) {
        emit message(tr("Particle trace failed: %1").arg(reply.error),
                     OpenSWMMVisLogMessage::Error);
    } else if (!m_project || !m_project->canvas()) {
        emit message(
            tr("Particle trace written to %1, but its project is closed.").arg(reply.outputPath),
            OpenSWMMVisLogMessage::Warning);
    } else {
        layer = new ParticleTraceLayer(reply.outputPath);
        if (!layer->isOpen()) {
            emit message(tr("Particle trace written to %1 but it cannot be opened: %2")
                             .arg(reply.outputPath, layer->error()),
                         OpenSWMMVisLogMessage::Error);
            delete layer;
            layer = nullptr;
        } else {
            // The layer's coordinates are the results layer's (scaled by its unit factor), so
            // it takes that CRS; a results layer without one leaves the model's.
            const SpatialReferenceSystem *srs = m_results && m_results->srs() ? m_results->srs()
                                                : m_project->modelLayer()
                                                    ? m_project->modelLayer()->srs()
                                                    : nullptr;
            if (srs)
                layer->setSRS(new SpatialReferenceSystem(*srs, layer), true);
            m_project->canvas()->addLayer(layer, false); // the window binds it to its results
            const auto &b = reply.result.balance;
            emit message(tr("%1: %2 particles released; mass still moving %3, stranded %4, left "
                            "through the boundary %5, into the 1D network %6, decayed %7, "
                            "expired %8 (of %9).")
                             .arg(layer->name())
                             .arg(reply.header.schedule.value("particle_count").toInt())
                             .arg(b[ActiveMass], 0, 'g', 4)
                             .arg(b[StrandedMass], 0, 'g', 4)
                             .arg(b[ExitedBoundaryMass], 0, 'g', 4)
                             .arg(b[Exited1DMass], 0, 'g', 4)
                             .arg(b[DecayedMass], 0, 'g', 4)
                             .arg(b[ExpiredMass], 0, 'g', 4)
                             .arg(b[Released], 0, 'g', 4),
                         OpenSWMMVisLogMessage::Information);
            if (reply.result.unplaced > 0)
                emit message(tr("%1: %n particle(s) started outside the mesh and were dropped.",
                                nullptr, reply.result.unplaced)
                                 .arg(layer->name()),
                             OpenSWMMVisLogMessage::Warning);
        }
    }
    m_lastLayer = layer;
    emit finished(layer, reply.cancelled);
    emit busyChanged(false);
}

} // namespace openswmmvis::particles
