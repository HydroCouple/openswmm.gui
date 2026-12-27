/**
 * @file      comparisonplotmodel.cpp
 * @brief     Holds three things: - A list of `RunSource` records (one per loaded run / observed
 *            dataset).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "plot/comparisonplotmodel.h"
#include "plot/reportseries.h"

#include <QFileInfo>
#include <QHash>

#include <algorithm>
#include <cmath>
#include <limits>

namespace openswmmvis::plot
{

ComparisonPlotModel::ComparisonPlotModel(QObject *parent) : QObject(parent) {}

ComparisonPlotModel::~ComparisonPlotModel() = default;

int ComparisonPlotModel::addRunSource(RunSource src)
{
    if (src.label.isEmpty() && src.layer)
        src.label = src.layer->scenarioName();
    // Fall back to the output name (file name portion of the persistence
    // key) so runs without a user-set scenario name still show a real
    // label in the series tree instead of a blank entry.
    if (src.label.isEmpty() && src.layer)
        src.label = QFileInfo(src.layer->persistenceKey()).fileName();

    m_runs.push_back(std::move(src));
    const int idx = m_runs.size() - 1;

    // First run becomes the default baseline.
    if (m_baselineIdx < 0)
        m_baselineIdx = idx;

    emit runSourceAdded(idx);
    return idx;
}

void ComparisonPlotModel::removeRunSource(int runIndex)
{
    if (runIndex < 0 || runIndex >= m_runs.size())
        return;

    // Drop any series referencing this run; shift run indices on the rest.
    bool pairsTouched = false;
    for (int i = m_specs.size() - 1; i >= 0; --i) {
        if (m_specs[i].runIndex == runIndex) {
            m_specs.removeAt(i);
            // Phase 5 — keep the 1v1 pair list aligned with spec indices.
            pairsTouched |= fixupPairsAfterSeriesRemoval_(i);
            emit seriesRemoved(i);
        } else if (m_specs[i].runIndex > runIndex) {
            --m_specs[i].runIndex;
        }
    }

    m_runs.removeAt(runIndex);
    if (m_baselineIdx == runIndex)
        m_baselineIdx = m_runs.isEmpty() ? -1 : 0;
    else if (m_baselineIdx > runIndex)
        --m_baselineIdx;

    deriveRows_();
    emit runSourceRemoved(runIndex);
    if (m_baselineIdx >= 0)
        emit baselineChanged(m_baselineIdx);
    emit rowsChanged();
    if (pairsTouched)
        emit pairsChanged();
}

int ComparisonPlotModel::findRunByLayer(const IRunLayer *layer) const
{
    if (!layer)
        return -1;
    for (int i = 0; i < m_runs.size(); ++i) {
        if (m_runs[i].layer.get() == layer)
            return i;
    }
    return -1;
}

void ComparisonPlotModel::setBaseline(int runIndex)
{
    if (runIndex < -1 || runIndex >= m_runs.size())
        return;
    if (runIndex == m_baselineIdx)
        return;
    m_baselineIdx = runIndex;
    emit baselineChanged(m_baselineIdx);
}

int ComparisonPlotModel::addSeries(SeriesSpec spec)
{
    // Auto-style cycle: if the spec carries the default style, assign one
    // from the run's cycle position.
    if (spec.style.color == SeriesStyle{}.color && spec.runIndex >= 0 &&
        spec.runIndex < m_runs.size()) {
        RunSource &run = m_runs[spec.runIndex];
        spec.style = defaultStyleForCycle(run.cycleSeed++);
    }

    m_specs.push_back(std::move(spec));
    const int idx = m_specs.size() - 1;
    deriveRows_();
    emit seriesAdded(idx);
    emit rowsChanged();
    return idx;
}

int ComparisonPlotModel::addSeriesBatch(QVector<SeriesSpec> specs)
{
    if (specs.isEmpty())
        return 0;
    for (auto &spec : specs) {
        if (spec.style.color == SeriesStyle{}.color && spec.runIndex >= 0 &&
            spec.runIndex < m_runs.size())
            spec.style = defaultStyleForCycle(m_runs[spec.runIndex].cycleSeed++);
        m_specs.push_back(std::move(spec));
    }
    deriveRows_();
    emit seriesBatchAdded();
    emit rowsChanged();
    return specs.size();
}

QVector<SeriesData> ComparisonPlotModel::resolveAllSeries(const QVector<int> &firstPeriods) const
{
    QVector<SeriesData> out(m_specs.size());
    QVector<QVector<SeriesRequest>> requests(m_runs.size());
    QVector<QVector<int>> indices(m_runs.size());
    for (int i = 0; i < m_specs.size(); ++i) {
        const auto &s = m_specs[i];
        if (!s.isValid() || s.runIndex >= m_runs.size() || !m_runs[s.runIndex].layer) {
            out[i].firstPeriod = firstPeriods.value(i, 0);
            resolveSeries(i, out[i]);
            continue;
        }
        requests[s.runIndex].append({s.objectRef, s.descriptor(), firstPeriods.value(i, 0)});
        indices[s.runIndex].append(i);
    }
    for (int r = 0; r < m_runs.size(); ++r) {
        if (requests[r].isEmpty())
            continue;
        QVector<SeriesData> data;
        m_runs[r].layer->getSeriesBatch(requests[r], data);
        for (int k = 0; k < indices[r].size(); ++k)
            if (k < data.size())
                out[indices[r][k]] = std::move(data[k]);
    }
    return out;
}

void ComparisonPlotModel::removeSeries(int seriesIndex)
{
    if (seriesIndex < 0 || seriesIndex >= m_specs.size())
        return;
    m_specs.removeAt(seriesIndex);
    const bool pairsTouched = fixupPairsAfterSeriesRemoval_(seriesIndex);
    deriveRows_();
    emit seriesRemoved(seriesIndex);
    emit rowsChanged();
    if (pairsTouched)
        emit pairsChanged();
}

// ---------------------------------------------------------------------------
// Phase 5 — 1v1 comparison pairs (COMPARISON_PLOT_1V1_AND_TREE_PLAN)
// ---------------------------------------------------------------------------

int ComparisonPlotModel::addPair(ComparisonPair pair)
{
    const auto validIdx = [this](int i) { return i >= 0 && i < m_specs.size(); };
    if (!validIdx(pair.xSeriesIndex) || !validIdx(pair.ySeriesIndex))
        return -1;
    if (pair.xSeriesIndex == pair.ySeriesIndex)
        return -1;
    // Same descriptor = same chart row; cross-attribute (or cross-
    // species — TSS vs Lead) scatters would mix units on one axis pair.
    if (m_specs[pair.xSeriesIndex].descriptor() != m_specs[pair.ySeriesIndex].descriptor())
        return -1;
    if (m_pairs.contains(pair))
        return -1;

    m_pairs.push_back(pair);
    emit pairsChanged();
    return m_pairs.size() - 1;
}

void ComparisonPlotModel::removePair(int pairIndex)
{
    if (pairIndex < 0 || pairIndex >= m_pairs.size())
        return;
    m_pairs.removeAt(pairIndex);
    emit pairsChanged();
}

void ComparisonPlotModel::clearPairs()
{
    if (m_pairs.isEmpty())
        return;
    m_pairs.clear();
    emit pairsChanged();
}

bool ComparisonPlotModel::fixupPairsAfterSeriesRemoval_(int seriesIndex)
{
    bool changed = false;
    for (int i = m_pairs.size() - 1; i >= 0; --i) {
        ComparisonPair &p = m_pairs[i];
        if (p.xSeriesIndex == seriesIndex || p.ySeriesIndex == seriesIndex) {
            m_pairs.removeAt(i);
            changed = true;
            continue;
        }
        if (p.xSeriesIndex > seriesIndex) {
            --p.xSeriesIndex;
            changed = true;
        }
        if (p.ySeriesIndex > seriesIndex) {
            --p.ySeriesIndex;
            changed = true;
        }
    }
    return changed;
}

void ComparisonPlotModel::updateStyle(int seriesIndex, const SeriesStyle &style)
{
    if (seriesIndex < 0 || seriesIndex >= m_specs.size())
        return;
    m_specs[seriesIndex].style = style;
    emit styleChanged(seriesIndex);
}

void ComparisonPlotModel::updateLegendOverride(int seriesIndex, const QString &legendOverride)
{
    if (seriesIndex < 0 || seriesIndex >= m_specs.size())
        return;
    if (m_specs[seriesIndex].legendOverride == legendOverride)
        return;
    m_specs[seriesIndex].legendOverride = legendOverride;
    // Reuse styleChanged so chart rows rebuild their QLineSeries names
    // without adding a parallel signal path through the dialog.
    emit styleChanged(seriesIndex);
}

void ComparisonPlotModel::rebuildRows()
{
    deriveRows_();
    emit rowsChanged();
}

void ComparisonPlotModel::setStackParts(bool on)
{
    if (m_stackParts == on)
        return;
    m_stackParts = on;
    rebuildRows();
}

void ComparisonPlotModel::stackSeries(QVector<SeriesData> &series) const
{
    for (const AttributeRow &row : m_rows) {
        if (!row.stacked)
            continue;
        std::vector<double> sum;
        for (int s : row.seriesIndices) {
            const SeriesSpec &spec = m_specs[s];
            SeriesData &data = series[s];
            if (spec.variableKey == row.variableKey || !spec.style.showLine || !data.ok)
                continue;
            sum.resize(data.values.size(), 0.0);
            for (std::size_t i = 0; i < sum.size(); ++i)
                data.values[i] = sum[i] += data.values[i];
        }
    }
}

void ComparisonPlotModel::deriveRows_()
{
    // Preserve insertion order: rows are listed in the order each attribute
    // first appears in m_specs.
    QVector<AttributeRow> rows;
    // Y2b-2: rows key on (attribute, species) — every species gets its
    // own chart row, and a species key can never collide with a fixed
    // attribute's (species specs carry attribute == Unknown). 2D catalog
    // variables key the same way, prefixed so a variable key cannot
    // collide with a species name.
    QHash<QPair<int, QString>, int> rowIndexByKey;

    // Stacked parts share a row per run, object and total.
    const auto stackKey = [this](const SeriesSpec &spec) {
        const QString whole = m_stackParts ? reportseries::wholeOf(spec.variableKey) : QString();
        return whole.isEmpty() ? QString()
                               : QStringLiteral("\x1Fstack:%1:%2:")
                                         .arg(spec.runIndex)
                                         .arg(int(spec.objectRef.kind)) +
                                     spec.objectRef.name + QLatin1Char(':') + whole;
    };
    QHash<QString, int> partCount;
    for (const SeriesSpec &spec : std::as_const(m_specs))
        if (spec.isValid() && reportseries::wholeOf(spec.variableKey) != spec.variableKey)
            ++partCount[stackKey(spec)];

    for (int s = 0; s < m_specs.size(); ++s) {
        const SeriesSpec &spec = m_specs[s];
        if (!spec.isValid())
            continue;

        const QString stack = stackKey(spec);
        const bool stacked = !stack.isEmpty() && partCount.value(stack) > 1;
        const QPair<int, QString> key(
            static_cast<int>(spec.attribute),
            stacked                          ? stack
            : !spec.observationKey.isEmpty() ? QStringLiteral("\x1Fobs:") + spec.observationKey
            : spec.variableKey.isEmpty()     ? spec.species
                                             : QStringLiteral("\x1Fvar:") + spec.variableKey);
        int r;
        if (rowIndexByKey.contains(key)) {
            r = rowIndexByKey.value(key);
        } else {
            AttributeRow row;
            row.attribute = spec.attribute;
            row.species = spec.species;
            row.variableKey = spec.variableKey;
            row.variableLabel = spec.variableLabel;
            row.variableUnits = spec.variableUnits;
            if (stacked) {
                row.stacked = true;
                row.variableKey = reportseries::wholeOf(spec.variableKey);
                row.variableLabel =
                    reportseries::descriptor(reportseries::parseKey(row.variableKey), {})
                        .variableLabel;
            }
            row.observationKey = spec.observationKey;
            row.observationLabel = spec.observationLabel;
            row.observationUnits = spec.observationUnits;
            const bool hasRun =
                spec.runIndex >= 0 && spec.runIndex < m_runs.size() && m_runs[spec.runIndex].layer;
            row.unitSystem = hasRun ? m_runs[spec.runIndex].layer->unitSystem() : UnitSystem::US;
            row.flowUnits = hasRun ? m_runs[spec.runIndex].layer->flowUnits() : -1;
            row.unitsLabel =
                spec.descriptor().unitLabel(row.unitSystem, QStringLiteral("mg/L"), row.flowUnits);
            row.ymin = std::numeric_limits<double>::infinity();
            row.ymax = -std::numeric_limits<double>::infinity();
            rows.push_back(std::move(row));
            r = rows.size() - 1;
            rowIndexByKey.insert(key, r);
        }
        rows[r].seriesIndices.push_back(s);
    }

    for (AttributeRow &row : rows)
        if (row.stacked)
            std::stable_partition(row.seriesIndices.begin(), row.seriesIndices.end(),
                                  [&](int s) { return m_specs[s].variableKey != row.variableKey; });

    // Sanitize empty axis ranges → [0, 1] so views don't see infinities.
    for (AttributeRow &row : rows) {
        if (!std::isfinite(row.ymin) || !std::isfinite(row.ymax) || row.ymin > row.ymax) {
            row.ymin = 0.0;
            row.ymax = 1.0;
        }
    }

    m_rows = std::move(rows);
}

void ComparisonPlotModel::resolveSeries(int seriesIndex, SeriesData &out) const
{
    out.ok = false;
    out.errorMessage.clear();
    out.timesJulian.clear();
    out.values.clear();
    out.periodCount = 0; // out.firstPeriod is the caller's cursor — keep it

    if (seriesIndex < 0 || seriesIndex >= m_specs.size()) {
        out.errorMessage = QStringLiteral("Series index out of range");
        return;
    }
    const SeriesSpec &spec = m_specs.at(seriesIndex);
    if (!spec.isValid()) {
        out.errorMessage = QStringLiteral("Invalid series spec");
        return;
    }
    if (spec.runIndex < 0 || spec.runIndex >= m_runs.size()) {
        out.errorMessage = QStringLiteral("Run index out of range");
        return;
    }
    const RunSource &run = m_runs.at(spec.runIndex);
    if (!run.layer) {
        out.errorMessage = QStringLiteral("Run has no source");
        return;
    }
    // Y2b-2: dispatch by descriptor so species series reach the sources
    // that carry them; fixed attributes take the enum path inside.
    run.layer->getSeriesAt(spec.objectRef, spec.descriptor(), out);
}

void ComparisonPlotModel::setAnimationTime(QDateTime t)
{
    if (m_animTime == t)
        return;
    m_animTime = std::move(t);
    emit animationTimeChanged(m_animTime);
}

} // namespace openswmmvis::plot
