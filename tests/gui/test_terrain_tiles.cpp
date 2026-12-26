/**
 * @file      test_terrain_tiles.cpp
 * @brief     3D globe viewer P3.2: height tiles (P3 sub-plan section 4, `test_terrain_tiles`).
 * @details   - TerrainTileSource samples a synthetic GeoTIFF at a tile's 65 x 65 vertices: a plane
 *              in lon, lat comes back exactly (bilinear), scaled by the vertical unit; a tile over
 *              the raster's edge feathers to the ellipsoid over kApronCells; a tile inside a nodata
 *              hole has no data; a projected raster is sampled through its CRS.
 *            - The probe: the raster's bounds, its pixel size in meters, maxDataZoom (R8) and the
 *              base height over the model's extent (R6).
 *            - A new source drops the old tiles.
 *            - The renderer lifts a tile by its heights (Metal, offscreen): a 3 km plateau under
 *              the target moves its image up on screen; exaggeration about the base height moves
 *              it further; the stats count the tile and give the texel spacing.
 *            - P4.1: the selection keeps the tiles a terrain raises into view (300 m over a
 *              1,000 m plateau, tilted 60 degrees: a tile under every pixel that sees it).
 *            - Online terrain (2026-12-19): an online source, served here by a local stand-in
 *              (heighttileserver.h), gives the same heights as a raster of the same surface; its
 *              tiles agree along their edges and over the antimeridian; it never asks deeper than
 *              zoom 12; it has no terrain before the base height's tiles arrive, after a failure
 *              (and recovers by itself), or where the service has none; another source drops it.
 *            - Online terrain beyond a raster (2026-12-20): the raster's heights where it has any,
 *              the service's elsewhere, blended over kApronCells; the raster is there at once and
 *              never waits; only tiles with gaps ask for anything.
 *            Rasters and images go to tests/output/globe3d/p3/tiles (reviewable).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "heighttileserver.h"
#include "map/spatialreferencesystem.h"
#include "scene/basemaptilesource.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/scenecameramodel.h"
#include "scene/scenemath.h"
#include "scene/terraintilesource.h"
#include "scene/tilepyramid.h"

#include <QDir>
#include <QImage>
#include <QOffscreenSurface>
#include <QSignalSpy>
#include <QTest>
#include <rhi/qrhi.h>

#include <cpl_conv.h>
#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

namespace
{

QString outputDir()
{
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT);
    QDir().mkpath(dir);
    return dir;
}

constexpr double kNoData = -9999.0;
constexpr int kOnlineRetryMs = BasemapTileSource::kRetryAfterMs;

/*! \brief The plane every geographic fixture holds: meters at a longitude and latitude. */
double plane(double lon, double lat)
{
    return 100.0 + 1000.0 * (lon - 10.0) + 500.0 * (lat - 50.0);
}

/*! \brief Writes a Float32 GeoTIFF; \p value gives a pixel's value by column and row. */
QString writeRaster(const QString &name, int width, int height, const double geo[6],
                    const QString &wkt, const std::function<double(int, int)> &value)
{
    GDALAllRegister();
    const QString path = outputDir() + QLatin1Char('/') + name;
    GDALDriver *driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    if (!driver)
        return {};
    GDALDataset *ds =
        driver->Create(path.toUtf8().constData(), width, height, 1, GDT_Float32, nullptr);
    if (!ds)
        return {};
    double transform[6];
    std::copy(geo, geo + 6, transform);
    ds->SetGeoTransform(transform);
    if (!wkt.isEmpty())
        ds->SetProjection(wkt.toUtf8().constData());
    std::vector<float> buffer(size_t(width) * size_t(height));
    for (int r = 0; r < height; ++r)
        for (int c = 0; c < width; ++c)
            buffer[size_t(r) * size_t(width) + size_t(c)] = float(value(c, r));
    const CPLErr written = ds->GetRasterBand(1)->RasterIO(
        GF_Write, 0, 0, width, height, buffer.data(), width, height, GDT_Float32, 0, 0);
    ds->GetRasterBand(1)->SetNoDataValue(kNoData);
    GDALClose(ds);
    return written == CE_None ? path : QString();
}

QString wktOf(int epsg)
{
    OGRSpatialReference srs;
    srs.importFromEPSG(epsg);
    char *wkt = nullptr;
    srs.exportToWkt(&wkt);
    const QString out = QString::fromUtf8(wkt);
    CPLFree(wkt);
    return out;
}

/*! \brief The plane over lon 10-11, lat 50-51 at 0.01 degree pixels, with an optional nodata hole. */
QString planeRaster(const QString &name, bool hole)
{
    const double geo[6] = {10.0, 0.01, 0.0, 51.0, 0.0, -0.01};
    return writeRaster(name, 100, 100, geo, wktOf(4326), [hole](int c, int r) {
        const double lon = 10.0 + (c + 0.5) * 0.01;
        const double lat = 51.0 - (r + 0.5) * 0.01;
        if (hole && lon > 10.2 && lon < 10.3 && lat > 50.2 && lat < 50.3)
            return kNoData;
        return plane(lon, lat);
    });
}

/*! \brief A tile vertex's longitude and latitude, as the source samples them (i east, j south). */
void vertexLonLat(const TileId &tile, int i, int j, double &lon, double &lat)
{
    const TileBounds b = TilePyramid::bounds(tile);
    const double yNorth = std::asinh(std::tan(b.north * kDegree));
    const double ySouth = std::asinh(std::tan(b.south * kDegree));
    const double n = HeightTile::kSize - 1;
    lon = b.west + (i / n) * (b.east - b.west);
    lat = std::atan(std::sinh(yNorth + (j / n) * (ySouth - yNorth))) / kDegree;
}

bool waitForProbe(TerrainTileSource &source)
{
    for (int i = 0; i < 400; ++i) {
        if (source.probe().ok)
            return true;
        QTest::qWait(25);
    }
    return false;
}

/*! \brief Asks for \p tile as a frame would and waits for it. */
std::shared_ptr<const HeightTile> fetch(TerrainTileSource &source, const TileId &tile)
{
    std::shared_ptr<const HeightTile> out = source.heightTile(tile, true);
    source.endFrame();
    for (int i = 0; i < 400 && !out; ++i) {
        QTest::qWait(25);
        out = source.heightTile(tile, false);
    }
    return out;
}

/*! \brief \p server as a terrain source. */
TerrainSource onlineSource(const HeightTileServer &server)
{
    TerrainSource s;
    s.path = server.address();
    s.name = QStringLiteral("online");
    s.online = true;
    return s;
}

/*! \brief As fetch(), asking again each time as the view's frames do: an online tile waits for the
 *         tiles under it, and their arrival brings the next frame. */
std::shared_ptr<const HeightTile> fetchOnline(TerrainTileSource &source, const TileId &tile)
{
    for (int i = 0; i < 400; ++i) {
        if (auto out = source.heightTile(tile, true))
            return out;
        source.endFrame();
        QTest::qWait(25);
    }
    return nullptr;
}

constexpr double kOffset = 40.0; ///< What the online terrain stands above the raster.

double raisedPlane(double lon, double lat)
{
    return plane(lon, lat) + kOffset;
}

/*! \brief The plane's raster with \p server's terrain beyond it. */
TerrainSource filledSource(const HeightTileServer &server, bool hole = false)
{
    TerrainSource s;
    s.path =
        planeRaster(hole ? QStringLiteral("plane_hole.tif") : QStringLiteral("plane.tif"), hole);
    s.beyond = server.address();
    return s;
}

/*! \brief Asks for \p tiles frame by frame, as the view does, until none waits for the service. */
bool settle(TerrainTileSource &source, const QList<TileId> &tiles)
{
    for (int i = 0; i < 400; ++i) {
        bool done = true;
        for (const TileId &tile : tiles) {
            const auto heights = source.heightTile(tile, true);
            done = done && heights && !heights->waiting;
        }
        if (done)
            return true;
        source.endFrame();
        QTest::qWait(25);
    }
    return false;
}

/*! \brief Heights by tile, for the renderer. */
class FixedHeights : public HeightTileProvider
{
public:
    explicit FixedHeights(int maxZoom) : m_maxZoom(maxZoom) {}
    /*! \brief Every texel at \p height with the given slopes (m/m east and north), weight 1. */
    void plateau(const TileId &tile, float height, float slopeEast = 0.0f, float slopeNorth = 0.0f)
    {
        auto t = std::make_shared<HeightTile>();
        t->texels.assign(size_t(HeightTile::kSize * HeightTile::kSize * HeightTile::kChannels),
                         0.0f);
        for (int k = 0; k < HeightTile::kSize * HeightTile::kSize; ++k) {
            t->texels[size_t(k * HeightTile::kChannels)] = height;
            t->texels[size_t(k * HeightTile::kChannels + 1)] = 1.0f;
            t->texels[size_t(k * HeightTile::kChannels + 2)] = slopeEast;
            t->texels[size_t(k * HeightTile::kChannels + 3)] = slopeNorth;
        }
        t->minHeight = std::min(height, 0.0f);
        t->maxHeight = std::max(height, 0.0f);
        t->anyValid = true;
        m_tiles.insert(tile, t);
    }
    /*! \brief A flat tile whose gap waits for online terrain. */
    void gap(const TileId &tile)
    {
        auto t = std::make_shared<HeightTile>();
        t->texels.assign(size_t(HeightTile::kSize * HeightTile::kSize * HeightTile::kChannels),
                         0.0f);
        t->waiting = true;
        m_tiles.insert(tile, t);
    }
    std::shared_ptr<const HeightTile> heightTile(const TileId &tile, bool) override
    {
        return m_tiles.value(tile);
    }
    int maxDataZoom() const override { return m_maxZoom; }
    double maxCachedHeight() const override
    {
        double top = 0.0;
        for (const auto &t : m_tiles)
            top = std::max(top, double(t->maxHeight));
        return top;
    }
    quint64 revision() const override { return 1; }

private:
    int m_maxZoom;
    QHash<TileId, std::shared_ptr<const HeightTile>> m_tiles;
};

