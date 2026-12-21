// GPL-3.0-or-later

/**
 * @file      particletracefile.cpp
 * @brief     Particle trace reader over the engine's `swmm_ptrace_*` API, and
 *            the conversions between the GUI's run description and the
 *            engine's C structs.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "output/particletracefile.h"
#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <array>

namespace openswmmvis::particles
{

namespace
{
QString engineError()
{
    return QString::fromUtf8(swmm_ptrack_error());
}

bool fail(QString *error, const QString &why)
{
    if (error)
        *error = why;
    return false;
}

/** @brief Read a (buffer, capacity, size_t *required) text getter: size, then copy. */
template <typename Call> bool readText(const Call &call, QString &out)
{
    size_t required = 0;
    if (call(nullptr, 0, &required) != SWMM_OK)
        return false;
    std::string buffer(required, '\0');
    if (required && call(buffer.data(), required, &required) != SWMM_OK)
        return false;
    out = QString::fromUtf8(buffer.c_str());
    return true;
}
} // namespace

// ---- engine conversions ----------------------------------------------------------------

SWMM_ParticleSettings toEngine(const TracerSettings &s)
{
    SWMM_ParticleSettings c;
    swmm_ptrack_default_settings(&c);
    c.dry_depth_m = s.dryDepth;
    c.dispersion = int(s.dispersion.source);
    c.longitudinal_m2s = s.dispersion.longitudinal;
    c.transverse_m2s = s.dispersion.transverse;
    c.elder_longitudinal = s.dispersion.elderLongitudinal;
    c.elder_transverse = s.dispersion.elderTransverse;
    c.schmidt = s.dispersion.schmidt;
    c.fischer_width_m = s.dispersion.fischerWidth;
    c.fischer_transverse = s.dispersion.fischerTransverse;
    c.courant = s.limits.courant;
    c.diffusion_number = s.limits.diffusionNumber;
    c.max_substeps = s.limits.maxSubsteps;
    c.decay_rate_per_s = s.decayRate;
    c.decay_while_stranded = s.decayWhileStranded ? 1 : 0;
    c.max_life_s = s.maxLife;
    c.max_step_s = s.maxStep;
    c.output_stride = s.outputStride;
    c.seed = s.seed;
    return c;
}

TracerSettings settingsFromEngine(const SWMM_ParticleSettings &c)
{
    TracerSettings s;
    s.dryDepth = c.dry_depth_m;
    s.dispersion.source = DispersionSource(c.dispersion);
    s.dispersion.longitudinal = c.longitudinal_m2s;
    s.dispersion.transverse = c.transverse_m2s;
    s.dispersion.elderLongitudinal = c.elder_longitudinal;
    s.dispersion.elderTransverse = c.elder_transverse;
    s.dispersion.schmidt = c.schmidt;
    s.dispersion.fischerWidth = c.fischer_width_m;
    s.dispersion.fischerTransverse = c.fischer_transverse;
    s.limits.courant = c.courant;
    s.limits.diffusionNumber = c.diffusion_number;
    s.limits.maxSubsteps = c.max_substeps;
    s.decayRate = c.decay_rate_per_s;
    s.decayWhileStranded = c.decay_while_stranded != 0;
    s.maxLife = c.max_life_s;
    s.maxStep = c.max_step_s;
    s.outputStride = c.output_stride;
    s.seed = c.seed;
    return s;
}

SWMM_ParticleSchedule toEngine(const ReleaseSchedule &r)
{
    SWMM_ParticleSchedule c;
    swmm_ptrack_default_schedule(&c);
    c.mode = int(r.mode);
    c.start_s = r.start;
    c.duration_s = r.duration;
    c.mass = r.mass;
    c.rate_per_s = r.rate;
    c.particle_count = r.particleCount;
    return c;
}

ReleaseSchedule scheduleFromEngine(const SWMM_ParticleSchedule &c)
{
    ReleaseSchedule r;
    r.mode = ReleaseMode(c.mode);
    r.start = c.start_s;
    r.duration = c.duration_s;
    r.mass = c.mass;
    r.rate = c.rate_per_s;
    r.particleCount = c.particle_count;
    return r;
}

