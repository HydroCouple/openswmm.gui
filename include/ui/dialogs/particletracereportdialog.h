// GPL-3.0-or-later

/**
 * @file      particletracereportdialog.h
 * @brief     A particle trace's report (PARTICLE_TRACER_PLAN phase 8): a summary of the release,
 *            the end-of-run balance and the run's warnings over tabs of tables: the mass balance
 *            at each output frame, what each release source placed, and the arrivals at each
 *            target. Opened from the trace's row in the layer tree; the tables copy.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#pragma once
#include "output/particletracereport.h"
#include <QDialog>

namespace openswmmvis::particles
{
class ParticleTraceLayer;
}

namespace openswmmvis::ui
{

class ParticleTraceReportDialog : public QDialog
{
    Q_OBJECT
public:
    /** @brief Show the report of @p trace's file, modeless and deleted on close; a warning and
     *  nullptr when the file cannot be read. */
    static ParticleTraceReportDialog *showFor(particles::ParticleTraceLayer *trace,
                                              QWidget *parent);

    ParticleTraceReportDialog(const QString &name, const particles::ParticleTraceReport &report,
                              QWidget *parent = nullptr);
};

} // namespace openswmmvis::ui
