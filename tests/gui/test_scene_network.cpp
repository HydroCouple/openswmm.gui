/**
 * @file      test_scene_network.cpp
 * @brief     3D globe viewer P4a: the model's network drawn on the globe (display only).
 * @details   P4a sub-plan, tests 1 to 6, on tests/gui/data/scene_network.inp (EPSG:3857 near
 *            Bellinge: J1, J2, SU1, O1; C1 bent, C2, C3; subcatchment S1):
 *            1. one marker per shown node, within the float budget of GeoFrame::canvasToWorld;
 *            2. a link's pieces chain from its from-node through its vertices to its to-node,
 *               none longer than kMaxSegmentMeters; a subcatchment's outline closes;
 *            3. showNodes off draws no markers; a hidden layer draws nothing;
 *            4. the selection flags follow SWMMModelLayer::setSelectedElementNames;
 *            5. a node's fill is its kind's symbol color;
 *            6. offscreen, the pixel at J1 is the junction's fill with the pass, not without it,
 *               and the selection brush when J1 is selected.
 *            Rendering needs a device with texture arrays (Metal on macOS); without one case 6
 *            skips. Images go to SCENE_TEST_OUTPUT/network.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "core/preferencesmanager.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "project/openswmmvisworkspace.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/heightfield.h"
#include "scene/networkpass.h"
#include "scene/networksnapshot.h"
#include "scene/scenecameramodel.h"
#include "swmmvisprojectwindow.h"

#include <QBrush>
#include <QDir>
#include <QOffscreenSurface>
#include <QTest>

#include <rhi/qrhi.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <vector>

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

namespace
{

constexpr double kFloatBudget = 1.1e-3; ///< Float offsets from a 32 km cell's center, meters.

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."))).filePath(name);
}

QString outputDir()
{
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/network");
    QDir().mkpath(dir);
    return dir;
}

/*! \brief scene_network.inp's coordinates (EPSG:3857, the canvas CRS). */
struct Place {
    const char *name;
    double x;
    double y;
};
constexpr Place kNodes[] = {{"J1", 1161000.0, 7430000.0},
                            {"J2", 1161300.0, 7430000.0},
                            {"O1", 1161500.0, 7430000.0},
                            {"SU1", 1161000.0, 7430150.0}};
constexpr Place kBend = {"C1", 1161150.0, 7429940.0};
constexpr Place kOutline[] = {{"S1", 1160800.0, 7429800.0},
                              {"S1", 1160950.0, 7429800.0},
                              {"S1", 1160950.0, 7429950.0},
                              {"S1", 1160800.0, 7429950.0}};

Vec3d worldOf(const GeoFrame &frame, double x, double y)
{
    Vec3d w;
    if (!frame.canvasToWorld(x, y, 0.0, w))
        return Vec3d(qQNaN(), qQNaN(), qQNaN());
    return w;
}

Vec3d worldOf(const GeoFrame &frame, const Place &place)
{
    return worldOf(frame, place.x, place.y);
}

Vec3d toWorld(const Vec3d &anchor, const float (&offset)[3])
{
    return anchor + Vec3d(offset[0], offset[1], offset[2]);
}

struct Piece {
    Vec3d a;
    Vec3d b;
    NetworkSegment segment;
};

/*! \brief Every piece of every feature, in world coordinates. */
std::map<quint32, std::vector<Piece>> piecesByFeature(const NetworkSnapshot &network)
{
    std::map<quint32, std::vector<Piece>> out;
    for (const NetworkChunk &chunk : network.chunks)
        for (std::size_t i = 0; i < chunk.segments.size(); ++i)
            out[chunk.segmentFeatures[i]].push_back({toWorld(chunk.anchor, chunk.segments[i].a),
                                                     toWorld(chunk.anchor, chunk.segments[i].b),
                                                     chunk.segments[i]});
    return out;
}

struct PlacedMarker {
    Vec3d position;
    NetworkMarker marker;
    quint32 feature;
};

std::vector<PlacedMarker> markersOf(const NetworkSnapshot &network)
{
    std::vector<PlacedMarker> out;
    for (const NetworkChunk &chunk : network.chunks)
        for (std::size_t i = 0; i < chunk.markers.size(); ++i)
            out.push_back({toWorld(chunk.anchor, chunk.markers[i].position), chunk.markers[i],
                           chunk.markerFeatures[i]});
    return out;
}

