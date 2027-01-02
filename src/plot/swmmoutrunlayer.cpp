/**
 * @file      swmmoutrunlayer.cpp
 * @brief     One `SwmmOutRunLayer` is the bridge between the Comparison Plot Dialog's model layer
 *            (which thinks in terms of IRunLayer + ObjectRef) and the existing on-canvas
 *            `SWMMResultsLayer` that already holds the open .out handle.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "core/swmmunits.h"
#include "plot/swmmoutrunlayer.h"

#include "plot/pollutantload.h"
#include "plot/resultdescriptor.h"

#include "layers/swmmresultslayer.h"

#include <openswmm/engine/openswmm_output.h>

#include <QFile>
#include <QFileInfo>
#include <QSet>

#include <cmath>
#include <algorithm>
#include <vector>

namespace swmmunits = openswmmvis::core::units;

namespace openswmmvis::plot
{

namespace
{

/// Whether a column's units are one of the engine's flow unit names.
bool isFlowUnit(const char *units)
{
    static const QByteArrayList names{"CFS", "GPM", "MGD", "CMS", "LPS", "MLD"};
    return names.contains(units);
}
/** @brief Slot of a per-kind table in SwmmOutFile, or -1 for kinds without objects. */
int kindSlot(ObjectRef::Kind kind)
{
    switch (kind) {
    case ObjectRef::Kind::Node:
        return 0;
    case ObjectRef::Kind::Link:
        return 1;
    case ObjectRef::Kind::Subcatch:
        return 2;
    default:
        return -1;
    }
}
} // namespace

std::shared_ptr<SwmmOutFile> SwmmOutFile::open(const QString &path, QString *error)
{
    std::shared_ptr<SwmmOutFile> file(new SwmmOutFile);
    file->m_path = path;
    file->m_handle = swmm_output_open(QFile::encodeName(path).constData());
    if (!file->m_handle || swmm_output_get_period_count(file->m_handle) <= 0) {
        if (error)
            *error = !QFileInfo(path).isFile()
                         ? QStringLiteral("Results file does not exist: %1").arg(path)
                         : QStringLiteral("Cannot read a binary output with periods: %1").arg(path);
        return {};
    }
    // The same maps SWMMResultsLayer::buildOutputIdMaps() builds.
    const auto fill = [&](int slot, int count, const char *(*id)(SWMM_Output, int)) {
        for (int i = 0; i < count; ++i) {
            const char *name = id(file->m_handle, i);
            const QString text = name ? QString::fromUtf8(name) : QString();
            file->m_names[slot].append(text);
            if (name)
                file->m_index[slot].insert(text, i);
        }
    };
    fill(0, swmm_output_get_node_count(file->m_handle), &swmm_output_get_node_id);
    fill(1, swmm_output_get_link_count(file->m_handle), &swmm_output_get_link_id);
    fill(2, swmm_output_get_subcatch_count(file->m_handle), &swmm_output_get_subcatch_id);
    // The same list SWMMResultsLayer::speciesNames() reads.
    for (int i = 0, n = swmm_output_get_pollut_count(file->m_handle); i < n; ++i) {
        const char *id = swmm_output_get_pollut_id(file->m_handle, i);
        if (id && *id)
            file->m_species.append(QString::fromUtf8(id));
    }
    return file;
}

SwmmOutFile::~SwmmOutFile()
{
    if (m_handle)
        swmm_output_close(m_handle);
}

QStringList SwmmOutFile::names(ObjectRef::Kind kind) const
{
    const int slot = kindSlot(kind);
    return slot < 0 ? QStringList() : m_names[slot];
}

int SwmmOutFile::index(ObjectRef::Kind kind, const QString &name) const
{
    const int slot = kindSlot(kind);
    return slot < 0 ? -1 : m_index[slot].value(name, -1);
}

SwmmOutRunLayer::SwmmOutRunLayer(SWMMResultsLayer *layer) : m_layer(layer) {}

SwmmOutRunLayer::SwmmOutRunLayer(std::shared_ptr<SwmmOutFile> file) : m_file(std::move(file)) {}

SWMM_Output SwmmOutRunLayer::handle_() const
{
    return m_file ? m_file->handle() : m_layer ? m_layer->outputHandle() : nullptr;
}

