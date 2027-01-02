/**
 * @file      test_basemap_tile_source.cpp
 * @brief     3D globe viewer P2: how BasemapTileSource schedules its network requests.
 * @details   The owner's first look (2026-12-07) showed blurry imagery for minutes while the view
 *            moved: requests were served first come, first served, so the budget went to tiles
 *            that had left the screen. The rule now: the newest frame decides. Its requests go out
 *            in its order, up to kMaxInFlight at once; a queued request the frame did not repeat is
 *            dropped; requests already sent run to completion. The tile service is a local socket
 *            that accepts every connection and never answers, so requests stay in flight until the
 *            test closes the service, which fails them all at once. The queue is observed through
 *            queuedTiles() and inFlightCount(). P3.5: a layer the view draws itself
 *            (Layer::render) needs no request and is dropped by its revision.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/basemaptilesource.h"
#include "scene/tilepyramid.h"

#include <QColor>
#include <QCoreApplication>
#include <QHostAddress>
#include <QImage>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

#include <memory>
#include <vector>

using openswmmvis::scene::BasemapTileSource;
using openswmmvis::scene::TileBounds;
using openswmmvis::scene::TileId;
using openswmmvis::scene::TileImage;

namespace
{

/*! \brief A tile service that accepts every connection and never answers. */
std::unique_ptr<QTcpServer> silentServer()
{
    auto server = std::make_unique<QTcpServer>();
    server->listen(QHostAddress::LocalHost);
    return server;
}

/*! \brief A tile service that answers every request with 404 Not Found. */
class NotFoundServer : public QTcpServer
{
public:
    NotFoundServer()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [socket] {
                    socket->readAll();
                    if (socket->property("answered").toBool())
                        return;
                    socket->setProperty("answered", true);
                    socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n"
                                  "Connection: close\r\n\r\n");
                    socket->disconnectFromHost();
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
};

/*! \brief A tile service that answers every request with 503 Service Unavailable: a failure a
 *         retry may cure, told at once. */
class UnavailableServer : public QTcpServer
{
public:
    UnavailableServer()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [socket] {
                    socket->readAll();
                    if (socket->property("answered").toBool())
                        return;
                    socket->setProperty("answered", true);
                    socket->write("HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\n"
                                  "Connection: close\r\n\r\n");
                    socket->disconnectFromHost();
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
};

/*! \brief A tile service that keeps each request's target and answers 404 Not Found. */
class RecordingServer : public QTcpServer
{
public:
    QStringList targets;

    RecordingServer()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    const QByteArray request = socket->readAll();
                    if (socket->property("answered").toBool())
                        return;
                    socket->setProperty("answered", true);
                    const QList<QByteArray> words =
                        request.left(request.indexOf("\r\n")).split(' ');
                    if (words.size() >= 2)
                        targets.append(QString::fromUtf8(words[1]));
                    socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n"
                                  "Connection: close\r\n\r\n");
                    socket->disconnectFromHost();
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
};

/*! \brief One XYZ layer served by \p server. */
BasemapTileSource::Layer layerOn(const QTcpServer &server)
{
    BasemapTileSource::Layer layer;
    layer.urlTemplate =
        QStringLiteral("http://127.0.0.1:%1/{z}/{x}/{y}.png").arg(server.serverPort());
    layer.maxZoom = 19;
    return layer;
}

/*! \brief One layer the view draws itself (P3.5): a solid color. */
BasemapTileSource::Layer drawnLayer(const QColor &color, quint64 revision)
{
    BasemapTileSource::Layer layer;
    layer.render = [color](const TileBounds &, int size) {
        QImage image(size, size, QImage::Format_ARGB32);
        image.fill(color);
        return image;
    };
    layer.renderRevision = revision;
    return layer;
}

/*! \brief The frame asks for \p tiles in order, then ends. */
void frame(BasemapTileSource &source, const std::vector<TileId> &tiles)
{
    for (const TileId &tile : tiles)
        source.tileImage(tile, true);
    source.endFrame();
    QCoreApplication::processEvents(); // endFrame posts scheduleFrame to the source's thread.
}

std::vector<TileId> row(int z, int y, int first, int count)
{
    std::vector<TileId> tiles;
    for (int x = first; x < first + count; ++x)
        tiles.push_back(TileId{z, x, y});
    return tiles;
}

} // namespace

