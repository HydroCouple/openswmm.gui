/**
 * @file      groundwatertransportassignment.cpp
 * @brief     Spatial assignment of groundwater species concentrations to mesh cells.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "assignment/groundwatertransportassignment.h"
#include "assignment/tagorphans.h"
#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_gw_transport.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_pollutants.h>
#include <openswmm/engine/openswmm_reactions.h>
#include <openswmm/engine/openswmm_tables.h>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <limits>

namespace openswmmvis::assignment
{
namespace
{
/**
 * @brief Copy a diagnostic and return a failure flag.
 * @param[out] error Optional message destination.
 * @param[in] text Failure description.
 * @return Always false.
 */
bool fail(QString *error, const QString &text)
{
    if (error)
        *error = text;
    return false;
}
/**
 * @brief Check the engine is in a pre-run editing state.
 * @param[in] engine Borrowed engine, possibly nullptr.
 * @return True only for BUILDING or OPENED state.
 */
bool editable(SWMM_Engine engine)
{
    int state = 0;
    return engine && swmm_engine_get_state(engine, &state) == SWMM_OK &&
           (state == SWMM_STATE_BUILDING || state == SWMM_STATE_OPENED);
}
/**
 * @brief Read an engine or groundwater-transport option as UTF-8 text.
 * @param[in] e Borrowed engine.
 * @param[in] key Non-null option key.
 * @param[in] groundwater True selects the transport-specific option API; false selects ordinary model options.
 * @param[out] ok Optional flag set to the API read status.
 * @return Option text, or empty on read failure.
 */
QString option(SWMM_Engine e, const char *key, bool groundwater, bool *ok = nullptr)
{
    char value[4096]{};
    const int code = groundwater ? swmm_gw_transport_option_get(e, key, value, sizeof value)
                                 : swmm_options_get(e, key, value, sizeof value);
    if (ok)
        *ok = code == SWMM_OK;
    return code == SWMM_OK ? QString::fromUtf8(value) : QString();
}
/**
 * @brief Find enabled species metadata by exact identifier.
 * @param[in] s Snapshot owning the species vector.
 * @param[in] id Case-sensitive species ID.
 * @return Borrowed element pointer valid while the snapshot/vector is unchanged, or nullptr when missing.
 */
const TransportSpecies *species(const GroundwaterTransportSnapshot &s, const QString &id)
{
    for (const auto &row : s.species)
        if (row.id == id)
            return &row;
    return nullptr;
}
/**
 * @brief Compare initial-quality record identity separately from its numeric value.
 * @param[in] a First row.
 * @param[in] b Second row.
 * @return True when scope, cell/tag, zone, layer and species match.
 */
bool sameKey(const GroundwaterQualityRow &a, const GroundwaterQualityRow &b)
{
    return a.scope == b.scope && a.cell == b.cell && a.tag == b.tag && a.zone == b.zone &&
           a.layer == b.layer && a.species == b.species;
}
/**
 * @brief Apply the engine's sign rule for an initial groundwater value.
 * @param[in] species Exact species ID.
 * @return True for __TEMPERATURE__ and __WATER_AGE__, which may start negative, as the engine's
 * resolveGwTransport accepts; a concentration may not. Source terms keep the catalog's
 * signedConcentration, under which only temperature is signed.
 */
bool signedInitialValue(const QString &species)
{
    return species == QLatin1String("__TEMPERATURE__") || species == QLatin1String("__WATER_AGE__");
}
/**
 * @brief Resolve inherited closure/layer count and check a requested SIGMA layer.
 * @param[in] s Snapshot containing aquifers, cell tags and transport mode.
 * @param[in] cell Nonnegative engine cell ID used for per-cell and tag precedence.
 * @param[in] layer One-based requested soil layer.
 * @return True only for LAYERED transport, SIGMA closure and a layer within the effective column.
 */
bool validLayer(const GroundwaterTransportSnapshot &s, int cell, int layer)
{
    if (s.options.value("UNSAT_TRANSPORT") != "LAYERED" || layer < 1)
        return false;
    const AquiferRow *effective = nullptr;
    for (int scope = 0; scope < 3; ++scope)
        for (const auto &row : s.aquifers.rows) {
            if (row.scope != scope || (scope == 2 && row.cell != cell) ||
                (scope == 1 && (cell >= s.cellTags.size() || row.tag != s.cellTags[cell])))
                continue;
            effective = &row;
        }
    const bool sigma = effective && effective->optional.value("CLOSURE_SET") != 0
                           ? effective->optional.value("CLOSURE") == 2
                           : s.aquifers.options.value("CLOSURE") == "SIGMA";
    int layers = s.aquifers.options.value("M_LAYERS", "8").toInt();
    if (effective && effective->optional.value("M_LAYERS", -1) > 0)
        layers = int(effective->optional.value("M_LAYERS"));
    return sigma && layer <= layers;
}
/**
 * @brief Resolve GLOBAL < TAG < CELL aquifer rows per cell and flag cells with an active aquifer.
 * @param[in] aquifers Authored aquifer rows (later rows of the same key win).
 * @param[in] cellTags One tag per cell.
 * @return One flag per cell: positive Ks and Zs and ThetaS above ThetaR.
 */