SWMM_ParticleSource toEngine(const ReleaseSource &s, std::vector<double> &ringXY)
{
    SWMM_ParticleSource c{};
    c.kind = int(s.kind);
    c.source_id = s.sourceId;
    c.cell = s.cell;
    c.weight = s.weight;
    for (size_t k = 0; k < 3; ++k) {
        c.x[k] = s.points[k].x();
        c.y[k] = s.points[k].y();
    }
    ringXY.clear();
    if (s.kind == ReleaseSource::Kind::Polygon)
        for (const QPointF &p : s.ring) {
            ringXY.push_back(p.x());
            ringXY.push_back(p.y());
        }
    return c;
}

ReleaseSource sourceFromEngine(const SWMM_ParticleSource &c, const std::vector<double> &ringXY)
{
    ReleaseSource s;
    s.kind = ReleaseSource::Kind(c.kind);
    s.sourceId = c.source_id;
    s.cell = c.cell;
    s.weight = c.weight;
    for (size_t k = 0; k < 3; ++k)
        s.points[k] = QPointF(c.x[k], c.y[k]);
    for (size_t k = 0; k + 1 < ringXY.size(); k += 2)
        s.ring.append(QPointF(ringXY[k], ringXY[k + 1]));
    return s;
}

// ---- reader --------------------------------------------------------------------------------

struct ParticleTraceReader::Private {
    SWMM_ParticleTrace trace = nullptr;
    QString path;
    TraceFileHeader header;
    SWMM_ParticleTraceInfo info{};
    std::vector<double> times;
    std::vector<int> frames;
    std::map<QString, std::pair<float, float>> ranges;
    QStringList targetNames;
};

ParticleTraceReader::ParticleTraceReader() : d(std::make_unique<Private>()) {}
ParticleTraceReader::~ParticleTraceReader()
{
    close();
}

bool ParticleTraceReader::open(const QString &path, QString *error)
{
    close();
    const QByteArray encoded = QFile::encodeName(path);
    if (swmm_ptrace_open(encoded.constData(), &d->trace) != SWMM_OK)
        return fail(error, engineError());
    const auto failed = [&](const QString &why) {
        close();
        return fail(error, why);
    };
    const SWMM_ParticleTrace h = d->trace;
    SWMM_ParticleTraceInfo &info = d->info;
    if (swmm_ptrace_get_info(h, &info) != SWMM_OK)
        return failed(engineError());
    TraceFileHeader &hd = d->header;
    hd.formatVersion = info.format_version;
    if (!readText([&](char *b, size_t n, size_t *r) { return swmm_ptrace_results_path(h, b, n, r); },
                  hd.resultsPath) ||
        !readText([&](char *b, size_t n, size_t *r) { return swmm_ptrace_crs(h, b, n, r); },
                  hd.crs))
        return failed(engineError());
    hd.resultsSize = qint64(info.results_size);
    hd.resultsModified = qint64(info.results_modified_ms);
    hd.resultsFrames = info.results_frames;
    hd.cellCount = info.cell_count;
    hd.metresPerModelUnit = info.metres_per_model_unit;
    hd.timeOriginDays = info.time_origin_days;
    hd.extent = info.has_extent ? QRectF(QPointF(info.extent[0], info.extent[1]),
                                         QPointF(info.extent[2], info.extent[3]))
                                : QRectF();
    hd.unplaced = info.unplaced;
    hd.heldWarnings = info.held_warnings;

    SWMM_ParticleSettings settings;
    SWMM_ParticleSchedule schedule;
    if (swmm_ptrace_get_settings(h, &settings) != SWMM_OK ||
        swmm_ptrace_get_schedule(h, &schedule) != SWMM_OK)
        return failed(engineError());
    hd.settings = toJson(settingsFromEngine(settings));
    hd.schedule = toJson(scheduleFromEngine(schedule));
    for (int i = 0; i < info.source_count; ++i) {
        SWMM_ParticleSource source{};
        int count = 0;
        if (swmm_ptrace_get_source(h, i, &source, nullptr, 0, &count) != SWMM_OK)
            return failed(engineError());
        std::vector<double> ring(size_t(2 * count));
        if (count && swmm_ptrace_get_source(h, i, &source, ring.data(), count, &count) != SWMM_OK)
            return failed(engineError());
        hd.sources.append(toJson(sourceFromEngine(source, ring)));
    }
    for (int i = 0; i < info.target_count; ++i) {
        size_t required = 0;
        int count = 0;
        if (swmm_ptrace_get_target(h, i, nullptr, 0, &required, nullptr, 0, &count) != SWMM_OK)
            return failed(engineError());
        std::string name(required, '\0');
        std::vector<int> cells(static_cast<size_t>(count));
        if (swmm_ptrace_get_target(h, i, name.data(), required, &required,
                                   count ? cells.data() : nullptr, count, &count) != SWMM_OK)
            return failed(engineError());
        ArrivalTarget target;
        target.name = QString::fromUtf8(name.c_str());
        target.cells = cells;
        hd.targets.append(toJson(target));
        d->targetNames << target.name;
    }
    {
        const int n = info.released_count;
        std::vector<int> ids(static_cast<size_t>(n)), particles(static_cast<size_t>(n));
        std::vector<double> mass(static_cast<size_t>(n));
        if (n && swmm_ptrace_get_released(h, ids.data(), particles.data(), mass.data(), n) !=
                     SWMM_OK)
            return failed(engineError());
        for (int i = 0; i < n; ++i)
            hd.released.append(QJsonObject{{"source_id", ids[size_t(i)]},
                                           {"particles", particles[size_t(i)]},
                                           {"mass", mass[size_t(i)]}});
    }
    d->times.resize(size_t(info.frame_count));
    d->frames.resize(size_t(info.frame_count));
    if (info.frame_count &&
        (swmm_ptrace_times(h, d->times.data(), info.frame_count) != SWMM_OK ||
         swmm_ptrace_result_frames(h, d->frames.data(), info.frame_count) != SWMM_OK))
        return failed(engineError());
    const auto range = [&](const char *name, const double (&r)[2]) {
        d->ranges[QLatin1String(name)] = {float(r[0]), float(r[1])};
    };
    range("age", info.range_age);
    range("mass", info.range_mass);
    range("speed", info.range_speed);
    range("depth", info.range_depth);
    range("concentration", info.range_concentration);
    d->path = path;
    return true;
}