class TestBasemapTileSource : public QObject
{
    Q_OBJECT

private slots:
    void newestFrameDecidesTheQueue();
    void aFrameThatRepeatsNothingClearsTheQueue();
    void requestsRunToCompletionAndAreNotRepeated();
    void aFailedRequestIsAskedAgainAfterABackoff();
    void aTileTheServiceLacksIsTheBundledWorld();
    void bundledTilesNeedNoNetwork();
    void aDrawnLayerNeedsNoNetwork();
    void aDrawnLayersRevisionDropsTheImages();
    void theWorldCanBeSwitchedOff();
    void aMatrixIdPerZoomNamesTheTile();
    void aLayerChoosesItsSurfaces();
    // Owner 2026-12-12: a layer above the mesh in the layer tree paints over the mesh
    void aLayerAboveTheMeshGoesOverIt();
};

void TestBasemapTileSource::newestFrameDecidesTheQueue()
{
    const auto server = silentServer();
    QVERIFY(server->isListening());
    BasemapTileSource source;
    source.setLayers({layerOn(*server)});
    constexpr int kSlots = BasemapTileSource::kMaxInFlight; // "slots" is Qt's keyword.
    // Frame 1 wants 20 tiles: the first 16 go out, the other 4 wait.
    frame(source, row(12, 100, 0, kSlots + 4));
    QCOMPARE(source.inFlightCount(), kSlots);
    QCOMPARE(source.queuedTiles(), row(12, 100, kSlots, 4));
    QCOMPARE(source.counters().networkRequests, kSlots);
    // Frame 2 looks elsewhere: the 4 waiting are dropped; its own tiles wait, the slots being full.
    frame(source, row(12, 200, 0, 3));
    QCOMPARE(source.queuedTiles(), row(12, 200, 0, 3));
    QCOMPARE(source.inFlightCount(), kSlots);
    QCOMPARE(source.counters().networkRequests, kSlots);
}

void TestBasemapTileSource::aFrameThatRepeatsNothingClearsTheQueue()
{
    const auto server = silentServer();
    QVERIFY(server->isListening());
    BasemapTileSource source;
    source.setLayers({layerOn(*server)});
    frame(source, row(12, 100, 0, BasemapTileSource::kMaxInFlight + 4));
    QCOMPARE(source.queuedTiles().size(), size_t(4));
    frame(source, {});
    QVERIFY(source.queuedTiles().empty());
    QCOMPARE(source.inFlightCount(), BasemapTileSource::kMaxInFlight);
}

void TestBasemapTileSource::requestsRunToCompletionAndAreNotRepeated()
{
    auto server = silentServer();
    QVERIFY(server->isListening());
    BasemapTileSource source;
    source.setLayers({layerOn(*server)});
    frame(source, row(10, 5, 0, 4));
    QCOMPARE(source.inFlightCount(), 4);
    QVERIFY(source.queuedTiles().empty());
    // Asked for twice in one frame is one request; asked for again while in flight, none.
    frame(source, {TileId{10, 0, 5}, TileId{10, 0, 5}, TileId{10, 9, 5}, TileId{10, 9, 5}});
    QCOMPARE(source.inFlightCount(), 5);
    QVERIFY(source.queuedTiles().empty());
    QCOMPARE(source.counters().networkRequests, 5);
    // The service goes away: every request fails and the slots empty.
    server.reset();
    QTRY_COMPARE_WITH_TIMEOUT(source.inFlightCount(), 0, 15000);
    QCOMPARE(source.counters().networkFailures, 5);
    QCOMPARE(source.counters().networkRequests, 5);
}

