/**
 * @file      sectiongeometryprovider.cpp
 * @brief     One POLYGON cross-section boundary, evaluated by the engine.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "sectiongeometry/sectiongeometryprovider.h"

#include <openswmm/engine/openswmm_xsect.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace openswmmvis::sectiongeometry
{

namespace
{
bool finiteVertex(const SectionVertex &v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.bulge);
}

/*! Index of the first vertex that cannot be part of a section, or -1. */
int firstBadVertex(const QVector<SectionVertex> &vs)
{
    for (int i = 0; i < vs.size(); ++i)
        if (!finiteVertex(vs[i]) || std::abs(vs[i].bulge) > 1.0)
            return i;
    return -1;
}

bool sameVertices(const QVector<SectionVertex> &a, const QVector<SectionVertex> &b, double relTol)
{
    if (a.size() != b.size())
        return false;
    const auto close = [relTol](double x, double y) {
        return relTol == 0.0
                   ? x == y
                   : std::abs(x - y) <= relTol * std::max({1.0, std::abs(x), std::abs(y)});
    };
    for (qsizetype i = 0; i < a.size(); ++i)
        if (!close(a[i].x, b[i].x) || !close(a[i].y, b[i].y) || !close(a[i].bulge, b[i].bulge))
            return false;
    return true;
}
} // namespace

// ── Geometry helpers ────────────────────────────────────────────────────────

double chordLength(const SectionVertex &a, const SectionVertex &b)
{
    return std::hypot(b.x - a.x, b.y - a.y);
}

double arcRadius(const SectionVertex &a, const SectionVertex &b)
{
    if (a.bulge == 0.0)
        return std::numeric_limits<double>::infinity();
    const double t = std::abs(a.bulge);
    return chordLength(a, b) * (1.0 + t * t) / (4.0 * t);
}

double segmentLength(const SectionVertex &a, const SectionVertex &b)
{
    if (a.bulge == 0.0)
        return chordLength(a, b);
    return arcRadius(a, b) * 4.0 * std::atan(std::abs(a.bulge)); // radius times the sweep
}

bool bulgeForRadius(double chord, double radius, double sign, double *bulge)
{
    if (!std::isfinite(chord) || !std::isfinite(radius) || !(chord > 0.0) ||
        !(radius >= 0.5 * chord))
        return false;
    // The minor root of chord*t^2 - 4*radius*t + chord = 0, written without cancellation.
    const double t =
        chord / (2.0 * radius + std::sqrt(std::max(0.0, 4.0 * radius * radius - chord * chord)));
    if (bulge)
        *bulge = sign < 0.0 ? -t : t;
    return true;
}

namespace
{
constexpr double kTwoPi = 6.28318530717958647692;

/*! The circle an arc element lies on. */
struct ArcGeometry {
    QPointF center;
    double radius = 0.0;
    double start = 0.0; ///< Angle of the start vertex seen from the center.
    double sweep = 0.0; ///< Signed: positive turns counter-clockwise.
};

/*! The arc from \p a to \p b; false when the element is straight or has no length. */
bool arcOf(const SectionVertex &a, const SectionVertex &b, ArcGeometry *arc)
{
    const double c = chordLength(a, b);
    if (a.bulge == 0.0 || !(c > 0.0))
        return false;
    arc->sweep = 4.0 * std::atan(a.bulge);
    // The center lies to the left of the chord for a counter-clockwise arc, at
    // (c/2)/tan(sweep/2) from its midpoint (on the chord for a half circle).
    const double offset = 0.5 * c / std::tan(0.5 * arc->sweep);
    const double nx = -(b.y - a.y) / c, ny = (b.x - a.x) / c; // left normal
    arc->center = QPointF(0.5 * (a.x + b.x) + nx * offset, 0.5 * (a.y + b.y) + ny * offset);
    arc->radius = arcRadius(a, b);
    arc->start = std::atan2(a.y - arc->center.y(), a.x - arc->center.x());
    return true;
}

/*! How far along \p arc's sweep the angle \p angle lies: 0 at the start, 1 at the end, > 1 past
 *  the end (wrapping round the rest of the circle). */
double sweepFraction(const ArcGeometry &arc, double angle)
{
    double turned = arc.sweep > 0.0 ? angle - arc.start : arc.start - angle;
    turned = std::fmod(turned, kTwoPi);
    if (turned < 0.0)
        turned += kTwoPi;
    return turned / std::abs(arc.sweep);
}

QPointF pointOnArc(const ArcGeometry &arc, double fraction)
{
    const double t = arc.start + arc.sweep * fraction;
    return arc.center + arc.radius * QPointF(std::cos(t), std::sin(t));
}
} // namespace