int SwmmOutRunLayer::periods_() const
{
    if (m_file)
        return swmm_output_get_period_count(m_file->handle());
    return m_layer ? m_layer->totalTimeSteps() : 0;
}

int SwmmOutRunLayer::flowUnits_() const
{
    if (m_file)
        return swmm_output_get_flow_units(m_file->handle());
    return m_layer ? m_layer->flowUnits() : -1;
}

int SwmmOutRunLayer::objectIndex_(const ObjectRef &ref) const
{
    if (m_file)
        return m_file->index(ref.kind, ref.name);
    switch (ref.kind) {
    case ObjectRef::Kind::Node:
        return m_layer->nodeOutputIndex(ref.name);
    case ObjectRef::Kind::Link:
        return m_layer->linkOutputIndex(ref.name);
    case ObjectRef::Kind::Subcatch:
        return m_layer->subcatchOutputIndex(ref.name);
    default:
        return -1;
    }
}

QStringList SwmmOutRunLayer::speciesNames_() const
{
    if (m_file)
        return m_file->species();
    return m_layer ? m_layer->speciesNames() : QStringList();
}

results::RunSpeciesCatalog SwmmOutRunLayer::speciesCatalog_() const
{
    if (m_file)
        return results::RunSpeciesCatalog::fromOutput(m_file->handle());
    return m_layer ? m_layer->speciesCatalog() : results::RunSpeciesCatalog{};
}

SWMMResultsLayer *SwmmOutRunLayer::layer() const
{
    return m_layer.data();
}

QString SwmmOutRunLayer::scenarioName() const
{
    if (m_file)
        return QFileInfo(m_file->path()).completeBaseName();
    return m_layer ? m_layer->scenarioName() : QStringLiteral("(closed)");
}

UnitSystem SwmmOutRunLayer::unitSystem() const
{
    const int fu = flowUnits_();
    return (fu >= 0) ? unitSystemFromFlowUnits(fu) : UnitSystem::US;
}

double SwmmOutRunLayer::startDateJulian() const
{
    if (!handle_())
        return std::nan("");
    double j = std::nan("");
    if (swmm_output_get_start_date(handle_(), &j) != 0)
        return std::nan("");
    return j;
}

int SwmmOutRunLayer::periodCount() const
{
    return periods_();
}

int SwmmOutRunLayer::reportStepSeconds() const
{
    if (m_file)
        return swmm_output_get_report_step(m_file->handle());
    return m_layer ? m_layer->reportStepSeconds() : 0;
}

QString SwmmOutRunLayer::persistenceKey() const
{
    if (m_file)
        return m_file->path();
    return m_layer ? m_layer->resultsFilePath() : QString();
}

// SwmmOutRunLayer::variableCodeFor lives in swmmoutrunlayer_codes.cpp so it
// can be linked into unit tests without dragging in SWMMResultsLayer and its
// transitive deps.

bool SwmmOutRunLayer::supportsAttribute(PlotAttribute attr) const
{
    // 1D .out files don't carry 2D mesh quantities.
    if (isMesh2DAttribute(attr))
        return false;
    const int code = variableCodeFor(attr, ObjectRef::Kind::Subcatch);
    if (code >= SWMM_OUT_SUBCATCH_SNOW_SWE)
        return handle_() && swmm_output_has_subcatch_variable(handle_(), code) == 1;
    return attr != PlotAttribute::Unknown;
}

void SwmmOutRunLayer::getSeriesAt(const ObjectRef &ref, PlotAttribute attr, SeriesData &out) const
{
    out.ok = false;
    out.errorMessage.clear();
    out.timesJulian.clear();
    out.values.clear();

    if (!handle_()) {
        out.errorMessage = QStringLiteral("Result layer not available");
        return;
    }

    const int varCode = variableCodeFor(attr, ref.kind);
    if (varCode < 0) {
        out.errorMessage = QStringLiteral("Attribute not applicable to object kind");
        return;
    }
    fetchSeriesByCode_(ref, varCode, out);
}

