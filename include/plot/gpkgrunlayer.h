/**
 * @file      gpkgrunlayer.h
 * @brief     A run kept in a project's history, as a comparison plot source (scenario
 *            management G11: Plot vs baseline).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Every run of a GeoPackage project writes the same <project>.out, so an earlier run's series
 * live only in the project's result_timeseries. This source reads them there, through the
 * engine (swmm_gpkg_read_result_ts), opening the project for each read. Values are in the run's
 * display units, and times are the recorded report dates, as a .out's.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_PLOT_GPKGRUNLAYER_H
#define OPENSWMMVIS_PLOT_GPKGRUNLAYER_H

#include "plot/irunlayer.h"

#include <QString>

#include <utility>

namespace openswmmvis::plot
{

class GpkgRunLayer final : public IRunLayer
{
public:
    /**
     * @brief Read @p runId's dates, report step, flow units and period count from @p project.
     * @param label Shown in the legend and the series tree ("Run C").
     */
    GpkgRunLayer(QString project, QString runId, QString label);

    QString project() const { return mProject; }
    QString runId() const { return mRunId; }
    /// Why the run could not be read; empty when it can.
    QString error() const { return mError; }

    QString scenarioName() const override { return mLabel; }
    UnitSystem unitSystem() const override;
    int flowUnits() const override { return mFlowUnits; }
    double startDateJulian() const override { return mStart; }
    int periodCount() const override { return mPeriods; }
    int reportStepSeconds() const override { return mReportStep; }
    void getSeriesAt(const ObjectRef &ref, PlotAttribute attr, SeriesData &out) const override;
    /// The optional series and pollutant concentrations by name; the rest as above.
    void getSeriesAt(const ObjectRef &ref, const ResultDescriptor &descriptor,
                     SeriesData &out) const override;
    /// The fixed list, then the pollutants and optional series the run kept.
    QVector<ResultDescriptor> resultDescriptorsForKind(ObjectRef::Kind kind) const override;
    /// The kind's list, then this object's unit hydrograph groups or land uses.
    QVector<ResultDescriptor> resultDescriptorsFor(const ObjectRef &ref) const override;
    bool supportsAttribute(PlotAttribute attr) const override;
    QString persistenceKey() const override;

    /// The result_timeseries object type and variable that hold @p attr ("LINK", "flow");
    /// empty strings when a project's run does not store it.
    static std::pair<QString, QString> variableFor(PlotAttribute attr);

private:
    /// Read one stored series; @p sub is empty for the object itself.
    void read_(const QString &type, const QString &id, const QString &sub, const QString &variable,
               SeriesData &out) const;
    /// Append the series of @p id's parts of @p type; @p gpkg is an open project.
    void appendParts_(void *gpkg, const QString &type, const QByteArray &id,
                      QVector<ResultDescriptor> &result) const;

    QString mProject;
    QString mRunId;
    QString mLabel;
    QString mError;
    double mStart;
    int mReportStep = 0;
    int mFlowUnits = -1;
    int mPeriods = 0;
};

} // namespace openswmmvis::plot

#endif // OPENSWMMVIS_PLOT_GPKGRUNLAYER_H
