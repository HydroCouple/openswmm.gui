/**
 * @file      sectiongeometryregistry.cpp
 * @brief     One SectionGeometryProvider per XPOLYGON curve, written to the engine on save.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "sectiongeometry/sectiongeometryregistry.h"

#include <openswmm/engine/openswmm_edit.h> // swmm_table_delete
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_tables.h>

#include <QDebug>
#include <QHash>

#include <cmath>
#include <utility>

namespace openswmmvis::sectiongeometry
{

namespace
{
constexpr int kTableTypeTimeseries = 0; // openswmm::TableType::TIMESERIES
constexpr int kTableTypeXpolygon = 13;  // openswmm::TableType::CURVE_XPOLYGON

/*! Index of the curve named \p name with a type \p accept allows, or -1. Curves of every type
 *  share one namespace; a time series may share a curve's name. */
template <typename Accept> int curveIndex(SWMM_Engine eng, const QString &name, Accept accept)
{
    const int n = swmm_table_count(eng);
    for (int i = 0; i < n; ++i) {
        int type = -1;
        if (swmm_table_get_type(eng, i, &type) != SWMM_OK || type == kTableTypeTimeseries ||
            !accept(type))
            continue;
        const char *id = swmm_table_id(eng, i);
        if (id && name.compare(QString::fromUtf8(id), Qt::CaseInsensitive) == 0)
            return i;
    }
    return -1;
}

int xpolygonIndex(SWMM_Engine eng, const QString &name)
{
    return curveIndex(eng, name, [](int t) { return t == kTableTypeXpolygon; });
}

/*! True when a curve of another type holds \p name. */
bool otherCurveHolds(SWMM_Engine eng, const QString &name)
{
    return curveIndex(eng, name, [](int t) { return t != kTableTypeXpolygon; }) >= 0;
}

QVector<SectionVertex> readVertices(SWMM_Engine eng, int idx)
{
    QVector<SectionVertex> out;
    int n = 0;
    if (swmm_table_get_point_count(eng, idx, &n) != SWMM_OK)
        return out;
    out.reserve(n);
    for (int j = 0; j < n; ++j) {
        SectionVertex v;
        if (swmm_curve_get_vertex(eng, idx, j, &v.x, &v.y, &v.bulge) == SWMM_OK)
            out.push_back(v);
    }
    return out;
}

void readInto(SWMM_Engine eng, int idx, SectionGeometryProvider *p)
{
    int unitSystem = 0;
    if (swmm_get_unit_system(eng, &unitSystem) == SWMM_OK)
        p->setUnitSystem(unitSystem);
    QString reason;
    if (!p->setAllVertices(readVertices(eng, idx), &reason))
        qWarning().noquote() << "[section-geometry-load]" << p->name() << reason;
}

/*! POLYGON links of \p eng by the index of the curve they are drawn from, in link order. */
QHash<int, QVector<int>> polygonLinksByCurve(SWMM_Engine eng)
{
    QHash<int, QVector<int>> links;
    const int n = swmm_link_count(eng);
    for (int i = 0; i < n; ++i) {
        int shape = -1;
        double g[4]{};
        if (swmm_link_get_xsect(eng, i, &shape, &g[0], &g[1], &g[2], &g[3]) == SWMM_OK &&
            shape == SWMM_XSECT_POLYGON && std::isfinite(g[2]) && g[2] >= 0)
            links[int(std::lround(g[2]))].append(i);
    }
    return links;
}

/*! Set each link of \p links again with its own scale and open flag: the engine compiles a
 *  POLYGON link's section when the link is set, not when its curve changes.
 *  @return Names of the links the engine rebuilt. */
QStringList rebuildLinks(SWMM_Engine eng, const QVector<int> &links)
{
    QStringList rebuilt;
    for (const int i : links) {
        int shape = -1;
        double g[4]{};
        if (swmm_link_get_xsect(eng, i, &shape, &g[0], &g[1], &g[2], &g[3]) == SWMM_OK &&
            swmm_link_set_xsect(eng, i, shape, g[0], g[1], g[2], g[3]) == SWMM_OK)
            rebuilt << QString::fromUtf8(swmm_link_id(eng, i));
    }
    return rebuilt;
}
} // namespace

