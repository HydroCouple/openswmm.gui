// GPL-3.0-or-later

/**
 * @file      particletracerun.cpp
 * @brief     JSON forms of the particle tracer's run description and the
 *            balance term names.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "output/particletracerun.h"
#include <QJsonArray>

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

} // namespace openswmmvis::particles
