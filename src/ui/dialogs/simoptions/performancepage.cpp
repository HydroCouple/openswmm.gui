/**
 * @file      performancepage.cpp
 * @brief     Simulation Options → System / Performance.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/simoptions/performancepage.h"

#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QVBoxLayout>

#include "core/preferencesmanager.h"
#include "ui/dialogs/simulationoptionsdialog.h"

namespace openswmmvis::ui
{

PerformancePage::PerformancePage(SimOptionsContext &ctx, QWidget *parent)
    : SimOptionsPage(ctx, parent)
{
    buildUi();
}

QString PerformancePage::title() const
{
    return tr("System / Performance");
}

void PerformancePage::setMinimumStepSetter(std::function<void(double)> setter)
{
    m_setMinimumStep = std::move(setter);
}

void PerformancePage::buildUi()
{
    auto *vlay = new QVBoxLayout(this);

    auto *threadsGroup = new QGroupBox(tr("Parallelization"), this);
    m_threadsGroup = threadsGroup;
    auto *threadsForm = new QFormLayout(threadsGroup);

    // Machine / OpenMP limits, queried once. The range stays 0–256 so the
    // user can deliberately oversubscribe; the suffix, tooltip and the
    // "Effective" label below show where the hardware limit is.
    swmm_get_thread_info(&m_threadInfo);

    m_threadsSpin = new QSpinBox(threadsGroup);
    m_threadsSpin->setRange(0, 256);
    m_threadsSpin->setSpecialValueText(tr("auto"));
    m_threadsSpin->setToolTip(tr("Number of OpenMP worker threads for the 1D and 2D solvers "
                                 "([OPTIONS] THREADS).\n"
                                 "0 = auto: the engine uses every logical processor the OpenMP "
                                 "runtime allows, then applies its own heuristics (model-size "
                                 "gates; on Apple Silicon the dynamic-wave team stays on the "
                                 "performance cores).\n"
                                 "N = exactly N threads. Values above the machine's logical "
                                 "processors are allowed but oversubscribe the CPU — the engine "
                                 "warns and the run is usually slower.\n\n%1")
                                  .arg(SimulationOptionsDialog::threadLimitsSummary(m_threadInfo)));
    tagOption(m_threadsSpin, "THREADS");
    threadsForm->addRow(tr("Wor&ker threads:"), m_threadsSpin);

    m_threadsEffective = new QLabel(threadsGroup);
    m_threadsEffective->setWordWrap(true);
    m_threadsEffective->setTextFormat(Qt::RichText);
    threadsForm->addRow(QString(), m_threadsEffective);
    connect(m_threadsSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            &PerformancePage::refreshThreadsEffectiveLabel);
    refreshThreadsEffectiveLabel();

    // ── Fast preset ────────────────────────────────────────────────────
    // One-click speed recipe for 1D/2D-coupled runs: use all worker threads
    // and floor the adaptive step so the coupling can't collapse it. On the
    // Bellinge benchmark this is ~2.6x faster with BETTER mass balance than the
    // as-shipped run.
    auto *fastBtn = new QPushButton(tr("Apply fast preset"), threadsGroup);
    fastBtn->setToolTip(tr("Sets THREADS = %1 (this machine's performance cores) and "
                           "MINIMUM_STEP = 1.0 s — the conservative fast\n"
                           "recipe for 1D/2D-coupled models (~2.6x faster, and mass balance as\n"
                           "good as or better than the default). For an ~4x quick-screening run\n"
                           "raise MINIMUM_STEP to 2.0 s, but note its continuity degrades.")
                            .arg(SimulationOptionsDialog::fastPresetThreads()));
    connect(fastBtn, &QPushButton::clicked, this, [this]() {
        int threads = 8;
        double minStep = 1.5;
        SimulationOptionsDialog::fastPresetValues(threads, minStep);
        if (m_threadsSpin)
            m_threadsSpin->setValue(threads);
        // MINIMUM_STEP lives on Routing & Hydraulics; the dialog supplies the
        // setter so this page never reaches across into another page's widget.
        if (m_setMinimumStep)
            m_setMinimumStep(minStep);
        QMessageBox::information(
            this, tr("Fast preset applied"),
            tr("THREADS set to %1 and MINIMUM_STEP to 1.0 s.\n\n"
               "This is the conservative fast recipe for 1D/2D-coupled runs "
               "(~2.6x faster, with mass balance as good as or better than the "
               "default). Click OK / Apply to commit.")
                .arg(threads));
    });
    threadsForm->addRow(QString(), fastBtn);

    auto *note =
        new QLabel(tr("<i>The IGNORE_* skip-process flags live on the Models / Processes tab.</i>"),
                   threadsGroup);
    note->setWordWrap(true);
    threadsForm->addRow(note);

    vlay->addWidget(threadsGroup);

    // Where each solver runs. The rows are added by the dialog from the pages
    // that own the options (hostBackendRow); the group stays hidden until one
    // is, so a build without those solvers shows nothing empty.
    m_backendsGroup = new QGroupBox(tr("Compute backends"), this);
    m_backendsGroup->setObjectName(QStringLiteral("computeBackendsGroup"));
    m_backendsForm = new QFormLayout(m_backendsGroup);
    auto *backendsNote = new QLabel(
        tr("<i>Saved with the model. A model that asks for a backend this machine does not have "
           "still runs: the engine uses the CPU solver and says so in the run log.</i>"),
        m_backendsGroup);
    backendsNote->setWordWrap(true);
    m_backendsForm->addRow(backendsNote);
    m_backendsGroup->setVisible(false);
    vlay->addWidget(m_backendsGroup);

    // Which GPU the CUDA, HIP and SYCL backends start on. A machine setting kept
    // in this computer's preferences, never in the model; read() fills the list
    // and shows the group only when a GPU backend sees a device.
    m_gpuDeviceGroup = new QGroupBox(tr("GPU device (this computer)"), this);
    m_gpuDeviceGroup->setObjectName(QStringLiteral("gpuDeviceGroup"));
    auto *gpuForm = new QFormLayout(m_gpuDeviceGroup);
    m_gpuDeviceCombo = new QComboBox(m_gpuDeviceGroup);
    m_gpuDeviceCombo->setObjectName(QStringLiteral("gpuDeviceCombo"));
    gpuForm->addRow(tr("Run on:"), m_gpuDeviceCombo);
    m_gpuDeviceNote = new QLabel(m_gpuDeviceGroup);
    m_gpuDeviceNote->setObjectName(QStringLiteral("gpuDeviceNote"));
    m_gpuDeviceNote->setWordWrap(true);
    gpuForm->addRow(m_gpuDeviceNote);
    m_gpuDeviceGroup->setVisible(false);
    vlay->addWidget(m_gpuDeviceGroup);
    connect(m_gpuDeviceCombo, &QComboBox::currentIndexChanged, this,
            &PerformancePage::refreshGpuDeviceNote);

    vlay->addStretch();
}

void PerformancePage::hostBackendRow(const QString &label, QWidget *editor, QLabel *note)
{
    if (!editor || !m_backendsForm)
        return;
    // Above the group's closing note, in the order the dialog adds them.
    int row = m_backendsForm->rowCount() - 1;
    m_backendsForm->insertRow(row++, label, editor);
    if (note) {
        note->setWordWrap(true);
        m_backendsForm->insertRow(row, note);
    }
    m_backendsGroup->setVisible(true);
}

void PerformancePage::refreshThreadsEffectiveLabel()
{
    if (!m_threadsSpin || !m_threadsEffective)
        return;
    const int req = m_threadsSpin->value();

    // Suffix shows the hardware limit next to the value.
    const int logical = m_threadInfo.logical_cpus;
    const bool over = logical > 0 && req > logical;
    if (req == 0)
        m_threadsSpin->setSuffix(QString());
    else if (logical > 0)
        m_threadsSpin->setSuffix(over ? tr(" / %1 logical — oversubscribed").arg(logical)
                                      : tr(" / %1 logical").arg(logical));
    else
        m_threadsSpin->setSuffix(QString());

    // Effective counts come from the engine so this never re-implements
    // its heuristics; the engine reports 0 for a module the model lacks.
    int g = 0, dw = 0, td = 0;
    QString text;
    if (ctx_.engine() && swmm_get_effective_threads(ctx_.engine(), req, &g, &dw, &td) == SWMM_OK) {
        QStringList parts;
        parts << tr("general %1").arg(g);
        if (dw > 0)
            parts << tr("dynamic wave %1").arg(dw);
        if (td > 0)
            parts << tr("2D %1").arg(td);
        text = tr("Effective threads: %1.").arg(parts.join(QStringLiteral(" · ")));
    }
    if (over) {
        // Not-color-alone: glyph + text carry the warning as well as color.
        text += tr(" <span style=\"color:#D06F00\">&#9888; %1 threads exceed the "
                   "%2 logical processors — the run will be oversubscribed and "
                   "is usually slower.</span>")
                    .arg(req)
                    .arg(logical);
    } else if (m_threadInfo.perf_cores > 0 && req > m_threadInfo.perf_cores) {
        text += tr(" <span style=\"color:#D06F00\">&#9888; above the %1 "
                   "performance cores — efficiency cores slow the "
                   "barrier-synchronized solvers.</span>")
                    .arg(m_threadInfo.perf_cores);
    }
    m_threadsEffective->setText(text);
}

void PerformancePage::refreshGpuDeviceNote()
{
    if (!m_gpuDeviceCombo || !m_gpuDeviceNote)
        return;
    QStringList lines;
    lines << tr("<i>Kept on this computer, not saved with the model. The CUDA, HIP and SYCL "
                "backends of the 1D and 2D solvers start on this device.</i>");
    const QString override = qEnvironmentVariable("OPENSWMM_GPU_DEVICE");
    if (!override.isEmpty())
        lines << tr("OPENSWMM_GPU_DEVICE is set to %1 and overrides this choice.")
                     .arg(override.toHtmlEscaped());
    // A backend runs on one device per process; the default is its first.
    const int chosen = qMax(0, m_gpuDeviceCombo->currentData().toInt());
    const auto &backends = ctx_.backends();
    for (const QString backend : {QStringLiteral("CUDA"), QStringLiteral("HIP"),
                                  QStringLiteral("SYCL")}) {
        const int active = backends.activeGpuDevice(backend);
        if (active >= 0 && active != chosen)
            lines << tr("This session runs %1 on device %2; the change takes effect after a "
                        "restart.")
                         .arg(backend)
                         .arg(active);
    }
    m_gpuDeviceNote->setText(lines.join(QStringLiteral("<br>")));
}

void PerformancePage::read()
{
    if (m_gpuDeviceCombo) {
        const QSignalBlocker block(m_gpuDeviceCombo);
        m_gpuDeviceCombo->clear();
        const auto &devices = ctx_.backends().gpuDevices();
        if (!devices.isEmpty()) {
            m_gpuDeviceCombo->addItem(tr("Default (first device)"), -1);
            auto *items = qobject_cast<QStandardItemModel *>(m_gpuDeviceCombo->model());
            for (const auto &device : devices) {
                QStringList parts{QStringLiteral("%1 %2").arg(device.backend).arg(device.index),
                                  device.name};
                if (device.memBytes > 0)
                    parts << tr("%1 GB").arg(qRound(device.memBytes / 1073741824.0));
                if (!device.pciBusId.isEmpty())
                    parts << tr("PCI %1").arg(device.pciBusId);
                m_gpuDeviceCombo->addItem(parts.join(QStringLiteral(" · ")), device.index);
                const int row = m_gpuDeviceCombo->count() - 1;
                QString tip = device.compute.isEmpty()
                                  ? QString()
                                  : tr("Architecture %1.").arg(device.compute);
                if (!device.usable) {
                    tip = device.reason;
                    if (items)
                        items->item(row)->setEnabled(false);
                }
                m_gpuDeviceCombo->setItemData(row, tip, Qt::ToolTipRole);
            }
        }
        const int choice = PreferencesManager::instance()->gpuDevice();
        int row = m_gpuDeviceCombo->findData(choice);
        if (row < 0 && !devices.isEmpty()) {
            // Kept, not dropped: OK would otherwise rewrite the choice.
            m_gpuDeviceCombo->addItem(tr("Device %1 (not found on this computer)").arg(choice),
                                      choice);
            row = m_gpuDeviceCombo->count() - 1;
        }
        m_gpuDeviceCombo->setCurrentIndex(row);
        m_gpuDeviceGroup->setVisible(!devices.isEmpty());
        refreshGpuDeviceNote();
    }
    if (!m_threadsSpin)
        return;
    const auto sim = PreferencesManager::instance()->simulationDefaults();
    bool ok = false;
    const QString raw = ctx_.option("THREADS");
    const int v = raw.toInt(&ok);
    m_threadsSpin->setValue(ok ? v : sim.threads);
    // This page's own editors only. The backend editors in the group below
    // belong to other pages, which capture them after their own read or write;
    // capturing them here would record an edit as the baseline before its
    // owner had written it.
    ctx_.captureEditors(m_threadsGroup);
}

int PerformancePage::write()
{
    // A preference of this computer, not a model option: not counted.
    if (m_gpuDeviceCombo && m_gpuDeviceCombo->count() > 0)
        PreferencesManager::instance()->setGpuDevice(m_gpuDeviceCombo->currentData().toInt());
    if (!m_threadsSpin)
        return 0;
    const int written = writeOption("THREADS", QString::number(m_threadsSpin->value()));
    // This page's own editors only. The backend editors in the group below
    // belong to other pages, which capture them after their own read or write;
    // capturing them here would record an edit as the baseline before its
    // owner had written it.
    ctx_.captureEditors(m_threadsGroup);
    return written;
}

} // namespace openswmmvis::ui