SectionGeometryRegistry::SectionGeometryRegistry(QObject *parent) : QObject(parent) {}

SectionGeometryRegistry::~SectionGeometryRegistry() = default;

SectionGeometryProvider *SectionGeometryRegistry::findByName(const QString &name) const
{
    return m_byLowerName.value(name.toLower(), nullptr);
}

void SectionGeometryRegistry::wireProvider_(SectionGeometryProvider *p)
{
    connect(p, &SectionGeometryProvider::nameChanged, this,
            [this, p](const QString &prev, const QString &now) {
                m_byLowerName.remove(prev.toLower());
                m_byLowerName.insert(now.toLower(), p);
                emit providerRenamed(p, prev, now);
            });
    const auto vertices = [this, p](int, int) { emit providerVerticesChanged(p); };
    connect(p, &SectionGeometryProvider::verticesChanged, this, vertices);
    connect(p, &SectionGeometryProvider::verticesInserted, this, vertices);
    connect(p, &SectionGeometryProvider::verticesRemoved, this, vertices);
}

SectionGeometryProvider *SectionGeometryRegistry::create(const QString &name)
{
    if (name.isEmpty() || hasName(name))
        return nullptr;
    auto *eng = static_cast<SWMM_Engine>(m_engineHandle);
    if (eng && otherCurveHolds(eng, name))
        return nullptr;

    auto *p = new SectionGeometryProvider(name, this);
    m_providers.push_back(p);
    m_byLowerName.insert(name.toLower(), p);
    wireProvider_(p);
    // Reach the engine at once so a link can name the curve while its editor is open; the
    // vertices follow on save. Skipped when the engine already has it (loadFromEngine).
    if (eng) {
        int unitSystem = 0;
        if (swmm_get_unit_system(eng, &unitSystem) == SWMM_OK)
            p->setUnitSystem(unitSystem);
        if (xpolygonIndex(eng, name) < 0)
            swmm_curve_add(eng, name.toUtf8().constData(), kTableTypeXpolygon);
    }
    emit providerAdded(p);
    return p;
}

bool SectionGeometryRegistry::remove(SectionGeometryProvider *p)
{
    if (!p || !m_providers.contains(p))
        return false;
    // The engine refuses to delete a boundary a POLYGON link still draws from
    // (HydroCouple/openswmm.engine#325); keep the provider too, so this list and the model agree.
    if (!engineCurveLinks(m_engineHandle, p->name()).isEmpty())
        return false;
    emit providerAboutToBeRemoved(p);
    if (auto *eng = static_cast<SWMM_Engine>(m_engineHandle)) {
        const int idx = xpolygonIndex(eng, p->name());
        if (idx >= 0)
            swmm_table_delete(eng, idx, nullptr);
    }
    m_byLowerName.remove(p->name().toLower());
    m_providers.removeOne(p);
    p->deleteLater();
    return true;
}

bool SectionGeometryRegistry::rename(SectionGeometryProvider *p, const QString &newName)
{
    if (!p || newName.isEmpty())
        return false;
    const bool caseOnly = p->name().compare(newName, Qt::CaseInsensitive) == 0;
    if (!caseOnly && hasName(newName))
        return false;
    // Engine first, as TransectRegistry::rename: renaming only the provider would leave the old
    // curve behind and the next save would add a second one.
    if (auto *eng = static_cast<SWMM_Engine>(m_engineHandle)) {
        if (!caseOnly && otherCurveHolds(eng, newName))
            return false;
        const int idx = xpolygonIndex(eng, p->name());
        if (idx >= 0 && swmm_table_rename(eng, idx, newName.toUtf8().constData()) != SWMM_OK)
            return false;
    }
    p->setName(newName);
    return true;
}

