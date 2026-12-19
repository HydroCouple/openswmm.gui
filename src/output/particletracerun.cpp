// GPL-3.0-or-later

/**
 * @file      particletracerun.cpp
 * @brief     A particle tracer run over a sequence of saved frames.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "output/particletracerun.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace openswmmvis::particles
{

const char *const kBalanceTermNames[BalanceTermCount] = {
    "released", "active", "stranded", "exited_boundary", "exited_1d", "decayed", "expired"};

namespace
{
QJsonArray pointJson(QPointF p)
{
    return QJsonArray{p.x(), p.y()};
}
QPointF pointFromJson(const QJsonValue &v, QPointF fallback = {})
{
    const auto a = v.toArray();
    return a.size() == 2 ? QPointF(a[0].toDouble(), a[1].toDouble()) : fallback;
}
} // namespace

QJsonObject toJson(const DispersionModel &m)
{
    static const char *const names[] = {"constant", "elder", "eddy_viscosity", "fischer"};
    return {{"source", names[int(m.source)]},
            {"longitudinal", m.longitudinal},
            {"transverse", m.transverse},
            {"elder_longitudinal", m.elderLongitudinal},
            {"elder_transverse", m.elderTransverse},
            {"schmidt", m.schmidt},
            {"fischer_width", m.fischerWidth},
            {"fischer_transverse", m.fischerTransverse}};
}
DispersionModel dispersionFromJson(const QJsonObject &j)
{
    DispersionModel m;
    const QString source = j.value("source").toString();
    m.source = source == "elder"            ? DispersionSource::Elder
               : source == "eddy_viscosity" ? DispersionSource::EddyViscosity
               : source == "fischer"        ? DispersionSource::Fischer
                                            : DispersionSource::Constant;
    m.longitudinal = j.value("longitudinal").toDouble(m.longitudinal);
    m.transverse = j.value("transverse").toDouble(m.transverse);
    m.elderLongitudinal = j.value("elder_longitudinal").toDouble(m.elderLongitudinal);
    m.elderTransverse = j.value("elder_transverse").toDouble(m.elderTransverse);
    m.schmidt = j.value("schmidt").toDouble(m.schmidt);
    m.fischerWidth = j.value("fischer_width").toDouble(m.fischerWidth);
    m.fischerTransverse = j.value("fischer_transverse").toDouble(m.fischerTransverse);
    return m;
}
QJsonObject toJson(const TracerSettings &s)
{
    return {{"dry_depth", s.dryDepth},
            {"dispersion", toJson(s.dispersion)},
            {"courant", s.limits.courant},
            {"diffusion_number", s.limits.diffusionNumber},
            {"max_substeps", s.limits.maxSubsteps},
            {"decay_rate", s.decayRate},
            {"decay_while_stranded", s.decayWhileStranded},
            {"max_life", s.maxLife},
            {"max_step", s.maxStep},
            {"output_stride", s.outputStride},
            {"seed", QString::number(s.seed)}};
}
TracerSettings settingsFromJson(const QJsonObject &j)
{
    TracerSettings s;
    s.dryDepth = j.value("dry_depth").toDouble(s.dryDepth);
    if (j.contains("dispersion"))
        s.dispersion = dispersionFromJson(j.value("dispersion").toObject());
    s.limits.courant = j.value("courant").toDouble(s.limits.courant);
    s.limits.diffusionNumber = j.value("diffusion_number").toDouble(s.limits.diffusionNumber);
    s.limits.maxSubsteps = j.value("max_substeps").toInt(s.limits.maxSubsteps);
    s.decayRate = j.value("decay_rate").toDouble(s.decayRate);
    s.decayWhileStranded = j.value("decay_while_stranded").toBool(s.decayWhileStranded);
    s.maxLife = j.value("max_life").toDouble(s.maxLife);
    s.maxStep = j.value("max_step").toDouble(s.maxStep);
    s.outputStride = j.value("output_stride").toInt(s.outputStride);
    s.seed = j.value("seed").toString(QString::number(s.seed)).toULongLong();
    return s;
}
QJsonObject toJson(const ReleaseSchedule &r)
{
    return {{"mode", r.mode == ReleaseMode::Pulse ? "pulse" : "constant"},
            {"start", r.start},
            {"duration", r.duration},
            {"mass", r.mass},
            {"rate", r.rate},
            {"particle_count", r.particleCount}};
}
ReleaseSchedule scheduleFromJson(const QJsonObject &j)
{
    ReleaseSchedule r;
    r.mode = j.value("mode").toString() == "constant" ? ReleaseMode::Constant : ReleaseMode::Pulse;
    r.start = j.value("start").toDouble(r.start);
    r.duration = j.value("duration").toDouble(r.duration);
    r.mass = j.value("mass").toDouble(r.mass);
    r.rate = j.value("rate").toDouble(r.rate);
    r.particleCount = j.value("particle_count").toInt(r.particleCount);
    return r;
}
QJsonObject toJson(const ReleaseSource &s)
{
    static const char *const names[] = {"point", "segment", "triangle", "cell", "polygon"};
    QJsonArray points;
    if (s.kind == ReleaseSource::Kind::Polygon) {
        for (const auto &p : s.ring)
            points.append(pointJson(p));
    } else if (s.kind != ReleaseSource::Kind::Cell) {
        const int used = s.kind == ReleaseSource::Kind::Point     ? 1
                         : s.kind == ReleaseSource::Kind::Segment ? 2
                                                                  : 3;
        for (int k = 0; k < used; ++k)
            points.append(pointJson(s.points[size_t(k)]));
    }
    QJsonObject j{{"kind", names[int(s.kind)]},
                  {"points", points},
                  {"source_id", s.sourceId},
                  {"weight", s.weight}};
    if (s.kind == ReleaseSource::Kind::Cell)
        j.insert("cell", s.cell);
    return j;
}
ReleaseSource sourceFromJson(const QJsonObject &j)
{
    ReleaseSource s;
    const QString kind = j.value("kind").toString();
    s.kind = kind == "segment"    ? ReleaseSource::Kind::Segment
             : kind == "triangle" ? ReleaseSource::Kind::Triangle
             : kind == "cell"     ? ReleaseSource::Kind::Cell
             : kind == "polygon"  ? ReleaseSource::Kind::Polygon
                                  : ReleaseSource::Kind::Point;
    const auto points = j.value("points").toArray();
    if (s.kind == ReleaseSource::Kind::Polygon) {
        for (const auto &p : points)
            s.ring.append(pointFromJson(p));
    } else {
        for (int k = 0; k < 3 && k < points.size(); ++k)
            s.points[size_t(k)] = pointFromJson(points[k]);
    }
    s.cell = j.value("cell").toInt(s.cell);
    s.sourceId = j.value("source_id").toInt(s.sourceId);
    s.weight = j.value("weight").toDouble(s.weight);
    return s;
}
QJsonObject toJson(const ArrivalTarget &t)
{
    QJsonArray cells;
    for (int c : t.cells)
        cells.append(c);
    return {{"name", t.name}, {"cells", cells}};
}
ArrivalTarget targetFromJson(const QJsonObject &j)
{
    ArrivalTarget t;
    t.name = j.value("name").toString();
    for (const auto &c : j.value("cells").toArray())
        t.cells.push_back(c.toInt());
    return t;
}

double ReleaseSource::measure() const
{
    switch (kind) {
    case Kind::Point:
        return 1;
    case Kind::Segment:
        return std::hypot(points[1].x() - points[0].x(), points[1].y() - points[0].y());
    case Kind::Triangle: {
        const QPointF ab = points[1] - points[0], ac = points[2] - points[0];
        return std::abs(ab.x() * ac.y() - ab.y() * ac.x()) * .5;
    }
    case Kind::Cell:
    case Kind::Polygon:
        return 0; // measured by the mesh in expandReleaseSources()
    }
    return 0;
}

QPointF ReleaseSource::sample(double u, double v) const
{
    switch (kind) {
    case Kind::Point:
        return points[0];
    case Kind::Segment:
        return points[0] + (points[1] - points[0]) * u;
    case Kind::Triangle: {
        // Uniform over the triangle: sqrt stretches u toward the far edge.
        const double a = std::sqrt(u);
        return points[0] * (1 - a) + points[1] * (a * (1 - v)) + points[2] * (a * v);
    }
    case Kind::Cell:
    case Kind::Polygon:
        return ring.isEmpty() ? points[0] : ring.first(); // never sampled: expanded first
    }
    return points[0];
}

namespace
{
/*! Even-odd point-in-ring test; the ring closes implicitly. (QPolygonF would pull in QtGui.) */
bool insideRing(const QVector<QPointF> &ring, QPointF p)
{
    bool inside = false;
    for (int i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
        const QPointF &a = ring[i], &b = ring[j];
        if ((a.y() > p.y()) != (b.y() > p.y()) &&
            p.x() < (b.x() - a.x()) * (p.y() - a.y()) / (b.y() - a.y()) + a.x())
            inside = !inside;
    }
    return inside;
}
} // namespace

