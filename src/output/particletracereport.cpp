// GPL-3.0-or-later

/**
 * @file      particletracereport.cpp
 * @brief     A particle trace's report, read from its sidecar (see particletracereport.h).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "output/particletracereport.h"
#include "output/particletracefile.h"
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

namespace openswmmvis::particles
{

double ParticleTraceReport::closure(int frame) const
{
    const TracerBalance &b = balance[size_t(frame)];
    double rest = 0;
    for (int term = ActiveMass; term < BalanceTermCount; ++term)
        rest += b[size_t(term)];
    return b[Released] - rest;
}

bool buildParticleTraceReport(const ParticleTraceReader &reader, ParticleTraceReport &out,
                              QString *error)
{
    out = ParticleTraceReport{};
    const TraceFileHeader &h = reader.header();
    out.schedule = scheduleFromJson(h.schedule);
    out.settings = settingsFromJson(h.settings);
    out.resultsPath = h.resultsPath;
    out.timesDays = reader.timesDays();
    out.unplaced = h.unplaced;
    out.heldWarnings = h.heldWarnings;

    // The balance, by the file's own term names.
    std::vector<double> rows;
    QStringList terms;
    if (!reader.readBalance(rows, terms, error))
        return false;
    std::vector<int> termOf(size_t(terms.size()), -1);
    for (int i = 0; i < terms.size(); ++i)
        for (int term = 0; term < BalanceTermCount; ++term)
            if (terms[i] == QLatin1String(kBalanceTermNames[term]))
                termOf[size_t(i)] = term;
    const size_t width = size_t(terms.size());
    for (size_t row = 0; width > 0 && (row + 1) * width <= rows.size(); ++row) {
        TracerBalance b{};
        for (size_t i = 0; i < width; ++i)
            if (termOf[i] >= 0)
                b[size_t(termOf[i])] = rows[row * width + i];
        out.balance.push_back(b);
    }

    // What each release source placed.
    std::map<int, ParticleTraceReport::Source> sources;
    for (const QJsonValue &value : h.sources) {
        const ReleaseSource source = sourceFromJson(value.toObject());
        if (!sources.count(source.sourceId))
            sources[source.sourceId] = {source.sourceId, source.kind, -1, 0};
    }
    int released = 0;
    for (const QJsonValue &value : h.released) {
        const QJsonObject totals = value.toObject();
        auto &source = sources[totals.value("source_id").toInt()];
        source.sourceId = totals.value("source_id").toInt();
        source.particles = totals.value("particles").toInt();
        source.mass = totals.value("mass").toDouble();
        released += source.particles;
    }
    for (const auto &[id, source] : sources)
        out.sources.push_back(source);
    out.releasedParticles = h.released.isEmpty() ? out.schedule.particleCount : released;

    // Arrivals: travel time from each particle's own release.
    const QStringList names = reader.targetNames();
    for (int t = 0; t < names.size(); ++t) {
        std::vector<float> first, mass;
        if (!reader.readArrivals(t, first, error))
            return false;
        const bool massStored = reader.readArrivalMass(t, mass) && mass.size() == first.size();
        ParticleTraceReport::Arrival arrival;
        arrival.name = names[t];
        arrival.cells = int(targetFromJson(h.targets[t].toObject()).cells.size());
        std::vector<double> hours;
        double massArrived = 0;
        for (size_t k = 0; k < first.size(); ++k) {
            if (!std::isfinite(first[k]))
                continue;
            hours.push_back((double(first[k]) - out.schedule.releaseTime(int(k))) / 3600.);
            if (massStored && std::isfinite(mass[k]))
                massArrived += mass[k];
        }
        arrival.particles = int(hours.size());
        arrival.share =
            out.releasedParticles > 0 ? double(hours.size()) / out.releasedParticles : 0;
        arrival.mass = massStored ? massArrived : -1;
        if (!hours.empty()) {
            std::sort(hours.begin(), hours.end());
            const size_t n = hours.size();
            arrival.firstHours = hours.front();
            arrival.lastHours = hours.back();
            arrival.medianHours = n % 2 ? hours[n / 2] : (hours[n / 2 - 1] + hours[n / 2]) / 2;
            arrival.meanHours = std::accumulate(hours.begin(), hours.end(), 0.) / double(n);
        }
        out.arrivals.push_back(arrival);
    }
    return true;
}

} // namespace openswmmvis::particles