void ParticleTraceReader::close()
{
    if (d->trace)
        swmm_ptrace_close(d->trace);
    *d = Private{};
}

bool ParticleTraceReader::isOpen() const
{
    return d->trace != nullptr;
}

const QString &ParticleTraceReader::path() const
{
    return d->path;
}

const TraceFileHeader &ParticleTraceReader::header() const
{
    return d->header;
}

int ParticleTraceReader::frameCount() const
{
    return int(d->times.size());
}

const std::vector<double> &ParticleTraceReader::timesDays() const
{
    return d->times;
}

const std::vector<int> &ParticleTraceReader::resultFrames() const
{
    return d->frames;
}

const std::map<QString, std::pair<float, float>> &ParticleTraceReader::ranges() const
{
    return d->ranges;
}

bool ParticleTraceReader::readFrame(int index, ParticleFrameData &out, QString *error) const
{
    out = ParticleFrameData{};
    if (!d->trace || index < 0 || index >= frameCount())
        return fail(error, QStringLiteral("Output frame %1 is out of range").arg(index));
    int count = 0;
    if (swmm_ptrace_frame_size(d->trace, index, &count) != SWMM_OK)
        return fail(error, engineError());
    std::vector<SWMM_ParticleRecord> records(static_cast<size_t>(count));
    if (count && swmm_ptrace_read_frame(d->trace, index, records.data(), count, &count) != SWMM_OK)
        return fail(error, engineError());
    out.timeDays = d->times[size_t(index)];
    out.resultFrame = d->frames[size_t(index)];
    const size_t n = size_t(count);
    out.id.resize(n);
    out.source.resize(n);
    out.state.resize(n);
    out.cell.resize(n);
    out.x.resize(n);
    out.y.resize(n);
    out.age.resize(n);
    out.mass.resize(n);
    out.speed.resize(n);
    out.depth.resize(n);
    for (size_t i = 0; i < n; ++i) {
        const SWMM_ParticleRecord &r = records[i];
        out.id[i] = quint32(r.id);
        out.source[i] = quint16(r.source);
        out.state[i] = quint8(r.state);
        out.cell[i] = r.cell;
        out.x[i] = r.x;
        out.y[i] = r.y;
        out.age[i] = float(r.age_s);
        out.mass[i] = float(r.mass);
        out.speed[i] = float(r.speed_mps);
        out.depth[i] = float(r.depth_m);
    }
    return true;
}