bool expandReleaseSources(const std::vector<ReleaseSource> &sources, const TracerMesh &mesh,
                          std::vector<ReleaseSource> &expanded, QString *error)
{
    expanded.clear();
    const auto &vertices = mesh.display->vertices;
    const auto &triangles = mesh.display->triangles;
    const auto append = [&](const ReleaseSource &parent, const std::vector<int> &tris) {
        double area = 0;
        for (int t : tris)
            area += mesh.triangleArea[size_t(t)];
        for (int t : tris) {
            ReleaseSource child = parent;
            child.kind = ReleaseSource::Kind::Triangle;
            child.ring.clear();
            child.cell = -1;
            for (size_t k = 0; k < 3; ++k)
                child.points[k] = vertices[triangles[size_t(t)][k]];
            if (parent.weight > 0)
                child.weight = parent.weight * mesh.triangleArea[size_t(t)] / area;
            expanded.push_back(child);
        }
    };
    for (const auto &s : sources) {
        if (s.kind == ReleaseSource::Kind::Cell) {
            std::vector<int> tris;
            for (int t = 0; t < mesh.triangleCount(); ++t)
                if (mesh.triangleCell[size_t(t)] == s.cell)
                    tris.push_back(t);
            if (tris.empty()) {
                if (error)
                    *error = QCoreApplication::translate("ParticleTraceJob",
                                                         "Release cell %1 is not in the mesh.")
                                 .arg(s.cell);
                return false;
            }
            append(s, tris);
        } else if (s.kind == ReleaseSource::Kind::Polygon) {
            std::vector<int> tris;
            for (int t = 0; t < mesh.triangleCount(); ++t) {
                const auto &tri = triangles[size_t(t)];
                const QPointF c = (vertices[tri[0]] + vertices[tri[1]] + vertices[tri[2]]) / 3.;
                if (insideRing(s.ring, c))
                    tris.push_back(t);
            }
            if (tris.empty()) {
                if (error)
                    *error =
                        QCoreApplication::translate(
                            "ParticleTraceJob",
                            "Release polygon %1 contains no cell center; draw it over the mesh.")
                            .arg(s.sourceId);
                return false;
            }
            append(s, tris);
        } else {
            expanded.push_back(s);
        }
    }
    return true;
}

