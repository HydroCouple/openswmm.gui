/**
 * @file      terraintilesource.h
 * @brief     3D globe viewer P3: the globe's heights, sampled from the document's active terrain.
 * @details   Plan section 4.4 and the P3 sub-plan (P3.2). Every height tile is the active terrain
 *            raster (TerrainSource: a GDAL path, its band and vertical unit) sampled at the 65 x 65
 *            vertices of one Web Mercator tile, in meters over the ellipsoid (R1: no geoid
 *            correction; R2: the vertical unit's factor applied). Sampling runs on worker threads,
 *            each with its own mesh::DTMRaster and its own EPSG:4326 to raster transformation.
 *            - Outside the raster and nodata: height 0 and weight 0. Within kApronCells of such a
 *              cell the weight ramps up linearly, so the relief feathers down to the ellipsoid. The
 *              apron is computed from a margin sampled around the tile, so two tiles agree along
 *              their shared edge.
 *            - Requests: as BasemapTileSource, the newest frame decides; its tiles go out nearest
 *              first, at most kMaxInFlight sampling at once. A tile wholly outside the raster is
 *              stored at once, without sampling.
 *            - Cache: sampled tiles in an LRU under kCacheBytes.
 *            - The probe: a source change opens the raster once to learn its extent, its pixel
 *              size (R8: maxDataZoom is the zoom whose texel spacing is closest to it) and the base
 *              height (R6: the raster's minimum over the model's extent, 64 x 64 samples).
 *            - Thread safety: heightTile() and endFrame() may be called from any thread; the rest
 *              on the thread the source lives on.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_TERRAINTILESOURCE_H
#define OPENSWMMVIS_SCENE_TERRAINTILESOURCE_H

#include "scene/globerenderer.h"
#include "scene/terraindisplaymodel.h"

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QSet>

#include <atomic>
#include <deque>
#include <memory>
#include <optional>
#include <vector>

namespace openswmmvis::scene
{

/*!
 * \class TerrainTileSource
 * \brief Supplies the globe's height tiles; see the file description.
 */
class TerrainTileSource : public QObject, public HeightTileProvider
{
    Q_OBJECT

public:
    static constexpr qint64 kCacheBytes = 64ll << 20; ///< Height tiles held in memory (~950).
    static constexpr int kMaxInFlight = 8;            ///< Tiles sampling at once.
    static constexpr int kApronCells = 4;             ///< The feather's width, in texels.
    static constexpr int kBaseSamples = 64;           ///< Base height: samples along each axis.

    /*!
     * \struct Probe
     * \brief What one open of the raster says (R6, R8).
     */
    struct Probe {
        bool ok = false;          ///< The raster opened.
        int maxDataZoom = -1;     ///< The zoom whose texel spacing is closest to the pixel size.
        double pixelMeters = 0.0; ///< The raster's pixel size, meters at its center.
        TileBounds bounds;        ///< The raster's extent in degrees (lon, lat).
    };

    explicit TerrainTileSource(QObject *parent = nullptr);
    ~TerrainTileSource() override;

    /*! \brief The raster to sample; an empty path means no terrain. A change drops every tile.
     *  \return True when the source changed. */
    bool setSource(const TerrainSource &source);
    [[nodiscard]] TerrainSource source() const;
    /*! \brief The model's extent in degrees, over which the base height is taken (R6).
     *  \return True when the extent changed. */
    bool setModelExtent(const std::optional<TileBounds> &extent);
    /*! \brief The raster's minimum over the model's extent, meters; 0 without one. */
    [[nodiscard]] double baseHeight() const;
    /*! \brief The last probe of the current source; not ok until the probe ran. */
    [[nodiscard]] Probe probe() const;

    std::shared_ptr<const HeightTile> heightTile(const TileId &tile, bool request) override;
    void endFrame() override;
    /*! \brief The probe's zoom; -1 without a source or before the probe. */
    [[nodiscard]] int maxDataZoom() const override;
    [[nodiscard]] double maxCachedHeight() const override;
    [[nodiscard]] quint64 revision() const override { return m_revision.load(); }

    /*! \brief For tests: nothing queued or sampling. */
    [[nodiscard]] bool isIdle() const;
    /*! \brief For tests: tiles in the cache. */
    [[nodiscard]] int cachedTiles() const;
    /*! \brief For tests and the gate's measure: sampling jobs started since the source was made. */
    [[nodiscard]] int sampledTiles() const;
    /*! \brief Bumped when the heights under the model's extent may have changed: a new source, its
     *        probe, a stored tile with data over the extent. The view rebuilds its network snapshot
     *        on a change, not on every tile a turn brings in (P3.6). */
    [[nodiscard]] quint64 modelRevision() const;
    /*! \brief Owner 2026-12-08 (the mesh on the terrain): the shown 2D mesh's extent in degrees,
     *        which the model's need not cover; it sets no base height. \return True when it
     *        changed. */
    bool setDrapeExtent(const std::optional<TileBounds> &extent);
    /*! \brief As modelRevision(), over the drape extent: the view re-places the mesh on a change. */
    [[nodiscard]] quint64 drapeRevision() const;

signals:
    /*! \brief A requested tile is ready, or the source changed (queued to the source's thread). */
    void tileReady();
    /*! \brief The probe ran: maxDataZoom() and probe() are current. */
    void probed();
    /*! \brief The base height was taken over the model's extent. */
    void baseHeightChanged(double height);

private:
    struct Sampler;
    struct Entry {
        std::shared_ptr<const HeightTile> tile;
        quint64 lastUse = 0;
    };

    void scheduleFrame(const std::vector<TileId> &asks);
    void pump();
    void startProbe(quint64 revision);
    void runProbe(quint64 revision, const TerrainSource &source,
                  const std::optional<TileBounds> &extent);
    void sampleTile(const TileId &tile, quint64 revision, const TerrainSource &source);
    void store(const TileId &tile, quint64 revision, std::shared_ptr<const HeightTile> tile_);
    std::unique_ptr<Sampler> takeSampler(quint64 revision, const TerrainSource &source);
    void giveSampler(std::unique_ptr<Sampler> sampler, quint64 revision);

    mutable QMutex m_mutex; ///< Guards everything below that the render thread or workers read.
    TerrainSource m_source;
    std::optional<TileBounds> m_extent;
    std::atomic<quint64> m_revision{1};
    Probe m_probe;
    double m_baseHeight = 0.0;
    double m_maxCachedHeight = 0.0; ///< Over the tiles stored since the source changed.
    QHash<TileId, Entry> m_cache;
    qint64 m_cacheBytes = 0;
    quint64 m_useClock = 0;
    std::vector<TileId> m_asks;  ///< The frame being drawn: tiles it lacked, in ask order.
    QSet<TileId> m_asked;        ///< In m_asks.
    QSet<TileId> m_sampling;     ///< Jobs started and not yet stored.
    int m_sampled = 0;           ///< Jobs started, ever.
    quint64 m_modelRevision = 1; ///< See modelRevision().
    std::optional<TileBounds> m_drapeExtent;              ///< See setDrapeExtent().
    quint64 m_drapeRevision = 1;                          ///< See drapeRevision().
    std::vector<std::unique_ptr<Sampler>> m_idleSamplers; ///< Opened rasters between jobs.

    // Owned by the source's thread.
    std::deque<TileId> m_queue; ///< Waiting for a worker, the newest frame's order.
    int m_inFlight = 0;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_TERRAINTILESOURCE_H