QPointF elementMidpoint(const SectionVertex &a, const SectionVertex &b)
{
    const QPointF mid(0.5 * (a.x + b.x), 0.5 * (a.y + b.y));
    const double c = chordLength(a, b);
    if (a.bulge == 0.0 || !(c > 0.0))
        return mid;
    const double sagitta = 0.5 * a.bulge * c;
    return mid + QPointF((b.y - a.y) / c, -(b.x - a.x) / c) * sagitta; // right normal
}

double bulgeThroughPoint(const SectionVertex &a, const SectionVertex &b, const QPointF &p)
{
    const double c = chordLength(a, b);
    if (!(c > 0.0) || !std::isfinite(c))
        return 0.0;
    const QPointF d = p - QPointF(0.5 * (a.x + b.x), 0.5 * (a.y + b.y));
    const double sagitta =
        (d.x() * (b.y - a.y) - d.y() * (b.x - a.x)) / c; // along the right normal
    return std::clamp(2.0 * sagitta / c, -1.0, 1.0);
}

bool splitElement(const SectionVertex &a, const SectionVertex &b, const QPointF &p, QPointF *at,
                  double *bulgeFirst, double *bulgeSecond)
{
    const double c = chordLength(a, b);
    if (!(c > 0.0))
        return false;
    ArcGeometry arc;
    if (!arcOf(a, b, &arc)) {
        const double t = ((p.x() - a.x) * (b.x - a.x) + (p.y() - a.y) * (b.y - a.y)) / (c * c);
        if (!(t > 0.0 && t < 1.0))
            return false;
        *at = QPointF(a.x + t * (b.x - a.x), a.y + t * (b.y - a.y));
        *bulgeFirst = *bulgeSecond = 0.0;
        return true;
    }
    const double f = sweepFraction(arc, std::atan2(p.y() - arc.center.y(), p.x() - arc.center.x()));
    if (!(f > 0.0 && f < 1.0))
        return false;
    *at = pointOnArc(arc, f);
    *bulgeFirst = std::tan(0.25 * arc.sweep * f);
    *bulgeSecond = std::tan(0.25 * arc.sweep * (1.0 - f));
    return true;
}

double distanceToElement(const SectionVertex &a, const SectionVertex &b, const QPointF &p)
{
    const double toA = std::hypot(p.x() - a.x, p.y() - a.y);
    const double toB = std::hypot(p.x() - b.x, p.y() - b.y);
    ArcGeometry arc;
    if (!arcOf(a, b, &arc)) {
        const double c2 = (b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y);
        if (!(c2 > 0.0))
            return toA;
        const double t = ((p.x() - a.x) * (b.x - a.x) + (p.y() - a.y) * (b.y - a.y)) / c2;
        if (t <= 0.0)
            return toA;
        if (t >= 1.0)
            return toB;
        return std::hypot(p.x() - (a.x + t * (b.x - a.x)), p.y() - (a.y + t * (b.y - a.y)));
    }
    const QPointF r = p - arc.center;
    if (sweepFraction(arc, std::atan2(r.y(), r.x())) <= 1.0)
        return std::abs(std::hypot(r.x(), r.y()) - arc.radius);
    return std::min(toA, toB);
}