/*! \brief Images by tile: one solid color per marked tile, transparent everywhere else. */
class MarkedTiles : public TileImageProvider
{
public:
    explicit MarkedTiles(int maxZoom) : m_maxZoom(maxZoom)
    {
        QImage clear(256, 256, QImage::Format_RGBA8888_Premultiplied);
        clear.fill(Qt::transparent);
        m_clear = TileImage::fromImage(clear);
    }
    void mark(const TileId &tile, const QColor &color)
    {
        QImage image(256, 256, QImage::Format_RGBA8888_Premultiplied);
        image.fill(color);
        m_marked.insert(tile, TileImage::fromImage(image));
    }
    std::shared_ptr<const TileImage> tileImage(const TileId &tile, bool) override
    {
        return m_marked.value(tile, m_clear);
    }
    int maxDataZoom() const override { return m_maxZoom; }
    quint64 revision() const override { return 1; }

private:
    int m_maxZoom;
    std::shared_ptr<const TileImage> m_clear;
    QHash<TileId, std::shared_ptr<const TileImage>> m_marked;
};

struct Device {
    std::unique_ptr<QOffscreenSurface> surface;
    std::unique_ptr<QRhi> rhi; // Last, so it goes first.
};

Device openDevice()
{
    Device device;
#if defined(Q_OS_MACOS)
    QRhiMetalInitParams metal;
    device.rhi.reset(QRhi::create(QRhi::Metal, &metal));
#endif
    if (!device.rhi) {
        QSurfaceFormat format = QSurfaceFormat::defaultFormat();
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        device.surface.reset(QRhiGles2InitParams::newFallbackSurface(format));
        QRhiGles2InitParams gles;
        gles.format = format;
        gles.fallbackSurface = device.surface.get();
        device.rhi.reset(QRhi::create(QRhi::OpenGLES2, &gles));
    }
    if (device.rhi && !device.rhi->isFeatureSupported(QRhi::TextureArrays))
        device.rhi.reset();
    return device;
}

/*! \brief Draws frames until the renderer has no uploads pending, and for as long as \p again asks
 *  for another one after that; returns the last image. */
QImage drawOffscreen(QRhi &rhi, GlobeRenderer &renderer, const GlobeRenderer::FrameInput &input,
                     const std::function<bool(const QImage &)> &again = {})
{
    const QSize size = input.view.viewport;
    std::unique_ptr<QRhiTexture> color(
        rhi.newTexture(QRhiTexture::RGBA8, size, 1,
                       QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    std::unique_ptr<QRhiTexture> depth(
        rhi.newTexture(QRhiTexture::D32F, size, 1, QRhiTexture::RenderTarget));
    std::unique_ptr<QRhiRenderBuffer> depthBuffer;
    if (!color->create())
        return {};
    QRhiTextureRenderTargetDescription description{QRhiColorAttachment(color.get())};
    if (rhi.isTextureFormatSupported(QRhiTexture::D32F) && depth->create()) {
        description.setDepthTexture(depth.get());
    } else {
        depthBuffer.reset(rhi.newRenderBuffer(QRhiRenderBuffer::DepthStencil, size, 1));
        if (!depthBuffer->create())
            return {};
        description.setDepthStencilBuffer(depthBuffer.get());
    }
    std::unique_ptr<QRhiTextureRenderTarget> target(rhi.newTextureRenderTarget(description));
    std::unique_ptr<QRhiRenderPassDescriptor> pass(target->newCompatibleRenderPassDescriptor());
    target->setRenderPassDescriptor(pass.get());
    if (!target->create())
        return {};

    QImage image;
    for (int frame = 0; frame < 200; ++frame) {
        QRhiCommandBuffer *commands = nullptr;
        if (rhi.beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess)
            return {};
        if (!renderer.render(&rhi, commands, target.get(), input)) {
            rhi.endOffscreenFrame();
            return {};
        }
        QRhiReadbackResult readback;
        QRhiResourceUpdateBatch *batch = rhi.nextResourceUpdateBatch();
        batch->readBackTexture(QRhiReadbackDescription(color.get()), &readback);
        commands->resourceUpdate(batch);
        rhi.endOffscreenFrame();
        image =
            QImage(reinterpret_cast<const uchar *>(readback.data.constData()),
                   readback.pixelSize.width(), readback.pixelSize.height(), QImage::Format_RGBA8888)
                .copy();
        if (rhi.isYUpInFramebuffer())
            image = image.flipped(Qt::Vertical);
        if (!renderer.stats().pending && !(again && again(image)))
            break;
    }
    renderer.release();
    return image;
}

GlobeRenderer::FrameInput inputFor(const SceneCameraModel &camera)
{
    GlobeRenderer::FrameInput input;
    input.view = camera.view();
    input.globe = camera.frame()->isGlobe();
    input.eyeAltitude = camera.eyeAltitude();
    input.range = camera.range();
    input.target = camera.target();
    input.zenith = camera.frame()->upAt(input.view.eye);
    input.devicePixelRatio = 1.0;
    return input;
}

/*! \brief The rendering cases' view: north over 10.5 E 50.5 N from 20 km, tilted 70 degrees. */
struct Scene {
    std::unique_ptr<SceneCameraModel> camera;
    TileId mark{-1, 0, 0}; ///< The selected tile under the target.
};

Scene sceneOver(const GeoFrame *frame)
{
    Scene scene;
    scene.camera = std::make_unique<SceneCameraModel>();
    scene.camera->setFrame(frame);
    scene.camera->setViewportSize(QSize(640, 480));
    scene.camera->setMode(Mode::Perspective);
    scene.camera->lookAt(GeoFrame::ecefFromGeodetic(10.5, 50.5), 20.0e3, 0.0, 70.0);
    const TilePyramid::Selection selection =
        TilePyramid::select(scene.camera->view(), GlobeRenderer::kMaxTileEdgePixels,
                            TilePyramid::kMaxZoom, GlobeRenderer::kMaxTiles);
    for (const TileId &t : selection.tiles) {
        const TileBounds tb = TilePyramid::bounds(t);
        if (10.5 >= tb.west && 10.5 < tb.east && 50.5 >= tb.south && 50.5 < tb.north)
            scene.mark = t;
    }
    return scene;
}

/*! \brief Pixels of the marked tile: reddish over the dark sky and ocean. */
QVector<QPoint> tilePixels(const QImage &image)
{
    QVector<QPoint> at;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x) {
            const QRgb p = image.pixel(x, y);
            if (qRed(p) > 60 && qGreen(p) < 40 && qBlue(p) < 40)
                at.append(QPoint(x, y));
        }
    return at;
}

/*! \brief The mean of one channel (0 red, 1 green, 2 blue) over \p at. */
double meanChannel(const QImage &image, const QVector<QPoint> &at, int channel)
{
    if (at.isEmpty())
        return -1.0;
    double sum = 0.0;
    for (const QPoint &p : at) {
        const QRgb c = image.pixel(p);
        sum += channel == 0 ? qRed(c) : channel == 1 ? qGreen(c) : qBlue(c);
    }
    return sum / at.size();
}

/*! \brief The first row with a red pixel, or -1. */
int topRedRow(const QImage &image)
{
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x) {
            const QRgb p = image.pixel(x, y);
            if (qRed(p) > 200 && qGreen(p) < 80 && qBlue(p) < 80)
                return y;
        }
    return -1;
}

} // namespace

class TestTerrainTiles : public QObject
{
    Q_OBJECT

    std::unique_ptr<SpatialReferenceSystem> m_utm;
    std::unique_ptr<GeoFrame> m_globe;
    Device m_device;

private slots:
    void initTestCase();
    void planeAtTheVertices();
    void edgesFeatherToTheEllipsoid();
    void nodataHoleHasNoData();
    void projectedRasterIsTransformed();
    void probeGivesZoomBoundsAndBaseHeight();
    void newSourceDropsTheOldTiles();
    void modelRevisionFollowsTilesUnderTheModel();
    void drapeRevisionFollowsTilesUnderTheMesh();
    void heightsRaiseTheSurface();
    void slopesFromTheRaster();
    void hillshadeLightsTheSlopes();
    void theSunFollowsTheLightingInput();
    void brightnessScalesTheSunlitRelief();
    void tintAndOpacity();
    void raisedTilesNearTheEyeAreSelected();
    void onlineHeightsMatchTheRaster();
    void onlineHeightsBelowTheSea();
    void onlineTilesAgreeAlongTheirEdges();
    void onlineZoomStopsAtTwelve();
    void onlineBaseHeightComesBeforeTheTerrain();
    void onlineFailureIsTriedAgain();
    void onlineWithoutDataIsNoTerrain_data();
    void onlineWithoutDataIsNoTerrain();
    void anotherSourceDropsTheOnlineOne();
    void gapsTakeTheOnlineHeights_data();
    void gapsTakeTheOnlineHeights();
    void filledTilesAgreeAlongTheirEdges();
    void onlyGapsAreDownloaded();
    void theRasterNeverWaits_data();
    void theRasterNeverWaits();
    void whatWaitsLeavesWithTheView();
    void aModelBeyondTheRasterHasABaseHeight();
    void aFilledTileIsDrawnInPlace();
};

