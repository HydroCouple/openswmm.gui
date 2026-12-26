/**
 * @file      basemaptilesource.cpp
 * @brief     The globe's imagery: the bundled world under the document's visible tile layers and
 *            its draped layers.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/basemaptilesource.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QThread>
#include <QThreadPool>
#include <QUrl>

#include <algorithm>

namespace openswmmvis::scene
{

namespace
{

constexpr int kTileSize = 256;
constexpr int kTransferTimeoutMs = 15000; ///< A request still open after this has failed.
constexpr qint64 kImageBytes = qint64(kTileSize) * kTileSize * 4 * 4 / 3;

/*! \brief True when the service answered that the content does not exist: a retry cannot help. */
bool contentError(QNetworkReply::NetworkError error)
{
    switch (error) {
    case QNetworkReply::ContentAccessDenied:
    case QNetworkReply::ContentOperationNotPermittedError:
    case QNetworkReply::ContentNotFoundError:
    case QNetworkReply::AuthenticationRequiredError:
    case QNetworkReply::ContentGoneError:
        return true;
    default:
        return false;
    }
}

/*! \brief \p tile's ancestor at \p z (or the tile itself when it is not deeper). */
TileId ancestorAt(TileId tile, int z)
{
    while (tile.z > z)
        tile = TilePyramid::parent(tile);
    return tile;
}

/*! \brief The part of \p ancestor's image of \p size pixels that \p tile covers. */
QRectF cropOf(const TileId &tile, const TileId &ancestor, const QSize &size)
{
    const int k = tile.z - ancestor.z;
    const double n = double(1 << k);
    const double w = size.width() / n;
    const double h = size.height() / n;
    return {double(tile.x - (ancestor.x << k)) * w, double(tile.y - (ancestor.y << k)) * h, w, h};
}

/*! \brief The pool every source composes on. */
QThreadPool *composePool()
{
    static QThreadPool *pool = [] {
        auto *p = new QThreadPool;
        p->setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 1, 4));
        return p;
    }();
    return pool;
}

} // namespace

BasemapTileSource::BasemapTileSource(QObject *parent)
    : QObject(parent), m_network(new QNetworkAccessManager(this))
{
    m_clock.start();
}

BasemapTileSource::~BasemapTileSource()
{
    // Composition jobs hold a pointer to the source: let them finish first.
    {
        QMutexLocker lock(&m_mutex);
        m_revision.fetch_add(1);
    }
    composePool()->waitForDone();
}

void BasemapTileSource::setLayers(const QList<Layer> &layers)
{
    {
        QMutexLocker lock(&m_mutex);
        if (layers == m_layers)
            return;
        m_layers = layers;
    }
    dropImages();
}

void BasemapTileSource::setWorldBasemap(bool on)
{
    if (m_world.exchange(on) == on)
        return;
    dropImages();
}

void BasemapTileSource::dropImages()
{
    {
        QMutexLocker lock(&m_mutex);
        m_revision.fetch_add(1);
        m_cache.clear();
        m_cacheBytes = 0;
        m_asks.clear();
        m_asked.clear();
        m_composing.clear();
        m_failed.clear();
    }
    m_queue.clear();
    m_inFlight.clear(); // Replies still on their way carry the old revision and are dropped.
    emit tileReady();
}

QList<BasemapTileSource::Layer> BasemapTileSource::layers() const
{
    QMutexLocker lock(&m_mutex);
    return m_layers;
}

int BasemapTileSource::maxDataZoom() const
{
    QMutexLocker lock(&m_mutex);
    int z = kBundledMaxZoom;
    for (const Layer &layer : m_layers)
        z = std::max(z, layer.maxZoom);
    return z;
}

BasemapTileSource::Counters BasemapTileSource::counters() const
{
    QMutexLocker lock(&m_mutex);
    return m_counters;
}

std::vector<TileId> BasemapTileSource::queuedTiles() const
{
    return {m_queue.begin(), m_queue.end()};
}

int BasemapTileSource::inFlightCount() const
{
    return int(m_inFlight.size());
}