bool ParticleTraceReader::readConcentration(int index, std::vector<float> &out,
                                            QString *error) const
{
    out.assign(size_t(std::max(d->info.cell_count, 0)), 0.f);
    if (!d->trace)
        return fail(error, QStringLiteral("The trace file is not open"));
    if (swmm_ptrace_read_concentration(d->trace, index, out.data(), int(out.size())) != SWMM_OK)
        return fail(error, engineError());
    return true;
}

bool ParticleTraceReader::readBalance(std::vector<double> &rows, QStringList &terms,
                                      QString *error) const
{
    terms.clear();
    for (const char *name : kBalanceTermNames)
        terms << QLatin1String(name);
    rows.assign(size_t(frameCount()) * BalanceTermCount, 0.);
    if (!d->trace)
        return fail(error, QStringLiteral("The trace file is not open"));
    if (!rows.empty() &&
        swmm_ptrace_read_balance(d->trace, rows.data(), int(rows.size())) != SWMM_OK)
        return fail(error, engineError());
    return true;
}

bool ParticleTraceReader::readBoundaryExits(std::vector<int> &triangle, std::vector<int> &edge,
                                            std::vector<double> &mass, QString *error) const
{
    triangle.clear();
    edge.clear();
    mass.clear();
    if (!d->trace)
        return fail(error, QStringLiteral("The trace file is not open"));
    int count = 0;
    if (swmm_ptrace_read_boundary_exits(d->trace, nullptr, nullptr, nullptr, 0, &count) != SWMM_OK)
        return fail(error, engineError());
    triangle.resize(static_cast<size_t>(count));
    edge.resize(static_cast<size_t>(count));
    mass.resize(static_cast<size_t>(count));
    if (count && swmm_ptrace_read_boundary_exits(d->trace, triangle.data(), edge.data(),
                                                 mass.data(), count, &count) != SWMM_OK)
        return fail(error, engineError());
    return true;
}

bool ParticleTraceReader::readCouplingExits(std::vector<int> &cell, std::vector<double> &mass,
                                            QString *error) const
{
    cell.clear();
    mass.clear();
    if (!d->trace)
        return fail(error, QStringLiteral("The trace file is not open"));
    int count = 0;
    if (swmm_ptrace_read_coupling_exits(d->trace, nullptr, nullptr, 0, &count) != SWMM_OK)
        return fail(error, engineError());
    cell.resize(static_cast<size_t>(count));
    mass.resize(static_cast<size_t>(count));
    if (count &&
        swmm_ptrace_read_coupling_exits(d->trace, cell.data(), mass.data(), count, &count) !=
            SWMM_OK)
        return fail(error, engineError());
    return true;
}

QStringList ParticleTraceReader::targetNames() const
{
    return d->targetNames;
}

bool ParticleTraceReader::readArrivals(int target, std::vector<float> &firstArrival,
                                       QString *error) const
{
    firstArrival.clear();
    if (!d->trace)
        return fail(error, QStringLiteral("The trace file is not open"));
    if (target < 0 || target >= d->info.target_count)
        return fail(error, QStringLiteral("Arrival target %1 is out of range").arg(target));
    firstArrival.resize(size_t(d->info.particle_count));
    if (swmm_ptrace_read_arrivals(d->trace, target, firstArrival.data(), nullptr,
                                  d->info.particle_count) != SWMM_OK)
        return fail(error, engineError());
    return true;
}

bool ParticleTraceReader::readArrivalMass(int target, std::vector<float> &mass,
                                          QString *error) const
{
    mass.clear();
    if (!d->trace)
        return fail(error, QStringLiteral("The trace file is not open"));
    if (!d->info.has_arrival_mass)
        return fail(error, QStringLiteral("The trace stores no arrival mass"));
    if (target < 0 || target >= d->info.target_count)
        return fail(error, QStringLiteral("Arrival target %1 is out of range").arg(target));
    mass.resize(size_t(d->info.particle_count));
    if (swmm_ptrace_read_arrivals(d->trace, target, nullptr, mass.data(),
                                  d->info.particle_count) != SWMM_OK)
        return fail(error, engineError());
    return true;
}

} // namespace openswmmvis::particles