void TestTerrainTiles::initTestCase()
{
    m_utm = std::make_unique<SpatialReferenceSystem>(QStringLiteral("EPSG"), 25832);
    m_globe = std::make_unique<GeoFrame>(m_utm.get());
    QVERIFY(m_globe->isGlobe());
    m_device = openDevice();
}

void TestTerrainTiles::planeAtTheVertices()
{
    const QString path = planeRaster(QStringLiteral("plane.tif"), false);
    QVERIFY(!path.isEmpty());
    TerrainTileSource source;
    TerrainSource s;
    s.path = path;
    s.name = QStringLiteral("plane");
    source.setSource(s);
    QVERIFY(waitForProbe(source));
    const TileId tile = TilePyramid::tileAt(10.5, 50.5, 12);
    const auto heights = fetch(source, tile);
    QVERIFY(heights);
    QVERIFY(heights->anyValid);
    QCOMPARE(int(heights->texels.size()),
             HeightTile::kSize * HeightTile::kSize * HeightTile::kChannels);
    double worst = 0.0;
    float low = 1.0e9f;
    float high = -1.0e9f;
    for (int j = 0; j < HeightTile::kSize; ++j)
        for (int i = 0; i < HeightTile::kSize; ++i) {
            double lon = 0.0;
            double lat = 0.0;
            vertexLonLat(tile, i, j, lon, lat);
            worst = std::max(worst, std::abs(double(heights->height(i, j)) - plane(lon, lat)));
            QCOMPARE(heights->weight(i, j), 1.0f);
            low = std::min(low, heights->height(i, j));
            high = std::max(high, heights->height(i, j));
        }
    QVERIFY2(worst < 0.02, qPrintable(QStringLiteral("worst error %1 m").arg(worst)));
    QCOMPARE(heights->minHeight, low);
    QCOMPARE(heights->maxHeight, high);
    QVERIFY(high - low > 50.0f);

    // R2: feet scale the heights.
    TerrainTileSource feet;
    s.metersPerUnit = 0.3048;
    feet.setSource(s);
    QVERIFY(waitForProbe(feet));
    const auto scaled = fetch(feet, tile);
    QVERIFY(scaled);
    QVERIFY(std::abs(scaled->height(32, 32) - 0.3048f * heights->height(32, 32)) < 0.01f);
    QVERIFY(source.isIdle());
}

void TestTerrainTiles::edgesFeatherToTheEllipsoid()
{
    const QString path = planeRaster(QStringLiteral("plane.tif"), false);
    TerrainTileSource source;
    TerrainSource s;
    s.path = path;
    source.setSource(s);
    QVERIFY(waitForProbe(source));
    // A tile across the raster's east edge (lon 11): its east vertices are off the raster.
    const TileId tile = TilePyramid::tileAt(11.0, 50.5, 12);
    const TileBounds b = TilePyramid::bounds(tile);
    QVERIFY(b.west < 11.0 && b.east > 11.0);
    const auto heights = fetch(source, tile);
    QVERIFY(heights);
    QVERIFY(heights->anyValid);
    const int j = 32;
    int firstOutside = -1;
    for (int i = 0; i < HeightTile::kSize && firstOutside < 0; ++i) {
        double lon = 0.0;
        double lat = 0.0;
        vertexLonLat(tile, i, j, lon, lat);
        if (lon > 11.0)
            firstOutside = i;
    }
    QVERIFY(firstOutside > TerrainTileSource::kApronCells + 2);
    for (int i = 0; i < HeightTile::kSize; ++i) {
        const int cellsIn = firstOutside - i; // 0 or less: outside
        const float expected =
            cellsIn <= 0 ? 0.0f : std::min(float(cellsIn) / TerrainTileSource::kApronCells, 1.0f);
        QVERIFY2(std::abs(heights->weight(i, j) - expected) < 1e-6f,
                 qPrintable(QStringLiteral("column %1: weight %2, expected %3")
                                .arg(i)
                                .arg(heights->weight(i, j))
                                .arg(expected)));
        if (cellsIn <= 0) {
            QCOMPARE(heights->height(i, j), 0.0f);
        } else {
            double lon = 0.0;
            double lat = 0.0;
            vertexLonLat(tile, i, j, lon, lat);
            // The raster's bilinear value: within the last half pixel it is the edge pixel's.
            const double expectedHeight = plane(std::min(lon, 11.0 - 0.005), lat);
            QVERIFY2(std::abs(heights->height(i, j) - expectedHeight) < 0.02,
                     qPrintable(QStringLiteral("column %1: height %2, expected %3")
                                    .arg(i)
                                    .arg(heights->height(i, j))
                                    .arg(expectedHeight)));
        }
    }
    // A tile wholly outside the raster is stored without sampling.
    const TileId outside = TilePyramid::tileAt(12.0, 50.5, 12);
    const auto empty = fetch(source, outside);
    QVERIFY(empty);
    QVERIFY(!empty->anyValid);
    QCOMPARE(empty->maxHeight, 0.0f);
}

void TestTerrainTiles::nodataHoleHasNoData()
{
    const QString path = planeRaster(QStringLiteral("plane_hole.tif"), true);
    TerrainTileSource source;
    TerrainSource s;
    s.path = path;
    source.setSource(s);
    QVERIFY(waitForProbe(source));
    const TileId tile = TilePyramid::tileAt(10.25, 50.25, 13);
    const TileBounds b = TilePyramid::bounds(tile);
    QVERIFY(b.west > 10.2 && b.east < 10.3 && b.south > 50.2 && b.north < 50.3);
    const auto heights = fetch(source, tile);
    QVERIFY(heights);
    QVERIFY(!heights->anyValid);
    QCOMPARE(heights->weight(32, 32), 0.0f);
    QCOMPARE(heights->height(32, 32), 0.0f);
    // Outside the hole the plane is back.
    const auto plain = fetch(source, TilePyramid::tileAt(10.5, 50.5, 13));
    QVERIFY(plain && plain->anyValid);
    QCOMPARE(plain->weight(32, 32), 1.0f);
}

void TestTerrainTiles::projectedRasterIsTransformed()
{
    // UTM 32N, 100 m pixels, 20 km around (10.5 E, 50.5 N); the whole raster is 250 m high.
    const double geo[6] = {596000.0, 100.0, 0.0, 5605000.0, 0.0, -100.0};
    const QString path = writeRaster(QStringLiteral("utm.tif"), 200, 200, geo, wktOf(32632),
                                     [](int, int) { return 250.0; });
    QVERIFY(!path.isEmpty());
    TerrainTileSource source;
    TerrainSource s;
    s.path = path;
    source.setSource(s);
    QVERIFY(waitForProbe(source));
    const TerrainTileSource::Probe probe = source.probe();
    QVERIFY(std::abs(probe.pixelMeters - 100.0) < 1e-6);
    QVERIFY(probe.bounds.west < 10.5 && probe.bounds.east > 10.5);
    QVERIFY(probe.bounds.south < 50.5 && probe.bounds.north > 50.5);
    const TileId tile = TilePyramid::tileAt(10.5, 50.5, 13);
    const auto heights = fetch(source, tile);
    QVERIFY(heights && heights->anyValid);
    for (int j = 0; j < HeightTile::kSize; j += 8)
        for (int i = 0; i < HeightTile::kSize; i += 8) {
            QCOMPARE(heights->weight(i, j), 1.0f);
            QVERIFY(std::abs(heights->height(i, j) - 250.0f) < 1e-3f);
        }
}

void TestTerrainTiles::probeGivesZoomBoundsAndBaseHeight()
{
    const QString path = planeRaster(QStringLiteral("plane.tif"), false);
    TerrainTileSource source;
    QSignalSpy probed(&source, &TerrainTileSource::probed);
    QSignalSpy base(&source, &TerrainTileSource::baseHeightChanged);
    QCOMPARE(source.maxDataZoom(), -1);
    TerrainSource s;
    s.path = path;
    source.setModelExtent(TileBounds{10.4, 50.4, 10.6, 50.6});
    source.setSource(s);
    QVERIFY(waitForProbe(source));
    QVERIFY(probed.count() >= 1);
    const TerrainTileSource::Probe probe = source.probe();
    QVERIFY(std::abs(probe.bounds.west - 10.0) < 1e-9);
    QVERIFY(std::abs(probe.bounds.east - 11.0) < 1e-9);
    QVERIFY(std::abs(probe.bounds.south - 50.0) < 1e-9);
    QVERIFY(std::abs(probe.bounds.north - 51.0) < 1e-9);
    // 0.01 degrees at 50.5 N is 708 m; the zoom whose 64-cell tiles have texels closest to it is 9.
    const double expectedPixel = 0.01 * kDegree * GeoFrame::kSemiMajor * std::cos(50.5 * kDegree);
    QVERIFY(std::abs(probe.pixelMeters - expectedPixel) < 1.0);
    QCOMPARE(probe.maxDataZoom, 9);
    QCOMPARE(source.maxDataZoom(), 9);
    // R6: the plane's minimum over the extent is at its southwest corner.
    QTRY_VERIFY_WITH_TIMEOUT(base.count() >= 1, 5000);
    const double low = source.baseHeight();
    QVERIFY2(low > plane(10.4, 50.4) && low < plane(10.4, 50.4) + 6.0,
             qPrintable(QStringLiteral("base height %1").arg(low)));
    // A new extent is sampled again; the same one is not.
    source.setModelExtent(TileBounds{10.8, 50.8, 10.9, 50.9});
    QTRY_VERIFY_WITH_TIMEOUT(source.baseHeight() > plane(10.8, 50.8), 5000);
    QVERIFY(source.baseHeight() < plane(10.8, 50.8) + 6.0);
    const int probes = probed.count();
    source.setModelExtent(TileBounds{10.8, 50.8, 10.9, 50.9});
    QTest::qWait(100);
    QCOMPARE(probed.count(), probes);
}