QVector<QPointF> sampleElement(const SectionVertex &a, const SectionVertex &b,
                               double maxStepRadians)
{
    ArcGeometry arc;
    if (!arcOf(a, b, &arc) || !(maxStepRadians > 0.0))
        return {QPointF(a.x, a.y)};
    const int n = std::max(1, int(std::ceil(std::abs(arc.sweep) / maxStepRadians)));
    QVector<QPointF> out;
    out.reserve(n);
    out.append(QPointF(a.x, a.y));
    for (int k = 1; k < n; ++k)
        out.append(pointOnArc(arc, double(k) / n));
    return out;
}

QRectF boundaryBounds(const QVector<SectionVertex> &vertices)
{
    const int n = int(vertices.size());
    if (n == 0)
        return {};
    double x0 = vertices[0].x, x1 = x0, y0 = vertices[0].y, y1 = y0;
    const auto add = [&](double x, double y) {
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
    };
    for (int i = 0; i < n; ++i) {
        const SectionVertex &a = vertices[i];
        add(a.x, a.y);
        ArcGeometry arc;
        if (!arcOf(a, vertices[(i + 1) % n], &arc))
            continue;
        for (int q = 0; q < 4; ++q) // the arc's leftmost, rightmost, lowest and highest points
            if (sweepFraction(arc, q * 0.25 * kTwoPi) <= 1.0)
                add(arc.center.x() + arc.radius * std::cos(q * 0.25 * kTwoPi),
                    arc.center.y() + arc.radius * std::sin(q * 0.25 * kTwoPi));
    }
    return QRectF(QPointF(x0, y0), QPointF(x1, y1));
}

// ── Construction ────────────────────────────────────────────────────────────

SectionGeometryProvider::SectionGeometryProvider(QString name, QObject *parent)
    : SectionSource(parent), m_name(std::move(name))
{
    recompute_(); // an empty boundary still gets the engine's verdict
}

SectionGeometryProvider::~SectionGeometryProvider()
{
    swmm_xsect_free(m_section);
}

void SectionGeometryProvider::setName(QString newName)
{
    if (newName == m_name)
        return;
    const QString prev = m_name;
    m_name = std::move(newName);
    emit nameChanged(prev, m_name);
}

bool SectionGeometryProvider::refuse_(const QString &reason, QString *reasonOut)
{
    if (reasonOut)
        *reasonOut = reason;
    emit mutationRejected(reason);
    return false;
}

// ── Mutators ────────────────────────────────────────────────────────────────

bool SectionGeometryProvider::setAllVertices(QVector<SectionVertex> vertices, QString *reasonOut)
{
    const int bad = firstBadVertex(vertices);
    if (bad >= 0)
        return refuse_(tr("Vertex %1: coordinates must be numbers and the bulge between -1 and 1.")
                           .arg(bad + 1),
                       reasonOut);
    if (sameVertices(vertices, m_vertices, 0.0))
        return true;
    const int oldN = vertexCount();
    const int newN = int(vertices.size());
    m_vertices = std::move(vertices);
    const int common = std::min(oldN, newN);
    if (common > 0)
        emit verticesChanged(0, common);
    if (newN > oldN)
        emit verticesInserted(common, newN - oldN);
    if (newN < oldN)
        emit verticesRemoved(common, oldN - newN);
    recompute_();
    return true;
}

bool SectionGeometryProvider::setVertexAt(int i, double x, double y, QString *reasonOut)
{
    if (i < 0 || i >= vertexCount())
        return refuse_(tr("There is no vertex %1.").arg(i + 1), reasonOut);
    if (!std::isfinite(x) || !std::isfinite(y))
        return refuse_(tr("Vertex %1: coordinates must be numbers.").arg(i + 1), reasonOut);
    if (m_vertices[i].x == x && m_vertices[i].y == y)
        return true;
    m_vertices[i].x = x;
    m_vertices[i].y = y;
    emit verticesChanged(i, 1);
    recompute_();
    return true;
}