/*! \brief The marker within the float budget of \p world, or null. */
const PlacedMarker *markerAt(const std::vector<PlacedMarker> &markers, const Vec3d &world)
{
    for (const PlacedMarker &m : markers)
        if ((m.position - world).length() <= kFloatBudget)
            return &m;
    return nullptr;
}

/*!
 * \brief Walks \p pieces from \p from to \p to, one piece starting where the last ended.
 * \return The points passed, or nothing when the walk breaks.
 */
std::vector<Vec3d> walk(const std::vector<Piece> &pieces, const Vec3d &from, const Vec3d &to)
{
    std::vector<Vec3d> passed{from};
    Vec3d at = from;
    for (std::size_t step = 0; step < pieces.size(); ++step) {
        const auto next = std::find_if(pieces.cbegin(), pieces.cend(), [&](const Piece &p) {
            return (p.a - at).length() <= kFloatBudget;
        });
        if (next == pieces.cend())
            return {};
        at = next->b;
        passed.push_back(at);
        if ((at - to).length() <= kFloatBudget)
            return passed;
    }
    return {};
}

QColor unpack(quint32 c)
{
    return QColor(int(c & 0xff), int((c >> 8) & 0xff), int((c >> 16) & 0xff), int(c >> 24));
}

int colorDistance(const QColor &a, const QColor &b)
{
    return std::max({std::abs(a.red() - b.red()), std::abs(a.green() - b.green()),
                     std::abs(a.blue() - b.blue())});
}

/*! \brief \p top over \p under, straight colors. */
QColor over(const QColor &top, const QColor &under)
{
    const double a = top.alphaF();
    return QColor::fromRgbF(float(top.redF() * a + under.redF() * (1.0 - a)),
                            float(top.greenF() * a + under.greenF() * (1.0 - a)),
                            float(top.blueF() * a + under.blueF() * (1.0 - a)));
}

struct Device {
    std::unique_ptr<QOffscreenSurface> surface;
    std::unique_ptr<QRhi> rhi; // Last, so it goes first.
};

/*! \brief test_globe_renderer.cpp's device: Metal on macOS, else GL with texture arrays. */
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

/*! \brief test_globe_renderer.cpp's offscreen draw: frames until no upload is pending. */
QImage drawOffscreen(QRhi &rhi, GlobeRenderer &renderer, const GlobeRenderer::FrameInput &input)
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
        if (!renderer.stats().pending)
            break;
    }
    renderer.release();
    return image;
}

quint32 pack(const QColor &c)
{
    return quint32(c.red()) | (quint32(c.green()) << 8) | (quint32(c.blue()) << 16) |
           (quint32(c.alpha()) << 24);
}

/*! \brief A snapshot of one 12 px junction at \p world, filled with \p fill. */
std::shared_ptr<const NetworkSnapshot> oneNode(const Vec3d &world, const QColor &fill)
{
    auto network = std::make_shared<NetworkSnapshot>();
    network->revision = 1;
    NetworkChunk chunk;
    chunk.anchor = world;
    NetworkMarker marker;
    marker.fill = marker.selectedFill = pack(fill);
    marker.outline = marker.selectedOutline = pack(QColor(Qt::black));
    marker.size = 12.0f;
    chunk.markers.push_back(marker);
    chunk.markerFeatures.push_back(0);
    network->chunks.push_back(std::move(chunk));
    NetworkFeature feature;
    feature.kind = NetworkFeature::Node;
    feature.index = 0;
    network->features.push_back(feature);
    return network;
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

} // namespace

class TestSceneNetwork : public QObject
{
    Q_OBJECT

    OpenSWMMVisWorkspace *m_ws = nullptr;
    SWMMVisProjectWindow *m_window = nullptr;
    SWMMModelLayer *m_layer = nullptr;
    std::unique_ptr<GeoFrame> m_frame;

private slots:
    void initTestCase();
    void cleanupTestCase();
    void markersSitOnTheirNodes();
    void linksChainFromNodeToNode();
    void hiddenKindsAndLayerDrawNothing();
    void selectionFollowsTheLayer();
    void nodesTakeTheirSymbolColor();
    void offscreenPixelsShowTheNetwork();
    void nodesBelowTheSurfaceSitOnTop();
    void theFarSideDrawsNothing();
    void pointsSitOnTheTerrain();
};

