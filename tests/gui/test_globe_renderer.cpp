/**
 * @file      test_globe_renderer.cpp
 * @brief     3D globe viewer P2.3: the globe renderer, drawn offscreen through QRhi.
 * @details   P2 sub-plan section 4, test_globe_renderer:
 *            - the tile shader's float placement (globetilegeometry.h) against the closed-form
 *              position in double, at every zoom level;
 *            - a marked test tile's color lands where the camera projects its corners, within 1 px,
 *              in plan view and tilted;
 *            - the sky's colors per design spec section 12, from orbit, near the ground and in the
 *              flat frame;
 *            - reversed depth: from orbit the near side hides the far side;
 *            - the bundled world tiles load;
 *            - P4.7 (R23): without the world basemap the globe and the flat frame show the
 *              surface color.
 *            Rendering needs a device with texture arrays (Metal on macOS); without one those cases
 *            skip. Images and a report go to SCENE_TEST_OUTPUT/renderer.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/spatialreferencesystem.h"
#include "scene/basemaptilesource.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/globetilegeometry.h"
#include "scene/scenecameramodel.h"
#include "scene/tilepyramid.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOffscreenSurface>
#include <QTest>

#include <rhi/qrhi.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

namespace
{

QString outputDir()
{
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/renderer");
    QDir().mkpath(dir);
    return dir;
}

void writeReport(const QString &name, const QJsonObject &body)
{
    QFile file(outputDir() + QLatin1Char('/') + name + QStringLiteral(".json"));
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        file.write(QJsonDocument(body).toJson());
}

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
        return m_withheld ? nullptr : m_marked.value(tile, m_clear);
    }
    int maxDataZoom() const override { return m_maxZoom; }
    quint64 revision() const override { return m_revision; }
    /*! \brief A new revision, as a drawn layer's next step gives BasemapTileSource. */
    void setRevision(quint64 revision) { m_revision = revision; }
    /*! \brief No image is ready (the new revision's are still being composed). */
    void withhold(bool on) { m_withheld = on; }

private:
    int m_maxZoom;
    quint64 m_revision = 1;
    bool m_withheld = false;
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

/*!
 * \brief Draws \p rounds rounds of frames on one target, calling \p before(round) first; each
 *        round draws until the renderer has no uploads pending. Returns each round's last image.
 */
std::vector<QImage> drawRounds(QRhi &rhi, GlobeRenderer &renderer,
                               const GlobeRenderer::FrameInput &input, int rounds,
                               const std::function<void(int)> &before)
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

    std::vector<QImage> images;
    for (int round = 0; round < rounds; ++round) {
        if (before)
            before(round);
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
            image = QImage(reinterpret_cast<const uchar *>(readback.data.constData()),
                           readback.pixelSize.width(), readback.pixelSize.height(),
                           QImage::Format_RGBA8888)
                        .copy();
            if (rhi.isYUpInFramebuffer())
                image = image.flipped(Qt::Vertical);
            if (!renderer.stats().pending)
                break;
        }
        images.push_back(image);
    }
    // The renderer is done with the target: release its pipelines against this descriptor.
    renderer.release();
    return images;
}

/*! \brief Draws frames until the renderer has no uploads pending; returns the last image. */
QImage drawOffscreen(QRhi &rhi, GlobeRenderer &renderer, const GlobeRenderer::FrameInput &input)
{
    const std::vector<QImage> images = drawRounds(rhi, renderer, input, 1, {});
    return images.empty() ? QImage() : images.front();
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

bool isMarked(QRgb pixel)
{
    return qRed(pixel) > 200 && qGreen(pixel) < 60 && qBlue(pixel) < 60;
}

int colorDistance(QRgb a, const QColor &b)
{
    return std::max({std::abs(qRed(a) - b.red()), std::abs(qGreen(a) - b.green()),
                     std::abs(qBlue(a) - b.blue())});
}

QJsonArray rgb(QRgb p)
{
    return QJsonArray{qRed(p), qGreen(p), qBlue(p)};
}

} // namespace

class TestGlobeRenderer : public QObject
{
    Q_OBJECT

    std::unique_ptr<SpatialReferenceSystem> m_utm;
    std::unique_ptr<GeoFrame> m_globe;
    std::unique_ptr<GeoFrame> m_flat;
    Device m_device;