bool SectionGeometryProvider::setBulgeAt(int i, double bulge, QString *reasonOut)
{
    if (i < 0 || i >= vertexCount())
        return refuse_(tr("There is no vertex %1.").arg(i + 1), reasonOut);
    if (!std::isfinite(bulge) || std::abs(bulge) > 1.0)
        return refuse_(
            tr("Vertex %1: the bulge must be between -1 and 1 (a half circle).").arg(i + 1),
            reasonOut);
    if (m_vertices[i].bulge == bulge)
        return true;
    m_vertices[i].bulge = bulge;
    emit verticesChanged(i, 1);
    recompute_();
    return true;
}

bool SectionGeometryProvider::setArcRadiusAt(int i, double radius, QString *reasonOut)
{
    if (i < 0 || i >= vertexCount())
        return refuse_(tr("There is no vertex %1.").arg(i + 1), reasonOut);
    const SectionVertex &a = m_vertices[i];
    const SectionVertex &b = m_vertices[(i + 1) % vertexCount()];
    const double chord = chordLength(a, b);
    double bulge = 0.0;
    if (!bulgeForRadius(chord, radius, a.bulge < 0.0 ? -1.0 : 1.0, &bulge))
        return refuse_(tr("Segment %1: the radius must be at least half its chord (%2).")
                           .arg(i + 1)
                           .arg(0.5 * chord),
                       reasonOut);
    return setBulgeAt(i, bulge, reasonOut);
}

int SectionGeometryProvider::insertVertex(int at, const SectionVertex &v, QString *reasonOut)
{
    if (at < 0 || at > vertexCount()) {
        refuse_(tr("A vertex cannot be inserted at position %1.").arg(at + 1), reasonOut);
        return -1;
    }
    if (!finiteVertex(v) || std::abs(v.bulge) > 1.0) {
        refuse_(tr("The new vertex needs numeric coordinates and a bulge between -1 and 1."),
                reasonOut);
        return -1;
    }
    m_vertices.insert(at, v);
    emit verticesInserted(at, 1);
    recompute_();
    return at;
}

void SectionGeometryProvider::removeVerticesAt(QVector<int> indices)
{
    std::sort(indices.begin(), indices.end(), std::greater<int>());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    bool removed = false;
    for (int i : std::as_const(indices)) {
        if (i < 0 || i >= vertexCount())
            continue;
        m_vertices.removeAt(i);
        emit verticesRemoved(i, 1);
        removed = true;
    }
    if (removed)
        recompute_();
}

bool SectionGeometryProvider::setSectionFlags(double scale, bool open, QString *reasonOut)
{
    if (!std::isfinite(scale) || !(scale > 0.0))
        return refuse_(tr("The scale must be a positive number."), reasonOut);
    if (scale == m_scale && open == m_open)
        return true;
    m_scale = scale;
    m_open = open;
    emit flagsChanged();
    recompute_();
    return true;
}

bool SectionGeometryProvider::setUnitSystem(int unitSystem)
{
    if (unitSystem != SWMM_UNITS_US && unitSystem != SWMM_UNITS_SI)
        return false;
    if (unitSystem == m_unitSystem)
        return true;
    m_unitSystem = unitSystem;
    recompute_();
    return true;
}

// ── Params ──────────────────────────────────────────────────────────────────

bool SectionGeometryProvider::Params::operator==(const Params &o) const
{
    return scale == o.scale && open == o.open && sameVertices(vertices, o.vertices, 0.0);
}

bool SectionGeometryProvider::Params::sameAs(const Params &o, double relTol) const
{
    return std::abs(scale - o.scale) <=
               relTol * std::max({1.0, std::abs(scale), std::abs(o.scale)}) &&
           open == o.open && sameVertices(vertices, o.vertices, relTol);
}

SectionGeometryProvider::Params SectionGeometryProvider::params() const
{
    return {m_vertices, m_scale, m_open};
}