void TestSceneNetwork::initTestCase()
{
    m_ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
    m_window =
        new SWMMVisProjectWindow(m_ws, fixture(QStringLiteral("scene_network.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(m_window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    m_window->resize(900, 700);
    m_window->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_window));
    QVERIFY(m_window->canvas());
    m_layer = m_window->modelLayer();
    QVERIFY(m_layer);
    m_frame = std::make_unique<GeoFrame>(m_window->canvas()->canvasSRS());
    QVERIFY(m_frame->isGlobe());
}

void TestSceneNetwork::cleanupTestCase()
{
    m_frame.reset();
    delete m_window;
    delete m_ws;
}

void TestSceneNetwork::markersSitOnTheirNodes()
{
    const auto network = buildNetworkSnapshot(*m_layer, *m_frame);
    const std::vector<PlacedMarker> markers = markersOf(*network);
    QCOMPARE(markers.size(), std::size(kNodes));
    for (const Place &node : kNodes) {
        const PlacedMarker *m = markerAt(markers, worldOf(*m_frame, node));
        QVERIFY2(m, node.name);
        QCOMPARE(network->features[m->feature].kind, NetworkFeature::Node);
    }
    // No offset strays past its cell: the anchor is the cell's center.
    for (const NetworkChunk &chunk : network->chunks)
        for (const NetworkMarker &m : chunk.markers)
            QVERIFY(std::abs(m.position[0]) <= 0.5 * GeoFrame::kAnchorSpan + 1.0 &&
                    std::abs(m.position[1]) <= 0.5 * GeoFrame::kAnchorSpan + 1.0 &&
                    std::abs(m.position[2]) <= 0.5 * GeoFrame::kAnchorSpan + 1.0);
}

void TestSceneNetwork::linksChainFromNodeToNode()
{
    const auto network = buildNetworkSnapshot(*m_layer, *m_frame);
    const auto pieces = piecesByFeature(*network);
    const Vec3d j1 = worldOf(*m_frame, kNodes[0]);
    const Vec3d j2 = worldOf(*m_frame, kNodes[1]);
    const Vec3d o1 = worldOf(*m_frame, kNodes[2]);
    const Vec3d su1 = worldOf(*m_frame, kNodes[3]);
    const Vec3d bend = worldOf(*m_frame, kBend);

    int links = 0;
    int outlines = 0;
    for (const auto &[feature, list] : pieces) {
        for (const Piece &p : list)
            QVERIFY2((p.b - p.a).length() <= kMaxSegmentMeters + kFloatBudget,
                     qPrintable(QString::number((p.b - p.a).length())));
        const NetworkFeature f = network->features[feature];
        if (f.kind == NetworkFeature::Link) {
            ++links;
            // Each link is one of C1 (J1 -> bend -> J2), C2 (J2 -> O1), C3 (SU1 -> J1); it starts
            // at the piece no other piece ends at.
            const auto first = std::find_if(list.cbegin(), list.cend(), [&](const Piece &p) {
                return std::none_of(list.cbegin(), list.cend(), [&](const Piece &q) {
                    return (q.b - p.a).length() <= kFloatBudget;
                });
            });
            QVERIFY(first != list.cend());
            const Vec3d ends[3][2] = {{j1, j2}, {j2, o1}, {su1, j1}};
            int which = -1;
            for (int k = 0; k < 3; ++k)
                if ((first->a - ends[k][0]).length() <= kFloatBudget)
                    which = k;
            QVERIFY2(which >= 0, "a link starts away from every from-node");
            const Vec3d to = ends[which][1];
            const std::vector<Vec3d> passed = walk(list, ends[which][0], to);
            QVERIFY2(!passed.empty(), "a link's pieces do not chain from node to node");
            QCOMPARE(passed.size(), list.size() + 1);
            if (which == 0) {
                const bool throughBend =
                    std::any_of(passed.cbegin(), passed.cend(), [&](const Vec3d &v) {
                        return (v - bend).length() <= kFloatBudget;
                    });
                QVERIFY2(throughBend, "C1 does not pass its vertex");
            }
            // Round caps where the polyline starts and ends.
            QCOMPARE(int(first->segment.caps) & 1, 1);
            const auto last = std::find_if(list.cbegin(), list.cend(), [&](const Piece &p) {
                return (p.b - to).length() <= kFloatBudget;
            });
            QVERIFY(last != list.cend());
            QCOMPARE(int(last->segment.caps) & 2, 2);
        } else if (f.kind == NetworkFeature::Subcatchment) {
            ++outlines;
            const Vec3d first = worldOf(*m_frame, kOutline[0]);
            const std::vector<Vec3d> passed = walk(list, first, first);
            QVERIFY2(!passed.empty(), "the outline does not close");
            for (const Place &corner : kOutline) {
                const Vec3d c = worldOf(*m_frame, corner);
                QVERIFY(std::any_of(passed.cbegin(), passed.cend(), [&](const Vec3d &v) {
                    return (v - c).length() <= kFloatBudget;
                }));
            }
        }
    }
    QCOMPARE(links, 3);
    QCOMPARE(outlines, 1);
    // Outlines precede links in every chunk.
    for (const NetworkChunk &chunk : network->chunks)
        for (std::size_t i = 0; i < chunk.segments.size(); ++i)
            QCOMPARE(network->features[chunk.segmentFeatures[i]].kind ==
                         NetworkFeature::Subcatchment,
                     i < chunk.outlineSegments);
}

void TestSceneNetwork::hiddenKindsAndLayerDrawNothing()
{
    m_layer->setShowNodes(false);
    const auto noNodes = buildNetworkSnapshot(*m_layer, *m_frame);
    m_layer->setShowNodes(true);
    QCOMPARE(noNodes->markerCount(), std::size_t(0));
    QVERIFY(noNodes->segmentCount() > 0);

    m_layer->setVisible(false);
    const auto hidden = buildNetworkSnapshot(*m_layer, *m_frame);
    m_layer->setVisible(true);
    QVERIFY(hidden->chunks.empty());
    QVERIFY(hidden->features.empty());

    const auto shown = buildNetworkSnapshot(*m_layer, *m_frame);
    QCOMPARE(shown->markerCount(), std::size(kNodes));
    QVERIFY(shown->revision > hidden->revision);
}

void TestSceneNetwork::selectionFollowsTheLayer()
{
    const auto network = buildNetworkSnapshot(*m_layer, *m_frame);
    m_layer->setSelectedElementNames({QStringLiteral("J1"), QStringLiteral("C2")});
    const auto selection = buildSelectionSnapshot(*m_layer, *network);
    m_layer->setSelectedElementNames({});
    QCOMPARE(selection->networkRevision, network->revision);
    QCOMPARE(selection->flags.size(), network->features.size());
    QCOMPARE(int(std::count(selection->flags.cbegin(), selection->flags.cend(), quint8(1))), 2);

    const std::vector<PlacedMarker> markers = markersOf(*network);
    const PlacedMarker *j1 = markerAt(markers, worldOf(*m_frame, kNodes[0]));
    QVERIFY(j1);
    QCOMPARE(selection->flags[j1->feature], quint8(1));
    const PlacedMarker *j2 = markerAt(markers, worldOf(*m_frame, kNodes[1]));
    QVERIFY(j2);
    QCOMPARE(selection->flags[j2->feature], quint8(0));
    // The selected link is the one from J2 to O1.
    const auto pieces = piecesByFeature(*network);
    for (const auto &[feature, list] : pieces)
        if (network->features[feature].kind == NetworkFeature::Link && selection->flags[feature])
            QVERIFY(
                !walk(list, worldOf(*m_frame, kNodes[1]), worldOf(*m_frame, kNodes[2])).empty());

    const auto cleared = buildSelectionSnapshot(*m_layer, *network);
    QCOMPARE(int(std::count(cleared->flags.cbegin(), cleared->flags.cend(), quint8(1))), 0);
    QVERIFY(cleared->revision > selection->revision);
}

void TestSceneNetwork::nodesTakeTheirSymbolColor()
{
    const auto network = buildNetworkSnapshot(*m_layer, *m_frame);
    const std::vector<PlacedMarker> markers = markersOf(*network);
    const struct {
        const Place &place;
        SWMMElementSymbol symbol;
    } cases[] = {{kNodes[0], m_layer->junctionSymbol()},
                 {kNodes[2], m_layer->outfallSymbol()},
                 {kNodes[3], m_layer->storageSymbol()}};
    for (const auto &c : cases) {
        const PlacedMarker *m = markerAt(markers, worldOf(*m_frame, c.place));
        QVERIFY2(m, c.place.name);
        QCOMPARE(unpack(m->marker.fill), c.symbol.fillColor.toRgb());
        QCOMPARE(m->marker.size, float(c.symbol.size));
        QCOMPARE(int(m->marker.shape), int(c.symbol.markerShape));
    }
}

void TestSceneNetwork::offscreenPixelsShowTheNetwork()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");

    const Vec3d j1 = worldOf(*m_frame, kNodes[0]);
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(j1, 600.0, 0.0, 0.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    const std::optional<QPointF> at = camera.pixelAt(j1);
    QVERIFY(at);
    const QPoint pixel(int(std::floor(at->x())), int(std::floor(at->y())));

    GlobeRenderer plain;
    const QImage without = drawOffscreen(*device.rhi, plain, input);
    QVERIFY(!without.isNull());

    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    const auto network = buildNetworkSnapshot(*m_layer, *m_frame);
    pass->setNetwork(network);
    pass->setSelection(buildSelectionSnapshot(*m_layer, *network));
    const QImage with = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!with.isNull());

    m_layer->setSelectedElementNames({QStringLiteral("J1")});
    pass->setSelection(buildSelectionSnapshot(*m_layer, *network));
    m_layer->setSelectedElementNames({});
    const QImage selected = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!selected.isNull());

    without.save(outputDir() + QStringLiteral("/without.png"));
    with.save(outputDir() + QStringLiteral("/with.png"));
    selected.save(outputDir() + QStringLiteral("/selected.png"));

    const QColor background = without.pixelColor(pixel);
    const QColor fill = m_layer->junctionSymbol().fillColor;
    const QColor brush =
        PreferencesManager::instance()->selectionBrush(QStringLiteral("node")).color();
    QVERIFY2(colorDistance(background, fill) > 40, "the junction color matches the ground");
    QVERIFY2(colorDistance(with.pixelColor(pixel), over(fill, background)) <= 8,
             qPrintable(with.pixelColor(pixel).name()));
    QVERIFY2(colorDistance(selected.pixelColor(pixel), over(brush, background)) <= 8,
             qPrintable(selected.pixelColor(pixel).name()));
    QVERIFY(pass->stats().markers == int(std::size(kNodes)));
}

