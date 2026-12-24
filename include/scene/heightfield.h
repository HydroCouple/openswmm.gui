/**
 * @file      heightfield.h
 * @brief     3D globe viewer P3: the displayed terrain surface, read on the GUI thread.
 * @details   Plan section 4.4 and the P3 sub-plan (P3.4). The camera's picks and the network
 *            snapshot need the surface the tiles draw: heightAt() reads the deepest height tile the
 *            provider has cached for a position (bilinear between its texels, as the vertex shader
 *            does) and applies the display's exaggeration about the base height, feathered by the
 *            apron weight. hit() marches a ray from where it enters the shell under maxHeight()
 *            toward the surface in steps of one height cell at the deepest level, then bisects to
 *            a centimeter. The surface has one of three kinds (SurfaceKind): the terrain when a
 *            provider has one; else a 2D mesh's bed (MeshBedProvider), exaggerated about the base
 *            height; else the reference plane at the base height, the datum the model rests on
 *            without a ground. Where the terrain has no height (no tile, apron weight 0) the
 *            surface is the datum too, never the bare ellipsoid.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_HEIGHTFIELD_H
#define OPENSWMMVIS_SCENE_HEIGHTFIELD_H

#include "scene/geoframe.h"
#include "scene/scenemath.h"
#include "scene/surfacekind.h"

#include <optional>

namespace openswmmvis::scene
{

class HeightTileProvider;

/*!
 * \class MeshBedProvider
 * \brief A 2D mesh's bed, sampled on the GUI thread: the ground without a terrain.
 */
class MeshBedProvider
{
public:
    virtual ~MeshBedProvider() = default;
    /*! \brief The bed, meters over the ellipsoid, under a position; nothing outside the mesh. */
    [[nodiscard]] virtual std::optional<double> bedAt(double lonDeg, double latDeg) const = 0;
    /*! \brief The lowest bed, meters; greater than maxBed() when the mesh is empty. */
    [[nodiscard]] virtual double minBed() const = 0;
    /*! \brief The highest bed, meters. */
    [[nodiscard]] virtual double maxBed() const = 0;
    /*! \brief A typical cell's size, meters: hit() marches the bed in these steps. */
    [[nodiscard]] virtual double cellMeters() const = 0;
};

/*!
 * \class HeightField
 * \brief The displayed surface; see the file description.
 */
class HeightField
{
public:
    static constexpr double kBisectMeters = 0.01; ///< hit() resolves the surface to this.
    static constexpr int kMaxSteps = 20000;       ///< hit() gives up after this many cells.

    using SurfaceKind = openswmmvis::scene::SurfaceKind; ///< scene/surfacekind.h

    /*! \brief Where the height tiles come from; null for no terrain. Not owned. */
    void setProvider(HeightTileProvider *provider) { m_provider = provider; }
    [[nodiscard]] HeightTileProvider *provider() const { return m_provider; }
    /*! \brief The 2D mesh's bed, the ground when no terrain is set; null for none. Not owned. */
    void setMeshBed(const MeshBedProvider *bed) { m_meshBed = bed; }
    [[nodiscard]] const MeshBedProvider *meshBed() const { return m_meshBed; }
    /*! \brief Mesh drape (owner 2026-12-09): where the 2D mesh goes; see meshOnGround(). */
    void setMeshPlacement(MeshPlacement placement) { m_meshPlacement = placement; }
    [[nodiscard]] MeshPlacement meshPlacement() const { return m_meshPlacement; }
    /*!
     * \brief The 2D mesh and what lies on it take the ground's height (heightAt: the terrain,
     *        else the plane) rather than their bed: Draped.
     */
    [[nodiscard]] bool meshOnGround() const { return m_meshPlacement == MeshPlacement::Draped; }
    /*! \brief The display's exaggeration about the base height (R6). */
    void setRelief(double exaggeration, double baseHeight);
    /*!
     * \brief Scalability S5b (2026-12-12): the copy a worker may read: the relief, the mesh's
     *        placement, and the terrain's tiles while the mesh lies on a terrain (read on
     *        workers already); never the mesh bed (the 2D layer's, on the GUI thread). What the
     *        locator's and the bare geometry's jobs build from.
     */
    [[nodiscard]] HeightField forWorker() const;
    [[nodiscard]] double exaggeration() const { return m_exaggeration; }
    [[nodiscard]] double baseHeight() const { return m_baseHeight; }
    /*! \brief A height over the ellipsoid as the display shows it: exaggerated about the base. */
    [[nodiscard]] double relief(double meters) const
    {
        return m_baseHeight + (meters - m_baseHeight) * m_exaggeration;
    }

    /*! \brief A provider with a terrain is set. */
    [[nodiscard]] bool hasTerrain() const;
    /*! \brief The terrain when there is one, else a mesh bed when one is set, else the plane. */
    [[nodiscard]] SurfaceKind kind() const;
    /*! \brief A ground (terrain or mesh bed) is under the model, not just the plane. */
    [[nodiscard]] bool hasSurface() const { return kind() != SurfaceKind::Reference; }
    /*!
     * \brief The displayed height over the ellipsoid at a position, meters. Terrain: the deepest
     *        cached tile's bilinear height, exaggerated about the base, feathered to the base by
     *        its apron weight; the base where no tile is cached or the terrain has no data. Mesh:
     *        the bed exaggerated about the base, the base outside the mesh. Else the base.
     */
    [[nodiscard]] double heightAt(double lonDeg, double latDeg) const;
    /*!
     * \brief heightAt where a ground lies under the position: a cached terrain tile with data, or
     *        the mesh inside its footprint. Nothing elsewhere, and everywhere over the plane: what
     *        stands there (the network's stems and ground rings) has no ground to meet.
     */
    [[nodiscard]] std::optional<double> groundAt(double lonDeg, double latDeg) const;
    /*! \brief The most the displayed surface rises over the ellipsoid, meters (at least the base). */
    [[nodiscard]] double maxHeight() const;
    /*! \brief One height cell at the deepest level, meters along a parallel at \p latDeg. */
    [[nodiscard]] double cellMeters(double latDeg) const;
    /*!
     * \brief Where a ray meets the surface raised by \p above meters.
     * \return Nothing where the ray misses it. The plane's intersection without a ground; the
     *         ellipsoid's in a flat frame.
     */
    [[nodiscard]] std::optional<Vec3d> hit(const GeoFrame &frame, const Vec3d &origin,
                                           const Vec3d &direction, double above = 0.0) const;

private:
    HeightTileProvider *m_provider = nullptr;
    const MeshBedProvider *m_meshBed = nullptr;
    MeshPlacement m_meshPlacement = MeshPlacement::AtBed;
    double m_exaggeration = 1.0;
    double m_baseHeight = 0.0;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_HEIGHTFIELD_H