    std::unique_ptr<SceneCameraModel> camera(Mode mode, double lon, double lat, double range,
                                             double heading, double tilt, QSize size = {640, 480})
    {
        auto c = std::make_unique<SceneCameraModel>();
        c->setFrame(m_globe.get());
        c->setViewportSize(size);
        c->setMode(mode);
        c->lookAt(GeoFrame::ecefFromGeodetic(lon, lat), range, heading, tilt);
        return c;
    }

private slots:
    void initTestCase();
    void floatPlacementMatchesDouble();
    void markedTileLandsAtItsPixels_data();
    void markedTileLandsAtItsPixels();
    void skyFromOrbit();
    void skyNearTheGround();
    void flatFrameGroundAndSky();
    void nearSideHidesFarSide();
    void bundledWorldLoads();
    void theSurfaceColorShowsWithoutTheWorld();
    void thePlaneStandsAtTheBaseHeight();
    void aNewRevisionKeepsTheDrawnImages();
};

void TestGlobeRenderer::initTestCase()
{
    m_utm = std::make_unique<SpatialReferenceSystem>(QStringLiteral("EPSG"), 25832);
    m_globe = std::make_unique<GeoFrame>(m_utm.get());
    m_flat = std::make_unique<GeoFrame>();
    QVERIFY(m_globe->isGlobe());
    m_device = openDevice();
}

void TestGlobeRenderer::floatPlacementMatchesDouble()
{
    // The sub-plan's float vertex budget (test_scene_geoframe, G0a); the height term, a float normal
    // times the height, alone reaches 0.1 mm at 1.5 km.
    constexpr double kFloatBudget = 1.1e-3;
    // Tiles from z0 to z22 at the equator, Bellinge, Lake Powell and the polar edge rows.
    const double places[][2] = {
        {0.0, 0.0}, {10.43, 55.36}, {-111.484, 36.9375}, {150.0, 85.0}, {-30.0, -85.0}};
    QJsonArray rows;
    double worstRelative = 0.0;
    double worstExcess = 0.0; // error over its allowance; 1 = at the allowance
    for (int z = 0; z <= TilePyramid::kMaxZoom; ++z) {
        double worstMeters = 0.0;
        double worstShare = 0.0;
        double edge = 0.0;
        for (const auto &place : places) {
            const TileId tile = TilePyramid::tileAt(place[0], place[1], z);
            const TileShape shape = tileShape(tile);
            const Mat4d frame = shape.frame();
            const TileBounds b = TilePyramid::bounds(tile);
            edge = std::max(edge, shape.edgeMeters);
            for (int i = 0; i <= 8; ++i)
                for (int j = 0; j <= 8; ++j)
                    for (const double height : {0.0, 1500.0}) {
                        const double u = i / 8.0;
                        const double v = j / 8.0;
                        std::array<float, 3> normal{};
                        const auto p =
                            tileVertex<float>(shape, float(u), float(v), float(height), normal);
                        double w = 1.0;
                        const Vec3d drawn = frame.map(Vec3d{p[0], p[1], p[2]}, w);
                        const double y0 = std::asinh(std::tan(b.north * kDegree));
                        const double y1 = std::asinh(std::tan(b.south * kDegree));
                        const double lat = std::atan(std::sinh(y0 + (y1 - y0) * v)) / kDegree;
                        const double lon = b.west + (b.east - b.west) * u;
                        const Vec3d exact = GeoFrame::ecefFromGeodetic(lon, lat, height);
                        const double error = (drawn - exact).length();
                        worstMeters = std::max(worstMeters, error);
                        worstShare = std::max(worstShare, error / shape.edgeMeters);
                        worstExcess = std::max(
                            worstExcess, error / std::max(kFloatBudget, 1.0e-5 * shape.edgeMeters));
                    }
        }
        worstRelative = std::max(worstRelative, worstShare);
        rows.append(QJsonObject{{QStringLiteral("z"), z},
                                {QStringLiteral("edgeMeters"), edge},
                                {QStringLiteral("worstErrorMeters"), worstMeters},
                                {QStringLiteral("worstErrorOverEdge"), worstShare}});
    }
    writeReport(
        QStringLiteral("float-placement"),
        QJsonObject{{QStringLiteral("rows"), rows},
                    {QStringLiteral("worstErrorOverEdge"), worstRelative},
                    {QStringLiteral("worstErrorOverAllowance"), worstExcess},
                    {QStringLiteral("criterion"),
                     QStringLiteral("error <= max(1.1 mm, 1e-5 x tile edge): the sub-plan's float "
                                    "vertex budget (G0a), or 0.003 px at the 320 px cap")}});
    QVERIFY2(worstExcess <= 1.0, qPrintable(QString::number(worstExcess)));
}