bool SectionGeometryProvider::setParams(const Params &p, QString *reasonOut)
{
    const int bad = firstBadVertex(p.vertices);
    if (bad >= 0)
        return refuse_(tr("Vertex %1: coordinates must be numbers and the bulge between -1 and 1.")
                           .arg(bad + 1),
                       reasonOut);
    if (!std::isfinite(p.scale) || !(p.scale > 0.0))
        return refuse_(tr("The scale must be a positive number."), reasonOut);
    const Params before = params();
    if (p == before)
        return true;
    m_vertices = p.vertices;
    m_scale = p.scale;
    m_open = p.open;
    if (!sameVertices(before.vertices, m_vertices, 0.0)) {
        if (!before.vertices.isEmpty())
            emit verticesRemoved(0, int(before.vertices.size()));
        if (!m_vertices.isEmpty())
            emit verticesInserted(0, vertexCount());
    }
    if (before.scale != m_scale || before.open != m_open)
        emit flagsChanged();
    recompute_();
    return true;
}

// ── Engine-computed state ───────────────────────────────────────────────────

void SectionGeometryProvider::recompute_()
{
    swmm_xsect_free(m_section);
    m_section = nullptr;

    const int n = vertexCount();
    QVector<double> x(std::max(n, 1)), y(std::max(n, 1)), b(std::max(n, 1));
    for (int i = 0; i < n; ++i) {
        x[i] = m_vertices[i].x;
        y[i] = m_vertices[i].y;
        b[i] = m_vertices[i].bulge;
    }

    SectionValidation v;
    if (swmm_xsect_validate_boundary(x.constData(), y.constData(), b.constData(), n, m_open ? 1 : 0,
                                     &v.code, &v.element, &v.partner, &v.piecesUsed,
                                     &v.piecesMax) != SWMM_OK)
        v.code = -1;
    if (const char *name = swmm_xsect_boundary_error_name(v.code))
        v.codeName = QString::fromUtf8(name);

    if (v.ok()) {
        SWMM_XSect h = nullptr;
        if (swmm_xsect_create_polygon(x.constData(), y.constData(), b.constData(), n, m_scale,
                                      m_open ? 1 : 0, m_unitSystem, &h) == SWMM_OK)
            m_section = h;
    }

    switch (v.code) {
    case 0:
        if (!m_section)
            v.message = tr("The engine could not build this section.");
        break;
    case 1:
        v.message = tr("A section needs at least three vertices.");
        break;
    case 2:
        v.message = tr("Segments %1 and %2 cross.").arg(v.element + 1).arg(v.partner + 1);
        break;
    case 3:
        v.message = tr("The boundary encloses no area.");
        break;
    case 4:
        v.message = tr("Vertex %1 has a value that is not a number.").arg(v.element + 1);
        break;
    case 5:
        v.message = tr("The section needs more pieces than the engine allows (%1): use fewer "
                       "vertices or gentler arcs.")
                        .arg(v.piecesMax);
        break;
    case 6:
        v.message = tr("The flow area does not grow with depth.");
        break;
    case 7:
        v.message = tr("Vertex %1: the bulge must be between -1 and 1.").arg(v.element + 1);
        break;
    default:
        v.message = v.codeName.isEmpty()
                        ? tr("The engine could not check this boundary.")
                        : tr("The engine refused this boundary (%1).").arg(v.codeName);
        break;
    }
    m_validation = v;
    emit sectionChanged();
}

bool SectionGeometryProvider::fullProperties(SectionFullProperties *out) const
{
    if (!m_section || !out)
        return false;
    SectionFullProperties f;
    if (swmm_xsect_full_properties(m_section, &f.depth, &f.area, &f.hydraulicRadius, &f.maxWidth,
                                   &f.sectionFactor, &f.maxFlowArea) != SWMM_OK)
        return false;
    *out = f;
    return true;
}

bool SectionGeometryProvider::propertiesAtDepth(double depth, SectionDepthProperties *out) const
{
    if (!m_section || !out)
        return false;
    SectionDepthProperties d;
    if (swmm_xsect_area_of_depth(m_section, depth, &d.area) != SWMM_OK ||
        swmm_xsect_width_of_depth(m_section, depth, &d.width) != SWMM_OK ||
        swmm_xsect_hydrad_of_depth(m_section, depth, &d.hydraulicRadius) != SWMM_OK)
        return false;
    *out = d;
    return true;
}

} // namespace openswmmvis::sectiongeometry
