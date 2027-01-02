/**
 * @file      test_scene_catchments.cpp
 * @brief     3D globe viewer (owner 2026-12-10, stream W): the subcatchments draped on the ground
 *            as a per-pixel decal, fill and outline from one geometry.
 * @details   workplans/3D_SCALABILITY_DISPLAY_STORAGE_2026-12-10.md, stream W, on
 *            tests/gui/data/scene_network.inp (S1: a 150 x 150 canvas-unit square):
 *            W1. the decal geometry: S1 is one cell of two triangles whose four ring edges are the
 *                cell's edges and whose shared diagonal is masked (the slab tessellator's horizontal
 *                cuts are rims too); its corners stand on the ground (the plateau's height); nothing
 *                while the layer or the kind is hidden, or the kind is extruded (EX5).
 *            W2. the colors: the symbol's fill at the kind's times the layer's opacity, the outline
 *                as the edge stroke; a thematic (categorized) fill; the selection brush and 2D's
 *                selection pen, 3 px, on the selected ring; the shown results row's color at the
 *                step (C4), the kind's fill again once the results layer hides.
 *            W3. offscreen: on a plateau, S1's center is painted in the fill, the ring just inside
 *                its east edge in the outline (the decal paints within the footprint, so the
 *                outline's inner half shows, as a mesh's boundary edges do), the terrain beyond the
 *                edge untouched; on the flat plane the same.
 *            W4. offscreen: a 2D mesh standing at its bed over the plateau takes the decal too (the
 *                mesh pass draws under it): the fill mixes with the cell's color.
 *            Rendering needs a device with texture arrays (Metal on macOS); without one the
 *            offscreen cases skip. Images and runs go to SCENE_TEST_OUTPUT (tests/output/globe3d/w).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "core/preferencesmanager.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "map/mapcanvas.h"
#include "project/openswmmvisworkspace.h"
#include "render/fillsymbollayer.h"
#include "render/renderers/categorizedrenderer.h"
#include "render/sublayers/feature/featuresublayer.h"
#include "render/symbolstyle.h"
#include "scene/catchmentsnapshot.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/heightfield.h"
#include "scene/meshpass.h"
#include "scene/meshsnapshot.h"
#include "scene/scenecameramodel.h"
#include "swmmvisprojectwindow.h"

#include <QDir>
#include <QFile>
#include <QOffscreenSurface>
#include <QScopeGuard>
#include <QTest>

#include <rhi/qrhi.h>

#include <openswmm/engine/openswmm_engine.h>

#include <algorithm>
#include <cmath>
#include <memory>

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

namespace
{

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."))).filePath(name);
}

QString outputDir()
{
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT);
    QDir().mkpath(dir);
    return dir;
}

/*! \brief A canvas position (EPSG:3857, the canvas CRS), as test_scene_network's. */
struct Place {
    const char *name;
    double x;
    double y;
};
/*! \brief scene_network.inp's S1, a 150 x 150 canvas-unit square. */
constexpr Place kOutline[] = {{"S1", 1160800.0, 7429800.0},
                              {"S1", 1160950.0, 7429800.0},
                              {"S1", 1160950.0, 7429950.0},
                              {"S1", 1160800.0, 7429950.0}};
constexpr Place kCenter{"S1", 1160875.0, 7429875.0};
constexpr Place kEastEdge{"S1", 1160950.0, 7429875.0};
constexpr Place kBeyondEast{"S1", 1160965.0, 7429875.0}; // some 8 m east of the edge

/*! \brief \p place at \p height meters over the ellipsoid. */
Vec3d worldAt(const GeoFrame &frame, const Place &place, double height)
{
    Vec3d w;
    if (!frame.canvasToWorld(place.x, place.y, height, w))
        return Vec3d(qQNaN(), qQNaN(), qQNaN());
    return w;
}

QColor unpack(quint32 c)
{
    return QColor(int(c & 0xff), int((c >> 8) & 0xff), int((c >> 16) & 0xff), int(c >> 24));
}

quint32 pack(const QColor &c)
{
    return quint32(c.red()) | (quint32(c.green()) << 8) | (quint32(c.blue()) << 16) |
           (quint32(c.alpha()) << 24);
}

int colorDistance(const QColor &a, const QColor &b)
{
    return std::max({std::abs(a.red() - b.red()), std::abs(a.green() - b.green()),
                     std::abs(a.blue() - b.blue())});
}