void TestGlobeRenderer::markedTileLandsAtItsPixels_data()
{
    QTest::addColumn<int>("mode");
    QTest::addColumn<double>("heading");
    QTest::addColumn<double>("tilt");
    QTest::addColumn<double>("range");
    QTest::newRow("plan") << int(Mode::Plan) << 0.0 << 0.0 << 120000.0;
    QTest::newRow("perspective-tilted") << int(Mode::Perspective) << 30.0 << 55.0 << 120000.0;
    QTest::newRow("ortho-tilted") << int(Mode::Ortho) << -40.0 << 45.0 << 120000.0;
    QTest::newRow("site-scale") << int(Mode::Perspective) << 10.0 << 30.0 << 400.0;
}

void TestGlobeRenderer::markedTileLandsAtItsPixels()
{
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    QFETCH(int, mode);
    QFETCH(double, heading);
    QFETCH(double, tilt);
    QFETCH(double, range);
    // The tile the view draws under its target (Denver) marked red; everything else transparent.
    auto cam = camera(Mode(mode), -105.0, 39.74, range, heading, tilt);
    const CameraView view = cam->view();
    const TilePyramid::Selection selection = TilePyramid::select(
        view, GlobeRenderer::kMaxTileEdgePixels, TilePyramid::kMaxZoom, GlobeRenderer::kMaxTiles);
    TileId mark{-1, 0, 0};
    for (const TileId &t : selection.tiles) {
        const TileBounds tb = TilePyramid::bounds(t);
        if (-105.0 >= tb.west && -105.0 < tb.east && 39.74 >= tb.south && 39.74 < tb.north)
            mark = t;
    }
    QVERIFY(mark.z >= 0);
    const TileBounds b = TilePyramid::bounds(mark);
    const double centerLon = 0.5 * (b.west + b.east);
    const double centerLat = std::atan(std::sinh(0.5 * (std::asinh(std::tan(b.north * kDegree)) +
                                                        std::asinh(std::tan(b.south * kDegree))))) /
                             kDegree;
    MarkedTiles provider(TilePyramid::kMaxZoom);
    provider.mark(mark, QColor(255, 0, 0));
    GlobeRenderer renderer;
    renderer.setImageProvider(&provider);
    const GlobeRenderer::FrameInput input = inputFor(*cam);
    const QImage image = drawOffscreen(*m_device.rhi, renderer, input);
    QVERIFY(!image.isNull());
    const QString tag = QString::fromLatin1(QTest::currentDataTag());
    image.save(outputDir() + QStringLiteral("/marked-") + tag + QStringLiteral(".png"));

    // Along each edge of the tile, 1.5 px inside is red and 1.5 px outside is not.
    const double lons[2] = {b.west, b.east};
    const double lats[2] = {b.south, b.north};
    int checked = 0;
    int failed = 0;
    QJsonArray failures;
    const auto probe = [&](double lonA, double latA, double lonB, double latB, double t) {
        const double lon = lonA + (lonB - lonA) * t;
        // Along a parallel or a meridian; latitude in Mercator steps along meridians.
        const double yA = std::asinh(std::tan(latA * kDegree));
        const double yB = std::asinh(std::tan(latB * kDegree));
        const double lat = std::atan(std::sinh(yA + (yB - yA) * t)) / kDegree;
        const auto at = view.pixelAt(GeoFrame::ecefFromGeodetic(lon, lat));
        const auto toCenter = view.pixelAt(GeoFrame::ecefFromGeodetic(centerLon, centerLat));
        if (!at || !toCenter)
            return;
        const QPointF inward = *toCenter - *at;
        const double length = std::hypot(inward.x(), inward.y());
        if (length < 4.0)
            return;
        const QPointF unit = inward / length;
        const QPointF inside = *at + unit * 1.5;
        const QPointF outside = *at - unit * 1.5;
        const QRect bounds(QPoint(2, 2), image.size() - QSize(4, 4));
        if (!bounds.contains(inside.toPoint()) || !bounds.contains(outside.toPoint()))
            return;
        ++checked;
        const bool in =
            isMarked(image.pixel(int(std::floor(inside.x())), int(std::floor(inside.y()))));
        const bool out =
            isMarked(image.pixel(int(std::floor(outside.x())), int(std::floor(outside.y()))));
        if (!in || out) {
            ++failed;
            failures.append(QJsonObject{{QStringLiteral("x"), at->x()},
                                        {QStringLiteral("y"), at->y()},
                                        {QStringLiteral("insideRed"), in},
                                        {QStringLiteral("outsideRed"), out}});
        }
    };
    for (int k = 1; k < 20; ++k) {
        const double t = k / 20.0;
        probe(lons[0], lats[0], lons[1], lats[0], t); // south edge
        probe(lons[0], lats[1], lons[1], lats[1], t); // north edge
        probe(lons[0], lats[0], lons[0], lats[1], t); // west edge
        probe(lons[1], lats[0], lons[1], lats[1], t); // east edge
    }
    writeReport(
        QStringLiteral("marked-") + tag,
        QJsonObject{{QStringLiteral("tile"),
                     QStringLiteral("%1/%2/%3").arg(mark.z).arg(mark.x).arg(mark.y)},
                    {QStringLiteral("backend"), QString::fromLatin1(m_device.rhi->backendName())},
                    {QStringLiteral("edgeProbes"), checked},
                    {QStringLiteral("failed"), failed},
                    {QStringLiteral("failures"), failures},
                    {QStringLiteral("tilesSelected"), renderer.stats().tilesSelected},
                    {QStringLiteral("selectionSize"), int(selection.tiles.size())}});
    QVERIFY2(checked >= 20, qPrintable(QString::number(checked)));
    QCOMPARE(failed, 0);
}