void TestSceneNetwork::nodesBelowTheSurfaceSitOnTop()
{
    // Plan D14 (owner, 2026-12-07): without a terrain the network sits on top of the surface, so
    // the imagery never cuts it. A node 50 m under the ellipsoid, straight below the camera, still
    // shows at its pixel.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    Vec3d below;
    QVERIFY(m_frame->canvasToWorld(kNodes[0].x, kNodes[0].y, -50.0, below));
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldOf(*m_frame, kNodes[0]), 600.0, 0.0, 0.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    const std::optional<QPointF> at = camera.pixelAt(below);
    QVERIFY(at);
    const QPoint pixel(int(std::floor(at->x())), int(std::floor(at->y())));

    GlobeRenderer plain;
    const QImage without = drawOffscreen(*device.rhi, plain, input);
    QVERIFY(!without.isNull());
    const QColor fill = m_layer->junctionSymbol().fillColor;
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(oneNode(below, fill));
    const QImage with = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!with.isNull());
    with.save(outputDir() + QStringLiteral("/below_surface.png"));

    const QColor background = without.pixelColor(pixel);
    QVERIFY2(colorDistance(background, fill) > 40, "the junction color matches the ground");
    QVERIFY2(
        colorDistance(with.pixelColor(pixel), over(fill, background)) <= 8,
        qPrintable(
            QStringLiteral("%1, the surface over the node").arg(with.pixelColor(pixel).name())));
}

