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

// ── Construction ────────────────────────────────────────────────────────────

SectionGeometryProvider::SectionGeometryProvider(QString name, QObject *parent)
    : QObject(parent), m_name(std::move(name))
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
