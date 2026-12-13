// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/openswmmvislogmessage.h"
#include "layers/particletracelayer.h"
#include "output/particletracejob.h"
#include <QFutureWatcher>
#include <QObject>
#include <QPointer>
#include <atomic>
#include <memory>

class SWMMVisProjectWindow;
class SWMM2DResultsLayer;

namespace openswmmvis::particles
{

/*! \brief Runs one particle trace per project window on the worker pool and turns its sidecar
 *  into a ParticleTraceLayer on the canvas.
 *
 *  The GUI thread never blocks: progress and messages arrive as signals, which SWMMVis routes to
 *  the status-bar progress bar and the message log. One run at a time per project; cancel() stops
 *  the solver at its next step and deletes the partial sidecar.
 */
class ParticleTraceController : public QObject
{
    Q_OBJECT
public:
    explicit ParticleTraceController(SWMMVisProjectWindow *project);
    ~ParticleTraceController() override;

    /*! The project's controller (a direct child named particleTraceController), made on demand. */
    static ParticleTraceController *forProject(SWMMVisProjectWindow *project, bool create = true);

    [[nodiscard]] bool busy() const { return m_watcher.isRunning(); }

    /*! Start \p request. The finished layer follows \p results and copies its CRS. False with
     *  \p error when busy, without sources or without a results path. */
    bool start(const ParticleTraceRequest &request, ::SWMM2DResultsLayer *results,
               QString *error = nullptr);
    void cancel();

    /*! The layer the last successful run added; null before the first or after a failure. */
    [[nodiscard]] ParticleTraceLayer *lastLayer() const { return m_lastLayer; }

signals:
    void started(const QString &title);
    void progress(double fraction, const QString &stage);
    void message(const QString &text, OpenSWMMVisLogMessage::LogMessageType type);
    /*! \p layer is null when the run failed or was cancelled. */
    void finished(openswmmvis::particles::ParticleTraceLayer *layer, bool cancelled);
    void busyChanged(bool busy);

private:
    void onWorkerFinished();

    QPointer<SWMMVisProjectWindow> m_project;
    QPointer<::SWMM2DResultsLayer> m_results;
    QFutureWatcher<ParticleTraceReply> m_watcher;
    std::shared_ptr<std::atomic_bool> m_cancel;
    QPointer<ParticleTraceLayer> m_lastLayer;
};

} // namespace openswmmvis::particles