/// The shared tail of both getSeriesAt overloads: object resolution +
/// bulk fetch + time axis, for an ALREADY-RESOLVED engine var code
/// (fixed attribute or species column — Y2b-2). Preconditions checked by
/// the callers: the source's output handle is non-null.
void SwmmOutRunLayer::fetchSeriesByCode_(const ObjectRef &ref, int varCode, SeriesData &out) const
{
    int objIdx = -1;
    switch (ref.kind) {
    case ObjectRef::Kind::Node:
    case ObjectRef::Kind::Link:
    case ObjectRef::Kind::Subcatch:
        objIdx = objectIndex_(ref);
        break;
    case ObjectRef::Kind::System:
        objIdx = 0;
        break; // No per-object index for system series
    default:
        out.errorMessage = QStringLiteral("Unsupported object kind for 1D .out");
        return;
    }
    if (objIdx < 0) {
        out.errorMessage = QStringLiteral("Object '%1' not found in .out").arg(ref.name);
        return;
    }

    SWMM_Output handle = handle_();
    const int n_periods = periods_();
    if (n_periods <= 0) {
        out.errorMessage = QStringLiteral("Empty .out (no periods)");
        return;
    }

    // Fetch [firstPeriod, n) in one bulk call — the whole series on a fresh
    // chart, only the new tail on a live tick (see SeriesData::firstPeriod).
    out.periodCount = n_periods;
    int from = out.firstPeriod;
    if (from < 0)
        from = 0;
    if (from > n_periods)
        from = n_periods;
    const int count = n_periods - from;
    if (count == 0) {
        out.ok = true;
        return;
    } // nothing new yet

    std::vector<float> values(static_cast<std::size_t>(count));
    int rc = -1;
    switch (ref.kind) {
    case ObjectRef::Kind::Node:
        rc = swmm_output_get_node_series(handle, objIdx, varCode, from, n_periods - 1,
                                         values.data());
        break;
    case ObjectRef::Kind::Link:
        rc = swmm_output_get_link_series(handle, objIdx, varCode, from, n_periods - 1,
                                         values.data());
        break;
    case ObjectRef::Kind::Subcatch:
        rc = swmm_output_get_subcatch_series(handle, objIdx, varCode, from, n_periods - 1,
                                             values.data());
        break;
    case ObjectRef::Kind::System:
        rc = swmm_output_get_system_series(handle, varCode, from, n_periods - 1, values.data());
        break;
    default:
        break;
    }
    if (rc != 0) {
        out.errorMessage = QStringLiteral("Engine returned error %1 from get_*_series").arg(rc);
        return;
    }

    // The cursor uses the recorded report clock. Use that same clock for
    // series points, including restarted or delayed-report output files.
    const double t0 = startDateJulian();
    if (!std::isfinite(t0)) {
        out.errorMessage = QStringLiteral("Missing start date");
        return;
    }

    std::vector<float> snowTimes;
    // Only the snow fields carry their own accepted clock; other extension fields
    // (frozen ground) are sampled on the report clock.
    if (ref.kind == ObjectRef::Kind::Subcatch && varCode >= SWMM_OUT_SUBCATCH_SNOW_SWE &&
        varCode <= SWMM_OUT_SUBCATCH_SNOW_TIME) {
        snowTimes.resize(count);
        if (swmm_output_get_subcatch_series(handle, objIdx, SWMM_OUT_SUBCATCH_SNOW_TIME, from,
                                            n_periods - 1, snowTimes.data()) != 0) {
            out.errorMessage = QStringLiteral("Snow history has no accepted process clock");
            return;
        }
    }
    out.timesJulian.resize(static_cast<std::size_t>(count));
    out.values.resize(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const int p = from + i;
        double time = std::nan("");
        if (!snowTimes.empty())
            time = t0 + snowTimes[i] / swmmunits::kSecPerDay;
        else if (swmm_output_get_period_time(handle, p, &time) != 0 || !std::isfinite(time)) {
            out.timesJulian.clear();
            out.values.clear();
            out.errorMessage = QStringLiteral("Missing report time for period %1").arg(p);
            return;
        }
        out.timesJulian[i] = time;
        out.values[i] = static_cast<double>(values[i]);
    }
    out.recordedReportDates = snowTimes.empty(); // the snow process clock has no offset
    out.ok = true;
}