TracerRun::TracerRun(const TracerMesh &mesh, std::vector<double> frameTimes,
                     TracerSettings settings, ReleaseSchedule schedule,
                     std::vector<ReleaseSource> sources, std::vector<ArrivalTarget> targets)
    : mesh_(mesh), times_(std::move(frameTimes)), settings_(std::move(settings)),
      schedule_(std::move(schedule)), sources_(std::move(sources)), targets_(std::move(targets))
{
}

TracerRunResult TracerRun::run(const FrameProvider &frames, const OutputSink &sink,
                               const std::atomic_bool &cancel, const Progress &progress)
{
    TracerRunResult result;
    if (times_.size() < 2) {
        result.error = QStringLiteral("a run needs at least two result frames");
        return result;
    }
    if (sources_.empty() || schedule_.particleCount <= 0) {
        result.error = QStringLiteral("nothing to release");
        return result;
    }
    const int cellCount = mesh_.cellCount;
    // Source selection by cumulative weight.
    std::vector<double> cumulative(sources_.size());
    double totalWeight = 0;
    for (size_t i = 0; i < sources_.size(); ++i)
        cumulative[i] = totalWeight += sources_[i].effectiveWeight();
    if (totalWeight <= 0) {
        result.error = QStringLiteral("release sources have no weight");
        return result;
    }
    // Arrival targets as a bitmask per cell (up to 64 targets).
    std::vector<quint64> cellTargets(size_t(cellCount), 0);
    for (size_t t = 0; t < targets_.size() && t < 64; ++t)
        for (int cell : targets_[t].cells)
            if (cell >= 0 && cell < cellCount)
                cellTargets[size_t(cell)] |= quint64(1) << t;
    result.firstArrival.assign(targets_.size(),
                               std::vector<float>(size_t(schedule_.particleCount),
                                                  std::numeric_limits<float>::quiet_NaN()));
    result.arrivalMass = result.firstArrival;
    std::vector<quint64> arrived(size_t(schedule_.particleCount), 0),
        crossed(size_t(schedule_.particleCount), 0);

    particles_.assign(size_t(schedule_.particleCount), {});
    const double massEach = schedule_.totalMass() / schedule_.particleCount;
    for (int k = 0; k < schedule_.particleCount; ++k) {
        auto &p = particles_[size_t(k)];
        p.id = quint32(k);
        p.releaseTime = schedule_.releaseTime(k);
        p.mass = massEach;
    }

    TracerFrame frameA, frameB;
    if (!frames(0, frameA)) {
        result.error = QStringLiteral("could not read result frame 0");
        return result;
    }
    frameA.time = times_[0];
    TracerField field;
    TracerBalance &balance = result.balance;
    const auto snapshotBalance = [&]() {
        balance[ActiveMass] = balance[StrandedMass] = 0;
        for (const auto &p : particles_) {
            if (p.state == ParticleState::Active)
                balance[ActiveMass] += p.mass;
            else if (p.state == ParticleState::Stranded)
                balance[StrandedMass] += p.mass;
        }
    };
    const auto publish = [&](int frameIndex, const TracerFrame &frame) {
        field.set(mesh_, frame, frame, frame.time, settings_.dryDepth, settings_.dispersion);
        TracerOutputFrame out;
        out.time = frame.time;
        out.resultFrame = frameIndex;
        out.particles = &particles_;
        out.concentration.assign(size_t(cellCount), 0.f);
        std::vector<double> mass(size_t(cellCount), 0.);
        for (auto &p : particles_) {
            if (p.state != ParticleState::Active && p.state != ParticleState::Stranded)
                continue;
            const auto w = mesh_.weights(p.triangle, p.position);
            const QPointF u = field.velocity(p.triangle, w);
            p.speed = float(std::hypot(u.x(), u.y()));
            p.depth = float(field.wet(p.triangle) ? field.depth(p.triangle, w) : 0.);
            if (p.state == ParticleState::Active)
                mass[size_t(mesh_.triangleCell[size_t(p.triangle)])] += p.mass;
        }
        for (int c = 0; c < cellCount; ++c) {
            const double h = double(frame.depth[size_t(c)]);
            if (h > settings_.dryDepth && mass[size_t(c)] > 0)
                out.concentration[size_t(c)] =
                    float(mass[size_t(c)] / (mesh_.cellArea[size_t(c)] * h));
        }
        snapshotBalance();
        out.balance = balance;
        ++result.outputFrames;
        if (sink)
            sink(out);
    };
    publish(0, frameA);

    std::vector<int> moving;
    std::vector<double> duration;
    std::vector<TracerWalk> walks;
    std::vector<std::vector<int>> visited;
    const int lastFrame = int(times_.size()) - 1;
    for (int k = 0; k < lastFrame; ++k) {
        if (!frames(k + 1, frameB)) {
            result.error = QStringLiteral("could not read result frame %1").arg(k + 1);
            return result;
        }
        frameA.time = times_[size_t(k)];
        frameB.time = times_[size_t(k) + 1];
        const double interval = frameB.time - frameA.time;
        const int substeps =
            settings_.maxStep > 0 ? std::max(1, int(std::ceil(interval / settings_.maxStep))) : 1;
        const double dt = interval / substeps;
        for (int s = 0; s < substeps; ++s) {
            if (cancel.load()) {
                result.cancelled = true;
                return result;
            }
            const double t0 = frameA.time + s * dt, t1 = s + 1 == substeps ? frameB.time : t0 + dt;
            field.set(mesh_, frameA, frameB, (t0 + t1) * .5, settings_.dryDepth,
                      settings_.dispersion);
            // Births due in this step (anything scheduled before the run starts is born now).
            for (auto &p : particles_) {
                if (p.state != ParticleState::Pending || p.releaseTime >= t1)
                    continue;
                TracerRng rng{settings_.seed, p.id, p.draws};
                const double pick = rng.uniform() * totalWeight;
                const size_t source =
                    size_t(std::lower_bound(cumulative.begin(), cumulative.end(), pick) -
                           cumulative.begin());
                const auto &src = sources_[std::min(source, sources_.size() - 1)];
                p.position = src.sample(rng.uniform(), rng.uniform());
                p.draws = rng.counter;
                p.source = quint16(src.sourceId);
                p.triangle = mesh_.locate(p.position);
                if (p.triangle < 0) {
                    p.state = ParticleState::Unplaced;
                    p.mass = 0;
                    ++result.unplaced;
                    continue;
                }
                p.releaseTime = std::max(p.releaseTime, t0);
                p.state = field.wet(p.triangle) ? ParticleState::Active : ParticleState::Stranded;
                balance[Released] += p.mass;
                auto &bySource = result.released[src.sourceId];
                ++bySource.first;
                bySource.second += p.mass;
            }
            // Stranding and rewetting are decided on the field of this step.
            moving.clear();
            duration.clear();
            for (size_t i = 0; i < particles_.size(); ++i) {
                auto &p = particles_[i];
                if (p.state == ParticleState::Stranded && field.wet(p.triangle))
                    p.state = ParticleState::Active;
                if (p.state == ParticleState::Active && !field.wet(p.triangle))
                    p.state = ParticleState::Stranded;
                if (p.state != ParticleState::Active)
                    continue;
                moving.push_back(int(i));
                duration.push_back(t1 - std::max(t0, p.releaseTime));
            }
            walks.assign(moving.size(), {});
            // Cells crossed inside a step count as arrivals too: with coarse frames
            // a particle can pass a target between two end-of-step checks.
            const bool trackVisits = !targets_.empty();
            visited.assign(trackVisits ? moving.size() : 0, {});
            std::vector<int> order(moving.size());
            std::iota(order.begin(), order.end(), 0);
            QtConcurrent::blockingMap(order, [&](int j) {
                auto &p = particles_[size_t(moving[size_t(j)])];
                TracerRng rng{settings_.seed, p.id, p.draws};
                walks[size_t(j)] =
                    transport(mesh_, field, p.triangle, p.position, duration[size_t(j)], rng,
                              settings_.limits, trackVisits ? &visited[size_t(j)] : nullptr);
                p.draws = rng.counter;
            });
            // Fate, in particle order, so tallies are deterministic.
            for (size_t j = 0; j < moving.size(); ++j) {
                auto &p = particles_[size_t(moving[j])];
                const auto &walk = walks[j];
                p.position = walk.position;
                p.triangle = walk.triangle;
                if (walk.fate == TracerFate::Held)
                    ++result.heldWarnings;
                if (walk.fate == TracerFate::ExitedBoundary) {
                    p.state = ParticleState::ExitedBoundary;
                    balance[ExitedBoundaryMass] += p.mass;
                    result.boundaryExits[{walk.exitTriangle, walk.exitEdge}] += p.mass;
                }
                if (trackVisits)
                    for (int tri : visited[j])
                        crossed[p.id] |= cellTargets[size_t(mesh_.triangleCell[size_t(tri)])];
            }
            for (auto &p : particles_) {
                if (p.state != ParticleState::Active && p.state != ParticleState::Stranded)
                    continue;
                const double lived = t1 - std::max(t0, p.releaseTime);
                p.age += lived;
                if (settings_.decayRate > 0 &&
                    (p.state == ParticleState::Active || settings_.decayWhileStranded)) {
                    const double lost = p.mass * (1 - std::exp(-settings_.decayRate * lived));
                    p.mass -= lost;
                    balance[DecayedMass] += lost;
                }
                if (p.state == ParticleState::Active) {
                    const double s = field.couplingFlux(p.triangle);
                    if (s < 0) {
                        const double h = field.cellDepth(p.triangle);
                        const double removal =
                            1 - std::exp(-(-s) * lived / std::max(h, settings_.dryDepth));
                        TracerRng rng{settings_.seed, p.id, p.draws};
                        const double draw = rng.uniform();
                        p.draws = rng.counter;
                        if (draw < removal) {
                            p.state = ParticleState::Exited1D;
                            balance[Exited1DMass] += p.mass;
                            result.couplingExits[mesh_.triangleCell[size_t(p.triangle)]] += p.mass;
                            continue;
                        }
                    }
                }
                if (settings_.maxLife > 0 && p.age >= settings_.maxLife) {
                    p.state = ParticleState::Expired;
                    balance[ExpiredMass] += p.mass;
                    continue;
                }
                const quint64 hits =
                    (cellTargets[size_t(mesh_.triangleCell[size_t(p.triangle)])] | crossed[p.id]) &
                    ~arrived[p.id];
                crossed[p.id] = 0;
                if (hits) {
                    arrived[p.id] |= hits;
                    for (size_t t = 0; t < targets_.size(); ++t)
                        if (hits & (quint64(1) << t)) {
                            result.firstArrival[t][p.id] = float(t1);
                            result.arrivalMass[t][p.id] = float(p.mass);
                        }
                }
            }
        }
        if ((k + 1) % std::max(1, settings_.outputStride) == 0 || k + 1 == lastFrame)
            publish(k + 1, frameB);
        if (progress)
            progress(double(k + 1) / lastFrame);
        std::swap(frameA, frameB);
    }
    snapshotBalance();
    return result;
}

} // namespace openswmmvis::particles