/*! \brief The world position of a mesh vertex. */
Vec3d toWorld(const MeshChunk &chunk, const MeshVertex &v)
{
    return chunk.anchor + Vec3d(v.position[0], v.position[1], v.position[2]);
}

struct Device {
    std::unique_ptr<QOffscreenSurface> surface;
    std::unique_ptr<QRhi> rhi; // Last, so it goes first.
};

/*! \brief test_scene_network.cpp's device: Metal on macOS, else GL with texture arrays. */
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

/*! \brief test_scene_network.cpp's offscreen draw: frames until no upload is pending. */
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

/*! \brief test_scene_network.cpp's plateau: one height tile at \p height for any tile asked. */
class PlateauHeights : public HeightTileProvider
{
public:
    explicit PlateauHeights(float height) : m_height(height)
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

/*! \brief scene_network.inp with its subcatchments reported (the engine writes their series only
 *         then), copied to outputDir()/run and run by the engine. */
struct Run {
    QString inp;
    QString out;

    bool run()
    {
        const QString folder = outputDir() + QStringLiteral("/run");
        if (!QDir().mkpath(folder))
            return false;
        inp = folder + QStringLiteral("/scene_network_subcatchments.inp");
        out = folder + QStringLiteral("/scene_network_subcatchments.out");
        QFile source(fixture(QStringLiteral("scene_network.inp")));
        if (!source.open(QIODevice::ReadOnly))
            return false;
        QByteArray text = source.readAll();
        text.replace("[REPORT]\n", "[REPORT]\nSUBCATCHMENTS ALL\n");
        QFile copy(inp);
        if (!copy.open(QIODevice::WriteOnly | QIODevice::Truncate) || copy.write(text) < 0)
            return false;
        copy.close();
        return swmm_engine_run(inp.toUtf8().constData(),
                               (folder + QStringLiteral("/scene_network_subcatchments.rpt"))
                                   .toUtf8()
                                   .constData(),
                               out.toUtf8().constData(), nullptr) == 0;
    }
};

/*! \brief Per triangle of \p mesh, its first vertex (the three carry the same edges and mask). */
std::vector<const MeshVertex *> trianglesOf(const MeshSnapshot &mesh)
{
    std::vector<const MeshVertex *> out;
    for (const MeshChunk &chunk : mesh.chunks)
        for (std::size_t v = 0; v + 2 < chunk.vertices.size(); v += 3)
            out.push_back(&chunk.vertices[v]);
    return out;
}

/*! \brief A plan view over S1's center at \p height, 400 x 300, looking straight down. */
void lookDownOnS1(SceneCameraModel &camera, const GeoFrame &frame, double height)
{
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldAt(frame, kCenter, height), 220.0, 0.0, 0.0);
}

QPoint pixelOf(const SceneCameraModel &camera, const Vec3d &world)
{
    const std::optional<QPointF> at = camera.pixelAt(world);
    return at ? QPoint(int(std::floor(at->x())), int(std::floor(at->y()))) : QPoint(-1, -1);
}

} // namespace

class TestSceneCatchments : public QObject
{
    Q_OBJECT

    OpenSWMMVisWorkspace *m_ws = nullptr;
    SWMMVisProjectWindow *m_window = nullptr;
    SWMMModelLayer *m_layer = nullptr;
    std::unique_ptr<GeoFrame> m_frame;

private slots:
    void initTestCase();
    void cleanupTestCase();
    void theDecalIsThePolygonWithItsRing();
    void hiddenOrExtrudedDrawsNothing();
    void cornersStandOnTheGround();
    void colorsFollowTheSymbolAndTheOpacity();
    void selectionHighlightsTheRing();
    void theDecalPaintsOnTheGround();
    void theDecalPaintsOnTheMeshBed();
    void resultRowColorsReachTheDecal();
    void thematicColorsReachTheDecal(); // last: the kind renderer's reset keeps the overrides
};