void TestGlobeRenderer::skyFromOrbit()
{
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    // Over the Pacific with no imagery, between graticule lines: the disc is ocean; outside it,
    // space and the rim. The eye is 14,200 km up, as in viewport_orbit_dark.png.
    auto cam = camera(Mode::Perspective, -135.0, 15.0, 14200.0e3, 0.0, 0.0, {800, 600});
    GlobeRenderer renderer;
    const QImage image = drawOffscreen(*m_device.rhi, renderer, inputFor(*cam));
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/sky-orbit.png"));

    const CameraView view = cam->view();
    const QPointF center = *view.pixelAt(GeoFrame::ecefFromGeodetic(-135.0, 15.0));
    // The disc's screen radius: the limb seen from the eye.
    const double d = view.eye.length();
    const double limbAngle = std::asin(GeoFrame::kSemiMajor / d);
    const double radius = std::tan(limbAngle) * view.pixelsPerUnitAt(1.0);
    QVERIFY(center.x() + radius * 1.2 < image.width());

    const QRgb oceanCenter = image.pixel(center.toPoint());
    // The mock's ocean gradient at the normal (0, 0): d = |(0.24, -0.36)| / 1.6 = 0.27.
    const double t = std::hypot(0.24, 0.36) / 1.6 / 0.6;
    const QColor expectedOcean(int(std::lround(0x17 + (0x0e - 0x17) * t)),
                               int(std::lround(0x45 + (0x2c - 0x45) * t)),
                               int(std::lround(0x6e + (0x4a - 0x6e) * t)));
    const QRgb rim = image.pixel((center + QPointF(radius * 1.02, 0.0)).toPoint());
    const QRgb beyondRim = image.pixel((center + QPointF(radius * 1.2, 0.0)).toPoint());
    // Space at a corner: the radial gradient's far stop, as the mock's #040a12 to #0b1a2a.
    int spaceWorst = 0;
    for (const QPoint p :
         {QPoint(3, 3), QPoint(image.width() - 4, 3), QPoint(3, image.height() - 4)})
        spaceWorst = std::max(spaceWorst, colorDistance(image.pixel(p), QColor(0x04, 0x0b, 0x13)));
    writeReport(QStringLiteral("sky-orbit"),
                QJsonObject{{QStringLiteral("oceanCenter"), rgb(oceanCenter)},
                            {QStringLiteral("oceanExpected"), rgb(expectedOcean.rgb())},
                            {QStringLiteral("rimAt1.02"), rgb(rim)},
                            {QStringLiteral("beyondRimAt1.2"), rgb(beyondRim)},
                            {QStringLiteral("spaceCornerWorst"), spaceWorst},
                            {QStringLiteral("discRadiusPx"), radius}});
    QVERIFY2(colorDistance(oceanCenter, expectedOcean) <= 6, "ocean shading at the disc center");
    QVERIFY2(qBlue(rim) > qRed(rim) + 50 && qBlue(rim) > 100,
             "atmosphere rim just outside the limb");
    QVERIFY2(qBlue(beyondRim) < 60, "no rim beyond 1.105 radii");
    QVERIFY2(spaceWorst <= 8, "space gradient at the corners");
}