QVector<bool> activeCellsFor(const AquiferSnapshot &aquifers, const QStringList &cellTags)
{
    int global = -1;
    QHash<QString, int> tags;
    QHash<int, int> cells;
    for (int i = 0; i < aquifers.rows.size(); ++i) {
        const auto &row = aquifers.rows[i];
        if (row.scope == 0)
            global = i;
        else if (row.scope == 1)
            tags[row.tag] = i;
        else if (row.scope == 2)
            cells[row.cell] = i;
    }
    QVector<bool> active;
    active.reserve(cellTags.size());
    for (int cell = 0; cell < cellTags.size(); ++cell) {
        const int index = cells.value(cell, tags.value(cellTags[cell], global));
        const AquiferRow *effective = index >= 0 ? &aquifers.rows[index] : nullptr;
        active.append(effective && effective->ks > 0 && effective->zs > 0 &&
                      effective->thetaS > effective->thetaR);
    }
    return active;
}
/**
 * @brief True for a source/tag name without whitespace, quotes or section delimiters.
 */
bool validName(const QString &name)
{
    static const QRegularExpression pattern(QStringLiteral("^[^\\s\\\";\\[\\]]+$"));
    return name.size() <= 60 && pattern.match(name).hasMatch();
}
/**
 * @brief Validate a referenced series for finite, increasing time/value samples.
 * @param[in] s Snapshot owning time series.
 * @param[in] name Exact series ID; empty means constant forcing and is accepted.
 * @param[in] signedValues Whether negative sample values are permitted.
 * @return Empty on success or a missing/data/order diagnostic.
 */
QString seriesError(const GroundwaterTransportSnapshot &s, const QString &name, bool signedValues)
{
    if (name.isEmpty())
        return {};
    if (!s.timeSeries.contains(name) || s.timeSeries.value(name).isEmpty())
        return "The named time series is missing or has no readable samples: " + name;
    double previous = -std::numeric_limits<double>::infinity();
    for (const auto &point : s.timeSeries.value(name)) {
        if (!std::isfinite(point.x()) || !std::isfinite(point.y()) ||
            (!signedValues && point.y() < 0))
            return "The time series has nonfinite or disallowed negative values: " + name;
        if (point.x() <= previous)
            return "The time series must have strictly increasing times: " + name;
        previous = point.x();
    }
    return {};
}
/**
 * @brief Check source species units, term kind, constant value and optional series.
 * @param[in] s Snapshot containing enabled species and forcing.
 * @param[in] term CONC or MASS term in the declared native concentration/mass-rate units.
 * @return Empty for a supported finite term; negative concentration is allowed only by species metadata.
 */
QString termError(const GroundwaterTransportSnapshot &s, const GroundwaterSpeciesTerm &term)
{
    const auto *metadata = species(s, term.species);
    if (!metadata)
        return "The groundwater species is unavailable: " + term.species;
    if (term.kind != "CONC" && term.kind != "MASS")
        return "A source species term must be CONC or MASS.";
    if (term.kind == "MASS" && !metadata->massSupported)
        return "Mass-rate units are not established for " + term.species +
               ". Use a supported concentration term.";
    if (term.kind == "CONC" && metadata->nativeConcUnits.isEmpty())
        return "Concentration units are not established for " + term.species + ".";
    const bool signedValues = term.kind == "CONC" && metadata->signedConcentration;
    if (!std::isfinite(term.value) || (!signedValues && term.value < 0))
        return "A species term has a nonfinite or disallowed negative value.";
    return seriesError(s, term.series, signedValues);
}
/**
 * @brief Validate a per-cell groundwater source and its unique species terms.
 * @param[in] s Snapshot defining cell bounds, species and time series.
 * @param[in] row Named cell source with finite signed flow and nonnegative finite scale.
 * @return Empty when scope, values, forcing and term identities are usable; otherwise a diagnostic.
 */
QString sourceError(const GroundwaterTransportSnapshot &s, const GroundwaterSourceRow &row)
{
    if (row.scope != 2 || row.cell < 0 || row.cell >= s.cellCount || row.name.isEmpty() ||
        !std::isfinite(row.flow) || !std::isfinite(row.scale) || row.scale < 0)
        return "Invalid cell source, flow or scale.";
    QString error = seriesError(s, row.series, true);
    if (!error.isEmpty())
        return error;
    QSet<QString> names;
    for (const auto &term : row.terms) {
        if (names.contains(term.species))
            return "Each source may have only one term per species.";
        names.insert(term.species);
        error = termError(s, term);
        if (!error.isEmpty())
            return error;
    }
    return {};
}
/**
 * @brief Transform managed quality values or an appended source suffix without rebuilding original rows.
 * @param[in] e Borrowed editable engine.
 * @param[in] from Expected current snapshot, checked by the caller before mutation.
 * @param[in] to Desired snapshot, constrained to the selected managed input category.
 * @param[in] target Category selecting quality updates or append/remove source operations.
 * @param[in] hook Optional callback receiving one-based attempted-write ordinals; false stops before the write.
 * @param[in,out] writes Count incremented after each successful engine mutation.
 * @return True on completion; false can leave partial changes for commit() to restore.
 */
