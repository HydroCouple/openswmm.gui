/**
 * @file      basemaptilesource.h
 * @brief     The globe's imagery: the bundled world under the document's visible tile layers and
 *            its draped layers.
 * @details   Plan section 4.5 and P2 reading R3. Every tile's image is the bundled Natural Earth
 *            world (z0-z3, resources/basemap/world_z0-3, built by scripts/build_world_basemap.py)
 *            with each visible EPSG:3857 tile layer drawn over it at its opacity, bottom layer
 *            first. P4.7 (R23): the world can be switched off; then a tile holds the layers only. The layers arrive as snapshots (setLayers), so the source never reads a live
 *            layer. Images are composed on worker threads; a deeper tile than a layer serves uses
 *            that layer's deepest ancestor, cropped.
 *
 *            - Cache: composed images in an LRU under a byte budget (kCacheBytes).
 *            - Requests: the newest frame decides. The tiles a frame asked for and did not have go
 *              out in the frame's order (nearest first), at most kMaxInFlight tiles at once; a
 *              queued tile the next frame did not ask for again is dropped. A request already sent
 *              runs to completion (or kTransferTimeoutMs) and is not repeated meanwhile.
 *            - Failures: a request that fails for a reason a retry may cure (the connection, a
 *              timeout, a server error, throttling) stores nothing; the tile is asked again after
 *              kRetryAfterMs, doubling up to kRetryCapMs, and its parent is drawn meanwhile. A tile
 *              the service does not have (404 and other content errors) is composed from the layers
 *              that answered and cached as any other.
 *            - Drawn layers (P3.5): a layer with a render function (drapelayers.h) is painted by
 *              it on the compose worker at the tile's own bounds; it waits for no request.
 *            - Thread safety: tileImage() and endFrame() may be called from any thread; network
 *              work happens on the thread the source lives on.
 *
 *            Layers that need HTTP Basic authentication are drawn in 2D only: the layer keeps its
 *            credentials private (P2 record).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_BASEMAPTILESOURCE_H
#define OPENSWMMVIS_SCENE_BASEMAPTILESOURCE_H

#include "connections/basemapconnection.h"
#include "scene/globerenderer.h"

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

class QNetworkAccessManager;
class QNetworkReply;

namespace openswmmvis::scene
{

/*!
 * \class BasemapTileSource
 * \brief Supplies the globe's tile images; see the file description.
 */
class BasemapTileSource : public QObject, public TileImageProvider
{
    Q_OBJECT

public:
    static constexpr int kBundledMaxZoom = 3;          ///< Deepest bundled level.
    /*! \brief The User-Agent of every request the globe's imagery makes (I1: the drapes' too). */
    static constexpr char kUserAgent[] = "OpenSWMMVis/1.0 (github.com/calebbuahin/openswmm.gui)";
    static constexpr qint64 kCacheBytes = 192ll << 20;      ///< Composed images held in memory.
    static constexpr qint64 kHeightCacheBytes = 64ll << 20; ///< The same for Layer::heights.
    static constexpr int kMaxInFlight = 16;                 ///< Tiles requested at once.
    static constexpr int kRetryAfterMs = 5000;              ///< First retry after a failure.
    static constexpr int kRetryCapMs = 60000;               ///< Longest wait between retries.

    /*!
     * \struct Layer
     * \brief A snapshot of one visible tile layer.
     */
    struct Layer {
        QString urlTemplate;                          ///< {s}, {z}, {x}, {y} placeholders.
        TileAxisOrder axisOrder = TileAxisOrder::ZXY; ///< Order of x and y in the URL.
        BasemapHttpHeaders headers;                   ///< Extra request headers.
        double opacity = 1.0;                         ///< 0-1.
        int maxZoom = 19;                             ///< Deepest level the service (or data) has.
        /*! \brief I1: a WMTS layer's tile matrix identifier per zoom; {m} in the template is the
         *  entry of the tile's zoom (an empty list leaves {m} alone). */
        QStringList zoomIds;
        /*!
         * \brief P3.5: a layer the view draws itself (a raster warp, polygon fills). Set, the URL
         *        fields are unused: compose() calls it on a worker with the tile's bounds in
         *        degrees and the image's size, and draws the image at the layer's opacity (a null
         *        image draws nothing). It must be safe to call from several threads at once.
         */
        std::function<QImage(const TileBounds &, int size)> render;
        /*! \brief Stands for a drawn layer and its state in operator== (a function has no
         *  equality): the view hands out a new one when the layer's style or geometry changes. */
        quint64 renderRevision = 0;
        /*!
         * \brief P5.3 (R1): a drawn layer that marks the terrain mask instead of painting: what
         *        it draws goes into the tile's TileImage::mask (its coverage as gray, times its
         *        opacity). Where the mask is full the tile pass leaves the terrain out; owner
         *        2026-12-09: where it is half (opacity 0.5) the terrain stays but goes back from
         *        the eye by the drape margin (GlobeRenderer), so the cells draped on it stay over
         *        its finer bumps.
         */
        bool mask = false;
        /*!
         * \brief I3b (owner 2026-12-11): the surfaces the layer is composed for. A tile has two
         *        images: the tiles' (the terrain or the flat plane, Pass 3) and the mesh bed's
         *        (the ground decal's, TileImage::bedLevels). The view resolves a layer's "Drape
         *        on" (SceneSurface) against the Ground into these; on both (the default) the
         *        images are one.
         */
        bool onTiles = true;
        bool onBed = true;
        /*!
         * \brief Owner 2026-12-12 (the layer tree's order counts in 3D): the layer lies above
         *        the 2D mesh's source layer in the tree, so it is composed into a third image of
         *        the tile alone, TileImage::overLevels, which the renderer paints over the mesh's
         *        cells after they draw; never into the tiles' or the bed's image. The view sets it
         *        only where the layer would otherwise lie under the mesh (on the bed with the mesh
         *        bed the Ground, else on the tiles).
         */
        bool overMesh = false;
        /*!
         * \brief Online terrain: the service's tiles hold heights, not a picture. Set, the layer
         *        is the source's only one and nothing is painted: compose() calls this on a worker
         *        with the tile's bytes (empty where the service has none) and keeps what it
         *        returns in TileImage::heights.
         */
        std::function<std::vector<float>(const QByteArray &)> heights;