void TestGlobeRenderer::skyNearTheGround()
{
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    // 1.2 km from the target, tilted 80 degrees: the horizon is on screen.
    auto cam = camera(Mode::Perspective, -105.0, 39.74, 1200.0, 0.0, 80.0, {640, 480});
    GlobeRenderer renderer;
    const QImage image = drawOffscreen(*m_device.rhi, renderer, inputFor(*cam));
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/sky-ground.png"));
    const QRgb top = image.pixel(image.width() / 2, 0);
    // The horizon row: the first row from the top whose color is the ground's (not the sky's).
    writeReport(QStringLiteral("sky-ground"),
                QJsonObject{{QStringLiteral("topCenter"), rgb(top)},
                            {QStringLiteral("expectedTop"), rgb(QColor(0x07, 0x13, 0x20).rgb())}});
    QVERIFY2(colorDistance(top, QColor(0x07, 0x13, 0x20)) <= 4, "sky top color");
}

void TestGlobeRenderer::flatFrameGroundAndSky()
{
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    SceneCameraModel cam;
    cam.setFrame(m_flat.get());
    cam.setViewportSize({640, 480});
    cam.setMode(Mode::Perspective);
    cam.lookAt(Vec3d{500.0, 300.0, 0.0}, 400.0, 20.0, 82.0);
    GlobeRenderer renderer;
    GlobeRenderer::FrameInput input = inputFor(cam);
    input.gridStep = 50.0;
    const QImage image = drawOffscreen(*m_device.rhi, renderer, input);
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/flat-perspective.png"));
    const QRgb top = image.pixel(image.width() / 2, 0);
    const QRgb nearGround = image.pixel(image.width() / 2, image.height() - 3);
    writeReport(
        QStringLiteral("flat-perspective"),
        QJsonObject{{QStringLiteral("topCenter"), rgb(top)},
                    {QStringLiteral("groundBottom"), rgb(nearGround)},
                    {QStringLiteral("expectedGround"), rgb(QColor(0x22, 0x3f, 0x58).rgb())}});
    QVERIFY2(colorDistance(top, QColor(0x07, 0x13, 0x20)) <= 4, "sky top color");
    // The ground's own color, at most a grid line's 22 % toward #9cc8ee.
    QVERIFY2(colorDistance(nearGround, QColor(0x22, 0x3f, 0x58)) <= 40, "flat ground color");
}

void TestGlobeRenderer::nearSideHidesFarSide()
{
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    // From orbit over (-150, 0): the tile under the eye marked green, its antipode red. Reversed
    // depth must keep the red tile hidden behind the Earth.
    MarkedTiles provider(2);
    const TileId near = TilePyramid::tileAt(-150.0, 0.0, 2);
    const TileId far = TilePyramid::tileAt(30.0, 0.0, 2);
    provider.mark(near, QColor(0, 255, 0));
    provider.mark(far, QColor(255, 0, 0));
    auto cam = camera(Mode::Perspective, -150.0, 0.0, 14200.0e3, 0.0, 0.0, {800, 600});
    GlobeRenderer renderer;
    renderer.setImageProvider(&provider);
    const QImage image = drawOffscreen(*m_device.rhi, renderer, inputFor(*cam));
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/depth-orbit.png"));
    int green = 0;
    int red = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x) {
            const QRgb p = image.pixel(x, y);
            if (qGreen(p) > 150 && qRed(p) < 80)
                ++green;
            if (qRed(p) > 150 && qGreen(p) < 80)
                ++red;
        }
    writeReport(QStringLiteral("depth-orbit"), QJsonObject{{QStringLiteral("nearPixels"), green},
                                                           {QStringLiteral("farPixels"), red}});
    QVERIFY(green > 1000);
    QCOMPARE(red, 0);
}