void TestTerrainTiles::newSourceDropsTheOldTiles()
{
    const QString plain = planeRaster(QStringLiteral("plane.tif"), false);
    const QString holed = planeRaster(QStringLiteral("plane_hole.tif"), true);
    TerrainTileSource source;
    TerrainSource s;
    s.path = plain;
    source.setSource(s);
    QVERIFY(waitForProbe(source));
    const TileId tile = TilePyramid::tileAt(10.25, 50.25, 13);
    QVERIFY(fetch(source, tile));
    const quint64 revision = source.revision();
    QCOMPARE(source.cachedTiles(), 1);
    s.path = holed;
    source.setSource(s);
    QVERIFY(source.revision() > revision);
    QCOMPARE(source.cachedTiles(), 0);
    QVERIFY(!source.heightTile(tile, false));
    QVERIFY(waitForProbe(source));
    const auto again = fetch(source, tile);
    QVERIFY(again);
    QVERIFY(!again->anyValid); // the hole, this time
    // No source: nothing is asked for.
    source.setSource(TerrainSource{});
    QCOMPARE(source.maxDataZoom(), -1);
    QVERIFY(!source.heightTile(tile, true));
    source.endFrame();
    QTest::qWait(50);
    QVERIFY(source.isIdle());
}

void TestTerrainTiles::modelRevisionFollowsTilesUnderTheModel()
{
    // P3.6: the view rebuilds the network snapshot only when the heights under the model may have
    // changed (a new source, its probe, a stored tile with data that touches the model's extent),
    // not on every tile a turn brings in.
    const QString path = planeRaster(QStringLiteral("plane.tif"), false);
    QVERIFY(!path.isEmpty());
    TerrainTileSource source;
    source.setModelExtent(TileBounds{10.45, 50.45, 10.55, 50.55});
    const quint64 none = source.modelRevision();
    TerrainSource s;
    s.path = path;
    s.name = QStringLiteral("plane");
    source.setSource(s);
    QVERIFY(source.modelRevision() > none);
    QVERIFY(waitForProbe(source));
    const quint64 probed = source.modelRevision();
    // A tile wholly outside the raster is stored empty: nothing under the model changed.
    QVERIFY(fetch(source, TilePyramid::tileAt(0.5, 0.5, 12)));
    QCOMPARE(source.modelRevision(), probed);
    // A tile with data away from the model: nothing under the model either.
    QVERIFY(fetch(source, TilePyramid::tileAt(10.9, 50.9, 12)));
    QCOMPARE(source.modelRevision(), probed);
    // A tile under the model.
    QVERIFY(fetch(source, TilePyramid::tileAt(10.5, 50.5, 12)));
    const quint64 under = source.modelRevision();
    QVERIFY(under > probed);
    QVERIFY(fetch(source, TilePyramid::tileAt(10.1, 50.1, 12)));
    QCOMPARE(source.modelRevision(), under);
}

void TestTerrainTiles::drapeRevisionFollowsTilesUnderTheMesh()
{
    // Owner 2026-12-08 (the mesh on the terrain): the view re-places the 2D mesh when the heights
    // under the mesh's extent may have changed (a new source, its probe, a stored tile with data
    // that touches it), which the model's extent need not cover; the base height still comes from
    // the model's extent alone.
    const QString path = planeRaster(QStringLiteral("plane.tif"), false);
    QVERIFY(!path.isEmpty());
    TerrainTileSource source;
    source.setModelExtent(TileBounds{10.45, 50.45, 10.55, 50.55});
    QVERIFY(source.setDrapeExtent(TileBounds{10.85, 50.85, 10.95, 50.95}));
    QVERIFY(!source.setDrapeExtent(TileBounds{10.85, 50.85, 10.95, 50.95}));
    const quint64 none = source.drapeRevision();
    TerrainSource s;
    s.path = path;
    s.name = QStringLiteral("plane");
    source.setSource(s);
    QVERIFY(source.drapeRevision() > none);
    QVERIFY(waitForProbe(source));
    const quint64 probed = source.drapeRevision();
    const double base = source.baseHeight();
    // A tile wholly outside the raster is stored empty: nothing under the mesh changed.
    QVERIFY(fetch(source, TilePyramid::tileAt(0.5, 0.5, 12)));
    QCOMPARE(source.drapeRevision(), probed);
    // A tile with data under the model, away from the mesh.
    QVERIFY(fetch(source, TilePyramid::tileAt(10.5, 50.5, 12)));
    QCOMPARE(source.drapeRevision(), probed);
    // A tile under the mesh, outside the model's extent: the drape moves, the model does not.
    const quint64 model = source.modelRevision();
    QVERIFY(fetch(source, TilePyramid::tileAt(10.9, 50.9, 12)));
    QVERIFY(source.drapeRevision() > probed);
    QCOMPARE(source.modelRevision(), model);
    QCOMPARE(source.baseHeight(), base);
    // Without a mesh nothing moves it.
    QVERIFY(source.setDrapeExtent(std::nullopt));
    const quint64 cleared = source.drapeRevision();
    QVERIFY(fetch(source, TilePyramid::tileAt(10.91, 50.91, 13)));
    QCOMPARE(source.drapeRevision(), cleared);
}

void TestTerrainTiles::heightsRaiseTheSurface()
{
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    // Looking north over the tile under the target from 20 km, tilted well over; the tile is red.
    auto cam = std::make_unique<SceneCameraModel>();
    cam->setFrame(m_globe.get());
    cam->setViewportSize(QSize(640, 480));
    cam->setMode(Mode::Perspective);
    cam->lookAt(GeoFrame::ecefFromGeodetic(10.5, 50.5), 20.0e3, 0.0, 70.0);
    const CameraView view = cam->view();
    const TilePyramid::Selection selection = TilePyramid::select(
        view, GlobeRenderer::kMaxTileEdgePixels, TilePyramid::kMaxZoom, GlobeRenderer::kMaxTiles);
    TileId mark{-1, 0, 0};
    for (const TileId &t : selection.tiles) {
        const TileBounds tb = TilePyramid::bounds(t);
        if (10.5 >= tb.west && 10.5 < tb.east && 50.5 >= tb.south && 50.5 < tb.north)
            mark = t;
    }
    QVERIFY(mark.z >= 0);
    MarkedTiles imagery(TilePyramid::kMaxZoom);
    imagery.mark(mark, QColor(255, 0, 0));
    const GlobeRenderer::FrameInput input = inputFor(*cam);

    // Flat: no height provider.
    int flatTop = -1;
    {
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        const QImage image = drawOffscreen(*m_device.rhi, renderer, input);
        QVERIFY(!image.isNull());
        image.save(outputDir() + QStringLiteral("/plateau_flat.png"));
        flatTop = topRedRow(image);
        QVERIFY(flatTop > 0);
        QCOMPARE(renderer.stats().heightTilesOwn, 0);
    }
    // A 3 km plateau on the tile: its image rises on screen.
    FixedHeights heights(mark.z);
    heights.plateau(mark, 3000.0f);
    int raisedTop = -1;
    {
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        renderer.setHeightProvider(&heights);
        const QImage image = drawOffscreen(*m_device.rhi, renderer, input);
        QVERIFY(!image.isNull());
        image.save(outputDir() + QStringLiteral("/plateau_raised.png"));
        raisedTop = topRedRow(image);
        QVERIFY(raisedTop > 0);
        const GlobeRenderer::Stats &s = renderer.stats();
        QVERIFY2(s.heightTilesOwn >= 1, qPrintable(QStringLiteral("own %1").arg(s.heightTilesOwn)));
        // The deepest level's texel spacing at 50.5 N against a device pixel at 20 km.
        const double texel = 2.0 * kPi * GeoFrame::kSemiMajor * std::cos(50.5 * kDegree) /
                             double(TilePyramid::tilesAcross(mark.z)) / 64.0;
        QVERIFY(std::abs(s.heightTexelMeters - texel) < 1e-6 * texel);
        QVERIFY(s.heightTexelsPerPixel > 0.0);
    }
    QVERIFY2(raisedTop < flatTop - 20,
             qPrintable(QStringLiteral("top row raised %1, flat %2").arg(raisedTop).arg(flatTop)));
    // Exaggeration 2 about base 0 doubles the lift.
    {
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        renderer.setHeightProvider(&heights);
        GlobeRenderer::FrameInput exaggerated = input;
        exaggerated.exaggeration = 2.0;
        const QImage image = drawOffscreen(*m_device.rhi, renderer, exaggerated);
        QVERIFY(!image.isNull());
        image.save(outputDir() + QStringLiteral("/plateau_exaggerated.png"));
        const int top = topRedRow(image);
        QVERIFY2(top >= 0 && top < raisedTop - 10,
                 qPrintable(
                     QStringLiteral("top row exaggerated %1, raised %2").arg(top).arg(raisedTop)));
    }
    // About a base height of 3000 m the plateau stays where it is.
    {
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        renderer.setHeightProvider(&heights);
        GlobeRenderer::FrameInput about = input;
        about.exaggeration = 2.0;
        about.baseHeight = 3000.0;
        const QImage image = drawOffscreen(*m_device.rhi, renderer, about);
        QVERIFY(!image.isNull());
        QCOMPARE(topRedRow(image), raisedTop);
    }
}