bool transition(SWMM_Engine e, const GroundwaterTransportSnapshot &from,
                const GroundwaterTransportSnapshot &to, GroundwaterTransportTarget target,
                const std::function<bool(int)> &hook, int &writes)
{
    int attempt = 0;
    auto allowed = [&] { return !hook || hook(++attempt); };
    if (target == GroundwaterTransportTarget::InitialQuality) {
        for (int i = from.quality.size() - 1; i >= to.quality.size(); --i) {
            if (!allowed() || swmm_gw_init_quality_remove(e, i) != SWMM_OK)
                return false;
            ++writes;
        }
        for (int i = 0; i < to.quality.size(); ++i)
            if (i >= from.quality.size() || from.quality[i] != to.quality[i]) {
                if (!allowed() || !writeGroundwaterQualityRow(e, to.quality[i]))
                    return false;
                ++writes;
            }
    } else {
        // A TAG source tags its cells (Phase 3b); the tags are part of the snapshot.
        for (int c = 0; c < from.cellTags.size() && c < to.cellTags.size(); ++c)
            if (from.cellTags[c] != to.cellTags[c]) {
                if (!allowed() ||
                    swmm_2d_set_triangle_tag(e, c, to.cellTags[c].toUtf8().constData()) != SWMM_OK)
                    return false;
                ++writes;
            }
        for (int i = from.sources.size() - 1; i >= to.sources.size(); --i) {
            if (!allowed() || swmm_gw_source_remove(e, i) != SWMM_OK)
                return false;
            ++writes;
        }
        for (int i = from.sources.size(); i < to.sources.size(); ++i)
            if (!writeGroundwaterSource(e, i, to.sources[i], allowed, &writes))
                return false;
    }
    return true;
}
/**
 * @brief Check current inputs, mutate one managed category, verify readback and restore on failure.
 * @param[in] e Borrowed pre-run engine.
 * @param[in] from Snapshot that must still equal current engine data.
 * @param[in] to Desired snapshot for post-write equality verification.
 * @param[in] target Managed category being changed.
 * @param[in] hook Optional before-write refusal hook passed to transition().
 * @return Transaction status; changed remains true after writes even when restored, to account for engine authoring metadata. rollbackComplete reports verified restoration.
 */
