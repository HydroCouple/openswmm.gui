/**
 * @file extension.cpp
 * @brief Installed-SDK example calling the engine C API on a read lease and on a private engine.
 * @details One button reads node and link counts and the first node's invert elevation from the
 * live model through a read lease, writes a snapshot, and steps that snapshot to its end in a
 * private engine on an extension job.
 * openswmmvis_add_extension(... REQUIRES_ENGINE_ABI) links OpenSWMMVis::Engine, which binds to the
 * engine image the host already loaded; the SDK ships headers and a link stub, never an engine
 * library. The leased handle is used on the GUI thread while the lease lives. The private engine
 * belongs to one worker thread from creation to destruction and never meets the leased handle.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include <sdk/ExtensionHost.hpp>
#include <sdk/IEngineLease.hpp>
#include <sdk/IGuiExtension.hpp>
#include <sdk/IModelInstance.hpp>

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>

#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

#include <memory>
#include <stdexcept>
#include <string>

using namespace OpenSWMM::Sdk;

namespace
{

/** @brief Worker-owned outcome, read on the GUI thread after the job finishes. */
struct PrivateRun {
    int steps = 0; ///< Accepted engine steps.
};

/** @brief Keep the first failing engine code. */
void keepFirst(int &code, int next)
{
    if (code == SWMM_OK)
        code = next;
}

/** @brief Open, step to the end and close one input in an engine owned by the calling thread.
 * @param[in] job Job context, polled for cancellation between steps.
 * @param[in] input Snapshot input file.
 * @param[in] report Report file to write.
 * @param[in] output Binary output file to write.
 * @param[out] run Step count.
 * @throws std::runtime_error with the engine's message when any call fails. */
void runPrivateEngine(IJobContext &job, const QString &input, const QString &report,
                      const QString &output, PrivateRun &run)
{
    SWMM_Engine engine = swmm_engine_create();
    if (!engine)
        throw std::runtime_error("swmm_engine_create returned no engine.");
    int code = swmm_engine_open(engine, input.toUtf8().constData(), report.toUtf8().constData(),
                                output.toUtf8().constData(), nullptr);
    if (code == SWMM_OK)
        code = swmm_engine_initialize(engine);
    if (code == SWMM_OK)
        code = swmm_engine_start(engine, 1);
    double elapsed = 0.0;
    while (code == SWMM_OK && !job.isCancelled()) {
        code = swmm_engine_step(engine, &elapsed);
        if (code != SWMM_OK || elapsed <= 0.0)
            break;
        ++run.steps;
    }
    std::string message;
    if (code != SWMM_OK) {
        const char *text = swmm_get_last_error_msg(engine);
        message = text && *text ? text : swmm_error_message(code);
    }
    keepFirst(code, swmm_engine_end(engine));
    keepFirst(code, swmm_engine_report(engine));
    keepFirst(code, swmm_engine_close(engine));
    swmm_engine_destroy(engine);
    if (code != SWMM_OK)
        throw std::runtime_error(message.empty() ? swmm_error_message(code) : message);
}

} // namespace

/** @brief Dock with one command: lease read, snapshot, private run. */
class EngineExample final : public QObject, public IGuiExtension, public IDockPanelFactory
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OPENSWMM_GUI_EXTENSION_IID FILE "plugin.json")
    Q_INTERFACES(OpenSWMM::Sdk::IGuiExtension)
public:
    /** @brief Describe this example. @return Owning metadata matching plugin.json. */
    ExtensionInfo info() const override
    {
        return {"org.openswmm.engine-example",
                tr("Engine example"),
                tr("Engine C API through a read lease and a private engine"),
                "1.0.0",
                "OpenSWMM",
                {},
                "GPL-3.0-or-later",
                {"engine", "example"}};
    }
    /** @brief Register the dock.
     * @param[in] host Borrowed host, valid until shutdown.
     * @return True when the dock is registered. */
    bool initialize(ExtensionHost *host, QString *) override
    {
        mHost = host;
        setObjectName(info().id);
        return host->ui()->registerDockPanelFactory(this);
    }
    void shutdown() override { mHost = nullptr; }
    QStringList contributions() const override { return {"dock"}; }
    QString id() const override { return "engine"; }
    QString title() const override { return tr("Engine example"); }
    /** @brief Build the dock contents. @param[in] host Borrowed host. @return Owning widget. */
    QWidget *create(ExtensionHost *host) override
    {
        Q_UNUSED(host)
        auto *widget = new QWidget;
        auto *layout = new QVBoxLayout(widget);
        mStatus =
            new QLabel(tr("Open a model, then run its snapshot in a private engine."), widget);
        mStatus->setObjectName("ext." + info().id + ".engine-status");
        mStatus->setWordWrap(true);
        mStatus->setProperty("engineAbiTag", QString::fromUtf8(swmm_engine_abi_tag()));
        auto *run = new QPushButton(tr("Read model and run snapshot"), widget);
        run->setObjectName("ext." + info().id + ".engine-run");
        connect(run, &QPushButton::clicked, this, &EngineExample::readAndRun);
        layout->addWidget(mStatus);
        layout->addWidget(run);
        layout->addStretch();
        return widget;
    }

private:
    /** @brief Read counts through a lease, then step a snapshot of the model on a job. */
    void readAndRun()
    {
        auto *instance = mHost ? mHost->activeInstance() : nullptr;
        if (!instance || !mStatus) {
            show(tr("Open a model first."));
            return;
        }
        QString error;
        int nodes = 0, links = 0;
        double invert = 0.0;
        {
            auto lease = instance->acquireLease(LeaseKind::Read, &error);
            if (!lease) {
                show(error);
                return;
            }
            auto engine = static_cast<SWMM_Engine>(lease->engine());
            nodes = swmm_node_count(engine);
            links = swmm_link_count(engine);
            if (nodes > 0 && swmm_node_get_invert_elev(engine, 0, &invert) == SWMM_OK)
                mStatus->setProperty("leaseFirstNodeInvert", invert);
        }
        mStatus->setProperty("leaseNodes", nodes);
        mStatus->setProperty("leaseLinks", links);
        const QString input = instance->snapshot(&error);
        if (input.isEmpty()) {
            show(error);
            return;
        }
        const QFileInfo file(input);
        const QString stem = file.dir().filePath(file.completeBaseName() + ".engine-example");
        const QString report = stem + ".rpt", output = stem + ".out";
        mStatus->setProperty("privateState", "running");
        show(tr("%1 nodes and %2 links. Running %3 …").arg(nodes).arg(links).arg(file.fileName()));
        auto run = std::make_shared<PrivateRun>();
        const QPointer<QLabel> status(mStatus);
        mHost->runJob(
            tr("Run snapshot in a private engine"),
            [input, report, output, run](IJobContext &job) {
                runPrivateEngine(job, input, report, output, *run);
            },
            [this, status, run, output](bool ok, const QString &failure) {
                if (!status)
                    return;
                status->setProperty("privateSteps", run->steps);
                status->setProperty("privateOutput", output);
                status->setProperty("privateState", ok ? "finished" : "failed");
                show(ok ? tr("Private run finished after %1 steps: %2").arg(run->steps).arg(output)
                        : tr("Private run failed: %1").arg(failure));
            });
    }
    /** @brief Show a status line. @param[in] text Message. */
    void show(const QString &text)
    {
        if (mStatus)
            mStatus->setText(text);
    }

    ExtensionHost *mHost = nullptr;
    QPointer<QLabel> mStatus;
};

#include "extension.moc"