void TestSceneNetwork::theFarSideDrawsNothing()
{
    // Drawn on top, a node on the far side of the globe would show through it from orbit; chunks
    // beyond the eye's horizon are skipped instead.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const Vec3d j1 = worldOf(*m_frame, kNodes[0]);
    const Vec3d antipode = -j1;
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(j1, 2.0e7, 0.0, 0.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    const std::optional<QPointF> at = camera.pixelAt(antipode);
    QVERIFY2(at, "the antipode, behind the globe's center, has no pixel");
    const QPoint pixel(int(std::floor(at->x())), int(std::floor(at->y())));

    GlobeRenderer plain;
    const QImage without = drawOffscreen(*device.rhi, plain, input);
    QVERIFY(!without.isNull());
    const QColor fill = m_layer->junctionSymbol().fillColor;
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(oneNode(antipode, fill));
    const QImage with = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!with.isNull());
    with.save(outputDir() + QStringLiteral("/far_side.png"));

    QVERIFY2(colorDistance(without.pixelColor(pixel), fill) > 40,
             "the junction color matches the globe");
    QVERIFY2(
        colorDistance(with.pixelColor(pixel), without.pixelColor(pixel)) <= 8,
        qPrintable(
            QStringLiteral("%1: the far side shows through").arg(with.pixelColor(pixel).name())));
}

