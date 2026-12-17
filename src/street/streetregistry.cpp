/**
 * @file      streetregistry.cpp
 * @brief     Mirrors TransectRegistry.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "street/streetregistry.h"

#include <openswmm/engine/openswmm_edit.h>
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_infrastructure.h>
#include <openswmm/engine/openswmm_links.h>

#include <QSignalBlocker>

#include <array>
#include <cmath>

namespace openswmmvis::street
{

namespace
{

/*! The engine's values of street \p idx, in swmm_street_get_params order. */
std::array<double, 10> engineParams(SWMM_Engine eng, int idx)
{
    std::array<double, 10> v{};
    int sides = 0;
    swmm_street_get_params(eng, idx, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &sides, &v[7], &v[8],
                           &v[9]);
    v[6] = sides;
    return v;
}

} // namespace

StreetRegistry::StreetRegistry(QObject *parent) : QObject(parent) {}

StreetRegistry::~StreetRegistry() = default;

StreetProvider *StreetRegistry::findByName(const QString &name) const
{
    return m_byLowerName.value(name.toLower(), nullptr);
}

void StreetRegistry::wireProviderSignals_(StreetProvider *p)
{
    if (!p)
        return;
    connect(p, &StreetProvider::nameChanged, this,
            [this, p](const QString &prev, const QString &now) {
                m_byLowerName.remove(prev.toLower());
                m_byLowerName.insert(now.toLower(), p);
                emit providerRenamed(p, prev, now);
            });
    connect(p, &StreetProvider::paramsChanged, this,
            [this, p]() { emit providerParamsChanged(p); });
}

StreetProvider *StreetRegistry::create(const QString &name)
{
    if (name.isEmpty() || hasName(name))
        return nullptr;
    auto *p = new StreetProvider(name, this);
    m_providers.push_back(p);
    m_byLowerName.insert(name.toLower(), p);
    wireProviderSignals_(p);
    // Reach the engine at creation so the object can be selected where it
    // is referenced (pickers list engine names, setters resolve them there)
    // while its editor is still open. Parameters follow through
    // saveToEngine. Skipped when the engine already has it (loadFromEngine).
    if (m_engineHandle) {
        auto *eng = static_cast<SWMM_Engine>(m_engineHandle);
        const QByteArray id = name.toUtf8();
        if (swmm_street_index(eng, id.constData()) < 0)
            swmm_street_add(eng, id.constData());
    }

    emit providerAdded(p);
    return p;
}

void StreetRegistry::remove(StreetProvider *p)
{
    if (!p || !m_providers.contains(p))
        return;
    emit providerAboutToBeRemoved(p);

    // The engine copy exists from creation, so it goes too; otherwise the
    // object survived in the saved .inp and came back on the next load.
    if (m_engineHandle) {
        auto *eng = static_cast<SWMM_Engine>(m_engineHandle);
        const int idx = swmm_street_index(eng, p->name().toUtf8().constData());
        if (idx >= 0)
            swmm_street_delete(eng, idx, nullptr);
    }

    m_byLowerName.remove(p->name().toLower());
    m_providers.removeOne(p);
    p->deleteLater();
}

bool StreetRegistry::rename(StreetProvider *p, const QString &newName)
{
    if (!p || newName.isEmpty())
        return false;
    const bool caseOnly = p->name().compare(newName, Qt::CaseInsensitive) == 0;
    if (!caseOnly && hasName(newName))
        return false;

    // Rename in the engine too. Without this, saveToEngine saw an unknown
    // name and ADDED a second street, orphaning the original with its
    // cross-section parameters and conduit references.
    if (m_engineHandle) {
        auto *eng = static_cast<SWMM_Engine>(m_engineHandle);
        const int idx = swmm_street_index(eng, p->name().toUtf8().constData());
        if (idx >= 0 && swmm_street_rename(eng, idx, newName.toUtf8().constData()) != SWMM_OK)
            return false;
    }

    p->setName(newName);
    return true;
}

