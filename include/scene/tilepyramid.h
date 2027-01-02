/**
 * @file      tilepyramid.h
 * @brief     The globe's Web Mercator tile quadtree and the choice of tiles a view draws.
 * @details   Plan section 4.3, pass 3. Tiles are the XYZ scheme the basemap providers serve
 *            (EPSG:3857, y down from the north edge), so a tile's image maps onto its patch of the
 *            ellipsoid. Web Mercator stops at +-85.0511 degrees; the two polar caps beyond are drawn
 *            by the renderer, not by tiles.
 *
 *            Selection walks the quadtree from the four zoom-1 tiles. A tile is dropped when it lies
 *            beyond the horizon or outside the view frustum, and split while its edge would cover more
 *            screen than the threshold allows (screen-space error). Everything is in double and uses
 *            only the closed-form ellipsoid, so it runs on any thread from a CameraView.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_TILEPYRAMID_H
#define OPENSWMMVIS_SCENE_TILEPYRAMID_H

#include "scene/scenecameramodel.h"

#include <QtGlobal>

#include <array>
#include <vector>

namespace openswmmvis::scene
{

/*!
 * \struct TileId
 * \brief One XYZ tile: zoom, column from the antimeridian, row from the north edge.
 */
struct TileId {
    int z = 0; ///< Zoom level.
    int x = 0; ///< Column, 0 at 180 degrees west.
    int y = 0; ///< Row, 0 at the north edge.

    bool operator==(const TileId &o) const { return z == o.z && x == o.x && y == o.y; }
    bool operator!=(const TileId &o) const { return !(*this == o); }
};

/*! \brief Hash for QHash and QSet. */
inline size_t qHash(const TileId &t, size_t seed = 0)
{
    return ::qHash((quint64(quint32(t.z)) << 48) ^ (quint64(quint32(t.x)) << 24) ^
                       quint64(quint32(t.y)),
                   seed);
}

/*!
 * \struct TileBounds
 * \brief A tile's extent in degrees.
 */
struct TileBounds {
    double west = 0.0;  ///< Longitude of the west edge.
    double south = 0.0; ///< Latitude of the south edge.
    double east = 0.0;  ///< Longitude of the east edge.
    double north = 0.0; ///< Latitude of the north edge.
};

/*!
 * \class TilePyramid
 * \brief Tile arithmetic and per-view tile selection.
 */
class TilePyramid
{
public:
    static constexpr double kMaxLatitude = 85.05112877980659; ///< Web Mercator's edge, degrees.
    static constexpr int kMaxZoom = 22;                       ///< Deepest zoom selected.

    /*!
     * \struct Selection
     * \brief The tiles a view draws and what the walk dropped.
     */
    struct Selection {
        std::vector<TileId> tiles;  ///< Tiles to draw, coarse to fine.
        int visited = 0;            ///< Tiles tested.
        int culledHorizon = 0;      ///< Dropped beyond the horizon.
        int culledFrustum = 0;      ///< Dropped outside the view.
        bool budgetReached = false; ///< Splitting stopped at the tile budget.
        /*! \brief Of the tiles the budget left unsplit, the largest screen edge in units of
         *         maxEdgePixels (their magnification); 0 when the budget did not bind. */
        double worstLeft = 0.0;
        /*! \brief Of the tiles that were split, the smallest such edge; 0 when none was. */
        double bestSplit = 0.0;
    };

    /*! \brief Number of tiles along each axis at zoom \p z. */
    [[nodiscard]] static int tilesAcross(int z) { return 1 << z; }

    /*!
     * \brief The tile holding a point. Latitudes in a polar cap fall in the edge row.
     * \param lon Longitude, degrees (wrapped).
     * \param lat Latitude, degrees.
     * \param z   Zoom level.
     */
    [[nodiscard]] static TileId tileAt(double lon, double lat, int z);

    /*! \brief True when a latitude lies in a polar cap, beyond Web Mercator. */
    [[nodiscard]] static bool inPolarCap(double lat)
    {
        return lat > kMaxLatitude || lat < -kMaxLatitude;
    }

    /*! \brief Longitude of the west edge of column \p x at zoom \p z. */
    [[nodiscard]] static double longitudeOf(int x, int z);
    /*! \brief Latitude of the north edge of row \p y at zoom \p z. */
    [[nodiscard]] static double latitudeOf(int y, int z);
    /*! \brief A tile's extent in degrees. */
    [[nodiscard]] static TileBounds bounds(const TileId &tile);

    /*! \brief The tile one zoom up; zoom 0 is its own parent. */
    [[nodiscard]] static TileId parent(const TileId &tile);
    /*! \brief The four tiles one zoom down, north-west first, in reading order. */
    [[nodiscard]] static std::array<TileId, 4> children(const TileId &tile);

    /*!
     * \brief Chooses the tiles a view draws.
     * \param view          The camera, on the globe frame.
     * \param maxEdgePixels A tile is split while an edge spans more logical pixels than this.
     * \param maxZoom       Deepest zoom.
     * \param maxTiles      Splitting stops before the selection would exceed this.
     * \param maxHeight     The most a terrain raises the surface, meters (P4.1): the frustum and
     *                      horizon tests take tiles up to this high.
     */
    [[nodiscard]] static Selection select(const CameraView &view, double maxEdgePixels,
                                          int maxZoom = kMaxZoom, int maxTiles = 600,
                                          double maxHeight = 0.0);
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_TILEPYRAMID_H