void SwmmOutRunLayer::getSeriesAt(const ObjectRef &ref, const ResultDescriptor &descriptor,
                                  SeriesData &out) const
{
    // R4: pollutant load (flow x concentration) and its time integral.
    QString loadSpecies;
    bool cumulative = false;
    if (descriptor.isMeshVariable() &&
        pollutantload::parseKey(descriptor.variableKey, &loadSpecies, &cumulative)) {
        loadSeries_(ref, loadSpecies, cumulative, out);
        return;
    }
    if (descriptor.isMeshVariable()) {
        if (const auto part = reportseries::parseKey(descriptor.variableKey); part.isValid()) {
            reportSeries_(ref, part, out);
            return;
        }
    }
    // Fixed attributes take the enum path unchanged.
    if (!descriptor.isSpecies()) {
        getSeriesAt(ref, descriptor.attr, out);
        return;
    }

    out.ok = false;
    out.errorMessage.clear();
    out.timesJulian.clear();
    out.values.clear();

    if (!handle_()) {
        out.errorMessage = QStringLiteral("Result layer not available");
        return;
    }
    // NAME → index → POLLUT_BASE + index against the run's LIVE species
    // list (D-G1): a series saved against a reordered model resolves to
    // the right column or to a precise miss — never to a wrong column.
    const int varCode = speciesVariableCodeFor(descriptor.species, speciesNames_(), ref.kind);
    if (varCode < 0) {
        out.errorMessage = QStringLiteral("Run does not carry species '%1' for this "
                                          "object kind")
                               .arg(descriptor.species);
        return;
    }
    fetchSeriesByCode_(ref, varCode, out);
}

QVector<ResultDescriptor> SwmmOutRunLayer::resultDescriptorsForKind(ObjectRef::Kind kind) const
{
    // Y2b-1 (amendment D-Y4): the fixed set plus THIS run's species by
    // name. A destroyed or quality-free layer degrades to the fixed set —
    // exactly what a legacy .out should serve. V0: the species come from the
    // run's catalog (its .out columns, in column order).
    const results::RunSpeciesCatalog catalog = speciesCatalog_();
    auto fixed = plot::resultDescriptorsForKind(kind, catalog.reportedNames());
    fixed.erase(
        std::remove_if(fixed.begin(), fixed.end(),
                       [&](const auto &d) { return !d.isSpecies() && !supportsAttribute(d.attr); }),
        fixed.end());
    // R4: each pollutant's load and cumulative load ride beside its
    // concentration on nodes and links.
    const bool loads = kind == ObjectRef::Kind::Node || kind == ObjectRef::Kind::Link;
    const int flowCode = flowUnits_();
    QVector<ResultDescriptor> result;
    for (ResultDescriptor d : std::as_const(fixed)) {
        const results::RunSpecies *s = d.isSpecies() ? catalog.find(d.species) : nullptr;
        if (s) { // V0: kind badge and the run's units on the label
            d.variableLabel = QStringLiteral("%1 [%2]").arg(s->displayLabel(), s->kindBadge());
            d.variableUnits = s->units;
        }
        result.append(d);
        if (!loads || !s || !s->carriesLoad())
            continue;
        const auto units = pollutantload::loadUnits(flowCode, s->concentrationCode);
        if (!units.valid)
            continue;
        const bool link = kind == ObjectRef::Kind::Link;
        result.append(pollutantload::rateDescriptor(s->name, units, link));
        result.append(pollutantload::cumulativeDescriptor(s->name, units, link));
    }
    // The optional series every reported object of the kind has.
    SWMM_Output h = handle_();
    if (h && kind == ObjectRef::Kind::Node &&
        swmm_output_has_node_variable(h, SWMM_OUT_NODE_RDII_INFLOW) == 1)
        result.append(reportseries::descriptor(
            {QStringLiteral("NODE"), {}, QStringLiteral("rdii_inflow")},
            unitsFor(PlotAttribute::SystemRdiiInflow, unitSystem(), flowCode)));
    if (h && kind == ObjectRef::Kind::Subcatch) {
        QByteArray first; // each object lists the same ones
        SWMM_OutputColumn c;
        for (int i = 0, n = swmm_output_column_count(h); i < n; ++i) {
            if (swmm_output_get_column(h, i, &c) != 0 || c.sub_id ||
                qstrcmp(c.object_type, "SUBCATCH"))
                continue;
            if (first.isNull())
                first = c.object_id;
            else if (first != c.object_id)
                break;
            const reportseries::Part part{
                QStringLiteral("SUBCATCH"), {}, QString::fromUtf8(c.variable)};
            if (!reportseries::onSomeObjects(part))
                result.append(reportseries::descriptor(part, QString::fromUtf8(c.units)));
        }
    }
    return result;
}