void TestTerrainTiles::slopesFromTheRaster()
{
    // P3.3: the plane's slopes, east and north, at every vertex (central differences over the
    // margin, so the edge vertices have them too); the sphere's meters per degree.
    const QString path = planeRaster(QStringLiteral("plane.tif"), false);
    TerrainTileSource source;
    TerrainSource s;
    s.path = path;
    source.setSource(s);
    QVERIFY(waitForProbe(source));
    const TileId tile = TilePyramid::tileAt(10.5, 50.5, 12);
    const auto heights = fetch(source, tile);
    QVERIFY(heights);
    const double meterPerDegree = GeoFrame::kSemiMajor * kDegree;
    for (int j = 0; j < HeightTile::kSize; ++j)
        for (int i = 0; i < HeightTile::kSize; ++i) {
            double lon = 0.0;
            double lat = 0.0;
            vertexLonLat(tile, i, j, lon, lat);
            const double east = 1000.0 / (meterPerDegree * std::cos(lat * kDegree));
            const double north = 500.0 / meterPerDegree;
            QVERIFY2(std::abs(heights->slopeEast(i, j) - east) < 0.005 * east,
                     qPrintable(QStringLiteral("(%1, %2) east %3, expected %4")
                                    .arg(i)
                                    .arg(j)
                                    .arg(heights->slopeEast(i, j))
                                    .arg(east)));
            QVERIFY2(std::abs(heights->slopeNorth(i, j) - north) < 0.005 * north,
                     qPrintable(QStringLiteral("(%1, %2) north %3, expected %4")
                                    .arg(i)
                                    .arg(j)
                                    .arg(heights->slopeNorth(i, j))
                                    .arg(north)));
        }
    // Feet scale the slopes with the heights.
    TerrainTileSource feet;
    s.metersPerUnit = 0.3048;
    feet.setSource(s);
    QVERIFY(waitForProbe(feet));
    const auto scaled = fetch(feet, tile);
    QVERIFY(scaled);
    QVERIFY(std::abs(scaled->slopeEast(32, 32) - 0.3048f * heights->slopeEast(32, 32)) < 1e-5f);
    // In the nodata hole the slopes are 0 like the heights.
    TerrainTileSource holed;
    s.metersPerUnit = 1.0;
    s.path = planeRaster(QStringLiteral("plane_hole.tif"), true);
    holed.setSource(s);
    QVERIFY(waitForProbe(holed));
    const auto hole = fetch(holed, TilePyramid::tileAt(10.25, 50.25, 13));
    QVERIFY(hole);
    QCOMPARE(hole->slopeEast(32, 32), 0.0f);
    QCOMPARE(hole->slopeNorth(32, 32), 0.0f);
}

void TestTerrainTiles::hillshadeLightsTheSlopes()
{
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    // The tile under the target in mid red (160, 0, 0): a slope facing the sun (north-west)
    // brightens it, one facing away darkens it, level ground keeps it; off, all three match.
    const Scene scene = sceneOver(m_globe.get());
    QVERIFY(scene.mark.z >= 0);
    MarkedTiles imagery(TilePyramid::kMaxZoom);
    imagery.mark(scene.mark, QColor(160, 0, 0));
    const GlobeRenderer::FrameInput input = inputFor(*scene.camera);
    auto redOf = [&](float slopeEast, float slopeNorth, bool hillshade, const QString &name) {
        FixedHeights heights(scene.mark.z);
        heights.plateau(scene.mark, 1000.0f, slopeEast, slopeNorth);
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        renderer.setHeightProvider(&heights);
        GlobeRenderer::FrameInput shaded = input;
        shaded.hillshade = hillshade;
        const QImage image = drawOffscreen(*m_device.rhi, renderer, shaded);
        image.save(outputDir() + QStringLiteral("/shade_%1.png").arg(name));
        const QVector<QPoint> at = tilePixels(image);
        return at.size() > 500 ? meanChannel(image, at, 0) : -1.0;
    };
    const double level = redOf(0.0f, 0.0f, true, QStringLiteral("level"));
    const double toSun = redOf(0.5f, -0.5f, true, QStringLiteral("to_sun"));
    const double fromSun = redOf(-0.5f, 0.5f, true, QStringLiteral("from_sun"));
    QVERIFY2(std::abs(level - 160.0) < 3.0, qPrintable(QStringLiteral("level %1").arg(level)));
    QVERIFY2(toSun > level + 20.0,
             qPrintable(QStringLiteral("to sun %1, level %2").arg(toSun).arg(level)));
    QVERIFY2(fromSun < level - 40.0,
             qPrintable(QStringLiteral("from sun %1, level %2").arg(fromSun).arg(level)));
    const double offTo = redOf(0.5f, -0.5f, false, QStringLiteral("off_to_sun"));
    const double offFrom = redOf(-0.5f, 0.5f, false, QStringLiteral("off_from_sun"));
    QVERIFY2(
        std::abs(offTo - level) < 3.0 && std::abs(offFrom - level) < 3.0,
        qPrintable(QStringLiteral("off %1 / %2, level %3").arg(offTo).arg(offFrom).arg(level)));
}

/*! 3D globe viewer P4 sub-plan R30: the sun comes from FrameInput, not a shader constant. A
 *  west-facing slope is bright under a western sun and dark under an eastern one; level ground
 *  keeps its color under any sun; shading strength 0 is flat like hillshade off,
 *  and 1 leaves no ambient light on the slope facing away. */
void TestTerrainTiles::theSunFollowsTheLightingInput()
{
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    const Scene scene = sceneOver(m_globe.get());
    QVERIFY(scene.mark.z >= 0);
    MarkedTiles imagery(TilePyramid::kMaxZoom);
    imagery.mark(scene.mark, QColor(160, 0, 0));
    const GlobeRenderer::FrameInput input = inputFor(*scene.camera);
    // A slope rising to the east faces west (its normal leans west).
    auto redOf = [&](float slopeEast, double azimuth, double altitude, double strength,
                     const QString &name) {
        FixedHeights heights(scene.mark.z);
        heights.plateau(scene.mark, 1000.0f, slopeEast, 0.0f);
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        renderer.setHeightProvider(&heights);
        GlobeRenderer::FrameInput lit = input;
        lit.hillshade = true;
        lit.sunAzimuth = azimuth;
        lit.sunAltitude = altitude;
        lit.shadingStrength = strength;
        const QImage image = drawOffscreen(*m_device.rhi, renderer, lit);
        image.save(outputDir() + QStringLiteral("/sun_%1.png").arg(name));
        const QVector<QPoint> at = tilePixels(image);
        return at.size() > 500 ? meanChannel(image, at, 0) : -1.0;
    };
    const double level = redOf(0.0f, 270.0, 45.0, 0.65, QStringLiteral("level"));
    QVERIFY2(std::abs(level - 160.0) < 3.0, qPrintable(QStringLiteral("level %1").arg(level)));
    const double westSun = redOf(1.0f, 270.0, 45.0, 0.65, QStringLiteral("west"));
    const double eastSun = redOf(1.0f, 90.0, 45.0, 0.65, QStringLiteral("east"));
    QVERIFY2(westSun > level + 20.0,
             qPrintable(QStringLiteral("west sun %1, level %2").arg(westSun).arg(level)));
    QVERIFY2(eastSun < level - 40.0,
             qPrintable(QStringLiteral("east sun %1, level %2").arg(eastSun).arg(level)));
    // The normalization keeps level ground at the imagery's color under a low sun too, and the
    // west face stays in its shade (the ambient share is divided by less, so it is lighter than
    // under a high sun, not darker: the whole relief brightens as level ground is held).
    const double lowLevel = redOf(0.0f, 90.0, 10.0, 0.65, QStringLiteral("level_low"));
    const double lowEast = redOf(1.0f, 90.0, 10.0, 0.65, QStringLiteral("east_low"));
    QVERIFY2(std::abs(lowLevel - 160.0) < 3.0,
             qPrintable(QStringLiteral("low level %1").arg(lowLevel)));
    QVERIFY2(
        lowEast < level - 20.0 && lowEast > eastSun,
        qPrintable(
            QStringLiteral("low east %1, east %2, level %3").arg(lowEast).arg(eastSun).arg(level)));
    // Strength 0: flat, whatever the sun. Strength 1: the face away from the sun is black.
    const double flat = redOf(1.0f, 90.0, 45.0, 0.0, QStringLiteral("flat"));
    QVERIFY2(std::abs(flat - level) < 3.0,
             qPrintable(QStringLiteral("flat %1, level %2").arg(flat).arg(level)));
    const double noAmbient = redOf(1.0f, 90.0, 10.0, 1.0, QStringLiteral("no_ambient"));
    QVERIFY2(noAmbient < 8.0, qPrintable(QStringLiteral("no ambient %1").arg(noAmbient)));
}

/*! R38 (owner 2026-12-08: the sun's brightness): with the hillshade on, the brightness scales
 *  what the sun lights: level ground in mid red (160) goes to 208 at 130 % and 112 at 70 %, with
 *  heights or without (no seam at a terrain's edge). With the hillshade off the sun lights
 *  nothing, and the brightness changes nothing. */
