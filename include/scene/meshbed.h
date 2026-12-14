/**
 * @file      meshbed.h
 * @brief     3D globe viewer: a 2D mesh layer's bed as the HeightField's ground (SurfaceKind::Mesh).
 * @details   Datum round (owner 2026-12-09): without a terrain the 2D mesh's elevations are the
 *            ground the network stands on. LayerMeshBed reads the shown 2D results layer (its cells'
 *            beds, SI meters) or the 2D mesh layer (its native bed times the model's meters per
 *            unit) through their public accessors, from longitude and latitude through the scene's
 *            frame to the layer's scene coordinates. GlobeView owns one and re-sets it whenever the
 *            mesh source or its geometry revision changes.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_MESHBED_H
#define OPENSWMMVIS_SCENE_MESHBED_H

#include "scene/heightfield.h"

#include <QPointer>
#include <QtGlobal>

#include <limits>
#include <optional>

class SWMM2DMeshLayer;
class SWMM2DResultsLayer;

namespace openswmmvis::scene
{

class GeoFrame;

/*!
 * \class LayerMeshBed
 * \brief The 2D mesh's bed under a position, read from the results or the mesh layer. GUI thread.
 * \details Results layer: the cell under the position (its pick grid) and the mean of that cell's
 *          vertex beds (vertexBedElevations, SI meters); the drawn surface is linear between the
 *          vertices, so inside a sloping cell the two differ by less than half the cell's rise.
 *          Mesh layer: sampleZAt's barycentric bed in native units, times \p metersPerUnit. The
 *          bed's range and the cell size are cached by set() for HeightField's kind and march step;
 *          re-set when the layer's geomRevision() changes. Empty (minBed() > maxBed()) until set,
 *          after clear(), or when the layer has no cells or went away.
 */
class LayerMeshBed : public MeshBedProvider
{
public:
    /*! \brief Reads \p layer's cells; positions go through \p frame (not owned, outlives this). */
    void setResults(const SWMM2DResultsLayer *layer, const GeoFrame *frame);
    /*! \brief Reads \p layer's mesh, its beds times \p metersPerUnit; positions through \p frame. */
    void setMesh(const SWMM2DMeshLayer *layer, double metersPerUnit, const GeoFrame *frame);
    /*! \brief No mesh: empty. */
    void clear();

    /*! \brief No layer (none set, or it went away), or one without cells. */
    [[nodiscard]] bool isEmpty() const { return !(minBed() <= maxBed()); }
    /*! \brief The layer set, or null. */
    [[nodiscard]] const QObject *source() const;
    /*! \brief The layer's geomRevision() when set; 0 when empty. */
    [[nodiscard]] quint64 geomRevision() const { return m_revision; }
    /*! \brief S5e (2026-12-14), for tests: how many times setResults() read a layer's bed range
     *         (every vertex's bed). */
    [[nodiscard]] quint64 rangeReads() const { return m_rangeReads; }

    [[nodiscard]] std::optional<double> bedAt(double lonDeg, double latDeg) const override;
    /*! \brief The lowest bed, meters; +infinity when empty (then minBed() > maxBed()). */
    [[nodiscard]] double minBed() const override
    {
        return source() ? m_min : std::numeric_limits<double>::infinity();
    }
    [[nodiscard]] double maxBed() const override
    {
        return source() ? m_max : -std::numeric_limits<double>::infinity();
    }
    [[nodiscard]] double cellMeters() const override { return m_cellMeters; }

private:
    QPointer<const SWMM2DResultsLayer> m_results;
    QPointer<const SWMM2DMeshLayer> m_mesh;
    const GeoFrame *m_frame = nullptr;
    double m_metersPerUnit = 1.0;
    quint64 m_rangeReads = 0; ///< rangeReads().
    double m_min = std::numeric_limits<double>::infinity();
    double m_max = -std::numeric_limits<double>::infinity();
    double m_cellMeters = 10.0;
    quint64 m_revision = 0;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_MESHBED_H
