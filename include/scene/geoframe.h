/**
 * @file      geoframe.h
 * @brief     The 3D scene's world frame: canvas CRS to Earth-centered WGS84, or a flat plane.
 * @details   Plan section 4.4. A document whose canvas CRS is tied to the Earth draws on the globe:
 *            canvas coordinates go to longitude and latitude through PROJ (the app's
 *            SpatialReferenceSystem), then to Earth-centered, Earth-fixed WGS84 meters in closed
 *            form, in double. A document without such a CRS draws in the flat frame: world = canvas
 *            x, y and height in the canvas's units, up = +Z, north = +Y, no basemap.
 *            Heights are treated as ellipsoidal (no geoid grid).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_GEOFRAME_H
#define OPENSWMMVIS_SCENE_GEOFRAME_H

#include "scene/scenemath.h"

#include <optional>

class OGRCoordinateTransformation;
class SpatialReferenceSystem;

namespace openswmmvis::scene
{

/*!
 * \struct GeoPoint
 * \brief A geodetic position on WGS84: degrees east, degrees north, meters above the ellipsoid.
 */
struct GeoPoint {
    double lon = 0.0;    ///< Longitude, degrees east.
    double lat = 0.0;    ///< Latitude, degrees north.
    double height = 0.0; ///< Height above the ellipsoid, meters.
};

/*!
 * \class GeoFrame
 * \brief Converts between canvas coordinates, geodetic positions and the scene's world frame.
 * \details Not copyable: it owns its PROJ transformations, which are not thread-safe, so a frame is
 *          used on one thread. Tile geometry needs no PROJ: tiles are in longitude and latitude,
 *          which the static closed-form members convert on any thread.
 */
class GeoFrame
{
public:
    /*! \brief How the world is laid out. */
    enum class Kind {
        Globe, ///< Earth-centered WGS84 meters.
        Flat   ///< Canvas x, y and height in canvas units; up = +Z.
    };

    static constexpr double kSemiMajor = 6378137.0;                        ///< WGS84 a, meters.
    static constexpr double kFlattening = 1.0 / 298.257223563;             ///< WGS84 f.
    static constexpr double kSemiMinor = kSemiMajor * (1.0 - kFlattening); ///< WGS84 b, meters.
    static constexpr double kEccentricity2 = kFlattening * (2.0 - kFlattening); ///< WGS84 e^2.
    static constexpr double kAnchorSpan = 32000.0; ///< Largest batch a float anchor serves, meters.

    /*! \brief A flat frame in meters. */
    GeoFrame();

    /*!
     * \brief The frame for a document whose canvas CRS is \p canvasSrs.
     * \param canvasSrs The canvas CRS; null, local or untransformable gives the flat frame.
     */
    explicit GeoFrame(const SpatialReferenceSystem *canvasSrs);
    ~GeoFrame();
    GeoFrame(const GeoFrame &) = delete;
    GeoFrame &operator=(const GeoFrame &) = delete;

    /*! \brief Globe or flat. */
    [[nodiscard]] Kind kind() const { return m_kind; }
    /*! \brief True when the world is Earth-centered. */
    [[nodiscard]] bool isGlobe() const { return m_kind == Kind::Globe; }
    /*! \brief Meters per canvas unit: a degree along the equator for a geographic CRS; 1 when the
     *         CRS does not say. */
    [[nodiscard]] double metersPerUnit() const { return m_metersPerUnit; }

    /*!
     * \brief Earth-centered position of a geodetic point, closed form.
     * \param lonDeg Longitude, degrees east.
     * \param latDeg Latitude, degrees north.
     * \param height Height above the ellipsoid, meters.
     * \return ECEF meters.
     */
    [[nodiscard]] static Vec3d ecefFromGeodetic(double lonDeg, double latDeg, double height = 0.0);

    /*!
     * \brief Geodetic position of an Earth-centered point, closed form (Heikkinen).
     * \param ecef ECEF meters; not near the Earth's center.
     * \return Longitude, latitude and height.
     */
    [[nodiscard]] static GeoPoint geodeticFromEcef(const Vec3d &ecef);

    /*! \brief Unit ellipsoid normal (local up) at a geodetic position. */
    [[nodiscard]] static Vec3d normalAt(double lonDeg, double latDeg);
    /*! \brief Unit local east at a longitude. */
    [[nodiscard]] static Vec3d eastAt(double lonDeg);
    /*! \brief Unit local north at a geodetic position. */
    [[nodiscard]] static Vec3d northAt(double lonDeg, double latDeg);

    /*!
     * \brief Canvas coordinates to longitude and latitude.
     * \return False in the flat frame or when PROJ fails.
     */
    bool canvasToGeodetic(double x, double y, double &lon, double &lat) const;

    /*!
     * \brief Longitude and latitude to canvas coordinates.
     * \return False in the flat frame or when PROJ fails.
     */
    bool geodeticToCanvas(double lon, double lat, double &x, double &y) const;

    /*!
     * \brief Canvas coordinates and a height to the world frame.
     * \param height Height above the ellipsoid (globe) or the plane (flat), in meters on the globe
     *               and canvas units in the flat frame.
     * \return False when PROJ fails.
     */
    bool canvasToWorld(double x, double y, double height, Vec3d &world) const;

    /*!
     * \brief The world frame to canvas coordinates and a height.
     * \return False when PROJ fails.
     */
    bool worldToCanvas(const Vec3d &world, double &x, double &y, double &height) const;

    /*! \brief Unit local up at a world position. */
    [[nodiscard]] Vec3d upAt(const Vec3d &world) const;
    /*! \brief Unit local true north at a world position (flat: +Y). */
    [[nodiscard]] Vec3d northAt(const Vec3d &world) const;
    /*! \brief Unit local east at a world position (flat: +X). */
    [[nodiscard]] Vec3d eastAt(const Vec3d &world) const;

    /*!
     * \brief First intersection of a ray with the surface.
     * \param origin    Ray origin, world.
     * \param direction Unit ray direction.
     * \param height    Surface height: the ellipsoid with both axes grown by \p height (globe;
     *                  within 1.5 mm of the true height surface up to 1 km), or the plane
     *                  z = \p height (flat).
     * \return The hit in front of the origin, or nothing.
     */
    [[nodiscard]] std::optional<Vec3d> intersectSurface(const Vec3d &origin, const Vec3d &direction,
                                                        double height = 0.0) const;

    /*!
     * \brief Grid north of the canvas CRS at a world position.
     * \return Degrees clockwise from true north of the canvas's +Y direction; 0 in the flat frame.
     */
    [[nodiscard]] double gridNorthHeading(const Vec3d &world) const;

private:
    Kind m_kind = Kind::Flat;
    double m_metersPerUnit = 1.0;
    OGRCoordinateTransformation *m_toGeodetic = nullptr;   ///< Canvas CRS -> EPSG:4326 (lon, lat).
    OGRCoordinateTransformation *m_fromGeodetic = nullptr; ///< EPSG:4326 (lon, lat) -> canvas CRS.
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_GEOFRAME_H