void TestTerrainTiles::brightnessScalesTheSunlitRelief()
{
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    const Scene scene = sceneOver(m_globe.get());
    QVERIFY(scene.mark.z >= 0);
    MarkedTiles imagery(TilePyramid::kMaxZoom);
    imagery.mark(scene.mark, QColor(160, 0, 0));
    const GlobeRenderer::FrameInput input = inputFor(*scene.camera);
    auto redOf = [&](bool withHeights, bool hillshade, double brightness, const QString &name) {
        FixedHeights heights(scene.mark.z);
        heights.plateau(scene.mark, 1000.0f);
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        if (withHeights)
            renderer.setHeightProvider(&heights);
        GlobeRenderer::FrameInput lit = input;
        lit.hillshade = hillshade;
        lit.sunBrightness = brightness;
        const QImage image = drawOffscreen(*m_device.rhi, renderer, lit);
        image.save(outputDir() + QStringLiteral("/brightness_%1.png").arg(name));
        const QVector<QPoint> at = tilePixels(image);
        return at.size() > 500 ? meanChannel(image, at, 0) : -1.0;
    };
    struct Case {
        const char *name;
        bool heights;
        bool hillshade;
        double brightness;
        double red;
    };
    for (const Case &c :
         {Case{"level_100", true, true, 1.0, 160.0}, Case{"level_130", true, true, 1.3, 208.0},
          Case{"level_70", true, true, 0.7, 112.0}, Case{"no_heights_130", false, true, 1.3, 208.0},
          Case{"off_130", true, false, 1.3, 160.0}, Case{"off_70", true, false, 0.7, 160.0}}) {
        const double red = redOf(c.heights, c.hillshade, c.brightness, QLatin1String(c.name));
        QVERIFY2(std::abs(red - c.red) < 3.0, qPrintable(QStringLiteral("%1: red %2, expected %3")
                                                             .arg(QLatin1String(c.name))
                                                             .arg(red)
                                                             .arg(c.red)));
    }
}

void TestTerrainTiles::tintAndOpacity()
{
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    // A level 2,000 m plateau in mid red: the elevation tint whitens it at 35 %; the ground stays
    // solid at every opacity (owner 2026-12-12).
    const Scene scene = sceneOver(m_globe.get());
    QVERIFY(scene.mark.z >= 0);
    MarkedTiles imagery(TilePyramid::kMaxZoom);
    imagery.mark(scene.mark, QColor(160, 0, 0));
    FixedHeights heights(scene.mark.z);
    heights.plateau(scene.mark, 2000.0f);
    const GlobeRenderer::FrameInput input = inputFor(*scene.camera);
    auto draw = [&](HeightTileProvider &provider, const GlobeRenderer::FrameInput &in,
                    const QString &name) {
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        renderer.setHeightProvider(&provider);
        const QImage image = drawOffscreen(*m_device.rhi, renderer, in);
        image.save(outputDir() + QStringLiteral("/%1.png").arg(name));
        return image;
    };
    const QImage plain = draw(heights, input, QStringLiteral("tint_off"));
    const QVector<QPoint> at = tilePixels(plain);
    QVERIFY(at.size() > 500);
    QVERIFY(meanChannel(plain, at, 1) < 5.0);

    GlobeRenderer::FrameInput tinted = input;
    tinted.elevationTint = true;
    const QImage tint = draw(heights, tinted, QStringLiteral("tint_on"));
    const double green = meanChannel(tint, at, 1);
    const double red = meanChannel(tint, at, 0);
    QVERIFY2(green > 70.0 && green < 110.0, qPrintable(QStringLiteral("green %1").arg(green)));
    QVERIFY2(red > 170.0, qPrintable(QStringLiteral("red %1").arg(red)));

    // Owner 2026-12-12: the ground opacity is how much the ground hides what lies under it
    // (NetworkPass draws the hidden pieces at 1 - it); the ground itself stays solid against the
    // sky at every opacity, and its skirt (the plateau's cliff, which a translucent surface once
    // dropped) hangs at every opacity, or cracks would open between zoom levels at the default
    // 0.4. The plateau's image at opacity 0.4 and at 0 is the one at 1, pixel for pixel.
    const auto same = [](const QImage &a, const QImage &b) {
        if (a.size() != b.size())
            return false;
        for (int y = 0; y < a.height(); ++y)
            for (int x = 0; x < a.width(); ++x) {
                const QRgb p = a.pixel(x, y);
                const QRgb q = b.pixel(x, y);
                if (std::abs(qRed(p) - qRed(q)) > 2 || std::abs(qGreen(p) - qGreen(q)) > 2 ||
                    std::abs(qBlue(p) - qBlue(q)) > 2) {
                    qWarning("pixel %d,%d is %08x, expected %08x", x, y, p, q);
                    return false;
                }
            }
        return true;
    };
    for (const double opacity : {0.4, 0.0}) {
        GlobeRenderer::FrameInput faded = input;
        faded.opacity = opacity;
        const QImage image =
            draw(heights, faded, QStringLiteral("opacity_%1").arg(int(100.0 * opacity)));
        QVERIFY2(same(image, plain),
                 qPrintable(QStringLiteral("the ground is not solid at opacity %1").arg(opacity)));
        QCOMPARE(tilePixels(image).size(), at.size()); // the skirt hangs
    }
}

void TestTerrainTiles::raisedTilesNearTheEyeAreSelected()
{
    // A terrain raises the tiles toward the eye. 300 m over a 1,000 m plateau and tilted 60
    // degrees, every pixel down the view's center column sees the plateau, at points whose tiles'
    // footprints on the ellipsoid lie below the view: the selection must keep a tile under each
    // (P4.1 found the near tiles culled, and the sky, without depth, in their place).
    constexpr double kPlateau = 1000.0;
    SceneCameraModel camera;
    camera.setFrame(m_globe.get());
    camera.setViewportSize(QSize(400, 300));
    camera.setMode(Mode::Perspective);
    camera.lookAt(GeoFrame::ecefFromGeodetic(10.5, 50.5, kPlateau), 600.0, 0.0, 60.0);
    const TilePyramid::Selection selection =
        TilePyramid::select(camera.view(), GlobeRenderer::kMaxTileEdgePixels, TilePyramid::kMaxZoom,
                            GlobeRenderer::kMaxTiles, kPlateau);
    int seen = 0;
    for (int y = 120; y < 300; y += 10) {
        Vec3d origin;
        Vec3d direction;
        camera.rayAt(QPointF(200.5, y + 0.5), origin, direction);
        // Where the ray comes down to the plateau: bisection on the height along it.
        double near = 0.0;
        double far = 1.0e5;
        if (GeoFrame::geodeticFromEcef(origin + direction * far).height > kPlateau)
            continue;
        for (int i = 0; i < 60; ++i) {
            const double mid = 0.5 * (near + far);
            (GeoFrame::geodeticFromEcef(origin + direction * mid).height > kPlateau ? near : far) =
                mid;
        }
        const GeoPoint at = GeoFrame::geodeticFromEcef(origin + direction * far);
        ++seen;
        const bool covered =
            std::any_of(selection.tiles.cbegin(), selection.tiles.cend(), [&](const TileId &t) {
                const TileBounds b = TilePyramid::bounds(t);
                return at.lon >= b.west && at.lon < b.east && at.lat >= b.south && at.lat < b.north;
            });
        QVERIFY2(covered, qPrintable(QStringLiteral("row %1 sees %2, %3: no tile (%4 culled by "
                                                    "the frustum)")
                                         .arg(y)
                                         .arg(at.lon, 0, 'f', 5)
                                         .arg(at.lat, 0, 'f', 5)
                                         .arg(selection.culledFrustum)));
    }
    QVERIFY(seen > 10);
}

void TestTerrainTiles::onlineHeightsMatchTheRaster()
{
    HeightTileServer server(plane);
    TerrainTileSource online;
    online.setSource(onlineSource(server));
    QVERIFY(waitForProbe(online));
    TerrainTileSource raster;
    TerrainSource s;
    s.path = planeRaster(QStringLiteral("plane.tif"), false);
    raster.setSource(s);
    QVERIFY(waitForProbe(raster));
    const TileId tile = TilePyramid::tileAt(10.5, 50.5, 12);
    const auto a = fetchOnline(online, tile);
    const auto b = fetch(raster, tile);
    QVERIFY(a && b && a->anyValid);
    QCOMPARE(a->texels.size(), b->texels.size());
    double worst = 0.0;
    double worstSlope = 0.0;
    for (int j = 0; j < HeightTile::kSize; ++j)
        for (int i = 0; i < HeightTile::kSize; ++i) {
            double lon = 0.0;
            double lat = 0.0;
            vertexLonLat(tile, i, j, lon, lat);
            QCOMPARE(a->weight(i, j), 1.0f);
            worst = std::max(worst, std::abs(double(a->height(i, j)) - plane(lon, lat)));
            worst = std::max(worst, std::abs(double(a->height(i, j) - b->height(i, j))));
            const size_t k = size_t((j * HeightTile::kSize + i) * HeightTile::kChannels);
            for (size_t c : {size_t(2), size_t(3)})
                worstSlope =
                    std::max(worstSlope, std::abs(double(a->texels[k + c] - b->texels[k + c])));
        }
    QVERIFY2(worst < 0.03, qPrintable(QStringLiteral("worst error %1 m").arg(worst)));
    QVERIFY2(worstSlope < 1e-3, qPrintable(QStringLiteral("worst slope %1").arg(worstSlope)));
}

void TestTerrainTiles::onlineHeightsBelowTheSea()
{
    HeightTileServer server([](double, double) { return -427.5; });
    TerrainTileSource source;
    source.setSource(onlineSource(server));
    QVERIFY(waitForProbe(source));
    const auto heights = fetchOnline(source, TilePyramid::tileAt(35.5, 31.5, 14));
    QVERIFY(heights && heights->anyValid);
    QCOMPARE(heights->height(0, 0), -427.5f);
    QCOMPARE(heights->height(64, 64), -427.5f);
    QCOMPARE(heights->minHeight, -427.5f);
    QCOMPARE(heights->maxHeight, -427.5f);
}