QImage BasemapTileSource::bundledImage(const TileId &tile)
{
    if (tile.z < 0 || tile.z > kBundledMaxZoom)
        return {};
    return QImage(
        QStringLiteral(":/basemap/world_z0-3/%1/%2/%3.png").arg(tile.z).arg(tile.x).arg(tile.y));
}

std::shared_ptr<const TileImage> BasemapTileSource::tileImage(const TileId &tile, bool request)
{
    QMutexLocker lock(&m_mutex);
    auto it = m_cache.find(tile);
    if (it != m_cache.end()) {
        it->lastUse = ++m_useClock;
        return it->image;
    }
    if (request && !m_asked.contains(tile)) {
        m_asked.insert(tile);
        m_asks.push_back(tile);
    }
    return nullptr;
}

void BasemapTileSource::endFrame()
{
    std::vector<TileId> asks;
    {
        QMutexLocker lock(&m_mutex);
        asks.swap(m_asks);
        m_asked.clear();
    }
    QMetaObject::invokeMethod(
        this, [this, asks = std::move(asks)]() { scheduleFrame(asks); }, Qt::QueuedConnection);
}

void BasemapTileSource::scheduleFrame(const std::vector<TileId> &asks)
{
    // The newest frame decides: a tile it did not ask for again leaves the queue; one already on
    // its way (requested or composing) is not asked for twice.
    m_queue.clear();
    {
        const qint64 now = m_clock.elapsed();
        QMutexLocker lock(&m_mutex);
        for (const TileId &tile : asks) {
            if (m_cache.contains(tile) || m_composing.contains(tile) || m_inFlight.contains(tile))
                continue;
            if (const auto failed = m_failed.constFind(tile);
                failed != m_failed.cend() && failed->retryAt > now)
                continue;
            m_queue.push_back(tile);
        }
    }
    pump();
}

void BasemapTileSource::pump()
{
    while (!m_queue.empty() && int(m_inFlight.size()) < kMaxInFlight) {
        const TileId tile = m_queue.front();
        m_queue.pop_front();
        startRequest(tile);
    }
}

QString BasemapTileSource::urlFor(const Layer &layer, const TileId &tile)
{
    static const char *const subdomains[] = {"a", "b", "c"};
    QString url = layer.urlTemplate;
    url.replace(QStringLiteral("{s}"), QLatin1String(subdomains[m_subdomain++ % 3]));
    url.replace(QStringLiteral("{z}"), QString::number(tile.z));
    if (!layer.zoomIds.isEmpty()) // I1: a WMTS matrix's identifier
        url.replace(QStringLiteral("{m}"), layer.zoomIds.value(tile.z));
    const bool swap = layer.axisOrder == TileAxisOrder::ZYX;
    url.replace(QStringLiteral("{x}"), QString::number(swap ? tile.y : tile.x));
    url.replace(QStringLiteral("{y}"), QString::number(swap ? tile.x : tile.y));
    return url;
}

void BasemapTileSource::startRequest(const TileId &tile)
{
    QList<Layer> layers;
    quint64 revision = 0;
    {
        QMutexLocker lock(&m_mutex);
        layers = m_layers;
        revision = m_revision.load();
    }
    // Only URL layers are waited for; drawn layers (P3.5) are painted when the tile is composed.
    const int fetched = int(std::count_if(layers.cbegin(), layers.cend(),
                                          [](const Layer &layer) { return !layer.render; }));
    if (fetched == 0) {
        {
            QMutexLocker lock(&m_mutex);
            m_composing.insert(tile);
        }
        composePool()->start(
            [this, tile, revision, layers]() { compose(tile, revision, layers, {}); });
        return;
    }
    Request request;
    request.tile = tile;
    request.revision = revision;
    request.layerBytes.resize(layers.size());
    request.waiting = fetched;
    m_inFlight.insert(tile, request);
    for (int i = 0; i < int(layers.size()); ++i) {
        const Layer &layer = layers[i];
        if (layer.render)
            continue;
        QNetworkRequest get(QUrl(urlFor(layer, ancestorAt(tile, layer.maxZoom))));
        get.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::PreferCache);
        get.setTransferTimeout(kTransferTimeoutMs);
        get.setRawHeader("User-Agent", kUserAgent);
        for (auto it = layer.headers.cbegin(); it != layer.headers.cend(); ++it) {
            if (it.key().compare(QStringLiteral("referer"), Qt::CaseInsensitive) == 0)
                get.setRawHeader("Referer", it.value().toUtf8());
            else
                get.setRawHeader(it.key().toUtf8(), it.value().toUtf8());
        }
        QNetworkReply *reply = m_network->get(get);
        connect(reply, &QNetworkReply::finished, this,
                [this, reply, tile, i, revision]() { onReply(reply, tile, i, revision); });
    }
    QMutexLocker lock(&m_mutex);
    m_counters.networkRequests += fetched;
}

