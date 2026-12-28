/**
 * @file      runresultgroups.h
 * @brief     The optional result groups a run can keep, as a loaded model has them.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef RUNRESULTGROUPS_H
#define RUNRESULTGROUPS_H

#include <QString>
#include <QVector>

#include <openswmm/engine/openswmm_engine.h>

namespace openswmmvis::simulation
{

/// One family of the engine's optional series (swmm_engine_set_run_series).
struct RunResultGroup {
    QString family;    ///< The engine's name, such as INFLOWS.
    QString name;      ///< As the plot picker names it.
    QString objects;   ///< "1,200 nodes", or why the model has none.
    qint64 values = 0; ///< Values per report step; 0 when a run would keep nothing.
};

/// The groups a run keeps only when asked, in the order they are listed. RDII and land uses are
/// not among them: every run keeps those.
QVector<RunResultGroup> runResultGroups(SWMM_Engine engine);

/// Report steps of a run of @p engine's model; 0 when its dates give none.
qint64 runReportSteps(SWMM_Engine engine);

} // namespace openswmmvis::simulation

#endif // RUNRESULTGROUPS_H
