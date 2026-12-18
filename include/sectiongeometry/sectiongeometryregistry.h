/**
 * @file      sectiongeometryregistry.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — project-scoped owner of one SectionGeometryProvider per XPOLYGON curve.
 *
 * Mirrors TransectRegistry: edits stay in the providers until saveToEngine() writes them, and
 * loadFromEngine(engine, name) reads back what the model kept, which is how an editor's Apply
 * checks its write. (CurveRegistry mirrors every edit at once; a boundary is often invalid in
 * the middle of an edit, and the engine refuses an invalid chain, so this registry does not.)
 * Engine I/O: XPOLYGON curves are table type 13 (swmm_curve_add, swmm_curve_get_vertex,
 * swmm_curve_set_vertices). Only vertices are persisted; scale and the open flag belong to links.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONGEOMETRY_SECTIONGEOMETRYREGISTRY_H
#define OPENSWMMVIS_SECTIONGEOMETRY_SECTIONGEOMETRYREGISTRY_H

#include "sectiongeometry/sectiongeometryprovider.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace openswmmvis::sectiongeometry
{

class SectionGeometryRegistry : public QObject
{
    Q_OBJECT

public:
    explicit SectionGeometryRegistry(QObject *parent = nullptr);
    ~SectionGeometryRegistry() override;

    /** @return Owned providers in load / creation order; removal invalidates a pointer. */
    QVector<SectionGeometryProvider *> providers() const { return m_providers; }
    int providerCount() const noexcept { return int(m_providers.size()); }
    /** @brief Case-insensitive lookup. @return The provider, or null. */
    SectionGeometryProvider *findByName(const QString &name) const;
    bool hasName(const QString &name) const { return findByName(name) != nullptr; }

    /*! \brief Create and own an empty boundary. With an engine bound, the XPOLYGON curve is added
     *  to it at once, so a link can name it before the first save.
     *  @return The provider, or null for an empty name, a name taken here, or a name another
     *          curve of the bound engine holds. */
    SectionGeometryProvider *create(const QString &name);
    /** @brief Delete the provider and its engine curve.
     *  @return False, changing nothing, for null or a stranger, or while a POLYGON link of the
     *          bound engine draws from the curve (engineCurveLinks), whose delete the engine
     *          refuses (HydroCouple/openswmm.engine#325); true otherwise. */
    bool remove(SectionGeometryProvider *p);
    /** @brief Rename the engine curve first, then the provider.
     *  @return False for an empty name, a name taken here or by another engine curve, or an
     *          engine refusal; true for a case-only change too. */
    bool rename(SectionGeometryProvider *p, const QString &newName);

    /*! \brief Load every XPOLYGON curve of \p engineHandle not already here, with the engine's
     *  unit system, and remember the engine. With \p onlyName, refresh that existing provider's
     *  vertices from the engine instead.
     *  @return Providers added; with \p onlyName, 1 when refreshed and 0 otherwise. */
    int loadFromEngine(void *engineHandle, const QString &onlyName = {});
    /*! \brief Write providers' vertices to \p engineHandle (adding a missing curve), set every
     *  POLYGON link drawn from a written curve again so its section follows (curveLinksRebuilt),
     *  and remember the engine. With \p onlyName, write that provider only.
     *  @return Curves the engine accepted. A boundary the engine refuses (invalid, fewer than three
     *          vertices) is not counted and leaves the engine curve as it was. */
    int saveToEngine(void *engineHandle, const QString &onlyName = {});
    /** @brief saveToEngine() on the engine last loaded from or saved to; 0 when none. */
    int saveToEngine();
    void *engineHandle() const noexcept { return m_engineHandle; }

    /** @return Table index of the XPOLYGON curve \p name in \p engineHandle, or -1. */
    static int engineCurveIndex(void *engineHandle, const QString &name);
    /** @return Names of the XPOLYGON curves in \p engineHandle, in table order. */
    static QStringList engineCurveNames(void *engineHandle);
    /** @return Vertices of the XPOLYGON curve \p name in \p engineHandle; empty when none. */
    static QVector<SectionVertex> engineCurveVertices(void *engineHandle, const QString &name);
    /** @return Names of the POLYGON links of \p engineHandle drawn from the XPOLYGON curve
     *  \p name, in link order. */
    static QStringList engineCurveLinks(void *engineHandle, const QString &name);

signals:
    void providerAdded(openswmmvis::sectiongeometry::SectionGeometryProvider *provider);
    void providerAboutToBeRemoved(openswmmvis::sectiongeometry::SectionGeometryProvider *provider);
    void providerRenamed(openswmmvis::sectiongeometry::SectionGeometryProvider *provider,
                         const QString &prevName, const QString &newName);
    /** @brief A provider's vertices changed (not yet saved to the engine). */
    void providerVerticesChanged(openswmmvis::sectiongeometry::SectionGeometryProvider *provider);
    /** @brief saveToEngine() wrote \p provider's curve and set \p links again, the POLYGON
     *  links drawn from it, in link order. */
    void curveLinksRebuilt(openswmmvis::sectiongeometry::SectionGeometryProvider *provider,
                           const QStringList &links);

private:
    void wireProvider_(SectionGeometryProvider *p);

    QVector<SectionGeometryProvider *> m_providers;
    QHash<QString, SectionGeometryProvider *> m_byLowerName;
    void *m_engineHandle = nullptr;
};

} // namespace openswmmvis::sectiongeometry

#endif // OPENSWMMVIS_SECTIONGEOMETRY_SECTIONGEOMETRYREGISTRY_H
