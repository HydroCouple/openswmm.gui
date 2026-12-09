/**
 * @file      heightfield.h
 * @brief     3D globe viewer P3: the displayed terrain surface, read on the GUI thread.
 * @details   Plan section 4.4 and the P3 sub-plan (P3.4). The camera's picks and the network
 *            snapshot need the surface the tiles draw: heightAt() reads the deepest height tile the
 *            provider has cached for a position (bilinear between its texels, as the vertex shader
 *            does) and applies the display's exaggeration about the base height, feathered by the
 *            apron weight. hit() marches a ray from where it enters the shell under maxHeight()
 *            toward the surface in steps of one height cell at the deepest level, then bisects to
 *            a centimeter. Without a provider, or with one that has no terrain, the surface is the
 *            ellipsoid.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_HEIGHTFIELD_H
#define OPENSWMMVIS_SCENE_HEIGHTFIELD_H

#include "scene/geoframe.h"
#include "scene/scenemath.h"

#include <optional>

namespace openswmmvis::scene
{

class HeightTileProvider;

/*!
 * \class HeightField
 * \brief The displayed terrain surface; see the file description.
 */
class HeightField
{
public:
    static constexpr double kBisectMeters = 0.01; ///< hit() resolves the surface to this.
    static constexpr int kMaxSteps = 20000;       ///< hit() gives up after this many cells.

    /*! \brief Where the height tiles come from; null for no terrain. Not owned. */
    void setProvider(HeightTileProvider *provider) { m_provider = provider; }
    /*! \brief The display's exaggeration about the base height (R6). */
    void setRelief(double exaggeration, double baseHeight);
    [[nodiscard]] double exaggeration() const { return m_exaggeration; }
    [[nodiscard]] double baseHeight() const { return m_baseHeight; }
    /*! \brief A height over the ellipsoid as the display shows it: exaggerated about the base. */
    [[nodiscard]] double relief(double meters) const
    {
        return m_baseHeight + (meters - m_baseHeight) * m_exaggeration;
    }

    /*! \brief A provider with a terrain is set. */
    [[nodiscard]] bool hasTerrain() const;
    /*!
     * \brief The displayed height over the ellipsoid at a position, meters: the deepest cached
     *        tile's bilinear height, exaggerated about the base, times its apron weight. 0 where no
     *        tile is cached or the terrain has no data.
     */
    [[nodiscard]] double heightAt(double lonDeg, double latDeg) const;
    /*! \brief The most the displayed surface rises over the ellipsoid, meters (at least 0). */
    [[nodiscard]] double maxHeight() const;
    /*! \brief One height cell at the deepest level, meters along a parallel at \p latDeg. */
    [[nodiscard]] double cellMeters(double latDeg) const;
    /*!
     * \brief Where a ray meets the surface raised by \p above meters.
     * \return Nothing where the ray misses it. The ellipsoid's intersection without a terrain or
     *         in a flat frame.
     */
    [[nodiscard]] std::optional<Vec3d> hit(const GeoFrame &frame, const Vec3d &origin,
                                           const Vec3d &direction, double above = 0.0) const;

private:
    HeightTileProvider *m_provider = nullptr;
    double m_exaggeration = 1.0;
    double m_baseHeight = 0.0;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_HEIGHTFIELD_H