GroundwaterTransportResult commit(SWMM_Engine e, const GroundwaterTransportSnapshot &from,
                                  const GroundwaterTransportSnapshot &to,
                                  GroundwaterTransportTarget target,
                                  const std::function<bool(int)> &hook)
{
    GroundwaterTransportResult result;
    if (!editable(e)) {
        result.error = "Groundwater transport inputs are editable only before a run starts.";
        return result;
    }
    GroundwaterTransportSnapshot current;
    if (!readGroundwaterTransportSnapshot(e, &current, &result.error))
        return result;
    if (current != from) {
        result.error =
            "Groundwater inputs or species/time-series definitions changed. Preview again before applying or undoing.";
        return result;
    }
    if (from == to) {
        result.success = true;
        return result;
    }
    int writes = 0;
    const bool wrote = transition(e, from, to, target, hook, writes);
    result.changed = writes > 0;
    QString readError;
    if (wrote && readGroundwaterTransportSnapshot(e, &current, &readError) && current == to) {
        result.success = true;
        return result;
    }
    // Source rows are appended and initial quality preserves original keys and
    // order. Restore only the managed suffix/values; no clear-and-rebuild.
    bool restored = readGroundwaterTransportSnapshot(e, &current, &readError);
    int rollbackWrites = 0;
    if (restored)
        restored = transition(e, current, from, target, {}, rollbackWrites);
    GroundwaterTransportSnapshot check;
    restored = restored && readGroundwaterTransportSnapshot(e, &check, &readError) && check == from;
    result.changed = result.changed || rollbackWrites > 0 || !restored;
    result.rollbackComplete = restored;
    result.error =
        restored
            ? (result.changed
                   ? "The engine refused or changed the assignment. Managed rows were restored; the project is marked changed because engine authoring metadata may have changed."
                   : "The engine refused the assignment before changing managed rows.")
            : "The engine refused the assignment and restoration could not be verified. Reload the last saved model before further editing.";
    return result;
}
}
bool GroundwaterTransportSnapshot::operator==(const GroundwaterTransportSnapshot &other) const
{
    if (cellCount != other.cellCount || aquifers != other.aquifers || cellTags != other.cellTags ||
        activeCells != other.activeCells || quality != other.quality ||
        qualityFile != other.qualityFile || sources != other.sources || species != other.species ||
        options != other.options || timeSeries.keys() != other.timeSeries.keys())
        return false;
    // QPointF equality can be fuzzy; stale forcing detection must be exact.
    for (auto it = timeSeries.cbegin(); it != timeSeries.cend(); ++it) {
        const auto &a = it.value();
        const auto &b = other.timeSeries.value(it.key());
        if (a.size() != b.size())
            return false;
        for (int i = 0; i < a.size(); ++i)
            if (a[i].x() != b[i].x() || a[i].y() != b[i].y())
                return false;
    }
    return true;
}
QVector<TransportSpecies> groundwaterTransportSpecies(SWMM_Engine e, QString *error)
{
    if (error)
        error->clear();
    QVector<TransportSpecies> result;
    if (!e) {
        fail(error, "No groundwater model is available.");
        return result;
    }
    const bool quality = option(e, "IGNORE_QUALITY", false) != "YES";
    if (quality && option(e, "TRANSPORT_POLLUTANTS", true) == "YES") {
        const int count = swmm_pollutant_count(e);
        for (int i = 0; i < count; ++i) {
            const char *name = swmm_pollutant_id(e, i);
            int unit = -1;
            if (!name || swmm_pollutant_get_units(e, i, &unit) != SWMM_OK) {
                fail(error, "Unable to read pollutant identity or units.");
                return {};
            }
            TransportSpecies s;
            s.id = QString::fromUtf8(name);
            s.massSupported = unit >= 0 && unit <= 2;
            if (unit == 0) {
                s.nativeConcUnits = "mg/L";
                s.nativeMassRateUnits = "mg/s";
            } else if (unit == 1) {
                s.nativeConcUnits = "ug/L";
                s.nativeMassRateUnits = "ug/s";
            } else if (unit == 2) {
                s.nativeConcUnits = "count/L";
                s.nativeMassRateUnits = "count/s";
            }
            result.append(s);
        }
    }
    if (quality && option(e, "TRANSPORT_MSX", true) == "YES") {
        QVector<TransportSpecies> reactions;
        for (int i = 0; i < swmm_reaction_species_count(e); ++i) {
            char name[4096]{}, unit[4096]{};
            int wall = 0;
            double atol = 0, rtol = 0;
            if (swmm_reaction_species_get(e, i, name, sizeof name, &wall, unit, sizeof unit, &atol,
                                          &rtol) != SWMM_OK) {
                fail(error, "Unable to read reaction species.");
                return {};
            }
            if (!wall)
                reactions.append(
                    {QString::fromUtf8(name), QString::fromUtf8(unit), {}, false, false});
        }
        // Only aqueous species belong to groundwater; network WALL species remain available there.
        for (const auto &s : reactions) {
            bool duplicate = false;
            for (const auto &existing : result)
                if (existing.id == s.id)
                    duplicate = true;
            if (!duplicate)
                result.append(s);
        }
    }
    // Groundwater stores authored age directly in seconds. Surface output's
    // conversion to hours does not apply to groundwater initial/source rows.
    if (option(e, "WATER_AGE", false) == "YES" && option(e, "TRANSPORT_AGE", true) == "YES")
        result.append({"__WATER_AGE__", "s", {}, false, false});
    if (option(e, "HEAT_TRANSPORT", false) == "YES" &&
        option(e, "TRANSPORT_TEMPERATURE", true) == "YES")
        result.append({"__TEMPERATURE__", "degC", {}, false, true});
    return result;
}
bool readGroundwaterQualityRows(SWMM_Engine e, QVector<GroundwaterQualityRow> *out,
                                QString *error)
{
    if (error)
        error->clear();
    if (!e || !out)
        return fail(error, "No groundwater model is available.");
    const int qualities = swmm_gw_init_quality_count(e);
    if (qualities < 0)
        return fail(error, "Cannot read initial-quality rows.");
    QVector<GroundwaterQualityRow> rows;
    for (int i = 0; i < qualities; ++i) {
        GroundwaterQualityRow row;
        char tag[4096]{}, name[4096]{};
        if (swmm_gw_init_quality_get(e, i, &row.scope, tag, sizeof tag, &row.cell, &row.zone,
                                     &row.layer, name, sizeof name, &row.value) != SWMM_OK)
            return fail(error, "Cannot read initial-quality row.");
        row.tag = QString::fromUtf8(tag);
        row.species = QString::fromUtf8(name);
        rows.append(row);
    }
    *out = std::move(rows);
    return true;
}
bool writeGroundwaterQualityRow(SWMM_Engine e, const GroundwaterQualityRow &row)
{
    return swmm_gw_init_quality_set(e, row.scope, row.tag.toUtf8().constData(), row.cell, row.zone,
                                    row.layer, row.species.toUtf8().constData(),
                                    row.value) == SWMM_OK;
}
bool readGroundwaterSources(SWMM_Engine e, QVector<GroundwaterSourceRow> *out, QString *error)
{
    if (error)
        error->clear();
    if (!e || !out)
        return fail(error, "No groundwater model is available.");
    const int sources = swmm_gw_source_count(e);
    if (sources < 0)
        return fail(error, "Cannot read groundwater sources.");
    QVector<GroundwaterSourceRow> rows;
    for (int i = 0; i < sources; ++i) {
        GroundwaterSourceRow row;
        char name[4096]{}, tag[4096]{}, series[4096]{};
        if (swmm_gw_source_get(e, i, name, sizeof name, &row.scope, tag, sizeof tag, &row.cell,
                               &row.flow, series, sizeof series) != SWMM_OK ||
            swmm_gw_source_scale_get(e, i, &row.scale) != SWMM_OK)
            return fail(error, "Cannot read groundwater source or scale.");
        int byXy = 0;
        if (swmm_gw_source_xy_get(e, i, &byXy, &row.x, &row.y) != SWMM_OK)
            return fail(error, "Cannot read groundwater source location.");
        row.byXy = byXy != 0;
        row.name = QString::fromUtf8(name);
        row.tag = QString::fromUtf8(tag);
        row.series = QString::fromUtf8(series);
        const int terms = swmm_gw_source_species_count(e, i);
        if (terms < 0)
            return fail(error, "Cannot read source species terms.");
        for (int t = 0; t < terms; ++t) {
            GroundwaterSpeciesTerm term;
            char speciesName[4096]{}, kind[64]{}, ts[4096]{};
            if (swmm_gw_source_species_get(e, i, t, speciesName, sizeof speciesName, kind,
                                           sizeof kind, &term.value, ts, sizeof ts) != SWMM_OK)
                return fail(error, "Cannot read source species term.");
            term.species = QString::fromUtf8(speciesName);
            term.kind = QString::fromUtf8(kind);
            term.series = QString::fromUtf8(ts);
            row.terms.append(term);
        }
        rows.append(row);
    }
    *out = std::move(rows);
    return true;
}
bool writeGroundwaterSource(SWMM_Engine e, int index, const GroundwaterSourceRow &row,
                            const std::function<bool()> &allowed, int *writes)
{
    const auto step = [&](auto &&call) {
        if ((allowed && !allowed()) || call() != SWMM_OK)
            return false;
        if (writes)
            ++*writes;
        return true;
    };
    // swmm_gw_source_set clears an XY location, so an XY row is placed again right after it.
    if (!step([&] {
            return swmm_gw_source_set(e, row.name.toUtf8().constData(), row.scope,
                                      row.tag.toUtf8().constData(),
                                      row.byXy ? std::max(row.cell, 0) : row.cell, row.flow,
                                      row.series.toUtf8().constData());
        }) ||
        (row.byXy && !step([&] { return swmm_gw_source_xy_set(e, index, row.x, row.y); })) ||
        !step([&] { return swmm_gw_source_scale_set(e, index, row.scale); }))
        return false;
    for (const auto &term : row.terms)
        if (!step([&] {
                return swmm_gw_source_species_set(e, index, term.species.toUtf8().constData(),
                                                  term.kind.toUtf8().constData(), term.value,
                                                  term.series.toUtf8().constData());
            }))
            return false;
    return true;
}
bool readGroundwaterTransportSnapshot(SWMM_Engine e, GroundwaterTransportSnapshot *out,
                                      QString *error)
{
    if (error)
        error->clear();
    if (!e || !out)
        return fail(error, "No groundwater model is available.");
    GroundwaterTransportSnapshot result;
    if (swmm_2d_cell_count(e, &result.cellCount) != SWMM_OK)
        return fail(error, "Cannot read the groundwater cell count.");
    QString readError;
    if (!readAquiferSnapshot(e, &result.aquifers, &readError))
        return fail(error, readError);
    result.cellTags.reserve(result.cellCount);
    for (int cell = 0; cell < result.cellCount; ++cell) {
        char tag[4096]{};
        if (swmm_2d_get_triangle_tag(e, cell, tag, sizeof tag) != SWMM_OK)
            return fail(error, "Cannot read target cell tags.");
        result.cellTags.append(QString::fromUtf8(tag));
    }
    result.activeCells = activeCellsFor(result.aquifers, result.cellTags);
    result.species = groundwaterTransportSpecies(e, &readError);
    if (!readError.isEmpty())
        return fail(error, readError);
    for (const auto &key : {"TRANSPORT_POLLUTANTS", "TRANSPORT_MSX", "TRANSPORT_AGE",
                            "TRANSPORT_TEMPERATURE", "DISPERSION", "CONDUCTION", "THERMAL_MIXING",
                            "SURFACE_THERMAL_BC", "DEEP_THERMAL_BC", "C_DIFF"}) {
        bool ok = false;
        result.options[key] = option(e, key, true, &ok);
        if (!ok)
            return fail(error,
                        "Cannot read groundwater transport option " + QString::fromLatin1(key));
    }
    bool layeredSupported = false;
    const auto chemistry = option(e, "UNSAT_TRANSPORT", true, &layeredSupported);
    if (layeredSupported)
        result.options["UNSAT_TRANSPORT"] = chemistry;
    for (const auto &key : {"IGNORE_QUALITY", "WATER_AGE", "HEAT_TRANSPORT"}) {
        bool ok = false;
        result.options[QStringLiteral("GLOBAL:") + key] = option(e, key, false, &ok);
        if (!ok)
            return fail(error, "Cannot read global transport option " + QString::fromLatin1(key));
    }
    char path[32768]{};
    if (swmm_gw_init_quality_file_get(e, path, sizeof path) != SWMM_OK)
        return fail(error, "Cannot read initial-quality FILE reference.");
    result.qualityFile = QString::fromUtf8(path);
    if (!readGroundwaterQualityRows(e, &result.quality, error) ||
        !readGroundwaterSources(e, &result.sources, error))
        return false;
    const int tables = swmm_table_count(e);
    if (tables < 0)
        return fail(error, "Cannot read time-series catalog.");
    for (int i = 0; i < tables; ++i) {
        int type = -1;
        if (swmm_table_get_type(e, i, &type) != SWMM_OK)
            return fail(error, "Cannot read table type.");
        if (type != 0)
            continue;
        const char *name = swmm_table_id(e, i);
        int count = 0;
        if (!name || swmm_table_get_point_count(e, i, &count) != SWMM_OK || count < 0 ||
            count > 1000000)
            return fail(error, "Cannot read bounded time-series samples.");
        QVector<QPointF> points;
        points.reserve(count);
        for (int p = 0; p < count; ++p) {
            double x = 0, y = 0;
            if (swmm_table_get_point(e, i, p, &x, &y) != SWMM_OK)
                return fail(error, "Cannot read time-series point.");
            points.append({x, y});
        }
        result.timeSeries[QString::fromUtf8(name)] = points;
    }
    *out = std::move(result);
    return true;
}
GroundwaterTransportPreview previewGroundwaterTransport(const GroundwaterTransportRequest &r,
                                                        std::function<bool()> cancelled)
{
    GroundwaterTransportPreview p;
    p.before = r.before;
    p.after = r.before;
    p.target = r.target;
    auto reject = [&](const QString &error) {
        p.after = p.before;
        p.cells.clear();
        p.error = error;
        return p;
    };
    if (cancelled && cancelled())
        return reject("Canceled.");
    if (r.target == GroundwaterTransportTarget::PointSources) {
        // Phase 3b: one source per point feature, at its cell, with its own flow and terms.
        if (r.points.isEmpty())
            return reject("No point features fall in the assignment scope.");
        if (!r.flowSeries.isEmpty())
            return reject(
                "Point sources take their flow from a feature field; choose a constant flow.");
        QSet<QString> names;
        for (const auto &row : p.before.sources)
            names.insert(row.name);
        static const QRegularExpression unsafe(QStringLiteral("[\\s\\\";\\[\\]]"));
        for (const auto &point : r.points) {
            if (cancelled && cancelled())
                return reject("Canceled.");
            GroundwaterSourceRow row = point;
            row.scope = 2;
            row.tag.clear();
            row.scale = 1;
            row.series.clear();
            if (!row.byXy) // the engine reports no coordinates for a CELL row
                row.x = row.y = 0;
            if (row.cell < 0 || row.cell >= r.before.cellCount ||
                r.before.activeCells.size() != r.before.cellCount ||
                !r.before.activeCells[row.cell])
                return reject(QString("Point source %1 lies in cell %2, which has no active "
                                      "authored aquifer.")
                                  .arg(row.name)
                                  .arg(row.cell + 1));
            QString base = row.name;
            base.replace(unsafe, QStringLiteral("_"));
            base = base.isEmpty() ? QStringLiteral("Point") : base.left(54);
            row.name = base;
            int suffix = 2;
            while (names.contains(row.name))
                row.name = base + "_" + QString::number(suffix++);
            names.insert(row.name);
            const QString error = sourceError(r.before, row);
            if (!error.isEmpty())
                return reject(QString("Point source %1: %2").arg(row.name, error));
            p.after.sources.append(row);
            p.cells.append(row.cell);
        }
        return p;
    }
    if (r.cells.isEmpty() || r.cells.size() != r.values.size())
        return reject("Select cells and provide one value per cell.");
    if (r.target != GroundwaterTransportTarget::InitialQuality &&
        r.target != GroundwaterTransportTarget::Source)
        return reject("Unknown groundwater transport target.");
    if (r.target == GroundwaterTransportTarget::InitialQuality && (!r.before.qualityFile.isEmpty()))
        return reject(
            "Initial-quality rows are linked to a FILE source. Edit that source before assigning cell values.");
    const auto *metadata = species(r.before, r.species);
    if (r.target == GroundwaterTransportTarget::InitialQuality) {
        if (r.zone < 0 || r.zone > 2)
            return reject("Choose a saturated, unsaturated or soil-layer initial value.");
        if (r.zone == 2 && (r.before.options.value("UNSAT_TRANSPORT") != "LAYERED" || r.layer < 1))
            return reject(
                "Enable separate soil-layer chemistry in Groundwater Options before assigning a layer value.");
        if (!metadata || metadata->nativeConcUnits.isEmpty())
            return reject("Choose an enabled species with declared concentration units.");
    }
    QSet<int> seen;
    QVector<int> valid;
    for (int i = 0; i < r.cells.size(); ++i) {
        if (cancelled && cancelled())
            return reject("Canceled.");
        if (r.cells[i] < 0 || r.cells[i] >= r.before.cellCount || seen.contains(r.cells[i]))
            return reject("A target cell is out of range or repeated.");
        seen.insert(r.cells[i]);
        if (std::isnan(r.values[i]) && r.skipNoData) {
            p.skippedCells.append(r.cells[i]);
            continue;
        }
        if (!std::isfinite(r.values[i]))
            return reject("A target value is nonfinite. Select an explicit NoData policy.");
        if (r.before.activeCells.size() != r.before.cellCount || !r.before.activeCells[r.cells[i]])
            return reject(
                "A selected cell has no active authored aquifer. Define aquifer properties before assigning transport.");
        if (r.target == GroundwaterTransportTarget::InitialQuality && r.zone == 2) {
            if (!validLayer(r.before, r.cells[i], r.layer))
                return reject(
                    "Each selected cell must use a SIGMA column containing the requested soil layer.");
        }
        valid.append(i);
    }
    if (valid.isEmpty())
        return reject("No target cells have usable source values.");
    if (r.target == GroundwaterTransportTarget::InitialQuality) {
        QHash<int, int> targetRows;
        for (int i = 0; i < p.after.quality.size(); ++i) {
            if (cancelled && cancelled())
                return reject("Canceled.");
            const auto &row = p.after.quality[i];
            if (row.scope == 2 && row.zone == r.zone && row.layer == (r.zone == 2 ? r.layer : -1) &&
                row.species == r.species)
                targetRows[row.cell] = targetRows.contains(row.cell) ? -2 : i;
        }
        for (int i : valid) {
            if (cancelled && cancelled())
                return reject("Canceled.");
            if (r.values[i] < 0 && !signedInitialValue(r.species))
                return reject("This species does not accept negative initial concentrations.");
            GroundwaterQualityRow row;
            row.scope = 2;
            row.cell = r.cells[i];
            row.zone = r.zone;
            row.layer = r.zone == 2 ? r.layer : -1;
            row.species = r.species;
            row.value = r.values[i];
            const int match = targetRows.value(row.cell, -1);
            if (match == -2)
                return reject(
                    "Duplicate authored initial-quality keys must be resolved before assignment.");
            if (match < 0) {
                targetRows[row.cell] = p.after.quality.size();
                p.after.quality.append(row);
            } else if (p.after.quality[match].value == row.value)
                continue;
            else
                p.after.quality[match] = row;
            p.cells.append(row.cell);
        }
    } else {
        static const QRegularExpression namePattern(QStringLiteral("^[^\\s\\\";\\[\\]]+$"));
        if (r.sourceName.size() > 60 || !namePattern.match(r.sourceName).hasMatch())
            return reject(
                "Use a nonempty source name without whitespace, quotes or section delimiters (maximum 60 characters).");
        if (r.distribution != GroundwaterSourceDistribution::PerCell &&
            r.distribution != GroundwaterSourceDistribution::RegionTotal)
            return reject("Unknown source distribution.");
        const bool total = r.distribution == GroundwaterSourceDistribution::RegionTotal;
        double area = 0;
        if (total) {
            if (r.areaWeights.size() != r.cells.size())
                return reject("Region-total sources require one positive cell area per selection.");
            for (int i : valid) {
                if (cancelled && cancelled())
                    return reject("Canceled.");
                if (!std::isfinite(r.areaWeights[i]) || r.areaWeights[i] <= 0 ||
                    r.values[i] != r.values[valid.front()])
                    return reject(
                        "Region-total sources require a single total flow and positive finite cell areas.");
                area += r.areaWeights[i];
            }
            if (!std::isfinite(area) || area <= 0)
                return reject("The selected total area is not finite and positive.");
        }
        GroundwaterSourceRow common;
        common.name = r.sourceName;
        common.cell = r.cells[valid.front()];
        common.flow = r.values[valid.front()];
        common.series = r.flowSeries;
        common.terms = r.terms;
        const QString commonError = sourceError(r.before, common);
        if (!commonError.isEmpty())
            return reject(commonError);
        const auto seriesNonzero = [&](const QString &name) {
            for (const auto &point : r.before.timeSeries.value(name))
                if (point.y() != 0)
                    return true;
            return false;
        };
        bool massNonzero = false;
        for (const auto &term : r.terms)
            if (term.kind == "MASS" &&
                (term.series.isEmpty() ? term.value != 0 : seriesNonzero(term.series)))
                massNonzero = true;
        const bool flowSeriesNonzero = !r.flowSeries.isEmpty() && seriesNonzero(r.flowSeries);
        QSet<QString> names;
        for (const auto &row : p.before.sources) {
            if (cancelled && cancelled())
                return reject("Canceled.");
            names.insert(row.name);
        }
        if (!r.tag.isEmpty()) {
            // Phase 3b: one TAG source carries the total; the engine area-weights it over the
            // tag's active cells, so the selected cells are tagged for it.
            if (!total)
                return reject("A TAG source carries one total flow; choose the total across "
                              "selected cells.");
            if (!validName(r.tag))
                return reject("Use a tag without whitespace, quotes or section delimiters "
                              "(maximum 60 characters).");
            QSet<int> scope;
            for (int i : valid)
                scope.insert(r.cells[i]);
            int outside = 0;
            QStringList leaving;
            for (int c = 0; c < r.before.cellTags.size(); ++c) {
                const QString &old = r.before.cellTags[c];
                if (old == r.tag && !scope.contains(c))
                    ++outside;
                else if (scope.contains(c) && !old.isEmpty() && old != r.tag &&
                         !leaving.contains(old))
                    leaving << old;
            }
            if (outside)
                return reject(QString("Tag %1 is also carried by %2 cell(s) outside the "
                                      "selection; the TAG source would reach them too. Choose a "
                                      "new tag.")
                                  .arg(r.tag)
                                  .arg(outside));
            if (!leaving.isEmpty() && !r.allowRetag)
                return reject(QString("Selected cells carry other tags (%1). Allow retagging to "
                                      "move them, or write CELL rows.")
                                  .arg(leaving.join(", ")));
            const QString orphan = orphanedTagReason(
                r.before.cellTags, QVector<int>(scope.cbegin(), scope.cend()), r.tag, r.tagUsage);
            if (!orphan.isEmpty())
                return reject("One TAG source cannot be written: " + orphan + ".");
            for (int c : scope)
                p.after.cellTags[c] = r.tag;
            p.after.activeCells = activeCellsFor(p.after.aquifers, p.after.cellTags);
            for (int c : scope)
                if (!p.after.activeCells[c])
                    return reject("Retagging would leave a selected cell without an active "
                                  "aquifer.");
            if (!massNonzero && (r.flowSeries.isEmpty() ? common.flow == 0 : !flowSeriesNonzero))
                return reject("The source adds no water or species mass.");
            GroundwaterSourceRow row = common;
            row.scope = 1;
            row.tag = r.tag;
            row.cell = -1;
            row.scale = 1;
            row.name = r.sourceName;
            int suffix = 2;
            while (names.contains(row.name))
                row.name = r.sourceName + "_" + QString::number(suffix++);
            p.after.sources.append(row);
            for (int i : valid)
                p.cells.append(r.cells[i]);
            return p;
        }
        for (int i : valid) {
            if (cancelled && cancelled())
                return reject("Canceled.");
            if (!massNonzero && (r.flowSeries.isEmpty() ? r.values[i] == 0 : !flowSeriesNonzero))
                continue;
            GroundwaterSourceRow row;
            row.cell = r.cells[i];
            row.flow = r.values[i];
            row.scale = total ? r.areaWeights[i] / area : 1;
            row.series = r.flowSeries;
            row.terms = r.terms;
            const QString base = r.sourceName + "_cell_" + QString::number(row.cell + 1);
            row.name = base;
            int suffix = 2;
            while (names.contains(row.name))
                row.name = base + "_" + QString::number(suffix++);
            names.insert(row.name);
            p.after.sources.append(row);
            p.cells.append(row.cell);
        }
    }
    return p;
}
namespace
{
/**
 * @brief Revalidate a possibly caller-modified preview before allowing application.
 * @param[in] p Preview whose metadata and untouched category must match before.
 * @return Empty for a valid bounded edit, or a diagnostic for injected metadata changes, altered row keys or invalid sources/values.
 */
QString previewError(const GroundwaterTransportPreview &p)
{
    if (!p.error.isEmpty())
        return p.error;
    auto metadata = p.after;
    metadata.quality = p.before.quality;
    metadata.sources = p.before.sources;
    const bool tagSource = p.target == GroundwaterTransportTarget::Source &&
                           p.after.sources.size() == p.before.sources.size() + 1 &&
                           p.after.sources.last().scope == 1;
    if (tagSource) { // checked below: only the TAG source's own tag may change
        metadata.cellTags = p.before.cellTags;
        metadata.activeCells = p.before.activeCells;
    }
    if (metadata != p.before)
        return "The preview contains changes outside the selected transport inputs.";
    if (p.target == GroundwaterTransportTarget::InitialQuality) {
        if (p.after.sources != p.before.sources || p.after.quality.size() < p.before.quality.size())
            return "Invalid initial-quality preview.";
        for (int i = 0; i < p.after.quality.size(); ++i) {
            const auto &row = p.after.quality[i];
            if (i < p.before.quality.size() && row == p.before.quality[i])
                continue;
            if (i < p.before.quality.size() && !sameKey(row, p.before.quality[i]))
                return "Initial-quality row identity changed in preview.";
            const auto *s = species(p.before, row.species);
            if (!p.before.qualityFile.isEmpty() || row.scope != 2 || row.cell < 0 ||
                row.cell >= p.before.cellCount ||
                p.before.activeCells.size() != p.before.cellCount ||
                !p.before.activeCells[row.cell] ||
                ((row.zone == 2) ? !validLayer(p.before, row.cell, row.layer)
                                 : ((row.zone != 0 && row.zone != 1) || row.layer != -1)) ||
                !s || s->nativeConcUnits.isEmpty() || !std::isfinite(row.value) ||
                (!signedInitialValue(row.species) && row.value < 0))
                return "Invalid initial-quality cell, zone, species or value in preview.";
        }
    } else if (p.target == GroundwaterTransportTarget::Source) {
        if (p.after.quality != p.before.quality || p.after.sources.size() < p.before.sources.size())
            return "Invalid source preview.";
        QSet<QString> names;
        for (int i = 0; i < p.before.sources.size(); ++i) {
            if (p.before.sources[i] != p.after.sources[i])
                return "Existing sources cannot be replaced by an assignment.";
            names.insert(p.before.sources[i].name);
        }
        const int first = p.before.sources.size();
        if (tagSource) {
            const auto &row = p.after.sources[first];
            if (row.tag.isEmpty() || !validName(row.tag) || names.contains(row.name) ||
                row.scale != 1 || p.after.cellTags.size() != p.before.cellTags.size() ||
                p.after.activeCells != activeCellsFor(p.after.aquifers, p.after.cellTags))
                return "Invalid TAG source in preview.";
            int member = -1;
            for (int c = 0; c < p.after.cellTags.size(); ++c) {
                if (p.after.cellTags[c] != p.before.cellTags[c] && p.after.cellTags[c] != row.tag)
                    return "The preview changes unrelated cell tags.";
                if (p.after.cellTags[c] == row.tag) {
                    if (!p.after.activeCells[c])
                        return "A TAG source cell has no active aquifer.";
                    member = member < 0 ? c : member;
                }
            }
            if (member < 0)
                return "The TAG source has no cells.";
            auto check = row; // reuse the cell-source checks for flow, series and terms
            check.scope = 2;
            check.cell = member;
            return sourceError(p.before, check);
        }
        if (first < p.after.sources.size()) {
            const auto error = sourceError(p.before, p.after.sources[first]);
            if (!error.isEmpty())
                return error;
        }
        for (int i = first; i < p.after.sources.size(); ++i) {
            const auto &row = p.after.sources[i];
            const auto &common = p.after.sources[first];
            if (row.scope != 2 || row.cell < 0 || row.cell >= p.before.cellCount ||
                p.before.activeCells.size() != p.before.cellCount ||
                !p.before.activeCells[row.cell] || row.name.isEmpty() || names.contains(row.name) ||
                !std::isfinite(row.flow) || !std::isfinite(row.scale) || row.scale < 0 ||
                row.series != common.series || row.terms != common.terms)
                return "Invalid or inconsistent cell sources in preview.";
            names.insert(row.name);
        }
    } else if (p.target == GroundwaterTransportTarget::PointSources) {
        if (p.after.quality != p.before.quality || p.after.sources.size() <= p.before.sources.size())
            return "Invalid point-source preview.";
        QSet<QString> names;
        for (int i = 0; i < p.before.sources.size(); ++i) {
            if (p.before.sources[i] != p.after.sources[i])
                return "Existing sources cannot be replaced by an assignment.";
            names.insert(p.before.sources[i].name);
        }
        for (int i = p.before.sources.size(); i < p.after.sources.size(); ++i) {
            const auto &row = p.after.sources[i];
            if (names.contains(row.name) || row.scale != 1 || !row.series.isEmpty() ||
                p.before.activeCells.size() != p.before.cellCount || row.cell < 0 ||
                row.cell >= p.before.cellCount || !p.before.activeCells[row.cell])
                return "Invalid point source in preview.";
            const auto error = sourceError(p.before, row);
            if (!error.isEmpty())
                return error;
            names.insert(row.name);
        }
    } else
        return "Unknown transport target.";
    return {};
}
}
GroundwaterTransportResult applyGroundwaterTransport(SWMM_Engine e,
                                                     const GroundwaterTransportPreview &p,
                                                     std::function<bool(int)> hook)
{
    const QString error = previewError(p);
    if (!error.isEmpty())
        return {false, false, true, error};
    return commit(e, p.before, p.after, p.target, hook);
}
GroundwaterTransportResult undoGroundwaterTransport(SWMM_Engine e,
                                                    const GroundwaterTransportPreview &p)
{
    const QString error = previewError(p);
    if (!error.isEmpty())
        return {false, false, true, error};
    return commit(e, p.after, p.before, p.target, {});
}
}