int SectionGeometryRegistry::loadFromEngine(void *engineHandle, const QString &onlyName)
{
    if (!engineHandle)
        return 0;
    auto *eng = static_cast<SWMM_Engine>(engineHandle);
    m_engineHandle = engineHandle;

    if (!onlyName.isEmpty()) {
        SectionGeometryProvider *p = findByName(onlyName);
        const int idx = xpolygonIndex(eng, onlyName);
        if (!p || idx < 0)
            return 0;
        readInto(eng, idx, p);
        return 1;
    }

    int added = 0;
    const int n = swmm_table_count(eng);
    for (int i = 0; i < n; ++i) {
        int type = -1;
        if (swmm_table_get_type(eng, i, &type) != SWMM_OK || type != kTableTypeXpolygon)
            continue;
        const char *cid = swmm_table_id(eng, i);
        if (!cid || !*cid || hasName(QString::fromUtf8(cid)))
            continue;
        if (SectionGeometryProvider *p = create(QString::fromUtf8(cid))) {
            readInto(eng, i, p);
            ++added;
        }
    }
    return added;
}

int SectionGeometryRegistry::saveToEngine(void *engineHandle, const QString &onlyName)
{
    if (!engineHandle)
        return 0;
    auto *eng = static_cast<SWMM_Engine>(engineHandle);
    m_engineHandle = engineHandle;

    int written = 0;
    QHash<int, QVector<int>> users; // POLYGON links by curve, read once at the first write
    bool usersRead = false;
    for (SectionGeometryProvider *p : std::as_const(m_providers)) {
        if (!onlyName.isEmpty() && p->name().compare(onlyName, Qt::CaseInsensitive) != 0)
            continue;
        int idx = xpolygonIndex(eng, p->name());
        if (idx < 0) {
            if (otherCurveHolds(eng, p->name()) ||
                swmm_curve_add(eng, p->name().toUtf8().constData(), kTableTypeXpolygon) != SWMM_OK)
                continue;
            idx = xpolygonIndex(eng, p->name());
            if (idx < 0)
                continue;
        }
        const int n = p->vertexCount();
        QVector<double> x(n), y(n), b(n);
        for (int i = 0; i < n; ++i) {
            x[i] = p->vertexAt(i).x;
            y[i] = p->vertexAt(i).y;
            b[i] = p->vertexAt(i).bulge;
        }
        // The engine checks the chain and keeps its curve when it refuses.
        if (swmm_curve_set_vertices(eng, idx, x.constData(), y.constData(), b.constData(), n) !=
            SWMM_OK)
            continue;
        ++written;
        if (!usersRead) {
            users = polygonLinksByCurve(eng);
            usersRead = true;
        }
        const QStringList rebuilt = rebuildLinks(eng, users.value(idx));
        if (!rebuilt.isEmpty())
            emit curveLinksRebuilt(p, rebuilt);
    }
    return written;
}

int SectionGeometryRegistry::saveToEngine()
{
    return saveToEngine(m_engineHandle);
}

int SectionGeometryRegistry::engineCurveIndex(void *engineHandle, const QString &name)
{
    return engineHandle ? xpolygonIndex(static_cast<SWMM_Engine>(engineHandle), name) : -1;
}

QStringList SectionGeometryRegistry::engineCurveNames(void *engineHandle)
{
    QStringList names;
    auto *eng = static_cast<SWMM_Engine>(engineHandle);
    const int n = eng ? swmm_table_count(eng) : 0;
    for (int i = 0; i < n; ++i) {
        int type = -1;
        const char *id = nullptr;
        if (swmm_table_get_type(eng, i, &type) == SWMM_OK && type == kTableTypeXpolygon &&
            (id = swmm_table_id(eng, i)) && *id)
            names << QString::fromUtf8(id);
    }
    return names;
}

QVector<SectionVertex> SectionGeometryRegistry::engineCurveVertices(void *engineHandle,
                                                                    const QString &name)
{
    const int idx = engineCurveIndex(engineHandle, name);
    return idx < 0 ? QVector<SectionVertex>{}
                   : readVertices(static_cast<SWMM_Engine>(engineHandle), idx);
}

QStringList SectionGeometryRegistry::engineCurveLinks(void *engineHandle, const QString &name)
{
    const int idx = engineCurveIndex(engineHandle, name);
    if (idx < 0)
        return {};
    auto *eng = static_cast<SWMM_Engine>(engineHandle);
    QStringList links;
    for (const int i : polygonLinksByCurve(eng).value(idx))
        links << QString::fromUtf8(swmm_link_id(eng, i));
    return links;
}

} // namespace openswmmvis::sectiongeometry