void BasemapTileSource::onReply(QNetworkReply *reply, TileId tile, int layer, quint64 revision)
{
    reply->deleteLater();
    auto it = m_inFlight.find(tile);
    if (it == m_inFlight.end() || it->revision != revision)
        return;
    if (reply->error() == QNetworkReply::NoError) {
        it->layerBytes[layer] = reply->readAll();
    } else {
        if (!contentError(reply->error()))
            it->failed = true;
        QMutexLocker lock(&m_mutex);
        ++m_counters.networkFailures;
    }
    if (--it->waiting > 0)
        return;
    const bool failed = it->failed;
    const QList<QByteArray> bytes = it->layerBytes;
    m_inFlight.erase(it);
    if (failed) {
        // Nothing is stored: the tile is asked again after a backoff, its parent drawn meanwhile.
        {
            QMutexLocker lock(&m_mutex);
            Failure &failure = m_failed[tile];
            failure.attempts = std::min(failure.attempts + 1, 8);
            failure.retryAt =
                m_clock.elapsed() +
                std::min<qint64>(kRetryCapMs, qint64(kRetryAfterMs) << (failure.attempts - 1));
        }
        pump();
        return;
    }
    QList<Layer> layers;
    {
        QMutexLocker lock(&m_mutex);
        layers = m_layers;
        m_composing.insert(tile);
    }
    composePool()->start(
        [this, tile, revision, layers, bytes]() { compose(tile, revision, layers, bytes); });
    pump();
}