void TestTerrainTiles::onlineTilesAgreeAlongTheirEdges()
{
    HeightTileServer server([](double lon, double lat) {
        return 900.0 * std::cos(lon * kDegree * 40.0) + 300.0 * std::sin(lat * kDegree * 25.0);
    });
    TerrainTileSource source;
    source.setSource(onlineSource(server));
    QVERIFY(waitForProbe(source));
    // Height tiles of zoom 13 read the service's zoom 10, eight to one of its tiles. West to east:
    // inside one of its tiles, from one to the next, and over the antimeridian.
    const int across = TilePyramid::tilesAcross(13);
    for (const int x : {8 * 500 + 3, 8 * 500 + 7, across - 1}) {
        const auto west = fetchOnline(source, TileId{13, x, 2600});
        const auto east = fetchOnline(source, TileId{13, (x + 1) % across, 2600});
        QVERIFY(west && east);
        for (int j = 0; j < HeightTile::kSize; ++j) {
            QCOMPARE(west->weight(64, j), 1.0f);
            QVERIFY2(std::abs(west->height(64, j) - east->height(0, j)) < 1e-3f,
                     qPrintable(QStringLiteral("column %1, row %2").arg(x).arg(j)));
        }
    }
    // North to south, from one of the service's tiles to the next.
    const auto north = fetchOnline(source, TileId{13, 4000, 8 * 325 - 1});
    const auto south = fetchOnline(source, TileId{13, 4000, 8 * 325});
    QVERIFY(north && south);
    for (int i = 0; i < HeightTile::kSize; ++i)
        QVERIFY(std::abs(north->height(i, 64) - south->height(i, 0)) < 1e-3f);
}

void TestTerrainTiles::onlineZoomStopsAtTwelve()
{
    HeightTileServer server(plane);
    TerrainTileSource source;
    source.setSource(onlineSource(server));
    QVERIFY(waitForProbe(source));
    QCOMPARE(source.maxDataZoom(), 15); // What the view's deepest height tiles are.
    QVERIFY(server.requests.isEmpty()); // Without a model there is no base height to take.
    QVERIFY(fetchOnline(source, TilePyramid::tileAt(10.5, 50.5, 15)));
    QCOMPARE(server.zooms(), QList<int>{12});
    QVERIFY(fetchOnline(source, TilePyramid::tileAt(10.5, 50.5, 17)));
    QCOMPARE(server.zooms(), QList<int>{12});
    QVERIFY(fetchOnline(source, TilePyramid::tileAt(10.5, 50.5, 14)));
    QVERIFY(fetchOnline(source, TilePyramid::tileAt(10.5, 50.5, 2)));
    QCOMPARE(server.zooms(), (QList<int>{0, 11, 12}));
    // One of the service's tiles serves every height tile over it, and is fetched once.
    const qsizetype before = server.requests.size();
    const TileId inside{15, 8 * 2161 + 3, 8 * 1380 + 3};
    QVERIFY(fetchOnline(source, inside));
    QCOMPARE(server.requests.size(), before + 1);
    QVERIFY(fetchOnline(source, TileId{15, inside.x + 1, inside.y + 1}));
    QCOMPARE(server.requests.size(), before + 1);
}

void TestTerrainTiles::onlineBaseHeightComesBeforeTheTerrain()
{
    HeightTileServer server(plane);
    server.answer = HeightTileServer::Answer::Nothing;
    TerrainTileSource source;
    QSignalSpy base(&source, &TerrainTileSource::baseHeightChanged);
    source.setModelExtent(TileBounds{10.4, 50.4, 10.6, 50.6});
    source.setSource(onlineSource(server));
    QTRY_VERIFY_WITH_TIMEOUT(!server.requests.isEmpty(), 5000);
    QTest::qWait(200);
    QVERIFY(server.requests.size() <= 4);
    QVERIFY(!source.probe().ok); // The flat plane stays meanwhile.
    QCOMPARE(source.maxDataZoom(), -1);
    QVERIFY(!source.heightTile(TilePyramid::tileAt(10.5, 50.5, 12), true));
    server.release();
    QVERIFY(waitForProbe(source));
    QCOMPARE(base.count(), 1);
    const double low = source.baseHeight();
    QVERIFY2(low > plane(10.4, 50.4) && low < plane(10.4, 50.4) + 6.0,
             qPrintable(QStringLiteral("base height %1").arg(low)));
    // The base height follows the model's extent.
    source.setModelExtent(TileBounds{10.8, 50.8, 10.9, 50.9});
    QTRY_VERIFY_WITH_TIMEOUT(source.baseHeight() > plane(10.8, 50.8), 5000);
    QVERIFY(source.baseHeight() < plane(10.8, 50.8) + 6.0);
}

void TestTerrainTiles::onlineFailureIsTriedAgain()
{
    HeightTileServer server(plane);
    server.answer = HeightTileServer::Answer::Unavailable;
    TerrainTileSource source;
    source.setModelExtent(TileBounds{10.4, 50.4, 10.6, 50.6});
    source.setSource(onlineSource(server));
    QTRY_VERIFY_WITH_TIMEOUT(!server.requests.isEmpty(), 5000);
    QTest::qWait(1000);
    QVERIFY(!source.probe().ok);
    const qsizetype first = server.requests.size();
    QVERIFY(first <= 4); // It waits before asking again.
    server.answer = HeightTileServer::Answer::Tile;
    QTRY_VERIFY_WITH_TIMEOUT(source.probe().ok, 15000); // With no frame drawn meanwhile.
    QVERIFY(source.baseHeight() > plane(10.4, 50.4));
}

void TestTerrainTiles::onlineWithoutDataIsNoTerrain_data()
{
    QTest::addColumn<int>("answer");
    QTest::newRow("not found") << int(HeightTileServer::Answer::NotFound);
    QTest::newRow("not a tile") << int(HeightTileServer::Answer::Garbage);
}

void TestTerrainTiles::onlineWithoutDataIsNoTerrain()
{
    QFETCH(int, answer);
    HeightTileServer server(plane);
    server.answer = HeightTileServer::Answer(answer);
    TerrainTileSource source;
    QSignalSpy probed(&source, &TerrainTileSource::probed);
    source.setModelExtent(TileBounds{10.4, 50.4, 10.6, 50.6});
    source.setSource(onlineSource(server));
    QTRY_VERIFY_WITH_TIMEOUT(!probed.isEmpty(), 5000);
    QVERIFY(!source.probe().ok);
    QCOMPARE(source.maxDataZoom(), -1);
    // Asking again cannot help: it does not.
    const qsizetype asked = server.requests.size();
    QTest::qWait(kOnlineRetryMs + 1500);
    QCOMPARE(server.requests.size(), asked);
}

void TestTerrainTiles::anotherSourceDropsTheOnlineOne()
{
    HeightTileServer server(plane);
    server.answer = HeightTileServer::Answer::Nothing;
    TerrainTileSource source;
    source.setModelExtent(TileBounds{10.4, 50.4, 10.6, 50.6});
    source.setSource(onlineSource(server));
    QTRY_VERIFY_WITH_TIMEOUT(!server.requests.isEmpty(), 5000);
    // The server reads every request sent so far before the switch: on a busy machine the probe's
    // four tiles come in one by one, and one read after the switch looked asked after it.
    const auto *web = source.findChild<BasemapTileSource *>();
    QVERIFY(web);
    QTRY_COMPARE_WITH_TIMEOUT(server.requests.size(), qsizetype(web->counters().networkRequests),
                              5000);
    source.setSource(TerrainSource{}); // The Ground is something else now.
    server.release();
    const qsizetype asked = server.requests.size();
    QTest::qWait(500);
    QVERIFY(!source.probe().ok);
    QCOMPARE(source.baseHeight(), 0.0);
    QCOMPARE(source.cachedTiles(), 0);
    QTest::qWait(kOnlineRetryMs + 500);
    QCOMPARE(server.requests.size(), asked);
}

void TestTerrainTiles::gapsTakeTheOnlineHeights_data()
{
    QTest::addColumn<double>("lon");
    QTest::addColumn<double>("lat");
    QTest::newRow("over the raster's edge") << 11.0 << 50.5;
    QTest::newRow("over a hole in it") << 10.3 << 50.25;
}

/*! \brief The raster's own heights where it has them, the service's where it has none, and in
 *  between a slope over kApronCells instead of a cliff. */
void TestTerrainTiles::gapsTakeTheOnlineHeights()
{
    QFETCH(double, lon);
    QFETCH(double, lat);
    HeightTileServer server(raisedPlane);
    TerrainTileSource source;
    source.setSource(filledSource(server, true));
    QVERIFY(waitForProbe(source));
    QCOMPARE(source.maxDataZoom(), 15); // The raster's pixels are coarser than the service's.
    const TileId tile = TilePyramid::tileAt(lon, lat, 12);
    QVERIFY(settle(source, {tile}));
    const auto heights = source.heightTile(tile, false);
    QVERIFY(heights->anyValid);
    int own = 0, filled = 0, between = 0;
    double steepest = 0.0;
    for (int j = 0; j < HeightTile::kSize; ++j)
        for (int i = 0; i < HeightTile::kSize; ++i) {
            double atLon = 0.0, atLat = 0.0;
            vertexLonLat(tile, i, j, atLon, atLat);
            QCOMPARE(heights->weight(i, j), 1.0f); // Nothing feathers to the flat plane.
            const double above = double(heights->height(i, j)) - plane(atLon, atLat);
            QVERIFY2(above > -0.5 && above < kOffset + 0.5, qPrintable(QString::number(above)));
            own += std::abs(above) < 0.05;
            filled += std::abs(above - kOffset) < 0.05;
            between += above > 1.0 && above < kOffset - 1.0;
            if (i > 0)
                steepest = std::max(steepest, std::abs(double(heights->height(i, j) -
                                                              heights->height(i - 1, j))));
        }
    QVERIFY2(own > 300 && filled > 300 && between > 60,
             qPrintable(QStringLiteral("own %1, filled %2, between %3")
                            .arg(own)
                            .arg(filled)
                            .arg(between)));
    QVERIFY2(steepest < kOffset / TerrainTileSource::kApronCells + 2.5,
             qPrintable(QStringLiteral("a step of %1 m").arg(steepest)));
    QTRY_VERIFY(source.showsOnline() && !source.onlineUnavailable());
}