void TestBasemapTileSource::aFailedRequestIsAskedAgainAfterABackoff()
{
    // A failure a retry may cure (the connection dropped, a timeout, a 5xx, throttling) stores
    // nothing, so the tile never settles as the bundled world: the renderer draws its parent, and
    // the tile is asked again after kRetryAfterMs. The failure here is a 503, told at once: a
    // service that vanished instead (the silent server destroyed) fails its requests only at the
    // 15 s transfer timeout on some machines (Qt 6.9.3 on macOS, 2026-12-15), and two such waits
    // around the backoff overran ctest's 30 s function timeout.
    UnavailableServer server;
    QVERIFY(server.isListening());
    BasemapTileSource source;
    source.setLayers({layerOn(server)});
    frame(source, row(10, 5, 0, 4));
    QTRY_COMPARE_WITH_TIMEOUT(source.counters().networkFailures, 4, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(source.inFlightCount(), 0, 10000);
    QCOMPARE(source.counters().composed, 0);
    QVERIFY(source.tileImage(TileId{10, 0, 5}, false) == nullptr);
    // Asked again at once, the tiles wait out the backoff...
    frame(source, row(10, 5, 0, 4));
    QCOMPARE(source.inFlightCount(), 0);
    QCOMPARE(source.counters().networkRequests, 4);
    // ...and go out again after it.
    QTest::qWait(BasemapTileSource::kRetryAfterMs + 100);
    frame(source, row(10, 5, 0, 4));
    QCOMPARE(source.counters().networkRequests, 8);
    QTRY_COMPARE_WITH_TIMEOUT(source.counters().networkFailures, 8, 10000);
}

void TestBasemapTileSource::aTileTheServiceLacksIsTheBundledWorld()
{
    // 404 is an answer: the tile is composed from the layers that have it (here none) and cached,
    // and no later frame asks for it again.
    NotFoundServer server;
    QVERIFY(server.isListening());
    BasemapTileSource source;
    source.setLayers({layerOn(server)});
    frame(source, {TileId{10, 0, 5}});
    QTRY_COMPARE_WITH_TIMEOUT(source.counters().composed, 1, 10000);
    QCOMPARE(source.counters().networkFailures, 1);
    QVERIFY(source.tileImage(TileId{10, 0, 5}, true) != nullptr);
    frame(source, {TileId{10, 0, 5}});
    QCOMPARE(source.counters().networkRequests, 1);
}

void TestBasemapTileSource::bundledTilesNeedNoNetwork()
{
    // Without layers a tile is composed from the bundled world at once, on a worker.
    BasemapTileSource source;
    frame(source, {TileId{2, 1, 1}});
    QCOMPARE(source.inFlightCount(), 0);
    QCOMPARE(source.counters().networkRequests, 0);
    QTRY_VERIFY_WITH_TIMEOUT(source.tileImage(TileId{2, 1, 1}, false) != nullptr, 10000);
    QCOMPARE(source.counters().composed, 1);
}

void TestBasemapTileSource::aDrawnLayerNeedsNoNetwork()
{
    // A drawn layer is composed on a worker at once: alone, nothing goes out; beside a URL layer,
    // only that layer is waited for.
    const auto server = silentServer();
    BasemapTileSource source;
    source.setLayers({drawnLayer(Qt::red, 1)});
    frame(source, {TileId{10, 0, 5}});
    QCOMPARE(source.inFlightCount(), 0);
    QCOMPARE(source.counters().networkRequests, 0);
    std::shared_ptr<const TileImage> image;
    QTRY_VERIFY_WITH_TIMEOUT((image = source.tileImage(TileId{10, 0, 5}, false)) != nullptr, 10000);
    QCOMPARE(source.counters().composed, 1);
    const QColor center = image->levels[0].pixelColor(128, 128);
    QVERIFY2(center.red() > 200 && center.green() < 40 && center.blue() < 40,
             qPrintable(center.name()));

    source.setLayers({layerOn(*server), drawnLayer(Qt::red, 1)});
    frame(source, {TileId{10, 0, 5}});
    QCOMPARE(source.inFlightCount(), 1);
    QCOMPARE(source.counters().networkRequests, 1);
}

void TestBasemapTileSource::aDrawnLayersRevisionDropsTheImages()
{
    // Snapshots compare by revision, not by the function: the same revision keeps the images, a
    // new one drops them.
    BasemapTileSource source;
    source.setLayers({drawnLayer(Qt::red, 1)});
    frame(source, {TileId{10, 0, 5}});
    QTRY_VERIFY_WITH_TIMEOUT(source.tileImage(TileId{10, 0, 5}, false) != nullptr, 10000);
    source.setLayers({drawnLayer(Qt::blue, 1)});
    QVERIFY(source.tileImage(TileId{10, 0, 5}, false) != nullptr);
    source.setLayers({drawnLayer(Qt::blue, 2)});
    QVERIFY(source.tileImage(TileId{10, 0, 5}, false) == nullptr);
    frame(source, {TileId{10, 0, 5}});
    std::shared_ptr<const TileImage> image;
    QTRY_VERIFY_WITH_TIMEOUT((image = source.tileImage(TileId{10, 0, 5}, false)) != nullptr, 10000);
    QVERIFY(image->levels[0].pixelColor(128, 128).blue() > 200);
}

void TestBasemapTileSource::theWorldCanBeSwitchedOff()
{
    // R23 (owner, 2026-12-08): without the world basemap a tile with no layers is composed empty
    // (the surface color shows through); switching it on drops the images and composes the land.
    BasemapTileSource source;
    QVERIFY(source.worldBasemap());
    source.setWorldBasemap(false);
    QVERIFY(!source.worldBasemap());
    const TileId tile{2, 1, 1}; // the Atlantic between the Americas and Africa
    const auto opaquePixels = [](const QImage &image) {
        int n = 0;
        for (int y = 0; y < image.height(); y += 4)
            for (int x = 0; x < image.width(); x += 4)
                n += qAlpha(image.pixel(x, y)) > 0 ? 1 : 0;
        return n;
    };
    frame(source, {tile});
    std::shared_ptr<const TileImage> image;
    QTRY_VERIFY_WITH_TIMEOUT((image = source.tileImage(tile, false)) != nullptr, 10000);
    QCOMPARE(opaquePixels(image->levels[0]), 0);

    const quint64 before = source.revision();
    source.setWorldBasemap(true);
    QVERIFY(source.revision() != before);
    QVERIFY(source.tileImage(tile, false) == nullptr);
    frame(source, {tile});
    QTRY_VERIFY_WITH_TIMEOUT((image = source.tileImage(tile, false)) != nullptr, 10000);
    QVERIFY(opaquePixels(image->levels[0]) > 100);
}

void TestBasemapTileSource::aMatrixIdPerZoomNamesTheTile()
{
    // I1 (owner 2026-12-11): a WMTS layer's KVP GetTile names the tile matrix by the service's
    // identifier of the zoom, not by the zoom number: {m} is the layer's zoomIds entry of the
    // tile's zoom, and the ids tell two layers apart.
    RecordingServer server;
    QVERIFY(server.isListening());
    BasemapTileSource source;
    BasemapTileSource::Layer layer;
    layer.urlTemplate =
        QStringLiteral("http://127.0.0.1:%1/wmts?TILEMATRIX={m}&TILECOL={x}&TILEROW={y}")
            .arg(server.serverPort());
    layer.maxZoom = 12;
    for (int z = 0; z <= 12; ++z)
        layer.zoomIds.append(QStringLiteral("L%1").arg(z));
    BasemapTileSource::Layer other = layer;
    other.zoomIds[12] = QStringLiteral("M12");
    QVERIFY(!(layer == other));
    source.setLayers({layer});
    frame(source, {TileId{12, 5, 7}, TileId{3, 1, 2}});
    QTRY_COMPARE_WITH_TIMEOUT(server.targets.size(), 2, 5000);
    const QString all = server.targets.join(QLatin1Char(' '));
    QVERIFY2(server.targets.contains(QStringLiteral("/wmts?TILEMATRIX=L12&TILECOL=5&TILEROW=7")),
             qPrintable(all));
    QVERIFY2(server.targets.contains(QStringLiteral("/wmts?TILEMATRIX=L3&TILECOL=1&TILEROW=2")),
             qPrintable(all));
}

void TestBasemapTileSource::aLayerChoosesItsSurfaces()
{
    // I3b (owner 2026-12-11, "the aerial image should be draped on the mesh"): a layer's surfaces
    // (Layer::onTiles, Layer::onBed) say which of a tile's two images it joins: the tiles' (the
    // terrain or the flat plane) and the mesh bed's (the ground decal's). Layers on both make
    // one image (bedLevels empty: the same); a layer on one side alone splits them: red on the
    // tiles only and green on the bed only, the world off, give a red tile image and a green bed
    // image; a bed nothing lies on is clear (the decal paints the ground's color alone). The
    // flags are part of the snapshot: a change drops the images as any other does.
    BasemapTileSource source;
    source.setWorldBasemap(false);
    source.setLayers({drawnLayer(Qt::red, 1)});
    frame(source, {TileId{10, 0, 5}});
    std::shared_ptr<const TileImage> image;
    QTRY_VERIFY_WITH_TIMEOUT((image = source.tileImage(TileId{10, 0, 5}, false)) != nullptr, 10000);
    QVERIFY2(image->bedLevels.empty(), "a layer on both surfaces split the tile's images");

    BasemapTileSource::Layer tilesOnly = drawnLayer(Qt::red, 1);
    tilesOnly.onBed = false;
    BasemapTileSource::Layer bedOnly = drawnLayer(Qt::green, 2);
    bedOnly.onTiles = false;
    const quint64 before = source.revision();
    source.setLayers({tilesOnly, bedOnly});
    QVERIFY2(source.revision() != before, "the surfaces changed and the images stayed");
    frame(source, {TileId{10, 0, 5}});
    QTRY_VERIFY_WITH_TIMEOUT((image = source.tileImage(TileId{10, 0, 5}, false)) != nullptr, 10000);
    QCOMPARE(image->bedLevels.size(), image->levels.size());
    const QColor tiles = image->levels[0].pixelColor(128, 128);
    const QColor bed = image->bedLevels[0].pixelColor(128, 128);
    QVERIFY2(tiles.red() > 200 && tiles.green() < 40 && tiles.blue() < 40,
             qPrintable(QStringLiteral("the tiles' image shows %1").arg(tiles.name())));
    QVERIFY2(bed.green() > 200 && bed.red() < 40 && bed.blue() < 40,
             qPrintable(QStringLiteral("the bed's image shows %1").arg(bed.name())));

    // The same two layers, the red one now on both surfaces: a change of the flags alone drops
    // the images, and the bed shows the green painted over the red.
    BasemapTileSource::Layer both = drawnLayer(Qt::red, 1);
    const quint64 split = source.revision();
    source.setLayers({both, bedOnly});
    QVERIFY2(source.revision() != split, "the surfaces alone changed and the images stayed");
    frame(source, {TileId{10, 0, 5}});
    QTRY_VERIFY_WITH_TIMEOUT((image = source.tileImage(TileId{10, 0, 5}, false)) != nullptr, 10000);
    QCOMPARE(image->bedLevels.size(), image->levels.size());
    QVERIFY(image->bedLevels[0].pixelColor(128, 128).green() > 200);
    QVERIFY(image->levels[0].pixelColor(128, 128).red() > 200);

    source.setLayers({tilesOnly});
    frame(source, {TileId{10, 0, 5}});
    QTRY_VERIFY_WITH_TIMEOUT((image = source.tileImage(TileId{10, 0, 5}, false)) != nullptr, 10000);
    QCOMPARE(image->bedLevels.size(), image->levels.size());
    QCOMPARE(image->bedLevels[0].pixelColor(128, 128).alpha(), 0);
    QVERIFY(image->levels[0].pixelColor(128, 128).red() > 200);
}

void TestBasemapTileSource::aLayerAboveTheMeshGoesOverIt()
{
    // Owner 2026-12-12 (the DEM above the mesh in the layer tree was drawn under it in 3D): a
    // layer above the mesh source layer in the tree (Layer::overMesh) joins a third image of the
    // tile, TileImage::overLevels, which the renderer paints over the mesh's cells; it is never
    // composed into the tiles' or the bed's image. Blue under, red over, the world off: the
    // tiles' image is blue alone, the over image red, no bed split. The flag is part of the
    // snapshot: a reorder alone drops the images; without a layer over the mesh the chain is empty.
    BasemapTileSource source;
    source.setWorldBasemap(false);
    const BasemapTileSource::Layer under = drawnLayer(Qt::blue, 1);
    BasemapTileSource::Layer over = drawnLayer(Qt::red, 2);
    over.overMesh = true;
    source.setLayers({under, over});
    frame(source, {TileId{10, 0, 5}});
    std::shared_ptr<const TileImage> image;
    QTRY_VERIFY_WITH_TIMEOUT((image = source.tileImage(TileId{10, 0, 5}, false)) != nullptr, 10000);
    QVERIFY2(image->bedLevels.empty(), "a layer over the mesh split the bed's image");
    QCOMPARE(image->overLevels.size(), image->levels.size());
    const QColor tiles = image->levels[0].pixelColor(128, 128);
    const QColor overMesh = image->overLevels[0].pixelColor(128, 128);
    QVERIFY2(tiles.blue() > 200 && tiles.red() < 40,
             qPrintable(QStringLiteral("the tiles' image shows %1").arg(tiles.name())));
    QVERIFY2(overMesh.red() > 200 && overMesh.blue() < 40,
             qPrintable(QStringLiteral("the image over the mesh shows %1").arg(overMesh.name())));

    // Moved below the mesh (the flag alone changes): the images are dropped and recomposed, the
    // red over the blue in the tiles' image, nothing over the mesh.
    const quint64 before = source.revision();
    over.overMesh = false;
    source.setLayers({under, over});
    QVERIFY2(source.revision() != before, "the order alone changed and the images stayed");
    frame(source, {TileId{10, 0, 5}});
    QTRY_VERIFY_WITH_TIMEOUT((image = source.tileImage(TileId{10, 0, 5}, false)) != nullptr, 10000);
    QVERIFY2(image->overLevels.empty(), "nothing is over the mesh and the chain stayed");
    QVERIFY(image->levels[0].pixelColor(128, 128).red() > 200);
}

QTEST_MAIN(TestBasemapTileSource)
#include "test_basemap_tile_source.moc"