int StreetRegistry::loadFromEngine(void *engineHandle, const QString &onlyName)
{
    if (!engineHandle)
        return 0;
    auto *eng = static_cast<SWMM_Engine>(engineHandle);
    m_engineHandle = engineHandle;

    const int n = swmm_street_count(eng);
    if (n <= 0)
        return 0;

    int added = 0;
    for (int i = 0; i < n; ++i) {
        const char *cid = swmm_street_id(eng, i);
        if (!cid || !*cid)
            continue;
        const QString id = QString::fromUtf8(cid);
        if (!onlyName.isEmpty() && id.compare(onlyName, Qt::CaseInsensitive) != 0)
            continue;
        if (onlyName.isEmpty() && hasName(id))
            continue;

        StreetProvider *p = findByName(id);
        if (!p) p = create(id);
        if (!p)
            continue;

        double tCrown = 0.0, hCurb = 0.0, sx = 0.0, nRoad = 0.0;
        double gutterDep = 0.0, gutterW = 0.0;
        int sides = 2;
        double backW = 0.0, backSlope = 0.0, backN = 0.0;
        if (swmm_street_get_params(eng, i, &tCrown, &hCurb, &sx, &nRoad, &gutterDep, &gutterW,
                                   &sides, &backW, &backSlope, &backN) == SWMM_OK) {
            p->setCrownWidth(tCrown);
            p->setCurbHeight(hCurb);
            p->setCrossSlope(sx);
            p->setRoadRoughness(nRoad);
            p->setGutterDepression(gutterDep);
            p->setGutterWidth(gutterW);
            p->setSides(sides);
            p->setBackingWidth(backW);
            p->setBackingSlope(backSlope);
            p->setBackingRoughness(backN);
        }
        ++added;
    }
    return added;
}

QStringList StreetRegistry::streetLinks(const QString &name) const
{
    QStringList links;
    auto *eng = static_cast<SWMM_Engine>(m_engineHandle);
    const int street = eng ? swmm_street_index(eng, name.toUtf8().constData()) : -1;
    for (int i = 0, n = street >= 0 ? swmm_link_count(eng) : 0; i < n; ++i) {
        int shape = -1;
        double g[4]{};
        if (swmm_link_get_xsect(eng, i, &shape, &g[0], &g[1], &g[2], &g[3]) == SWMM_OK &&
            shape == SWMM_XSECT_STREET && std::isfinite(g[0]) && std::lround(g[0]) == street)
            links << QString::fromUtf8(swmm_link_id(eng, i));
    }
    return links;
}

void StreetRegistry::writeStreet(StreetProvider *live, const StreetProvider::Params &target)
{
    {
        // Announced once the engine holds it, with the conduits drawn from it built again.
        const QSignalBlocker quiet(live);
        live->setParams(target);
        saveToEngine(m_engineHandle, live->name());
    }
    emit live->paramsChanged(); // views, its conduits and the project's edited mark follow
}

int StreetRegistry::saveToEngine()
{
    return saveToEngine(m_engineHandle);
}

int StreetRegistry::saveToEngine(void *engineHandle, const QString &onlyName)
{
    if (!engineHandle)
        return 0;
    auto *eng = static_cast<SWMM_Engine>(engineHandle);
    m_engineHandle = engineHandle;

    int written = 0;
    for (StreetProvider *p : m_providers) {
        if (!onlyName.isEmpty() && p->name().compare(onlyName, Qt::CaseInsensitive) != 0)
            continue;
        const QByteArray idUtf8 = p->name().toUtf8();
        int idx = swmm_street_index(eng, idUtf8.constData());
        if (idx < 0) {
            if (swmm_street_add(eng, idUtf8.constData()) != SWMM_OK)
                continue;
            idx = swmm_street_index(eng, idUtf8.constData());
            if (idx < 0)
                continue;
        }
        const std::array<double, 10> before = engineParams(eng, idx);
        swmm_street_set_params(eng, idx, p->crownWidth(), p->curbHeight(), p->crossSlope(),
                               p->roadRoughness(), p->gutterDepression(), p->gutterWidth(),
                               p->sides(), p->backingWidth(), p->backingSlope(),
                               p->backingRoughness());
        ++written;
        // The engine builds a STREET conduit's section only when its link is set, not when its
        // street changes (HydroCouple/openswmm.engine#319): set each one drawn from a changed
        // street again. Each set keeps one more section table until the model is reopened, so
        // an unchanged street sets none.
        if (engineParams(eng, idx) == before)
            continue;
        for (const QString &link : streetLinks(p->name())) {
            const int i = swmm_link_index(eng, link.toUtf8().constData());
            int shape = -1;
            double g[4]{};
            swmm_link_get_xsect(eng, i, &shape, &g[0], &g[1], &g[2], &g[3]);
            swmm_link_set_xsect(eng, i, shape, g[0], g[1], g[2], g[3]);
        }
    }
    return written;
}

} // namespace openswmmvis::street