void TestTerrainTiles::filledTilesAgreeAlongTheirEdges()
{
    HeightTileServer server(raisedPlane);
    TerrainTileSource source;
    source.setSource(filledSource(server));
    QVERIFY(waitForProbe(source));
    // The raster's east edge, 11 E, runs through both; and the tiles on either side of it.
    const TileId north = TilePyramid::tileAt(11.0, 50.5, 13);
    const TileId south{north.z, north.x, north.y + 1};
    const TileId west{north.z, north.x - 1, north.y};
    const TileId east{north.z, north.x + 1, north.y};
    QVERIFY(settle(source, {north, south, west, east}));
    const auto at = [&](const TileId &tile) { return source.heightTile(tile, false); };
    for (int k = 0; k < HeightTile::kSize; ++k)
        for (int c = 0; c < HeightTile::kChannels; ++c) {
            const auto texel = [c](const HeightTile &t, int i, int j) {
                return t.texels[size_t((j * HeightTile::kSize + i) * HeightTile::kChannels + c)];
            };
            QVERIFY(std::abs(texel(*at(north), k, 64) - texel(*at(south), k, 0)) < 1e-3f);
            QVERIFY(std::abs(texel(*at(west), 64, k) - texel(*at(north), 0, k)) < 1e-3f);
            QVERIFY(std::abs(texel(*at(north), 64, k) - texel(*at(east), 0, k)) < 1e-3f);
        }
}

/*! \brief Without the tick nothing is asked for; with it, only for tiles that have a gap. */
void TestTerrainTiles::onlyGapsAreDownloaded()
{
    HeightTileServer server(raisedPlane);
    const TileId inside = TilePyramid::tileAt(10.5, 50.5, 12);
    const TileId edge = TilePyramid::tileAt(11.0, 50.5, 12);
    const TileId outside = TilePyramid::tileAt(12.0, 50.5, 12);
    {
        TerrainTileSource plain;
        TerrainSource s = filledSource(server);
        s.beyond.clear();
        plain.setSource(s);
        QVERIFY(waitForProbe(plain));
        QVERIFY(settle(plain, {inside, edge, outside}));
        QVERIFY(!plain.heightTile(outside, false)->anyValid);
        QVERIFY(!plain.showsOnline());
    }
    QVERIFY(server.requests.isEmpty());
    TerrainTileSource source;
    source.setSource(filledSource(server));
    QVERIFY(waitForProbe(source));
    QVERIFY(settle(source, {inside}));
    QTest::qWait(300);
    QVERIFY2(server.requests.isEmpty(), qPrintable(server.requests.join(u' ')));
    QVERIFY(!source.showsOnline()); // Nothing of it is there to credit.
    QVERIFY(settle(source, {inside, edge, outside}));
    QVERIFY(!server.requests.isEmpty());
    QVERIFY(source.heightTile(outside, false)->anyValid);
}

void TestTerrainTiles::theRasterNeverWaits_data()
{
    QTest::addColumn<int>("answer");
    QTest::newRow("a service that hangs") << int(HeightTileServer::Answer::Nothing);
    QTest::newRow("a service that is down") << int(HeightTileServer::Answer::Unavailable);
}

/*! \brief The raster's terrain is there at once, as it is without online terrain; the gaps are
 *  filled when the service answers, by itself. */
void TestTerrainTiles::theRasterNeverWaits()
{
    QFETCH(int, answer);
    HeightTileServer server(raisedPlane);
    server.answer = HeightTileServer::Answer(answer);
    TerrainTileSource source;
    source.setSource(filledSource(server));
    QVERIFY(waitForProbe(source));
    TerrainTileSource plain;
    TerrainSource s = filledSource(server);
    s.beyond.clear();
    plain.setSource(s);
    QVERIFY(waitForProbe(plain));
    const TileId edge = TilePyramid::tileAt(11.0, 50.5, 12);
    const TileId outside = TilePyramid::tileAt(12.0, 50.5, 12);
    for (const TileId &tile : {edge, outside}) {
        const auto now = fetch(source, tile);
        const auto without = fetch(plain, tile);
        QVERIFY(now && without);
        QVERIFY(now->waiting && !without->waiting);
        QCOMPARE(now->texels, without->texels);
    }
    QVERIFY(!source.showsOnline());
    const bool down = answer == int(HeightTileServer::Answer::Unavailable);
    if (down) {
        // Told once it is known, then tried again: the frames come from tileReady().
        QSignalSpy told(&source, &TerrainTileSource::probed);
        source.heightTile(edge, true);
        source.endFrame();
        QVERIFY(told.wait(kOnlineRetryMs + 3000));
        QVERIFY(source.onlineUnavailable());
    } else {
        QVERIFY(!source.onlineUnavailable()); // Still loading.
    }
    connect(&source, &TerrainTileSource::tileReady, &source, [&] {
        source.heightTile(edge, true);
        source.endFrame();
    });
    server.release();
    source.heightTile(edge, true);
    source.endFrame();
    const auto whole = [&] {
        const auto heights = source.heightTile(edge, false);
        return heights && !heights->waiting;
    };
    QTRY_VERIFY_WITH_TIMEOUT(whole(), 4 * kOnlineRetryMs);
    QTRY_VERIFY(source.showsOnline() && !source.onlineUnavailable());
    QCOMPARE(source.heightTile(edge, false)->weight(64, 32), 1.0f);
}

/*! \brief A gap left waiting at a zoom the view passed through must not lie under the network: the
 *  deepest tile there decides the ground's height. */
void TestTerrainTiles::whatWaitsLeavesWithTheView()
{
    HeightTileServer server(raisedPlane);
    server.answer = HeightTileServer::Answer::Nothing;
    TerrainTileSource source;
    source.setModelExtent(TileBounds{10.9, 50.4, 11.1, 50.6});
    source.setSource(filledSource(server));
    QVERIFY(waitForProbe(source));
    const TileId deep = TilePyramid::tileAt(11.05, 50.5, 14);
    const TileId shallow = TilePyramid::tileAt(11.05, 50.5, 11);
    const TileId inside = TilePyramid::tileAt(10.95, 50.5, 14);
    QVERIFY(fetch(source, inside));
    QVERIFY(fetch(source, deep)->waiting);
    const quint64 before = source.modelRevision();
    server.release();
    QVERIFY(settle(source, {shallow})); // The view has moved out.
    QVERIFY(!source.heightTile(deep, false));
    QVERIFY(source.heightTile(inside, false)); // What is whole stays.
    QVERIFY(source.modelRevision() > before);
}

void TestTerrainTiles::aModelBeyondTheRasterHasABaseHeight()
{
    HeightTileServer server(raisedPlane);
    TerrainTileSource source;
    source.setModelExtent(TileBounds{12.4, 50.4, 12.6, 50.6}); // The raster ends at 11 E.
    source.setSource(filledSource(server));
    QVERIFY(waitForProbe(source));
    const double low = raisedPlane(12.4, 50.4);
    QTRY_VERIFY_WITH_TIMEOUT(source.baseHeight() > low, 10000);
    QVERIFY(source.baseHeight() < low + 6.0);
    QVERIFY(source.probe().ok && source.probe().bounds.east < 11.01); // Still the raster's.
}

/*! \brief The renderer replaces a tile that waited once it is whole, without a new source. */
void TestTerrainTiles::aFilledTileIsDrawnInPlace()
{
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    const Scene scene = sceneOver(m_globe.get());
    QVERIFY(scene.mark.z >= 0);
    MarkedTiles imagery(TilePyramid::kMaxZoom);
    imagery.mark(scene.mark, QColor(255, 0, 0));
    const GlobeRenderer::FrameInput input = inputFor(*scene.camera);
    FixedHeights heights(scene.mark.z);
    heights.gap(scene.mark);
    GlobeRenderer renderer;
    renderer.setImageProvider(&imagery);
    renderer.setHeightProvider(&heights);
    int flatTop = -1;
    const QImage image = drawOffscreen(*m_device.rhi, renderer, input, [&](const QImage &now) {
        const int top = topRedRow(now);
        if (flatTop > 0) // Until it stands there and nothing is uploaded again.
            return top > flatTop - 20 || renderer.stats().uploads > 0;
        flatTop = top;
        if (flatTop > 0)
            heights.plateau(scene.mark, 3000.0f);
        return true;
    });
    image.save(outputDir() + QStringLiteral("/gap_filled.png"));
    QVERIFY(flatTop > 0);
    QVERIFY2(topRedRow(image) < flatTop - 20,
             qPrintable(QStringLiteral("top row %1, was %2").arg(topRedRow(image)).arg(flatTop)));
    QCOMPARE(renderer.stats().uploads, 0);
}

QTEST_MAIN(TestTerrainTiles)
#include "test_terrain_tiles.moc"