void TestSceneCatchments::initTestCase()
{
    m_ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
    m_window =
        new SWMMVisProjectWindow(m_ws, fixture(QStringLiteral("scene_network.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(m_window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    m_window->resize(900, 700);
    m_window->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_window));
    m_layer = m_window->modelLayer();
    QVERIFY(m_layer);
    QVERIFY(m_window->canvas());
    m_frame = std::make_unique<GeoFrame>(m_window->canvas()->canvasSRS());
    QVERIFY(m_frame->isGlobe());
    QVERIFY(!m_layer->subcatchmentSymbol().extrusionEnabled);
}

void TestSceneCatchments::cleanupTestCase()
{
    m_frame.reset();
    delete m_window;
    delete m_ws;
}

void TestSceneCatchments::theDecalIsThePolygonWithItsRing()
{
    // W1: S1 is cell 0 (row 0) of two triangles on the ground; its four ring edges are the cell's
    // edges, the diagonal the tessellation cut is masked (bit k: the edge opposite corner k; the
    // vertex names no edge there), so the pass strokes the ring and nothing inside it. Without a
    // height field the corners lie on the ellipsoid, at S1's corners.
    const auto decal = buildCatchmentDecal(*m_layer, *m_frame, nullptr);
    QVERIFY(decal);
    QVERIFY(decal->mesh);
    const MeshSnapshot &mesh = *decal->mesh;
    QCOMPARE(decal->rows, std::vector<int>{0});
    QCOMPARE(mesh.cellCount, 1);
    QVERIFY(mesh.onGround);
    QCOMPARE(mesh.triangles, std::size_t(2));
    QCOMPARE(mesh.edgeSlopes.size(), std::size_t(1));
    QVERIFY(mesh.skirt.empty());
    QCOMPARE(mesh.vertexCount(), std::size_t(6));

    int ring = 0;
    int masked = 0;
    for (const MeshVertex *first : trianglesOf(mesh)) {
        QCOMPARE(meshCellOf(first->packed), 0u);
        const quint32 mask = meshDiagonalMaskOf(first->packed);
        for (std::size_t e = 0; e < 3; ++e) {
            const bool cut = (mask & (1u << e)) != 0u;
            QCOMPARE(first->edges[e], cut ? kNoMeshEdge : 0u);
            ++(cut ? masked : ring);
        }
        // The three corners carry the same mask and edges, in corner order.
        for (quint32 k = 0; k < 3; ++k) {
            QCOMPARE(meshCornerOf(first[k].packed), k);
            QCOMPARE(meshDiagonalMaskOf(first[k].packed), mask);
            QCOMPARE(first[k].triangle, first->triangle);
        }
    }
    QCOMPARE(ring, 4);   // the square's sides: the slab's horizontal cuts along the ring are rims
    QCOMPARE(masked, 2); // the diagonal, once per triangle

    for (const Place &corner : kOutline) {
        const Vec3d c = worldAt(*m_frame, corner, 0.0);
        bool found = false;
        for (const MeshChunk &chunk : mesh.chunks)
            for (const MeshVertex &v : chunk.vertices)
                found = found || (toWorld(chunk, v) - c).length() <= 0.05;
        QVERIFY2(found, corner.name);
    }
}

void TestSceneCatchments::hiddenOrExtrudedDrawsNothing()
{
    // W1 (EX5): no decal while the layer is hidden, the kind is hidden, or the kind is extruded
    // (the prism carries the fill and its rim); each back, the decal is back.
    const SWMMElementSymbol symbol = m_layer->subcatchmentSymbol();
    const auto restore = qScopeGuard([&] {
        m_layer->setSubcatchmentSymbol(symbol);
        m_layer->setShowSubcatchments(true);
        m_layer->setVisible(true);
    });
    QVERIFY(buildCatchmentDecal(*m_layer, *m_frame, nullptr));

    m_layer->setVisible(false);
    QVERIFY(!buildCatchmentDecal(*m_layer, *m_frame, nullptr));
    m_layer->setVisible(true);
    QVERIFY(buildCatchmentDecal(*m_layer, *m_frame, nullptr));

    m_layer->setShowSubcatchments(false);
    QVERIFY(!buildCatchmentDecal(*m_layer, *m_frame, nullptr));
    m_layer->setShowSubcatchments(true);
    QVERIFY(buildCatchmentDecal(*m_layer, *m_frame, nullptr));

    SWMMElementSymbol on = symbol;
    on.extrusionEnabled = true;
    m_layer->setSubcatchmentSymbol(on);
    QVERIFY(!buildCatchmentDecal(*m_layer, *m_frame, nullptr));
    m_layer->setSubcatchmentSymbol(symbol);
    QVERIFY(buildCatchmentDecal(*m_layer, *m_frame, nullptr));
}

void TestSceneCatchments::cornersStandOnTheGround()
{
    // W1: with a height field the corners stand on the ground it shows (the terrain, the mesh bed
    // or the plane): over a 1000 m plateau every vertex is 1000 m up.
    PlateauHeights plateau(1000.0f);
    HeightField field;
    field.setProvider(&plateau);
    const auto decal = buildCatchmentDecal(*m_layer, *m_frame, &field);
    QVERIFY(decal && decal->mesh);
    int vertices = 0;
    for (const MeshChunk &chunk : decal->mesh->chunks)
        for (const MeshVertex &v : chunk.vertices) {
            const double height = GeoFrame::geodeticFromEcef(toWorld(chunk, v)).height;
            QVERIFY2(std::abs(height - 1000.0) < 0.05,
                     qPrintable(QStringLiteral("corner at %1 m").arg(height)));
            ++vertices;
        }
    QCOMPARE(vertices, 6);
}

void TestSceneCatchments::colorsFollowTheSymbolAndTheOpacity()
{
    // W2: the cell's color is the symbol's fill at the kind's times the layer's opacity; the edge
    // stroke the symbol's outline, its width in logical pixels, its color at the same opacity; no
    // per-edge strokes without a selection.
    const SWMMElementSymbol symbol = m_layer->subcatchmentSymbol();
    const qreal kindOpacity = m_layer->categoryOpacity(SWMMModelLayer::CatSubcatchments);
    const qreal layerOpacity = m_layer->opacity();
    const auto restore = qScopeGuard([&] {
        m_layer->setSubcatchmentSymbol(symbol);
        m_layer->setCategoryOpacity(SWMMModelLayer::CatSubcatchments, kindOpacity);
        m_layer->setOpacity(layerOpacity);
    });
    SWMMElementSymbol styled = symbol;
    styled.fillColor = QColor(200, 60, 40);
    styled.outlineColor = QColor(10, 20, 30);
    styled.outlineWidth = 2.5;
    m_layer->setSubcatchmentSymbol(styled);
    m_layer->setCategoryOpacity(SWMMModelLayer::CatSubcatchments, 0.5);
    m_layer->setOpacity(0.8);

    const auto decal = buildCatchmentDecal(*m_layer, *m_frame, nullptr);
    QVERIFY(decal);
    const auto colors = buildCatchmentColors(*m_layer, nullptr, *decal);
    QVERIFY(colors);
    QCOMPARE(colors->cellCount, 1);
    QCOMPARE(colors->colors.size(), std::size_t(1));
    QCOMPARE(unpack(colors->colors[0]), QColor(200, 60, 40, 102)); // 255 x 0.5 x 0.8
    QCOMPARE(colors->edgeWidth, 2.5);
    QCOMPARE(colors->edgeColor.rgb(), QColor(10, 20, 30).rgb());
    QCOMPARE(colors->edgeColor.alpha(), 102);
    QVERIFY(colors->edgeColors.empty());
    QVERIFY(colors->edgeWidths.empty());

    // Full opacity: the fill as it is.
    m_layer->setCategoryOpacity(SWMMModelLayer::CatSubcatchments, 1.0);
    m_layer->setOpacity(1.0);
    const auto opaque = buildCatchmentColors(*m_layer, nullptr, *decal);
    QCOMPARE(unpack(opaque->colors[0]), QColor(200, 60, 40, 255));
    QCOMPARE(opaque->edgeColor.alpha(), 255);
    QVERIFY(opaque->revision != colors->revision);
}

void TestSceneCatchments::selectionHighlightsTheRing()
{
    // W2: a selected subcatchment fills in the preferences' selection brush and its ring takes 2D's
    // selection pen, 3 px, as a per-edge stroke; the others keep the symbol's. With the symbol
    // drawing no outline the uniform stroke is the pen's (the pass strokes only with one set).
    const SWMMElementSymbol symbol = m_layer->subcatchmentSymbol();
    const auto restore = qScopeGuard([&] {
        m_layer->setSubcatchmentSymbol(symbol);
        m_layer->clearSelection();
    });
    SWMMElementSymbol styled = symbol;
    styled.fillColor = QColor(200, 60, 40);
    styled.outlineColor = QColor(10, 20, 30);
    styled.outlineWidth = 2.0;
    m_layer->setSubcatchmentSymbol(styled);
    const auto decal = buildCatchmentDecal(*m_layer, *m_frame, nullptr);
    QVERIFY(decal);
    const auto *prefs = PreferencesManager::instance();
    QVERIFY(prefs);
    const QColor brush = prefs->selectionBrush(QStringLiteral("subcatchment")).color();
    const QColor pen = prefs->selectionPen(QStringLiteral("subcatchment")).color();
    QVERIFY(brush.isValid() && pen.isValid());

    m_layer->setSelectedElementNames({QStringLiteral("S1")});
    const auto selected = buildCatchmentColors(*m_layer, nullptr, *decal);
    QVERIFY(selected);
    QCOMPARE(unpack(selected->colors[0]).rgba(), brush.rgba());
    QCOMPARE(selected->edgeColors.size(), std::size_t(1));
    QCOMPARE(selected->edgeWidths.size(), std::size_t(1));
    QCOMPARE(unpack(selected->edgeColors[0]).rgba(), pen.rgba());
    QCOMPARE(selected->edgeWidths[0], 3.0f);
    QCOMPARE(selected->edgeWidth, 2.0); // the symbol's stroke stays the uniform one
    QCOMPARE(selected->edgeColor.rgb(), QColor(10, 20, 30).rgb());

    // No outline on the symbol: the uniform stroke becomes the pen's so the ring draws.
    styled.outlineWidth = 0.0;
    m_layer->setSubcatchmentSymbol(styled);
    const auto bare = buildCatchmentColors(*m_layer, nullptr, *decal);
    QCOMPARE(bare->edgeWidth, 3.0);
    QCOMPARE(bare->edgeColor.rgba(), pen.rgba());
    QCOMPARE(bare->edgeWidths[0], 3.0f);

    m_layer->clearSelection();
    const auto cleared = buildCatchmentColors(*m_layer, nullptr, *decal);
    QCOMPARE(unpack(cleared->colors[0]).rgb(), QColor(200, 60, 40).rgb());
    QVERIFY(cleared->edgeColors.empty());
    QCOMPARE(cleared->edgeWidth, 0.0);
}

void TestSceneCatchments::theDecalPaintsOnTheGround()
{
    // W3: looking straight down on S1 over a 30 m plateau, its center shows the fill, the pixels
    // just inside its east edge the outline (4 px, no distance fade; the decal paints within the
    // footprint, so the inner half of the stroke shows), the terrain some 8 m beyond the edge is
    // untouched; the same on the flat plane (no heights: the ellipsoid).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const SWMMElementSymbol symbol = m_layer->subcatchmentSymbol();
    const auto restore = qScopeGuard([&] { m_layer->setSubcatchmentSymbol(symbol); });
    SWMMElementSymbol styled = symbol;
    styled.fillColor = QColor(200, 60, 40);
    styled.outlineColor = QColor(20, 20, 220);
    styled.outlineWidth = 4.0;
    m_layer->setSubcatchmentSymbol(styled);

    PlateauHeights plateau(30.0f);
    for (const bool terrain : {true, false}) {
        const double ground = terrain ? 30.0 : 0.0;
        HeightField field;
        if (terrain)
            field.setProvider(&plateau);
        const auto decal = buildCatchmentDecal(*m_layer, *m_frame, terrain ? &field : nullptr);
        QVERIFY(decal);
        const auto colors = buildCatchmentColors(*m_layer, nullptr, *decal);
        QVERIFY(colors);

        SceneCameraModel camera;
        lookDownOnS1(camera, *m_frame, ground);
        const GlobeRenderer::FrameInput input = inputFor(camera);
        const QPoint center = pixelOf(camera, worldAt(*m_frame, kCenter, ground));
        const QPoint edge = pixelOf(camera, worldAt(*m_frame, kEastEdge, ground));
        const QPoint beyond = pixelOf(camera, worldAt(*m_frame, kBeyondEast, ground));
        for (const QPoint &p : {center, edge, beyond})
            QVERIFY2(QRect(0, 0, 400, 300).contains(p), "a probe is off the viewport");
        QVERIFY2(edge.x() - center.x() >= 20 && beyond.x() - edge.x() >= 5,
                 qPrintable(QStringLiteral("probes at %1, %2, %3")
                                .arg(center.x())
                                .arg(edge.x())
                                .arg(beyond.x())));

        GlobeRenderer plain;
        if (terrain)
            plain.setHeightProvider(&plateau);
        const QImage without = drawOffscreen(*device.rhi, plain, input);
        QVERIFY(!without.isNull());
        GlobeRenderer renderer;
        if (terrain)
            renderer.setHeightProvider(&plateau);
        auto ownedPass = std::make_unique<MeshPass>();
        MeshPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setEdgeFade(false);
        pass->setMesh(decal->mesh);
        pass->setColors(colors);
        pass->setEdgeStyle(colors->edgeWidth, colors->edgeColor);
        const QImage with = drawOffscreen(*device.rhi, renderer, input);
        QVERIFY(!with.isNull());
        const QString suffix = QLatin1String(terrain ? "terrain" : "plane");
        without.save(outputDir() + QStringLiteral("/ground-%1-without.png").arg(suffix));
        with.save(outputDir() + QStringLiteral("/ground-%1.png").arg(suffix));
        QVERIFY2(pass->stats().decal, "the cells did not draw as the decal");

        const QColor fill = styled.fillColor;
        const QColor outline = styled.outlineColor;
        QVERIFY2(colorDistance(with.pixelColor(center), fill) <= 8,
                 qPrintable(QStringLiteral("%1: center %2, fill %3")
                                .arg(suffix, with.pixelColor(center).name(), fill.name())));
        int ringPixels = 0;
        for (int x = edge.x() - 4; x <= edge.x(); ++x)
            if (colorDistance(with.pixelColor(x, edge.y()), outline) <= 12)
                ++ringPixels;
        QVERIFY2(ringPixels >= 1 && ringPixels <= 3,
                 qPrintable(QStringLiteral("%1: %2 outline pixels inside the east edge (at it %3, "
                                           "outline %4)")
                                .arg(suffix)
                                .arg(ringPixels)
                                .arg(with.pixelColor(edge).name(), outline.name())));
        QVERIFY2(colorDistance(with.pixelColor(beyond), without.pixelColor(beyond)) <= 2,
                 qPrintable(QStringLiteral("%1: beyond the edge %2, the ground %3")
                                .arg(suffix, with.pixelColor(beyond).name(),
                                     without.pixelColor(beyond).name())));
        QVERIFY2(colorDistance(without.pixelColor(center), fill) > 20,
                 "the ground looks like the fill");
    }
}

void TestSceneCatchments::theDecalPaintsOnTheMeshBed()
{
    // W4: a 2D mesh standing at its bed (60 m, over the 30 m plateau) under S1 takes the decal:
    // the mesh pass draws before the ground depth is copied, so the decal paints onto its cells.
    // A half-transparent fill proves both: S1's center is the mix of the cell's color and the
    // fill, neither alone.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const SWMMElementSymbol symbol = m_layer->subcatchmentSymbol();
    const auto restore = qScopeGuard([&] { m_layer->setSubcatchmentSymbol(symbol); });
    SWMMElementSymbol styled = symbol;
    styled.fillColor = QColor(200, 60, 40, 128);
    styled.outlineWidth = 0.0;
    m_layer->setSubcatchmentSymbol(styled);
    PlateauHeights plateau(30.0f);
    HeightField field;
    field.setProvider(&plateau);
    const auto decal = buildCatchmentDecal(*m_layer, *m_frame, &field);
    QVERIFY(decal);
    const auto colors = buildCatchmentColors(*m_layer, nullptr, *decal);
    QVERIFY(colors);
    QCOMPARE(unpack(colors->colors[0]).alpha(), 128);

    // One quad cell over S1 at 60 m, split on the 0-2 diagonal, every edge unstroked.
    constexpr double kBed = 60.0;
    auto bed = std::make_shared<MeshSnapshot>();
    bed->revision = 1;
    bed->cellCount = 1;
    bed->triangles = 2;
    MeshChunk chunk;
    Vec3d corners[4];
    for (int k = 0; k < 4; ++k) {
        corners[k] = worldAt(*m_frame, kOutline[k], kBed);
        chunk.anchor = chunk.anchor + corners[k] / 4.0;
    }
    const int fan[2][3] = {{0, 1, 2}, {0, 2, 3}};
    const quint32 masks[2] = {2u, 4u}; // the diagonal: opposite corner 1, then corner 2
    for (int t = 0; t < 2; ++t)
        for (int k = 0; k < 3; ++k) {
            MeshVertex v;
            const Vec3d rel = corners[fan[t][k]] - chunk.anchor;
            v.position[0] = float(rel.x);
            v.position[1] = float(rel.y);
            v.position[2] = float(rel.z);
            v.packed = packMeshVertex(0, quint32(k), masks[t]);
            v.triangle = quint32(t);
            chunk.vertices.push_back(v);
        }
    bed->chunks.push_back(std::move(chunk));
    auto bedColors = std::make_shared<MeshColorsSnapshot>();
    const QColor cell(150, 120, 90);
    bedColors->colors = {pack(cell)};
    bedColors->cellCount = 1;
    bedColors->revision = 1;

    SceneCameraModel camera;
    lookDownOnS1(camera, *m_frame, kBed);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    const QPoint center = pixelOf(camera, worldAt(*m_frame, kCenter, kBed));
    QVERIFY(QRect(0, 0, 400, 300).contains(center));

    // The mesh alone: its cell at the center.
    GlobeRenderer meshOnly;
    meshOnly.setHeightProvider(&plateau);
    auto ownedBed = std::make_unique<MeshPass>();
    MeshPass *bedPass = ownedBed.get();
    meshOnly.addPass(std::move(ownedBed));
    bedPass->setMesh(bed);
    bedPass->setColors(bedColors);
    bedPass->setEdgeStyle(0.0, Qt::transparent);
    const QImage meshImage = drawOffscreen(*device.rhi, meshOnly, input);
    QVERIFY(!meshImage.isNull());
    meshImage.save(outputDir() + QStringLiteral("/bed-mesh-only.png"));
    QVERIFY2(colorDistance(meshImage.pixelColor(center), cell) <= 8,
             qPrintable(QStringLiteral("the mesh alone shows %1 at the center, its cell %2")
                            .arg(meshImage.pixelColor(center).name(), cell.name())));

    // Both: the decal over the mesh's cell.
    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    auto ownedBed2 = std::make_unique<MeshPass>();
    MeshPass *bedPass2 = ownedBed2.get();
    renderer.addPass(std::move(ownedBed2));
    auto ownedCatchments = std::make_unique<MeshPass>();
    MeshPass *catchments = ownedCatchments.get();
    renderer.addPass(std::move(ownedCatchments));
    bedPass2->setMesh(bed);
    bedPass2->setColors(bedColors);
    bedPass2->setEdgeStyle(0.0, Qt::transparent);
    catchments->setEdgeFade(false);
    catchments->setMesh(decal->mesh);
    catchments->setColors(colors);
    catchments->setEdgeStyle(0.0, Qt::transparent);
    const QImage image = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/bed-with-decal.png"));
    QVERIFY2(catchments->stats().decal, "the subcatchments did not draw as the decal");
    QVERIFY2(!bedPass2->stats().decal, "the mesh at its bed drew as a decal");

    const QColor fill = styled.fillColor;
    const QColor mix((cell.red() + fill.red()) / 2, (cell.green() + fill.green()) / 2,
                     (cell.blue() + fill.blue()) / 2);
    const QColor shown = image.pixelColor(center);
    QVERIFY2(colorDistance(shown, mix) <= 10,
             qPrintable(QStringLiteral("the center shows %1, expected the mix %2 of the cell %3 "
                                       "and the fill %4")
                            .arg(shown.name(), mix.name(), cell.name(), fill.name())));
}

void TestSceneCatchments::thematicColorsReachTheDecal()
{
    // W2: a kind renderer that colors the features (a categorized fill) gives the decal the
    // feature's color (SWMMModelLayer::featureColor), as 2D paints it, in place of the symbol's.
    const SWMMElementSymbol symbol = m_layer->subcatchmentSymbol();
    const auto restore = qScopeGuard([&] {
        m_layer->resetKindRendererToDefaults(SWMMModelLayer::CatSubcatchments);
        m_layer->setSubcatchmentSymbol(symbol);
    });
    QVERIFY(!m_layer->kindUsesOverrides(SWMMModelLayer::CatSubcatchments));
    const auto decal = buildCatchmentDecal(*m_layer, *m_frame, nullptr);
    QVERIFY(decal);
    const QColor before = unpack(buildCatchmentColors(*m_layer, nullptr, *decal)->colors[0]);
    QCOMPARE(before.rgb(), symbol.fillColor.rgb());

    auto renderer = std::make_unique<OpenSWMM::Render::CategorizedRenderer>();
    OpenSWMM::Render::FillSymbolLayerSpec spec;
    spec.fillColor = QColor(20, 180, 90);
    OpenSWMM::Render::SymbolStyle green;
    green.layers << spec.toSymbolLayer();
    renderer->setFallbackSymbol(green);
    m_layer->setKindRenderer(SWMMModelLayer::CatSubcatchments, std::move(renderer));
    QVERIFY(m_layer->kindUsesOverrides(SWMMModelLayer::CatSubcatchments));
    const QColor thematic = m_layer->featureColor(SWMMModelLayer::CatSubcatchments, 0);
    QVERIFY2(thematic.isValid(), "the renderer gave S1 no color");
    QCOMPARE(thematic.rgb(), QColor(20, 180, 90).rgb());
    const QColor after = unpack(buildCatchmentColors(*m_layer, nullptr, *decal)->colors[0]);
    QCOMPARE(after.rgb(), thematic.rgb());
    QCOMPARE(after.alpha(), 255);
}

void TestSceneCatchments::resultRowColorsReachTheDecal()
{
    // W2 (C4): the shown results layer's Subcatchments row colors S1 as 2D paints it
    // (displayedColors at the step), at the results layer's opacity; a row hidden, or the layer,
    // leaves the symbol's fill.
    Run run;
    QVERIFY2(run.run(), "the engine run");
    auto *results = new SWMMResultsLayer(run.out, m_layer, m_ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    QVERIFY(results->totalTimeSteps() >= 10);
    m_window->canvas()->addLayer(results, true);
    OpenSWMM::Render::FeatureSublayer *row =
        results->featureSublayer(SWMMModelLayer::CatSubcatchments);
    QVERIFY(row);
    row->setVisible(true);
    results->setCurrentTimeStep(2);
    SWMMModelLayer::Category category = SWMMModelLayer::CatSubcatchments;
    int s1Row = -1;
    QVERIFY(m_layer->findObjectLocation(QStringLiteral("S1"), &category, &s1Row));
    QCOMPARE(category, SWMMModelLayer::CatSubcatchments);
    QColor shown;
    QTRY_VERIFY2((shown = results->displayedColors(category).value(s1Row)).isValid(),
                 "2D paints no color for S1");

    const auto decal = buildCatchmentDecal(*m_layer, *m_frame, nullptr);
    QVERIFY(decal);
    results->setOpacity(0.6);
    const auto colors = buildCatchmentColors(*m_layer, results, *decal);
    QVERIFY(colors);
    QCOMPARE(unpack(colors->colors[0]).rgb(), shown.rgb());
    // The row's color carries its own alpha (2D paints it so); the layer's opacity scales it.
    QCOMPARE(unpack(colors->colors[0]).alpha(), int(std::lround(shown.alpha() * 0.6)));
    const QColor fill = m_layer->subcatchmentSymbol().fillColor;
    QVERIFY(fill.rgb() != shown.rgb());

    // A later step with another color follows.
    QColor later;
    for (int step = 3; step < results->totalTimeSteps() && !later.isValid(); ++step) {
        results->setCurrentTimeStep(step);
        QTRY_VERIFY(results->displayedColors(category).value(s1Row).isValid());
        const QColor at = results->displayedColors(category).value(s1Row);
        if (at.rgb() != shown.rgb())
            later = at;
    }
    QVERIFY2(later.isValid(), "no later step recolors S1");
    QCOMPARE(unpack(buildCatchmentColors(*m_layer, results, *decal)->colors[0]).rgb(), later.rgb());

    row->setVisible(false);
    QCOMPARE(unpack(buildCatchmentColors(*m_layer, results, *decal)->colors[0]).rgb(), fill.rgb());
    row->setVisible(true);
    results->setVisible(false);
    QCOMPARE(unpack(buildCatchmentColors(*m_layer, results, *decal)->colors[0]).rgb(), fill.rgb());
    QCOMPARE(unpack(buildCatchmentColors(*m_layer, nullptr, *decal)->colors[0]).rgb(), fill.rgb());
}

QTEST_MAIN(TestSceneCatchments)
#include "test_scene_catchments.moc"