QVector<ResultDescriptor> SwmmOutRunLayer::resultDescriptorsFor(const ObjectRef &ref) const
{
    QVector<ResultDescriptor> result = resultDescriptorsForKind(ref.kind);
    for (const PartColumn &part : partColumns(ref.kind, ref.name))
        result.append(part.descriptor);
    return result;
}

QVector<SwmmOutRunLayer::PartColumn> SwmmOutRunLayer::partColumns(ObjectRef::Kind kind,
                                                                  const QString &name) const
{
    QVector<PartColumn> result;
    const QByteArray only = name.toUtf8();
    SWMM_Output h = handle_();
    SWMM_OutputColumn c;
    for (int i = 0, n = h ? swmm_output_column_count(h) : 0; i < n; ++i) {
        if (swmm_output_get_column(h, i, &c) != 0 || (!only.isEmpty() && only != c.object_id))
            continue;
        const reportseries::Part part{QString::fromUtf8(c.object_type),
                                      c.sub_id ? QString::fromUtf8(c.sub_id) : QString(),
                                      QString::fromUtf8(c.variable)};
        if (reportseries::kindOf(part.objectType) == kind && reportseries::onSomeObjects(part))
            result.append({ObjectRef(kind, QString::fromUtf8(c.object_id)),
                           reportseries::descriptor(
                               part, isFlowUnit(c.units) ? unitsFor(PlotAttribute::SystemRdiiInflow,
                                                                    unitSystem(), flowUnits_())
                                                         : QString::fromUtf8(c.units)),
                           i});
    }
    return result;
}

QVector<ResultDescriptor> SwmmOutRunLayer::allDescriptorsForKind(ObjectRef::Kind kind) const
{
    QVector<ResultDescriptor> result = resultDescriptorsForKind(kind);
    QSet<QString> listed;
    for (const PartColumn &part : partColumns(kind)) {
        if (listed.contains(part.descriptor.variableKey))
            continue;
        listed.insert(part.descriptor.variableKey);
        result.append(part.descriptor);
    }
    return result;
}

void SwmmOutRunLayer::reportSeries_(const ObjectRef &ref, const reportseries::Part &part,
                                    SeriesData &out) const
{
    out.ok = false;
    out.errorMessage.clear();
    out.timesJulian.clear();
    out.values.clear();
    SWMM_Output h = handle_();
    if (!h) {
        out.errorMessage = QStringLiteral("Result layer not available");
        return;
    }
    if (reportseries::kindOf(part.objectType) != ref.kind) {
        out.errorMessage = QStringLiteral("Attribute not applicable to object kind");
        return;
    }
    if (part.objectType == QLatin1String("NODE") && !reportseries::onSomeObjects(part)) {
        if (swmm_output_has_node_variable(h, SWMM_OUT_NODE_RDII_INFLOW) == 1)
            fetchSeriesByCode_(ref, SWMM_OUT_NODE_RDII_INFLOW, out);
        else
            out.errorMessage = QStringLiteral("This run kept no RDII series");
        return;
    }
    const QByteArray type = part.objectType.toUtf8(), id = ref.name.toUtf8(),
                     sub = part.subId.toUtf8(), variable = part.variable.toUtf8();
    int column = -1;
    SWMM_OutputColumn c;
    for (int i = 0, n = swmm_output_column_count(h); i < n && column < 0; ++i)
        if (swmm_output_get_column(h, i, &c) == 0 && id == c.object_id && variable == c.variable &&
            type == c.object_type && sub == QByteArray(c.sub_id ? c.sub_id : ""))
            column = i;
    if (column < 0) {
        out.errorMessage = QStringLiteral("This run kept no such series for '%1'").arg(ref.name);
        return;
    }
    readColumn(column, out);
}