void TestGlobeRenderer::bundledWorldLoads()
{
    int loaded = 0;
    for (int z = 0; z <= BasemapTileSource::kBundledMaxZoom; ++z)
        for (int x = 0; x < (1 << z); ++x)
            for (int y = 0; y < (1 << z); ++y) {
                const QImage image = BasemapTileSource::bundledImage(TileId{z, x, y});
                if (!image.isNull() && image.size() == QSize(256, 256) && image.hasAlphaChannel())
                    ++loaded;
            }
    QCOMPARE(loaded, 85);
    // Denver is land on its z3 tile; the middle of the Pacific is clear water.
    const QImage denver = BasemapTileSource::bundledImage(TilePyramid::tileAt(-105.0, 39.74, 3));
    const TileBounds b = TilePyramid::bounds(TilePyramid::tileAt(-105.0, 39.74, 3));
    const int px = int((-105.0 - b.west) / (b.east - b.west) * 256);
    const double yN = std::asinh(std::tan(b.north * kDegree));
    const double yS = std::asinh(std::tan(b.south * kDegree));
    const int py = int((yN - std::asinh(std::tan(39.74 * kDegree))) / (yN - yS) * 256);
    QCOMPARE(qAlpha(denver.pixel(px, py)), 255);
    const QImage pacific = BasemapTileSource::bundledImage(TilePyramid::tileAt(-150.0, 0.0, 3));
    QCOMPARE(qAlpha(pacific.pixel(128, 128)), 0);
}

void TestGlobeRenderer::theSurfaceColorShowsWithoutTheWorld()
{
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    // R23 (owner, 2026-12-08): with no imagery, the world basemap off shows the surface color, on
    // the globe (plan view near the ground, over the ocean shading's place) and in the flat frame;
    // on, the ocean shading as before.
    const QColor surface(250, 240, 230);
    auto cam = camera(Mode::Plan, 10.3, 55.3, 600.0, 0.0, 0.0, {320, 240});
    GlobeRenderer renderer;
    GlobeRenderer::FrameInput input = inputFor(*cam);
    input.worldBasemap = false;
    input.surfaceColor = surface;
    const QImage plain = drawOffscreen(*m_device.rhi, renderer, input);
    QVERIFY(!plain.isNull());
    plain.save(outputDir() + QStringLiteral("/surface-globe.png"));
    const QPoint center(plain.width() / 2, plain.height() / 2);
    QVERIFY2(colorDistance(plain.pixel(center), surface) <= 3,
             qPrintable(QColor(plain.pixel(center)).name()));
    input.worldBasemap = true;
    GlobeRenderer world;
    const QImage ocean = drawOffscreen(*m_device.rhi, world, input);
    QVERIFY(!ocean.isNull());
    QVERIFY2(colorDistance(ocean.pixel(center), surface) > 100,
             qPrintable(QColor(ocean.pixel(center)).name()));

    SceneCameraModel flat;
    flat.setFrame(m_flat.get());
    flat.setViewportSize({320, 240});
    flat.setMode(Mode::Plan);
    flat.lookAt(Vec3d{500.0, 300.0, 0.0}, 400.0, 0.0, 0.0);
    GlobeRenderer::FrameInput flatInput = inputFor(flat);
    flatInput.worldBasemap = false;
    flatInput.surfaceColor = surface;
    GlobeRenderer flatRenderer;
    const QImage ground = drawOffscreen(*m_device.rhi, flatRenderer, flatInput);
    QVERIFY(!ground.isNull());
    ground.save(outputDir() + QStringLiteral("/surface-flat.png"));
    QVERIFY2(colorDistance(ground.pixel(center), surface) <= 3,
             qPrintable(QColor(ground.pixel(center)).name()));
}

