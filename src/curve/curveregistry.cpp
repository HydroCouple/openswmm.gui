#include <QSignalBlocker>
/**
 * @file      curveregistry.cpp
 * @brief     CurveProvider instances.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "curve/curveregistry.h"

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_tables.h>
#include <openswmm/engine/openswmm_edit.h> // swmm_table_delete

#include <cmath>

namespace openswmmvis::curve
{

namespace
{
constexpr int kTableTypeTimeseries = 0; // openswmm::TableType::TIMESERIES

/*! Engine index of the CURVE named \p name (any curve type), or -1.
 *  swmm_table_index cannot be used: it returns a same-named timeseries
 *  first, and a curve and a timeseries may share a name.
 * @param[in] eng Borrowed engine inspected synchronously.
 * @param[in] name Curve identifier matched case-insensitively.
 * @return First matching non-timeseries table index, or -1 when none resolves.
 */
int curveTableIndex(SWMM_Engine eng, const QString &name)
{
    const int n = swmm_table_count(eng);
    for (int i = 0; i < n; ++i) {
        int type = -1;
        if (swmm_table_get_type(eng, i, &type) != SWMM_OK || type == kTableTypeTimeseries)
            continue;
        const char *id = swmm_table_id(eng, i);
        if (id && name.compare(QString::fromUtf8(id), Qt::CaseInsensitive) == 0)
            return i;
    }
    return -1;
}
} // namespace

CurveRegistry::CurveRegistry(QObject *parent) : QObject(parent) {}

CurveRegistry::~CurveRegistry() = default;

CurveProvider *CurveRegistry::findByName(const QString &name) const
{
    return m_byLowerName.value(name.toLower(), nullptr);
}

CurveProvider *CurveRegistry::create(const QString &name, CurveType type)
{
    if (name.isEmpty() || hasName(name))
        return nullptr;
    auto *p = new CurveProvider(name, type, this);
    m_providers.push_back(p);
    m_byLowerName.insert(name.toLower(), p);

    connect(p, &CurveProvider::nameChanged, this,
            [this, p](const QString &prev, const QString &now) {
                m_byLowerName.remove(prev.toLower());
                m_byLowerName.insert(now.toLower(), p);
                emit providerRenamed(p, prev, now);
            });

    // Point and type edits are mirrored as they happen, so a curve that is
    // already referenced (a pump) never sits stale in the engine while its
    // editor is open.
    connect(p, &CurveProvider::pointsChanged, this, [this, p](int, int) { pushPoints(p); });
    connect(p, &CurveProvider::pointsInserted, this, [this, p](int, int) { pushPoints(p); });
    connect(p, &CurveProvider::pointsRemoved, this, [this, p](int, int) { pushPoints(p); });
    connect(p, &CurveProvider::typeChanged, this, [this, p](CurveType, CurveType now) {
        if (!m_engineHandle)
            return;
        auto *eng = static_cast<SWMM_Engine>(m_engineHandle);
        const int idx = curveTableIndex(eng, p->name());
        if (idx >= 0)
            swmm_table_set_type(eng, idx, static_cast<int>(now));
    });

    // Reach the engine at creation: pickers list curves from the engine and
    // setters (pump, storage, outlet, tidal) resolve names there, so a curve
    // that lived only in this registry could not be chosen until its editor
    // closed. Skipped when the engine already has it (loadFromEngine).
    if (m_engineHandle) {
        auto *eng = static_cast<SWMM_Engine>(m_engineHandle);
        if (curveTableIndex(eng, name) < 0 &&
            swmm_curve_add(eng, name.toUtf8().constData(), static_cast<int>(type)) == SWMM_OK)
            pushPoints(p);
    }

    emit providerAdded(p);
    return p;
}