void SwmmOutRunLayer::readColumn(int column, SeriesData &out) const
{
    out.ok = false;
    out.errorMessage.clear();
    out.timesJulian.clear();
    out.values.clear();
    SWMM_Output h = handle_();
    if (!h) {
        out.errorMessage = QStringLiteral("Result layer not available");
        return;
    }
    const int periods = periods_();
    out.periodCount = periods;
    const int from = std::clamp(out.firstPeriod, 0, std::max(0, periods));
    std::vector<float> values(static_cast<std::size_t>(std::max(0, periods - from)));
    if (!values.empty() &&
        swmm_output_get_column_series(h, column, from, periods - 1, values.data()) != 0) {
        out.errorMessage = QStringLiteral("Cannot read column %1 of the output file").arg(column);
        return;
    }
    out.recordedReportDates = true;
    out.ok = setSeries_(values, from, out);
}

bool SwmmOutRunLayer::setSeries_(const std::vector<float> &values, int from, SeriesData &out) const
{
    out.values.assign(values.begin(), values.end());
    out.timesJulian.resize(values.size());
    for (std::size_t i = 0; i < values.size(); ++i) {
        double time = std::nan("");
        if (swmm_output_get_period_time(handle_(), from + int(i), &time) != 0 ||
            !std::isfinite(time)) {
            out.timesJulian.clear();
            out.values.clear();
            out.errorMessage =
                QStringLiteral("Missing report time for period %1").arg(from + int(i));
            return false;
        }
        out.timesJulian[i] = time;
    }
    return true;
}

void SwmmOutRunLayer::loadSeries_(const ObjectRef &ref, const QString &species, bool cumulative,
                                  SeriesData &out) const
{
    out.ok = false;
    out.errorMessage.clear();
    out.timesJulian.clear();
    out.values.clear();
    if (!handle_()) {
        out.errorMessage = QStringLiteral("Result layer not available");
        return;
    }
    if (ref.kind != ObjectRef::Kind::Node && ref.kind != ObjectRef::Kind::Link) {
        out.errorMessage = QStringLiteral("Pollutant loads are node and link series");
        return;
    }
    // Only the .out columns and unit codes matter here: no engine access.
    const auto catalog = results::RunSpeciesCatalog::fromOutput(handle_());
    const results::RunSpecies *s = catalog.find(species);
    if (!s || !s->carriesLoad()) {
        out.errorMessage = QStringLiteral("Run carries no load for '%1' (not a pollutant in "
                                          "this .out)")
                               .arg(species);
        return;
    }
    const auto units = pollutantload::loadUnits(flowUnits_(), s->concentrationCode);
    if (!units.valid) {
        out.errorMessage =
            QStringLiteral("Unknown flow or concentration units for '%1'").arg(species);
        return;
    }
    // Both inputs over the whole run: the cumulative needs every interval
    // from the start, then the requested tail is returned.
    SeriesData flow, conc;
    fetchSeriesByCode_(ref,
                       ref.kind == ObjectRef::Kind::Node ? int(SWMM_OUT_NODE_TOTAL_INFLOW)
                                                         : int(SWMM_OUT_LINK_FLOW),
                       flow);
    fetchSeriesByCode_(ref, speciesVariableCodeFor(species, catalog.reportedNames(), ref.kind),
                       conc);
    if (!flow.ok || !conc.ok) {
        out.errorMessage = !flow.ok ? flow.errorMessage : conc.errorMessage;
        return;
    }
    const std::vector<double> values =
        cumulative ? pollutantload::cumulative(flow.timesJulian, flow.values, conc.values,
                                               startDateJulian(), reportStepSeconds(), units)
                   : pollutantload::rate(flow.values, conc.values, units);
    out.periodCount = flow.periodCount;
    const std::size_t n = std::min(values.size(), flow.timesJulian.size());
    const std::size_t from = std::size_t(std::clamp(out.firstPeriod, 0, int(n)));
    out.timesJulian.assign(flow.timesJulian.begin() + from, flow.timesJulian.begin() + n);
    out.values.assign(values.begin() + from, values.begin() + n);
    out.recordedReportDates = flow.recordedReportDates;
    out.ok = true;
}

} // namespace openswmmvis::plot
