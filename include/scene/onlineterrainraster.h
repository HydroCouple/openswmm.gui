/**
 * @file      onlineterrainraster.h
 * @brief     An area of the online terrain saved as a GeoTIFF, for rough 2D meshes.
 * @details   For Save Online Terrain as Raster (2026-12-19). The 3D view only shows online terrain;
 *            meshes, profiles and assigned elevations read rasters of the project. This makes one:
 *            every tile of the area at one zoom, read and sampled by the 3D ground's own code
 *            (TerrainTileSource), written in the map's coordinate system with heights in meters.
 *            With a terrain of the project (2026-12-20) the file holds that terrain, resampled to
 *            its cells, and online terrain only in its gaps, blended as in the 3D ground.
 *            It is all or nothing: a missing tile, a failure or Cancel leaves no file.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_ONLINETERRAINRASTER_H
#define OPENSWMMVIS_SCENE_ONLINETERRAINRASTER_H

#include "map/mapextent.h"
#include "scene/terraintilesource.h"

#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QObject>
#include <QString>
#include <QTimer>

#include <atomic>
#include <memory>
#include <vector>

namespace openswmmvis::scene
{

class BasemapTileSource;
class GeoFrame;

/*!
 * \struct OnlineRasterPlan
 * \brief What saving an area takes: the raster's cells and the tiles to download.
 */
struct OnlineRasterPlan {
    static constexpr int kMaxTiles = 256; ///< More is for the service's archives, not its tiles.

    int zoom = 0;
    double left = 0.0; ///< The raster's top left corner, in map coordinates.
    double top = 0.0;
    double cell = 0.0;       ///< A cell's side in map units: the size of the service's pixel there.
    double cellMeters = 0.0; ///< The same on the ground.
    int columns = 0;
    int rows = 0;
    std::vector<TileId> tiles;
    QString problem; ///< Why the area cannot be saved, for the user; empty when it can.
};

/*! \brief Plans \p area, in the coordinates of \p frame's map, at a zoom of the service. */
[[nodiscard]] OnlineRasterPlan planOnlineRaster(const MapExtent &area, const GeoFrame &frame,
                                                int zoom);

/*! \brief \p area, which may be a single point, grown by \p meters on the ground on every side. */
[[nodiscard]] MapExtent grownByMeters(const MapExtent &area, double meters, const GeoFrame &frame);

/*!
 * \class OnlineTerrainRaster
 * \brief Downloads a plan's tiles and writes them as a GeoTIFF, one job at a time.
 */
class OnlineTerrainRaster : public QObject
{
    Q_OBJECT

public:
    static constexpr int kGiveUpMs = 20000; ///< Without a new tile this long, after a failure.

    explicit OnlineTerrainRaster(QObject *parent = nullptr);
    ~OnlineTerrainRaster() override;

    /*!
     * \brief Starts the download from onlineTerrainSource(). Asks the service for nothing when the
     *        plan has a problem or \p path exists: finished() then comes at once.
     * \param wkt       The map's coordinate system, the plan's.
     * \param addMeters Added to every online height.
     * \param path      The GeoTIFF to write; a GDAL memory path (/vsimem/…) keeps it off the disk.
     * \param terrain   The project's terrain to fill the gaps of; without a path, none.
     */
    void start(const OnlineRasterPlan &plan, const QString &wkt, double addMeters,
               const QString &path, const TerrainSource &terrain = {});
    /*! \brief Stops without a file and without finished(). */
    void cancel();
    [[nodiscard]] bool isRunning() const { return m_running; }

signals:
    void progressed(int percent);
    void finished(bool saved, const QString &message);

private:
    void fetch();
    void write();
    void finish(bool saved, const QString &message);

    OnlineRasterPlan m_plan;
    QString m_wkt;
    double m_addMeters = 0.0;
    QString m_path;
    TerrainSource m_terrain;
    bool m_running = false;
    bool m_writing = false; ///< The tiles are there and m_writer is this job's.
    std::unique_ptr<BasemapTileSource> m_web;
    TerrainTileSource::WebTiles m_tiles;
    QTimer m_again;            ///< Asks for what is missing again, after a failure.
    QElapsedTimer m_sinceTile; ///< Since the last new tile.
    int m_failures = 0;        ///< The source's when the last new tile came.
    std::shared_ptr<std::atomic_bool> m_canceled;
    QFutureWatcher<QString> m_writer; ///< Its result: what went wrong, or nothing.
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_ONLINETERRAINRASTER_H