void TestGlobeRenderer::thePlaneStandsAtTheBaseHeight()
{
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    // Datum (owner 2026-12-09): where no height tile is drawn the surface is the plane at the base
    // height, relief(mix(base, h, w)), not the ellipsoid. From orbit with the base 600 km up the
    // disc is 10 % wider: a point at 1.05 of the ellipsoid's screen radius lies on it, while with
    // the base at 0 it lies beyond the limb.
    const QColor surface(230, 40, 40);
    auto cam = camera(Mode::Perspective, -135.0, 15.0, 14200.0e3, 0.0, 0.0, {800, 600});
    GlobeRenderer::FrameInput input = inputFor(*cam);
    input.worldBasemap = false;
    input.surfaceColor = surface;
    input.hillshade = false;
    const CameraView view = cam->view();
    const QPointF center = *view.pixelAt(GeoFrame::ecefFromGeodetic(-135.0, 15.0));
    const double limbAngle = std::asin(GeoFrame::kSemiMajor / view.eye.length());
    const double radius = std::tan(limbAngle) * view.pixelsPerUnitAt(1.0);
    const QPoint probe = (center + QPointF(radius * 1.05, 0.0)).toPoint();
    QVERIFY(probe.x() < 800);

    GlobeRenderer onTheEllipsoid;
    const QImage low = drawOffscreen(*m_device.rhi, onTheEllipsoid, input);
    QVERIFY(!low.isNull());
    low.save(outputDir() + QStringLiteral("/base-0.png"));
    input.baseHeight = 600.0e3;
    GlobeRenderer raised;
    const QImage high = drawOffscreen(*m_device.rhi, raised, input);
    QVERIFY(!high.isNull());
    high.save(outputDir() + QStringLiteral("/base-600km.png"));
    writeReport(
        QStringLiteral("base-height"),
        QJsonObject{{QStringLiteral("discRadiusPx"), radius},
                    {QStringLiteral("probeAtBase0"), rgb(low.pixel(probe))},
                    {QStringLiteral("probeAtBase600km"), rgb(high.pixel(probe))},
                    {QStringLiteral("centerAtBase600km"), rgb(high.pixel(center.toPoint()))}});
    QVERIFY2(colorDistance(high.pixel(center.toPoint()), surface) <= 6, "the disc's center");
    QVERIFY2(colorDistance(low.pixel(probe), surface) > 100, "the probe is beyond the limb at 0");
    QVERIFY2(colorDistance(high.pixel(probe), surface) <= 6,
             qPrintable(QStringLiteral("the plane 600 km up does not reach the probe: %1")
                            .arg(QColor(high.pixel(probe)).name())));
}

void TestGlobeRenderer::aNewRevisionKeepsTheDrawnImages()
{
    // Owner 2026-12-09, "the ground blinks each step": a drawn imagery layer's next step is a new
    // provider revision. The tiles keep drawing their images until the new ones are ready, never
    // the bare surface in between, and the new ones then replace them.
    if (!m_device.rhi)
        QSKIP("No device with texture arrays.");
    auto cam = camera(Mode::Plan, -105.0, 39.74, 120000.0, 0.0, 0.0);
    const TilePyramid::Selection selection =
        TilePyramid::select(cam->view(), GlobeRenderer::kMaxTileEdgePixels, TilePyramid::kMaxZoom,
                            GlobeRenderer::kMaxTiles);
    MarkedTiles provider(TilePyramid::kMaxZoom);
    for (const TileId &t : selection.tiles)
        provider.mark(t, QColor(255, 0, 0));
    GlobeRenderer renderer;
    renderer.setImageProvider(&provider);
    int idleUploads = -1;
    const std::vector<QImage> images =
        drawRounds(*m_device.rhi, renderer, inputFor(*cam), 4, [&](int round) {
            if (round == 2) { // after a round with nothing new: its last frame uploaded nothing
                idleUploads = renderer.stats().uploads;
                provider.setRevision(2); // the next step: nothing composed yet
                provider.withhold(true);
            } else if (round == 3) { // composed
                for (const TileId &t : selection.tiles)
                    provider.mark(t, QColor(0, 0, 255));
                provider.withhold(false);
            }
        });
    QCOMPARE(int(images.size()), 4);
    for (int i = 0; i < 4; ++i)
        images[size_t(i)].save(outputDir() + QStringLiteral("/revision-round-%1.png").arg(i));
    const QPoint center(320, 240);
    QVERIFY2(isMarked(images[0].pixel(center)), "the first image is not drawn");
    QCOMPARE(idleUploads, 0);
    QVERIFY2(isMarked(images[2].pixel(center)),
             qPrintable(QStringLiteral("while the new revision composes the ground shows %1")
                            .arg(QColor(images[2].pixel(center)).name())));
    QVERIFY2(colorDistance(images[3].pixel(center), QColor(0, 0, 255)) <= 30,
             qPrintable(QStringLiteral("the new image never replaced the old: %1")
                            .arg(QColor(images[3].pixel(center)).name())));
}

QTEST_MAIN(TestGlobeRenderer)
#include "test_globe_renderer.moc"
