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
 *            P4.1 (P4 sub-plan section 4, plan D14 and D9), with a terrain:
 *            7. a node's glyph stands on the terrain over a stem down to its invert;
 *            8. links run at their inverts, interpolated along their length, exaggerated with the
 *               terrain; glyphs and outlines stay on the terrain; (P4.4) on their axes, half the
 *               full depth over the inverts, as tubes of that diameter (none without a terrain);
 *            9. US units: engine lengths in feet become meters, tube diameters too;
 *            10. offscreen, a buried pipe is hidden at full ground opacity, ghosted at 1 - the
 *                opacity below it (0.6 at the document's default 0.4) and whole at none, a pipe
 *                above the ground whole; a glyph on the terrain in a tilted view is not cut.
 *            P4.2 (R10, CPU pick): 11. the pixel of a buried pipe picks it at its point under the
 *                pixel, a glyph's pixel its node, an empty pixel nothing.
 *            P4.4: 12. offscreen, a tube is as wide as its diameter at its distance, darker at its
 *                edges than on its axis; without a terrain the link keeps its symbol width.
 *            P4.6a (R11): 13. offscreen, result colors recolor a link and a glyph (its outline
 *                darker), the selection still wins, and colors made for another network change
 *                nothing.
 *            P4.6b (R12): 14. a placed rain gage is one glyph on its point in its kind's symbol,
 *                selected and picked with the layer, gone with showRainGages off; a
 *                subcatchment's outlet line runs among the outlines to its outlet node in the 2D
 *                outlet-line pens, gone with showSubcatchments off.
 *            P4.6c (R13): 15. with the conduit kind's arrows on, one arrowhead per conduit at its
 *                half length (C1's at its bend), pointing downstream, in the kind's arrow color
 *                and size, on the axis with a terrain; none when off, or when only positive flow
 *                shows and the model has not run; offscreen, C2's points east over the link.
 *            P4.7 (R19, R20): 16. thin 2D symbols widen in 3D: links and outlet lines to 3 px,
 *                stems to 2 px, node and gage glyphs to 8 px; 17. offscreen, a link and a glyph
 *                wear a 1 px casing in the contrast color of their own paint, at 75 % of its
 *                alpha, under the paint.
 *            P4.7 (R17): 18. over a terrain, On surface puts the glyphs and the links on it (no
 *                stems, no tubes) and draws them on top; At inverts elevates and depth-tests them;
 *                At inverts, see-through elevates them and draws them on top; without a terrain
 *                all three are the flat network; 19. offscreen, see-through and on surface draw a
 *                buried pipe whole, and see-through picks it as not hidden.
 *            Rendering needs a device with texture arrays (Metal on macOS); without one the
 *            offscreen cases skip. Images go to SCENE_TEST_OUTPUT/network.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "core/preferencesmanager.h"
#include "layers/swmmelementsymboladapter.h"
#include "render/markershape.h"
#include "render/markersymbollayer.h"
#include "render/renderers/categorizedrenderer.h"
#include "render/selectioncasing.h"
#include "render/symbolstyle.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "map/mapcanvas.h"
#include "project/openswmmvisworkspace.h"
#include "project/projectserializer.h"
#include "render/isublayerhost.h"
#include "render/sublayers/surchargesublayer.h"
#include "scene/catchmentsnapshot.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/heightfield.h"
#include "scene/networkpass.h"
#include "scene/networksnapshot.h"
#include "plot/profilebuilder.h"
#include "plot/profilenetworkadapter.h"
#include "plot/profileplotwidget.h"
#include "plot/profilerouter.h"
#include "scene/scenecameramodel.h"
#include "scene/surchargepass.h"
#include "scene/terraintilesource.h"
#include "scene/tilepyramid.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/editors/swmmelementsymboleditor.h"
#include "ui/sectionview/sectionmodelbuilders.h"
#include "ui/sectionview/xsectsampler.h"
#include "ui/dialogs/layerstyledialog.h"
#include "ui/widgets/colorbutton.h"

#include <QBrush>
#include <QCheckBox>
#include <QComboBox>
#include <QDebug>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOffscreenSurface>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTest>
#include <QTextStream>

#include <rhi/qrhi.h>

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_output.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <memory>
#include <vector>

#if defined(Q_OS_MACOS)
#include <mach/mach.h>
#endif

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

namespace
{

constexpr double kFloatBudget = 1.1e-3; ///< Float offsets from a 32 km cell's center, meters.
/*! \brief SWMMLayerQSGRenderer's outlet-line pens: base, and selected with the subcatchment. */
const QColor kOutletLineColor(110, 110, 110, 200);
const QColor kSelectedOutletLineColor(255, 140, 0, 230);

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
/*! \brief scene_network_fidelity.inp's nodes (P4.8). */
constexpr Place kFidelityNodes[] = {{"W", 1161000.0, 7430000.0},    {"A", 1161060.0, 7430000.0},
                                    {"B", 1161160.0, 7430000.0},    {"C", 1161280.0, 7430040.0},
                                    {"D", 1161350.0, 7430040.0},    {"E", 1161430.0, 7430040.0},
                                    {"OUT1", 1161500.0, 7430070.0}, {"OUT2", 1161500.0, 7430010.0},
                                    {"F", 1161110.0, 7430060.0},    {"OUT3", 1161110.0, 7429940.0}};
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

/*! \brief \p place at \p height meters over the ellipsoid. */
Vec3d worldAt(const GeoFrame &frame, const Place &place, double height)
{
    Vec3d w;
    if (!frame.canvasToWorld(place.x, place.y, height, w))
        return Vec3d(qQNaN(), qQNaN(), qQNaN());
    return w;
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

/*! \brief How many of \p network's glyphs are nodes' (P4.6b: gages have glyphs too). */
std::size_t nodeMarkers(const NetworkSnapshot &network)
{
    std::size_t n = 0;
    for (const NetworkChunk &chunk : network.chunks)
        for (const quint32 feature : chunk.markerFeatures)
            n += network.features[feature].kind == NetworkFeature::Node ? 1 : 0;
    return n;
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

/*! \brief R19: \p paint over its own contrast casing (75 % of its alpha) over \p under: what a
 *  line's or glyph's interior shows where the paint covers it whole. */
QColor casedOver(const QColor &paint, const QColor &under)
{
    QColor casing = OpenSWMM::Render::selectionCasingColor(paint);
    casing.setAlphaF(float(NetworkPass::kContrastCasingAlpha * paint.alphaF()));
    return over(paint, over(casing, under));
}

struct Device {
    std::unique_ptr<QOffscreenSurface> surface;
    std::unique_ptr<QRhi> rhi; // Last, so it goes first.
};

/*! \brief test_globe_renderer.cpp's device: Metal on macOS, else GL with texture arrays. */
Device openDevice(QRhi::Flags flags = {})
{
    Device device;
#if defined(Q_OS_MACOS)
    QRhiMetalInitParams metal;
    device.rhi.reset(QRhi::create(QRhi::Metal, &metal, flags));
#endif
    if (!device.rhi) {
        QSurfaceFormat format = QSurfaceFormat::defaultFormat();
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        device.surface.reset(QRhiGles2InitParams::newFallbackSurface(format));
        QRhiGles2InitParams gles;
        gles.format = format;
        gles.fallbackSurface = device.surface.get();
        device.rhi.reset(QRhi::create(QRhi::OpenGLES2, &gles, flags));
    }
    if (device.rhi && !device.rhi->isFeatureSupported(QRhi::TextureArrays))
        device.rhi.reset();
    return device;
}

/*! \brief The process's physical footprint (test_spike_globe3d.cpp's), -1 where unknown. */
qint64 footprintBytes()
{
#if defined(Q_OS_MACOS)
    task_vm_info_data_t info{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) ==
        KERN_SUCCESS)
        return qint64(info.phys_footprint);
#endif
    return -1;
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
    // Owner 2026-12-12: the document's default ground opacity; what the ground hides shows at 0.6.
    input.opacity = 0.4;
    return input;
}

/*!
 * \brief PF8/PF9: C2 drawn by C3's result flag, read along its middle piece in a plan view at
 *        100 m over C2's middle. On the globe C2 is split into pieces (kMaxSegmentMeters) and a
 *        pattern starts again at each (B3's rule): the runs are read inside the piece at the view's
 *        center. \c problem says why the probe cannot read (empty: it can).
 */
struct C2DashProbe {
    using Run = std::pair<bool, int>; // painted, pixels

    /*!
     * \param edit Applied to each of C2's pieces in a copy of the network, if given (PF9: a list
     *        the model's conduits do not carry).
     */
    C2DashProbe(SWMMModelLayer &layer, const GeoFrame *frame,
                const std::function<void(NetworkSegment &)> &edit = {})
        : layer(layer), device(openDevice())
    {
        if (!device.rhi)
            return;
        const Place middle = {"C2", 0.5 * (kNodes[1].x + kNodes[2].x), kNodes[1].y};
        camera.setFrame(frame);
        camera.setViewportSize({400, 300});
        camera.setMode(Mode::Plan);
        camera.lookAt(worldOf(*frame, middle), 100.0, 0.0, 0.0);
        input = inputFor(camera);

        auto built = std::make_shared<NetworkSnapshot>(*buildNetworkSnapshot(layer, *frame));
        for (int row = 0; row < layer.categoryCount(SWMMModelLayer::CatConduits); ++row) {
            if (layer.objectNameAt(SWMMModelLayer::CatConduits, row) != QLatin1String("C2"))
                continue;
            const int soa = layer.soaIndexAt(SWMMModelLayer::CatConduits, row);
            for (std::size_t f = 0; f < built->features.size() && c2Feature < 0; ++f)
                if (built->features[f].kind == NetworkFeature::Link &&
                    built->features[f].index == soa)
                    c2Feature = int(f);
        }
        if (c2Feature < 0) {
            problem = QStringLiteral("no C2 in the network");
            return;
        }
        // The piece of C2 nearest the view's center, its ends in pixels.
        double nearest = 1e9;
        for (NetworkChunk &chunk : built->chunks)
            for (std::size_t i = 0; i < chunk.segments.size(); ++i) {
                if (chunk.segmentFeatures[i] != quint32(c2Feature))
                    continue;
                NetworkSegment &piece = chunk.segments[i];
                if (edit)
                    edit(piece);
                halfSelected = std::max(halfSelected, 0.5 * double(piece.selectedWidth));
                const std::optional<QPointF> a =
                    camera.pixelAt(chunk.anchor + Vec3d{double(piece.a[0]), double(piece.a[1]),
                                                        double(piece.a[2])});
                const std::optional<QPointF> b =
                    camera.pixelAt(chunk.anchor + Vec3d{double(piece.b[0]), double(piece.b[1]),
                                                        double(piece.b[2])});
                if (!a || !b)
                    continue;
                const double off = QLineF(0.5 * (*a + *b), QPointF(200.0, 150.0)).length();
                if (off < nearest) {
                    nearest = off;
                    from = a->x() < b->x() ? *a : *b;
                    to = a->x() < b->x() ? *b : *a;
                }
            }
        if (!(to.x() - from.x() > 120.0 && std::abs(to.y() - from.y()) < 1.0)) {
            problem = QStringLiteral("C2's middle piece runs %1,%2 to %3,%4")
                          .arg(from.x())
                          .arg(from.y())
                          .arg(to.x())
                          .arg(to.y());
            return;
        }
        network = built;
        auto ownedPass = std::make_unique<NetworkPass>();
        pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setNetwork(network);
        pass->setSelection(buildSelectionSnapshot(layer, *network));
    }

    /*! \brief Selects C2 in the pass (the layer's selection is cleared again). */
    void selectC2()
    {
        layer.setSelectedElementNames({QStringLiteral("C2")});
        pass->setSelection(buildSelectionSnapshot(layer, *network));
        layer.setSelectedElementNames({});
    }

    /*!
     * \brief The painted and unpainted runs along the piece, C2's flag dashed \p code \p widthPx
     *        wide, on the pixel row whose center lies nearest \p across px below the axis; the
     *        image goes to outputDir()/result_dash_<name>.png. Painted: further from the sky than
     *        half the row's strongest.
     */
    std::vector<Run> runs(float code, float widthPx, double across, const QString &name)
    {
        auto channels = std::make_shared<ResultColorsSnapshot>();
        channels->colors.assign(network->features.size(), 0u);
        channels->sizes.assign(network->features.size(), 0.0f);
        channels->shapes.assign(network->features.size(), -1.0f);
        channels->widths.assign(network->features.size(), 0.0f);
        channels->dashes.assign(network->features.size(), -1.0f);
        channels->widths[std::size_t(c2Feature)] = widthPx;
        channels->dashes[std::size_t(c2Feature)] = code;
        channels->networkRevision = network->revision;
        channels->revision = ++revision;
        pass->setResultColors(channels);
        const QImage image = drawOffscreen(*device.rhi, renderer, input);
        std::vector<Run> found;
        if (image.isNull())
            return found;
        image.save(outputDir() + QStringLiteral("/result_dash_%1.png").arg(name));
        const int row = int(std::lround(from.y() + across - 0.5));
        const QColor sky = image.pixelColor(200, int(std::floor(from.y())) + 40);
        const int first = int(std::ceil(from.x())) + 1;
        const int last = int(std::floor(to.x())) - 1;
        int strongest = 0;
        for (int x = first; x <= last; ++x)
            strongest = std::max(strongest, colorDistance(image.pixelColor(x, row), sky));
        for (int x = first; x <= last; ++x) {
            const bool painted = 2 * colorDistance(image.pixelColor(x, row), sky) > strongest;
            if (found.empty() || found.back().first != painted)
                found.push_back({painted, 0});
            ++found.back().second;
        }
        return found;
    }

    SWMMModelLayer &layer;
    Device device;
    SceneCameraModel camera;
    GlobeRenderer::FrameInput input;
    std::shared_ptr<const NetworkSnapshot> network;
    int c2Feature = -1;
    double halfSelected = 0.0; ///< Half C2's selected width, logical px.
    QPointF from{-1.0, -1.0};
    QPointF to{-1.0, -1.0};
    GlobeRenderer renderer; // After the device, so it goes first.
    NetworkPass *pass = nullptr;
    quint64 revision = 0;
    QString problem;
};

/*!
 * \brief PF8: empty when \p runs, past the first and last (cut by the walk's ends), are on runs
 *        cycling through \p on from some phase with \p off runs between (each +-1 px); else the
 *        runs.
 */
QString dashRunsMismatch(std::vector<C2DashProbe::Run> runs, const std::vector<int> &on, int off)
{
    QString all;
    for (const C2DashProbe::Run &run : runs)
        all += QStringLiteral("%1%2 ").arg(QLatin1Char(run.first ? '+' : '-')).arg(run.second);
    if (runs.size() < 8)
        return QStringLiteral("too few runs: ") + all;
    runs.erase(runs.begin());
    runs.pop_back();
    for (std::size_t phase = 0; phase < on.size(); ++phase) {
        std::size_t k = phase;
        bool fits = true;
        for (const C2DashProbe::Run &run : runs)
            fits = fits && std::abs(run.second - (run.first ? on[k++ % on.size()] : off)) <= 1;
        if (fits)
            return QString();
    }
    return all;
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
    void nodesStandOnTheTerrainOverTheirInverts();
    void nodesStandAtTheirInvertsOnTheDatum();
    void nodesStandOnTheMeshBed();
    void picksThroughTheMeshBed();
    void linksRunAtTheirInverts();
    void usUnitsBecomeMeters();
    void buriedPipesAreGhosted();
    void glyphsOnTheTerrainAreWhole();
    void picksWhatIsDrawnUnderThePixel();
    void tubesAreAsWideAsTheirDepth();
    void brightnessScalesTheSunlitTube();
    void groundRingsMarkTheNodesOnTheTerrain();
    void groundRingsLieFlatOnTheTerrain();
    void groundMarkerSurvivesTheProject();
    void groundMarkerEditorEditsTheLayer();
    void everyKindOffersOnlyItsControls();
    void symbolEditsAnnounceTheirKind();
    void everyMarkerShapeDrawsItself();
    void inletConnectorsRunDashedToTheirCaptureNodes();
    void gageShapeOverridesReachThe3DView();
    void surchargeFollowsTheProfilesRimRule();
    void surchargeConesSitOnTheRimOrTheSurface();
    void surchargeConesFollowTheStep();
    void surchargeConesPointDownAtTheNode();
    void surchargeConesFollowTheStyle();
    void surchargeConeEditorEditsTheRow();
    void resultColorsRecolorTheNetwork();
    void resultChannelsSizeTheNetwork();
    void groundRingsKeepTheirStyleUnderResults();
    void resultDashesDrawQtsPatterns();
    void selectedDashedLinksCasingIsDashed();
    void customDashesDrawTheirPattern();
    void gagesAndOutletLinesFollowThe2DMap();
    void flowArrowsPointDownstream();
    void thinSymbolsWidenIn3D();
    void linesAndGlyphsWearAContrastCasing();
    void placementChoosesWhereTheNetworkSits();
    void seeThroughAndSurfaceDrawBuriedPipesWhole();
    void linkEndsFollowTheProfile();
    void fidelityCloseUps();
    void nodesHaveBodiesFromInvertToRim();
    void bentTubesAreContinuous();
    void tubesThickenWithTheExaggeration();
    void nearPipesHideFarPipes();
    void transparentSolidsHideNothing();
    void networkChunksAreSpatialCells();
    void chunksHoldAtMostTheCap();
    void chunkBoundsHoldEveryInstance();
    void outsideFrustumCountsPixels();
    void frustumDrawsOnlyTheChunksInView();
    void aGlyphJustOffTheEdgeStillShows();
    void recolorUploadsOncePerStep();
    void farArrowsAreSkipped();
    void subPixelBodiesAndStemsAreSkipped();
    void streetPicturesUnchangedByLod();
    void scaleMeasurement();
    void bellingeFidelity();
    void gisLinesAndPointsFollowTheirSymbol();
    void gisSelectionIsBakedAtBuild();
    void gisHiddenLayerAndPolygonsDrawNothing();
    void gisLinesAndPointsSitOnTheTerrain();
    void gisLinesAndPointsDrawOffscreen();
    // T1 (owner 2026-12-10): a storage unit without a footprint is a styled cylinder
    void storageIsACylinderItsSymbolSizes();
    void storageBodySurvivesTheProject();
    void storageBodyEditorEditsTheLayer();
    // T3b (owner 2026-12-14): a storage unit with a footprint is a prism on it
    void storageFootprintIsAPrismOnIt();
    void storagePrismIsPickedOnItsFootprint();
    void storagePrismIsDrawnAmongTheSolids();
    void sectionsFollowTheEngineShapes();
    void picksAcrossTheWholeSection();
    void boxesAreAsWideAsTheirSpan();
    void troughsAreOpenAtTheTop();
    void bentBoxesMeetAtAMitre();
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
    // Conduits show flow arrows by default (as 2D); the pixel tests sample a link's middle,
    // where the head sits, so the fixture turns them off. flowArrowsPointDownstream turns
    // them on.
    QVERIFY(m_layer->conduitSymbol().showArrows);
    SWMMElementSymbol conduit = m_layer->conduitSymbol();
    conduit.showArrows = false;
    m_layer->setConduitSymbol(conduit);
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
    QCOMPARE(nodeMarkers(*network), std::size(kNodes));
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
            // W (owner 2026-12-10): S1's ring is the ground decal's (test_scene_catchments); the
            // network keeps its outlet line (R12) only: no piece runs along a side of the square.
            ++outlines;
            const auto isCorner = [&](const Vec3d &v) {
                return std::any_of(std::begin(kOutline), std::end(kOutline), [&](const Place &c) {
                    return (v - worldOf(*m_frame, c)).length() <= kFloatBudget;
                });
            };
            for (const Piece &p : list)
                QVERIFY2(!(isCorner(p.a) && isCorner(p.b)),
                         "a ring edge among the network's pieces");
        }
    }
    QCOMPARE(links, 3);
    QCOMPARE(outlines, 1); // S1's outlet line
    // Outlines (the outlet lines) precede links in every chunk.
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
    QCOMPARE(nodeMarkers(*noNodes), std::size_t(0));
    QVERIFY(noNodes->segmentCount() > 0);

    m_layer->setVisible(false);
    const auto hidden = buildNetworkSnapshot(*m_layer, *m_frame);
    m_layer->setVisible(true);
    QVERIFY(hidden->chunks.empty());
    QVERIFY(hidden->features.empty());

    const auto shown = buildNetworkSnapshot(*m_layer, *m_frame);
    QCOMPARE(nodeMarkers(*shown), std::size(kNodes));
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
        QCOMPARE(m->marker.size, float(std::max(c.symbol.size, 8.0))); // R20: 8 px at least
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
    // The nodes and G1, which has no [SYMBOLS] row: the model places it at its features' centroid,
    // where the 2D map draws it too.
    QVERIFY(pass->stats().markers == int(std::size(kNodes)) + 1);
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

/*! \brief P3.4: a plateau everywhere (1,000 m unless told), one height tile for any tile asked. */
class PlateauHeights : public HeightTileProvider
{
public:
    explicit PlateauHeights(float height = 1000.0f) : m_height(height)
    {
        m_tile = std::make_shared<HeightTile>();
        auto &t = *m_tile;
        t.texels.assign(size_t(HeightTile::kSize * HeightTile::kSize * HeightTile::kChannels),
                        0.0f);
        for (int k = 0; k < HeightTile::kSize * HeightTile::kSize; ++k) {
            t.texels[size_t(k * HeightTile::kChannels)] = height;
            t.texels[size_t(k * HeightTile::kChannels + 1)] = 1.0f;
        }
        t.minHeight = t.maxHeight = height;
        t.anyValid = true;
    }
    std::shared_ptr<const HeightTile> heightTile(const TileId &, bool) override { return m_tile; }
    int maxDataZoom() const override { return 10; }
    double maxCachedHeight() const override { return m_height; }
    quint64 revision() const override { return 1; }

private:
    float m_height;
    std::shared_ptr<HeightTile> m_tile;
};

} // namespace

void TestSceneNetwork::pointsSitOnTheTerrain()
{
    // R3: with a terrain, the glyphs and the subcatchments' outlet lines take the surface's height
    // (links run at their inverts, D14: linksRunAtTheirInverts); W: the subcatchments' own ring is
    // the ground decal's, its corners on the terrain too.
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
    // Outline ends too.
    int ends = 0;
    auto onTheTerrain = [](const Vec3d &anchor, const float(&end)[3]) {
        return std::abs(GeoFrame::geodeticFromEcef(toWorld(anchor, end)).height - 1000.0) < 0.01;
    };
    for (const NetworkChunk &chunk : raised->chunks)
        for (std::size_t i = 0; i < chunk.outlineSegments; ++i) {
            QCOMPARE(raised->features[chunk.segmentFeatures[i]].kind, NetworkFeature::Subcatchment);
            QVERIFY(onTheTerrain(chunk.anchor, chunk.segments[i].a));
            QVERIFY(onTheTerrain(chunk.anchor, chunk.segments[i].b));
            ends += 2;
        }
    QVERIFY(ends > 0);
    const auto decal = buildCatchmentDecal(*m_layer, *m_frame, &field);
    QVERIFY(decal && decal->mesh);
    int corners = 0;
    for (const MeshChunk &chunk : decal->mesh->chunks)
        for (const MeshVertex &v : chunk.vertices) {
            QVERIFY(onTheTerrain(chunk.anchor, v.position));
            ++corners;
        }
    QCOMPARE(corners, 6);
}

namespace
{

constexpr double kInverts[] = {10.0, 9.0, 8.0, 11.0}; ///< scene_network.inp: J1, J2, O1, SU1.

/*! \brief The color of the link pieces in \p network (every conduit shares one). */
QColor linkColor(const NetworkSnapshot &network)
{
    for (const NetworkChunk &chunk : network.chunks)
        for (std::size_t i = chunk.outlineSegments; i < chunk.segments.size(); ++i)
            if (network.features[chunk.segmentFeatures[i]].kind == NetworkFeature::Link)
                return unpack(chunk.segments[i].color);
    return {};
}

} // namespace

void TestSceneNetwork::nodesStandOnTheTerrainOverTheirInverts()
{
    // D14 with a terrain (R4; P4.8, R25): a node's glyph stands on the surface, a stem runs from
    // there straight down to its rim and its body from the rim to its invert, in the node's fill
    // color (the junctions and the storage unit are 3 m deep). An outfall (O1) is a spill point:
    // no body, the stem runs to its invert. Without a terrain: neither.
    PlateauHeights plateau;
    HeightField field;
    field.setProvider(&plateau);
    const auto flat = buildNetworkSnapshot(*m_layer, *m_frame);
    QVERIFY(!flat->elevated);
    for (const auto &[feature, list] : piecesByFeature(*flat))
        QVERIFY2(flat->features[feature].kind != NetworkFeature::Node, "a stem without a terrain");

    const auto network = buildNetworkSnapshot(*m_layer, *m_frame, &field);
    QVERIFY(network->elevated);
    const auto pieces = piecesByFeature(*network);
    const std::vector<PlacedMarker> markers = markersOf(*network);
    int stems = 0;
    for (const auto &[feature, list] : pieces)
        if (network->features[feature].kind == NetworkFeature::Node)
            ++stems;
    QCOMPARE(stems, int(std::size(kNodes)));
    for (std::size_t n = 0; n < std::size(kNodes); ++n) {
        const Vec3d top = worldAt(*m_frame, kNodes[n], 1000.0);
        const Vec3d bottom = worldAt(*m_frame, kNodes[n], kInverts[n]);
        const Vec3d rim = worldAt(*m_frame, kNodes[n], kInverts[n] + (n == 2 ? 0.0 : 3.0));
        const PlacedMarker *glyph = markerAt(markers, top);
        QVERIFY2(glyph, kNodes[n].name);
        const auto stem = pieces.find(glyph->feature);
        QVERIFY2(stem != pieces.end(), kNodes[n].name);
        std::vector<Piece> bodies;
        std::vector<Piece> lines; // the 987 m stem is two pieces (R28)
        for (const Piece &piece : stem->second)
            (piece.segment.caps == kBodyCaps ? bodies : lines).push_back(piece);
        QCOMPARE(bodies.size(), std::size_t(n == 2 ? 0 : 1));
        QVERIFY2(n == 2 || ((bodies[0].a - bottom).length() <= kFloatBudget &&
                            (bodies[0].b - rim).length() <= kFloatBudget),
                 qPrintable(QStringLiteral("%1's body does not run from its invert to its rim")
                                .arg(QLatin1String(kNodes[n].name))));
        QVERIFY2(!walk(lines, top, rim).empty(),
                 qPrintable(QStringLiteral("%1's stem does not run from the terrain to its rim")
                                .arg(QLatin1String(kNodes[n].name))));
        // R39: the marker on the terrain is the type's ground ring, in its own colors; the stem
        // and the body keep the type's fill.
        const SWMMElementSymbol symbol = n == 2   ? m_layer->outfallSymbol()
                                         : n == 3 ? m_layer->storageSymbol()
                                                  : m_layer->junctionSymbol();
        QCOMPARE(unpack(stem->second.front().segment.color).rgba(), symbol.fillColor.rgba());
    }
}

namespace
{

/*! \brief Datum: a 2D mesh bed of \p bed meters over one canvas box, no mesh outside it. */
class CanvasBoxBed : public MeshBedProvider
{
public:
    CanvasBoxBed(const GeoFrame &frame, double bed, const QRectF &box)
        : m_frame(frame), m_bed(bed), m_box(box)
    {
    }
    std::optional<double> bedAt(double lonDeg, double latDeg) const override
    {
        double x = 0.0;
        double y = 0.0;
        if (!m_frame.geodeticToCanvas(lonDeg, latDeg, x, y) || !m_box.contains(QPointF(x, y)))
            return std::nullopt;
        return m_bed;
    }
    double minBed() const override { return m_bed; }
    double maxBed() const override { return m_bed; }
    double cellMeters() const override { return 10.0; }

private:
    const GeoFrame &m_frame;
    double m_bed;
    QRectF m_box;
};

/*! \brief The height over the ellipsoid of \p world in \p frame. */
double heightOf(const GeoFrame &frame, const Vec3d &world)
{
    double x = 0.0;
    double y = 0.0;
    double height = 0.0;
    frame.worldToCanvas(world, x, y, height);
    return height;
}

} // namespace

void TestSceneNetwork::nodesStandAtTheirInvertsOnTheDatum()
{
    // Datum (owner, 2026-12-09): without a terrain or a 2D mesh the network still stands at its
    // inverts, over the reference plane at the lowest invert (O1's, 8 m): elevated and on top,
    // whichever invert placement; the links from invert to invert; each junction's body from its
    // invert to its rim and its glyph on the rim (O1's on its invert, with no body); no stems and
    // no ground rings, since there is no ground; nothing under the plane. The exaggeration pivots
    // on the datum.
    HeightField field;
    QCOMPARE(field.kind(), HeightField::SurfaceKind::Reference);
    QCOMPARE(lowestNetworkElevation(*m_layer), std::optional<double>(8.0));
    field.setRelief(1.0, 8.0);
    constexpr double kHalfDepth = 0.5; // C2's axis, half its 1 m depth over its inverts
    for (const NetworkPlacement placement :
         {NetworkPlacement::AtInverts, NetworkPlacement::AtInvertsSeeThrough}) {
        const auto network = buildNetworkSnapshot(*m_layer, *m_frame, &field, placement);
        QVERIFY(network->elevated);
        QVERIFY(network->onTop);
        const auto pieces = piecesByFeature(*network);
        const std::vector<PlacedMarker> markers = markersOf(*network);
        QCOMPARE(nodeMarkers(*network), std::size(kNodes));
        for (std::size_t n = 0; n < std::size(kNodes); ++n) {
            const Vec3d rim = worldAt(*m_frame, kNodes[n], kInverts[n] + (n == 2 ? 0.0 : 3.0));
            const Vec3d bottom = worldAt(*m_frame, kNodes[n], kInverts[n]);
            const PlacedMarker *glyph = markerAt(markers, rim);
            QVERIFY2(glyph, kNodes[n].name);
            QVERIFY2(glyph->marker.ground == 0.0f, "a ground ring over the plane");
            const auto own = pieces.find(glyph->feature);
            if (n == 2) {
                QVERIFY2(own == pieces.end(), "O1 has a stem or a body over the plane");
                continue;
            }
            QVERIFY2(own != pieces.end(), kNodes[n].name);
            QCOMPARE(own->second.size(), std::size_t(1)); // the body alone: no stem
            QVERIFY2(own->second[0].segment.caps == kBodyCaps, kNodes[n].name);
            QVERIFY2((own->second[0].a - bottom).length() <= kFloatBudget &&
                         (own->second[0].b - rim).length() <= kFloatBudget,
                     qPrintable(QStringLiteral("%1's body does not run from its invert to its rim")
                                    .arg(QLatin1String(kNodes[n].name))));
        }
        // C2 runs from J2's invert to O1's.
        const Vec3d from = worldAt(*m_frame, kNodes[1], kInverts[1] + kHalfDepth);
        const Vec3d to = worldAt(*m_frame, kNodes[2], kInverts[2] + kHalfDepth);
        bool c2 = false;
        for (const auto &[feature, list] : pieces)
            if (network->features[feature].kind == NetworkFeature::Link &&
                !walk(list, from, to).empty())
                c2 = true;
        QVERIFY2(c2, "C2 does not run from J2's invert to O1's");
        // Nothing under the plane.
        for (const auto &[feature, list] : pieces)
            for (const Piece &piece : list)
                QVERIFY2(heightOf(*m_frame, piece.a) >= 8.0 - kFloatBudget &&
                             heightOf(*m_frame, piece.b) >= 8.0 - kFloatBudget,
                         "a piece under the plane");
        for (const PlacedMarker &marker : markers)
            QVERIFY2(heightOf(*m_frame, marker.position) >= 8.0 - kFloatBudget,
                     "a glyph under the plane");
    }
    // On surface: flat on the plane as 2D draws it (the plane's default, At inverts, stands it
    // up).
    const auto flat = buildNetworkSnapshot(*m_layer, *m_frame, &field, NetworkPlacement::OnSurface);
    QVERIFY(!flat->elevated && flat->onTop);
    const std::vector<PlacedMarker> flatMarkers = markersOf(*flat);
    for (const Place &node : kNodes)
        QVERIFY2(markerAt(flatMarkers, worldAt(*m_frame, node, 8.0)), node.name);
    // Exaggeration 3 about the datum: J1's invert (10 m) at 14, its rim (13 m) at 23; O1 stays.
    field.setRelief(3.0, 8.0);
    const auto tall = buildNetworkSnapshot(*m_layer, *m_frame, &field);
    const std::vector<PlacedMarker> tallMarkers = markersOf(*tall);
    const PlacedMarker *j1 = markerAt(tallMarkers, worldAt(*m_frame, kNodes[0], 23.0));
    QVERIFY2(j1, "J1's glyph is not on its exaggerated rim");
    const auto tallPieces = piecesByFeature(*tall);
    const auto body = tallPieces.find(j1->feature);
    QVERIFY(body != tallPieces.end());
    QVERIFY((body->second[0].a - worldAt(*m_frame, kNodes[0], 14.0)).length() <= kFloatBudget);
    QVERIFY2(markerAt(tallMarkers, worldAt(*m_frame, kNodes[2], 8.0)), "O1 left the datum");
}

void TestSceneNetwork::nodesStandOnTheMeshBed()
{
    // Datum: without a terrain, a 2D mesh's bed is the ground. A 15 m bed under J2 alone and the
    // datum at the lowest of the bed and the inverts (8 m): J2's glyph stands on the bed with a
    // stem down to its rim (12 m) and its body under that; J1, outside the mesh, has no ground:
    // its glyph on its rim (13 m), no stem. On surface flattens the network onto the bed and the
    // plane, as it does onto a terrain.
    const CanvasBoxBed bed(*m_frame, 15.0,
                           QRectF(kNodes[1].x - 20.0, kNodes[1].y - 20.0, 40.0, 40.0));
    HeightField field;
    field.setMeshBed(&bed);
    QCOMPARE(field.kind(), HeightField::SurfaceKind::Mesh);
    field.setRelief(1.0, 8.0);
    const auto network = buildNetworkSnapshot(*m_layer, *m_frame, &field);
    QVERIFY(network->elevated);
    QVERIFY(!network->onTop);
    const auto pieces = piecesByFeature(*network);
    const std::vector<PlacedMarker> markers = markersOf(*network);

    const Vec3d j2Top = worldAt(*m_frame, kNodes[1], 15.0);
    const Vec3d j2Rim = worldAt(*m_frame, kNodes[1], 12.0);
    const PlacedMarker *j2 = markerAt(markers, j2Top);
    QVERIFY2(j2, "J2's glyph is not on the bed");
    const auto j2Pieces = pieces.find(j2->feature);
    QVERIFY(j2Pieces != pieces.end());
    std::vector<Piece> bodies;
    std::vector<Piece> lines;
    for (const Piece &piece : j2Pieces->second)
        (piece.segment.caps == kBodyCaps ? bodies : lines).push_back(piece);
    QCOMPARE(bodies.size(), std::size_t(1));
    QVERIFY((bodies[0].a - worldAt(*m_frame, kNodes[1], 9.0)).length() <= kFloatBudget &&
            (bodies[0].b - j2Rim).length() <= kFloatBudget);
    QVERIFY2(!walk(lines, j2Top, j2Rim).empty(), "J2's stem does not run from the bed to its rim");

    const PlacedMarker *j1 = markerAt(markers, worldAt(*m_frame, kNodes[0], 13.0));
    QVERIFY2(j1, "J1's glyph is not on its rim");
    QCOMPARE(j1->marker.ground, 0.0f);
    const auto j1Pieces = pieces.find(j1->feature);
    QVERIFY(j1Pieces != pieces.end());
    QCOMPARE(j1Pieces->second.size(), std::size_t(1)); // the body alone
    QVERIFY(j1Pieces->second[0].segment.caps == kBodyCaps);

    // On surface (a mesh bed's default): draped on the bed, and on the plane beside it.
    {
        const auto flat =
            buildNetworkSnapshot(*m_layer, *m_frame, &field, NetworkPlacement::OnSurface);
        QVERIFY(!flat->elevated && flat->onTop);
        const std::vector<PlacedMarker> flatMarkers = markersOf(*flat);
        QVERIFY2(markerAt(flatMarkers, j2Top), "On surface: J2 is not on the bed");
        QVERIFY2(markerAt(flatMarkers, worldAt(*m_frame, kNodes[0], 8.0)),
                 "On surface: J1 is not on the plane");
    }
}

void TestSceneNetwork::picksThroughTheMeshBed()
{
    // Datum: the mesh bed hides the network as a terrain does. Over a 30 m bed, tilted 45 degrees,
    // the pixel of C2's middle on its axis (9 m, under the bed) picks C2 there, hidden, though the
    // bed under that pixel lies 20 m away; J1's glyph on the bed picks J1, not hidden.
    const CanvasBoxBed bed(*m_frame, 30.0,
                           QRectF(kNodes[0].x - 5000.0, kNodes[0].y - 5000.0, 10000.0, 10000.0));
    HeightField field;
    field.setMeshBed(&bed);
    field.setRelief(1.0, 8.0);
    const auto network = buildNetworkSnapshot(*m_layer, *m_frame, &field);
    QVERIFY(network->elevated && !network->onTop);
    const Place middle = {"C2", 0.5 * (kNodes[1].x + kNodes[2].x), kNodes[1].y};
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Perspective);
    camera.lookAt(worldAt(*m_frame, middle, 30.0), 400.0, 0.0, 45.0);
    const CameraView view = camera.view();

    const Vec3d c2 = worldAt(*m_frame, middle, 9.0);
    const std::optional<QPointF> c2Pixel = view.pixelAt(c2);
    QVERIFY(c2Pixel);
    Vec3d origin;
    Vec3d direction;
    view.rayAt(*c2Pixel, origin, direction);
    const std::optional<Vec3d> ground = field.hit(*m_frame, origin, direction);
    QVERIFY(ground);
    QVERIFY2((*ground - c2).length() > 20.0, "the bed under the pixel is the pipe's point");
    const std::optional<NetworkPick> pipe = pickNetwork(*network, view, *c2Pixel, *m_frame, &field);
    QVERIFY2(pipe, "nothing picked at C2's pixel");
    QCOMPARE(network->features[pipe->feature].kind, NetworkFeature::Link);
    QVERIFY((pipe->world - c2).length() < 0.05);
    QVERIFY2(pipe->hidden, "C2 is not hidden under the bed");

    const Vec3d j1 = worldAt(*m_frame, kNodes[0], 30.0);
    const std::optional<QPointF> j1Pixel = view.pixelAt(j1);
    QVERIFY(j1Pixel);
    const std::optional<NetworkPick> node =
        pickNetwork(*network, view, *j1Pixel + QPointF(1.0, 1.0), *m_frame, &field);
    QVERIFY2(node, "nothing picked at J1's glyph");
    QCOMPARE(network->features[node->feature].kind, NetworkFeature::Node);
    QVERIFY(!node->hidden);
}

void TestSceneNetwork::linksRunAtTheirInverts()
{
    // R1: a link runs from its from-node's invert plus its inlet offset to its to-node's invert
    // plus its outlet offset (every offset is 0 in scene_network.inp), downhill along its length;
    // C1's bend is halfway along it. R3: exaggeration about the base scales the heights. P4.4: on
    // its axis, half its full depth (1 m) over that line, as a tube of that diameter.
    constexpr double kHalfDepth = 0.5;
    PlateauHeights plateau;
    HeightField field;
    field.setProvider(&plateau);
    struct Run {
        Place from;
        Place to;
        double up;
        double down;
    };
    const Run runs[] = {{kNodes[0], kNodes[1], 10.0 + kHalfDepth, 9.0 + kHalfDepth},
                        {kNodes[1], kNodes[2], 9.0 + kHalfDepth, 8.0 + kHalfDepth},
                        {kNodes[3], kNodes[0], 11.0 + kHalfDepth, 10.0 + kHalfDepth}};
    for (const double exaggeration : {1.0, 2.0}) {
        field.setRelief(exaggeration, 0.0);
        const auto network = buildNetworkSnapshot(*m_layer, *m_frame, &field);
        const auto pieces = piecesByFeature(*network);
        int found = 0;
        for (const Run &run : runs) {
            const double up = run.up * exaggeration;
            const double down = run.down * exaggeration;
            const Vec3d from = worldAt(*m_frame, run.from, up);
            const Vec3d to = worldAt(*m_frame, run.to, down);
            for (const auto &[feature, list] : pieces) {
                if (network->features[feature].kind != NetworkFeature::Link)
                    continue;
                const std::vector<Vec3d> passed = walk(list, from, to);
                if (passed.empty())
                    continue;
                ++found;
                for (const Piece &piece : list)
                    QCOMPARE(piece.segment.tube, 1.0f);
                double last = up;
                for (const Vec3d &p : passed) {
                    const double h = GeoFrame::geodeticFromEcef(p).height;
                    QVERIFY2(h <= last + 1e-3 && h >= down - 1e-3,
                             qPrintable(QStringLiteral("%1 m after %2 m").arg(h).arg(last)));
                    last = h;
                }
                if (&run == &runs[0]) {
                    const Vec3d bend = worldAt(*m_frame, kBend, (9.5 + kHalfDepth) * exaggeration);
                    QVERIFY2(std::any_of(passed.cbegin(), passed.cend(),
                                         [&](const Vec3d &v) {
                                             return (v - bend).length() <= kFloatBudget;
                                         }),
                             "C1 does not pass its bend halfway down");
                }
            }
        }
        QVERIFY2(found == 3, qPrintable(QStringLiteral("%1 of 3 links at their inverts, x%2")
                                            .arg(found)
                                            .arg(exaggeration)));
        // The glyphs stand on the exaggerated surface.
        for (const PlacedMarker &m : markersOf(*network))
            QVERIFY(std::abs(GeoFrame::geodeticFromEcef(m.position).height -
                             1000.0 * exaggeration) < 0.01);
    }
    // Without a terrain the links are flat lines on the surface (D14).
    const auto flat = buildNetworkSnapshot(*m_layer, *m_frame, nullptr);
    for (const NetworkChunk &chunk : flat->chunks)
        for (const NetworkSegment &segment : chunk.segments)
            QCOMPARE(segment.tube, 0.0f);
}

void TestSceneNetwork::usUnitsBecomeMeters()
{
    // The engine's lengths are project units: in a CFS copy of the fixture J1's invert is 10 ft,
    // so its body stands 3.048 m over the ellipsoid.
    QFile source(fixture(QStringLiteral("scene_network.inp")));
    QVERIFY(source.open(QIODevice::ReadOnly | QIODevice::Text));
    QByteArray text = source.readAll();
    QVERIFY(text.contains("FLOW_UNITS CMS"));
    text.replace("FLOW_UNITS CMS", "FLOW_UNITS CFS");
    const QString path = outputDir() + QStringLiteral("/scene_network_cfs.inp");
    QFile copy(path);
    QVERIFY(copy.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    QVERIFY(copy.write(text) == text.size());
    copy.close();

    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, path, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    PlateauHeights plateau;
    HeightField field;
    field.setProvider(&plateau);
    const auto network = buildNetworkSnapshot(*layer, *m_frame, &field);
    QVERIFY(network->elevated);
    const auto pieces = piecesByFeature(*network);
    const std::vector<PlacedMarker> markers = markersOf(*network);
    const Vec3d top = worldAt(*m_frame, kNodes[0], 1000.0);
    const PlacedMarker *glyph = markerAt(markers, top);
    QVERIFY(glyph);
    const auto stem = pieces.find(glyph->feature);
    QVERIFY(stem != pieces.end());
    const Vec3d invert = worldAt(*m_frame, kNodes[0], 10.0 * 0.3048);
    QVERIFY2(std::any_of(stem->second.cbegin(), stem->second.cend(),
                         [&](const Piece &piece) {
                             return piece.segment.caps == kBodyCaps &&
                                    (piece.a - invert).length() <= kFloatBudget;
                         }),
             "J1's body does not stand at 10 ft");
    // C2's 1 ft diameter, in meters.
    int tubes = 0;
    for (const auto &[feature, list] : pieces)
        if (network->features[feature].kind == NetworkFeature::Link)
            for (const Piece &piece : list) {
                QCOMPARE(piece.segment.tube, float(0.3048));
                ++tubes;
            }
    QVERIFY(tubes > 0);
}

void TestSceneNetwork::buriedPipesAreGhosted()
{
    // D9, R5, R18; owner 2026-12-12: with a terrain, what the ground hides draws at alpha 1 - the
    // ground opacity: nothing at full opacity, 0.6 at the document's default 0.4, whole at none;
    // the ground itself stays solid at every opacity (the plain render's pixel is the same). A
    // pipe above the ground draws whole. C2's middle is straight under the camera, so its pixel is
    // the view's center whatever its depth. The conduits are drawn 8 px wide so the pixel is fully
    // covered.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const SWMMElementSymbol symbol = m_layer->conduitSymbol();
    SWMMElementSymbol wide = symbol;
    wide.size = 4.0;
    m_layer->setConduitSymbol(wide);
    const Place middle = {"C2", 0.5 * (kNodes[1].x + kNodes[2].x), kNodes[1].y};

    struct Case {
        float ground;
        double opacity;
        double alpha;
        const char *name;
    };
    const Case cases[] = {{1000.0f, 1.0, 0.0, "ghost_hidden"},
                          {1000.0f, 0.4, 0.6, "ghost_default"}, // R18 (2026-12-07): 0.3 -> 0.6
                          {1000.0f, 0.0, 1.0, "ghost_clear"},
                          {0.0f, 1.0, 1.0, "above_ground"}};
    QColor solidGround; // the plain render's pixel on the plateau, the same at every opacity
    for (const Case &c : cases) {
        PlateauHeights plateau(c.ground);
        HeightField field;
        field.setProvider(&plateau);
        const auto network = buildNetworkSnapshot(*m_layer, *m_frame, &field);
        QVERIFY(network->elevated);
        const QColor color = linkColor(*network);
        QVERIFY(color.isValid());

        SceneCameraModel camera;
        camera.setFrame(m_frame.get());
        camera.setViewportSize({400, 300});
        camera.setMode(Mode::Plan);
        camera.lookAt(worldAt(*m_frame, middle, c.ground), 600.0, 0.0, 0.0);
        GlobeRenderer::FrameInput input = inputFor(camera);
        input.opacity = c.opacity;
        const std::optional<QPointF> at = camera.pixelAt(worldAt(*m_frame, middle, 8.5));
        QVERIFY(at);
        const QPoint pixel(int(std::floor(at->x())), int(std::floor(at->y())));

        GlobeRenderer plain;
        plain.setHeightProvider(&plateau);
        const QImage without = drawOffscreen(*device.rhi, plain, input);
        QVERIFY(!without.isNull());
        without.save(outputDir() + QStringLiteral("/%1_without.png").arg(QLatin1String(c.name)));
        GlobeRenderer renderer;
        renderer.setHeightProvider(&plateau);
        auto ownedPass = std::make_unique<NetworkPass>();
        NetworkPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setNetwork(network);
        const QImage with = drawOffscreen(*device.rhi, renderer, input);
        QVERIFY(!with.isNull());
        with.save(outputDir() + QStringLiteral("/%1.png").arg(QLatin1String(c.name)));

        const QColor background = without.pixelColor(pixel);
        if (c.ground > 0.0f) {
            if (!solidGround.isValid())
                solidGround = background;
            QVERIFY2(colorDistance(background, solidGround) <= 2,
                     qPrintable(QStringLiteral("%1: the ground is %2 at opacity %3, %4 before")
                                    .arg(QLatin1String(c.name), background.name())
                                    .arg(c.opacity)
                                    .arg(solidGround.name())));
        }
        QColor seen = color;
        seen.setAlphaF(float(color.alphaF() * c.alpha));
        QVERIFY2(colorDistance(background, color) > 40, "the conduit color matches the ground");
        // P4.8 (R27): the link is a solid in the network's layer, its casing outside its edge,
        // so what the surface hides is its paint alone at the ghost alpha.
        QVERIFY2(colorDistance(with.pixelColor(pixel), over(seen, background)) <= 8,
                 qPrintable(QStringLiteral("%1: %2, expected %3 over %4")
                                .arg(QLatin1String(c.name), with.pixelColor(pixel).name(),
                                     seen.name(QColor::HexArgb), background.name())));
    }
    m_layer->setConduitSymbol(symbol);
}

void TestSceneNetwork::glyphsOnTheTerrainAreWhole()
{
    // R6: a glyph on the terrain is depth-tested with a slope-scaled bias, so in a view tilted 60
    // degrees the surface under its near half (screen down) does not cut it. R39: the glyph is
    // the Glyph ground marker (the default is the ring, groundRingsLieFlatOnTheTerrain).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const SWMMElementSymbol junction = m_layer->junctionSymbol();
    const auto restore = qScopeGuard([&] { m_layer->setJunctionSymbol(junction); });
    SWMMElementSymbol glyphStyle = junction;
    glyphStyle.groundMarker = SWMMElementSymbol::GroundMarker::Glyph;
    m_layer->setJunctionSymbol(glyphStyle);
    PlateauHeights plateau;
    HeightField field;
    field.setProvider(&plateau);
    const auto network = buildNetworkSnapshot(*m_layer, *m_frame, &field);
    QVERIFY(network->elevated);
    const Vec3d j1 = worldAt(*m_frame, kNodes[0], 1000.0);
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Perspective);
    camera.lookAt(j1, 600.0, 0.0, 60.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    const std::optional<QPointF> at = camera.pixelAt(j1);
    QVERIFY(at);

    GlobeRenderer plain;
    plain.setHeightProvider(&plateau);
    const QImage without = drawOffscreen(*device.rhi, plain, input);
    QVERIFY(!without.isNull());
    without.save(outputDir() + QStringLiteral("/glyph_tilted_without.png"));
    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(network);
    const QImage with = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!with.isNull());
    with.save(outputDir() + QStringLiteral("/glyph_tilted.png"));

    const QColor fill = m_layer->junctionSymbol().fillColor;
    const double size = m_layer->junctionSymbol().size;
    QVERIFY(size >= 6.0);
    for (const double down : {0.0, 0.3 * size}) {
        const QPoint pixel(int(std::floor(at->x())), int(std::floor(at->y() + down)));
        const QColor background = without.pixelColor(pixel);
        QVERIFY2(colorDistance(background, fill) > 40, "the junction color matches the ground");
        QVERIFY2(colorDistance(with.pixelColor(pixel), over(fill, background)) <= 8,
                 qPrintable(QStringLiteral("%1 px below J1's center: %2")
                                .arg(down)
                                .arg(with.pixelColor(pixel).name())));
    }
    // The terrain near the eye is drawn and hides what is under it: J2's stem 100 m down is
    // ghosted (J1's column also carries SU1's stem).
    const std::optional<QPointF> stem = camera.pixelAt(worldAt(*m_frame, kNodes[1], 900.0));
    QVERIFY(stem);
    const QPoint stemPixel(int(std::floor(stem->x())), int(std::floor(stem->y())));
    QColor ghost = fill;
    ghost.setAlphaF(float(fill.alphaF() * (1.0 - input.opacity))); // owner 2026-12-12
    // P4.8 (R27): the stem is in the network's layer, its casing outside its edge.
    QVERIFY2(
        colorDistance(with.pixelColor(stemPixel), over(ghost, without.pixelColor(stemPixel))) <= 8,
        qPrintable(QStringLiteral("J2's stem: %1, expected %2 over %3")
                       .arg(with.pixelColor(stemPixel).name(), ghost.name(QColor::HexArgb),
                            without.pixelColor(stemPixel).name())));
}

void TestSceneNetwork::picksWhatIsDrawnUnderThePixel()
{
    // R10 (owner, 2026-12-07: "CPU pick"): over a 30 m plateau, tilted 45 degrees, the pixel of
    // C2's middle on its axis (9 m, under the ground) picks C2 there, though the terrain under
    // that pixel lies 20 m away; J1's glyph picks J1; an empty corner picks nothing.
    PlateauHeights plateau(30.0f);
    HeightField field;
    field.setProvider(&plateau);
    const auto network = buildNetworkSnapshot(*m_layer, *m_frame, &field);
    QVERIFY(network->elevated);
    const Place middle = {"C2", 0.5 * (kNodes[1].x + kNodes[2].x), kNodes[1].y};
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Perspective);
    camera.lookAt(worldAt(*m_frame, middle, 30.0), 400.0, 0.0, 45.0);
    const CameraView view = camera.view();

    const Vec3d c2 = worldAt(*m_frame, middle, 9.0);
    const std::optional<QPointF> c2Pixel = view.pixelAt(c2);
    QVERIFY(c2Pixel);
    QVERIFY(QRectF(0, 0, 400, 300).contains(*c2Pixel));
    Vec3d origin;
    Vec3d direction;
    view.rayAt(*c2Pixel, origin, direction);
    const std::optional<Vec3d> ground = field.hit(*m_frame, origin, direction);
    QVERIFY(ground);
    QVERIFY2((*ground - c2).length() > 20.0, "the terrain under the pixel is the pipe's point");
    const std::optional<NetworkPick> pipe = pickNetwork(*network, view, *c2Pixel, *m_frame, &field);
    QVERIFY2(pipe, "nothing picked at C2's pixel");
    QCOMPARE(network->features[pipe->feature].kind, NetworkFeature::Link);
    QVERIFY2((pipe->world - c2).length() < 0.05,
             qPrintable(QStringLiteral("%1 m from C2's middle").arg((pipe->world - c2).length())));
    QVERIFY(pipe->hidden);

    const Vec3d j1 = worldAt(*m_frame, kNodes[0], 30.0);
    const std::optional<QPointF> j1Pixel = view.pixelAt(j1);
    QVERIFY(j1Pixel);
    const std::optional<NetworkPick> node =
        pickNetwork(*network, view, *j1Pixel + QPointF(1.0, 1.0), *m_frame, &field);
    QVERIFY2(node, "nothing picked at J1's glyph");
    QCOMPARE(network->features[node->feature].kind, NetworkFeature::Node);
    QVERIFY((node->world - j1).length() < 0.05);
    QVERIFY(!node->hidden);

    QVERIFY(!pickNetwork(*network, view, QPointF(2.0, 2.0), *m_frame, &field));

    // Beyond the horizon nothing is picked, though J1's glyph projects under the pixel.
    camera.lookAt(-j1, 2.0e7, 0.0, 0.0);
    const CameraView far = camera.view();
    const std::optional<QPointF> farPixel = far.pixelAt(j1);
    QVERIFY(farPixel);
    QVERIFY(!pickNetwork(*network, far, *farPixel, *m_frame, &field));
}

void TestSceneNetwork::tubesAreAsWideAsTheirDepth()
{
    // P4.4: C2 (1 m across) seen from straight above, close enough that its diameter spans about
    // 24 px, is a tube that wide, its edge darker than its axis; without a terrain C2 keeps its
    // symbol's width. The ground is 0 m, so the pipes (8 to 11 m) are above it, not ghosted.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const Place middle = {"C2", 0.5 * (kNodes[1].x + kNodes[2].x), kNodes[1].y};
    PlateauHeights plateau(0.0f);
    HeightField field;
    field.setProvider(&plateau);

    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldAt(*m_frame, middle, 0.0), 20.0, 0.0, 0.0);
    const Vec3d axis = worldAt(*m_frame, middle, 9.0);
    const std::optional<QPointF> at = camera.pixelAt(axis);
    QVERIFY(at);
    const double expected = camera.view().pixelsPerUnitAt(1.0); // Orthographic: any distance.
    QVERIFY2(expected > 16.0 && expected < 40.0, qPrintable(QString::number(expected)));
    const QPoint pixel(int(std::floor(at->x())), int(std::floor(at->y())));

    const auto draw = [&](const HeightField *heights, const char *name) {
        GlobeRenderer renderer;
        renderer.setHeightProvider(&plateau);
        auto ownedPass = std::make_unique<NetworkPass>();
        NetworkPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setNetwork(buildNetworkSnapshot(*m_layer, *m_frame, heights));
        GlobeRenderer::FrameInput input = inputFor(camera);
        const QImage image = drawOffscreen(*device.rhi, renderer, input);
        image.save(outputDir() + QStringLiteral("/%1.png").arg(QLatin1String(name)));
        return image;
    };
    GlobeRenderer plain;
    plain.setHeightProvider(&plateau);
    const QImage without = drawOffscreen(*device.rhi, plain, inputFor(camera));
    QVERIFY(!without.isNull());
    without.save(outputDir() + QStringLiteral("/tube_without.png"));
    // The run of pixels across C2 (north-south through its middle) that differ from the ground:
    // the tube and its R19 casing on each side.
    const auto across = [&](const QImage &image, std::vector<QColor> &run) {
        run.clear();
        for (int y = 0; y < image.height(); ++y)
            if (colorDistance(image.pixelColor(pixel.x(), y), without.pixelColor(pixel.x(), y)) >
                12)
                run.push_back(image.pixelColor(pixel.x(), y));
        return int(run.size());
    };

    std::vector<QColor> run;
    const QImage tube = draw(&field, "tube");
    QVERIFY(!tube.isNull());
    const int width = across(tube, run);
    QVERIFY2(
        std::abs(width - expected - 2.0 * NetworkPass::kContrastCasingWidth) <= 2.5,
        qPrintable(QStringLiteral("%1 px across, the diameter spans %2").arg(width).arg(expected)));
    // R30: the tube is lit by the sun (default north-west, 45 degrees up) with a headlight share:
    // the edge in its shade (south) is much darker than the axis, and even the lit edge (north)
    // is darker than the axis, so the tube reads as round.
    const auto lightness = [](const QColor &c) { return c.red() + c.green() + c.blue(); };
    const QColor center = tube.pixelColor(pixel);
    const QColor north = run[std::size_t(std::max(1, width / 8))];
    const QColor south = run[std::size_t(width - 1 - std::max(1, width / 8))];
    QVERIFY2(lightness(south) + 30 < lightness(center),
             qPrintable(QStringLiteral("south edge %1, axis %2").arg(south.name(), center.name())));
    QVERIFY2(lightness(north) < lightness(center),
             qPrintable(QStringLiteral("north edge %1, axis %2").arg(north.name(), center.name())));

    const QImage flat = draw(nullptr, "tube_no_terrain");
    QVERIFY(!flat.isNull());
    const double symbolWidth = std::max(3.0, 2.0 * m_layer->conduitSymbol().size); // R20
    const int flatWidth = across(flat, run);
    QVERIFY2(flatWidth > 0 && flatWidth <= symbolWidth + 3.0,
             qPrintable(QStringLiteral("%1 px across without a terrain").arg(flatWidth)));
}

void TestSceneNetwork::brightnessScalesTheSunlitTube()
{
    // R38 (owner 2026-12-08: the sun's brightness): C2's tube, lit by the sun (R30, whatever the
    // terrain's hillshade), is 0.8 times as bright on its axis at 80 %, with the hillshade on or
    // off.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const Place middle = {"C2", 0.5 * (kNodes[1].x + kNodes[2].x), kNodes[1].y};
    PlateauHeights plateau(0.0f);
    HeightField field;
    field.setProvider(&plateau);
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldAt(*m_frame, middle, 0.0), 20.0, 0.0, 0.0);
    const std::optional<QPointF> at = camera.pixelAt(worldAt(*m_frame, middle, 9.0));
    QVERIFY(at);
    const QPoint pixel(int(std::floor(at->x())), int(std::floor(at->y())));
    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(buildNetworkSnapshot(*m_layer, *m_frame, &field));
    const auto axisColor = [&](bool hillshade, double brightness) {
        GlobeRenderer::FrameInput input = inputFor(camera);
        input.hillshade = hillshade;
        input.sunBrightness = brightness;
        const QImage image = drawOffscreen(*device.rhi, renderer, input);
        image.save(outputDir() + QStringLiteral("/tube_brightness_%1_%2.png")
                                     .arg(hillshade)
                                     .arg(int(std::lround(brightness * 100.0))));
        return image.pixelColor(pixel);
    };
    for (const bool hillshade : {true, false}) {
        const QColor full = axisColor(hillshade, 1.0);
        const QColor dim = axisColor(hillshade, 0.8);
        const QString report = QStringLiteral("hillshade %1: at 100 % %2, at 80 % %3")
                                   .arg(hillshade)
                                   .arg(full.name(), dim.name());
        QVERIFY2(full.red() + full.green() + full.blue() > 150, qPrintable(report));
        for (const auto channel : {&QColor::red, &QColor::green, &QColor::blue})
            QVERIFY2(std::abs((dim.*channel)() - 0.8 * (full.*channel)()) <= 3.0,
                     qPrintable(report));
    }
}

void TestSceneNetwork::groundRingsMarkTheNodesOnTheTerrain()
{
    // R39 (owner 2026-12-08: "I dont like the dot as a signifier for the node intersection point
    // with the terrain. Can something low profile and more illustrative be used. I also want the
    // symbology for that indicator to be configurable."): with a terrain, where a node meets the
    // ground is a ring lying on it, in the type's shape, styled by the type's ground marker.
    // Glyph keeps the screen-facing glyph; hidden draws none; without a terrain the 2D glyph
    // stays.
    using GroundMarker = SWMMElementSymbol::GroundMarker;
    const SWMMElementSymbol junction = m_layer->junctionSymbol();
    const SWMMElementSymbol storage = m_layer->storageSymbol();
    const auto restore = qScopeGuard([&] {
        m_layer->setJunctionSymbol(junction);
        m_layer->setStorageSymbol(storage);
    });
    // The defaults: a 16 px ring, 2 px, in the type's color; its fill a quarter of that color.
    for (const SWMMElementSymbol &s : {junction, m_layer->outfallSymbol(), storage,
                                       m_layer->dividerSymbol(), m_layer->inletJunctionSymbol()}) {
        QVERIFY(s.showGroundMarker);
        QCOMPARE(int(s.groundMarker), int(GroundMarker::Ring));
        QCOMPARE(s.groundSize, 16.0);
        QCOMPARE(s.groundOutlineWidth, 2.0);
        QCOMPARE(s.groundOpacity, 1.0);
        QCOMPARE(s.groundOutlineColor.rgba(), s.fillColor.rgba());
        QCOMPARE(s.groundFillColor.rgb(), s.fillColor.rgb());
        QCOMPARE(s.groundFillColor.alpha(), 64);
    }
    // A virtual junction is a break point in a pipe, not a manhole: no cover, its glyph.
    QCOMPARE(int(m_layer->virtualJunctionSymbol().groundMarker), int(GroundMarker::Glyph));

    PlateauHeights plateau;
    HeightField field;
    field.setProvider(&plateau);
    const Vec3d j1 = worldAt(*m_frame, kNodes[0], 1000.0);
    const Vec3d su1 = worldAt(*m_frame, kNodes[3], 1000.0);
    SWMMElementSymbol styled = junction;
    styled.groundSize = 30.0;
    styled.groundFillColor = QColor(10, 20, 30, 40);
    styled.groundOutlineColor = QColor(200, 100, 50);
    styled.groundOutlineWidth = 3.0;
    styled.groundOpacity = 0.5;
    m_layer->setJunctionSymbol(styled);
    const auto network = buildNetworkSnapshot(*m_layer, *m_frame, &field);
    QVERIFY(network->elevated);
    const std::vector<PlacedMarker> markers = markersOf(*network);
    const PlacedMarker *ring = markerAt(markers, j1);
    QVERIFY(ring);
    QCOMPARE(ring->marker.ground, 1.0f);
    QCOMPARE(ring->marker.size, 30.0f);
    QCOMPARE(ring->marker.outlineWidth, 3.0f);
    QCOMPARE(unpack(ring->marker.outline), QColor(200, 100, 50, 128)); // half opacity
    QCOMPARE(unpack(ring->marker.fill), QColor(10, 20, 30, 20));
    QCOMPARE(int(ring->marker.shape), int(junction.markerShape));
    // The storage unit's ring is its square.
    const PlacedMarker *square = markerAt(markers, su1);
    QVERIFY(square);
    QCOMPARE(square->marker.ground, 1.0f);
    QCOMPARE(int(square->marker.shape), int(storage.markerShape));
    QCOMPARE(double(square->marker.size), storage.groundSize);

    // A click on the ring's rim, 14 px north of the node's center seen from above, names J1.
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(j1, 200.0, 0.0, 0.0);
    const CameraView view = camera.view();
    const std::optional<QPointF> center = view.pixelAt(j1);
    QVERIFY(center);
    const std::optional<NetworkPick> onRim =
        pickNetwork(*network, view, *center + QPointF(0.0, -14.0), *m_frame, &field);
    QVERIFY2(onRim, "nothing picked on J1's ring");
    QCOMPARE(featureName(*m_layer, network->features[onRim->feature]), QStringLiteral("J1"));

    // Glyph: today's screen-facing glyph.
    styled.groundMarker = GroundMarker::Glyph;
    m_layer->setJunctionSymbol(styled);
    const std::vector<PlacedMarker> glyphs =
        markersOf(*buildNetworkSnapshot(*m_layer, *m_frame, &field));
    const PlacedMarker *glyph = markerAt(glyphs, j1);
    QVERIFY(glyph);
    QCOMPARE(glyph->marker.ground, 0.0f);
    QCOMPARE(glyph->marker.size, float(std::max(junction.size, 8.0)));
    QCOMPARE(unpack(glyph->marker.fill), junction.fillColor.toRgb());

    // Hidden: no marker at J1; SU1 keeps its own.
    styled.groundMarker = GroundMarker::Ring;
    styled.showGroundMarker = false;
    m_layer->setJunctionSymbol(styled);
    const std::vector<PlacedMarker> hidden =
        markersOf(*buildNetworkSnapshot(*m_layer, *m_frame, &field));
    QVERIFY(!markerAt(hidden, j1));
    QVERIFY(markerAt(hidden, su1));

    // No terrain: the 2D glyph, whatever the ground marker.
    styled.showGroundMarker = true;
    m_layer->setJunctionSymbol(styled);
    const std::vector<PlacedMarker> flat = markersOf(*buildNetworkSnapshot(*m_layer, *m_frame));
    const PlacedMarker *plain = markerAt(flat, worldOf(*m_frame, kNodes[0]));
    QVERIFY(plain);
    QCOMPARE(plain->marker.ground, 0.0f);
    QCOMPARE(plain->marker.size, float(std::max(junction.size, 8.0)));
}

void TestSceneNetwork::groundRingsLieFlatOnTheTerrain()
{
    // R39: the ring lies in the ground plane. Seen 60 degrees off the zenith it is as wide as its
    // size and half as tall (cos 60), and hollow; seen from above it is round; the glyph faces the
    // screen, round at any tilt. Orthographic, so the size on screen does not depend on depth.
    using GroundMarker = SWMMElementSymbol::GroundMarker;
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const SWMMElementSymbol junction = m_layer->junctionSymbol();
    const auto restore = qScopeGuard([&] { m_layer->setJunctionSymbol(junction); });
    // A low plateau: the camera's range runs to the ellipsoid.
    constexpr float kGround = 30.0f;
    PlateauHeights plateau(kGround);
    HeightField field;
    field.setProvider(&plateau);
    const Vec3d j1 = worldAt(*m_frame, kNodes[0], kGround);
    constexpr double kSize = 48.0;
    constexpr double kOutline = 4.0;

    struct Case {
        const char *name;
        double tilt;
        GroundMarker style;
        double ratio; // height over width
    };
    const Case cases[] = {{"ground_ring_tilt60", 60.0, GroundMarker::Ring, 0.5},
                          {"ground_ring_plan", 0.0, GroundMarker::Ring, 1.0},
                          {"ground_glyph_tilt60", 60.0, GroundMarker::Glyph, 1.0}};
    for (const Case &c : cases) {
        SceneCameraModel camera;
        camera.setFrame(m_frame.get());
        camera.setViewportSize({400, 300});
        camera.setMode(Mode::Ortho);
        camera.lookAt(j1, 200.0, 0.0, c.tilt);
        const auto draw = [&](bool shown) {
            SWMMElementSymbol s = junction;
            s.size = kSize;
            s.showGroundMarker = shown;
            s.groundMarker = c.style;
            s.groundSize = kSize;
            s.groundFillColor = QColor(0, 0, 0, 0);
            s.groundOutlineColor = QColor(255, 0, 0);
            s.groundOutlineWidth = kOutline;
            m_layer->setJunctionSymbol(s);
            GlobeRenderer renderer;
            renderer.setHeightProvider(&plateau);
            auto ownedPass = std::make_unique<NetworkPass>();
            NetworkPass *pass = ownedPass.get();
            renderer.addPass(std::move(ownedPass));
            pass->setNetwork(buildNetworkSnapshot(*m_layer, *m_frame, &field));
            return drawOffscreen(*device.rhi, renderer, inputFor(camera));
        };
        const QImage without = draw(false);
        const QImage with = draw(true);
        QVERIFY(!without.isNull() && !with.isNull());
        with.save(outputDir() + QStringLiteral("/%1.png").arg(QLatin1String(c.name)));
        // Around J1 only: J2, 300 m east, wears the junctions' ring too.
        const std::optional<QPointF> at = camera.pixelAt(j1);
        const std::optional<QPointF> j2 = camera.pixelAt(worldAt(*m_frame, kNodes[1], kGround));
        QVERIFY(at && j2);
        QVERIFY2(std::abs(j2->x() - at->x()) > 2.0 * kSize, c.name);
        const QRect around =
            QRect(int(at->x() - kSize), int(at->y() - kSize), int(2.0 * kSize), int(2.0 * kSize))
                .intersected(with.rect());
        QRect box;
        for (int y = around.top(); y <= around.bottom(); ++y)
            for (int x = around.left(); x <= around.right(); ++x)
                if (colorDistance(with.pixelColor(x, y), without.pixelColor(x, y)) > 24)
                    box |= QRect(x, y, 1, 1);
        QVERIFY2(box.isValid(), c.name);
        // The size, the outline's outer half and the casing on each side.
        const double across = kSize + kOutline + 2.0 * NetworkPass::kContrastCasingWidth;
        const QString report = QStringLiteral("%1: %2 x %3 px")
                                   .arg(QLatin1String(c.name))
                                   .arg(box.width())
                                   .arg(box.height());
        QVERIFY2(std::abs(box.width() - across) <= 3.0, qPrintable(report));
        QVERIFY2(std::abs(double(box.height()) / box.width() - c.ratio) <= 0.08,
                 qPrintable(report));
        if (c.style == GroundMarker::Ring) {
            const QPoint middle = box.center();
            QVERIFY2(colorDistance(with.pixelColor(middle), without.pixelColor(middle)) <= 12,
                     qPrintable(report + QStringLiteral(": not hollow")));
        }
    }
}

void TestSceneNetwork::groundMarkerSurvivesTheProject()
{
    // R39: the ground marker is part of the type's symbol, saved with the layer's style in the
    // project (the kind renderers) and read back.
    using GroundMarker = SWMMElementSymbol::GroundMarker;
    QFile source(fixture(QStringLiteral("scene_network.inp")));
    QVERIFY(source.open(QIODevice::ReadOnly));
    const QString path = outputDir() + QStringLiteral("/scene_network_ground.inp");
    const QString oswp = outputDir() + QStringLiteral("/scene_network_ground.oswp");
    QFile::remove(path);
    QFile::remove(oswp);
    QVERIFY(source.copy(path));

    SWMMElementSymbol styled;
    QString error;
    {
        auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, path, nullptr);
        QList<QString> warnings, errors;
        QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
        styled = window->modelLayer()->junctionSymbol();
        styled.showGroundMarker = false;
        styled.groundMarker = GroundMarker::Glyph;
        styled.groundSize = 22.5;
        styled.groundFillColor = QColor(1, 2, 3, 4);
        styled.groundOutlineColor = QColor(250, 240, 230, 220);
        styled.groundOutlineWidth = 1.25;
        styled.groundOpacity = 0.4;
        window->modelLayer()->setJunctionSymbol(styled);
        QVERIFY2(ProjectSerializer::saveToFile(oswp, window.get(), &error), qPrintable(error));
    }
    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, path, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    QVERIFY(window->modelLayer()->junctionSymbol().showGroundMarker); // the default before
    QVERIFY2(ProjectSerializer::applyFromFile(oswp, window.get(), &error), qPrintable(error));
    const SWMMElementSymbol back = window->modelLayer()->junctionSymbol();
    QCOMPARE(back.showGroundMarker, false);
    QCOMPARE(int(back.groundMarker), int(GroundMarker::Glyph));
    QCOMPARE(back.groundSize, 22.5);
    QCOMPARE(back.groundFillColor.rgba(), styled.groundFillColor.rgba());
    QCOMPARE(back.groundOutlineColor.rgba(), styled.groundOutlineColor.rgba());
    QCOMPARE(back.groundOutlineWidth, 1.25);
    QCOMPARE(back.groundOpacity, 0.4);
    // The other types keep their defaults.
    QVERIFY(window->modelLayer()->storageSymbol().showGroundMarker);
}

void TestSceneNetwork::groundMarkerEditorEditsTheLayer()
{
    // R39: the model layer's symbol editor (the layer style dialog's kind tree mounts it) has a
    // "Ground marker (3D)" group for the node types only, live both ways with the layer.
    using GroundMarker = SWMMElementSymbol::GroundMarker;
    using openswmmvis::ui::ColorButton;
    using openswmmvis::ui::SwmmElementSymbolEditor;
    const SWMMElementSymbol junction = m_layer->junctionSymbol();
    const auto restore = qScopeGuard([&] { m_layer->setJunctionSymbol(junction); });
    SwmmElementSymbolEditor editor(
        m_layer->elementSymbolAdapter(QStringLiteral("model.junctions")));
    auto *group = editor.findChild<QGroupBox *>(QStringLiteral("groundMarkerGroup"));
    QVERIFY(group);
    QCOMPARE(group->title(), QStringLiteral("Ground marker (3D)"));
    QVERIFY(!group->isHidden());
    auto *show = editor.findChild<QCheckBox *>(QStringLiteral("groundMarkerShow"));
    auto *style = editor.findChild<QComboBox *>(QStringLiteral("groundMarkerStyle"));
    auto *size = editor.findChild<QDoubleSpinBox *>(QStringLiteral("groundMarkerSize"));
    auto *fill = editor.findChild<ColorButton *>(QStringLiteral("groundMarkerFill"));
    auto *outline = editor.findChild<ColorButton *>(QStringLiteral("groundMarkerOutline"));
    auto *width = editor.findChild<QDoubleSpinBox *>(QStringLiteral("groundMarkerOutlineWidth"));
    auto *opacity = editor.findChild<QSpinBox *>(QStringLiteral("groundMarkerOpacity"));
    QVERIFY(show && style && size && fill && outline && width && opacity);
    QVERIFY(group->isAncestorOf(show) && group->isAncestorOf(opacity));
    QCOMPARE(style->count(), 2);
    QCOMPARE(style->itemText(0), QStringLiteral("Ring"));
    QCOMPARE(style->itemText(1), QStringLiteral("Glyph"));
    QCOMPARE(size->suffix(), QStringLiteral(" px"));
    QCOMPARE(opacity->suffix(), QStringLiteral(" %"));
    QCOMPARE(opacity->maximum(), 100);

    // The layer's values.
    QVERIFY(show->isChecked());
    QCOMPARE(style->currentIndex(), 0);
    QCOMPARE(size->value(), junction.groundSize);
    QCOMPARE(fill->color().rgba(), junction.groundFillColor.rgba());
    QCOMPARE(outline->color().rgba(), junction.groundOutlineColor.rgba());
    QCOMPARE(width->value(), junction.groundOutlineWidth);
    QCOMPARE(opacity->value(), 100);

    // Edits reach the layer.
    size->setValue(24.0);
    QCOMPARE(m_layer->junctionSymbol().groundSize, 24.0);
    style->setCurrentIndex(1);
    QCOMPARE(int(m_layer->junctionSymbol().groundMarker), int(GroundMarker::Glyph));
    width->setValue(3.5);
    QCOMPARE(m_layer->junctionSymbol().groundOutlineWidth, 3.5);
    opacity->setValue(40);
    QCOMPARE(m_layer->junctionSymbol().groundOpacity, 0.4);
    fill->setColor(QColor(1, 2, 3, 4));
    QCOMPARE(m_layer->junctionSymbol().groundFillColor.rgba(), QColor(1, 2, 3, 4).rgba());
    outline->setColor(QColor(9, 8, 7));
    QCOMPARE(m_layer->junctionSymbol().groundOutlineColor.rgba(), QColor(9, 8, 7).rgba());
    show->setChecked(false);
    QVERIFY(!m_layer->junctionSymbol().showGroundMarker);

    // The layer's changes reach the editor.
    SWMMElementSymbol changed = m_layer->junctionSymbol();
    changed.groundSize = 30.0;
    changed.groundMarker = GroundMarker::Ring;
    m_layer->setJunctionSymbol(changed);
    QCOMPARE(size->value(), 30.0);
    QCOMPARE(style->currentIndex(), 0);

    // Links, areas, gages and inlet connectors meet no ground: no group.
    for (const char *id :
         {"model.conduits", "model.subcatchments", "model.raingages", "model.inletconnectors"}) {
        SwmmElementSymbolEditor other(m_layer->elementSymbolAdapter(QLatin1String(id)));
        auto *none = other.findChild<QGroupBox *>(QStringLiteral("groundMarkerGroup"));
        QVERIFY2(!none || none->isHidden(), id);
    }
    // Every node type has it.
    for (const char *id : {"model.outfalls", "model.storage", "model.dividers",
                           "model.virtualjunctions", "model.inletjunctions"}) {
        SwmmElementSymbolEditor other(m_layer->elementSymbolAdapter(QLatin1String(id)));
        auto *some = other.findChild<QGroupBox *>(QStringLiteral("groundMarkerGroup"));
        QVERIFY2(some && !some->isHidden(), id);
    }
}

void TestSceneNetwork::everyKindOffersOnlyItsControls()
{
    // Owner 2026-12-09 ("there appear to be inapplicable options for some model instance
    // layers, for example flow direction arrows for nodes"): the symbol editor offers each of the
    // 14 kinds only the controls its renderers read, in 2D and 3D alike. Links are lines in the
    // fill color, `size` wide, with arrows; outlets draw with the preferences' pen; areas have no
    // marker size; the inlet connector is a dashed line, outlineWidth wide, without features (no
    // labels); virtual and inlet junctions share the Junctions' labels.
    using openswmmvis::ui::ColorButton;
    using openswmmvis::ui::SwmmElementSymbolEditor;
    struct Expected {
        const char *id;
        bool fill, outlineColor, outlineWidth, size, labels, arrows, ground;
    };
    const Expected table[] = {
        {"model.junctions", true, true, true, true, true, false, true},
        {"model.outfalls", true, true, true, true, true, false, true},
        {"model.storage", true, true, true, true, true, false, true},
        {"model.dividers", true, true, true, true, true, false, true},
        {"model.virtualjunctions", true, true, true, true, false, false, true},
        {"model.inletjunctions", true, true, true, true, false, false, true},
        {"model.inletconnectors", true, false, true, false, false, false, false},
        {"model.conduits", true, false, false, true, true, true, false},
        {"model.pumps", true, false, false, true, true, true, false},
        {"model.orifices", true, false, false, true, true, true, false},
        {"model.weirs", true, false, false, true, true, true, false},
        {"model.outlets", false, false, false, false, true, true, false},
        {"model.subcatchments", true, true, true, false, true, false, false},
        {"model.raingages", true, true, true, true, true, false, false},
    };
    // A row of a QFormLayout is hidden with its label: the field widget reports hidden.
    const auto rowShown = [](QWidget *field) { return field && !field->isHidden(); };
    for (const Expected &e : table) {
        SwmmElementSymbolEditor editor(m_layer->elementSymbolAdapter(QLatin1String(e.id)));
        editor.show();
        auto *symbology = editor.findChild<QGroupBox *>(QStringLiteral("symbologyGroup"));
        auto *labels = editor.findChild<QGroupBox *>(QStringLiteral("labelsGroup"));
        auto *arrows = editor.findChild<QGroupBox *>(QStringLiteral("flowArrowsGroup"));
        auto *ground = editor.findChild<QGroupBox *>(QStringLiteral("groundMarkerGroup"));
        QVERIFY2(symbology && labels && arrows && ground, e.id);
        const QList<ColorButton *> colors = symbology->findChildren<ColorButton *>();
        const QList<QDoubleSpinBox *> spins = symbology->findChildren<QDoubleSpinBox *>();
        QCOMPARE(colors.size(), 2); // fill, outline
        QCOMPARE(spins.size(), 2);  // outline width, size
        QDoubleSpinBox *sizeSpin =
            symbology->findChild<QDoubleSpinBox *>(QStringLiteral("baseSymbolSize"));
        QVERIFY2(sizeSpin, e.id);
        QDoubleSpinBox *widthSpin = spins.at(0) == sizeSpin ? spins.at(1) : spins.at(0);
        QVERIFY2(rowShown(colors.at(0)) == e.fill, e.id);
        QVERIFY2(rowShown(colors.at(1)) == e.outlineColor, e.id);
        QVERIFY2(rowShown(widthSpin) == e.outlineWidth, e.id);
        QVERIFY2(rowShown(sizeSpin) == e.size, e.id);
        QVERIFY2(!symbology->isHidden() == (e.fill || e.outlineColor || e.outlineWidth || e.size),
                 e.id);
        QVERIFY2(!labels->isHidden() == e.labels, e.id);
        QVERIFY2(!arrows->isHidden() == e.arrows, e.id);
        QVERIFY2(!ground->isHidden() == e.ground, e.id);
        if (e.size) {
            // A link's size is its line width, and says so.
            auto *form = qobject_cast<QFormLayout *>(symbology->layout());
            QVERIFY2(form, e.id);
            auto *label = qobject_cast<QLabel *>(form->labelForField(sizeSpin));
            QVERIFY2(label, e.id);
            const bool link = e.arrows && e.fill;
            QCOMPARE(label->text(),
                     link ? QStringLiteral("&Line width:") : QStringLiteral("Si&ze:"));
        }
    }
}

void TestSceneNetwork::symbolEditsAnnounceTheirKind()
{
    // Owner 2026-12-09 ("the symbology options appear not to work for a lot of features" in 3D):
    // the kind symbol setters emitted only repaintRequested, which the 3D view does not watch for
    // a model layer; every symbol and arrow setter now emits kindSymbolChanged with the kind's
    // routing id, on which GlobeView rebuilds its network and labels, and its subcatchment drape
    // for the subcatchments only (owner: a symbol edit repaints no drape it does not change).
    QSignalSpy kind(m_layer, &SWMMModelLayer::kindSymbolChanged);
    QSignalSpy presentation(m_layer, &SWMMModelLayer::presentationChanged);
    QSignalSpy repaint(m_layer, &SWMMModelLayer::repaintRequested);
    const SWMMElementSymbol junction = m_layer->junctionSymbol();
    const SWMMElementSymbol conduit = m_layer->conduitSymbol();
    const SWMMElementSymbol subcatchment = m_layer->subcatchmentSymbol();
    const auto restore = qScopeGuard([&] {
        m_layer->setJunctionSymbol(junction);
        m_layer->setConduitSymbol(conduit);
        m_layer->setSubcatchmentSymbol(subcatchment);
    });
    SWMMElementSymbol edited = junction;
    edited.fillColor = QColor(10, 200, 30);
    m_layer->setJunctionSymbol(edited);
    QCOMPARE(kind.count(), 1);
    QCOMPARE(kind.last().at(0).toString(), QStringLiteral("model.junctions"));
    QCOMPARE(repaint.count(), 1);
    m_layer->setLinkArrowsEnabled(SWMMModelLayer::CatConduits, !conduit.showArrows);
    QCOMPARE(kind.count(), 2);
    QCOMPARE(kind.last().at(0).toString(), QStringLiteral("model.conduits"));
    m_layer->setLinkArrowColor(SWMMModelLayer::CatConduits, QColor(1, 2, 3));
    QCOMPARE(kind.count(), 3);
    // Through the editor's adapter, as the style dialog writes.
    m_layer->elementSymbolAdapter(QStringLiteral("model.conduits"))->setSize(7.5);
    QCOMPARE(m_layer->conduitSymbol().size, 7.5);
    QCOMPARE(kind.count(), 4);
    SWMMElementSymbol fill = subcatchment;
    fill.fillColor = QColor(230, 40, 40);
    m_layer->setSubcatchmentSymbol(fill);
    QCOMPARE(kind.count(), 5);
    QCOMPARE(kind.last().at(0).toString(), QStringLiteral("model.subcatchments"));
    // Not a presentation change: that one repaints the drape whatever changed.
    QCOMPARE(presentation.count(), 0);
}

namespace
{

/*! \brief R40: scene_network_surcharge.inp's nodes (EPSG:3857). */
constexpr Place kSurchargeNodes[] = {{"J1", 1161000.0, 7430000.0},
                                     {"J2", 1161300.0, 7430000.0},
                                     {"O1", 1161500.0, 7430000.0},
                                     {"O2", 1161400.0, 7430100.0},
                                     {"SU1", 1161000.0, 7430150.0}};
/// R40, owner 2026-12-12 (the cones show "when surcharged as is shown in the 1d profiles"): a
/// node's cone stands at or over the profile plot's flooding head, its invert + max depth +
/// surcharge depth: J1 10 + 3, J2 9 + 3, SU1 11 + 3. Meters (the fixture is CMS). The crowns the
/// engine's surcharge statistic uses (J1's 11.5 at C3's end, J2's 10.2 at W1's crest) no longer
/// count.
constexpr double kRimJ1 = 13.0;
constexpr double kRimJ2 = 12.0;
constexpr double kRimSU1 = 14.0;
constexpr double kFudge = 0.0001 * 0.3048; ///< SWMM's FUDGE, 0.0001 ft, in meters: the tolerance.

/*! \brief R40: scene_network_surcharge.inp copied to outputDir()/surcharge and run by the engine. */
struct SurchargeRun {
    QString inp;
    QString out;

    bool run()
    {
        const QString folder = outputDir() + QStringLiteral("/surcharge");
        if (!QDir().mkpath(folder))
            return false;
        inp = folder + QStringLiteral("/scene_network_surcharge.inp");
        out = folder + QStringLiteral("/scene_network_surcharge.out");
        QFile::remove(inp);
        if (!QFile::copy(fixture(QStringLiteral("scene_network_surcharge.inp")), inp))
            return false;
        return swmm_engine_run(
                   inp.toUtf8().constData(),
                   (folder + QStringLiteral("/scene_network_surcharge.rpt")).toUtf8().constData(),
                   out.toUtf8().constData(), nullptr) == 0;
    }
};

/*! \brief Each node's \p variable (the head unless told) per report period of \p out, read with
 *         the engine's reader. */
std::map<QString, std::vector<double>> headsByNode(const QString &out,
                                                   int variable = SWMM_OUT_NODE_HEAD)
{
    std::map<QString, std::vector<double>> heads;
    SWMM_Output handle = swmm_output_open(out.toUtf8().constData());
    if (!handle)
        return heads;
    const int nodes = swmm_output_get_node_count(handle);
    const int periods = swmm_output_get_period_count(handle);
    std::vector<float> values(std::size_t(std::max(nodes, 0)));
    for (int p = 0; p < periods; ++p) {
        swmm_output_get_node_result(handle, p, variable, values.data());
        for (int n = 0; n < nodes; ++n)
            heads[QString::fromUtf8(swmm_output_get_node_id(handle, n))].push_back(values[n]);
    }
    swmm_output_close(handle);
    return heads;
}

} // namespace

void TestSceneNetwork::everyMarkerShapeDrawsItself()
{
    // B3 (owner 2026-12-09): every MarkerShape draws as the 2D renderer draws it (the shader drew
    // five, the rest as circles). One 60 px glyph per shape, no outline band, in plan view: a
    // point inside the 2D polygon is filled (the stroked Cross and XCross in the outline color,
    // the 2D pen's) and one outside it, clear of the R19 casing, is bare. Offsets in radii,
    // screen up +y (the image's y runs down).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    using OpenSWMM::Render::MarkerShape;
    struct Probe {
        MarkerShape shape;
        QPointF inside;
        QPointF outside;
    };
    static const Probe kProbes[] = {
        {MarkerShape::Circle, {0.9, 0.0}, {0.85, 0.85}},
        {MarkerShape::Square, {0.9, 0.9}, {0.0, 1.2}},
        {MarkerShape::Triangle, {-0.8, 0.8}, {0.8, 0.8}},
        {MarkerShape::Diamond, {0.0, 0.9}, {0.7, 0.7}},
        {MarkerShape::Star, {0.0, 0.8}, {0.0, -0.9}},
        {MarkerShape::Cross, {0.0, 0.8}, {0.7, 0.7}},
        {MarkerShape::Plus, {0.0, 0.8}, {0.6, 0.6}},
        {MarkerShape::XCross, {0.7, 0.7}, {0.0, 0.8}},
        {MarkerShape::Pentagon, {0.0, 0.85}, {0.0, -1.0}},
        {MarkerShape::Hexagon, {0.0, 0.85}, {1.05, 0.0}},
        {MarkerShape::Arrow, {0.8, 0.0}, {-0.8, 0.0}},
        {MarkerShape::EquilateralTriangle, {0.0, 0.5}, {0.6, 0.5}},
        {MarkerShape::HalfCircle, {0.0, 0.7}, {0.0, -0.7}},
        {MarkerShape::TriangleDown, {0.0, -0.8}, {0.8, -0.5}},
        // Flat-topped (2D: an edge on top): 0.98 r up is past its 0.924 r apothem and the
        // casing; a vertex-up octagon would fill it.
        {MarkerShape::Octagon, {0.0, 0.85}, {0.0, 0.98}},
        {MarkerShape::Hexagram, {0.0, -0.8}, {0.9, 0.0}},
        {MarkerShape::ArrowUp, {0.0, 0.8}, {0.0, -0.8}},
        {MarkerShape::ArrowDown, {0.0, -0.8}, {0.0, 0.8}},
        {MarkerShape::ArrowLeft, {-0.8, 0.0}, {0.8, 0.0}},
    };
    const Vec3d j1 = worldOf(*m_frame, kNodes[0]);
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(j1, 600.0, 0.0, 0.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    const std::optional<QPointF> at = camera.pixelAt(j1);
    QVERIFY(at);
    GlobeRenderer plain;
    const QImage bare = drawOffscreen(*device.rhi, plain, input);
    QVERIFY(!bare.isNull());
    const QColor fill(230, 40, 40);
    const QColor stroke(40, 60, 230);
    constexpr double kRadius = 30.0;
    const auto pixel = [&](const QPointF &radii) {
        return QPoint(int(std::floor(at->x() + kRadius * radii.x())),
                      int(std::floor(at->y() - kRadius * radii.y())));
    };
    for (const Probe &probe : kProbes) {
        const bool stroked =
            probe.shape == MarkerShape::Cross || probe.shape == MarkerShape::XCross;
        const QColor &paint = stroked ? stroke : fill;
        auto network = std::make_shared<NetworkSnapshot>();
        network->revision = 1 + quint64(probe.shape);
        NetworkChunk chunk;
        chunk.anchor = j1;
        NetworkMarker marker;
        marker.fill = marker.selectedFill = pack(fill);
        marker.outline = marker.selectedOutline = pack(stroke);
        marker.outlineWidth = 0.0f;
        marker.size = float(2.0 * kRadius);
        marker.shape = float(int(probe.shape));
        chunk.markers.push_back(marker);
        chunk.markerFeatures.push_back(0);
        network->chunks.push_back(std::move(chunk));
        network->features.push_back({NetworkFeature::Node, 0});
        GlobeRenderer renderer;
        auto ownedPass = std::make_unique<NetworkPass>();
        NetworkPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setNetwork(network);
        const QImage image = drawOffscreen(*device.rhi, renderer, input);
        QVERIFY(!image.isNull());
        const QString name = OpenSWMM::Render::markerShapeToString(probe.shape);
        image.save(outputDir() + QStringLiteral("/shape_%1.png").arg(name));
        const QPoint in = pixel(probe.inside);
        const QPoint out = pixel(probe.outside);
        QVERIFY2(colorDistance(image.pixelColor(in), over(paint, bare.pixelColor(in))) <= 8,
                 qPrintable(QStringLiteral("%1: inside is %2, not %3")
                                .arg(name, image.pixelColor(in).name(), paint.name())));
        QVERIFY2(
            colorDistance(image.pixelColor(out), bare.pixelColor(out)) <= 4,
            qPrintable(QStringLiteral("%1: outside is %2 over %3")
                           .arg(name, image.pixelColor(out).name(), bare.pixelColor(out).name())));
    }
}

void TestSceneNetwork::inletConnectorsRunDashedToTheirCaptureNodes()
{
    // B3 (owner 2026-12-09): the 2D map's inlet connectors (SWMMLayerItem: a dashed cosmetic
    // line from an inlet's host to its capture node, in the Inlet Connectors symbol's color and
    // width, never selectable) reach the 3D view. scene_network.inp with C1 a street carrying a
    // grate inlet that drains to SU1: the connector runs from C1's midpoint, its bend, to SU1.
    const QString inp = outputDir() + QStringLiteral("/scene_network_inlet.inp");
    QFile source(fixture(QStringLiteral("scene_network.inp")));
    QVERIFY(source.open(QIODevice::ReadOnly));
    QString text = QString::fromUtf8(source.readAll());
    source.close();
    const QString circular = QStringLiteral("C1 CIRCULAR 1 0 0 0 1");
    QVERIFY(text.contains(circular));
    text.replace(circular, QStringLiteral("C1 STREET ST1 0 0 0 1"));
    text += QStringLiteral(
        "\n[STREETS]\n;;Name Tcrown Hcurb Sx nRoad a W Sides Tback Sback nBack\n"
        "ST1 6 0.15 4 0.016 0 0 1 0 0 0\n"
        "\n[INLETS]\n;;Name Type Params\nGRATE1 GRATE 0.6 0.6 P_BAR-50\n"
        "\n[INLET_USAGE]\n;;Conduit Inlet Node Number %Clogged Qmax aLocal wLocal Placement\n"
        "C1 GRATE1 SU1 1 0 0 0 0 AUTOMATIC\n");
    QFile::remove(inp);
    QFile file(inp);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(text.toUtf8());
    file.close();
    std::unique_ptr<OpenSWMMVisWorkspace> ws(OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
    std::unique_ptr<SWMMVisProjectWindow> window(new SWMMVisProjectWindow(ws.get(), inp, nullptr));
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    QCOMPARE(layer->inletConnectors().size(), 1);

    const auto network = buildNetworkSnapshot(*layer, *m_frame);
    const SWMMElementSymbol symbol = layer->inletConnectorSymbol();
    const quint32 color = pack(symbol.fillColor);
    const float width =
        float(std::max(3.0, symbol.outlineWidth > 0.0 ? symbol.outlineWidth : 1.5)); // R20
    int connector = -1;
    std::vector<Piece> pieces;
    for (const NetworkChunk &c : network->chunks)
        for (std::size_t i = 0; i < c.segments.size(); ++i) {
            const NetworkSegment &piece = c.segments[i];
            if (piece.dash <= 0.0f)
                continue;
            QVERIFY(i >= c.outlineSegments); // over the links, not among the outlines
            if (connector < 0)
                connector = int(c.segmentFeatures[i]);
            QCOMPARE(c.segmentFeatures[i], quint32(connector));
            QCOMPARE(piece.color, color);
            QCOMPARE(piece.width, width);
            QCOMPARE(piece.dash, 7.0f * width); // Qt's {4, 3} pattern, in pen widths
            QCOMPARE(piece.onSurface, 1.0f);
            QCOMPARE(piece.tube, 0.0f);
            pieces.push_back({toWorld(c.anchor, piece.a), toWorld(c.anchor, piece.b), piece});
        }
    QVERIFY2(connector >= 0, "no dashed piece");
    const NetworkFeature &feature = network->features[std::size_t(connector)];
    QCOMPARE(int(feature.kind), int(NetworkFeature::Node));
    QCOMPARE(feature.index, -1); // nothing of the model: no name, no selection
    const Vec3d bend = worldOf(*m_frame, kBend);
    const Vec3d su1 = worldOf(*m_frame, kNodes[3]);
    QVERIFY2(!walk(pieces, bend, su1).empty(), "the connector does not run from C1's bend to SU1");
    for (const NetworkChunk &c : network->chunks)
        for (std::size_t i = 0; i < c.segments.size(); ++i)
            if (c.segmentFeatures[i] != quint32(connector))
                QCOMPARE(c.segments[i].dash, 0.0f); // everything else solid

    // Never selected, never picked.
    layer->setSelectedElementNames({QStringLiteral("SU1"), QStringLiteral("C1")});
    const auto selection = buildSelectionSnapshot(*layer, *network);
    layer->setSelectedElementNames({});
    QCOMPARE(int(selection->flags[std::size_t(connector)]), 0);
    const Vec3d middle = (bend + su1) * 0.5;
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(middle, 600.0, 0.0, 0.0);
    const std::optional<QPointF> at = camera.view().pixelAt(middle);
    QVERIFY(at);
    const std::optional<NetworkPick> pick =
        pickNetwork(*network, camera.view(), *at, *m_frame, nullptr);
    QVERIFY2(!pick || pick->feature != quint32(connector), "the connector was picked");

    // Drawn dashed: along it, pixels in its color and bare ones take turns.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const GlobeRenderer::FrameInput input = inputFor(camera);
    GlobeRenderer plain;
    const QImage bare = drawOffscreen(*device.rhi, plain, input);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(network);
    pass->setSelection(selection);
    const QImage image = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!bare.isNull() && !image.isNull());
    image.save(outputDir() + QStringLiteral("/inlet_connector.png"));
    int inked = 0;
    int clear = 0;
    int samples = 0;
    for (double t = 0.12; t <= 0.85; t += 0.004) {
        const std::optional<QPointF> p = camera.view().pixelAt(bend + (su1 - bend) * t);
        QVERIFY(p);
        const QPoint px(int(std::floor(p->x())), int(std::floor(p->y())));
        const QColor drawn = image.pixelColor(px);
        ++samples;
        if (colorDistance(drawn, over(symbol.fillColor, bare.pixelColor(px))) <= 12)
            ++inked;
        else if (colorDistance(drawn, bare.pixelColor(px)) <= 4)
            ++clear;
    }
    QVERIFY2(
        inked > samples / 5 && clear > samples / 5,
        qPrintable(
            QStringLiteral("%1 of %2 samples inked, %3 clear").arg(inked).arg(samples).arg(clear)));
}

void TestSceneNetwork::gageShapeOverridesReachThe3DView()
{
    // B3: a per-feature marker shape (a categorized or rule renderer on the Rain Gages kind)
    // overrides the kind's shape for a gage in 3D, as it does for a node.
    constexpr Place kGage = {"G1", 1160700.0, 7430050.0};
    const QString inp = outputDir() + QStringLiteral("/scene_network_gage_shape.inp");
    QFile::remove(inp);
    QVERIFY(QFile::copy(fixture(QStringLiteral("scene_network.inp")), inp));
    QFile file(inp);
    QVERIFY(file.setPermissions(file.permissions() | QFileDevice::WriteOwner));
    QVERIFY(file.open(QIODevice::Append));
    file.write(QStringLiteral("\n[SYMBOLS]\n;;Gage X Y\nG1 %1 %2\n")
                   .arg(kGage.x, 0, 'f', 1)
                   .arg(kGage.y, 0, 'f', 1)
                   .toUtf8());
    file.close();
    std::unique_ptr<OpenSWMMVisWorkspace> ws(OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
    std::unique_ptr<SWMMVisProjectWindow> window(new SWMMVisProjectWindow(ws.get(), inp, nullptr));
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    const auto gageGlyph = [&](const NetworkSnapshot &network) -> std::optional<NetworkMarker> {
        for (const NetworkChunk &chunk : network.chunks)
            for (std::size_t i = 0; i < chunk.markers.size(); ++i)
                if (network.features[chunk.markerFeatures[i]].kind == NetworkFeature::Gage)
                    return chunk.markers[i];
        return std::nullopt;
    };
    using OpenSWMM::Render::MarkerShape;
    const std::optional<NetworkMarker> before = gageGlyph(*buildNetworkSnapshot(*layer, *m_frame));
    QVERIFY(before);
    QCOMPARE(int(before->shape), int(layer->rainGageSymbol().markerShape));
    QVERIFY(int(before->shape) != int(MarkerShape::Star));

    auto renderer = std::make_unique<OpenSWMM::Render::CategorizedRenderer>();
    OpenSWMM::Render::MarkerSymbolLayerSpec spec;
    spec.shape = MarkerShape::Star;
    OpenSWMM::Render::SymbolStyle star;
    star.layers << spec.toSymbolLayer();
    renderer->setFallbackSymbol(star);
    layer->setKindRenderer(SWMMModelLayer::CatRainGages, std::move(renderer));
    QCOMPARE(layer->featureShape(SWMMModelLayer::CatRainGages, 0), int(MarkerShape::Star));
    const std::optional<NetworkMarker> after = gageGlyph(*buildNetworkSnapshot(*layer, *m_frame));
    QVERIFY(after);
    QCOMPARE(int(after->shape), int(MarkerShape::Star));
}

void TestSceneNetwork::surchargeFollowsTheProfilesRimRule()
{
    // R40 (owner 2026-12-08: "a red 3d conical indicator for surcharged nodes"), owner 2026-12-12
    // ("they only need to be shown when surcharged as is shown in the 1d profiles"): each node's
    // station carries the head at or over which the 3D view stands a cone on it, the Profile
    // Plot's flooding test: the invert + the max depth + the surcharge depth, less FUDGE, for
    // every node but an outfall, whatever the routing. The crown rule the engine's surcharge
    // statistic uses (the highest link end's invert + offset + full depth, dynamic wave only, a
    // storage unit only with a surcharge depth) marked most of a surcharged sewer's nodes.

    // scene_network.inp routes by kinematic wave: its nodes count too, outfalls never.
    {
        const auto network = buildNetworkSnapshot(*m_layer, *m_frame);
        QCOMPARE(network->stations.size(), std::size(kNodes));
        SWMM_Engine engine = m_layer->engine();
        QVERIFY(engine);
        for (const NetworkStation &s : network->stations) {
            const QString name = featureName(*m_layer, network->features[s.feature]);
            const int node = swmm_node_index(engine, name.toUtf8().constData());
            QVERIFY2(node >= 0, qPrintable(name));
            int type = -1;
            swmm_node_get_type(engine, node, &type);
            if (type == SWMM_NODE_OUTFALL) {
                QVERIFY2(std::isnan(s.surchargeHead), qPrintable(name));
                continue;
            }
            double invert = 0.0, depth = 0.0;
            swmm_node_get_invert_elev(engine, node, &invert);
            swmm_node_get_max_depth(engine, node, &depth);
            QVERIFY2(std::abs(s.surchargeHead - (invert + depth - kFudge)) < 1e-6,
                     qPrintable(name));
        }
    }

    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_surcharge.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer && layer->engine());
    const auto stationsOf = [&](const NetworkSnapshot &network) {
        std::map<QString, NetworkStation> stations;
        for (const NetworkStation &s : network.stations)
            if (s.feature < network.features.size() &&
                network.features[s.feature].kind == NetworkFeature::Node)
                stations[featureName(*layer, network.features[s.feature])] = s;
        return stations;
    };
    const auto network = buildNetworkSnapshot(*layer, *m_frame);
    QCOMPARE(network->stations.size(), std::size(kSurchargeNodes));
    std::map<QString, NetworkStation> stations = stationsOf(*network);
    QCOMPARE(stations.size(), std::size(kSurchargeNodes));
    // Where each node's glyph sits: on the ellipsoid without a terrain.
    for (const Place &node : kSurchargeNodes) {
        QVERIFY2(stations.count(QLatin1String(node.name)), node.name);
        QVERIFY2((stations[QLatin1String(node.name)].ground - worldOf(*m_frame, node)).length() <
                     0.01,
                 node.name);
    }
    const auto headOf = [&](const char *name) {
        return stations[QLatin1String(name)].surchargeHead;
    };
    QVERIFY(std::abs(headOf("J1") - (kRimJ1 - kFudge)) < 1e-6);
    QVERIFY(std::abs(headOf("J2") - (kRimJ2 - kFudge)) < 1e-6);
    QVERIFY(std::isnan(headOf("O1")));
    QVERIFY(std::isnan(headOf("O2")));
    // A storage unit counts as a junction does, with or without a surcharge depth.
    QVERIFY(std::abs(headOf("SU1") - (kRimSU1 - kFudge)) < 1e-6);

    // A surcharge depth raises the head the node floods at, as it does the profile's glyph.
    SWMM_Engine engine = layer->engine();
    const int j1 = swmm_node_index(engine, "J1");
    const int su1 = swmm_node_index(engine, "SU1");
    QVERIFY(j1 >= 0 && su1 >= 0);
    QCOMPARE(swmm_node_set_surcharge_depth(engine, j1, 0.75), 0);
    QCOMPARE(swmm_node_set_surcharge_depth(engine, su1, 0.5), 0);
    stations = stationsOf(*buildNetworkSnapshot(*layer, *m_frame));
    QCOMPARE(swmm_node_set_surcharge_depth(engine, j1, 0.0), 0);
    QCOMPARE(swmm_node_set_surcharge_depth(engine, su1, 0.0), 0);
    QVERIFY2(std::abs(headOf("J1") - (kRimJ1 + 0.75 - kFudge)) < 1e-6,
             qPrintable(QString::number(headOf("J1"), 'f', 6)));
    QVERIFY2(std::abs(headOf("SU1") - (kRimSU1 + 0.5 - kFudge)) < 1e-6,
             qPrintable(QString::number(headOf("SU1"), 'f', 6)));

    // The links' crowns no longer enter: W1's crest lowered leaves J2's head where it was.
    const int w1 = swmm_link_index(engine, "W1");
    QVERIFY(w1 >= 0);
    QCOMPARE(swmm_link_set_offset_up(engine, w1, 0.1), 0);
    stations = stationsOf(*buildNetworkSnapshot(*layer, *m_frame));
    QCOMPARE(swmm_link_set_offset_up(engine, w1, 0.8), 0);
    QVERIFY2(std::abs(headOf("J2") - (kRimJ2 - kFudge)) < 1e-6,
             qPrintable(QString::number(headOf("J2"), 'f', 6)));

    // Nor does the routing: the profile's glyph has no routing test either.
    for (const char *routing : {"FV", "STEADY", "KINWAVE", "DYNWAVE"}) {
        QVERIFY(layer->setOption(QByteArrayLiteral("FLOW_ROUTING"), QLatin1String(routing)));
        stations = stationsOf(*buildNetworkSnapshot(*layer, *m_frame));
        QVERIFY2(std::abs(headOf("J1") - (kRimJ1 - kFudge)) < 1e-6, routing);
        QVERIFY2(std::abs(headOf("J2") - (kRimJ2 - kFudge)) < 1e-6, routing);
        QVERIFY2(std::isnan(headOf("O1")), routing);
    }
}

void TestSceneNetwork::surchargeConesSitOnTheRimOrTheSurface()
{
    // R40, owner 2026-12-09 ("The surcharge nodes also need to be positioned on the top of the
    // node invert plus max depth or surface whichever is higher"): with a terrain, a node's
    // station (where its cone's apex is) is at the higher of its rim (the top of its body, invert
    // plus max depth; an outfall has no body, so its invert) and the terrain under it, both as
    // displayed. Without a terrain it is where the glyph is (surchargeFollowsTheProfilesRimRule).
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_surcharge.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    struct Top {
        const char *name;
        double rim; ///< Meters, as in the fixture.
    };
    const Top tops[] = {{"J1", 13.0}, {"J2", 12.0}, {"O1", 8.0}, {"O2", 8.5}, {"SU1", 14.0}};
    // At 12 m J1's and SU1's rims are over the ground, J2's on it, the outfalls under it; at 2 m
    // every top is over it.
    for (const double groundHeight : {12.0, 2.0})
        for (const double exaggeration : {1.0, 3.0}) {
            PlateauHeights plateau{float(groundHeight)};
            HeightField field;
            field.setProvider(&plateau);
            field.setRelief(exaggeration, 0.0);
            const auto network = buildNetworkSnapshot(*layer, *m_frame, &field);
            QVERIFY(network->elevated);
            std::map<QString, Vec3d> ground;
            for (const NetworkStation &s : network->stations)
                ground[featureName(*layer, network->features[s.feature])] = s.ground;
            QCOMPARE(ground.size(), std::size(tops));
            for (const Top &top : tops) {
                const Place *place = nullptr;
                for (const Place &candidate : kSurchargeNodes)
                    if (QLatin1String(candidate.name) == QLatin1String(top.name))
                        place = &candidate;
                QVERIFY2(place && ground.count(QLatin1String(top.name)), top.name);
                const double height = std::max(field.relief(top.rim), field.relief(groundHeight));
                const double off =
                    (ground[QLatin1String(top.name)] - worldAt(*m_frame, *place, height)).length();
                QVERIFY2(off < 0.01, qPrintable(QStringLiteral("%1 at exaggeration %2 over %3 m "
                                                               "ground: %4 m from %5 m")
                                                    .arg(QLatin1String(top.name))
                                                    .arg(exaggeration)
                                                    .arg(groundHeight)
                                                    .arg(off)
                                                    .arg(height)));
            }
        }
}

void TestSceneNetwork::surchargeConesFollowTheStep()
{
    // R40: at each of the results' steps a cone stands on each node the .out's head (read here
    // with the engine's reader) puts at or over its rim (the profile plot's flooding head, worked
    // out by hand; owner 2026-12-12), on the node's glyph, along its local up, red at the row's and
    // the layer's opacity. The fixture's J1 floods at period 2 (its head at the rim of 13) and
    // stands under it otherwise, though over its crown at 3 to 6: no cone there, as the profile
    // draws no glyph there; J2 and SU1 never reach theirs. Without the row or the layer shown
    // there are none.
    SurchargeRun run;
    QVERIFY(run.run());
    const std::map<QString, std::vector<double>> heads = headsByNode(run.out);
    QVERIFY(heads.count(QStringLiteral("J1")) && heads.count(QStringLiteral("J2")) &&
            heads.count(QStringLiteral("SU1")));
    const std::vector<double> &j1 = heads.at(QStringLiteral("J1"));
    const std::vector<double> &j2 = heads.at(QStringLiteral("J2"));
    const std::vector<double> &su1 = heads.at(QStringLiteral("SU1"));
    QVERIFY(j1.size() >= 10 && j2.size() == j1.size() && su1.size() == j1.size());
    // Heads over a pipe crown (J1's C3 end at 11.5, J2's conduits at 10) but under the rim: the
    // crown rule's cones, no longer drawn.
    QVERIFY(std::any_of(j1.cbegin(), j1.cend(), [](double h) { return h > 11.5 && h < 13.0; }));
    QVERIFY(std::any_of(j2.cbegin(), j2.cend(), [](double h) { return h > 10.0 && h < 12.0; }));
    QVERIFY(std::any_of(j1.cbegin(), j1.cend(), [](double h) { return h + kFudge >= kRimJ1; }));

    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, run.inp, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    auto results = std::make_unique<SWMMResultsLayer>(run.out, layer, m_ws);
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    QCOMPARE(results->totalTimeSteps(), int(j1.size()));
    QVERIFY(results->surchargeSublayer());
    QCOMPARE(results->surchargeSublayer()->displayName(), QStringLiteral("Surcharge (3D)"));
    QVERIFY(results->sublayers().contains(results->surchargeSublayer()));

    const auto network = buildNetworkSnapshot(*layer, *m_frame);
    std::map<QString, Vec3d> ground;
    for (const NetworkStation &s : network->stations)
        ground[featureName(*layer, network->features[s.feature])] = s.ground;
    const QColor red = surchargeConeColor();
    int periodsWith = 0;
    int periodsWithout = 0;
    for (int p = 0; p < int(j1.size()); ++p) {
        results->setCurrentTimeStep(p);
        const auto surcharge = buildSurcharge(*results, *network, *m_frame);
        QVERIFY2(surcharge, qPrintable(QStringLiteral("period %1").arg(p)));
        QCOMPARE(surcharge->networkRevision, network->revision);
        std::set<QString> expected;
        if (j1[std::size_t(p)] + kFudge >= kRimJ1)
            expected.insert(QStringLiteral("J1"));
        if (j2[std::size_t(p)] + kFudge >= kRimJ2)
            expected.insert(QStringLiteral("J2"));
        if (su1[std::size_t(p)] + kFudge >= kRimSU1)
            expected.insert(QStringLiteral("SU1"));
        std::set<QString> cones;
        int count = 0;
        for (const SurchargeChunk &chunk : surcharge->chunks) {
            QCOMPARE(chunk.features.size(), chunk.cones.size());
            for (std::size_t c = 0; c < chunk.cones.size(); ++c) {
                const SurchargeCone &cone = chunk.cones[c];
                QVERIFY(chunk.features[c] < network->features.size());
                const QString name = featureName(*layer, network->features[chunk.features[c]]);
                cones.insert(name);
                ++count;
                const Vec3d at = toWorld(chunk.anchor, cone.position);
                QVERIFY2((at - ground[name]).length() < 0.01, qPrintable(name));
                const Vec3d up = m_frame->upAt(ground[name]);
                QVERIFY2(std::abs(cone.up[0] - up.x) < 1e-5 && std::abs(cone.up[1] - up.y) < 1e-5 &&
                             std::abs(cone.up[2] - up.z) < 1e-5,
                         qPrintable(name));
                QCOMPARE(unpack(cone.color), red);
            }
        }
        QCOMPARE(surcharge->count, count);
        const auto names = [](const std::set<QString> &set) {
            return QStringList(set.cbegin(), set.cend()).join(QLatin1Char(','));
        };
        QVERIFY2(cones == expected,
                 qPrintable(QStringLiteral("period %1: cones on {%2}, expected {%3}")
                                .arg(p)
                                .arg(names(cones), names(expected))));
        ++(expected.empty() ? periodsWithout : periodsWith);
    }
    QVERIFY(periodsWith >= 1 && periodsWithout >= 3);

    // At the row's and the layer's opacity (period 2: J1 at its rim).
    results->setCurrentTimeStep(2);
    results->surchargeSublayer()->setOpacity(0.5);
    results->setOpacity(0.8);
    {
        const auto surcharge = buildSurcharge(*results, *network, *m_frame);
        QVERIFY(surcharge && surcharge->count == 1);
        const QColor color = unpack(surcharge->chunks.front().cones.front().color);
        QCOMPARE(color.rgb(), red.rgb());
        QVERIFY2(std::abs(color.alpha() - 102) <= 1, qPrintable(QString::number(color.alpha())));
    }
    results->surchargeSublayer()->setOpacity(1.0);
    results->setOpacity(1.0);
    // None with the row or the layer hidden.
    results->surchargeSublayer()->setVisible(false);
    QVERIFY(!buildSurcharge(*results, *network, *m_frame));
    results->surchargeSublayer()->setVisible(true);
    QVERIFY(buildSurcharge(*results, *network, *m_frame));
    results->setVisible(false);
    QVERIFY(!buildSurcharge(*results, *network, *m_frame));
    results.reset();
}

void TestSceneNetwork::surchargeConesPointDownAtTheNode()
{
    // R40, owner 2026-12-09 ("Surcharged cones were supposed to be upside down with base pointing
    // upward"): the cone's apex is on the node and its base up along the local up, the base 14 and
    // the height 24 logical pixels at any distance, lit by the sun as the solids. From above it is
    // a disc as wide as its base on the node; tilted it rises from its apex at the node, widest
    // at the top, taller than wide; at twice the range it is as large; the terrain around its apex
    // does not cut it; the side toward the sun is the brighter; R38's brightness scales it.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    constexpr float kGround = 30.0f; // A low plateau: the camera's range runs to the ellipsoid.
    PlateauHeights plateau(kGround);
    const Vec3d j1 = worldAt(*m_frame, kNodes[0], kGround);
    auto one = std::make_shared<SurchargeSnapshot>();
    one->revision = 1;
    {
        SurchargeChunk chunk;
        chunk.anchor = j1;
        SurchargeCone cone;
        cone.color = pack(surchargeConeColor());
        const Vec3d up = m_frame->upAt(j1);
        cone.up[0] = float(up.x);
        cone.up[1] = float(up.y);
        cone.up[2] = float(up.z);
        chunk.cones.push_back(cone);
        chunk.features.push_back(0);
        one->chunks.push_back(std::move(chunk));
        one->count = 1;
    }
    std::shared_ptr<const SurchargeSnapshot> shown = one; // What shoot() draws.
    const auto draw = [&](const GlobeRenderer::FrameInput &input,
                          std::shared_ptr<const SurchargeSnapshot> surcharge, int *drawn) {
        GlobeRenderer renderer;
        renderer.setHeightProvider(&plateau);
        auto ownedPass = std::make_unique<SurchargePass>();
        SurchargePass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setSurcharge(std::move(surcharge));
        const QImage image = drawOffscreen(*device.rhi, renderer, input);
        if (drawn)
            *drawn = pass->stats().cones;
        return image;
    };
    struct Shot {
        QImage with;
        QImage without; ///< The same frame without the cone.
        QRect box;      ///< The cone's pixels.
        QPoint node;    ///< J1's pixel.
    };
    const auto shoot = [&](const char *name, Mode mode, double range, double tilt,
                           const std::function<void(GlobeRenderer::FrameInput &)> &light = {}) {
        Shot shot;
        SceneCameraModel camera;
        camera.setFrame(m_frame.get());
        camera.setViewportSize({400, 300});
        camera.setMode(mode);
        camera.lookAt(j1, range, 0.0, tilt);
        GlobeRenderer::FrameInput input = inputFor(camera);
        if (light)
            light(input);
        int drawn = -1;
        const QImage without = draw(input, nullptr, nullptr);
        shot.without = without;
        shot.with = draw(input, shown, &drawn);
        if (without.isNull() || shot.with.isNull() || drawn != 1)
            return shot;
        shot.with.save(outputDir() + QStringLiteral("/%1.png").arg(QLatin1String(name)));
        const std::optional<QPointF> at = camera.pixelAt(j1);
        if (!at)
            return shot;
        shot.node = QPoint(int(std::floor(at->x())), int(std::floor(at->y())));
        const QRect around =
            QRect(shot.node - QPoint(60, 60), QSize(121, 121)).intersected(shot.with.rect());
        for (int y = around.top(); y <= around.bottom(); ++y)
            for (int x = around.left(); x <= around.right(); ++x)
                if (colorDistance(shot.with.pixelColor(x, y), without.pixelColor(x, y)) > 24)
                    shot.box |= QRect(x, y, 1, 1);
        return shot;
    };
    const auto report = [](const char *name, const Shot &shot) {
        return QStringLiteral("%1: %2 x %3 px at (%4, %5), node (%6, %7)")
            .arg(QLatin1String(name))
            .arg(shot.box.width())
            .arg(shot.box.height())
            .arg(shot.box.left())
            .arg(shot.box.top())
            .arg(shot.node.x())
            .arg(shot.node.y());
    };

    // From above: a disc as wide as the base, centered on the node.
    const Shot plan = shoot("surcharge_cone_plan", Mode::Plan, 200.0, 0.0);
    QVERIFY2(plan.box.isValid(), qPrintable(report("plan", plan)));
    QVERIFY2(std::abs(plan.box.width() - kSurchargeConeBase) <= 2.0 &&
                 std::abs(plan.box.height() - kSurchargeConeBase) <= 2.0,
             qPrintable(report("plan", plan)));
    QVERIFY2((QPointF(plan.box.center()) - QPointF(plan.node)).manhattanLength() <= 3.0,
             qPrintable(report("plan", plan)));

    // Tilted: it rises from its apex at the node, as wide as its base and taller than wide, its
    // rows widest at the top (the base up); at twice the range the same.
    const auto rowsWide = [](const Shot &shot, int from, int to) {
        double sum = 0.0;
        for (int y = from; y <= to; ++y)
            for (int x = shot.box.left(); x <= shot.box.right(); ++x) {
                const QColor c = shot.with.pixelColor(x, y);
                if (c.red() > c.green() + 40) // the cone's own pixels
                    sum += 1.0;
            }
        return sum / std::max(to - from + 1, 1);
    };
    const Shot near = shoot("surcharge_cone_tilt60", Mode::Perspective, 200.0, 60.0);
    const Shot far = shoot("surcharge_cone_tilt60_far", Mode::Perspective, 400.0, 60.0);
    for (const auto &[name, shot] : {std::pair{"near", &near}, std::pair{"far", &far}}) {
        QVERIFY2(shot->box.isValid(), qPrintable(report(name, *shot)));
        QVERIFY2(std::abs(shot->box.width() - kSurchargeConeBase) <= 2.0,
                 qPrintable(report(name, *shot)));
        QVERIFY2(shot->box.height() >= 1.2 * shot->box.width(), qPrintable(report(name, *shot)));
        // The apex is on the node, the base well above it.
        QVERIFY2(std::abs(shot->box.bottom() - shot->node.y()) <= 3 &&
                     shot->box.top() < shot->node.y() - 0.5 * kSurchargeConeHeight,
                 qPrintable(report(name, *shot)));
        const int quarter = shot->box.height() / 4;
        const double top = rowsWide(*shot, shot->box.top(), shot->box.top() + quarter);
        const double bottom = rowsWide(*shot, shot->box.bottom() - quarter, shot->box.bottom());
        QVERIFY2(top > bottom + 4.0,
                 qPrintable(report(name, *shot) + QStringLiteral(": %1 px wide in the top quarter, "
                                                                 "%2 in the bottom")
                                                      .arg(top)
                                                      .arg(bottom)));
        QVERIFY2(std::abs(shot->box.center().x() - shot->node.x()) <= 2,
                 qPrintable(report(name, *shot)));
    }
    QVERIFY2(std::abs(near.box.width() - far.box.width()) <= 1 &&
                 std::abs(near.box.height() - far.box.height()) <= 1,
             qPrintable(report("near", near) + QStringLiteral("; ") + report("far", far)));

    // The terrain around the apex does not cut it: 3 m under the surface (where a coarse tile, or
    // the terrain between its samples, lies over the node's ground) it is as tall.
    {
        auto sunk = std::make_shared<SurchargeSnapshot>(*one);
        sunk->revision = 2;
        sunk->chunks.front().anchor = worldAt(*m_frame, kNodes[0], kGround - 3.0);
        shown = sunk;
        const Shot buried = shoot("surcharge_cone_sunk", Mode::Perspective, 200.0, 60.0);
        shown = one;
        QVERIFY2(buried.box.isValid() && std::abs(buried.box.height() - near.box.height()) <= 1,
                 qPrintable(report("sunk", buried) + QStringLiteral("; ") + report("near", near)));
    }

    // R40b: the snapshot's size (the row's style): twice the base and the height, twice the cone.
    {
        auto large = std::make_shared<SurchargeSnapshot>(*one);
        large->revision = 3;
        large->baseSize = float(2.0 * kSurchargeConeBase);
        large->height = float(2.0 * kSurchargeConeHeight);
        shown = large;
        const Shot plan2 = shoot("surcharge_cone_plan_large", Mode::Plan, 200.0, 0.0);
        const Shot tall = shoot("surcharge_cone_tilt60_large", Mode::Perspective, 200.0, 60.0);
        shown = one;
        QVERIFY2(std::abs(plan2.box.width() - 2.0 * kSurchargeConeBase) <= 2.0 &&
                     std::abs(plan2.box.height() - 2.0 * kSurchargeConeBase) <= 2.0,
                 qPrintable(report("plan, large", plan2)));
        QVERIFY2(std::abs(tall.box.width() - 2.0 * kSurchargeConeBase) <= 2.0 &&
                     std::abs(tall.box.height() - 2 * near.box.height()) <= 3,
                 qPrintable(report("tilted, large", tall) + QStringLiteral("; ") +
                            report("near", near)));
    }

    // The side toward the sun is the brighter: low in the east, then in the west. East is to the
    // right of the screen in this view (heading north).
    {
        SceneCameraModel camera;
        camera.setFrame(m_frame.get());
        camera.setViewportSize({400, 300});
        camera.setMode(Mode::Perspective);
        camera.lookAt(j1, 200.0, 0.0, 60.0);
        const Place east = {"east of J1", kNodes[0].x + 20.0, kNodes[0].y};
        const std::optional<QPointF> node = camera.pixelAt(j1);
        const std::optional<QPointF> eastward = camera.pixelAt(worldAt(*m_frame, east, kGround));
        QVERIFY(node && eastward && eastward->x() > node->x() + 5.0);
    }
    // The sides only: the rows under the base (which faces up, lit alike on both halves), and
    // every pixel the cone changes, the shaded ones too.
    const auto sideRed = [](const Shot &shot, bool right) {
        double sum = 0.0;
        int count = 0;
        const int middle = shot.box.center().x();
        for (int y = shot.box.top() + shot.box.height() / 3; y <= shot.box.bottom(); ++y)
            for (int x = right ? middle + 2 : shot.box.left();
                 x <= (right ? shot.box.right() : middle - 2); ++x) {
                const QColor c = shot.with.pixelColor(x, y);
                if (colorDistance(c, shot.without.pixelColor(x, y)) > 24) { // the cone's own
                    sum += c.red();
                    ++count;
                }
            }
        return count > 0 ? sum / count : 0.0;
    };
    for (const double azimuth : {90.0, 270.0}) {
        const Shot lit =
            shoot(azimuth < 180.0 ? "surcharge_cone_sun_east" : "surcharge_cone_sun_west",
                  Mode::Perspective, 200.0, 60.0, [&](GlobeRenderer::FrameInput &input) {
                      input.sunAzimuth = azimuth;
                      input.sunAltitude = 15.0;
                      input.shadingStrength = 1.0;
                  });
        const double right = sideRed(lit, true);
        const double left = sideRed(lit, false);
        const QString detail =
            QStringLiteral("sun at %1: left %2, right %3").arg(azimuth).arg(left).arg(right);
        QVERIFY2(left > 0.0 && right > 0.0, qPrintable(detail));
        QVERIFY2(azimuth < 180.0 ? right > left + 30.0 : left > right + 30.0, qPrintable(detail));
    }

    // R40c: the base faces the sky and the sides the ground. Under a sun overhead, seen from
    // above, the base takes all of it and the headlight too (the cone's full color); tilted, the
    // sides take none of it (the headlight's 30 % at most).
    {
        const auto overhead = [](GlobeRenderer::FrameInput &input) {
            input.sunAltitude = 90.0;
            input.shadingStrength = 1.0;
        };
        const Shot above =
            shoot("surcharge_cone_sun_overhead_plan", Mode::Plan, 200.0, 0.0, overhead);
        QVERIFY2(above.box.isValid(), qPrintable(report("overhead, plan", above)));
        const int capRed = above.with.pixelColor(above.box.center()).red();
        QVERIFY2(capRed >= 0.9 * surchargeConeColor().red(),
                 qPrintable(QStringLiteral("the base under an overhead sun: red %1").arg(capRed)));
        const Shot tilted =
            shoot("surcharge_cone_sun_overhead", Mode::Perspective, 200.0, 60.0, overhead);
        QVERIFY2(tilted.box.isValid(), qPrintable(report("overhead, tilted", tilted)));
        double sum = 0.0;
        int count = 0;
        for (int y = tilted.box.top() + tilted.box.height() / 2; y <= tilted.box.bottom(); ++y)
            for (int x = tilted.box.left(); x <= tilted.box.right(); ++x)
                if (colorDistance(tilted.with.pixelColor(x, y), tilted.without.pixelColor(x, y)) >
                    24) {
                    sum += tilted.with.pixelColor(x, y).red();
                    ++count;
                }
        QVERIFY(count > 0);
        QVERIFY2(sum / count <= 0.3 * surchargeConeColor().red() + 8.0,
                 qPrintable(QStringLiteral("the sides under an overhead sun: red %1, the base's %2")
                                .arg(sum / count)
                                .arg(capRed)));
    }

    // R38: the brightness scales the lit cone.
    const auto centerRed = [&](double brightness) {
        const Shot shot =
            shoot("surcharge_cone_brightness", Mode::Perspective, 200.0, 60.0,
                  [&](GlobeRenderer::FrameInput &input) { input.sunBrightness = brightness; });
        return shot.box.isValid() ? shot.with.pixelColor(shot.box.center()).red() : -1;
    };
    const int full = centerRed(1.0);
    const int dim = centerRed(0.5);
    QVERIFY2(full > 60 && std::abs(dim - 0.5 * full) <= 4.0,
             qPrintable(QStringLiteral("at 100 %: %1, at 50 %: %2").arg(full).arg(dim)));
}

void TestSceneNetwork::surchargeConesFollowTheStyle()
{
    // R40b (owner 2026-12-09: "Proceed with style of cone"): the row's style sets the cones'
    // color, their base and height on the screen, and the rule: Surcharged (the profile plot's rim
    // rule, R40, owner 2026-12-12) or Flooding (the .out's overflow over 0 at the step). It is saved with the row; a row saved
    // without one keeps the defaults; an edit repaints the layer, which the 3D view rebuilds on.
    using OpenSWMM::Render::ISublayerHost;
    using OpenSWMM::Render::SurchargeStyle;
    SurchargeRun run;
    QVERIFY(run.run());
    const std::map<QString, std::vector<double>> heads = headsByNode(run.out);
    const std::map<QString, std::vector<double>> overflow =
        headsByNode(run.out, SWMM_OUT_NODE_OVERFLOW);
    QVERIFY(heads.count(QStringLiteral("J1")) && overflow.count(QStringLiteral("J1")));
    const std::vector<double> &j1 = heads.at(QStringLiteral("J1"));

    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, run.inp, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    auto results = std::make_unique<SWMMResultsLayer>(run.out, layer, m_ws);
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    auto *row = results->surchargeSublayer();
    QVERIFY(row);
    SurchargeStyle *style = row->surchargeStyle();
    QVERIFY(style);
    QCOMPARE(row->style(), static_cast<OpenSWMM::Render::SublayerStyle *>(style));

    // The defaults: R40's look and rule.
    QCOMPARE(style->color(), surchargeConeColor());
    QCOMPARE(style->baseSize(), kSurchargeConeBase);
    QCOMPARE(style->height(), kSurchargeConeHeight);
    QCOMPARE(style->rule(), SurchargeStyle::Surcharged);
    // The bounds: the base 4 to 64 px, the height 4 to 96 px; an invalid color or rule is ignored.
    style->setBaseSize(1.0);
    QCOMPARE(style->baseSize(), 4.0);
    style->setBaseSize(500.0);
    QCOMPARE(style->baseSize(), 64.0);
    style->setHeight(1.0);
    QCOMPARE(style->height(), 4.0);
    style->setHeight(500.0);
    QCOMPARE(style->height(), 96.0);
    style->setColor(QColor());
    QCOMPARE(style->color(), surchargeConeColor());
    style->setRule(SurchargeStyle::Rule(SurchargeStyle::Flooding + 1));
    QCOMPARE(style->rule(), SurchargeStyle::Surcharged);
    style->setRule(SurchargeStyle::Rule(-1));
    QCOMPARE(style->rule(), SurchargeStyle::Surcharged);

    // An edit repaints the layer.
    QSignalSpy repaint(results.get(), &SWMMResultsLayer::repaintRequested);
    const QColor blue(20, 120, 220, 128);
    style->setColor(blue);
    QVERIFY(repaint.count() >= 1);
    style->setBaseSize(28.0);
    style->setHeight(48.0);
    QVERIFY(repaint.count() >= 3);

    // The color (its alpha times the row's and the layer's opacity) and the sizes, at period 2,
    // where J1's head is at its rim.
    const auto network = buildNetworkSnapshot(*layer, *m_frame);
    results->setCurrentTimeStep(2);
    {
        const auto surcharge = buildSurcharge(*results, *network, *m_frame);
        QVERIFY(surcharge && surcharge->count == 1);
        QCOMPARE(surcharge->baseSize, 28.0f);
        QCOMPARE(surcharge->height, 48.0f);
        const QColor color = unpack(surcharge->chunks.front().cones.front().color);
        QCOMPARE(color.rgb(), blue.rgb());
        QVERIFY2(std::abs(color.alpha() - 128) <= 1, qPrintable(QString::number(color.alpha())));
    }
    row->setOpacity(0.5);
    {
        const auto surcharge = buildSurcharge(*results, *network, *m_frame);
        QVERIFY(surcharge && surcharge->count == 1);
        const QColor color = unpack(surcharge->chunks.front().cones.front().color);
        QVERIFY2(std::abs(color.alpha() - 64) <= 1, qPrintable(QString::number(color.alpha())));
    }
    row->setOpacity(1.0);

    // Flooding: per period, cones exactly where the .out's overflow is over 0; J1's head stands
    // over its crown (the engine's surcharge) longer than it floods, and neither rule marks that.
    style->setRule(SurchargeStyle::Flooding);
    QCOMPARE(style->rule(), SurchargeStyle::Flooding);
    int flooded = 0;
    int surchargedOnly = 0;
    for (int p = 0; p < int(j1.size()); ++p) {
        results->setCurrentTimeStep(p);
        const auto surcharge = buildSurcharge(*results, *network, *m_frame);
        QVERIFY2(surcharge, qPrintable(QStringLiteral("period %1").arg(p)));
        std::set<QString> expected;
        for (const auto &[name, series] : overflow)
            if (series[std::size_t(p)] > 0.0)
                expected.insert(name);
        std::set<QString> cones;
        for (const SurchargeChunk &chunk : surcharge->chunks)
            for (const quint32 feature : chunk.features)
                cones.insert(featureName(*layer, network->features[feature]));
        const auto names = [](const std::set<QString> &set) {
            return QStringList(set.cbegin(), set.cend()).join(QLatin1Char(','));
        };
        QVERIFY2(cones == expected,
                 qPrintable(QStringLiteral("period %1: cones on {%2}, flooding {%3}")
                                .arg(p)
                                .arg(names(cones), names(expected))));
        if (!expected.empty())
            ++flooded;
        else if (j1[std::size_t(p)] > 11.5)
            ++surchargedOnly;
    }
    QVERIFY(flooded >= 1 && surchargedOnly >= 1);
    // A station without a rim (an outfall's) floods too.
    {
        NetworkSnapshot noCrowns = *network;
        for (NetworkStation &s : noCrowns.stations)
            s.surchargeHead = std::numeric_limits<double>::quiet_NaN();
        results->setCurrentTimeStep(2);
        const auto surcharge = buildSurcharge(*results, noCrowns, *m_frame);
        QVERIFY(surcharge && surcharge->count == 1);
    }

    // Saved with the row, by name.
    QCOMPARE(style->toJson().value(QStringLiteral("rule")).toString(), QStringLiteral("flooding"));
    const QJsonObject saved = ISublayerHost::saveSublayersToJson(*results);
    auto other = std::make_unique<SWMMResultsLayer>(run.out, layer, m_ws);
    QVERIFY(other->openResults(warnings, errors));
    ISublayerHost::loadSublayersFromJson(*other, saved);
    const SurchargeStyle *loaded = other->surchargeSublayer()->surchargeStyle();
    QCOMPARE(loaded->color().rgba(), blue.rgba());
    QCOMPARE(loaded->baseSize(), 28.0);
    QCOMPARE(loaded->height(), 48.0);
    QCOMPARE(loaded->rule(), SurchargeStyle::Flooding);
    // A row saved without a style (a project from before R40b) keeps the defaults.
    QJsonObject bare = saved;
    QJsonArray rows = bare.value(QStringLiteral("sublayers")).toArray();
    for (int i = 0; i < rows.size(); ++i) {
        QJsonObject r = rows.at(i).toObject();
        if (r.value(QStringLiteral("id")).toString() == row->id()) {
            QVERIFY(r.contains(QStringLiteral("style")));
            r.remove(QStringLiteral("style"));
            rows.replace(i, r);
        }
    }
    bare.insert(QStringLiteral("sublayers"), rows);
    auto fresh = std::make_unique<SWMMResultsLayer>(run.out, layer, m_ws);
    QVERIFY(fresh->openResults(warnings, errors));
    ISublayerHost::loadSublayersFromJson(*fresh, bare);
    const SurchargeStyle *kept = fresh->surchargeSublayer()->surchargeStyle();
    QCOMPARE(kept->color(), surchargeConeColor());
    QCOMPARE(kept->baseSize(), kSurchargeConeBase);
    QCOMPARE(kept->height(), kSurchargeConeHeight);
    QCOMPARE(kept->rule(), SurchargeStyle::Surcharged);
    fresh.reset();
    other.reset();
    results.reset();
}

void TestSceneNetwork::surchargeConeEditorEditsTheRow()
{
    // R40b: the results layer's style dialog opened on the row (the layer tree's "Properties…",
    // enabled once the row has a style) shows the cone's page: the row's show and opacity, then
    // Color, Base, Height and the rule, live both ways with the style. Cancel restores the style.
    using OpenSWMM::Render::SurchargeStyle;
    using openswmmvis::ui::ColorButton;
    SurchargeRun run;
    QVERIFY(run.run());
    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, run.inp, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    auto results = std::make_unique<SWMMResultsLayer>(run.out, window->modelLayer(), m_ws);
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    auto *row = results->surchargeSublayer();
    QVERIFY(row && row->style());
    SurchargeStyle *style = row->surchargeStyle();

    auto dialog =
        std::make_unique<openswmmvis::ui::LayerStyleDialog>(results.get(), row->id(), nullptr);
    auto *page = dialog->findChild<QWidget *>(QStringLiteral("surchargeConePage"));
    QVERIFY2(page, "the dialog opened on the row shows no cone page");
    auto *color = page->findChild<ColorButton *>(QStringLiteral("surchargeConeColor"));
    auto *base = page->findChild<QDoubleSpinBox *>(QStringLiteral("surchargeConeBase"));
    auto *height = page->findChild<QDoubleSpinBox *>(QStringLiteral("surchargeConeHeight"));
    auto *rule = page->findChild<QComboBox *>(QStringLiteral("surchargeConeRule"));
    QVERIFY(color && base && height && rule);
    QCheckBox *show = nullptr;
    for (QCheckBox *box : page->findChildren<QCheckBox *>())
        if (box->text() == QStringLiteral("Show the surcharge cones in the 3D view"))
            show = box;
    QVERIFY(show);
    QCOMPARE(base->minimum(), 4.0);
    QCOMPARE(base->maximum(), 64.0);
    QCOMPARE(base->suffix(), QStringLiteral(" px"));
    QCOMPARE(height->minimum(), 4.0);
    QCOMPARE(height->maximum(), 96.0);
    QCOMPARE(height->suffix(), QStringLiteral(" px"));
    QCOMPARE(rule->count(), 2);
    QCOMPARE(rule->itemData(0).toInt(), int(SurchargeStyle::Surcharged));
    QCOMPARE(rule->itemData(1).toInt(), int(SurchargeStyle::Flooding));

    // The style's values.
    QCOMPARE(color->color().rgba(), surchargeConeColor().rgba());
    QCOMPARE(base->value(), kSurchargeConeBase);
    QCOMPARE(height->value(), kSurchargeConeHeight);
    QCOMPARE(rule->currentIndex(), 0);
    QVERIFY(show->isChecked());

    // Edits reach the style and the row.
    color->setColor(QColor(10, 200, 30));
    QCOMPARE(style->color().rgba(), QColor(10, 200, 30).rgba());
    base->setValue(20.0);
    QCOMPARE(style->baseSize(), 20.0);
    height->setValue(40.0);
    QCOMPARE(style->height(), 40.0);
    rule->setCurrentIndex(1);
    QCOMPARE(style->rule(), SurchargeStyle::Flooding);
    show->setChecked(false);
    QVERIFY(!row->isVisible());
    show->setChecked(true);

    // The style's changes reach the editors.
    style->setColor(QColor(1, 2, 3));
    QCOMPARE(color->color().rgba(), QColor(1, 2, 3).rgba());
    style->setBaseSize(30.0);
    QCOMPARE(base->value(), 30.0);
    style->setHeight(50.0);
    QCOMPARE(height->value(), 50.0);
    style->setRule(SurchargeStyle::Surcharged);
    QCOMPARE(rule->currentIndex(), 0);
    style->setRule(SurchargeStyle::Flooding);

    // Cancel restores the style.
    auto *buttons = dialog->findChild<QDialogButtonBox *>();
    QVERIFY(buttons && buttons->button(QDialogButtonBox::Cancel));
    buttons->button(QDialogButtonBox::Cancel)->click();
    QCOMPARE(style->color(), surchargeConeColor());
    QCOMPARE(style->baseSize(), kSurchargeConeBase);
    QCOMPARE(style->height(), kSurchargeConeHeight);
    QCOMPARE(style->rule(), SurchargeStyle::Surcharged);
    dialog.reset();
    results.reset();
}

void TestSceneNetwork::resultColorsRecolorTheNetwork()
{
    // P4.6a (R11): one color per feature, from the results layer, over the snapshot's own colors.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const Place middle = {"C2", 0.5 * (kNodes[1].x + kNodes[2].x), kNodes[1].y};
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldOf(*m_frame, middle), 600.0, 0.0, 0.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    const auto pixelOf = [&](const Place &place) {
        const std::optional<QPointF> at = camera.pixelAt(worldOf(*m_frame, place));
        return at ? QPoint(int(std::floor(at->x())), int(std::floor(at->y()))) : QPoint(-1, -1);
    };
    const QPoint c2 = pixelOf(middle);
    const QPoint j2 = pixelOf(kNodes[1]);
    QVERIFY(QRect(0, 0, 400, 300).contains(c2) && QRect(0, 0, 400, 300).contains(j2));

    // Junctions large, with an outline wide enough to have pixels of its own color.
    const SWMMElementSymbol junction = m_layer->junctionSymbol();
    SWMMElementSymbol wide = junction;
    wide.size = 16.0;
    wide.outlineWidth = 4.0;
    m_layer->setJunctionSymbol(wide);
    const auto network = buildNetworkSnapshot(*m_layer, *m_frame);
    m_layer->setJunctionSymbol(junction);
    const auto featureOf = [&](NetworkFeature::Kind kind, SWMMModelLayer::Category category,
                               const QString &name) {
        int soa = -1;
        for (int row = 0; row < m_layer->categoryCount(category); ++row)
            if (m_layer->objectNameAt(category, row) == name)
                soa = m_layer->soaIndexAt(category, row);
        for (std::size_t f = 0; f < network->features.size(); ++f)
            if (network->features[f].kind == kind && network->features[f].index == soa)
                return int(f);
        return -1;
    };
    const int c2Feature =
        featureOf(NetworkFeature::Link, SWMMModelLayer::CatConduits, QStringLiteral("C2"));
    const int j2Feature =
        featureOf(NetworkFeature::Node, SWMMModelLayer::CatJunctions, QStringLiteral("J2"));
    QVERIFY(c2Feature >= 0 && j2Feature >= 0);
    int c2Pieces = 0;
    int j2Glyphs = 0;
    for (const NetworkChunk &chunk : network->chunks) {
        c2Pieces += int(std::count(chunk.segmentFeatures.cbegin(), chunk.segmentFeatures.cend(),
                                   quint32(c2Feature)));
        j2Glyphs += int(std::count(chunk.markerFeatures.cbegin(), chunk.markerFeatures.cend(),
                                   quint32(j2Feature)));
    }

    const QColor flow(220, 20, 160);
    const QColor depth(20, 200, 60);
    auto colors = std::make_shared<ResultColorsSnapshot>();
    colors->colors.assign(network->features.size(), 0u);
    colors->colors[std::size_t(c2Feature)] = pack(flow);
    colors->colors[std::size_t(j2Feature)] = pack(depth);
    colors->networkRevision = network->revision;
    colors->revision = 1;

    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(network);
    pass->setSelection(buildSelectionSnapshot(*m_layer, *network));
    const QImage plain = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!plain.isNull());
    QCOMPARE(pass->stats().resultColored, 0);

    pass->setResultColors(colors);
    const QImage recolored = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!recolored.isNull());
    QCOMPARE(pass->stats().resultColored, c2Pieces + j2Glyphs);

    m_layer->setSelectedElementNames({QStringLiteral("C2"), QStringLiteral("J2")});
    pass->setSelection(buildSelectionSnapshot(*m_layer, *network));
    m_layer->setSelectedElementNames({});
    const QImage selected = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!selected.isNull());

    auto stale = std::make_shared<ResultColorsSnapshot>(*colors);
    stale->networkRevision = network->revision + 1;
    stale->revision = 2;
    pass->setSelection(buildSelectionSnapshot(*m_layer, *network));
    pass->setResultColors(stale);
    const QImage other = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!other.isNull());
    QCOMPARE(pass->stats().resultColored, 0);

    plain.save(outputDir() + QStringLiteral("/results_plain.png"));
    recolored.save(outputDir() + QStringLiteral("/results_colored.png"));
    selected.save(outputDir() + QStringLiteral("/results_selected.png"));
    other.save(outputDir() + QStringLiteral("/results_other_network.png"));

    const auto near = [](const QColor &seen, const QColor &expected) {
        return colorDistance(seen, expected) <= 8;
    };
    QVERIFY2(!near(plain.pixelColor(c2), flow), "C2's own color is the result color");
    QVERIFY2(near(recolored.pixelColor(c2), flow), qPrintable(recolored.pixelColor(c2).name()));
    QVERIFY2(near(recolored.pixelColor(j2), depth), qPrintable(recolored.pixelColor(j2).name()));
    // The glyph's outline: the result color darker(130), as the 2D results layer draws it.
    const int radius = int(std::ceil(0.5 * wide.size + wide.outlineWidth));
    bool outlined = false;
    for (int dx = 1; dx <= radius && !outlined; ++dx)
        outlined = near(recolored.pixelColor(j2.x() - dx, j2.y()), depth.darker(130));
    QVERIFY2(outlined, "no darker outline around J2's result color");
    const QColor pen = PreferencesManager::instance()->selectionPen(QStringLiteral("link")).color();
    QVERIFY2(near(selected.pixelColor(c2), pen), qPrintable(selected.pixelColor(c2).name()));
    QVERIFY2(near(other.pixelColor(c2), plain.pixelColor(c2)),
             qPrintable(other.pixelColor(c2).name()));
}

void TestSceneNetwork::resultChannelsSizeTheNetwork()
{
    // C3: a results row's renderer or size channel sizes, shapes, widens and dashes features per
    // step through ResultColorsSnapshot's geometry channels, beside the colors.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const Place middle = {"C2", 0.5 * (kNodes[1].x + kNodes[2].x), kNodes[1].y};
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldOf(*m_frame, middle), 600.0, 0.0, 0.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    const auto pixelOf = [&](const Place &place) {
        const std::optional<QPointF> at = camera.pixelAt(worldOf(*m_frame, place));
        return at ? QPoint(int(std::floor(at->x())), int(std::floor(at->y()))) : QPoint(-1, -1);
    };
    const QPoint c2 = pixelOf(middle);
    const QPoint j2 = pixelOf(kNodes[1]);
    QVERIFY(QRect(40, 40, 320, 220).contains(c2) && QRect(40, 40, 320, 220).contains(j2));

    const auto network = buildNetworkSnapshot(*m_layer, *m_frame);
    const auto featureOf = [&](NetworkFeature::Kind kind, SWMMModelLayer::Category category,
                               const QString &name) {
        int soa = -1;
        for (int row = 0; row < m_layer->categoryCount(category); ++row)
            if (m_layer->objectNameAt(category, row) == name)
                soa = m_layer->soaIndexAt(category, row);
        for (std::size_t f = 0; f < network->features.size(); ++f)
            if (network->features[f].kind == kind && network->features[f].index == soa)
                return int(f);
        return -1;
    };
    const int c2Feature =
        featureOf(NetworkFeature::Link, SWMMModelLayer::CatConduits, QStringLiteral("C2"));
    const int j2Feature =
        featureOf(NetworkFeature::Node, SWMMModelLayer::CatJunctions, QStringLiteral("J2"));
    QVERIFY(c2Feature >= 0 && j2Feature >= 0);
    int c2Pieces = 0;
    int j2Glyphs = 0;
    for (const NetworkChunk &chunk : network->chunks) {
        c2Pieces += int(std::count(chunk.segmentFeatures.cbegin(), chunk.segmentFeatures.cend(),
                                   quint32(c2Feature)));
        j2Glyphs += int(std::count(chunk.markerFeatures.cbegin(), chunk.markerFeatures.cend(),
                                   quint32(j2Feature)));
    }
    QVERIFY(c2Pieces > 0 && j2Glyphs > 0);

    // J2 22 px across and square, C2 9 px wide and dashed; every other feature keeps its own.
    auto channels = std::make_shared<ResultColorsSnapshot>();
    channels->colors.assign(network->features.size(), 0u);
    channels->sizes.assign(network->features.size(), 0.0f);
    channels->shapes.assign(network->features.size(), -1.0f);
    channels->widths.assign(network->features.size(), 0.0f);
    channels->dashes.assign(network->features.size(), -1.0f);
    channels->sizes[std::size_t(j2Feature)] = 22.0f;
    channels->shapes[std::size_t(j2Feature)] = float(int(OpenSWMM::Render::MarkerShape::Square));
    channels->widths[std::size_t(c2Feature)] = 9.0f;
    channels->dashes[std::size_t(c2Feature)] = float(Qt::DashLine);
    channels->networkRevision = network->revision;
    channels->revision = 1;

    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(network);
    pass->setSelection(buildSelectionSnapshot(*m_layer, *network));
    const QImage plain = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!plain.isNull());
    QCOMPARE(pass->stats().resultSized, 0);
    QCOMPARE(pass->stats().resultWidened, 0);

    pass->setResultColors(channels);
    const QImage sized = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!sized.isNull());
    QCOMPARE(pass->stats().resultSized, j2Glyphs);
    QCOMPARE(pass->stats().resultWidened, c2Pieces);
    plain.save(outputDir() + QStringLiteral("/channels_plain.png"));
    sized.save(outputDir() + QStringLiteral("/channels_sized.png"));

    // 9 px above J2's center: outside its 8 px glyph and casing, inside the 22 px glyph. 4 px off
    // C2's axis: outside the 3 px line, inside the 9 px one. The references are the background.
    const QPoint aboveJ2 = j2 + QPoint(0, -9);
    const QPoint besideC2 = c2 + QPoint(0, 4);
    const QColor skyJ2 = plain.pixelColor(j2 + QPoint(0, -40));
    const QColor skyC2 = plain.pixelColor(c2 + QPoint(0, 40));
    QVERIFY2(colorDistance(plain.pixelColor(aboveJ2), skyJ2) <= 8,
             "9 px above J2 is background at the glyph's own size");
    QVERIFY2(colorDistance(sized.pixelColor(aboveJ2), skyJ2) > 8,
             "9 px above J2 is painted at the result size");
    QVERIFY2(colorDistance(plain.pixelColor(besideC2), skyC2) <= 8,
             "4 px off C2 is background at the line's own width");
    QVERIFY2(colorDistance(sized.pixelColor(besideC2), skyC2) > 8,
             "4 px off C2 is painted at the result width");
}

void TestSceneNetwork::groundRingsKeepTheirStyleUnderResults()
{
    // R39 under results (owner 2026-12-09): a ring where a node meets the ground keeps its ground
    // style. A shown results row's size and shape (C2) and the step's color, size and shape (C3)
    // reach the glyph, the body and the stem, never the ring.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SurchargeRun run;
    QVERIFY(run.run());
    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, run.inp, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    auto results = std::make_unique<SWMMResultsLayer>(run.out, layer, m_ws);
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    OpenSWMM::Render::FeatureSublayer *junctions =
        results->featureSublayer(SWMMModelLayer::CatJunctions);
    QVERIFY(junctions && junctions->pointStyle());
    junctions->setVisible(true);
    junctions->pointStyle()->setMarkerSizePx(40.0);
    junctions->pointStyle()->setShape(OpenSWMM::Render::PointFeatureSublayerStyle::Square);

    // J2's ring: 30 px with a 4 px rim in its own color, under the row's 40 px squares.
    const SWMMElementSymbol junction = layer->junctionSymbol();
    SWMMElementSymbol ringed = junction;
    ringed.groundSize = 30.0;
    ringed.groundOutlineWidth = 4.0;
    ringed.groundOutlineColor = QColor(200, 100, 50);
    ringed.groundOpacity = 1.0;
    layer->setJunctionSymbol(ringed);
    PlateauHeights plateau;
    HeightField field;
    field.setProvider(&plateau);
    const auto network = buildNetworkSnapshot(*layer, *m_frame, &field, NetworkPlacement::AtInverts,
                                              false, results.get());
    QVERIFY(network->elevated);
    const Vec3d j2 = worldAt(*m_frame, kNodes[1], 1000.0);
    const std::vector<PlacedMarker> markers = markersOf(*network);
    const PlacedMarker *ring = markerAt(markers, j2);
    QVERIFY(ring);
    QCOMPARE(featureName(*layer, network->features[ring->feature]), QStringLiteral("J2"));
    QCOMPARE(ring->marker.ground, 1.0f);
    // Not the row's 40 px squares.
    QCOMPARE(ring->marker.size, 30.0f);
    QCOMPARE(int(ring->marker.shape), int(junction.markerShape));
    int j2Pieces = 0; // the stem and the body
    for (const NetworkChunk &chunk : network->chunks)
        j2Pieces += int(std::count(chunk.segmentFeatures.cbegin(), chunk.segmentFeatures.cend(),
                                   ring->feature));
    QVERIFY(j2Pieces > 0);

    // J2 green, 40 px and square from the results: the stem and the body take the color, the ring
    // keeps its rim.
    const QColor green(20, 200, 40);
    auto colors = std::make_shared<ResultColorsSnapshot>();
    colors->colors.assign(network->features.size(), 0u);
    colors->sizes.assign(network->features.size(), 0.0f);
    colors->shapes.assign(network->features.size(), -1.0f);
    colors->widths.assign(network->features.size(), 0.0f);
    colors->dashes.assign(network->features.size(), -1.0f);
    colors->colors[ring->feature] = pack(green);
    colors->sizes[ring->feature] = 40.0f;
    colors->shapes[ring->feature] = float(int(OpenSWMM::Render::MarkerShape::Square));
    colors->networkRevision = network->revision;
    colors->revision = 1;

    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(j2, 600.0, 0.0, 0.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    const std::optional<QPointF> at = camera.pixelAt(j2);
    QVERIFY(at);
    // 13 px north of J2 seen from above: inside the rim (11 to 15 px), off the conduits.
    const QPoint rim(int(std::floor(at->x())), int(std::floor(at->y() - 13.0)));
    GlobeRenderer plain;
    plain.setHeightProvider(&plateau);
    const QImage without = drawOffscreen(*device.rhi, plain, input);
    QVERIFY(!without.isNull());
    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(network);
    const QImage own = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!own.isNull());
    QCOMPARE(pass->stats().resultColored, 0);
    pass->setResultColors(colors);
    const QImage colored = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!colored.isNull());
    own.save(outputDir() + QStringLiteral("/ring_own.png"));
    colored.save(outputDir() + QStringLiteral("/ring_colored.png"));
    QCOMPARE(pass->stats().resultColored, j2Pieces); // the stem and the body, not the ring
    QCOMPARE(pass->stats().resultSized, 0);
    const QColor background = without.pixelColor(rim);
    const QColor rimColor = over(QColor(200, 100, 50), background);
    QVERIFY2(colorDistance(rimColor, over(green, background)) > 40, "green matches the rim");
    QVERIFY2(colorDistance(own.pixelColor(rim), rimColor) <= 8,
             qPrintable(QStringLiteral("the rim is %1").arg(own.pixelColor(rim).name())));
    QVERIFY2(
        colorDistance(colored.pixelColor(rim), rimColor) <= 8,
        qPrintable(
            QStringLiteral("the rim under results is %1").arg(colored.pixelColor(rim).name())));
}

void TestSceneNetwork::gagesAndOutletLinesFollowThe2DMap()
{
    // P4.6b (R12): scene_network.inp with its gage G1 placed (the shared fixture leaves it off
    // the map, so the other cases count nodes only).
    constexpr Place kGage = {"G1", 1160700.0, 7430050.0};
    const QString inp = outputDir() + QStringLiteral("/scene_network_gage.inp");
    QFile::remove(inp);
    QVERIFY(QFile::copy(fixture(QStringLiteral("scene_network.inp")), inp));
    QFile file(inp);
    QVERIFY(file.setPermissions(file.permissions() | QFileDevice::WriteOwner));
    QVERIFY(file.open(QIODevice::Append));
    file.write(QStringLiteral("\n[SYMBOLS]\n;;Gage X Y\nG1 %1 %2\n")
                   .arg(kGage.x, 0, 'f', 1)
                   .arg(kGage.y, 0, 'f', 1)
                   .toUtf8());
    file.close();
    std::unique_ptr<OpenSWMMVisWorkspace> ws(OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
    std::unique_ptr<SWMMVisProjectWindow> window(new SWMMVisProjectWindow(ws.get(), inp, nullptr));
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);

    const auto gagesOf = [](const NetworkSnapshot &network) {
        std::vector<std::pair<const NetworkChunk *, std::size_t>> found;
        for (const NetworkChunk &chunk : network.chunks)
            for (std::size_t i = 0; i < chunk.markers.size(); ++i)
                if (network.features[chunk.markerFeatures[i]].kind == NetworkFeature::Gage)
                    found.emplace_back(&chunk, i);
        return found;
    };
    const auto network = buildNetworkSnapshot(*layer, *m_frame);
    const auto gages = gagesOf(*network);
    QCOMPARE(int(gages.size()), 1);
    const NetworkChunk &chunk = *gages[0].first;
    const NetworkMarker &glyph = chunk.markers[gages[0].second];
    const quint32 gageFeature = chunk.markerFeatures[gages[0].second];
    QCOMPARE(network->features[gageFeature].index, 0);
    QVERIFY((toWorld(chunk.anchor, glyph.position) - worldOf(*m_frame, kGage)).length() <=
            kFloatBudget);
    const SWMMElementSymbol symbol = layer->rainGageSymbol();
    QCOMPARE(unpack(glyph.fill).rgba(), symbol.fillColor.rgba());
    QCOMPARE(unpack(glyph.outline).rgba(), symbol.outlineColor.rgba());
    QCOMPARE(double(glyph.size), std::max(symbol.size, 8.0)); // R20: 8 px at least
    QCOMPARE(int(glyph.shape), int(symbol.markerShape));
    QCOMPARE(unpack(glyph.selectedFill).rgba(),
             PreferencesManager::instance()->selectionBrush(QStringLiteral("gage")).color().rgba());

    // Selected and picked like a node.
    layer->setSelectedElementNames({QStringLiteral("G1")});
    const auto selection = buildSelectionSnapshot(*layer, *network);
    layer->setSelectedElementNames({});
    QCOMPARE(int(selection->flags[gageFeature]), 1);
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldOf(*m_frame, kGage), 600.0, 0.0, 0.0);
    const std::optional<QPointF> at = camera.view().pixelAt(worldOf(*m_frame, kGage));
    QVERIFY(at);
    const std::optional<NetworkPick> pick =
        pickNetwork(*network, camera.view(), *at, *m_frame, nullptr);
    QVERIFY(pick);
    QCOMPARE(pick->feature, gageFeature);

    // S1's outlet line, among the outlines: from inside S1 to J1, in the 2D outlet-line pens.
    int s1 = -1;
    for (std::size_t f = 0; f < network->features.size(); ++f)
        if (network->features[f].kind == NetworkFeature::Subcatchment)
            s1 = int(f);
    QVERIFY(s1 >= 0);
    const Vec3d j1 = worldOf(*m_frame, kNodes[0]);
    int outletPieces = 0;
    bool reachesJ1 = false;
    for (const NetworkChunk &c : network->chunks)
        for (std::size_t i = 0; i < c.segments.size(); ++i) {
            const NetworkSegment &piece = c.segments[i];
            if (c.segmentFeatures[i] != quint32(s1) || piece.color != pack(kOutletLineColor))
                continue;
            ++outletPieces;
            QVERIFY(i < c.outlineSegments);
            QCOMPARE(piece.width, 3.0f); // R20: the 2D 1.5 widened to 3 px in 3D
            QCOMPARE(piece.selectedColor, pack(kSelectedOutletLineColor));
            QCOMPARE(piece.selectedWidth, 3.0f); // no thinner than the line
            QCOMPARE(piece.onSurface, 1.0f);
            reachesJ1 = reachesJ1 || (toWorld(c.anchor, piece.b) - j1).length() <= kFloatBudget;
        }
    QVERIFY(outletPieces > 0);
    QVERIFY2(reachesJ1, "S1's outlet line does not end at J1");

    // The kinds' toggles.
    layer->setShowRainGages(false);
    QVERIFY(gagesOf(*buildNetworkSnapshot(*layer, *m_frame)).empty());
    layer->setShowRainGages(true);
    layer->setShowSubcatchments(false);
    const auto withoutAreas = buildNetworkSnapshot(*layer, *m_frame);
    layer->setShowSubcatchments(true);
    for (const NetworkChunk &c : withoutAreas->chunks)
        QCOMPARE(c.outlineSegments, std::size_t(0));
}

void TestSceneNetwork::flowArrowsPointDownstream()
{
    // P4.6c (R13): the 2D renderer's arrowheads (appendFlowArrowColored), one per link.
    const SWMMElementSymbol conduit = m_layer->conduitSymbol();
    SWMMElementSymbol arrowed = conduit;
    arrowed.showArrows = true;
    arrowed.arrowSize = 20.0;
    arrowed.arrowWidth = 12.0;
    arrowed.arrowColor = QColor(200, 30, 200);
    arrowed.arrowOnlyWhenFlowPos = false;
    const auto build = [&](const SWMMElementSymbol &symbol, const HeightField *heights) {
        m_layer->setConduitSymbol(symbol);
        auto network = buildNetworkSnapshot(*m_layer, *m_frame, heights);
        m_layer->setConduitSymbol(conduit);
        return network;
    };
    struct Placed {
        Vec3d position;
        Vec3d toward;
        NetworkArrow arrow;
    };
    const auto arrowsOf = [](const NetworkSnapshot &network) {
        std::vector<Placed> out;
        for (const NetworkChunk &chunk : network.chunks)
            for (const NetworkArrow &arrow : chunk.arrows)
                out.push_back({toWorld(chunk.anchor, arrow.position),
                               toWorld(chunk.anchor, arrow.toward), arrow});
        return out;
    };

    const auto network = build(arrowed, nullptr);
    const std::vector<Placed> arrows = arrowsOf(*network);
    QCOMPARE(int(arrows.size()), 3);
    QCOMPARE(network->arrowCount(), std::size_t(3));
    const Place c2Middle = {"C2", 0.5 * (kNodes[1].x + kNodes[2].x), kNodes[1].y};
    struct Expected {
        Place at;
        Place from;
        Place to;
    };
    // C1's half length is its bend; the head points along the piece that reaches it (as 2D).
    const Expected expected[] = {
        {kBend, kNodes[0], kBend},
        {c2Middle, kNodes[1], kNodes[2]},
        {{"C3", kNodes[3].x, 0.5 * (kNodes[3].y + kNodes[0].y)}, kNodes[3], kNodes[0]}};
    for (const Expected &e : expected) {
        const Vec3d at = worldOf(*m_frame, e.at);
        const auto found = std::find_if(arrows.cbegin(), arrows.cend(), [&](const Placed &a) {
            return (a.position - at).length() <= kFloatBudget;
        });
        QVERIFY2(found != arrows.cend(), e.at.name);
        const Vec3d downstream = worldOf(*m_frame, e.to) - worldOf(*m_frame, e.from);
        const Vec3d heading = found->toward - found->position;
        QVERIFY2(heading.length() > 0.0, e.at.name);
        QVERIFY2(heading.dot(downstream) > 0.99 * heading.length() * downstream.length(),
                 e.at.name);
        QCOMPARE(found->arrow.color, pack(arrowed.arrowColor));
        QCOMPARE(found->arrow.length, 20.0f);
        QCOMPARE(found->arrow.width, 12.0f);
    }

    // With a terrain, on the axis: C2's middle at 9 m (inverts 9 and 8 m, half its 1 m depth).
    PlateauHeights plateau(30.0f);
    HeightField field;
    field.setProvider(&plateau);
    const auto elevated = build(arrowed, &field);
    QVERIFY(elevated->elevated);
    bool onTheAxis = false;
    for (const Placed &a : arrowsOf(*elevated))
        onTheAxis = onTheAxis || (a.position - worldAt(*m_frame, c2Middle, 9.0)).length() <= 0.01;
    QVERIFY2(onTheAxis, "C2's arrow is not on its axis");

    // Off; and only with positive flow before any run (the engine's flows are 0).
    QCOMPARE(build(conduit, nullptr)->arrowCount(), std::size_t(0));
    SWMMElementSymbol positiveOnly = arrowed;
    positiveOnly.arrowOnlyWhenFlowPos = true;
    QCOMPARE(build(positiveOnly, nullptr)->arrowCount(), std::size_t(0));

    // Offscreen, plan view over C2's middle: the head points east (downstream), over the link.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldOf(*m_frame, c2Middle), 600.0, 0.0, 0.0);
    const std::optional<QPointF> at = camera.pixelAt(worldOf(*m_frame, c2Middle));
    QVERIFY(at);
    const QPoint middle(int(std::floor(at->x())), int(std::floor(at->y())));
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(network);
    const QImage image = drawOffscreen(*device.rhi, renderer, inputFor(camera));
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/arrows.png"));
    QCOMPARE(pass->stats().arrows, 3);
    const QColor arrow = arrowed.arrowColor;
    // The head spans 20 px along C2 and 12 across its base: 8 px behind the middle and 4 px
    // north is inside it, 8 px ahead and 4 px north outside.
    QVERIFY2(colorDistance(image.pixelColor(middle), arrow) <= 8,
             qPrintable(image.pixelColor(middle).name()));
    QVERIFY2(colorDistance(image.pixelColor(middle + QPoint(-8, -4)), arrow) <= 8,
             qPrintable(image.pixelColor(middle + QPoint(-8, -4)).name()));
    QVERIFY2(colorDistance(image.pixelColor(middle + QPoint(8, -4)), arrow) > 40,
             qPrintable(image.pixelColor(middle + QPoint(8, -4)).name()));
}

void TestSceneNetwork::thinSymbolsWidenIn3D()
{
    // R20 (owner, 2026-12-07: "too thin / small"): in 3D a link and an outlet line are at least
    // 3 px wide, a stem 2 px, a node or gage glyph 8 px across; a wider symbol keeps its size.
    const SWMMElementSymbol conduit = m_layer->conduitSymbol();
    const SWMMElementSymbol junction = m_layer->junctionSymbol();
    const SWMMElementSymbol storage = m_layer->storageSymbol();
    const auto restore = qScopeGuard([&] {
        m_layer->setConduitSymbol(conduit);
        m_layer->setJunctionSymbol(junction);
        m_layer->setStorageSymbol(storage);
    });
    SWMMElementSymbol thin = conduit;
    thin.size = 0.5; // 1 px in 2D
    m_layer->setConduitSymbol(thin);
    // R39: on the terrain a node is marked by its ground ring unless its style is the glyph.
    SWMMElementSymbol small = junction;
    small.size = 4.0;
    small.groundMarker = SWMMElementSymbol::GroundMarker::Glyph;
    m_layer->setJunctionSymbol(small);
    SWMMElementSymbol large = storage;
    large.size = 14.0;
    large.groundMarker = SWMMElementSymbol::GroundMarker::Glyph;
    m_layer->setStorageSymbol(large);

    PlateauHeights plateau;
    HeightField field;
    field.setProvider(&plateau);
    const auto network = buildNetworkSnapshot(*m_layer, *m_frame, &field);
    QVERIFY(network->elevated);
    int links = 0;
    int stems = 0;
    for (const auto &[feature, list] : piecesByFeature(*network)) {
        const NetworkFeature::Kind kind = network->features[feature].kind;
        for (const Piece &piece : list) {
            if (kind == NetworkFeature::Link) {
                ++links;
                QCOMPARE(piece.segment.width, 3.0f);
            } else if (kind == NetworkFeature::Node) {
                ++stems;
                QCOMPARE(piece.segment.width, 2.0f);
            }
        }
    }
    QVERIFY(links > 0);
    QVERIFY(stems > 0);
    const std::vector<PlacedMarker> markers = markersOf(*network);
    const PlacedMarker *j1 = markerAt(markers, worldAt(*m_frame, kNodes[0], 1000.0));
    QVERIFY(j1);
    QCOMPARE(j1->marker.size, 8.0f);
    const PlacedMarker *su1 = markerAt(markers, worldAt(*m_frame, kNodes[3], 1000.0));
    QVERIFY(su1);
    QCOMPARE(su1->marker.size, 14.0f);
}

void TestSceneNetwork::linesAndGlyphsWearAContrastCasing()
{
    // R19 (owner, 2026-12-08, accepted): seen from above with no terrain, across C2's middle each
    // pixel is the link's paint over a 1 px casing in the contrast color of that paint (near-black
    // or white, the selection casing's rule) at 75 % of its alpha, over the ground; across J1 the
    // glyph's fill and outline over a casing in the contrast color of its outline. The expected
    // pixels come from the shaders' coverage model at each pixel's center.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const SWMMElementSymbol junction = m_layer->junctionSymbol();
    const auto restore = qScopeGuard([&] { m_layer->setJunctionSymbol(junction); });
    SWMMElementSymbol circle = junction;
    circle.markerShape = OpenSWMM::Render::MarkerShape::Circle;
    circle.size = std::max(12.0, junction.size);
    m_layer->setJunctionSymbol(circle);

    const Place middle = {"C2", 0.5 * (kNodes[1].x + kNodes[2].x), kNodes[1].y};
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldOf(*m_frame, middle), 600.0, 0.0, 0.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);

    GlobeRenderer plain;
    const QImage without = drawOffscreen(*device.rhi, plain, input);
    QVERIFY(!without.isNull());
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    const auto network = buildNetworkSnapshot(*m_layer, *m_frame);
    pass->setNetwork(network);
    const QImage with = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!with.isNull());
    with.save(outputDir() + QStringLiteral("/contrast_casing.png"));

    struct Premultiplied {
        double r = 0.0, g = 0.0, b = 0.0, a = 0.0;
    };
    const auto premultiplied = [](const QColor &c, double coverage) {
        const double a = c.alphaF() * coverage;
        return Premultiplied{c.redF() * a, c.greenF() * a, c.blueF() * a, a};
    };
    const auto overIt = [](const Premultiplied &top, const Premultiplied &under) {
        return Premultiplied{top.r + under.r * (1.0 - top.a), top.g + under.g * (1.0 - top.a),
                             top.b + under.b * (1.0 - top.a), top.a + under.a * (1.0 - top.a)};
    };
    const auto onGround = [](const Premultiplied &p, const QColor &ground) {
        return QColor::fromRgbF(float(p.r + ground.redF() * (1.0 - p.a)),
                                float(p.g + ground.greenF() * (1.0 - p.a)),
                                float(p.b + ground.blueF() * (1.0 - p.a)));
    };
    const auto casingOf = [](const QColor &paint) {
        QColor casing = OpenSWMM::Render::selectionCasingColor(paint);
        casing.setAlphaF(float(0.75 * paint.alphaF()));
        return casing;
    };
    const auto check = [&](const QPoint &pixel, const QColor &expected, const QString &what) {
        const QColor seen = with.pixelColor(pixel);
        return colorDistance(seen, expected) <= 10
                   ? QString()
                   : QStringLiteral("%1 at (%2, %3): %4, expected %5")
                         .arg(what)
                         .arg(pixel.x())
                         .arg(pixel.y())
                         .arg(seen.name(), expected.name());
    };

    // C2: the casing pass under the paint pass.
    const QColor paint = linkColor(*network);
    QVERIFY(paint.isValid());
    const QColor linkCasing = casingOf(paint);
    QVERIFY2(colorDistance(linkCasing, paint) > 40, "the casing matches the paint");
    double width = 0.0;
    for (const NetworkChunk &chunk : network->chunks)
        for (std::size_t i = 0; i < chunk.segments.size(); ++i)
            if (network->features[chunk.segmentFeatures[i]].kind == NetworkFeature::Link)
                width = chunk.segments[i].width;
    QVERIFY(width >= 3.0);
    const std::optional<QPointF> a = camera.pixelAt(worldOf(*m_frame, kNodes[1]));
    const std::optional<QPointF> b = camera.pixelAt(worldOf(*m_frame, kNodes[2]));
    const std::optional<QPointF> mid = camera.pixelAt(worldOf(*m_frame, middle));
    QVERIFY(a && b && mid);
    const QPointF along = (*b - *a) / std::hypot(b->x() - a->x(), b->y() - a->y());
    const QPointF across(-along.y(), along.x());
    const double inner = 0.5 * width;
    int casingPixels = 0;
    for (int k = -8; k <= 8; ++k) {
        const QPoint pixel = (*mid + across * k).toPoint();
        const QPointF center(pixel.x() + 0.5, pixel.y() + 0.5);
        const double dist =
            std::abs((center.x() - a->x()) * across.x() + (center.y() - a->y()) * across.y());
        const Premultiplied casing =
            premultiplied(linkCasing, std::clamp(inner + 1.0 + 0.5 - dist, 0.0, 1.0));
        const Premultiplied top = premultiplied(paint, std::clamp(inner + 0.5 - dist, 0.0, 1.0));
        const QColor ground = without.pixelColor(pixel);
        const QString failed =
            check(pixel, onGround(overIt(top, casing), ground), QStringLiteral("C2"));
        QVERIFY2(failed.isEmpty(), qPrintable(failed));
        casingPixels += (casing.a > 0.3 && top.a < 0.5) ? 1 : 0;
    }
    QVERIFY2(casingPixels >= 2, "no pixel shows C2's casing");

    // J1: fill and outline over the casing of the outline's contrast color.
    const std::vector<PlacedMarker> markers = markersOf(*network);
    const PlacedMarker *j1 = markerAt(markers, worldOf(*m_frame, kNodes[0]));
    QVERIFY(j1);
    const QColor fill = unpack(j1->marker.fill);
    const QColor outline = unpack(j1->marker.outline);
    const double outlineWidth = j1->marker.outlineWidth;
    QVERIFY(outlineWidth > 0.0 && outline.alpha() > 0);
    const QColor glyphCasing = casingOf(outline);
    const double radius = 0.5 * j1->marker.size;
    const std::optional<QPointF> center = camera.pixelAt(worldOf(*m_frame, kNodes[0]));
    QVERIFY(center);
    // West of J1, within the glyph's reach: C1, C3 and S1's outlet line meet J1 from the other
    // sides.
    int glyphCasingPixels = 0;
    const int reach = int(std::ceil(radius + 0.5 * outlineWidth + 3.0));
    for (int k = -reach; k <= 0; ++k) {
        const QPoint pixel = (*center + QPointF(k, 0.0)).toPoint();
        const QPointF p(pixel.x() + 0.5 - center->x(), pixel.y() + 0.5 - center->y());
        const double d = std::hypot(p.x(), p.y()) - radius;
        const Premultiplied fillPart = premultiplied(fill, std::clamp(0.5 - d, 0.0, 1.0));
        const Premultiplied edge =
            premultiplied(outline, std::clamp(0.5 * outlineWidth + 0.5 - std::abs(d), 0.0, 1.0));
        const Premultiplied casing =
            premultiplied(glyphCasing, std::clamp(0.5 * outlineWidth + 1.0 + 0.5 - d, 0.0, 1.0));
        const Premultiplied glyph = overIt(overIt(edge, fillPart), casing);
        const QColor ground = without.pixelColor(pixel);
        const QString failed = check(pixel, onGround(glyph, ground), QStringLiteral("J1"));
        QVERIFY2(failed.isEmpty(), qPrintable(failed));
        glyphCasingPixels += (casing.a > 0.3 && edge.a < 0.5 && d > 0.0) ? 1 : 0;
    }
    QVERIFY2(glyphCasingPixels >= 1, "no pixel shows J1's casing"); // one side: one pixel
}

void TestSceneNetwork::placementChoosesWhereTheNetworkSits()
{
    // R17 (owner, 2026-12-08, accepted): three placements over a 1,000 m plateau.
    PlateauHeights plateau;
    HeightField field;
    field.setProvider(&plateau);
    struct Case {
        NetworkPlacement placement;
        bool elevated;
        bool onTop;
        const char *name;
    };
    const Case cases[] = {{NetworkPlacement::OnSurface, false, true, "on surface"},
                          {NetworkPlacement::AtInverts, true, false, "at inverts"},
                          {NetworkPlacement::AtInvertsSeeThrough, true, true, "see-through"}};
    for (const Case &c : cases) {
        const auto network = buildNetworkSnapshot(*m_layer, *m_frame, &field, c.placement);
        QVERIFY2(network->elevated == c.elevated, c.name);
        QVERIFY2(network->onTop == c.onTop, c.name);
        int stems = 0;
        int linkEnds = 0;
        int linkEndsOnTheSurface = 0;
        int tubes = 0;
        for (const auto &[feature, list] : piecesByFeature(*network)) {
            const NetworkFeature::Kind kind = network->features[feature].kind;
            stems += kind == NetworkFeature::Node ? int(list.size()) : 0;
            if (kind != NetworkFeature::Link)
                continue;
            for (const Piece &piece : list) {
                tubes += piece.segment.tube > 0.0f ? 1 : 0;
                for (const Vec3d &end : {piece.a, piece.b}) {
                    double x = 0.0, y = 0.0, height = 0.0;
                    QVERIFY(m_frame->worldToCanvas(end, x, y, height));
                    ++linkEnds;
                    linkEndsOnTheSurface += std::abs(height - 1000.0) < 0.01 ? 1 : 0;
                }
            }
        }
        QVERIFY2(linkEnds > 0, c.name);
        const PlacedMarker *j1 =
            markerAt(markersOf(*network), worldAt(*m_frame, kNodes[0], 1000.0));
        QVERIFY2(j1, c.name); // every placement keeps the glyphs on the terrain
        if (c.elevated) {
            QVERIFY2(stems > 0, c.name);
            QVERIFY2(linkEndsOnTheSurface == 0, c.name); // at their inverts, 8 to 11 m
        } else {
            QCOMPARE(stems, 0);
            QCOMPARE(tubes, 0);
            QCOMPARE(linkEndsOnTheSurface, linkEnds);
        }
    }
    // Without a terrain every placement is the flat network, on top.
    for (const Case &c : cases) {
        const auto flat = buildNetworkSnapshot(*m_layer, *m_frame, nullptr, c.placement);
        QVERIFY2(!flat->elevated && flat->onTop, c.name);
    }
    // The builder's own default keeps P4.1's elevated network.
    QVERIFY(buildNetworkSnapshot(*m_layer, *m_frame, &field)->elevated);
}

void TestSceneNetwork::seeThroughAndSurfaceDrawBuriedPipesWhole()
{
    // R17: over a 1,000 m plateau, from above, C2 (at its invert, 991 m under the ground) draws
    // whole when see-through, and so does its copy on the surface; see-through picks it unhidden.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const SWMMElementSymbol symbol = m_layer->conduitSymbol();
    const auto restore = qScopeGuard([&] { m_layer->setConduitSymbol(symbol); });
    SWMMElementSymbol wide = symbol;
    wide.size = 4.0;
    m_layer->setConduitSymbol(wide);
    const Place middle = {"C2", 0.5 * (kNodes[1].x + kNodes[2].x), kNodes[1].y};
    PlateauHeights plateau;
    HeightField field;
    field.setProvider(&plateau);
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldAt(*m_frame, middle, 1000.0), 600.0, 0.0, 0.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    const std::optional<QPointF> at = camera.pixelAt(worldAt(*m_frame, middle, 8.5));
    QVERIFY(at);
    const QPoint pixel(int(std::floor(at->x())), int(std::floor(at->y())));
    GlobeRenderer plain;
    plain.setHeightProvider(&plateau);
    const QImage without = drawOffscreen(*device.rhi, plain, input);
    QVERIFY(!without.isNull());
    const QColor background = without.pixelColor(pixel);

    for (const NetworkPlacement placement :
         {NetworkPlacement::AtInvertsSeeThrough, NetworkPlacement::OnSurface}) {
        const auto network = buildNetworkSnapshot(*m_layer, *m_frame, &field, placement);
        const QColor color = linkColor(*network);
        QVERIFY(color.isValid());
        QVERIFY2(colorDistance(background, color) > 40, "the conduit color matches the ground");
        GlobeRenderer renderer;
        renderer.setHeightProvider(&plateau);
        auto ownedPass = std::make_unique<NetworkPass>();
        NetworkPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setNetwork(network);
        const QImage with = drawOffscreen(*device.rhi, renderer, input);
        QVERIFY(!with.isNull());
        const QString name = placement == NetworkPlacement::OnSurface
                                 ? QStringLiteral("surface")
                                 : QStringLiteral("see_through");
        with.save(outputDir() + QStringLiteral("/placement_%1.png").arg(name));
        QVERIFY2(colorDistance(with.pixelColor(pixel), casedOver(color, background)) <= 8,
                 qPrintable(QStringLiteral("%1: %2, expected %3 cased over %4")
                                .arg(name, with.pixelColor(pixel).name(),
                                     color.name(QColor::HexArgb), background.name())));
        if (placement == NetworkPlacement::AtInvertsSeeThrough) {
            const std::optional<NetworkPick> pick =
                pickNetwork(*network, camera.view(), *at, *m_frame, &field);
            QVERIFY2(pick, "nothing picked at C2's pixel");
            QCOMPARE(network->features[pick->feature].kind, NetworkFeature::Link);
            QVERIFY(!pick->hidden);
        }
    }
}

namespace
{

const Place *fidelityNode(const char *name)
{
    for (const Place &place : kFidelityNodes)
        if (qstrcmp(place.name, name) == 0)
            return &place;
    return nullptr;
}

} // namespace

void TestSceneNetwork::linkEndsFollowTheProfile()
{
    // P4.8 (owner, 2026-12-08: "check the 1d profile for how to connect nodes and links with the
    // correct fidelity"): each link's ends in 3D against what the Profile Plot's own adapter
    // reads for the same link (ProfileNetworkAdapter::buildPathStaticFromModel) under the
    // profile's rules: a conduit from its from-node's invert plus its inlet offset to its
    // to-node's invert plus its outlet offset; an orifice level at its inlet node's invert plus
    // its offset; a weir and an outlet level at the inlet node's invert plus the crest height; a
    // pump from invert to invert. The axis is half the section's full depth (linkFullDepth) over
    // that line, the tube that depth across. Gate: 1 cm (R22), at exaggeration 1 and 3.
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_fidelity.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    SWMM_Engine engine = layer->engine();
    QVERIFY(engine);
    PlateauHeights plateau;
    HeightField field;
    field.setProvider(&plateau);
    QFile csv(outputDir() + QStringLiteral("/fidelity_link_ends.csv"));
    QVERIFY(csv.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    csv.write("exaggeration,link,kind,profile_up_m,profile_down_m,full_depth_m,scene_up_m,"
              "scene_down_m,scene_tube_m,worst_m\n");
    QStringList failures;
    for (const double exaggeration : {1.0, 3.0}) {
        field.setRelief(exaggeration, 0.0);
        const auto network = buildNetworkSnapshot(*layer, *m_frame, &field);
        QVERIFY(network->elevated);
        const auto pieces = piecesByFeature(*network);
        const int links = swmm_link_count(engine);
        QCOMPARE(links, 10);
        for (int i = 0; i < links; ++i) {
            const QString name = QString::fromUtf8(swmm_link_id(engine, i));
            int from = -1, to = -1;
            swmm_link_get_from_node(engine, i, &from);
            swmm_link_get_to_node(engine, i, &to);
            ProfileRouter::Path path;
            path.nodes = {from, to};
            path.linkIds = {i};
            const ProfileBuilder::PathStatic profile =
                ProfileNetworkAdapter::buildPathStaticFromModel(layer, path);
            QCOMPARE(profile.links.size(), 1);
            QCOMPARE(profile.nodes.size(), 2);
            const ProfileBuilder::LinkStatic &l = profile.links[0];
            QVERIFY(!l.reversed);
            const double inlet = profile.nodes[0].invertElev;
            const double outlet = profile.nodes[1].invertElev;
            double up = inlet, down = outlet, depth = 0.0;
            const char *kind = "pump";
            using Kind = ProfileBuilder::LinkKind;
            switch (l.kind) {
            case Kind::Conduit:
                kind = "conduit";
                up = inlet + l.offset1;
                down = outlet + l.offset2;
                depth = l.maxDepth;
                break;
            case Kind::Orifice:
                kind = "orifice";
                up = down = inlet + l.offset1;
                depth = l.maxDepth;
                break;
            case Kind::Weir:
                kind = "weir";
                up = down = inlet + l.crestHeight;
                depth = l.maxDepth;
                break;
            case Kind::Outlet:
                kind = "outlet";
                up = down = inlet + l.crestHeight;
                break;
            default:
                break;
            }
            const Place *a = fidelityNode(swmm_node_id(engine, from));
            const Place *b = fidelityNode(swmm_node_id(engine, to));
            QVERIFY(a && b);
            // The link's own pieces, from the one that starts over its from-node to the one that
            // ends over its to-node.
            const std::vector<Piece> *list = nullptr;
            for (const auto &[feature, candidate] : pieces)
                if (network->features[feature].kind == NetworkFeature::Link &&
                    network->features[feature].index == i)
                    list = &candidate;
            QVERIFY2(list && !list->empty(), qPrintable(name));
            const auto heightOver = [&](const Place &place, bool start) -> double {
                const Vec3d ground = worldAt(*m_frame, place, 0.0);
                const Vec3d zenith = worldAt(*m_frame, place, 1.0) - ground;
                for (const Piece &piece : *list) {
                    const Vec3d offset = (start ? piece.a : piece.b) - ground;
                    const Vec3d along = zenith * offset.dot(zenith);
                    if ((offset - along).length() <= 0.01)
                        return offset.dot(zenith);
                }
                return qQNaN();
            };
            const double sceneUp = heightOver(*a, true);
            const double sceneDown = heightOver(*b, false);
            const double tube = double(list->front().segment.tube);
            const double worst =
                std::max({std::abs(sceneUp - (up + 0.5 * depth) * exaggeration),
                          std::abs(sceneDown - (down + 0.5 * depth) * exaggeration),
                          std::abs(tube - depth)});
            csv.write(QStringLiteral("%1,%2,%3,%4,%5,%6,%7,%8,%9,%10\n")
                          .arg(exaggeration)
                          .arg(name, QLatin1String(kind))
                          .arg(up, 0, 'f', 4)
                          .arg(down, 0, 'f', 4)
                          .arg(depth, 0, 'f', 4)
                          .arg(sceneUp / exaggeration - 0.5 * depth, 0, 'f', 4)
                          .arg(sceneDown / exaggeration - 0.5 * depth, 0, 'f', 4)
                          .arg(tube, 0, 'f', 4)
                          .arg(worst, 0, 'f', 4)
                          .toUtf8());
            if (!(worst <= 0.01))
                failures << QStringLiteral("%1 (%2) x%3: profile %4 -> %5 m, depth %6; 3D %7 -> %8 "
                                           "m, tube %9")
                                .arg(name, QLatin1String(kind))
                                .arg(exaggeration)
                                .arg(up)
                                .arg(down)
                                .arg(depth)
                                .arg(sceneUp / exaggeration - 0.5 * depth)
                                .arg(sceneDown / exaggeration - 0.5 * depth)
                                .arg(tube);
        }
    }
    csv.close();
    QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QStringLiteral("\n   "))));
}

void TestSceneNetwork::fidelityCloseUps()
{
    // P4.8: close, tilted pictures of the fidelity fixture for the owner's review (the drop
    // manhole at B, P2's three bends, the structures between C and E). The ground is 0 m, so
    // the pipes (7 to 11 m) stand clear of it; fidelity_buried.png has them under 13 m of
    // ground, seen through it. The pixels are checked by the tests of each feature.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_fidelity.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    struct Shot {
        const char *name;
        Place target;
        double height;
        double range;
        double heading;
        double tilt;
        float ground;
        NetworkPlacement placement;
        double exaggeration;
    };
    const Place bends = {"P2", 1161220.0, 7429995.0};
    const Place drop = {"B", 1161160.0, 7430000.0};
    const Place structures = {"D", 1161350.0, 7430040.0};
    const Place all = {"all", 1161250.0, 7430020.0};
    const Shot shots[] = {
        {"fidelity_overview", all, 8.0, 330.0, 20.0, 62.0, 0.0f, NetworkPlacement::AtInverts, 1.0},
        {"fidelity_bends", bends, 9.0, 70.0, 0.0, 60.0, 0.0f, NetworkPlacement::AtInverts, 1.0},
        {"fidelity_drop_manhole", drop, 10.0, 28.0, 0.0, 80.0, 0.0f, NetworkPlacement::AtInverts,
         1.0},
        {"fidelity_structures", structures, 9.0, 75.0, 0.0, 72.0, 0.0f, NetworkPlacement::AtInverts,
         1.0},
        {"fidelity_drop_manhole_x3", drop, 30.0, 60.0, 0.0, 80.0, 0.0f, NetworkPlacement::AtInverts,
         3.0},
        {"fidelity_buried", all, 8.0, 330.0, 20.0, 62.0, 13.0f,
         NetworkPlacement::AtInvertsSeeThrough, 1.0},
        {"fidelity_buried_ghost", bends, 9.0, 70.0, 0.0, 60.0, 13.0f, NetworkPlacement::AtInverts,
         1.0}};
    for (const Shot &shot : shots) {
        PlateauHeights plateau(shot.ground);
        HeightField field;
        field.setProvider(&plateau);
        field.setRelief(shot.exaggeration, 0.0);
        SceneCameraModel camera;
        camera.setFrame(m_frame.get());
        camera.setViewportSize({900, 600});
        camera.setMode(Mode::Perspective);
        camera.lookAt(worldAt(*m_frame, shot.target, shot.height), shot.range, shot.heading,
                      shot.tilt);
        GlobeRenderer renderer;
        renderer.setHeightProvider(&plateau);
        auto ownedPass = std::make_unique<NetworkPass>();
        NetworkPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setNetwork(buildNetworkSnapshot(*layer, *m_frame, &field, shot.placement));
        GlobeRenderer::FrameInput input = inputFor(camera);
        input.exaggeration = shot.exaggeration;
        input.worldBasemap = false; // the app's default (R23): a plain surface
        input.surfaceColor = QColor(244, 244, 240);
        const QImage image = drawOffscreen(*device.rhi, renderer, input);
        QVERIFY2(!image.isNull(), shot.name);
        QVERIFY(image.save(outputDir() + QStringLiteral("/%1.png").arg(QLatin1String(shot.name))));
    }
}

void TestSceneNetwork::nodesHaveBodiesFromInvertToRim()
{
    // P4.8 (R25, owner 2026-12-08: "manhole body"): at its inverts every node has a body, a
    // flat-ended vertical cylinder (caps 4) from its invert to its rim (the profile's rim: invert
    // plus max depth), in the glyph's fill, as wide as the wider of 1.2 m and 1.25 times the
    // deepest section that connects to it, so every pipe ends inside it. The glyph stays on the
    // terrain; a thin stem joins it to the rim where they differ by more than 5 cm. An outfall is
    // a spill point (owner, 2026-12-08: "outfalls cannot point up"): no body, its pipe ends open,
    // and the stem runs from the glyph to its invert.
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_fidelity.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    SWMM_Engine engine = layer->engine();
    struct Body {
        const char *name;
        double invert;
        double top;
        double diameter;
    };
    // W: PU1 has no section. A: P1 (1 m). B: P1, P2. C: P2 (0.6), P3 (0.8), OR1 (0.5). D: P3,
    // OR1, WR1 (1 m), P4. E: WR1, P4, P5 (1 m). OUT1: OL1 (none). OUT2: P5. F, OUT3: X1 (0.8).
    // T1 (owner 2026-12-10; twice since 2026-12-14): W, a storage unit, is 2 times a junction's
    // body there: 2.4 m.
    // N1: a body holds its widest joining section: C P3's 1.6 m span, D WR1's 2 m, E P5's 3 m top.
    const Body bodies[] = {{"W", 4.0, 12.0, 2.4},   {"A", 10.0, 13.0, 1.25}, {"B", 9.0, 13.0, 1.25},
                           {"C", 8.5, 12.5, 2.0},   {"D", 8.2, 12.2, 2.5},   {"E", 7.6, 11.6, 3.75},
                           {"OUT1", 7.0, 7.0, 0.0}, {"OUT2", 6.8, 6.8, 0.0}, {"F", 5.0, 7.0, 1.2},
                           {"OUT3", 4.8, 4.8, 0.0}};
    constexpr double kGround = 12.0; // B's rim is 1 m over it, C's 0.5 m, A's 1 m; W's on it
    PlateauHeights plateau{float(kGround)};
    HeightField field;
    field.setProvider(&plateau);
    for (const double exaggeration : {1.0, 3.0}) {
        field.setRelief(exaggeration, 0.0);
        const auto network = buildNetworkSnapshot(*layer, *m_frame, &field);
        QVERIFY(network->elevated);
        const auto pieces = piecesByFeature(*network);
        const std::vector<PlacedMarker> markers = markersOf(*network);
        for (const Body &body : bodies) {
            const Place *place = fidelityNode(body.name);
            QVERIFY(place);
            const int node = swmm_node_index(engine, body.name);
            QVERIFY(node >= 0);
            const std::vector<Piece> *list = nullptr;
            for (const auto &[feature, candidate] : pieces)
                if (network->features[feature].kind == NetworkFeature::Node &&
                    network->features[feature].index == node)
                    list = &candidate;
            QVERIFY2(list, body.name);
            const Vec3d bottom = worldAt(*m_frame, *place, body.invert * exaggeration);
            const Vec3d top = worldAt(*m_frame, *place, body.top * exaggeration);
            const Vec3d surface = worldAt(*m_frame, *place, kGround * exaggeration);
            const PlacedMarker *glyph = markerAt(markers, surface);
            QVERIFY2(glyph, body.name);
            int found = 0;
            int stems = 0;
            for (const Piece &piece : *list) {
                if (piece.segment.caps == kBodyCaps) {
                    ++found;
                    QVERIFY2((piece.a - bottom).length() <= 2.0 * kFloatBudget &&
                                 (piece.b - top).length() <= 2.0 * kFloatBudget,
                             qPrintable(QStringLiteral("%1 x%2: body from %3 to %4 m")
                                            .arg(QLatin1String(body.name))
                                            .arg(exaggeration)
                                            .arg(GeoFrame::geodeticFromEcef(piece.a).height)
                                            .arg(GeoFrame::geodeticFromEcef(piece.b).height)));
                    QVERIFY2(std::abs(double(piece.segment.tube) - body.diameter) < 1e-4,
                             qPrintable(QStringLiteral("%1: %2 m across")
                                            .arg(QLatin1String(body.name))
                                            .arg(piece.segment.tube)));
                    // R39: the type's fill (the marker on the terrain is its ground ring).
                    // T1: a storage unit's body is in its body color.
                    const QColor color = QByteArray(body.name) == "W"
                                             ? layer->storageSymbol().bodyColor
                                             : layer->junctionSymbol().fillColor;
                    QCOMPARE(unpack(piece.segment.color).rgba(), color.rgba());
                } else {
                    ++stems;
                    QCOMPARE(piece.segment.tube, 0.0f);
                    QVERIFY2((piece.a - surface).length() <= 2.0 * kFloatBudget &&
                                 (piece.b - top).length() <= 2.0 * kFloatBudget,
                             qPrintable(QStringLiteral("%1: the stem does not join the glyph and "
                                                       "the rim")
                                            .arg(QLatin1String(body.name))));
                }
            }
            QVERIFY2(found == (body.diameter > 0.0 ? 1 : 0), body.name);
            QVERIFY2(stems == (std::abs(body.top - kGround) * exaggeration > 0.05 ? 1 : 0),
                     qPrintable(QStringLiteral("%1 x%2: %3 stems")
                                    .arg(QLatin1String(body.name))
                                    .arg(exaggeration)
                                    .arg(stems)));
        }
    }
    // On the surface and without a terrain: no bodies.
    for (const auto &flat :
         {buildNetworkSnapshot(*layer, *m_frame),
          buildNetworkSnapshot(*layer, *m_frame, &field, NetworkPlacement::OnSurface)})
        for (const NetworkChunk &chunk : flat->chunks)
            for (const NetworkSegment &segment : chunk.segments)
                QVERIFY(segment.caps != kBodyCaps);
}

namespace
{

/*! \brief The fidelity fixture drawn at its inverts over ground at \p ground meters. */
QImage drawFidelity(QRhi &rhi, SWMMModelLayer &layer, const GeoFrame &frame,
                    const SceneCameraModel &camera, float ground, double exaggeration, bool network,
                    const QStringList &selected = {})
{
    PlateauHeights plateau(ground);
    HeightField field;
    field.setProvider(&plateau);
    field.setRelief(exaggeration, 0.0);
    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    if (network) {
        auto ownedPass = std::make_unique<NetworkPass>();
        NetworkPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        const auto snapshot = buildNetworkSnapshot(layer, frame, &field);
        pass->setNetwork(snapshot);
        layer.setSelectedElementNames(selected);
        pass->setSelection(buildSelectionSnapshot(layer, *snapshot));
        layer.setSelectedElementNames({});
    }
    GlobeRenderer::FrameInput input = inputFor(camera);
    input.exaggeration = exaggeration;
    input.worldBasemap = false;
    input.surfaceColor = QColor(244, 244, 240);
    return drawOffscreen(rhi, renderer, input);
}

int lightness(const QColor &c)
{
    return c.red() + c.green() + c.blue();
}

} // namespace

void TestSceneNetwork::bentTubesAreContinuous()
{
    // P4.8 (R26, R27; owner 2026-12-08: "the link tubes appear truncated at the vertices. I want
    // a continuous tube"): P2 (0.6 m) seen from straight above across its middle bend, about
    // 24 px wide. Along its axis through the bend every pixel is the tube's own color: no rim
    // of a neighbor's end across it above the ground, no darker blob where two pieces meet under
    // it (13 m of ground, ghosted).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_fidelity.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    SWMMElementSymbol conduit = layer->conduitSymbol();
    conduit.showArrows = false;
    layer->setConduitSymbol(conduit);
    const Place before = {"P2", 1161190.0, 7429960.0};
    const Place bend = {"P2", 1161225.0, 7430020.0};
    const Place after = {"P2", 1161250.0, 7429990.0};
    for (const float ground : {0.0f, 13.0f}) {
        SceneCameraModel camera;
        camera.setFrame(m_frame.get());
        camera.setViewportSize({400, 300});
        camera.setMode(Mode::Plan);
        camera.lookAt(worldAt(*m_frame, bend, ground), 12.0, 0.0, 0.0);
        const double across = 0.6 * camera.view().pixelsPerUnitAt(1.0);
        // The plan view's scale follows the eye's height over the ellipsoid: 12 m, or 25 m.
        QVERIFY2(across > 8.0 && across < 40.0, qPrintable(QString::number(across)));
        const QImage image = drawFidelity(*device.rhi, *layer, *m_frame, camera, ground, 1.0, true);
        QVERIFY(!image.isNull());
        const QString name =
            ground > 0.0f ? QStringLiteral("continuous_buried") : QStringLiteral("continuous");
        image.save(outputDir() + QStringLiteral("/%1.png").arg(name));
        const QImage without =
            drawFidelity(*device.rhi, *layer, *m_frame, camera, ground, 1.0, false);
        QVERIFY(!without.isNull());
        // Pixels along the axis: 4 m toward each neighbor vertex, through the bend.
        std::vector<int> run;
        for (const Place *toward : {&before, &after}) {
            const double length = std::hypot(toward->x - bend.x, toward->y - bend.y);
            for (double step = 0.0; step <= 7.0; step += 0.04) { // canvas units: 4 m at 55.3 N
                const Place at = {"P2", bend.x + (toward->x - bend.x) * step / length,
                                  bend.y + (toward->y - bend.y) * step / length};
                const std::optional<QPointF> pixel = camera.pixelAt(worldAt(*m_frame, at, 9.2));
                QVERIFY(pixel);
                const QPoint p(int(std::floor(pixel->x())), int(std::floor(pixel->y())));
                QVERIFY(image.rect().contains(p));
                run.push_back(lightness(image.pixelColor(p)));
                QVERIFY2(colorDistance(image.pixelColor(p), without.pixelColor(p)) > 30,
                         qPrintable(QStringLiteral("%1: the tube is missing at %2, %3")
                                        .arg(name)
                                        .arg(p.x())
                                        .arg(p.y())));
            }
        }
        std::vector<int> sorted = run;
        std::sort(sorted.begin(), sorted.end());
        const int median = sorted[sorted.size() / 2];
        const int worst = std::max(median - sorted.front(), sorted.back() - median);
        QVERIFY2(worst <= 24, qPrintable(QStringLiteral("%1: along the axis the lightness runs "
                                                        "%2 to %3 around %4")
                                             .arg(name)
                                             .arg(sorted.front())
                                             .arg(sorted.back())
                                             .arg(median)));
    }
}

void TestSceneNetwork::tubesThickenWithTheExaggeration()
{
    // P4.8 (R26): heights are exaggerated, so a tube's section is too: at 3x, P1 (1 m) seen from
    // the side spans what its exaggerated invert and crown span, and its bottom stays on its
    // invert. A view tilted 80 degrees from 20 m, looking north at a quarter of P1's length (the
    // camera's orthographic scale follows its range to the ellipsoid, 190 m off at this tilt, so
    // the view is the perspective one).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_fidelity.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    SWMMElementSymbol conduit = layer->conduitSymbol();
    conduit.showArrows = false;
    layer->setConduitSymbol(conduit);
    constexpr double kExaggeration = 3.0;
    const Place quarter = {"P1", 1161085.0, 7430000.0};
    const double invert = 10.5 - 0.25 * 0.3; // P1: 10.5 m at A, 10.2 m at B
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Perspective);
    camera.lookAt(worldAt(*m_frame, quarter, (invert + 0.5) * kExaggeration), 20.0, 0.0, 80.0);
    const std::optional<QPointF> bottom =
        camera.pixelAt(worldAt(*m_frame, quarter, invert * kExaggeration));
    const std::optional<QPointF> top =
        camera.pixelAt(worldAt(*m_frame, quarter, (invert + 1.0) * kExaggeration));
    QVERIFY(bottom && top);
    const double expected = bottom->y() - top->y();
    QVERIFY2(expected > 40.0 && expected < 120.0, qPrintable(QString::number(expected)));
    const QImage image =
        drawFidelity(*device.rhi, *layer, *m_frame, camera, 0.0f, kExaggeration, true);
    const QImage without =
        drawFidelity(*device.rhi, *layer, *m_frame, camera, 0.0f, kExaggeration, false);
    QVERIFY(!image.isNull() && !without.isNull());
    image.save(outputDir() + QStringLiteral("/tube_exaggerated.png"));
    const int x = int(std::floor(top->x()));
    int first = -1;
    int last = -1;
    for (int y = 0; y < image.height(); ++y)
        if (colorDistance(image.pixelColor(x, y), without.pixelColor(x, y)) > 12) {
            if (first < 0)
                first = y;
            last = y;
        }
    QVERIFY2(first >= 0, "P1 is not drawn");
    const double casing = NetworkPass::kContrastCasingWidth;
    QVERIFY2(std::abs((last - first + 1) - expected - 2.0 * casing) <= 3.0 &&
                 std::abs(last + 0.5 - casing - bottom->y()) <= 2.5,
             qPrintable(QStringLiteral("P1 spans rows %1 to %2; its invert is at %3 and its "
                                       "crown at %4")
                            .arg(first)
                            .arg(last)
                            .arg(bottom->y())
                            .arg(top->y())));
}

void TestSceneNetwork::nearPipesHideFarPipes()
{
    // P4.8 (R27): X1 passes 5 m under P1. From straight above, the pixel where they cross shows
    // P1, whichever is drawn last: with X1 selected (the selection used to be painted over
    // everything) the crossing still shows P1's color, and X1's selection color beside it.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_fidelity.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    SWMMElementSymbol conduit = layer->conduitSymbol();
    conduit.showArrows = false;
    layer->setConduitSymbol(conduit);
    const Place crossing = {"P1 over X1", 1161110.0, 7430000.0};
    const Place beside = {"X1", 1161110.0, 7430003.0}; // 1.7 m north: clear of P1 (0.5 m)
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldAt(*m_frame, crossing, 0.0), 20.0, 0.0, 0.0);
    const auto pixelOf = [&](const Place &place) {
        const std::optional<QPointF> at = camera.pixelAt(worldAt(*m_frame, place, 0.0));
        return at ? QPoint(int(std::floor(at->x())), int(std::floor(at->y()))) : QPoint(-1, -1);
    };
    const QImage plain = drawFidelity(*device.rhi, *layer, *m_frame, camera, 0.0f, 1.0, true);
    const QImage selected = drawFidelity(*device.rhi, *layer, *m_frame, camera, 0.0f, 1.0, true,
                                         {QStringLiteral("X1")});
    QVERIFY(!plain.isNull() && !selected.isNull());
    selected.save(outputDir() + QStringLiteral("/crossing_selected_under.png"));
    const QColor pipe = plain.pixelColor(pixelOf(crossing));
    QVERIFY2(
        colorDistance(selected.pixelColor(pixelOf(beside)), plain.pixelColor(pixelOf(beside))) > 40,
        "X1 does not show its selection beside the crossing");
    QVERIFY2(colorDistance(selected.pixelColor(pixelOf(crossing)), pipe) <= 8,
             qPrintable(QStringLiteral("the crossing shows %1, P1 is %2")
                            .arg(selected.pixelColor(pixelOf(crossing)).name(), pipe.name())));
}

void TestSceneNetwork::transparentSolidsHideNothing()
{
    // R34: with the model layer hidden and its results shown, the network is drawn in the
    // results' colors alone over transparent model colors (as a layer opacity of 0 gives them).
    // A transparent pipe hides nothing in the network layer: from straight above, where P1
    // (transparent) crosses 5 m over X1 (a result color) the pixel shows X1, as beside it.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_fidelity.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    SWMMElementSymbol conduit = layer->conduitSymbol();
    conduit.showArrows = false;
    layer->setConduitSymbol(conduit);
    layer->setOpacity(0.0);
    const Place crossing = {"P1 over X1", 1161110.0, 7430000.0};
    const Place beside = {"X1", 1161110.0, 7430003.0};
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldAt(*m_frame, crossing, 0.0), 20.0, 0.0, 0.0);
    const auto pixelOf = [&](const Place &place) {
        const std::optional<QPointF> at = camera.pixelAt(worldAt(*m_frame, place, 0.0));
        return at ? QPoint(int(std::floor(at->x())), int(std::floor(at->y()))) : QPoint(-1, -1);
    };

    PlateauHeights plateau(0.0f);
    HeightField field;
    field.setProvider(&plateau);
    field.setRelief(1.0, 0.0);
    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    const auto snapshot = buildNetworkSnapshot(*layer, *m_frame, &field);
    auto colors = std::make_shared<ResultColorsSnapshot>();
    colors->colors.assign(snapshot->features.size(), 0u);
    colors->networkRevision = snapshot->revision;
    colors->revision = 1;
    int soa = -1;
    for (int row = 0; row < layer->categoryCount(SWMMModelLayer::CatConduits); ++row)
        if (layer->objectNameAt(SWMMModelLayer::CatConduits, row) == QLatin1String("X1"))
            soa = layer->soaIndexAt(SWMMModelLayer::CatConduits, row);
    int x1 = -1;
    for (std::size_t f = 0; f < snapshot->features.size(); ++f)
        if (snapshot->features[f].kind == NetworkFeature::Link &&
            snapshot->features[f].index == soa)
            x1 = int(f);
    QVERIFY(x1 >= 0);
    colors->colors[std::size_t(x1)] = 0xff0000ffu; // opaque red
    pass->setNetwork(snapshot);
    pass->setResultColors(colors);
    GlobeRenderer::FrameInput input = inputFor(camera);
    input.exaggeration = 1.0;
    input.worldBasemap = false;
    input.surfaceColor = QColor(244, 244, 240);
    const QImage image = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/crossing_transparent_over.png"));
    const QColor besideColor = image.pixelColor(pixelOf(beside));
    const QColor crossingColor = image.pixelColor(pixelOf(crossing));
    QVERIFY2(besideColor.red() > besideColor.green() + 60,
             qPrintable(QStringLiteral("X1 shows %1 beside the crossing, not its result color")
                            .arg(besideColor.name())));
    QVERIFY2(colorDistance(crossingColor, besideColor) <= 12,
             qPrintable(QStringLiteral("the crossing shows %1, X1 beside it %2")
                            .arg(crossingColor.name(), besideColor.name())));
}

namespace
{

constexpr double kGridX0 = 1160000.0; ///< R32's grids: make_grid_network_inp.py's origin.
constexpr double kGridY0 = 7430000.0;

/*!
 * \brief R32: make_grid_network_inp.py's square grid of \p n by \p n junctions \p spacing meters
 *        apart (EPSG:3857 near Bellinge, each joined to its east neighbor, each row's last to an
 *        outfall), written to the test output. Its path; empty when it cannot be written.
 */
QString writeGridNetwork(int n, double spacing)
{
    const QString dir = outputDir() + QStringLiteral("/r32");
    QDir().mkpath(dir);
    const QString path = dir + QStringLiteral("/grid_%1x%2m.inp").arg(n).arg(spacing);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return {};
    QTextStream out(&file);
    const auto number = [](double v) { return QString::number(v, 'f', 2); };
    out << "[TITLE]\nR32 grid network (tests/gui/test_scene_network.cpp)\n\n[OPTIONS]\n"
           "FLOW_UNITS CMS\nINFILTRATION HORTON\nFLOW_ROUTING KINWAVE\nSTART_DATE 01/01/2000\n"
           "START_TIME 00:00:00\nEND_DATE 01/01/2000\nEND_TIME 00:10:00\nREPORT_STEP 00:01:00\n"
           "WET_STEP 00:01:00\nDRY_STEP 00:01:00\nROUTING_STEP 0:00:30\nCRS EPSG:3857\n\n"
           "[JUNCTIONS]\n";
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i)
            out << "J" << j << "_" << i << " 10 3 0 0 0\n";
    out << "\n[OUTFALLS]\n";
    for (int j = 0; j < n; ++j)
        out << "O" << j << " 9 FREE NO\n";
    out << "\n[CONDUITS]\n";
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const QString to = i + 1 < n ? QStringLiteral("J%1_%2").arg(j).arg(i + 1)
                                         : QStringLiteral("O%1").arg(j);
            out << "C" << j << "_" << i << " J" << j << "_" << i << " " << to << " "
                << number(spacing) << " 0.013 0 0 0 0\n";
        }
    out << "\n[XSECTIONS]\n";
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i)
            out << "C" << j << "_" << i << " CIRCULAR 0.6 0 0 0 1\n";
    out << "\n[COORDINATES]\n";
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i)
            out << "J" << j << "_" << i << " " << number(kGridX0 + i * spacing) << " "
                << number(kGridY0 + j * spacing) << "\n";
        out << "O" << j << " " << number(kGridX0 + n * spacing) << " "
            << number(kGridY0 + j * spacing) << "\n";
    }
    return out.status() == QTextStream::Ok ? path : QString();
}

/*! \brief R32: a model opened as the app opens one (not shown), with its globe frame. */
struct OpenedModel {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    std::unique_ptr<GeoFrame> frame;

    ~OpenedModel()
    {
        frame.reset();
        delete window;
        delete ws;
    }

    bool open(const QString &path)
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window = new SWMMVisProjectWindow(ws, path, nullptr);
        QList<QString> warnings, errors;
        if (path.isEmpty() || !window->loadModel(warnings, errors) || !window->modelLayer())
            return false;
        frame = std::make_unique<GeoFrame>(window->canvas()->canvasSRS());
        return frame->isGlobe();
    }

    [[nodiscard]] SWMMModelLayer &layer() const { return *window->modelLayer(); }
};

/*! \brief R32: frames drawn into one target, so what a pass keeps from frame to frame counts. */
struct FrameTarget {
    QRhi &rhi;
    std::unique_ptr<QRhiTexture> color;
    std::unique_ptr<QRhiTexture> depth;
    std::unique_ptr<QRhiRenderBuffer> depthBuffer;
    std::unique_ptr<QRhiTextureRenderTarget> target;
    std::unique_ptr<QRhiRenderPassDescriptor> pass;
    bool ok = false;

    FrameTarget(QRhi &device, const QSize &size) : rhi(device)
    {
        color.reset(rhi.newTexture(QRhiTexture::RGBA8, size, 1,
                                   QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        if (!color->create())
            return;
        QRhiTextureRenderTargetDescription description{QRhiColorAttachment(color.get())};
        depth.reset(rhi.newTexture(QRhiTexture::D32F, size, 1, QRhiTexture::RenderTarget));
        if (rhi.isTextureFormatSupported(QRhiTexture::D32F) && depth->create()) {
            description.setDepthTexture(depth.get());
        } else {
            depthBuffer.reset(rhi.newRenderBuffer(QRhiRenderBuffer::DepthStencil, size, 1));
            if (!depthBuffer->create())
                return;
            description.setDepthStencilBuffer(depthBuffer.get());
        }
        target.reset(rhi.newTextureRenderTarget(description));
        pass.reset(target->newCompatibleRenderPassDescriptor());
        target->setRenderPassDescriptor(pass.get());
        ok = target->create();
    }

    /*! \brief One frame; the image it left. */
    QImage draw(GlobeRenderer &renderer, const GlobeRenderer::FrameInput &input)
    {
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
        QImage image =
            QImage(reinterpret_cast<const uchar *>(readback.data.constData()),
                   readback.pixelSize.width(), readback.pixelSize.height(), QImage::Format_RGBA8888)
                .copy();
        if (rhi.isYUpInFramebuffer())
            image = image.flipped(Qt::Vertical);
        return image;
    }
};

/*! \brief R32: a plan view of 300 x 300 px centered on canvas \p x, \p y, \p range meters out. */
void lookPlanAt(SceneCameraModel &camera, const GeoFrame &frame, double x, double y, double range)
{
    camera.setFrame(&frame);
    camera.setViewportSize({300, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldOf(frame, x, y), range, 0.0, 0.0);
}

} // namespace

void TestSceneNetwork::networkChunksAreSpatialCells()
{
    // R32: the network is chunked by kNetworkCellMeters squares of the canvas counted from the
    // nodes' south-west corner, so the view can leave out what it does not see. The fixture's
    // nodes lie in one square, its subcatchment and C1's bend (south and west of them) in two
    // more; a 2.7 km grid is three squares by three.
    QCOMPARE(buildNetworkSnapshot(*m_layer, *m_frame)->chunks.size(), std::size_t(3));
    OpenedModel grid;
    QVERIFY(grid.open(writeGridNetwork(30, 90.0)));
    const auto network = buildNetworkSnapshot(grid.layer(), *grid.frame);
    QCOMPARE(network->chunks.size(), std::size_t(9));
    std::size_t markers = 0;
    for (const NetworkChunk &chunk : network->chunks) {
        QVERIFY(!chunk.markers.empty());
        markers += chunk.markers.size();
        // A square's diagonal at most apart (EPSG:3857's meters are shorter on the ground).
        for (const NetworkMarker &a : chunk.markers)
            for (const NetworkMarker &b : chunk.markers)
                QVERIFY((toWorld(chunk.anchor, a.position) - toWorld(chunk.anchor, b.position))
                            .length() <= kNetworkCellMeters * std::sqrt(2.0));
    }
    QCOMPARE(markers, std::size_t(30 * 30 + 30));
}

void TestSceneNetwork::chunksHoldAtMostTheCap()
{
    // R32: a square with more than kMaxNetworkChunkInstances instances spills into more chunks,
    // none over the cap, every instance kept.
    OpenedModel grid;
    QVERIFY(grid.open(writeGridNetwork(200, 4.0))); // 800 m: one square, 80,200 instances
    const auto network = buildNetworkSnapshot(grid.layer(), *grid.frame);
    QVERIFY2(network->chunks.size() >= 2, qPrintable(QString::number(network->chunks.size())));
    std::size_t total = 0;
    for (const NetworkChunk &chunk : network->chunks) {
        const std::size_t n = chunk.segments.size() + chunk.markers.size() + chunk.arrows.size();
        QVERIFY2(n <= kMaxNetworkChunkInstances, qPrintable(QString::number(n)));
        total += n;
    }
    QVERIFY(total > kMaxNetworkChunkInstances);
    QCOMPARE(total, network->segmentCount() + network->markerCount() + network->arrowCount());
}

void TestSceneNetwork::chunkBoundsHoldEveryInstance()
{
    // R32: networkChunkBounds reaches every piece's ends, glyph and arrowhead of its chunk, and
    // says how far its glyphs, arrowheads and lines reach on the screen and its widest tube.
    OpenedModel grid;
    QVERIFY(grid.open(writeGridNetwork(30, 90.0)));
    SWMMElementSymbol conduit = grid.layer().conduitSymbol();
    conduit.showArrows = true;
    conduit.arrowOnlyWhenFlowPos = false;
    conduit.arrowSize = 20.0;
    conduit.arrowWidth = 12.0;
    grid.layer().setConduitSymbol(conduit);
    PlateauHeights plateau(0.0f);
    HeightField field;
    field.setProvider(&plateau);
    const auto network =
        buildNetworkSnapshot(grid.layer(), *grid.frame, &field, NetworkPlacement::AtInverts);
    QVERIFY(network->elevated);
    QCOMPARE(network->chunks.size(), std::size_t(9));
    double tube = 0.0;
    for (const NetworkChunk &chunk : network->chunks) {
        const NetworkChunkBounds b = networkChunkBounds(chunk);
        const auto inside = [&](const float(&p)[3]) {
            return (toWorld(chunk.anchor, p) - b.center).length() <= b.radius + 1e-3;
        };
        QVERIFY(!chunk.arrows.empty());
        for (const NetworkSegment &s : chunk.segments) {
            QVERIFY(inside(s.a) && inside(s.b));
            QVERIFY(b.tube >= s.tube);
            QVERIFY(b.pixels >= 0.5 * std::max(s.width, s.selectedWidth));
            tube = std::max(tube, double(s.tube));
        }
        for (const NetworkMarker &m : chunk.markers) {
            QVERIFY(inside(m.position));
            QVERIFY(b.pixels >= 0.5 * m.size + m.outlineWidth);
        }
        for (const NetworkArrow &a : chunk.arrows) {
            QVERIFY(inside(a.position));
            QVERIFY(b.pixels >= 0.5 * a.length);
        }
    }
    QVERIFY2(tube > 0.5, "the conduits are drawn as tubes");
    // An empty chunk reaches nothing, at its anchor.
    NetworkChunk empty;
    empty.anchor = Vec3d(1.0, 2.0, 3.0);
    const NetworkChunkBounds none = networkChunkBounds(empty);
    QCOMPARE(none.radius, 0.0);
    QCOMPARE((none.center - empty.anchor).length(), 0.0);
}

void TestSceneNetwork::outsideFrustumCountsPixels()
{
    // R32: CameraView::outsideFrustum widens the sphere by a margin in pixels: a point 6 px past
    // the left edge is outside alone and with a 3 px margin, inside with a 10 px one, in a
    // perspective and an orthographic view.
    const Vec3d j1 = worldOf(*m_frame, kNodes[0]);
    for (const Mode mode : {Mode::Perspective, Mode::Plan}) {
        SceneCameraModel camera;
        camera.setFrame(m_frame.get());
        camera.setViewportSize({400, 300});
        camera.setMode(mode);
        camera.lookAt(j1, 600.0, 0.0, mode == Mode::Plan ? 0.0 : 40.0);
        const CameraView view = camera.view();
        Vec3d origin;
        Vec3d direction;
        view.rayAt(QPointF(-6.0, 150.0), origin, direction);
        const double depth = (j1 - view.eye).dot(view.forward);
        const Vec3d point = origin + direction * ((depth - (origin - view.eye).dot(view.forward)) /
                                                  direction.dot(view.forward));
        QVERIFY(view.outsideFrustum(point, 0.0));
        QVERIFY(view.outsideFrustum(point, 0.0, 3.0));
        QVERIFY(!view.outsideFrustum(point, 0.0, 10.0));
        QVERIFY(!view.outsideFrustum(j1, 0.0));
    }
}

void TestSceneNetwork::frustumDrawsOnlyTheChunksInView()
{
    // R32: a view of one square leaves the other chunks out and draws the picture every chunk
    // draws.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    OpenedModel grid;
    QVERIFY(grid.open(writeGridNetwork(30, 90.0)));
    const auto network = buildNetworkSnapshot(grid.layer(), *grid.frame);
    QCOMPARE(network->chunks.size(), std::size_t(9));
    SceneCameraModel camera;
    lookPlanAt(camera, *grid.frame, kGridX0 + 300.0, kGridY0 + 300.0, 400.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    QImage images[2];
    NetworkPass::Stats stats[2];
    for (const bool culling : {true, false}) {
        GlobeRenderer renderer;
        auto ownedPass = std::make_unique<NetworkPass>();
        NetworkPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setNetwork(network);
        pass->setCulling(culling);
        images[culling ? 0 : 1] = drawOffscreen(*device.rhi, renderer, input);
        stats[culling ? 0 : 1] = pass->stats();
    }
    QVERIFY(!images[0].isNull() && !images[1].isNull());
    images[0].save(outputDir() + QStringLiteral("/r32-frustum-culled.png"));
    images[1].save(outputDir() + QStringLiteral("/r32-frustum-all.png"));
    QVERIFY2(stats[0].culled >= 4, qPrintable(QString::number(stats[0].culled)));
    QCOMPARE(stats[1].culled, 0);
    QCOMPARE(stats[1].markersDrawn, int(network->markerCount()));
    QVERIFY(stats[0].markersDrawn > 0 && stats[0].markersDrawn < stats[1].markersDrawn);
    int differ = 0;
    for (int y = 0; y < images[0].height(); ++y)
        for (int x = 0; x < images[0].width(); ++x)
            differ += images[0].pixel(x, y) != images[1].pixel(x, y) ? 1 : 0;
    QCOMPARE(differ, 0);
}

void TestSceneNetwork::aGlyphJustOffTheEdgeStillShows()
{
    // R32: a chunk whose point is past the view's edge but whose glyph reaches into the view is
    // drawn: a 40 px node 10 px left of the view shows in the view's first columns.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SceneCameraModel camera;
    lookPlanAt(camera, *m_frame, kNodes[0].x, kNodes[0].y, 600.0);
    const std::optional<Vec3d> at = camera.worldAt(QPointF(-10.0, 150.0));
    QVERIFY(at);
    const QColor red(220, 20, 20);
    auto network = std::make_shared<NetworkSnapshot>(*oneNode(*at, red));
    network->chunks.front().markers.front().size = 40.0f;
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(network);
    const QImage image = drawOffscreen(*device.rhi, renderer, inputFor(camera));
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/r32-glyph-off-edge.png"));
    QCOMPARE(pass->stats().culled, 0);
    const QColor shown = image.pixelColor(3, 150);
    QVERIFY2(colorDistance(shown, red) <= 30, qPrintable(shown.name()));
}

void TestSceneNetwork::recolorUploadsOncePerStep()
{
    // R32: a step's result colors are written for every chunk, those out of view too: a node
    // colored while its chunk is left out shows the color when the view turns to it, with no
    // upload then.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    OpenedModel grid;
    QVERIFY(grid.open(writeGridNetwork(30, 90.0)));
    const auto network = buildNetworkSnapshot(grid.layer(), *grid.frame);
    QCOMPARE(network->chunks.size(), std::size_t(9));
    int corner = -1;
    for (std::size_t f = 0; f < network->features.size(); ++f)
        if (network->features[f].kind == NetworkFeature::Node &&
            featureName(grid.layer(), network->features[f]) == QLatin1String("J29_29"))
            corner = int(f);
    QVERIFY(corner >= 0);
    const QColor red(230, 20, 20);
    auto colors = std::make_shared<ResultColorsSnapshot>();
    colors->networkRevision = network->revision;
    colors->revision = 1;
    colors->colors.assign(network->features.size(), 0u);
    colors->colors[std::size_t(corner)] = pack(red);

    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(network);
    FrameTarget target(*device.rhi, {300, 300});
    QVERIFY(target.ok);
    const auto release = qScopeGuard([&] { renderer.release(); });
    SceneCameraModel camera;
    lookPlanAt(camera, *grid.frame, kGridX0 + 300.0, kGridY0 + 300.0, 400.0);
    QVERIFY(!target.draw(renderer, inputFor(camera)).isNull()); // the corner's chunk is out
    QVERIFY(pass->stats().culled >= 4);
    pass->setResultColors(colors);
    QVERIFY(!target.draw(renderer, inputFor(camera)).isNull());
    QVERIFY(pass->stats().uploadedFlags);
    QVERIFY(pass->stats().culled >= 4);

    const double far = 29 * 90.0;
    lookPlanAt(camera, *grid.frame, kGridX0 + far, kGridY0 + far, 400.0);
    const QImage image = target.draw(renderer, inputFor(camera));
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/r32-recolor-out-of-view.png"));
    QVERIFY(!pass->stats().uploadedFlags);
    const std::optional<QPointF> at =
        camera.pixelAt(worldOf(*grid.frame, kGridX0 + far, kGridY0 + far));
    QVERIFY(at);
    const QColor shown = image.pixelColor(int(std::floor(at->x())), int(std::floor(at->y())));
    QVERIFY2(colorDistance(shown, red) <= 30, qPrintable(shown.name()));
}

namespace
{

/*! \brief R33: \p network drawn over flat ground at 0 m, with the screen LOD \p lod. */
QImage drawWithLod(QRhi &rhi, const SceneCameraModel &camera,
                   const std::shared_ptr<const NetworkSnapshot> &network, bool lod,
                   const std::shared_ptr<const SelectionSnapshot> &selection = {})
{
    PlateauHeights plateau(0.0f);
    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    if (network) {
        auto ownedPass = std::make_unique<NetworkPass>();
        NetworkPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setNetwork(network);
        pass->setScreenLod(lod);
        if (selection)
            pass->setSelection(selection);
    }
    GlobeRenderer::FrameInput input = inputFor(camera);
    input.exaggeration = 1.0;
    input.worldBasemap = false;
    input.surfaceColor = QColor(244, 244, 240);
    return drawOffscreen(rhi, renderer, input);
}

/*! \brief How many pixels differ between \p a and \p b (the same size). */
int pixelsApart(const QImage &a, const QImage &b)
{
    int differ = 0;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x)
            differ += a.pixel(x, y) != b.pixel(x, y) ? 1 : 0;
    return differ;
}

} // namespace

void TestSceneNetwork::farArrowsAreSkipped()
{
    // R33: a link shorter on the screen than its arrowhead shows no head (the 2D map draws every
    // head). NetworkArrow::span scales the head's two points to the link's length. C2 (200 m)
    // shows its head in a plan view 600 m out. About 16 px long on the screen it shows none, and
    // with the screen LOD off it shows it again.
    SWMMElementSymbol conduit = m_layer->conduitSymbol();
    const SWMMElementSymbol saved = conduit;
    conduit.showArrows = true;
    conduit.arrowSize = 20.0;
    conduit.arrowWidth = 12.0;
    conduit.arrowColor = QColor(200, 30, 200);
    conduit.arrowOnlyWhenFlowPos = false;
    m_layer->setConduitSymbol(conduit);
    const std::shared_ptr<const NetworkSnapshot> network = buildNetworkSnapshot(*m_layer, *m_frame);
    m_layer->setConduitSymbol(saved);
    const Place c2Middle = {"C2", 0.5 * (kNodes[1].x + kNodes[2].x), kNodes[1].y};
    // span times the distance between the head's two points is the link's length: C2 is
    // straight, and C1 bends.
    const double c2 = (worldOf(*m_frame, kNodes[2]) - worldOf(*m_frame, kNodes[1])).length();
    const double c1 = (worldOf(*m_frame, kBend) - worldOf(*m_frame, kNodes[0])).length() +
                      (worldOf(*m_frame, kNodes[1]) - worldOf(*m_frame, kBend)).length();
    int found = 0;
    for (const NetworkChunk &chunk : network->chunks)
        for (const NetworkArrow &arrow : chunk.arrows) {
            const Vec3d at = toWorld(chunk.anchor, arrow.position);
            const double reach =
                double(arrow.span) * (toWorld(chunk.anchor, arrow.toward) - at).length();
            for (const auto &[place, length] : {std::pair{c2Middle, c2}, std::pair{kBend, c1}})
                if ((at - worldOf(*m_frame, place)).length() <= kFloatBudget) {
                    ++found;
                    QVERIFY2(std::abs(reach - length) <= 1e-3 * length,
                             qPrintable(QStringLiteral("%1: %2 m, not %3 m")
                                            .arg(QLatin1String(place.name))
                                            .arg(reach)
                                            .arg(length)));
                }
        }
    QCOMPARE(found, 2);

    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    const auto c2Pixels = [&] {
        const std::optional<QPointF> a = camera.pixelAt(worldOf(*m_frame, kNodes[1]));
        const std::optional<QPointF> b = camera.pixelAt(worldOf(*m_frame, kNodes[2]));
        return a && b ? std::hypot(b->x() - a->x(), b->y() - a->y()) : 0.0;
    };
    const auto middleOf = [&](const QImage &image) {
        const std::optional<QPointF> at = camera.pixelAt(worldOf(*m_frame, c2Middle));
        return at ? image.pixelColor(int(std::floor(at->x())), int(std::floor(at->y()))) : QColor();
    };
    camera.lookAt(worldOf(*m_frame, c2Middle), 600.0, 0.0, 0.0);
    const double near = c2Pixels();
    QVERIFY2(near > 40.0, qPrintable(QString::number(near)));
    const QImage shown = drawWithLod(*device.rhi, camera, network, true);
    QVERIFY(!shown.isNull());
    QVERIFY2(colorDistance(middleOf(shown), conduit.arrowColor) <= 8,
             qPrintable(middleOf(shown).name()));

    camera.lookAt(worldOf(*m_frame, c2Middle), 600.0 * near / 16.0, 0.0, 0.0);
    const double far = c2Pixels();
    QVERIFY2(far > 12.0 && far < 18.0, qPrintable(QString::number(far)));
    const QImage skipped = drawWithLod(*device.rhi, camera, network, true);
    const QImage drawn = drawWithLod(*device.rhi, camera, network, false);
    QVERIFY(!skipped.isNull() && !drawn.isNull());
    skipped.save(outputDir() + QStringLiteral("/r33-far-arrow-skipped.png"));
    drawn.save(outputDir() + QStringLiteral("/r33-far-arrow-drawn.png"));
    QVERIFY2(colorDistance(middleOf(skipped), conduit.arrowColor) > 40,
             qPrintable(middleOf(skipped).name()));
    QVERIFY2(colorDistance(middleOf(drawn), conduit.arrowColor) <= 8,
             qPrintable(middleOf(drawn).name()));
}

void TestSceneNetwork::subPixelBodiesAndStemsAreSkipped()
{
    // R33: a node's body or stem under a device pixel both along and across is not drawn, unless
    // its node is selected. The fidelity fixture's bodies and stems alone, over ground at 0 m: a
    // plan view 20 km out shows none of them, as the ground alone, and every one with the screen
    // LOD off; a selected node's still shows. A plan view 40 m over W shows its body, a point
    // on the screen but wider than a pixel.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_fidelity.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    PlateauHeights plateau(0.0f);
    HeightField field;
    field.setProvider(&plateau);
    const auto full = buildNetworkSnapshot(*layer, *m_frame, &field);
    QVERIFY(full->elevated);
    const auto only = [&](float caps) {
        auto network = std::make_shared<NetworkSnapshot>(*full);
        for (NetworkChunk &chunk : network->chunks) {
            std::vector<NetworkSegment> segments;
            std::vector<quint32> features;
            for (std::size_t i = 0; i < chunk.segments.size(); ++i)
                if (chunk.segments[i].caps == caps) {
                    segments.push_back(chunk.segments[i]);
                    features.push_back(chunk.segmentFeatures[i]);
                }
            chunk.segments = std::move(segments);
            chunk.segmentFeatures = std::move(features);
            chunk.markers.clear();
            chunk.markerFeatures.clear();
            chunk.arrows.clear();
        }
        network->conduits.clear();
        return std::shared_ptr<const NetworkSnapshot>(std::move(network));
    };
    const auto bodies = only(kBodyCaps);
    const auto stems = only(kStemCaps);
    QVERIFY(bodies->segmentCount() > 0);
    QVERIFY2(stems->segmentCount() > 0, "no stem carries kStemCaps");

    const Place middle = {"middle", 1161250.0, 7430000.0};
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldAt(*m_frame, middle, 0.0), 20000.0, 0.0, 0.0);
    const QImage ground = drawWithLod(*device.rhi, camera, nullptr, true);
    QVERIFY(!ground.isNull());
    const int a = swmm_node_index(layer->engine(), "A");
    QVERIFY(a >= 0);
    for (const auto &[name, network] : {std::pair{"bodies", bodies}, std::pair{"stems", stems}}) {
        const QImage skipped = drawWithLod(*device.rhi, camera, network, true);
        const QImage drawn = drawWithLod(*device.rhi, camera, network, false);
        auto selection = std::make_shared<SelectionSnapshot>();
        selection->networkRevision = network->revision;
        selection->revision = 1;
        selection->flags.assign(network->features.size(), 0);
        for (std::size_t f = 0; f < network->features.size(); ++f)
            if (network->features[f].kind == NetworkFeature::Node &&
                network->features[f].index == a)
                selection->flags[f] = 1;
        const QImage selected = drawWithLod(*device.rhi, camera, network, true, selection);
        QVERIFY(!skipped.isNull() && !drawn.isNull() && !selected.isNull());
        drawn.save(outputDir() + QStringLiteral("/r33-far-%1-drawn.png").arg(QLatin1String(name)));
        QVERIFY2(pixelsApart(skipped, ground) == 0,
                 qPrintable(QStringLiteral("%1: %2 px drawn")
                                .arg(QLatin1String(name))
                                .arg(pixelsApart(skipped, ground))));
        QVERIFY2(pixelsApart(drawn, ground) > 0, name);
        QVERIFY2(pixelsApart(selected, ground) > 0, name);
    }

    camera.lookAt(worldAt(*m_frame, kFidelityNodes[0], 0.0), 40.0, 0.0, 0.0);
    const QImage close = drawWithLod(*device.rhi, camera, bodies, true);
    QVERIFY(!close.isNull());
    close.save(outputDir() + QStringLiteral("/r33-close-body.png"));
    const std::optional<QPointF> w = camera.pixelAt(worldAt(*m_frame, kFidelityNodes[0], 0.0));
    QVERIFY(w);
    const QColor fill = layer->storageSymbol().fillColor;
    const QColor seen = close.pixelColor(int(std::floor(w->x())), int(std::floor(w->y())));
    QVERIFY2(colorDistance(seen, QColor(244, 244, 240)) > 20,
             qPrintable(
                 QStringLiteral("W's body shows %1 (its fill %2)").arg(seen.name(), fill.name())));
}

void TestSceneNetwork::streetPicturesUnchangedByLod()
{
    // R33: what the screen LOD leaves out is under a pixel: a street view of the fidelity
    // fixture, every link, glyph, body and stem in it, is the same picture with it on and off.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_fidelity.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    SWMMElementSymbol conduit = layer->conduitSymbol();
    conduit.showArrows = false; // farArrowsAreSkipped's
    layer->setConduitSymbol(conduit);
    PlateauHeights plateau(0.0f);
    HeightField field;
    field.setProvider(&plateau);
    const std::shared_ptr<const NetworkSnapshot> network =
        buildNetworkSnapshot(*layer, *m_frame, &field);
    QVERIFY(network->elevated);
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Perspective);
    camera.lookAt(worldAt(*m_frame, kFidelityNodes[2], 6.0), 120.0, 35.0, 65.0);
    const QImage ground = drawWithLod(*device.rhi, camera, nullptr, true);
    const QImage on = drawWithLod(*device.rhi, camera, network, true);
    const QImage off = drawWithLod(*device.rhi, camera, network, false);
    QVERIFY(!ground.isNull() && !on.isNull() && !off.isNull());
    on.save(outputDir() + QStringLiteral("/r33-street-lod.png"));
    QVERIFY2(pixelsApart(on, ground) > 1000, qPrintable(QString::number(pixelsApart(on, ground))));
    QCOMPARE(pixelsApart(on, off), 0);
    // A stem draws as the wire with two round caps it was before it had its own caps value.
    auto legacy = std::make_shared<NetworkSnapshot>(*network);
    int stems = 0;
    for (NetworkChunk &chunk : legacy->chunks)
        for (NetworkSegment &segment : chunk.segments)
            if (segment.caps == kStemCaps) {
                segment.caps = 3.0f;
                ++stems;
            }
    QVERIFY(stems > 0);
    QCOMPARE(pixelsApart(drawWithLod(*device.rhi, camera, legacy, false), off), 0);
}

void TestSceneNetwork::scaleMeasurement()
{
    // P4 sub-plan R28: the cost at a million links and nodes. Gated: GLOBE_SCALE_INP names a grid
    // network from tests/tools/make_grid_network_inp.py (grid_300.inp: 90,000 junctions, 300
    // outfalls and 90,000 conduits; grid_1000.inp: a million of each). Measures the model load,
    // the snapshot build on a level terrain at inverts (the elevated case: bodies and tubes), the
    // snapshot's sizes and footprint, and offscreen frames at an overview (plan) and at street
    // level (perspective, and straight down at 60 m: R32's culling alone) with QRhi timestamps;
    // writes p4/scale/measure-<name>.json (GLOBE_SCALE_OUT: another folder). Nothing is
    // asserted against a target: the plan's section 4.6 table is read against the JSON.
    const QString path = qEnvironmentVariable("GLOBE_SCALE_INP");
    if (path.isEmpty())
        QSKIP(
            "Set GLOBE_SCALE_INP to a network to measure (tests/tools/make_grid_network_inp.py).");
    Device device = openDevice(QRhi::EnableTimestamps);
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    QJsonObject report;
    report.insert(QStringLiteral("inp"), path);
    report.insert(QStringLiteral("backend"), QString::fromUtf8(device.rhi->backendName()));
    report.insert(QStringLiteral("timestamps"), device.rhi->isFeatureSupported(QRhi::Timestamps));

    const qint64 footprintStart = footprintBytes();
    QElapsedTimer clock;
    clock.start();
    OpenSWMMVisWorkspace *ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
    auto *window = new SWMMVisProjectWindow(ws, path, nullptr);
    const auto cleanup = qScopeGuard([&] {
        delete window;
        delete ws;
    });
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    report.insert(QStringLiteral("loadMs"), double(clock.nsecsElapsed()) / 1e6);
    report.insert(QStringLiteral("loadFootprintMiB"),
                  double(footprintBytes() - footprintStart) / (1024.0 * 1024.0));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    GeoFrame frame(window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());

    PlateauHeights plateau(0.0f);
    HeightField field;
    field.setProvider(&plateau);
    const qint64 footprintBefore = footprintBytes();
    clock.restart();
    const std::shared_ptr<const NetworkSnapshot> snapshot =
        buildNetworkSnapshot(*layer, frame, &field);
    report.insert(QStringLiteral("snapshotMs"), double(clock.nsecsElapsed()) / 1e6);
    report.insert(QStringLiteral("snapshotFootprintMiB"),
                  double(footprintBytes() - footprintBefore) / (1024.0 * 1024.0));
    QVERIFY(snapshot);
    QVERIFY(snapshot->elevated);
    std::size_t markers = 0;
    std::size_t arrows = 0;
    for (const NetworkChunk &chunk : snapshot->chunks) {
        markers += chunk.markers.size();
        arrows += chunk.arrows.size();
    }
    int counts[4] = {0, 0, 0, 0};
    for (const NetworkFeature &feature : snapshot->features)
        ++counts[feature.kind];
    const std::size_t segments = snapshot->segmentCount();
    report.insert(QStringLiteral("nodes"), counts[NetworkFeature::Node]);
    report.insert(QStringLiteral("links"), counts[NetworkFeature::Link]);
    report.insert(QStringLiteral("subcatchments"), counts[NetworkFeature::Subcatchment]);
    report.insert(QStringLiteral("gages"), counts[NetworkFeature::Gage]);
    report.insert(QStringLiteral("chunks"), qint64(snapshot->chunks.size()));
    report.insert(QStringLiteral("segments"), qint64(segments));
    report.insert(QStringLiteral("markers"), qint64(markers));
    report.insert(QStringLiteral("arrows"), qint64(arrows));
    report.insert(QStringLiteral("instanceMiB"),
                  double(segments * sizeof(NetworkSegment) + markers * sizeof(NetworkMarker) +
                         arrows * sizeof(NetworkArrow)) /
                      (1024.0 * 1024.0));

    const QString dir = qEnvironmentVariable("GLOBE_SCALE_OUT", QStringLiteral(SCENE_TEST_OUTPUT) +
                                                                    QStringLiteral("/scale"));
    QDir().mkpath(dir);
    const QString base = QFileInfo(path).completeBaseName();
    const auto median = [](std::vector<double> values) {
        std::erase_if(values, [](double v) { return !(v > 0.0); });
        if (values.empty())
            return 0.0;
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    // Twenty frames of one view: the first carries the upload; the medians leave it out.
    const auto frames = [&](const char *name, const SceneCameraModel &camera) {
        QRhi &rhi = *device.rhi;
        GlobeRenderer renderer;
        renderer.setHeightProvider(&plateau);
        auto ownedPass = std::make_unique<NetworkPass>();
        NetworkPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setNetwork(snapshot);
        const GlobeRenderer::FrameInput input = inputFor(camera);
        const QSize size = input.view.viewport;
        std::unique_ptr<QRhiTexture> color(
            rhi.newTexture(QRhiTexture::RGBA8, size, 1,
                           QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        std::unique_ptr<QRhiTexture> depth(
            rhi.newTexture(QRhiTexture::D32F, size, 1, QRhiTexture::RenderTarget));
        QVERIFY(color->create() && depth->create());
        QRhiTextureRenderTargetDescription description{QRhiColorAttachment(color.get())};
        description.setDepthTexture(depth.get());
        std::unique_ptr<QRhiTextureRenderTarget> target(rhi.newTextureRenderTarget(description));
        std::unique_ptr<QRhiRenderPassDescriptor> passDescriptor(
            target->newCompatibleRenderPassDescriptor());
        target->setRenderPassDescriptor(passDescriptor.get());
        QVERIFY(target->create());
        std::vector<double> wall;
        std::vector<double> gpu;
        std::vector<double> record;
        QImage image;
        constexpr int kFrames = 20;
        for (int i = 0; i < kFrames; ++i) {
            QElapsedTimer frameClock;
            frameClock.start();
            QRhiCommandBuffer *commands = nullptr;
            QVERIFY(rhi.beginOffscreenFrame(&commands) == QRhi::FrameOpSuccess);
            const bool ok = renderer.render(&rhi, commands, target.get(), input);
            QRhiReadbackResult readback;
            if (i == kFrames - 1) {
                QRhiResourceUpdateBatch *batch = rhi.nextResourceUpdateBatch();
                batch->readBackTexture(QRhiReadbackDescription(color.get()), &readback);
                commands->resourceUpdate(batch);
            }
            rhi.endOffscreenFrame();
            QVERIFY(ok);
            wall.push_back(double(frameClock.nsecsElapsed()) / 1e6);
            gpu.push_back(renderer.stats().gpuMs);
            record.push_back(renderer.stats().recordMs);
            if (i == kFrames - 1) {
                image = QImage(reinterpret_cast<const uchar *>(readback.data.constData()),
                               readback.pixelSize.width(), readback.pixelSize.height(),
                               QImage::Format_RGBA8888)
                            .copy();
                if (rhi.isYUpInFramebuffer())
                    image = image.flipped(Qt::Vertical);
            }
        }
        renderer.release();
        image.save(dir + QStringLiteral("/%1-%2.png").arg(base, QLatin1String(name)));
        QJsonObject view;
        view.insert(QStringLiteral("firstFrameMs"), wall.front());
        view.insert(QStringLiteral("wallMedianMs"),
                    median(std::vector<double>(wall.begin() + 1, wall.end())));
        view.insert(QStringLiteral("gpuMedianMs"),
                    median(std::vector<double>(gpu.begin() + 1, gpu.end())));
        view.insert(QStringLiteral("recordMedianMs"),
                    median(std::vector<double>(record.begin() + 1, record.end())));
        view.insert(QStringLiteral("eyeAltitudeM"), camera.eyeAltitude());
        view.insert(QStringLiteral("rangeM"), camera.range());
        // R32: what the view left out.
        view.insert(QStringLiteral("culled"), pass->stats().culled);
        view.insert(QStringLiteral("segmentsDrawn"), pass->stats().segmentsDrawn);
        view.insert(QStringLiteral("markersDrawn"), pass->stats().markersDrawn);
        view.insert(QStringLiteral("arrowsDrawn"), pass->stats().arrowsDrawn);
        report.insert(QLatin1String(name), view);
    };

    const MapExtent extent = window->canvas()->layerExtentInCanvasCRS(layer);
    QVERIFY(extent.isValid());
    const double diagonal =
        std::hypot(extent.xMax() - extent.xMin(), extent.yMax() - extent.yMin());
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({1280, 800});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldOf(frame, 0.5 * (extent.xMin() + extent.xMax()),
                          0.5 * (extent.yMin() + extent.yMax())),
                  0.7 * diagonal, 0.0, 0.0);
    frames("overview", camera);
    camera.setMode(Mode::Perspective);
    const Place corner = {"", extent.xMin() + 40.0, extent.yMin() + 40.0};
    camera.lookAt(worldAt(frame, corner, 0.0), 60.0, 35.0, 70.0);
    frames("street", camera);
    camera.lookAt(worldAt(frame, corner, 0.0), 60.0, 0.0, 0.0);
    frames("streetDown", camera);
    report.insert(QStringLiteral("footprintEndMiB"),
                  double(footprintBytes() - footprintStart) / (1024.0 * 1024.0));

    QFile out(dir + QStringLiteral("/measure-%1.json").arg(base));
    QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
    out.write(QJsonDocument(report).toJson());
    qInfo().noquote() << QJsonDocument(report).toJson(QJsonDocument::Compact);
}

void TestSceneNetwork::bellingeFidelity()
{
    // P4 sub-plan R21 (every node and link of the model is in the snapshot) and R22 on the
    // owner's Bellinge fixture with its SRTM terrain: (a) every link's ends against the Profile
    // Plot's rules, every node's body from its invert to its rim, its glyph on the terrain and
    // its stem between them, every tube as deep as its section (gate: worst 1 cm); (b) the
    // longest trunk path from the side at exaggeration 10 beside the Profile Plot of the same
    // links, with a table of inverts read from both. CSVs, pictures and FIDELITY_NETWORK.md go
    // to p4/fidelity/. Gated on the fixture, which is not in the repository.
    const QString fixtureDir =
        QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/../p2/look/fixture/bellinge_2d");
    const QString inp = fixtureDir + QStringLiteral("/BellingeSWMM_v021_nopervious.inp");
    const QString dem = fixtureDir + QStringLiteral("/output_SRTMGL1.tif");
    if (!QFileInfo::exists(inp) || !QFileInfo::exists(dem))
        QSKIP("The Bellinge look fixture (tests/output/globe3d/p2/look/fixture) is not present.");
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/fidelity");
    QDir().mkpath(dir);

    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, inp, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    SWMM_Engine engine = layer->engine();
    QVERIFY(engine);
    GeoFrame frame(window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());

    // The SRTM terrain, sampled at its deepest level over the model's extent, as the view does.
    TerrainTileSource terrain;
    const MapExtent extent = window->canvas()->layerExtentInCanvasCRS(layer);
    QVERIFY(extent.isValid());
    TileBounds bounds{1.0e9, 1.0e9, -1.0e9, -1.0e9};
    for (const auto [x, y] :
         {std::pair{extent.xMin(), extent.yMin()}, std::pair{extent.xMax(), extent.yMin()},
          std::pair{extent.xMin(), extent.yMax()}, std::pair{extent.xMax(), extent.yMax()}}) {
        double lon = 0.0;
        double lat = 0.0;
        QVERIFY(frame.canvasToGeodetic(x, y, lon, lat));
        bounds.west = std::min(bounds.west, lon);
        bounds.east = std::max(bounds.east, lon);
        bounds.south = std::min(bounds.south, lat);
        bounds.north = std::max(bounds.north, lat);
    }
    terrain.setModelExtent(bounds);
    TerrainSource source;
    source.path = dem;
    source.name = QStringLiteral("SRTM");
    terrain.setSource(source);
    QVERIFY2(QTest::qWaitFor([&] { return terrain.probe().ok; }, 30000), "the DEM never opened");
    const int zoom = terrain.maxDataZoom();
    const TileId first = TilePyramid::tileAt(bounds.west, bounds.north, zoom);
    const TileId last = TilePyramid::tileAt(bounds.east, bounds.south, zoom);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     bool all = true;
                     for (int x = first.x; x <= last.x; ++x)
                         for (int y = first.y; y <= last.y; ++y)
                             all = terrain.heightTile(TileId{zoom, x, y}, true) && all;
                     terrain.endFrame();
                     return all;
                 },
                 120000),
             "the terrain tiles never arrived");
    HeightField field;
    field.setProvider(&terrain);
    QVERIFY(field.hasTerrain());
    const double base = terrain.baseHeight();
    field.setRelief(1.0, base);
    {
        // P4.6e (R15), measured first: the build against the plan's 8 ms GUI budget (section 4.6),
        // the median of 9 builds with the DEM and without a surface; and the engine's reads alone
        // (what a worker build would still read on the GUI thread). Into build_ms.json.
        const auto median = [](const std::function<void()> &work) {
            std::vector<double> ms;
            for (int i = 0; i < 9; ++i) {
                QElapsedTimer clock;
                clock.start();
                work();
                ms.push_back(double(clock.nsecsElapsed()) / 1.0e6);
            }
            std::sort(ms.begin(), ms.end());
            return ms[ms.size() / 2];
        };
        double sink = 0.0;
        QJsonObject times;
        times.insert(QStringLiteral("withDemMedianMs"), median([&] {
                         sink += double(buildNetworkSnapshot(*layer, frame, &field)->revision);
                     }));
        times.insert(QStringLiteral("flatMedianMs"), median([&] {
                         sink += double(buildNetworkSnapshot(*layer, frame)->revision);
                     }));
        times.insert(QStringLiteral("engineReadsMedianMs"), median([&] {
                         for (int i = 0; i < swmm_node_count(engine); ++i) {
                             double invert = 0.0;
                             double depth = 0.0;
                             swmm_node_get_invert_elev(engine, i, &invert);
                             swmm_node_get_max_depth(engine, i, &depth);
                             sink += invert + depth;
                         }
                         for (int i = 0; i < swmm_link_count(engine); ++i) {
                             double up = 0.0;
                             double down = 0.0;
                             swmm_link_get_offset_up(engine, i, &up);
                             swmm_link_get_offset_dn(engine, i, &down);
                             sink += up + down;
                         }
                     }));
        times.insert(QStringLiteral("budgetMs"), 8.0);
        QFile out(dir + QStringLiteral("/build_ms.json"));
        QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
        out.write(QJsonDocument(times).toJson());
        qInfo().noquote() << "P4.6e Bellinge network build"
                          << QJsonDocument(times).toJson(QJsonDocument::Compact) << sink * 0.0;
    }
    const auto network = buildNetworkSnapshot(*layer, frame, &field);
    QVERIFY(network->elevated);
    const auto pieces = piecesByFeature(*network);
    const std::vector<PlacedMarker> markers = markersOf(*network);
    std::map<int, const std::vector<Piece> *> nodePieces;
    std::map<int, const std::vector<Piece> *> linkPieces;
    std::map<int, const PlacedMarker *> nodeGlyphs;
    int nodeFeatures = 0;
    int linkFeatures = 0;
    for (const NetworkFeature &f : network->features) {
        nodeFeatures += f.kind == NetworkFeature::Node ? 1 : 0;
        linkFeatures += f.kind == NetworkFeature::Link ? 1 : 0;
    }
    for (const auto &[feature, list] : pieces) {
        const NetworkFeature &f = network->features[feature];
        if (f.kind == NetworkFeature::Node)
            nodePieces[f.index] = &list;
        else if (f.kind == NetworkFeature::Link)
            linkPieces[f.index] = &list;
    }
    for (const PlacedMarker &m : markers)
        if (network->features[m.feature].kind == NetworkFeature::Node)
            nodeGlyphs[network->features[m.feature].index] = &m;
    const int nodeCount = swmm_node_count(engine);
    const int linkCount = swmm_link_count(engine);
    QCOMPARE(nodeFeatures, nodeCount);           // R21: every node is a feature,
    QCOMPARE(linkFeatures, linkCount);           // every link too,
    QCOMPARE(int(nodeGlyphs.size()), nodeCount); // every node has its glyph,
    QCOMPARE(int(linkPieces.size()), linkCount); // every link has at least one piece.
    const auto heightOf = [](const Vec3d &world) {
        return GeoFrame::geodeticFromEcef(world).height;
    };
    // The height of the piece end that stands over \p glyph (within 1 cm horizontally).
    const auto endOver = [&](const std::vector<Piece> &list, const Vec3d &glyph, bool start) {
        const Vec3d up = frame.upAt(glyph);
        for (const Piece &piece : list) {
            const Vec3d offset = (start ? piece.a : piece.b) - glyph;
            const Vec3d along = up * offset.dot(up);
            if ((offset - along).length() <= 0.01)
                return heightOf(start ? piece.a : piece.b);
        }
        return qQNaN();
    };

    // (a) Nodes: body invert -> rim (none at an outfall), glyph on the terrain, a stem between
    // the glyph and the rim where they differ by more than 5 cm; an outfall (a spill point, R25)
    // always has its stem from the glyph to its invert.
    QFile nodesCsv(dir + QStringLiteral("/bellinge_nodes.csv"));
    QVERIFY(nodesCsv.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    nodesCsv.write("node,type,invert_m,rim_m,terrain_m,glyph_m,body_bottom_m,body_top_m,stems,"
                   "worst_m\n");
    double worstNode = 0.0;
    QString worstNodeName;
    QStringList nodeFailures;
    int bodies = 0;
    int stems = 0;
    for (int i = 0; i < nodeCount; ++i) {
        const QString name = QString::fromUtf8(swmm_node_id(engine, i));
        double invert = 0.0;
        double depth = 0.0;
        int type = 0;
        swmm_node_get_invert_elev(engine, i, &invert);
        swmm_node_get_max_depth(engine, i, &depth);
        swmm_node_get_type(engine, i, &type);
        const bool outfall = type == SWMM_NODE_OUTFALL;
        const double rim = invert + depth;
        const PlacedMarker *glyph = nodeGlyphs[i];
        QVERIFY2(glyph, qPrintable(name));
        const GeoPoint g = GeoFrame::geodeticFromEcef(glyph->position);
        const double ground = field.heightAt(g.lon, g.lat);
        double bottom = qQNaN();
        double top = qQNaN();
        int nodeStems = 0;
        double stemWorst = 0.0;
        if (const auto it = nodePieces.find(i); it != nodePieces.end()) {
            for (const Piece &piece : *it->second) {
                if (piece.segment.caps == kBodyCaps) {
                    bottom = heightOf(piece.a);
                    top = heightOf(piece.b);
                } else {
                    ++nodeStems;
                    const double stemEnd = outfall ? invert : rim;
                    stemWorst = std::max({stemWorst, (piece.a - glyph->position).length(),
                                          std::abs(heightOf(piece.b) - stemEnd)});
                }
            }
        }
        bodies += std::isfinite(bottom) ? 1 : 0;
        stems += nodeStems;
        double worst = std::abs(g.height - ground);
        if (outfall) {
            if (std::isfinite(bottom))
                worst = std::max(worst, 1.0); // an outfall has no body
        } else {
            worst = std::isfinite(bottom)
                        ? std::max({worst, std::abs(bottom - invert), std::abs(top - rim)})
                        : 1.0;
        }
        const int expectedStems = outfall ? 1 : (std::abs(rim - ground) > 0.05 ? 1 : 0);
        if (nodeStems != expectedStems)
            worst = std::max(worst, 1.0);
        worst = std::max(worst, stemWorst);
        nodesCsv.write(QStringLiteral("%1,%2,%3,%4,%5,%6,%7,%8,%9,%10\n")
                           .arg(name)
                           .arg(type)
                           .arg(invert, 0, 'f', 4)
                           .arg(rim, 0, 'f', 4)
                           .arg(ground, 0, 'f', 4)
                           .arg(g.height, 0, 'f', 4)
                           .arg(bottom, 0, 'f', 4)
                           .arg(top, 0, 'f', 4)
                           .arg(nodeStems)
                           .arg(worst, 0, 'f', 4)
                           .toUtf8());
        if (worst > worstNode) {
            worstNode = worst;
            worstNodeName = name;
        }
        if (!(worst <= 0.01) && nodeFailures.size() < 20)
            nodeFailures << QStringLiteral("%1 type %2: invert %3 rim %4 ground %5 glyph %6 body "
                                           "%7..%8 stems %9 (expected %10)")
                                .arg(name)
                                .arg(type)
                                .arg(invert)
                                .arg(rim)
                                .arg(ground)
                                .arg(g.height)
                                .arg(bottom)
                                .arg(top)
                                .arg(nodeStems)
                                .arg(expectedStems);
    }
    nodesCsv.close();

    // (a) Links: ends by the Profile Plot's rules (as linkEndsFollowTheProfile), tubes as deep
    // as their sections.
    QFile linksCsv(dir + QStringLiteral("/bellinge_links.csv"));
    QVERIFY(linksCsv.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    linksCsv.write("link,kind,profile_up_m,profile_down_m,full_depth_m,scene_up_m,scene_down_m,"
                   "scene_tube_m,worst_m\n");
    double worstLink = 0.0;
    QString worstLinkName;
    QStringList linkFailures;
    std::vector<double> linkLength(std::size_t(linkCount), 0.0);
    std::vector<int> linkFrom(std::size_t(linkCount), -1);
    std::vector<int> linkTo(std::size_t(linkCount), -1);
    for (int i = 0; i < linkCount; ++i) {
        const QString name = QString::fromUtf8(swmm_link_id(engine, i));
        int from = -1, to = -1;
        swmm_link_get_from_node(engine, i, &from);
        swmm_link_get_to_node(engine, i, &to);
        swmm_link_get_length(engine, i, &linkLength[std::size_t(i)]);
        linkFrom[std::size_t(i)] = from;
        linkTo[std::size_t(i)] = to;
        ProfileRouter::Path path;
        path.nodes = {from, to};
        path.linkIds = {i};
        const ProfileBuilder::PathStatic profile =
            ProfileNetworkAdapter::buildPathStaticFromModel(layer, path);
        QCOMPARE(profile.links.size(), 1);
        QCOMPARE(profile.nodes.size(), 2);
        const ProfileBuilder::LinkStatic &l = profile.links[0];
        const double inlet = profile.nodes[l.reversed ? 1 : 0].invertElev;
        const double outlet = profile.nodes[l.reversed ? 0 : 1].invertElev;
        double up = inlet, down = outlet, depth = 0.0;
        const char *kind = "pump";
        using Kind = ProfileBuilder::LinkKind;
        switch (l.kind) {
        case Kind::Conduit:
            kind = "conduit";
            up = inlet + l.offset1;
            down = outlet + l.offset2;
            depth = l.maxDepth;
            break;
        case Kind::Orifice:
            kind = "orifice";
            up = down = inlet + l.offset1;
            depth = l.maxDepth;
            break;
        case Kind::Weir:
            kind = "weir";
            up = down = inlet + l.crestHeight;
            depth = l.maxDepth;
            break;
        case Kind::Outlet:
            kind = "outlet";
            up = down = inlet + l.crestHeight;
            break;
        default:
            break;
        }
        const std::vector<Piece> *list = linkPieces[i];
        const PlacedMarker *a = nodeGlyphs[from];
        const PlacedMarker *b = nodeGlyphs[to];
        QVERIFY2(list && a && b, qPrintable(name));
        const double sceneUp = endOver(*list, a->position, true);
        const double sceneDown = endOver(*list, b->position, false);
        const double tube = double(list->front().segment.tube);
        const double worst =
            std::max({std::abs(sceneUp - (up + 0.5 * depth)),
                      std::abs(sceneDown - (down + 0.5 * depth)), std::abs(tube - depth)});
        linksCsv.write(QStringLiteral("%1,%2,%3,%4,%5,%6,%7,%8,%9\n")
                           .arg(name, QLatin1String(kind))
                           .arg(up, 0, 'f', 4)
                           .arg(down, 0, 'f', 4)
                           .arg(depth, 0, 'f', 4)
                           .arg(sceneUp - 0.5 * depth, 0, 'f', 4)
                           .arg(sceneDown - 0.5 * depth, 0, 'f', 4)
                           .arg(tube, 0, 'f', 4)
                           .arg(worst, 0, 'f', 4)
                           .toUtf8());
        if (!(worst <= 0.01) || !std::isfinite(worst)) {
            if (linkFailures.size() < 20)
                linkFailures << QStringLiteral("%1 (%2): profile %3 -> %4 m, depth %5; 3D %6 -> "
                                               "%7 m, tube %8")
                                    .arg(name, QLatin1String(kind))
                                    .arg(up)
                                    .arg(down)
                                    .arg(depth)
                                    .arg(sceneUp - 0.5 * depth)
                                    .arg(sceneDown - 0.5 * depth)
                                    .arg(tube);
        }
        if (std::isfinite(worst) && worst > worstLink) {
            worstLink = worst;
            worstLinkName = name;
        } else if (!std::isfinite(worst)) {
            worstLink = std::numeric_limits<double>::infinity();
            worstLinkName = name;
        }
    }
    linksCsv.close();

    // (b) The longest trunk path by conduit length (a depth-first walk down the directed links;
    // a loop ends the walk), through the Profile Plot's adapter.
    std::vector<std::vector<int>> downstream(static_cast<std::size_t>(nodeCount));
    for (int i = 0; i < linkCount; ++i)
        if (linkFrom[std::size_t(i)] >= 0 && linkTo[std::size_t(i)] >= 0)
            downstream[std::size_t(linkFrom[std::size_t(i)])].push_back(i);
    std::vector<double> longest(std::size_t(nodeCount), -1.0); // from this node down, meters
    std::vector<int> nextLink(std::size_t(nodeCount), -1);
    std::vector<char> visiting(std::size_t(nodeCount), 0);
    const std::function<double(int)> walkDown = [&](int node) -> double {
        if (longest[std::size_t(node)] >= 0.0)
            return longest[std::size_t(node)];
        if (visiting[std::size_t(node)])
            return 0.0;
        visiting[std::size_t(node)] = 1;
        double best = 0.0;
        for (const int link : downstream[std::size_t(node)]) {
            const double length =
                linkLength[std::size_t(link)] + walkDown(linkTo[std::size_t(link)]);
            if (length > best) {
                best = length;
                nextLink[std::size_t(node)] = link;
            }
        }
        visiting[std::size_t(node)] = 0;
        longest[std::size_t(node)] = best;
        return best;
    };
    int head = 0;
    for (int n = 0; n < nodeCount; ++n)
        if (walkDown(n) > longest[std::size_t(head)])
            head = n;
    ProfileRouter::Path trunk;
    for (int node = head; node >= 0;) {
        trunk.nodes.append(node);
        const int link = nextLink[std::size_t(node)];
        if (link < 0)
            break;
        trunk.linkIds.append(link);
        node = linkTo[std::size_t(link)];
        if (trunk.nodes.contains(node))
            break;
    }
    QVERIFY(trunk.linkIds.size() >= 2);
    const ProfileBuilder::PathStatic profile =
        ProfileNetworkAdapter::buildPathStaticFromModel(layer, trunk);
    QCOMPARE(profile.nodes.size(), trunk.nodes.size());

    // The side view at exaggeration 10 (and 1), the trunk across the picture, the terrain drawn.
    Device device = openDevice();
    double plotExaggeration = 0.0;
    QStringList pictures;
    if (device.rhi) {
        const Vec3d a = nodeGlyphs[trunk.nodes.first()]->position;
        const Vec3d b = nodeGlyphs[trunk.nodes.last()]->position;
        double ax = 0.0, ay = 0.0, az = 0.0, bx = 0.0, by = 0.0, bz = 0.0;
        QVERIFY(frame.worldToCanvas(a, ax, ay, az) && frame.worldToCanvas(b, bx, by, bz));
        const double bearing = std::atan2(bx - ax, by - ay) * 180.0 / M_PI; // clockwise from north
        const double length = std::hypot(bx - ax, by - ay);
        // The whole trunk from the side, and a closer look at its middle third.
        const auto side = [&](double exaggeration, double share, const char *name) {
            HeightField relief;
            relief.setProvider(&terrain);
            relief.setRelief(exaggeration, base);
            SceneCameraModel camera;
            camera.setFrame(&frame);
            camera.setViewportSize({1600, 600});
            camera.setMode(Mode::Perspective);
            const int middle = trunk.nodes[trunk.nodes.size() / 2];
            const GeoPoint m = GeoFrame::geodeticFromEcef(nodeGlyphs[middle]->position);
            double mx = 0.0, my = 0.0, mz = 0.0;
            frame.worldToCanvas(nodeGlyphs[middle]->position, mx, my, mz);
            Vec3d target;
            frame.canvasToWorld(share < 1.0 ? mx : 0.5 * (ax + bx),
                                share < 1.0 ? my : 0.5 * (ay + by),
                                base + (m.height - base) * exaggeration, target);
            camera.lookAt(target, std::max(length * share * 0.9, 50.0), bearing + 90.0,
                          share < 1.0 ? 72.0 : 78.0);
            GlobeRenderer renderer;
            renderer.setHeightProvider(&terrain);
            auto ownedPass = std::make_unique<NetworkPass>();
            NetworkPass *pass = ownedPass.get();
            renderer.addPass(std::move(ownedPass));
            pass->setNetwork(buildNetworkSnapshot(*layer, frame, &relief));
            GlobeRenderer::FrameInput input = inputFor(camera);
            input.exaggeration = exaggeration;
            input.baseHeight = base;
            input.hillshade = true;
            input.worldBasemap = false;
            input.surfaceColor = QColor(244, 244, 240);
            const QImage image = drawOffscreen(*device.rhi, renderer, input);
            if (!image.isNull() &&
                image.save(dir + QStringLiteral("/%1.png").arg(QLatin1String(name))))
                pictures << QStringLiteral("%1.png").arg(QLatin1String(name));
        };
        side(10.0, 1.0, "bellinge_trunk_side_x10");
        side(10.0, 0.3, "bellinge_trunk_middle_x10");
        side(1.0, 1.0, "bellinge_trunk_side_x1");
    }
    {
        ProfilePlotWidget plot;
        plot.setPath(profile);
        plot.resize(1600, 600);
        plot.fitToExtent();
        plotExaggeration = plot.verticalExaggeration();
        const QImage image = plot.grab().toImage();
        if (!image.isNull() && image.save(dir + QStringLiteral("/bellinge_trunk_profile.png")))
            pictures << QStringLiteral("bellinge_trunk_profile.png");
    }

    // The table of inverts along the trunk, from the profile and from the 3D snapshot.
    QString md;
    md += QStringLiteral("# Network fidelity on Bellinge with its SRTM terrain (P4 R21, R22)\n\n");
    md += QStringLiteral("Model `%1`, terrain `%2`, zoom %3, base height %4 m, exaggeration 1 for "
                         "the checks.\n\n")
              .arg(QFileInfo(inp).fileName(), QFileInfo(dem).fileName())
              .arg(zoom)
              .arg(base, 0, 'f', 2);
    md += QStringLiteral("## R21 counts\n\n| | Model | Snapshot |\n|---|---|---|\n");
    md += QStringLiteral("| Nodes | %1 | %2 features, %3 glyphs, %4 bodies, %5 stems |\n")
              .arg(nodeCount)
              .arg(nodeFeatures)
              .arg(nodeGlyphs.size())
              .arg(bodies)
              .arg(stems);
    md += QStringLiteral("| Links | %1 | %2 features, %3 with pieces |\n\n")
              .arg(linkCount)
              .arg(linkFeatures)
              .arg(linkPieces.size());
    md += QStringLiteral(
        "## R22 (a) worst deviations (gate 1 cm)\n\n| | Worst | Where |\n|---|---|---|\n");
    md += QStringLiteral("| Nodes (body ends, glyph on the terrain, stem) | %1 m | %2 |\n")
              .arg(worstNode, 0, 'f', 4)
              .arg(worstNodeName);
    md += QStringLiteral("| Links (ends, tube depth) | %1 m | %2 |\n\n")
              .arg(worstLink, 0, 'f', 4)
              .arg(worstLinkName);
    md += QStringLiteral("Per element: `bellinge_nodes.csv`, `bellinge_links.csv`.\n\n");
    md += QStringLiteral("## R22 (b) the longest trunk path (%1 links, %2 m)\n\n")
              .arg(trunk.linkIds.size())
              .arg(longest[std::size_t(head)], 0, 'f', 0);
    md += QStringLiteral("Pictures: %1. The Profile Plot's own vertical exaggeration at 1600 x 600 "
                         "is %2:1; the 3D side views are at 10:1 and 1:1.\n\n")
              .arg(pictures.join(QStringLiteral(", ")))
              .arg(plotExaggeration, 0, 'f', 1);
    md += QStringLiteral(
        "| Node | Chainage m | Profile invert m | 3D invert m | Diff m | Profile rim m "
        "| 3D rim m | Terrain m |\n|---|---|---|---|---|---|---|---|\n");
    double worstTrunk = 0.0;
    for (int k = 0; k < profile.nodes.size(); ++k) {
        const int node = trunk.nodes[k];
        const ProfileBuilder::NodeStatic &n = profile.nodes[k];
        const PlacedMarker *glyph = nodeGlyphs[node];
        double bottom = qQNaN();
        double top = qQNaN();
        if (const auto it = nodePieces.find(node); it != nodePieces.end())
            for (const Piece &piece : *it->second)
                if (piece.segment.caps == kBodyCaps) {
                    bottom = heightOf(piece.a);
                    top = heightOf(piece.b);
                }
        int type = 0;
        swmm_node_get_type(engine, node, &type);
        if (type == SWMM_NODE_OUTFALL) {
            // An outfall's invert is where its stem ends (no body).
            if (const auto it = nodePieces.find(node); it != nodePieces.end())
                for (const Piece &piece : *it->second)
                    if (piece.segment.caps != kBodyCaps)
                        bottom = heightOf(piece.b);
        }
        const double diff = bottom - n.invertElev;
        if (std::isfinite(diff))
            worstTrunk = std::max(worstTrunk, std::abs(diff));
        const GeoPoint g = GeoFrame::geodeticFromEcef(glyph->position);
        md += QStringLiteral("| %1 | %2 | %3 | %4 | %5 | %6 | %7 | %8 |\n")
                  .arg(n.name)
                  .arg(k < profile.chainage.size() ? profile.chainage[k] : qQNaN(), 0, 'f', 1)
                  .arg(n.invertElev, 0, 'f', 3)
                  .arg(bottom, 0, 'f', 3)
                  .arg(diff, 0, 'f', 4)
                  .arg(n.invertElev + n.maxDepth, 0, 'f', 3)
                  .arg(top, 0, 'f', 3)
                  .arg(g.height, 0, 'f', 2);
    }
    md += QStringLiteral("\nWorst invert difference along the trunk: %1 m.\n")
              .arg(worstTrunk, 0, 'f', 4);
    QFile report(dir + QStringLiteral("/FIDELITY_NETWORK.md"));
    QVERIFY(report.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    report.write(md.toUtf8());
    report.close();

    QVERIFY2(nodeFailures.isEmpty(), qPrintable(nodeFailures.join(QStringLiteral("\n   "))));
    QVERIFY2(linkFailures.isEmpty(), qPrintable(linkFailures.join(QStringLiteral("\n   "))));
    QVERIFY2(worstNode <= 0.01 && worstLink <= 0.01,
             qPrintable(QStringLiteral("worst node %1 m (%2), worst link %3 m (%4)")
                            .arg(worstNode)
                            .arg(worstNodeName)
                            .arg(worstLink)
                            .arg(worstLinkName)));
}

void TestSceneNetwork::resultDashesDrawQtsPatterns()
{
    // PF8 (owner 2026-12-09: the results rows draw Qt's exact patterns too): a results row's dash,
    // C3's flag carrying its Qt::PenStyle code, draws Qt's pattern along the link in the row's
    // width (4 px): Dash 16 on 8 off, Dot 4 on 8 off, DashDot 16 and 4 on in turn, DashDotDot 16,
    // 4 and 4, 8 off between; no pen draws the link solid. Read by C2DashProbe.
    const SWMMElementSymbol conduits = m_layer->conduitSymbol();
    SWMMElementSymbol bare = conduits;
    bare.showArrows = false; // nothing over C2 between its nodes
    m_layer->setConduitSymbol(bare);
    const auto restore = qScopeGuard([&] { m_layer->setConduitSymbol(conduits); });
    C2DashProbe probe(*m_layer, m_frame.get());
    if (!probe.device.rhi)
        QSKIP("No QRhi device with texture arrays");
    QVERIFY2(probe.problem.isEmpty(), qPrintable(probe.problem));

    const struct {
        Qt::PenStyle style;
        const char *name;
        std::vector<int> on;
    } patterns[] = {{Qt::DashLine, "dash", {16}},
                    {Qt::DotLine, "dot", {4}},
                    {Qt::DashDotLine, "dashdot", {16, 4}},
                    {Qt::DashDotDotLine, "dashdotdot", {16, 4, 4}}};
    for (const auto &pattern : patterns) {
        const QString why = dashRunsMismatch(
            probe.runs(float(pattern.style), 4.0f, 0.5, QLatin1String(pattern.name)), pattern.on,
            8);
        QVERIFY2(why.isEmpty(),
                 qPrintable(QLatin1String(pattern.name) + QStringLiteral(": ") + why));
    }
    const std::vector<C2DashProbe::Run> none =
        probe.runs(float(Qt::NoPen), 4.0f, 0.5, QStringLiteral("nopen"));
    QVERIFY2(none.size() == 1 && none.front().first, "no pen: C2 is not drawn solid");
}

void TestSceneNetwork::selectedDashedLinksCasingIsDashed()
{
    // PF9 (the test gap PF8 left: a selected dashed link's casing): selected, C2 is drawn in its
    // selected width with the selection's casing around it, and both follow its result dash (4 px:
    // Dash 16 on 8 off), as 2D strokes a selected dashed link's casing with its pen's pattern. The
    // row read lies in the casing, half the casing's 1 px past the selected half width; a solid
    // style paints it whole.
    C2DashProbe probe(*m_layer, m_frame.get());
    if (!probe.device.rhi)
        QSKIP("No QRhi device with texture arrays");
    QVERIFY2(probe.problem.isEmpty(), qPrintable(probe.problem));
    probe.selectC2();
    // The casing row lies a pixel or more off the axis row (C2's selected width is 4 px).
    QVERIFY2(probe.halfSelected >= 1.5,
             qPrintable(QStringLiteral("C2's selected half width %1 px").arg(probe.halfSelected)));
    const double casing = probe.halfSelected + 0.5 * NetworkPass::kCasingWidth;
    QString why = dashRunsMismatch(
        probe.runs(float(Qt::DashLine), 4.0f, 0.5, QStringLiteral("selected_axis")), {16}, 8);
    QVERIFY2(why.isEmpty(), qPrintable(QStringLiteral("selected, its axis: ") + why));
    why = dashRunsMismatch(
        probe.runs(float(Qt::DashLine), 4.0f, casing, QStringLiteral("selected_casing")), {16}, 8);
    QVERIFY2(why.isEmpty(), qPrintable(QStringLiteral("selected, its casing: ") + why));
    const std::vector<C2DashProbe::Run> solid =
        probe.runs(float(Qt::SolidLine), 4.0f, casing, QStringLiteral("selected_casing_solid"));
    QVERIFY2(solid.size() == 1 && solid.front().first, "solid: the casing is not drawn whole");
}

void TestSceneNetwork::customDashesDrawTheirPattern()
{
    // PF9 (owner 2026-12-09: custom dash patterns, a dash and gap list in line widths): a piece's
    // custom list draws under C3's flag code 6 (Qt::CustomDashLine) as Qt's pen draws it: {3, 1,
    // 1, 1} at 4 px is 12 on 4 off 4 on 4 off, and four pairs draw whole. Code 6 without a list
    // draws solid, as 2D's pen draws a custom style it has no pattern for.
    C2DashProbe probe(*m_layer, m_frame.get(), [](NetworkSegment &piece) {
        const float custom[8] = {3.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        std::copy(std::begin(custom), std::end(custom), piece.custom);
    });
    if (!probe.device.rhi)
        QSKIP("No QRhi device with texture arrays");
    QVERIFY2(probe.problem.isEmpty(), qPrintable(probe.problem));
    const QString why = dashRunsMismatch(
        probe.runs(float(Qt::CustomDashLine), 4.0f, 0.5, QStringLiteral("custom")), {12, 4}, 4);
    QVERIFY2(why.isEmpty(), qPrintable(QStringLiteral("{3, 1, 1, 1}: ") + why));
    // Four pairs, the bound: {2, 1, 1, 1, 1, 1, 1, 1} is 8 on, then 4 on three times, 4 off
    // between.
    C2DashProbe four(*m_layer, m_frame.get(), [](NetworkSegment &piece) {
        const float custom[8] = {2.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
        std::copy(std::begin(custom), std::end(custom), piece.custom);
    });
    QVERIFY2(four.problem.isEmpty(), qPrintable(four.problem));
    const QString whyFour = dashRunsMismatch(
        four.runs(float(Qt::CustomDashLine), 4.0f, 0.5, QStringLiteral("custom_four")),
        {8, 4, 4, 4}, 4);
    QVERIFY2(whyFour.isEmpty(), qPrintable(QStringLiteral("four pairs: ") + whyFour));

    C2DashProbe bare(*m_layer, m_frame.get());
    QVERIFY2(bare.problem.isEmpty(), qPrintable(bare.problem));
    const std::vector<C2DashProbe::Run> solid =
        bare.runs(float(Qt::CustomDashLine), 4.0f, 0.5, QStringLiteral("custom_none"));
    QVERIFY2(solid.size() == 1 && solid.front().first, "no list: C2 is not drawn solid");
}

namespace
{

/*! \brief P4.6d's GIS fixture (canvas EPSG:3857), north and south of scene_network.inp's nodes. */
constexpr Place kGisLine[] = {
    {"L1", 1161000.0, 7430200.0}, {"L1", 1161200.0, 7430200.0}, {"L1", 1161200.0, 7430250.0}};
/*! \brief Its multi-line's two parts: 0 to 1 and 2 to 3. */
constexpr Place kGisMultiLine[] = {{"ML", 1161000.0, 7429700.0},
                                   {"ML", 1161100.0, 7429700.0},
                                   {"ML", 1161200.0, 7429700.0},
                                   {"ML", 1161300.0, 7429700.0}};
constexpr Place kGisPoint = {"P1", 1161100.0, 7430300.0};
constexpr Place kGisMultiPoint[] = {{"MP", 1161300.0, 7430300.0}, {"MP", 1161400.0, 7430300.0}};
constexpr Place kGisPolygon[] = {{"G", 1161600.0, 7430000.0},
                                 {"G", 1161700.0, 7430000.0},
                                 {"G", 1161700.0, 7430100.0},
                                 {"G", 1161600.0, 7430100.0}};
/*! \brief The fixture's feature ids. */
enum GisId : int { kL1 = 1, kML = 2, kP1 = 3, kMP = 4, kG = 5 };
const QColor kGisLineColor(200, 40, 160);
const QColor kGisFill(10, 200, 30);

/*!
 * \brief Writes P4.6d's GIS fixture to the test output as GeoJSON in EPSG:4326, so the layer
 *        reprojects it to the canvas: L1 a bent line, ML two lines, P1 a point, MP two points and
 *        G a polygon; \p ids keeps those features only (all when empty).
 */
QString writeGisFixture(const GeoFrame &frame, const QString &name, const QList<int> &ids = {})
{
    const auto position = [&](const Place &place) {
        double lon = 0.0;
        double lat = 0.0;
        frame.canvasToGeodetic(place.x, place.y, lon, lat);
        return QJsonArray{lon, lat};
    };
    const auto points = [&](const Place *first, int count) {
        QJsonArray out;
        for (int i = 0; i < count; ++i)
            out.append(position(first[i]));
        return out;
    };
    const auto feature = [](int id, const char *name, const char *type,
                            const QJsonArray &coordinates) {
        QJsonObject geometry;
        geometry.insert(QStringLiteral("type"), QString::fromLatin1(type));
        geometry.insert(QStringLiteral("coordinates"), coordinates);
        QJsonObject properties;
        properties.insert(QStringLiteral("name"), QString::fromLatin1(name));
        QJsonObject out;
        out.insert(QStringLiteral("type"), QStringLiteral("Feature"));
        out.insert(QStringLiteral("id"), id);
        out.insert(QStringLiteral("properties"), properties);
        out.insert(QStringLiteral("geometry"), geometry);
        return out;
    };
    QJsonArray ring = points(kGisPolygon, 4);
    ring.append(position(kGisPolygon[0]));
    const QJsonObject all[] = {
        feature(kL1, "L1", "LineString", points(kGisLine, 3)),
        feature(kML, "ML", "MultiLineString",
                QJsonArray{points(kGisMultiLine, 2), points(kGisMultiLine + 2, 2)}),
        feature(kP1, "P1", "Point", position(kGisPoint)),
        feature(kMP, "MP", "MultiPoint", points(kGisMultiPoint, 2)),
        feature(kG, "G", "Polygon", QJsonArray{ring})};
    QJsonArray features;
    for (const QJsonObject &f : all)
        if (ids.isEmpty() || ids.contains(f.value(QStringLiteral("id")).toInt()))
            features.append(f);
    QJsonObject collection;
    collection.insert(QStringLiteral("type"), QStringLiteral("FeatureCollection"));
    collection.insert(QStringLiteral("features"), features);
    const QString dir = outputDir() + QStringLiteral("/gis");
    QDir().mkpath(dir);
    const QString path = dir + QLatin1Char('/') + name + QStringLiteral(".geojson");
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return {};
    file.write(QJsonDocument(collection).toJson());
    return path;
}

/*! \brief P4.6d's symbol: a 14 px green star with a 2 px black outline, a 5 px dash-dot line. */
GISVectorSymbol gisSymbol()
{
    GISVectorSymbol symbol;
    symbol.markerShape = GISVectorSymbol::Star;
    symbol.markerSize = 14.0;
    symbol.markerFill = kGisFill;
    symbol.markerOutline = QColor(Qt::black);
    symbol.markerOutlineW = 2.0;
    symbol.linePen = QPen(kGisLineColor, 5.0, Qt::DashDotLine);
    return symbol;
}

/*! \brief The feature in \p pieces with a piece starting at \p place, or -1. */
qint64 featureStartingAt(const std::map<quint32, std::vector<Piece>> &pieces, const Vec3d &place)
{
    for (const auto &[feature, list] : pieces)
        for (const Piece &p : list)
            if ((p.a - place).length() <= kFloatBudget)
                return feature;
    return -1;
}

} // namespace

void TestSceneNetwork::gisLinesAndPointsFollowTheirSymbol()
{
    // P4.6d (R14): a GIS layer's lines and points in the 3D view as populateScene draws them in 2D:
    // the lines in the symbol's pen (color, width, pattern, cap), the points in its marker (shape,
    // size, fill, outline), on the surface and drawn on top of it; the drape draws the polygons.
    GISVectorLayer layer(writeGisFixture(*m_frame, QStringLiteral("symbol")));
    QVERIFY(layer.ogrLayer());
    layer.setSymbol(gisSymbol());
    const auto vectors = buildVectorSnapshot({&layer}, *m_frame, m_window->canvas()->canvasSRS());
    QVERIFY(vectors);
    QVERIFY(!vectors->elevated);
    QVERIFY(vectors->onTop);
    // A feature entry per part: L1, ML's two lines, P1 and MP's two points.
    QCOMPARE(vectors->features.size(), std::size_t(6));
    for (const NetworkFeature &f : vectors->features)
        QCOMPARE(f.kind, NetworkFeature::Vector);

    const auto pieces = piecesByFeature(*vectors);
    QCOMPARE(pieces.size(), std::size_t(3));
    for (const auto &[feature, list] : pieces)
        for (const Piece &p : list) {
            QCOMPARE(unpack(p.segment.color), kGisLineColor);
            QCOMPARE(p.segment.width, 5.0f);
            QCOMPARE(p.segment.pattern, float(Qt::DashDotLine));
            QCOMPARE(p.segment.dash, 45.0f);   // DashDot's 9 widths
            QCOMPARE(p.segment.dashCap, 1.0f); // QPen's square cap
            QCOMPARE(p.segment.onSurface, 1.0f);
            QCOMPARE(p.segment.tube, 0.0f);
            QVERIFY((p.b - p.a).length() <= kMaxSegmentMeters + kFloatBudget);
        }
    // Reprojected to the canvas: L1 runs from its start through its bend to its end, ML's parts
    // apart; on the ellipsoid without a surface.
    const qint64 l1 = featureStartingAt(pieces, worldOf(*m_frame, kGisLine[0]));
    QVERIFY(l1 >= 0);
    const std::vector<Vec3d> passed = walk(pieces.at(quint32(l1)), worldOf(*m_frame, kGisLine[0]),
                                           worldOf(*m_frame, kGisLine[2]));
    QVERIFY(!passed.empty());
    QVERIFY(std::any_of(passed.cbegin(), passed.cend(), [&](const Vec3d &v) {
        return (v - worldOf(*m_frame, kGisLine[1])).length() <= kFloatBudget;
    }));
    for (int part = 0; part < 2; ++part) {
        const qint64 ml = featureStartingAt(pieces, worldOf(*m_frame, kGisMultiLine[2 * part]));
        QVERIFY(ml >= 0 && ml != l1);
        QVERIFY(!walk(pieces.at(quint32(ml)), worldOf(*m_frame, kGisMultiLine[2 * part]),
                      worldOf(*m_frame, kGisMultiLine[2 * part + 1]))
                     .empty());
    }

    const std::vector<PlacedMarker> markers = markersOf(*vectors);
    QCOMPARE(markers.size(), std::size_t(3));
    for (const Place &place : {kGisPoint, kGisMultiPoint[0], kGisMultiPoint[1]}) {
        const PlacedMarker *m = markerAt(markers, worldOf(*m_frame, place));
        QVERIFY2(m, place.name);
        QCOMPARE(m->marker.shape, float(int(OpenSWMM::Render::MarkerShape::Star)));
        QCOMPARE(m->marker.size, 14.0f);
        QCOMPARE(unpack(m->marker.fill), kGisFill);
        QCOMPARE(unpack(m->marker.outline), QColor(Qt::black));
        QCOMPARE(m->marker.outlineWidth, 2.0f);
        QCOMPARE(m->marker.ground, 0.0f);
    }
}

void TestSceneNetwork::gisSelectionIsBakedAtBuild()
{
    // P4.6d: the selected features as 2D draws them (populateScene): a line in the selection pen's
    // color, 2 px wider and solid; a point filled in it, its outline kept. Written into the
    // instances when the snapshot is built: the view rebuilds it when the selection changes.
    PreferencesManager *prefs = PreferencesManager::instance();
    const QPen before = prefs->selectionPen(QStringLiteral("node"));
    const auto restore =
        qScopeGuard([&] { prefs->setSelectionPen(QStringLiteral("node"), before); });
    prefs->setSelectionPen(QStringLiteral("node"), QPen(QColor(Qt::magenta), 3.0));
    GISVectorLayer layer(writeGisFixture(*m_frame, QStringLiteral("selection")));
    QVERIFY(layer.ogrLayer());
    layer.setSymbol(gisSymbol());
    layer.setSelectedFeatureIds({kL1, kP1});
    const auto vectors = buildVectorSnapshot({&layer}, *m_frame, m_window->canvas()->canvasSRS());
    QVERIFY(vectors);

    const auto pieces = piecesByFeature(*vectors);
    const qint64 l1 = featureStartingAt(pieces, worldOf(*m_frame, kGisLine[0]));
    QVERIFY(l1 >= 0);
    for (const auto &[feature, list] : pieces)
        for (const Piece &p : list) {
            const bool selected = feature == quint32(l1);
            QCOMPARE(unpack(p.segment.color), selected ? QColor(Qt::magenta) : kGisLineColor);
            QCOMPARE(p.segment.width, selected ? 7.0f : 5.0f);
            QCOMPARE(p.segment.pattern, selected ? float(Qt::SolidLine) : float(Qt::DashDotLine));
            QCOMPARE(p.segment.dash, selected ? 0.0f : 45.0f);
        }
    const std::vector<PlacedMarker> markers = markersOf(*vectors);
    QCOMPARE(markers.size(), std::size_t(3));
    for (const Place &place : {kGisPoint, kGisMultiPoint[0], kGisMultiPoint[1]}) {
        const PlacedMarker *m = markerAt(markers, worldOf(*m_frame, place));
        QVERIFY2(m, place.name);
        const bool selected = qstrcmp(place.name, kGisPoint.name) == 0;
        QCOMPARE(unpack(m->marker.fill), selected ? QColor(Qt::magenta) : kGisFill);
        QCOMPARE(unpack(m->marker.outline), QColor(Qt::black));
        QCOMPARE(m->marker.outlineWidth, 2.0f);
    }
}

void TestSceneNetwork::gisHiddenLayerAndPolygonsDrawNothing()
{
    // P4.6d: a hidden layer and a clear one draw nothing; the layer's opacity scales its alphas
    // (2D's item opacity); a polygon layer has nothing here (the drape draws it); the attribute
    // filter holds.
    const SpatialReferenceSystem *canvas = m_window->canvas()->canvasSRS();
    GISVectorLayer layer(writeGisFixture(*m_frame, QStringLiteral("hidden")));
    QVERIFY(layer.ogrLayer());
    layer.setSymbol(gisSymbol());
    layer.setVisible(false);
    QVERIFY(!buildVectorSnapshot({&layer}, *m_frame, canvas));
    layer.setVisible(true);
    layer.setOpacity(0.0);
    QVERIFY(!buildVectorSnapshot({&layer}, *m_frame, canvas));
    layer.setOpacity(0.5);
    const auto half = buildVectorSnapshot({&layer}, *m_frame, canvas);
    QVERIFY(half);
    QVERIFY(half->segmentCount() > 0);
    for (const auto &[feature, list] : piecesByFeature(*half))
        for (const Piece &p : list)
            QCOMPARE(p.segment.color >> 24, 128u);
    const std::vector<PlacedMarker> halfMarkers = markersOf(*half);
    QCOMPARE(halfMarkers.size(), std::size_t(3));
    for (const PlacedMarker &m : halfMarkers) {
        QCOMPARE(m.marker.fill >> 24, 128u);
        QCOMPARE(m.marker.outline >> 24, 128u);
    }

    GISVectorLayer polygons(writeGisFixture(*m_frame, QStringLiteral("polygon"), {kG}));
    QVERIFY(polygons.ogrLayer());
    QVERIFY(!buildVectorSnapshot({&polygons}, *m_frame, canvas));

    layer.setOpacity(1.0);
    layer.setFilterExpression(QStringLiteral("name = 'P1'"));
    const auto filtered = buildVectorSnapshot({&layer}, *m_frame, canvas);
    QVERIFY(filtered);
    QCOMPARE(filtered->segmentCount(), std::size_t(0));
    const std::vector<PlacedMarker> one = markersOf(*filtered);
    QCOMPARE(one.size(), std::size_t(1));
    QVERIFY(markerAt(one, worldOf(*m_frame, kGisPoint)));
}

void TestSceneNetwork::gisLinesAndPointsSitOnTheTerrain()
{
    // P4.6d: on the displayed surface (here a 1000 m plateau), never elevated, drawn on top.
    PlateauHeights plateau;
    HeightField field;
    field.setProvider(&plateau);
    GISVectorLayer layer(writeGisFixture(*m_frame, QStringLiteral("terrain")));
    QVERIFY(layer.ogrLayer());
    const auto vectors =
        buildVectorSnapshot({&layer}, *m_frame, m_window->canvas()->canvasSRS(), &field);
    QVERIFY(vectors);
    QVERIFY(!vectors->elevated);
    QVERIFY(vectors->onTop);
    const auto onThePlateau = [](const Vec3d &world) {
        return std::abs(GeoFrame::geodeticFromEcef(world).height - 1000.0) < 0.01;
    };
    const std::vector<PlacedMarker> markers = markersOf(*vectors);
    QCOMPARE(markers.size(), std::size_t(3));
    for (const PlacedMarker &m : markers)
        QVERIFY2(onThePlateau(m.position),
                 qPrintable(QString::number(GeoFrame::geodeticFromEcef(m.position).height)));
    int ends = 0;
    for (const auto &[feature, list] : piecesByFeature(*vectors))
        for (const Piece &p : list) {
            QVERIFY(onThePlateau(p.a) && onThePlateau(p.b));
            ends += 2;
        }
    QVERIFY(ends > 0);
}

void TestSceneNetwork::gisLinesAndPointsDrawOffscreen()
{
    // P4.6d: the pass draws them: P1's star filled at its pixel, L1's first leg dashed in the
    // line's color.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    GISVectorLayer layer(writeGisFixture(*m_frame, QStringLiteral("offscreen")));
    QVERIFY(layer.ogrLayer());
    layer.setSymbol(gisSymbol());
    const auto vectors = buildVectorSnapshot({&layer}, *m_frame, m_window->canvas()->canvasSRS());
    QVERIFY(vectors);

    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldOf(*m_frame, 1161200.0, 7430250.0), 600.0, 0.0, 0.0);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(vectors);
    const QImage image = drawOffscreen(*device.rhi, renderer, inputFor(camera));
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/gis-lines-and-points.png"));
    QCOMPARE(pass->stats().markers, 3);

    const std::optional<QPointF> p1 = camera.pixelAt(worldOf(*m_frame, kGisPoint));
    QVERIFY(p1 && image.rect().contains(p1->toPoint()));
    const QColor center = image.pixelColor(int(std::floor(p1->x())), int(std::floor(p1->y())));
    QVERIFY2(colorDistance(center, kGisFill) <= 8, qPrintable(center.name()));

    const std::optional<QPointF> a = camera.pixelAt(worldOf(*m_frame, kGisLine[0]));
    const std::optional<QPointF> b = camera.pixelAt(worldOf(*m_frame, kGisLine[1]));
    QVERIFY(a && b);
    const int steps = int(QLineF(*a, *b).length());
    QVERIFY(steps > 40);
    int on = 0;
    for (int i = 4; i <= steps - 4; ++i) { // clear of the caps
        const QPointF at = *a + (*b - *a) * (double(i) / steps);
        if (image.rect().contains(at.toPoint()) &&
            colorDistance(image.pixelColor(int(std::floor(at.x())), int(std::floor(at.y()))),
                          kGisLineColor) <= 8)
            ++on;
    }
    // Dash-dot: about 5 of every 9 line widths on.
    QVERIFY2(on > (steps - 8) / 3 && on < steps - 8,
             qPrintable(QStringLiteral("%1 of %2 pixels on").arg(on).arg(steps - 7)));
}

namespace
{

/*! \brief scene_network_sections.inp's storage units (N2). */
constexpr Place kSectionStorage[] = {{"S1", 1160900.0, 7429900.0}, {"S2", 1161000.0, 7429900.0},
                                     {"S3", 1161200.0, 7429900.0}, {"S4", 1161300.0, 7429900.0},
                                     {"S5", 1161400.0, 7429900.0}, {"S6", 1161500.0, 7429900.0}};

} // namespace

void TestSceneNetwork::storageIsACylinderItsSymbolSizes()
{
    // T1 (owner 2026-12-10: "storages bases using the base area ... make them larger than they
    // are supposed to"; "a cylinder that is sizeable and styleable and slightly larger than a
    // node and colored differently"): a storage unit without a footprint is a cylinder from its
    // invert to its rim, the symbol's bodyScale (2, owner 2026-12-14) times the body a junction
    // would have there (R25: the wider of 1.2 m and 1.25 times the widest section that joins it),
    // in the symbol's bodyColor; its surface area no longer sizes it. scene_network_sections.inp's
    // six storage units (50 m2 to 25 pi m2 at their full depth) each join one 0.5 m pipe: 2.4 m
    // across.
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_sections.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    SWMM_Engine engine = layer->engine();
    QVERIFY(engine);
    // The engine's relation is kept (sectionview::storageSurfaceArea), for what reads it.
    const double areas[] = {50.0, 80.0, 50.0, 0.25 * M_PI, 25.0 * M_PI, 2.0 * M_PI};
    for (std::size_t k = 0; k < std::size(kSectionStorage); ++k) {
        const int node = swmm_node_index(engine, kSectionStorage[k].name);
        QVERIFY(node >= 0);
        QVERIFY2(std::abs(openswmmvis::sectionview::storageSurfaceArea(engine, node, 3.0) -
                          areas[k]) < 1e-9,
                 kSectionStorage[k].name);
    }
    QCOMPARE(
        openswmmvis::sectionview::storageSurfaceArea(engine, swmm_node_index(engine, "A"), 3.0),
        0.0);

    const SWMMElementSymbol seeded = layer->storageSymbol();
    QCOMPARE(seeded.bodyScale, 2.0);
    QCOMPARE(seeded.bodyColor.rgba(), seeded.fillColor.rgba());
    QVERIFY(seeded.fillColor.rgba() != layer->junctionSymbol().fillColor.rgba());

    constexpr double kGround = 14.0; // over the rims (13 m): every node has a stem too
    PlateauHeights plateau{float(kGround)};
    HeightField field;
    field.setProvider(&plateau);
    // The body and the stem of a node, by name.
    const auto partsOf = [&](const NetworkSnapshot &network, const char *name, Piece *body,
                             Piece *stem) {
        const int node = swmm_node_index(engine, name);
        int bodies = 0;
        int stems = 0;
        for (const auto &[feature, list] : piecesByFeature(network))
            if (network.features[feature].kind == NetworkFeature::Node &&
                network.features[feature].index == node)
                for (const Piece &piece : list) {
                    if (piece.segment.caps == kBodyCaps) {
                        *body = piece;
                        ++bodies;
                    } else {
                        *stem = piece;
                        ++stems;
                    }
                }
        return bodies == 1 && stems == 1;
    };
    const auto check = [&](double scale, const QColor &color) {
        const auto network = buildNetworkSnapshot(*layer, *m_frame, &field);
        QVERIFY(network->elevated);
        for (const Place &place : kSectionStorage) {
            Piece body;
            Piece stem;
            QVERIFY2(partsOf(*network, place.name, &body, &stem), place.name);
            QVERIFY2(std::abs(double(body.segment.tube) - scale * 1.2) < 1e-4,
                     qPrintable(QStringLiteral("%1: %2 m across, %3 expected")
                                    .arg(QLatin1String(place.name))
                                    .arg(body.segment.tube)
                                    .arg(scale * 1.2)));
            QVERIFY((body.a - worldAt(*m_frame, place, 10.0)).length() <= 2.0 * kFloatBudget);
            QVERIFY((body.b - worldAt(*m_frame, place, 13.0)).length() <= 2.0 * kFloatBudget);
            QCOMPARE(unpack(body.segment.color).rgba(), color.rgba());
            // The stem to the glyph keeps the glyph's fill.
            QCOMPARE(unpack(stem.segment.color).rgba(), seeded.fillColor.rgba());
        }
        // A junction's body is the rule itself (A holds BOX's 2 m span: 2.5 m), in its fill.
        Piece body;
        Piece stem;
        QVERIFY(partsOf(*network, "A", &body, &stem));
        QVERIFY2(std::abs(double(body.segment.tube) - 2.5) < 1e-4,
                 qPrintable(QStringLiteral("A: %1 m across").arg(body.segment.tube)));
        QCOMPARE(unpack(body.segment.color).rgba(), layer->junctionSymbol().fillColor.rgba());
    };
    check(2.0, seeded.fillColor);
    if (QTest::currentTestFailed())
        return;
    // Sized and colored by its symbol.
    SWMMElementSymbol styled = seeded;
    styled.bodyScale = 3.0;
    styled.bodyColor = QColor(10, 200, 30);
    layer->setStorageSymbol(styled);
    check(3.0, styled.bodyColor);
    if (QTest::currentTestFailed())
        return;
    // The junctions' symbol does not size or color a junction's body by these fields.
    SWMMElementSymbol junction = layer->junctionSymbol();
    junction.bodyScale = 4.0;
    junction.bodyColor = QColor(1, 2, 3);
    layer->setJunctionSymbol(junction);
    check(3.0, styled.bodyColor);
}

void TestSceneNetwork::storageBodySurvivesTheProject()
{
    // T1: the storage body's size and color are part of the type's symbol, saved with the
    // layer's style in the project and read back; a project without them takes the defaults.
    QFile source(fixture(QStringLiteral("scene_network.inp")));
    QVERIFY(source.open(QIODevice::ReadOnly));
    const QString path = outputDir() + QStringLiteral("/scene_network_body.inp");
    const QString oswp = outputDir() + QStringLiteral("/scene_network_body.oswp");
    QFile::remove(path);
    QFile::remove(oswp);
    QVERIFY(source.copy(path));
    QString error;
    {
        auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, path, nullptr);
        QList<QString> warnings, errors;
        QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
        SWMMElementSymbol styled = window->modelLayer()->storageSymbol();
        styled.bodyScale = 2.75;
        styled.bodyColor = QColor(11, 22, 33, 200);
        window->modelLayer()->setStorageSymbol(styled);
        QVERIFY2(ProjectSerializer::saveToFile(oswp, window.get(), &error), qPrintable(error));
    }
    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, path, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    QCOMPARE(window->modelLayer()->storageSymbol().bodyScale, 2.0); // the default before
    QVERIFY2(ProjectSerializer::applyFromFile(oswp, window.get(), &error), qPrintable(error));
    const SWMMElementSymbol back = window->modelLayer()->storageSymbol();
    QCOMPARE(back.bodyScale, 2.75);
    QCOMPARE(back.bodyColor.rgba(), QColor(11, 22, 33, 200).rgba());
}

void TestSceneNetwork::storageBodyEditorEditsTheLayer()
{
    // T1: the Storage Units' symbol editor has a "Body (3D)" group, live both ways with the
    // layer; no other kind has it.
    using openswmmvis::ui::ColorButton;
    using openswmmvis::ui::SwmmElementSymbolEditor;
    const SWMMElementSymbol storage = m_layer->storageSymbol();
    const auto restore = qScopeGuard([&] { m_layer->setStorageSymbol(storage); });
    SwmmElementSymbolEditor editor(m_layer->elementSymbolAdapter(QStringLiteral("model.storage")));
    auto *group = editor.findChild<QGroupBox *>(QStringLiteral("bodyGroup"));
    QVERIFY(group);
    QCOMPARE(group->title(), QStringLiteral("Body (3D)"));
    QVERIFY(!group->isHidden());
    auto *scale = editor.findChild<QDoubleSpinBox *>(QStringLiteral("bodyScale"));
    auto *color = editor.findChild<ColorButton *>(QStringLiteral("bodyColor"));
    QVERIFY(scale && color);
    QVERIFY(group->isAncestorOf(scale) && group->isAncestorOf(color));
    QCOMPARE(scale->minimum(), 1.0);
    QVERIFY(!scale->toolTip().isEmpty());
    // The layer's values.
    QCOMPARE(scale->value(), 2.0);
    QCOMPARE(color->color().rgba(), storage.bodyColor.rgba());
    // Edits reach the layer.
    scale->setValue(2.5);
    QCOMPARE(m_layer->storageSymbol().bodyScale, 2.5);
    color->setColor(QColor(4, 5, 6));
    QCOMPARE(m_layer->storageSymbol().bodyColor.rgba(), QColor(4, 5, 6).rgba());
    // The layer's changes reach the editor.
    SWMMElementSymbol changed = m_layer->storageSymbol();
    changed.bodyScale = 4.0;
    changed.bodyColor = QColor(7, 8, 9);
    m_layer->setStorageSymbol(changed);
    QCOMPARE(scale->value(), 4.0);
    QCOMPARE(color->color().rgba(), QColor(7, 8, 9).rgba());
    // No other kind has the group.
    for (const char *id : {"model.junctions", "model.outfalls", "model.dividers", "model.conduits",
                           "model.subcatchments", "model.raingages"}) {
        SwmmElementSymbolEditor other(m_layer->elementSymbolAdapter(QLatin1String(id)));
        auto *none = other.findChild<QGroupBox *>(QStringLiteral("bodyGroup"));
        QVERIFY2(!none || none->isHidden(), id);
    }
}

namespace
{

/*! \brief T3b: scene_network_storage_footprint.inp's S1 (invert 10 m, depth 3 m) and its L. */
constexpr Place kFootprintS1 = {"S1", 1160900.0, 7429900.0};
constexpr Place kFootprintMiddle = {"middle", 1160810.0, 7429810.0}; ///< The L's bounds' middle.
constexpr Place kFootprintArm = {"arm", 1160750.0, 7429750.0};       ///< In the L's lower arm.
constexpr Place kFootprintNotch = {"notch", 1160860.0, 7429750.0};   ///< In the notch: outside.
constexpr double kFootprintArea = 36400.0;                           ///< Canvas units squared.

/*! \brief A prism triangle of a network snapshot, its corners in world coordinates. */
struct PrismTriangle {
    std::array<Vec3d, 3> corner;
    std::array<NetworkPrismVertex, 3> vertex;
    quint32 feature = 0;
};

std::vector<PrismTriangle> prismTrianglesOf(const NetworkSnapshot &network)
{
    std::vector<PrismTriangle> out;
    for (const NetworkChunk &chunk : network.chunks)
        for (std::size_t t = 0; t < chunk.prismFeatures.size() && 3 * t + 2 < chunk.prisms.size();
             ++t) {
            PrismTriangle triangle;
            triangle.feature = chunk.prismFeatures[t];
            for (std::size_t k = 0; k < 3; ++k) {
                triangle.vertex[k] = chunk.prisms[3 * t + k];
                triangle.corner[k] = toWorld(chunk.anchor, triangle.vertex[k].position);
            }
            out.push_back(triangle);
        }
    return out;
}

/*! \brief The network feature of \p network's node \p index, or none. */
std::optional<quint32> nodeFeature(const NetworkSnapshot &network, int index)
{
    for (std::size_t f = 0; f < network.features.size(); ++f)
        if (network.features[f].kind == NetworkFeature::Node && network.features[f].index == index)
            return quint32(f);
    return std::nullopt;
}

} // namespace

void TestSceneNetwork::storageFootprintIsAPrismOnIt()
{
    // T3b (owner 2026-12-14: the footprint "from invert to rim"; the prism in the network's
    // solid layer): a storage unit with a footprint is a prism on it in 3D, in place of its T1
    // cylinder: the cap, triangulated as the 2D fill, at its rim; the walls, two triangles per
    // edge, down to its invert; in the symbol's body color, the selection pen's when selected.
    // Its stem from the ground to the rim stays. S2 to S6 have no footprint and keep their
    // cylinders. Under On surface no node has a body, so no prism either.
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_storage_footprint.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    SWMM_Engine engine = layer->engine();
    QVERIFY(engine);
    const int s1 = swmm_node_index(engine, "S1");
    QVERIFY(s1 >= 0);
    QCOMPARE(layer->storageFootprint(s1).size(), 6); // the six corners, as the file lists them
    PlateauHeights plateau{14.0f};                   // over the rims (13 m): S1 has a stem
    HeightField field;
    field.setProvider(&plateau);
    const SWMMElementSymbol seeded = layer->storageSymbol();
    QVERIFY(seeded.bodyColor.isValid());

    // Empty when the snapshot draws S1 as its prism in \p bodyColor; else what is wrong.
    const auto check = [&](const QColor &bodyColor) -> QString {
        const auto network = buildNetworkSnapshot(*layer, *m_frame, &field);
        if (!network->elevated)
            return QStringLiteral("not elevated");
        const std::optional<quint32> s1Feature = nodeFeature(*network, s1);
        if (!s1Feature)
            return QStringLiteral("S1 is not drawn");
        const auto pieces = piecesByFeature(*network);
        int bodies = 0;
        std::optional<NetworkSegment> stem;
        if (const auto found = pieces.find(*s1Feature); found != pieces.end())
            for (const Piece &piece : found->second) {
                if (piece.segment.caps == kBodyCaps)
                    ++bodies;
                else
                    stem = piece.segment;
            }
        if (bodies != 0 || !stem)
            return QStringLiteral("S1: %1 cylinders, %2 stem").arg(bodies).arg(stem ? 1 : 0);
        const std::vector<PrismTriangle> triangles = prismTrianglesOf(*network);
        if (triangles.empty())
            return QStringLiteral("no prism");
        double capArea = 0.0;
        int walls = 0;
        for (const PrismTriangle &triangle : triangles) {
            if (triangle.feature != *s1Feature)
                return QStringLiteral("a prism triangle names feature %1").arg(triangle.feature);
            std::array<QPointF, 3> canvas;
            int atRim = 0;
            int atInvert = 0;
            for (std::size_t k = 0; k < 3; ++k) {
                double x = 0.0;
                double y = 0.0;
                double height = 0.0;
                m_frame->worldToCanvas(triangle.corner[k], x, y, height);
                canvas[k] = QPointF(x, y);
                atRim += std::abs(height - 13.0) < 0.01 ? 1 : 0;
                atInvert += std::abs(height - 10.0) < 0.01 ? 1 : 0;
                if (unpack(triangle.vertex[k].color).rgba() != bodyColor.rgba())
                    return QStringLiteral("color %1, %2 expected")
                        .arg(unpack(triangle.vertex[k].color).name(QColor::HexArgb),
                             bodyColor.name(QColor::HexArgb));
                if (triangle.vertex[k].selectedColor != stem->selectedColor)
                    return QStringLiteral("selected color %1, the stem's %2")
                        .arg(triangle.vertex[k].selectedColor)
                        .arg(stem->selectedColor);
            }
            if (atRim + atInvert != 3 || atRim == 0)
                return QStringLiteral("a triangle with %1 corners at the rim, %2 at the invert")
                    .arg(atRim)
                    .arg(atInvert);
            if (atRim == 3) {
                const QPointF u = canvas[1] - canvas[0];
                const QPointF v = canvas[2] - canvas[0];
                capArea += 0.5 * std::abs(u.x() * v.y() - u.y() * v.x());
            } else {
                ++walls;
            }
        }
        if (std::abs(capArea - kFootprintArea) > 1.0)
            return QStringLiteral("the cap covers %1, the footprint %2")
                .arg(capArea)
                .arg(kFootprintArea);
        if (walls != 12)
            return QStringLiteral("%1 wall triangles, 12 expected (six edges)").arg(walls);
        // R32: a chunk's bounds hold its prism, so the view never leaves out a prism it sees.
        for (const NetworkChunk &chunk : network->chunks) {
            const NetworkChunkBounds bounds = networkChunkBounds(chunk);
            for (const NetworkPrismVertex &vertex : chunk.prisms)
                if ((toWorld(chunk.anchor, vertex.position) - bounds.center).length() >
                    bounds.radius + 1e-3)
                    return QStringLiteral("a prism corner outside its chunk's bounds");
        }
        for (const Place &place : kSectionStorage) {
            if (QLatin1String(place.name) == QLatin1String("S1"))
                continue;
            const std::optional<quint32> feature =
                nodeFeature(*network, swmm_node_index(engine, place.name));
            const auto found = feature ? pieces.find(*feature) : pieces.end();
            const bool cylinder =
                found != pieces.end() &&
                std::any_of(found->second.cbegin(), found->second.cend(), [](const Piece &p) {
                    return p.segment.caps == kBodyCaps && std::abs(p.segment.tube - 2.4f) < 1e-4f;
                });
            if (!cylinder)
                return QStringLiteral("%1 has no 2.4 m cylinder").arg(QLatin1String(place.name));
        }
        return {};
    };
    QString problem = check(seeded.bodyColor);
    QVERIFY2(problem.isEmpty(), qPrintable(problem));
    SWMMElementSymbol styled = seeded;
    styled.bodyColor = QColor(10, 200, 30);
    layer->setStorageSymbol(styled);
    problem = check(styled.bodyColor);
    QVERIFY2(problem.isEmpty(), qPrintable(problem));

    const auto flat = buildNetworkSnapshot(*layer, *m_frame, &field, NetworkPlacement::OnSurface);
    QVERIFY(!flat->elevated);
    QVERIFY(prismTrianglesOf(*flat).empty());
}

void TestSceneNetwork::storagePrismIsPickedOnItsFootprint()
{
    // T3b: the prism is picked where it is drawn (pickNetwork, which Select and Identify use in
    // 3D): a pixel over the L's arm, 120 m from S1's glyph, picks S1 on the cap; a pixel over the
    // notch, inside the footprint's bounds but outside it, does not. Over a 5 m plateau the
    // prism (10 m to 13 m) stands whole above the ground.
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_storage_footprint.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    const int s1 = swmm_node_index(layer->engine(), "S1");
    QVERIFY(s1 >= 0);
    PlateauHeights plateau{5.0f};
    HeightField field;
    field.setProvider(&plateau);
    const auto network = buildNetworkSnapshot(*layer, *m_frame, &field);
    QVERIFY(network->elevated);

    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldAt(*m_frame, kFootprintMiddle, 13.0), 300.0, 0.0, 0.0);
    const CameraView view = camera.view();
    const Vec3d arm = worldAt(*m_frame, kFootprintArm, 13.0);
    const std::optional<QPointF> armPixel = view.pixelAt(arm);
    const std::optional<QPointF> notchPixel =
        view.pixelAt(worldAt(*m_frame, kFootprintNotch, 13.0));
    const std::optional<QPointF> glyphPixel = view.pixelAt(worldAt(*m_frame, kFootprintS1, 13.0));
    QVERIFY(armPixel && notchPixel && glyphPixel);
    QVERIFY(QRectF(0, 0, 400, 300).contains(*armPixel));
    QVERIFY(QRectF(0, 0, 400, 300).contains(*notchPixel));
    QVERIFY2(QLineF(*armPixel, *glyphPixel).length() > 60.0, "the arm is by S1's glyph");

    const std::optional<NetworkPick> pick =
        pickNetwork(*network, view, *armPixel, *m_frame, &field);
    QVERIFY2(pick, "nothing picked over the prism's arm");
    QCOMPARE(network->features[pick->feature].kind, NetworkFeature::Node);
    QCOMPARE(network->features[pick->feature].index, s1);
    QVERIFY2((pick->world - arm).length() < 0.05,
             qPrintable(QStringLiteral("%1 m from the cap").arg((pick->world - arm).length())));
    QVERIFY(!pick->hidden);

    const std::optional<NetworkPick> notch =
        pickNetwork(*network, view, *notchPixel, *m_frame, &field);
    QVERIFY2(!notch || network->features[notch->feature].kind != NetworkFeature::Node ||
                 network->features[notch->feature].index != s1,
             "the notch picks S1");
}

void TestSceneNetwork::storagePrismIsDrawnAmongTheSolids()
{
    // T3b (owner 2026-12-14, "Network layer"): the prism is drawn in the network's solid layer,
    // so it shows as the cylinder did: whole over the ground; at 1 - the ground's opacity where
    // the ground hides it (0.6 at the default 0.4); in the selection pen's color when S1 is
    // selected; in a result color (P4.6a) when the step gives S1 one. Close over the arm, with
    // S1's glyph 120 m off the screen, the prism's chunk is still drawn (R32: its bounds hold the
    // prism). The notch shows the ground. Plan view, shading off: the cap's own color.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_storage_footprint.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);

    struct Case {
        float ground;
        double alpha;
        bool selected;
        QColor result; ///< The step's color for S1; invalid: none.
        double range;  ///< Meters from the camera's target.
        bool close;    ///< The target is the arm, not the L's middle; no notch in view.
        const char *name;
    };
    const Case cases[] = {
        {5.0f, 1.0, false, QColor(), 300.0, false, "storage_prism_above"},
        {14.0f, 0.6, false, QColor(), 300.0, false, "storage_prism_ghost"},
        {5.0f, 1.0, true, QColor(), 300.0, false, "storage_prism_selected"},
        {5.0f, 1.0, false, QColor(240, 120, 20), 300.0, false, "storage_prism_result"},
        {5.0f, 1.0, false, QColor(), 60.0, true, "storage_prism_close"}};
    for (const Case &c : cases) {
        PlateauHeights plateau(c.ground);
        HeightField field;
        field.setProvider(&plateau);
        const auto network = buildNetworkSnapshot(*layer, *m_frame, &field);
        QVERIFY(network->elevated);
        const std::vector<PrismTriangle> triangles = prismTrianglesOf(*network);
        QVERIFY2(!triangles.empty(), c.name);
        std::shared_ptr<const SelectionSnapshot> selection;
        if (c.selected) {
            layer->setSelectedElementNames({QStringLiteral("S1")});
            selection = buildSelectionSnapshot(*layer, *network);
            layer->setSelectedElementNames({});
        }
        std::shared_ptr<ResultColorsSnapshot> results;
        if (c.result.isValid()) {
            results = std::make_shared<ResultColorsSnapshot>();
            results->networkRevision = network->revision;
            results->revision = 1;
            results->colors.assign(network->features.size(), 0u);
            results->colors[triangles.front().feature] = pack(c.result);
        }

        SceneCameraModel camera;
        camera.setFrame(m_frame.get());
        camera.setViewportSize({400, 300});
        camera.setMode(Mode::Plan);
        camera.lookAt(worldAt(*m_frame, c.close ? kFootprintArm : kFootprintMiddle, c.ground),
                      c.range, 0.0, 0.0);
        GlobeRenderer::FrameInput input = inputFor(camera); // ground opacity 0.4
        input.shadingStrength = 0.0;
        const std::optional<QPointF> armAt = camera.pixelAt(worldAt(*m_frame, kFootprintArm, 13.0));
        const std::optional<QPointF> notchAt =
            camera.pixelAt(worldAt(*m_frame, kFootprintNotch, 13.0));
        QVERIFY(armAt && notchAt);
        if (c.close) {
            const std::optional<QPointF> glyph =
                camera.pixelAt(worldAt(*m_frame, kFootprintS1, 13.0));
            QVERIFY2(!glyph || !QRectF(0, 0, 400, 300).contains(*glyph), "S1 is in view");
        }
        const QPoint arm(int(std::floor(armAt->x())), int(std::floor(armAt->y())));
        const QPoint notch(int(std::floor(notchAt->x())), int(std::floor(notchAt->y())));

        GlobeRenderer plain;
        plain.setHeightProvider(&plateau);
        const QImage without = drawOffscreen(*device.rhi, plain, input);
        QVERIFY(!without.isNull());
        without.save(outputDir() + QStringLiteral("/%1_without.png").arg(QLatin1String(c.name)));
        GlobeRenderer renderer;
        renderer.setHeightProvider(&plateau);
        auto ownedPass = std::make_unique<NetworkPass>();
        NetworkPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setNetwork(network);
        pass->setSelection(selection);
        pass->setResultColors(results);
        const QImage with = drawOffscreen(*device.rhi, renderer, input);
        QVERIFY(!with.isNull());
        with.save(outputDir() + QStringLiteral("/%1.png").arg(QLatin1String(c.name)));
        QVERIFY2(pass->stats().prismTriangles == int(triangles.size()),
                 qPrintable(QStringLiteral("%1: %2 prism triangles drawn, %3 built")
                                .arg(QLatin1String(c.name))
                                .arg(pass->stats().prismTriangles)
                                .arg(triangles.size())));

        const NetworkPrismVertex &vertex = triangles.front().vertex[0];
        QColor seen = c.result.isValid() ? c.result
                                         : unpack(c.selected ? vertex.selectedColor : vertex.color);
        seen.setAlphaF(float(seen.alphaF() * c.alpha));
        const QColor background = without.pixelColor(arm);
        QVERIFY2(colorDistance(background, seen) > 40, "the prism's color matches the ground");
        QVERIFY2(colorDistance(with.pixelColor(arm), over(seen, background)) <= 8,
                 qPrintable(QStringLiteral("%1: %2 over the arm, expected %3 over %4")
                                .arg(QLatin1String(c.name), with.pixelColor(arm).name(),
                                     seen.name(QColor::HexArgb), background.name())));
        if (c.close)
            continue;
        QVERIFY2(colorDistance(with.pixelColor(notch), without.pixelColor(notch)) <= 2,
                 qPrintable(QStringLiteral("%1: %2 over the notch, the ground is %3")
                                .arg(QLatin1String(c.name), with.pixelColor(notch).name(),
                                     without.pixelColor(notch).name())));
    }
}

namespace
{

/*! \brief The pieces of \p network's link \p index, or null. */
const std::vector<Piece> *linkPieces(const NetworkSnapshot &network,
                                     const std::map<quint32, std::vector<Piece>> &pieces, int index)
{
    for (const auto &[feature, list] : pieces)
        if (network.features[feature].kind == NetworkFeature::Link &&
            network.features[feature].index == index)
            return &list;
    return nullptr;
}

} // namespace

void TestSceneNetwork::sectionsFollowTheEngineShapes()
{
    // N1 (finish for merge, item 9): a link's tube pieces carry its section in
    // NetworkSegment::section: a closed rectangle is a box as wide as its span,
    // an open channel a trough (TRAPEZOIDAL 1 1 1 1: 3 m at its top, 1 m at its floor), another
    // closed shape an elliptic tube (HORIZ_ELLIPSE 1 1.5: 1.5 m wide), a round pipe a tube; the
    // height stays the full depth (R24). A box bent at a vertex runs on past it to the mitre, half
    // its width times the tangent of half the turn: 0.577 m at BENT's 60 degrees, 1 m at LONG's 90
    // (where only the piece at the vertex of its split first leg runs on), and nowhere else. R32's
    // culling holds a section: a chunk's widest tube spans a section with its run-ons.
    using openswmmvis::sectionview::SectionSolid;
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_sections.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    PlateauHeights plateau{14.0f};
    HeightField field;
    field.setProvider(&plateau);
    const auto network = buildNetworkSnapshot(*layer, *m_frame, &field);
    QVERIFY(network->elevated);
    const auto pieces = piecesByFeature(*network);
    struct Section {
        const char *link;
        SectionSolid solid;
        double depth;
        double top;
        double bottom;
        double runOn; // at its vertex, if it has one
    };
    const Section sections[] = {
        {"BOX", SectionSolid::Box, 1.0, 2.0, 2.0, 0.0},
        {"TRAP", SectionSolid::Trough, 1.0, 3.0, 1.0, 0.0},
        {"BENT", SectionSolid::Box, 1.0, 2.0, 2.0, std::tan(qDegreesToRadians(30.0))},
        {"LONG", SectionSolid::Box, 1.0, 2.0, 2.0, 1.0},
        {"ELL", SectionSolid::Elliptic, 1.0, 1.5, 0.0, 0.0},
        {"L1", SectionSolid::Round, 0.5, 0.0, 0.0, 0.0}};
    for (const Section &section : sections) {
        const bool bent = section.runOn > 0.0;
        const std::vector<Piece> *list =
            linkPieces(*network, pieces, swmm_link_index(layer->engine(), section.link));
        QVERIFY2(list && !list->empty(), section.link);
        int runOnA = 0;
        int runOnB = 0;
        for (const Piece &piece : *list) {
            const NetworkSegment &s = piece.segment;
            const QString what = QStringLiteral("%1: tube %2, section %3 %4 %5, run-on %6 %7")
                                     .arg(QLatin1String(section.link))
                                     .arg(s.tube)
                                     .arg(s.section[0])
                                     .arg(s.section[1])
                                     .arg(s.section[2])
                                     .arg(s.runOn[0])
                                     .arg(s.runOn[1]);
            QVERIFY2(std::abs(s.tube - section.depth) < 1e-5, qPrintable(what));
            QVERIFY2(s.section[0] == float(int(section.solid)), qPrintable(what));
            QVERIFY2(std::abs(s.section[1] - section.top) < 1e-5, qPrintable(what));
            QVERIFY2(std::abs(s.section[2] - section.bottom) < 1e-5, qPrintable(what));
            for (const float runOn : s.runOn)
                QVERIFY2(runOn == 0.0f || (bent && std::abs(runOn - section.runOn) < 1e-4),
                         qPrintable(what));
            runOnA += s.runOn[0] > 0.0f ? 1 : 0;
            runOnB += s.runOn[1] > 0.0f ? 1 : 0;
        }
        QVERIFY2(qstrcmp(section.link, "LONG") != 0 || list->size() == 3, "LONG's first leg is "
                                                                          "not split");
        QCOMPARE(runOnA, bent ? 1 : 0);
        QCOMPARE(runOnB, bent ? 1 : 0);
    }
    NetworkChunk lone;
    NetworkSegment box;
    box.tube = 1.0f;
    box.section[0] = float(int(SectionSolid::Box));
    box.section[1] = 2.0f;
    box.runOn[1] = 0.5f;
    lone.segments.push_back(box);
    QCOMPARE(networkChunkBounds(lone).tube, 3.0);
}

void TestSceneNetwork::picksAcrossTheWholeSection()
{
    // N1: a box is picked across its whole span, not only its depth's: seen from straight above,
    // a pixel beside BOX's axis, between half its depth's reach and half its span's, picks BOX;
    // one past its span's reach does not.
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_sections.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    PlateauHeights plateau{14.0f};
    HeightField field;
    field.setProvider(&plateau);
    const auto network = buildNetworkSnapshot(*layer, *m_frame, &field);
    QVERIFY(network->elevated);
    // BOX's middle: inverts 10 and 9.5, its axis half its 1 m depth over them.
    const Place middle = {"BOX", 1161100.0, 7430000.0};
    const Vec3d axis = worldAt(*m_frame, middle, 10.25);
    const Vec3d north =
        (worldAt(*m_frame, {"N", middle.x, middle.y + 1.0}, 10.25) - axis).normalized();
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Perspective);
    camera.lookAt(axis, 20.0, 0.0, 0.0);
    const CameraView view = camera.view();
    const double slack =
        kPickSlackPixels / view.pixelsPerUnitAt((axis - view.eye).dot(view.forward));
    const double depthReach = 0.5 * 1.0 + slack;
    const double spanReach = 0.5 * 2.0 + slack;
    const int box = swmm_link_index(layer->engine(), "BOX");
    const auto pickAt = [&](double across) -> std::optional<NetworkPick> {
        const std::optional<QPointF> pixel = view.pixelAt(axis + north * across);
        if (!pixel)
            return std::nullopt;
        return pickNetwork(*network, view, *pixel, *m_frame, &field);
    };
    const std::optional<NetworkPick> inside = pickAt(0.5 * (depthReach + spanReach));
    QVERIFY2(inside, "nothing picked inside BOX's span");
    QCOMPARE(network->features[inside->feature].kind, NetworkFeature::Link);
    QCOMPARE(network->features[inside->feature].index, box);
    const std::optional<NetworkPick> outside = pickAt(spanReach + 0.25);
    QVERIFY2(!outside || network->features[outside->feature].index != box,
             "BOX picked past its span");
}

namespace
{

/*! \brief The sections fixture's places (N1): BOX's, TRAP's and ELL's middles, BENT's vertex. */
constexpr Place kBoxMiddle = {"BOX", 1161100.0, 7430000.0};
constexpr Place kTrapMiddle = {"TRAP", 1161300.0, 7430000.0};
constexpr Place kEllMiddle = {"ELL", 1161250.0, 7430286.6};
constexpr Place kBentVertex = {"BENT", 1161100.0, 7430200.0};

/*! \brief \p place at \p height, moved \p east and \p north meters. */
Vec3d offsetWorld(const GeoFrame &frame, const Place &place, double height, double east,
                  double north)
{
    const Vec3d at = worldAt(frame, place, height);
    const Vec3d e = (worldAt(frame, {"e", place.x + 1.0, place.y}, height) - at).normalized();
    const Vec3d n = (worldAt(frame, {"n", place.x, place.y + 1.0}, height) - at).normalized();
    return at + e * east + n * north;
}

/*! \brief \p world's pixel in \p image, if it shows. */
std::optional<QPoint> pixelOf(const QImage &image, const SceneCameraModel &camera,
                              const Vec3d &world)
{
    const std::optional<QPointF> pixel = camera.pixelAt(world);
    if (!pixel)
        return std::nullopt;
    const QPoint p(int(std::floor(pixel->x())), int(std::floor(pixel->y())));
    if (!image.rect().contains(p))
        return std::nullopt;
    return p;
}

/*! \brief Whether \p image differs from \p without (the ground alone) at \p world's pixel. */
bool coveredAt(const QImage &image, const QImage &without, const SceneCameraModel &camera,
               const Vec3d &world)
{
    const std::optional<QPoint> p = pixelOf(image, camera, world);
    return p && colorDistance(image.pixelColor(*p), without.pixelColor(*p)) > 30;
}

/*!
 * \brief The ends of what \p image covers on the line north through \p place at \p height,
 *        meters from it (south negative), within \p reach.
 */
std::pair<double, double> coveredAcross(const QImage &image, const QImage &without,
                                        const SceneCameraModel &camera, const GeoFrame &frame,
                                        const Place &place, double height, double reach)
{
    double lo = std::numeric_limits<double>::infinity();
    double hi = -lo;
    for (double s = -reach; s <= reach + 1e-9; s += 0.01)
        if (coveredAt(image, without, camera, offsetWorld(frame, place, height, 0.0, s))) {
            lo = std::min(lo, s);
            hi = std::max(hi, s);
        }
    return {lo, hi};
}

/*!
 * \brief How far the run of pixels \p image covers (against \p without) reaches up and down the
 *        column through \p world's pixel from it; none when that pixel is not covered.
 */
std::optional<std::pair<int, int>> coveredColumn(const QImage &image, const QImage &without,
                                                 const SceneCameraModel &camera, const Vec3d &world)
{
    const std::optional<QPoint> p = pixelOf(image, camera, world);
    if (!p)
        return std::nullopt;
    const auto covered = [&](int y) {
        return y >= 0 && y < image.height() &&
               colorDistance(image.pixelColor(p->x(), y), without.pixelColor(p->x(), y)) > 30;
    };
    if (!covered(p->y()))
        return std::nullopt;
    int top = p->y();
    int bottom = p->y();
    while (covered(top - 1))
        --top;
    while (covered(bottom + 1))
        ++bottom;
    return std::pair(p->y() - top, bottom - p->y());
}

/*! \brief A section seen across at 45 degrees (N1): how far it should reach over and under its
 *         axis on the screen, meters. */
struct Across {
    Place place;
    double axis; // the axis's height at the place
    double over;
    double under;
    const char *name;
};

/*!
 * \brief Draws \p layer seen across \p c's place at 45 degrees (orthographic, looking north) and
 *        reads how far the section reaches over and under its axis; empty when as \p c says
 *        (within 3 px, the contrast casing more), else what was read.
 */
QString acrossAt45(QRhi &rhi, SWMMModelLayer &layer, const GeoFrame &frame, const Across &c)
{
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Ortho);
    camera.lookAt(worldAt(frame, c.place, c.axis), 12.0, 0.0, 45.0);
    const double ppu = camera.view().pixelsPerUnitAt(1.0);
    const QImage image = drawFidelity(rhi, layer, frame, camera, 0.0f, 1.0, true);
    const QImage without = drawFidelity(rhi, layer, frame, camera, 0.0f, 1.0, false);
    if (image.isNull() || without.isNull())
        return QStringLiteral("%1: not drawn").arg(QLatin1String(c.name));
    image.save(outputDir() + QStringLiteral("/section_%1_45.png").arg(QLatin1String(c.name)));
    const auto run = coveredColumn(image, without, camera, worldAt(frame, c.place, c.axis));
    if (!run)
        return QStringLiteral("%1 at 45 degrees: its axis is not covered")
            .arg(QLatin1String(c.name));
    const auto near = [&](int got, double meters) {
        return got >= meters * ppu - 3.0 &&
               got <= meters * ppu + NetworkPass::kContrastCasingWidth + 3.0;
    };
    if (near(run->first, c.over) && near(run->second, c.under))
        return {};
    return QStringLiteral("%1 at 45 degrees: %2 px over its axis, %3 under; %4 and %5 expected")
        .arg(QLatin1String(c.name))
        .arg(run->first)
        .arg(run->second)
        .arg(c.over * ppu)
        .arg(c.under * ppu);
}

/*! \brief The sections fixture, its arrows off. */
std::unique_ptr<SWMMVisProjectWindow> openSections(OpenSWMMVisWorkspace *ws, QString &error)
{
    auto window = std::make_unique<SWMMVisProjectWindow>(
        ws, fixture(QStringLiteral("scene_network_sections.inp")), nullptr);
    QList<QString> warnings, errors;
    if (!window->loadModel(warnings, errors) || !window->modelLayer()) {
        error = errors.join(QLatin1Char('\n'));
        return nullptr;
    }
    SWMMElementSymbol conduit = window->modelLayer()->conduitSymbol();
    conduit.showArrows = false;
    window->modelLayer()->setConduitSymbol(conduit);
    return window;
}

/*! \brief A plan view 12 m over \p place at \p height. */
void lookDownAt(SceneCameraModel &camera, const GeoFrame &frame, const Place &place, double height)
{
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldAt(frame, place, height), 12.0, 0.0, 0.0);
}

} // namespace

void TestSceneNetwork::boxesAreAsWideAsTheirSpan()
{
    // N1: seen from straight above, BOX (RECT_CLOSED 1 x 2) covers its 2 m span (and its contrast
    // casing) and its flat top is evenly lit; ELL (HORIZ_ELLIPSE 1 x 1.5) covers its 1.5 m. A
    // round section would cover its 1 m depth and be lit unevenly across. Seen across at 45
    // degrees (orthographic, looking north), each spans its section's projection over and under
    // its axis: the box (1 + 0.5) x 0.707 = 1.061 m each way, the ellipse 0.707 x |(0.75, 0.5)|
    // = 0.637 m (a round 1 m tube: 0.5 m).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    QString error;
    const auto window = openSections(m_ws, error);
    QVERIFY2(window, qPrintable(error));
    struct Case {
        Place place;
        double axis; // the axis's height at the place: the middle invert plus half the depth
        double width;
        const char *name;
    };
    const Case cases[] = {{kBoxMiddle, 9.75 + 0.5, 2.0, "box"},
                          {kEllMiddle, 8.5 + 0.5, 1.5, "ellipse"}};
    for (const Case &c : cases) {
        SceneCameraModel camera;
        lookDownAt(camera, *m_frame, c.place, c.axis);
        const double ppu = camera.view().pixelsPerUnitAt(1.0);
        QVERIFY2(ppu > 10.0, qPrintable(QString::number(ppu)));
        const QImage image =
            drawFidelity(*device.rhi, *window->modelLayer(), *m_frame, camera, 0.0f, 1.0, true);
        const QImage without =
            drawFidelity(*device.rhi, *window->modelLayer(), *m_frame, camera, 0.0f, 1.0, false);
        QVERIFY(!image.isNull() && !without.isNull());
        image.save(outputDir() + QStringLiteral("/section_%1.png").arg(QLatin1String(c.name)));
        const auto [lo, hi] =
            coveredAcross(image, without, camera, *m_frame, c.place, c.axis, 0.5 * c.width + 1.0);
        const double under = 2.5 / ppu;
        const double over = (NetworkPass::kContrastCasingWidth + 2.5) / ppu;
        const QString what = QStringLiteral("%1: covered %2 to %3 m, half its %4 m width expected")
                                 .arg(QLatin1String(c.name))
                                 .arg(lo)
                                 .arg(hi)
                                 .arg(c.width);
        QVERIFY2(hi >= 0.5 * c.width - under && hi <= 0.5 * c.width + over, qPrintable(what));
        QVERIFY2(-lo >= 0.5 * c.width - under && -lo <= 0.5 * c.width + over, qPrintable(what));
        if (qstrcmp(c.name, "box") != 0)
            continue;
        std::vector<int> top;
        for (const double s : {-0.7, -0.35, 0.0, 0.35, 0.7}) {
            const std::optional<QPoint> p =
                pixelOf(image, camera, offsetWorld(*m_frame, c.place, c.axis, 0.0, s));
            QVERIFY(p);
            top.push_back(lightness(image.pixelColor(*p)));
        }
        const auto [least, most] = std::minmax_element(top.cbegin(), top.cend());
        QVERIFY2(*most - *least <= 10,
                 qPrintable(QStringLiteral("box: its top is lit %1 to %2").arg(*least).arg(*most)));
    }
    const Across across[] = {{kBoxMiddle, 9.75 + 0.5, 1.0607, 1.0607, "box"},
                             {kEllMiddle, 8.5 + 0.5, 0.6374, 0.6374, "ellipse"}};
    for (const Across &c : across) {
        const QString what = acrossAt45(*device.rhi, *window->modelLayer(), *m_frame, c);
        QVERIFY2(what.isEmpty(), qPrintable(what));
    }
}

void TestSceneNetwork::troughsAreOpenAtTheTop()
{
    // N1: seen from straight above, TRAP (TRAPEZOIDAL 1 1 1 1: 3 m at its top, 1 m at its floor)
    // covers its 3 m top and is open: inside it the floor (facing up) and the walls' inner faces
    // (leaning 45 degrees, the sun in the north-west) are lit apart. A closed top, or upright
    // walls (a floor as wide as the top), would be lit evenly across. Seen across at 45 degrees
    // (looking north) it reaches up to its far wall's top, (1.5 + 0.5) x 0.707 = 1.414 m over its
    // axis, and down to its near wall's, (1.5 - 0.5) x 0.707 = 0.707 m under it; a closed
    // elliptic tube as wide would reach 0.707 x |(1.5, 0.5)| = 1.118 m each way.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    QString error;
    const auto window = openSections(m_ws, error);
    QVERIFY2(window, qPrintable(error));
    constexpr double kAxis = 9.25 + 0.5;
    SceneCameraModel camera;
    lookDownAt(camera, *m_frame, kTrapMiddle, kAxis);
    const double ppu = camera.view().pixelsPerUnitAt(1.0);
    const QImage image =
        drawFidelity(*device.rhi, *window->modelLayer(), *m_frame, camera, 0.0f, 1.0, true);
    const QImage without =
        drawFidelity(*device.rhi, *window->modelLayer(), *m_frame, camera, 0.0f, 1.0, false);
    QVERIFY(!image.isNull() && !without.isNull());
    image.save(outputDir() + QStringLiteral("/section_trough.png"));
    const auto [lo, hi] = coveredAcross(image, without, camera, *m_frame, kTrapMiddle, kAxis, 2.5);
    const double over = (NetworkPass::kContrastCasingWidth + 2.5) / ppu;
    QVERIFY2(hi >= 1.5 - 2.5 / ppu && hi <= 1.5 + over && -lo >= 1.5 - 2.5 / ppu &&
                 -lo <= 1.5 + over,
             qPrintable(QStringLiteral("trough: covered %1 to %2 m").arg(lo).arg(hi)));
    int lit[3] = {0, 0, 0}; // the south wall, the floor, the north wall
    const double at[3] = {-1.0, 0.0, 1.0};
    for (int k = 0; k < 3; ++k) {
        const std::optional<QPoint> p =
            pixelOf(image, camera, offsetWorld(*m_frame, kTrapMiddle, kAxis, 0.0, at[k]));
        QVERIFY(p);
        lit[k] = lightness(image.pixelColor(*p));
    }
    QVERIFY2(std::max(std::abs(lit[0] - lit[1]), std::abs(lit[2] - lit[1])) > 15,
             qPrintable(QStringLiteral("trough: south wall %1, floor %2, north wall %3")
                            .arg(lit[0])
                            .arg(lit[1])
                            .arg(lit[2])));
    const QString across = acrossAt45(*device.rhi, *window->modelLayer(), *m_frame,
                                      {kTrapMiddle, kAxis, 1.4142, 0.7071, "trough"});
    QVERIFY2(across.isEmpty(), qPrintable(across));
}

void TestSceneNetwork::bentBoxesMeetAtAMitre()
{
    // N1: BENT (a 2 m box) turns 60 degrees left at its vertex. Seen from straight above, the
    // outer (south) corner of the turn is filled to the mitre, half the width times tan(30
    // degrees) past the vertex (0.577 m), and stops there: no gap, no spur.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    QString error;
    const auto window = openSections(m_ws, error);
    QVERIFY2(window, qPrintable(error));
    constexpr double kAxis = 9.25 + 0.5; // halfway from D (9.5) to E (9)
    const double runOn = std::tan(qDegreesToRadians(30.0));
    SceneCameraModel camera;
    lookDownAt(camera, *m_frame, kBentVertex, kAxis);
    const QImage image =
        drawFidelity(*device.rhi, *window->modelLayer(), *m_frame, camera, 0.0f, 1.0, true);
    const QImage without =
        drawFidelity(*device.rhi, *window->modelLayer(), *m_frame, camera, 0.0f, 1.0, false);
    QVERIFY(!image.isNull() && !without.isNull());
    image.save(outputDir() + QStringLiteral("/section_mitre.png"));
    // Inside the mitre: only the first piece's run-on reaches it. Past it: neither piece.
    QVERIFY2(coveredAt(image, without, camera,
                       offsetWorld(*m_frame, kBentVertex, kAxis, 0.5 * runOn, -0.9)),
             "a gap at the outer corner of the turn");
    QVERIFY2(!coveredAt(image, without, camera,
                        offsetWorld(*m_frame, kBentVertex, kAxis, 1.6 * runOn, -0.9)),
             "a spur past the mitre");
}

QTEST_MAIN(TestSceneNetwork)
#include "test_scene_network.moc"
