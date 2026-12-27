/**
 * @file      reportseries.h
 * @brief     The optional series of [REPORT] SERIES as plot descriptors: RDII at a node, in total
 *            and by unit hydrograph group; pollutant buildup and washoff on a subcatchment, in
 *            total and by land use.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The binary output and the GeoPackage name these series alike (object type, part, variable), so
 * both run layers describe and find them here. The key holds those names, percent-encoded:
 * `rdii:<group>:<variable>` under a node, `landuse:<land use>:<variable>:<pollutant>` under a
 * subcatchment, with an empty group or land use for the whole object.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_PLOT_REPORTSERIES_H
#define OPENSWMMVIS_PLOT_REPORTSERIES_H

#include "plot/irunlayer.h"

#include <QString>
#include <QStringList>

namespace openswmmvis::plot::reportseries
{

/// One series as the engine names it.
struct Part {
    QString objectType; ///< NODE, RDII, SUBCATCH or COVERAGE; empty when not one of these series.
    QString subId;      ///< Unit hydrograph group or land use; empty for the whole object.
    QString variable;   ///< For example rdii_flow or washoff:TSS.

    bool isValid() const { return !objectType.isEmpty(); }
};

/**
 * @brief Describe one series.
 * @param units As the results file states them.
 * @return An invalid descriptor when @p part is not one of the optional series.
 */
ResultDescriptor descriptor(const Part &part, const QString &units);

/// The series @p key names; invalid for any other key.
Part parseKey(const QString &key);

/// The object a series of @p objectType belongs to: Node, Subcatch or Unknown.
ObjectRef::Kind kindOf(const QString &objectType);

/// Where @p key sits below its object in a tree: {"RDII", "UH1"}. Empty for any other key.
QStringList groupPath(const QString &key);

/// The text of @p key inside its group ("Short response"); the full label is for legends.
QString shortLabel(const QString &key);

/// The key that stands for every series of @p key's unit hydrograph group or land use, for a menu.
QString groupKey(const QString &key);
bool isGroupKey(const QString &key);

/**
 * @brief What a menu choice that is not one series plots.
 * @param key A groupKey(): that group's series. Anything else is "All attributes": the run's list
 *            for the object without these series, which can be dozens.
 */
QVector<ResultDescriptor> choicesOf(const IRunLayer &run, const ObjectRef &ref, const QString &key);

/// The total @p key is a part of, or @p key when it is such a total: washoff or buildup of one
/// pollutant by land use, the responses of one unit hydrograph group. Empty for any other key.
QString wholeOf(const QString &key);

} // namespace openswmmvis::plot::reportseries

#endif // OPENSWMMVIS_PLOT_REPORTSERIES_H