void BasemapTileSource::compose(const TileId &tile, quint64 revision, QList<Layer> layers,
                                QList<QByteArray> layerBytes)
{
    if (revision != m_revision.load())
        return;
    if (!layers.isEmpty() && layers.first().heights) { // Online terrain: no picture to paint.
        auto heights = std::make_shared<TileImage>();
        heights->heights = layers.first().heights(layerBytes.value(0));
        store(tile, revision, std::move(heights));
        return;
    }
    QImage out(kTileSize, kTileSize, QImage::Format_RGBA8888_Premultiplied);
    out.fill(Qt::transparent);
    QImage mask; // P5.3: gray where a mask layer draws; null while none does.
    // I3b: the mesh bed's own image, when some layer lies on one surface alone; else the one
    // image serves both (TileImage::bedLevels empty).
    const bool split = std::any_of(layers.cbegin(), layers.cend(), [](const Layer &layer) {
        return !layer.mask && !layer.overMesh && layer.onTiles != layer.onBed;
    });
    QImage bed;
    if (split) {
        bed = QImage(kTileSize, kTileSize, QImage::Format_RGBA8888_Premultiplied);
        bed.fill(Qt::transparent);
    }
    // Owner 2026-12-12: the layers above the mesh in the tree make a third image, the renderer's
    // to paint over the mesh's cells (TileImage::overLevels); none while no layer is.
    const bool anyOver = std::any_of(layers.cbegin(), layers.cend(), [](const Layer &layer) {
        return !layer.mask && layer.overMesh;
    });
    QImage over;
    if (anyOver) {
        over = QImage(kTileSize, kTileSize, QImage::Format_RGBA8888_Premultiplied);
        over.fill(Qt::transparent);
    }
    {
        QPainter painter(&out);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        QPainter bedPainter;
        if (split) {
            bedPainter.begin(&bed);
            bedPainter.setRenderHint(QPainter::SmoothPixmapTransform);
        }
        QPainter overPainter;
        if (anyOver) {
            overPainter.begin(&over);
            overPainter.setRenderHint(QPainter::SmoothPixmapTransform);
        }
        const QRectF whole(0, 0, kTileSize, kTileSize);
        // R23: the bundled world only when it is on; a change drops this job's revision. The
        // world follows the Ground: it lies on both surfaces.
        if (m_world.load()) {
            const TileId world = ancestorAt(tile, kBundledMaxZoom);
            const QImage bundled = bundledImage(world);
            if (!bundled.isNull()) {
                painter.drawImage(whole, bundled, cropOf(tile, world, bundled.size()));
                if (split)
                    bedPainter.drawImage(whole, bundled, cropOf(tile, world, bundled.size()));
            }
        }
        for (int i = 0; i < int(layers.size()); ++i) {
            const Layer &layer = layers[i];
            QImage image;
            QRectF part;
            if (layer.render) {
                // A drawn layer paints the tile's own bounds (P3.5); a stale job stops first.
                if (revision != m_revision.load())
                    return;
                image = layer.render(TilePyramid::bounds(tile), kTileSize);
                if (image.isNull())
                    continue;
                part = image.rect();
            } else {
                if (i >= int(layerBytes.size()) || layerBytes[i].isEmpty() ||
                    !image.loadFromData(layerBytes[i]))
                    continue;
                part = cropOf(tile, ancestorAt(tile, layer.maxZoom), image.size());
            }
            if (layer.mask) {
                // The coverage lands in the mask: an opaque fill over black reads as white, a
                // half-opaque one as mid gray (owner 2026-12-09: the terrain pushed back).
                if (mask.isNull()) {
                    mask = QImage(kTileSize, kTileSize, QImage::Format_Grayscale8);
                    mask.fill(Qt::black);
                }
                QPainter maskPainter(&mask);
                maskPainter.setOpacity(std::clamp(layer.opacity, 0.0, 1.0));
                maskPainter.drawImage(whole, image, part);
                continue;
            }
            if (layer.overMesh) {
                overPainter.setOpacity(std::clamp(layer.opacity, 0.0, 1.0));
                overPainter.drawImage(whole, image, part);
                continue;
            }
            if (layer.onTiles) {
                painter.setOpacity(std::clamp(layer.opacity, 0.0, 1.0));
                painter.drawImage(whole, image, part);
            }
            if (split && layer.onBed) {
                bedPainter.setOpacity(std::clamp(layer.opacity, 0.0, 1.0));
                bedPainter.drawImage(whole, image, part);
            }
        }
    }
    store(tile, revision, TileImage::fromImage(out, mask, bed, over));
}

void BasemapTileSource::store(const TileId &tile, quint64 revision,
                              std::shared_ptr<const TileImage> image)
{
    {
        QMutexLocker lock(&m_mutex);
        if (revision != m_revision.load())
            return;
        m_composing.remove(tile);
        m_failed.remove(tile);
        Entry &entry = m_cache[tile];
        if (entry.image)
            m_cacheBytes -= entry.bytes;
        entry.bytes = kImageBytes * (1 + (image->bedLevels.empty() ? 0 : 1) +
                                     (image->overLevels.empty() ? 0 : 1)); // a chain each
        const bool heights = !image->heights.empty();
        if (heights)
            entry.bytes = qint64(image->heights.size() * sizeof(float));
        entry.image = std::move(image);
        entry.lastUse = ++m_useClock;
        m_cacheBytes += entry.bytes;
        ++m_counters.composed;
        while (m_cacheBytes > (heights ? kHeightCacheBytes : kCacheBytes) && m_cache.size() > 1) {
            auto oldest = m_cache.end();
            for (auto it = m_cache.begin(); it != m_cache.end(); ++it)
                if (oldest == m_cache.end() || it->lastUse < oldest->lastUse)
                    oldest = it;
            m_cacheBytes -= oldest->bytes;
            m_cache.erase(oldest);
        }
    }
    emit tileReady();
}

} // namespace openswmmvis::scene