namespace
{

/*! \brief P3.4: a 1,000 m plateau everywhere, as one height tile for any tile asked. */
class PlateauHeights : public HeightTileProvider
{
public:
    PlateauHeights()
    {
        m_tile = std::make_shared<HeightTile>();
        auto &t = *m_tile;
        t.texels.assign(size_t(HeightTile::kSize * HeightTile::kSize * HeightTile::kChannels),
                        0.0f);
        for (int k = 0; k < HeightTile::kSize * HeightTile::kSize; ++k) {
            t.texels[size_t(k * HeightTile::kChannels)] = 1000.0f;
            t.texels[size_t(k * HeightTile::kChannels + 1)] = 1.0f;
        }
        t.minHeight = t.maxHeight = 1000.0f;
        t.anyValid = true;
    }
    std::shared_ptr<const HeightTile> heightTile(const TileId &, bool) override { return m_tile; }
    int maxDataZoom() const override { return 10; }
    double maxCachedHeight() const override { return 1000.0; }
    quint64 revision() const override { return 1; }

private:
    std::shared_ptr<HeightTile> m_tile;
};

} // namespace

void TestSceneNetwork::pointsSitOnTheTerrain()
{
    // R3: with a terrain, every snapshot point takes the surface's height.
    PlateauHeights plateau;
    HeightField field;
    field.setProvider(&plateau);
    const auto flat = buildNetworkSnapshot(*m_layer, *m_frame);
    const auto raised = buildNetworkSnapshot(*m_layer, *m_frame, &field);
    const std::vector<PlacedMarker> before = markersOf(*flat);
    const std::vector<PlacedMarker> after = markersOf(*raised);
    QVERIFY(!after.empty());
    QCOMPARE(after.size(), before.size());
    for (const PlacedMarker &m : after) {
        const GeoPoint g = GeoFrame::geodeticFromEcef(m.position);
        QVERIFY2(std::abs(g.height - 1000.0) < 0.01,
                 qPrintable(QStringLiteral("marker at %1 m").arg(g.height)));
    }
    for (const PlacedMarker &m : before)
        QVERIFY(std::abs(GeoFrame::geodeticFromEcef(m.position).height) < 0.01);
    // Segment ends too.
    int ends = 0;
    auto onTheTerrain = [](const Vec3d &anchor, const float(&end)[3]) {
        return std::abs(GeoFrame::geodeticFromEcef(toWorld(anchor, end)).height - 1000.0) < 0.01;
    };
    for (const NetworkChunk &chunk : raised->chunks)
        for (const NetworkSegment &s : chunk.segments) {
            QVERIFY(onTheTerrain(chunk.anchor, s.a));
            QVERIFY(onTheTerrain(chunk.anchor, s.b));
            ends += 2;
        }
    QVERIFY(ends > 0);
}

QTEST_MAIN(TestSceneNetwork)
#include "test_scene_network.moc"