void CurveRegistry::pushPoints(CurveProvider *p)
{
    if (!m_engineHandle || !p)
        return;
    auto *eng = static_cast<SWMM_Engine>(m_engineHandle);
    const int idx = curveTableIndex(eng, p->name());
    if(idx<0)return;
    QVector<double> xs,ys;for(const auto &point:p->points()){xs<<point.x;ys<<point.y;}
    if(swmm_table_replace_points(eng,idx,xs.constData(),ys.constData(),xs.size(),0,0,nullptr)!=SWMM_OK){
        const QSignalBlocker block(p);QVector<CurvePoint> points;int n=0;swmm_table_get_point_count(eng,idx,&n);
        for(int i=0;i<n;++i){double x=0,y=0;swmm_table_get_point(eng,idx,i,&x,&y);points<<CurvePoint{x,y};}p->setAllPoints(points);
        return;
    }
    // The engine builds a CUSTOM conduit's section only when its link is set, not when its shape
    // curve changes (HydroCouple/openswmm.engine#319): set each one drawn from this curve again.
    // A link the engine refuses (a curve of one point) keeps the section it had.
    if (p->type() != CurveType::Shape)
        return;
    QStringList rebuilt;
    for (int i = 0, n = swmm_link_count(eng); i < n; ++i) {
        int shape = -1;
        double g[4]{};
        if (swmm_link_get_xsect(eng, i, &shape, &g[0], &g[1], &g[2], &g[3]) == SWMM_OK &&
            shape == SWMM_XSECT_CUSTOM && std::isfinite(g[1]) && std::lround(g[1]) == idx &&
            swmm_link_set_xsect(eng, i, shape, g[0], g[1], g[2], g[3]) == SWMM_OK)
            rebuilt << QString::fromUtf8(swmm_link_id(eng, i));
    }
    if (!rebuilt.isEmpty())
        emit customSectionsRebuilt(rebuilt);
}

bool CurveRegistry::remove(CurveProvider *p)
{
    if (!p || !m_providers.contains(p))
        return false;
    // The engine refuses to delete a curve that a conduit section, pump, outlet, divider or
    // storage unit still uses (HydroCouple/openswmm.engine#325); keep the provider too, so this
    // list and the model agree.
    if (!engineCurveUsers(m_engineHandle, p->name()).isEmpty())
        return false;
    emit providerAboutToBeRemoved(p);

    // Delete the ENGINE table too (perf-plan Phase A3, and a bug fix: this
    // registry's saveToEngine only ever adds/updates, so a "deleted" curve
    // survived in the engine and reappeared in the written INP).
    if (m_engineHandle) {
        auto *eng = static_cast<SWMM_Engine>(m_engineHandle);
        const int idx = curveTableIndex(eng, p->name());
        if (idx >= 0)
            swmm_table_delete(eng, idx, nullptr);
    }

    m_byLowerName.remove(p->name().toLower());
    m_providers.removeOne(p);
    p->deleteLater();
    return true;
}

bool CurveRegistry::rename(CurveProvider *p, const QString &newName)
{
    if (!p || newName.isEmpty())
        return false;
    const bool caseOnly = p->name().compare(newName, Qt::CaseInsensitive) == 0;
    if (!caseOnly && hasName(newName))
        return false;
    // Engine first, as PatternRegistry::rename: the curve exists there from
    // creation, so renaming only the provider would leave the old table
    // behind and the next flush would add a second one.
    if (m_engineHandle) {
        auto *eng = static_cast<SWMM_Engine>(m_engineHandle);
        const int idx = curveTableIndex(eng, p->name());
        if (idx >= 0 && swmm_table_rename(eng, idx, newName.toUtf8().constData()) != SWMM_OK)
            return false;
    }
    p->setName(newName);
    return true;
}

int CurveRegistry::loadFromEngine(void *engineHandle)
{
    if (!engineHandle)
        return 0;
    auto *eng = static_cast<SWMM_Engine>(engineHandle);
    m_engineHandle = engineHandle; // remember so remove() can delete engine-side

    const int n = swmm_table_count(eng);
    int added = 0;
    for (int i = 0; i < n; ++i) {
        int typeInt = -1;
        if (swmm_table_get_type(eng, i, &typeInt) != SWMM_OK)
            continue;
        if (typeInt == kTableTypeTimeseries)
            continue; // skip timeseries
        if (typeInt < int(CurveType::Storage) || typeInt > int(CurveType::Pump5))
            continue;

        const char *cid = swmm_table_id(eng, i);
        if (!cid || !*cid)
            continue;
        const QString id = QString::fromUtf8(cid);
        if (hasName(id))
            continue;

        const auto type = static_cast<CurveType>(typeInt);
        CurveProvider *p = create(id, type);
        if (!p)
            continue;

        int nPts = 0;
        if (swmm_table_get_point_count(eng, i, &nPts) != SWMM_OK || nPts <= 0) {
            ++added;
            continue;
        }
        QVector<CurvePoint> pts;
        pts.reserve(nPts);
        for (int j = 0; j < nPts; ++j) {
            double x = 0.0, y = 0.0;
            if (swmm_table_get_point(eng, i, j, &x, &y) != SWMM_OK)
                continue;
            pts.push_back({x, y});
        }
        p->setAllPoints(std::move(pts));
        ++added;
    }
    return added;
}