        bool operator==(const Layer &o) const
        {
            return urlTemplate == o.urlTemplate && axisOrder == o.axisOrder &&
                   headers == o.headers && opacity == o.opacity && maxZoom == o.maxZoom &&
                   zoomIds == o.zoomIds && bool(render) == bool(o.render) &&
                   renderRevision == o.renderRevision && mask == o.mask && onTiles == o.onTiles &&
                   onBed == o.onBed && overMesh == o.overMesh && bool(heights) == bool(o.heights);
        }
    };

    /*!
     * \struct Counters
     * \brief What the source has done since it was made (P2 gate measurements).
     */
    struct Counters {
        int networkRequests = 0; ///< Requests sent.
        int networkFailures = 0; ///< Requests that failed.
        int composed = 0;        ///< Images composed.
    };

    explicit BasemapTileSource(QObject *parent = nullptr);
    ~BasemapTileSource() override;

    /*!
     * \brief Replaces the layer snapshots, bottom first. A change drops every composed image.
     */
    void setLayers(const QList<Layer> &layers);
    /*! \brief The current snapshots. */
    [[nodiscard]] QList<Layer> layers() const;
    /*! \brief P4.7 (R23): compose the bundled world under the layers (the default). A change
     *  drops every composed image. */
    void setWorldBasemap(bool on);
    [[nodiscard]] bool worldBasemap() const { return m_world.load(); }

    std::shared_ptr<const TileImage> tileImage(const TileId &tile, bool request) override;
    /*! \brief The frame is drawn: its requests, in order, become the queue. */
    void endFrame() override;
    [[nodiscard]] int maxDataZoom() const override;
    [[nodiscard]] quint64 revision() const override { return m_revision.load(); }

    /*! \brief Counts since construction. */
    [[nodiscard]] Counters counters() const;
    /*! \brief For tests, on the source's thread: tiles waiting for a request slot, in order. */
    [[nodiscard]] std::vector<TileId> queuedTiles() const;
    /*! \brief For tests, on the source's thread: tiles whose network requests are out. */
    [[nodiscard]] int inFlightCount() const;

    /*! \brief The bundled world image of a tile at z0-z3; null otherwise. Thread-safe. */
    static QImage bundledImage(const TileId &tile);

signals:
    /*! \brief A requested image is ready (queued to the source's thread). */
    void tileReady();

private:
    struct Request {
        TileId tile;
        quint64 revision = 0;
        QList<QByteArray> layerBytes; ///< One per layer; empty until it arrives or fails.
        int waiting = 0;              ///< Layer replies still to come.
        bool failed = false;          ///< A layer failed for a reason a retry may cure.
    };
    struct Failure {
        qint64 retryAt = 0; ///< When to ask again, on m_clock.
        int attempts = 0;
    };

    void scheduleFrame(const std::vector<TileId> &asks);
    void pump();
    void startRequest(const TileId &tile);
    void onReply(QNetworkReply *reply, TileId tile, int layer, quint64 revision);
    void compose(const TileId &tile, quint64 revision, QList<Layer> layers,
                 QList<QByteArray> layerBytes);
    void store(const TileId &tile, quint64 revision, std::shared_ptr<const TileImage> image);
    /*! \brief A new revision: every composed image, ask and queued request goes. */
    void dropImages();
    QString urlFor(const Layer &layer, const TileId &tile);

    mutable QMutex m_mutex; ///< Guards everything below that the render thread reads.
    QList<Layer> m_layers;
    std::atomic<quint64> m_revision{1};
    std::atomic<bool> m_world{true}; ///< R23: the bundled world under the layers.
    struct Entry {
        std::shared_ptr<const TileImage> image;
        qint64 bytes = 0;
        quint64 lastUse = 0;
    };
    QHash<TileId, Entry> m_cache;
    qint64 m_cacheBytes = 0;
    quint64 m_useClock = 0;
    std::vector<TileId> m_asks;      ///< The frame being drawn: tiles it lacked, in ask order.
    QSet<TileId> m_asked;            ///< In m_asks.
    QSet<TileId> m_composing;        ///< Compose jobs started and not yet stored.
    QHash<TileId, Failure> m_failed; ///< Last request failed; not asked again before retryAt.
    QElapsedTimer m_clock;
    Counters m_counters;

    // Owned by the source's thread.
    QNetworkAccessManager *m_network = nullptr;
    std::deque<TileId> m_queue; ///< Waiting for a request slot, the newest frame's order.
    QHash<TileId, Request> m_inFlight;
    int m_subdomain = 0;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_BASEMAPTILESOURCE_H
