/**
 * @file      gpkgrunlayer.cpp
 * @brief     A run kept in a project's history, as a comparison plot source (G11).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "plot/gpkgrunlayer.h"

#include "layers/speciesattributes.h"
#include "plot/reportseries.h"

#include <openswmm/engine/openswmm_geopackage.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <type_traits>
#include <vector>

namespace openswmmvis::plot
{

namespace
{

/// The project opened for one read, closed on every return.
using Gpkg = std::unique_ptr<std::remove_pointer_t<SWMM_Gpkg>, void (*)(SWMM_Gpkg)>;

Gpkg openProject(const QString &path)
{
    return Gpkg(swmm_gpkg_open(path.toUtf8().constData()), [](SWMM_Gpkg g) {
        if (g)
            swmm_gpkg_close(g);
    });
}

/// @p text as an SQL string literal.
QString quoted(QString text)
{
    return QLatin1Char('\'') + text.replace(QLatin1Char('\''), QStringLiteral("''")) +
           QLatin1Char('\'');
}

QString objectTypeOf(ObjectRef::Kind kind)
{
    switch (kind) {
    case ObjectRef::Kind::Node:
        return QStringLiteral("NODE");
    case ObjectRef::Kind::Link:
        return QStringLiteral("LINK");
    case ObjectRef::Kind::Subcatch:
        return QStringLiteral("SUBCATCH");
    case ObjectRef::Kind::System:
        return QStringLiteral("SYSTEM");
    default:
        return {};
    }
}

struct StoredVariable {
    QString name, units;
    bool quality = false; ///< A concentration, named for its pollutant.
};

/// The variables @p run kept for @p type, with the units of its values.
QVector<StoredVariable> variablesOf(SWMM_Gpkg g, const QString &run, const QString &type,
                                    int flowUnits)
{
    QVector<StoredVariable> out;
    SWMM_GpkgResultVariables list = nullptr;
    if (swmm_gpkg_result_variables(g, run.toUtf8().constData(), type.toUtf8().constData(), &list) !=
        SWMM_GPKG_OK)
        return out;
    const bool us = flowUnits < 0 || unitSystemFromFlowUnits(flowUnits) == UnitSystem::US;
    SWMM_GpkgResultVariable v;
    for (int i = 0, n = swmm_gpkg_result_variable_count(list); i < n; ++i)
        if (swmm_gpkg_result_variable_get(list, i, &v) == SWMM_GPKG_OK) {
            QString units = QString::fromUtf8(us ? v.units_us : v.units);
            if (units == QLatin1String("FLOW_UNITS"))
                units = unitsFor(PlotAttribute::SystemRdiiInflow,
                                 us ? UnitSystem::US : UnitSystem::SI, flowUnits);
            out.append({QString::fromUtf8(v.name), units, qstrcmp(v.category, "QUALITY") == 0});
        }
    swmm_gpkg_result_variables_free(list);
    return out;
}

} // namespace

GpkgRunLayer::GpkgRunLayer(QString project, QString runId, QString label)
    : mProject(std::move(project)), mRunId(std::move(runId)), mLabel(std::move(label)),
      mStart(std::nan(""))
{
    const Gpkg g = openProject(mProject);
    if (!g) {
        mError = QStringLiteral("Cannot open %1").arg(mProject);
        return;
    }
    // A run's options are those of the model it ran: its snapshot, else its own copy. A snapshot
    // may share its options with the snapshot that holds them (prov_snapshot_tables, engine
    // #401); an engine without that table keeps every snapshot's options under its own ID.
    const QString model = QStringLiteral("(SELECT coalesce(model_snapshot, simulation_id) FROM "
                                         "simulations WHERE simulation_id = %1)")
                              .arg(quoted(mRunId));
    const QString held = QStringLiteral("coalesce((SELECT held_by FROM prov_snapshot_tables WHERE "
                                        "snapshot_id = %1 AND table_name = 'options'), %1)")
                             .arg(model);
    const auto option = [&](const char *key, double *value) {
        const auto read = [&](const QString &partition) {
            const QString sql =
                QStringLiteral("SELECT value FROM options WHERE key = %2 AND simulation_id = %1")
                    .arg(partition, quoted(QString::fromLatin1(key)));
            return swmm_gpkg_query_double(g.get(), sql.toUtf8().constData(), value) == SWMM_GPKG_OK;
        };
        return read(held) || read(model);
    };
    double value = 0.0;
    if (option("START_DATE", &value))
        mStart = value;
    if (option("REPORT_STEP", &value))
        mReportStep = int(std::lround(value));
    if (option("FLOW_UNITS", &value))
        mFlowUnits = int(std::lround(value));
    // Every report period has the system's runoff.
    mPeriods = std::max(0, swmm_gpkg_result_ts_count(g.get(), mRunId.toUtf8().constData(), "SYSTEM",
                                                     "system", "runoff"));
    if (mPeriods == 0)
        mError = QStringLiteral("%1 kept no results in %2").arg(mLabel, mProject);
}

UnitSystem GpkgRunLayer::unitSystem() const
{
    return mFlowUnits >= 0 ? unitSystemFromFlowUnits(mFlowUnits) : UnitSystem::US;
}

QString GpkgRunLayer::persistenceKey() const
{
    return QStringLiteral("gpkg-run://%1#%2").arg(mProject, mRunId);
}

std::pair<QString, QString> GpkgRunLayer::variableFor(PlotAttribute attr)
{
    using PA = PlotAttribute;
    const auto node = [](const char *v) { return std::pair{QStringLiteral("NODE"), QString(v)}; };
    const auto link = [](const char *v) { return std::pair{QStringLiteral("LINK"), QString(v)}; };
    const auto sub = [](const char *v) {
        return std::pair{QStringLiteral("SUBCATCH"), QString(v)};
    };
    const auto sys = [](const char *v) { return std::pair{QStringLiteral("SYSTEM"), QString(v)}; };
    switch (attr) {
    case PA::NodeDepth:
        return node("depth");
    case PA::NodeHead:
        return node("head");
    case PA::NodeVolume:
        return node("volume");
    case PA::NodeLateralInflow:
        return node("lateral_inflow");
    case PA::NodeTotalInflow:
        return node("total_inflow");
    case PA::NodeOverflow:
        return node("overflow");
    case PA::LinkFlow:
        return link("flow");
    case PA::LinkDepth:
        return link("depth");
    case PA::LinkVelocity:
        return link("velocity");
    case PA::LinkVolume:
        return link("volume");
    case PA::LinkCapacity:
        return link("capacity");
    case PA::SubcatchRainfall:
        return sub("rainfall");
    case PA::SubcatchSnowDepth:
        return sub("snow_depth");
    case PA::SubcatchEvap:
        return sub("evap_loss");
    case PA::SubcatchInfil:
        return sub("infil_loss");
    case PA::SubcatchRunoff:
        return sub("runoff");
    case PA::SubcatchGwFlow:
        return sub("gw_flow");
    case PA::SubcatchGwElev:
        return sub("gw_elev");
    case PA::SubcatchSoilMoisture:
        return sub("soil_moist");
    case PA::SystemTemperature:
        return sys("air_temp");
    case PA::SystemRainfall:
        return sys("rainfall");
    case PA::SystemSnowDepth:
        return sys("snow_depth");
    case PA::SystemEvap:
        return sys("evap");
    case PA::SystemInfil:
        return sys("infil");
    case PA::SystemRunoff:
        return sys("runoff");
    case PA::SystemDwInflow:
        return sys("dw_inflow");
    case PA::SystemGwInflow:
        return sys("gw_inflow");
    case PA::SystemLatInflow:
        return sys("total_inflow");
    case PA::SystemFlooding:
        return sys("flooding");
    case PA::SystemOutflow:
        return sys("outflow");
    case PA::SystemStorage:
        return sys("storage");
    case PA::SystemPET:
        return sys("pet");
    default:
        return {};
    }
}

bool GpkgRunLayer::supportsAttribute(PlotAttribute attr) const
{
    return !variableFor(attr).first.isEmpty();
}

void GpkgRunLayer::getSeriesAt(const ObjectRef &ref, PlotAttribute attr, SeriesData &out) const
{
    out.timesJulian.clear();
    out.values.clear();
    out.ok = false;
    const auto [type, variable] = variableFor(attr);
    if (type.isEmpty() || type != objectTypeOf(ref.kind)) {
        out.errorMessage = QStringLiteral("%1 keeps no such series").arg(mLabel);
        return;
    }
    read_(type, ref.kind == ObjectRef::Kind::System ? QStringLiteral("system") : ref.name, {},
          variable, out);
}

void GpkgRunLayer::getSeriesAt(const ObjectRef &ref, const ResultDescriptor &descriptor,
                               SeriesData &out) const
{
    const QString type = objectTypeOf(ref.kind);
    if (descriptor.isSpecies() && !type.isEmpty()) {
        read_(type, ref.name, {}, descriptor.species, out);
        return;
    }
    const auto part = reportseries::parseKey(descriptor.variableKey);
    if (descriptor.isMeshVariable() && reportseries::kindOf(part.objectType) == ref.kind &&
        part.isValid()) {
        read_(part.objectType, ref.name, part.subId, part.variable, out);
        return;
    }
    IRunLayer::getSeriesAt(ref, descriptor, out);
}

void GpkgRunLayer::read_(const QString &type, const QString &id, const QString &sub,
                         const QString &variable, SeriesData &out) const
{
    out.timesJulian.clear();
    out.values.clear();
    out.ok = false;
    const Gpkg g = openProject(mProject);
    if (!g) {
        out.errorMessage = QStringLiteral("Cannot open %1").arg(mProject);
        return;
    }
    // Every series of a run has its report steps.
    std::vector<double> times(static_cast<std::size_t>(std::max(1, mPeriods)));
    std::vector<double> values(times.size());
    const int read = swmm_gpkg_read_result_part_ts(
        g.get(), mRunId.toUtf8().constData(), type.toUtf8().constData(), id.toUtf8().constData(),
        sub.toUtf8().constData(), variable.toUtf8().constData(), times.data(), values.data(),
        int(times.size()));
    if (read <= 0) {
        out.errorMessage = QStringLiteral("%1 kept no %2 series for %3").arg(mLabel, variable, id);
        return;
    }
    times.resize(std::size_t(read));
    values.resize(std::size_t(read));
    // The stored times are the run's report dates, as a .out records them (1 ms past each
    // report instant), in days, though the column is named elapsed_time.
    out.timesJulian = std::move(times);
    out.values = std::move(values);
    out.recordedReportDates = true;
    out.ok = true;
}

QVector<ResultDescriptor> GpkgRunLayer::resultDescriptorsForKind(ObjectRef::Kind kind) const
{
    QVector<ResultDescriptor> result;
    for (const ResultDescriptor &d : plot::resultDescriptorsForKind(kind, {}))
        if (supportsAttribute(d.attr))
            result.append(d);
    const QString type = objectTypeOf(kind);
    if (const Gpkg g = openProject(mProject); g && !type.isEmpty())
        for (const StoredVariable &v : variablesOf(g.get(), mRunId, type, mFlowUnits)) {
            const reportseries::Part part{type, {}, v.name};
            const auto d = reportseries::descriptor(part, v.units);
            if (d.isValid()) {
                if (!reportseries::onSomeObjects(part))
                    result.append(d);
            } else if (v.quality) {
                result.append(ResultDescriptor::forSpecies(v.name));
                result.last().variableUnits = v.units;
                result.last().variableLabel = OpenSWMMVis::Species::speciesDisplayLabel(v.name);
            }
        }
    return result;
}

QVector<ResultDescriptor> GpkgRunLayer::resultDescriptorsFor(const ObjectRef &ref) const
{
    QVector<ResultDescriptor> result = resultDescriptorsForKind(ref.kind);
    const Gpkg g = openProject(mProject);
    const QString whole = objectTypeOf(ref.kind);
    if (!g || whole.isEmpty())
        return result;
    const QByteArray run = mRunId.toUtf8(), id = ref.name.toUtf8();
    // The file lists these for every object of the type, with no value where one has none.
    for (const StoredVariable &v : variablesOf(g.get(), mRunId, whole, mFlowUnits)) {
        const reportseries::Part part{whole, {}, v.name};
        double time = 0.0, value = std::nan("");
        if (reportseries::onSomeObjects(part) &&
            swmm_gpkg_read_result_part_ts(g.get(), run.constData(), whole.toUtf8().constData(),
                                          id.constData(), "", v.name.toUtf8().constData(), &time,
                                          &value, 1) == 1 &&
            !std::isnan(value))
            result.append(reportseries::descriptor(part, v.units));
    }
    const QStringList types = ref.kind == ObjectRef::Kind::Node   ? QStringList{"RDII"}
                              : ref.kind == ObjectRef::Kind::Link ? QStringList{"INLET"}
                                                                  : QStringList{"COVERAGE", "LID"};
    for (const QString &type : types)
        appendParts_(g.get(), type, id, result);
    return result;
}

void GpkgRunLayer::appendParts_(void *g, const QString &type, const QByteArray &id,
                                QVector<ResultDescriptor> &result) const
{
    const auto variables = variablesOf(g, mRunId, type, mFlowUnits);
    SWMM_GpkgResultObjects objects = nullptr;
    if (variables.isEmpty() ||
        swmm_gpkg_result_objects(g, mRunId.toUtf8().constData(), type.toUtf8().constData(),
                                 &objects) != SWMM_GPKG_OK)
        return;
    SWMM_GpkgResultObject o;
    for (int i = 0, n = swmm_gpkg_result_object_count(objects); i < n; ++i)
        if (swmm_gpkg_result_object_get(objects, i, &o) == SWMM_GPKG_OK && o.sub_id &&
            id == o.object_id)
            for (const StoredVariable &v : variables)
                result.append(
                    reportseries::descriptor({type, QString::fromUtf8(o.sub_id), v.name}, v.units));
    swmm_gpkg_result_objects_free(objects);
}

} // namespace openswmmvis::plot