int CurveRegistry::loadFromEngine(void *engineHandle, const QString &onlyName)
{
    CurveProvider *p = findByName(onlyName);
    if (!engineHandle || !p)
        return 0;
    auto *eng = static_cast<SWMM_Engine>(engineHandle);
    const int idx = curveTableIndex(eng, onlyName);
    int typeInt = -1, n = 0;
    if (idx < 0 || swmm_table_get_type(eng, idx, &typeInt) != SWMM_OK ||
        swmm_table_get_point_count(eng, idx, &n) != SWMM_OK)
        return 0;
    CurveProvider::Params now;
    now.type = static_cast<CurveType>(typeInt);
    for (int j = 0; j < n; ++j) {
        double x = 0.0, y = 0.0;
        if (swmm_table_get_point(eng, idx, j, &x, &y) == SWMM_OK)
            now.points.push_back({x, y});
    }
    const QSignalBlocker quiet(p); // the engine already holds it: no mirroring back
    p->setParams(now);
    return 1;
}

int CurveRegistry::engineTableIndex(void *engineHandle, const QString &name)
{
    return engineHandle ? curveTableIndex(static_cast<SWMM_Engine>(engineHandle), name) : -1;
}

QStringList CurveRegistry::engineCurveUsers(void *engineHandle, const QString &name)
{
    const int idx = engineTableIndex(engineHandle, name);
    if (idx < 0)
        return {};
    auto *eng = static_cast<SWMM_Engine>(engineHandle);
    SWMM_ImpactReport report{};
    if (swmm_table_analyze_impact(eng, idx, &report) != SWMM_OK)
        return {};
    // The report's other entries (outfalls, gages, inflows, patterns) are cleared by the delete.
    QStringList users;
    for (int i = 0; i < report.n_entries; ++i) {
        const SWMM_ImpactEntry &e = report.entries[i];
        const QByteArray field(e.field ? e.field : "");
        if (e.obj_type == SWMM_REF_LINK && (field == "xsect_curve" || field == "pump_curve"))
            users << QString::fromUtf8(swmm_link_id(eng, e.obj_idx));
        else if (e.obj_type == SWMM_REF_NODE &&
                 (field == "storage_curve" || field == "divider_curve"))
            users << QString::fromUtf8(swmm_node_id(eng, e.obj_idx));
    }
    swmm_impact_report_free(&report);
    return users;
}

int CurveRegistry::saveToEngine(void *engineHandle)
{
    if (!engineHandle)
        return 0;
    auto *eng = static_cast<SWMM_Engine>(engineHandle);
    m_engineHandle = engineHandle; // remember so remove() can delete engine-side
    int written = 0;

    for (CurveProvider *p : std::as_const(m_providers)) {
        if (!p)
            continue;
        const QByteArray idUtf8 = p->name().toUtf8();
        int idx = curveTableIndex(eng, p->name());
        if (idx < 0) {
            if (swmm_curve_add(eng, idUtf8.constData(), static_cast<int>(p->type())) != SWMM_OK)
                continue;
            idx = curveTableIndex(eng, p->name());
            if (idx < 0)
                continue;
        } else {
            swmm_table_set_type(eng, idx, static_cast<int>(p->type()));
        }
        // Replace all points: clear then bulk add.
        if (swmm_table_clear(eng, idx) != SWMM_OK)
            continue;
        bool ok = true;
        for (const auto &pt : p->points()) {
            if (swmm_table_add_point(eng, idx, pt.x, pt.y) != SWMM_OK) {
                ok = false;
                break;
            }
        }
        if (ok)
            ++written;
    }
    return written;
}

int CurveRegistry::saveToEngine()
{
    return saveToEngine(m_engineHandle);
}

} // namespace openswmmvis::curve
