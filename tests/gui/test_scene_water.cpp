/**
 * @file      test_scene_water.cpp
 * @brief     3D globe viewer P5.7 "true water": the water surface's data (P5.7a).
 * @details   P5 sub-plan section 2, P5.7 (revised 2026-12-08), on a synthetic mesh (a FakeSource
 *            over IMesh2DSource in EPSG:32632: an n x n grid of squares, two triangles each, the
 *            bed sloping up to the east and north):
 *            1. the static snapshot: the display triangles at the bed (exaggerated as the cells
 *               are), each corner naming its mesh vertex, each chunk its up and its place in one
 *               planar frame, so a vertex held by two chunks has one planar position;
 *            2. the levels: a vertex of wet cells takes the mean of their levels (corner-mean bed
 *               plus depth) less its own bed; one ring out a vertex takes the highest level of
 *               the cells around it; further out none (NaN); the velocity is the wet cells' mean,
 *               north up;
 *            3. a step changes the levels and their revision, never the geometry.
 *            P5.7b: the results layer's "Water surface (3D)" row: listed, visible, saved and
 *            loaded with the layer's rows, drawing nothing in 2D, edited in the layer's style
 *            dialog.
 *            P5.7c: the water pass, offscreen over gray cells (images in
 *            tests/output/globe3d/p5/water): deeper water is bluer and darker (River), browner
 *            (Floodwater), and nothing is drawn two rings out; on a sloping bed the shore falls
 *            where the level meets the bed, inside the cell; the sun mirrored into the eye
 *            glints; the ripples move with time only when the waves are on.
 *            Owner look R37 (the boundary): the water draws only where it is deeper than the
 *            style's minimum depth, so its edge is that depth's contour, anti-aliased; a line of
 *            the edge color, edgeWidth logical pixels wide, marks it inside the water; shallow
 *            water hides at least the minimum opacity of the bed; the foam band is measured from
 *            the minimum depth. GLOBE_WATER_LOOK_H5=<a .2d.h5> renders a real run before and after
 *            (images in tests/output/globe3d/p5/look).
 *            Long frames (2026-12-19): theVerticesUploadChunkByChunk: the vertex buffer, read back,
 *            holds the chunks' vertices in order; the pass copied none of them.
 *            Long frames Step 2 (2026-12-20): theVerticesUploadOverFrames and
 *            theLevelsUploadOverFrames: under a small upload budget the vertices and a step's
 *            levels go up over frames, each frame within it, the water drawn only once whole.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmm2dresultslayer.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "map/swmm2dresultsqsgrenderer.h"
#include "render/isublayerhost.h"
#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/scalarfillsublayer.h"
#include "render/sublayers/watersurfacesublayer.h"
#include "scene/geoframe.h"
#include "scene/heightfield.h"
#include "scene/globerenderer.h"
#include "scene/meshpass.h"
#include "scene/meshsnapshot.h"
#include "scene/scenecameramodel.h"
#include "scene/waterpass.h"
#include "ui/dialogs/swmm2dresultsstylepanel.h"
#include "ui/widgets/colorbutton.h"

#include <QAbstractItemModel>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QImage>
#include <QOffscreenSurface>
#include <QJsonArray>
#include <QJsonObject>
#include <QSGGeometryNode>
#include <QSignalSpy>
#include <QTest>
#include <QTimeZone>
#include <QTreeView>

#include <rhi/qrhi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#if defined(Q_OS_MACOS)
#include <objc/message.h>
#include <objc/runtime.h>
#endif

using namespace openswmmvis::scene;

namespace
{

constexpr double kFloatBudget = 1.1e-3; ///< Float offsets from a 32 km cell's center, meters.
constexpr double kX0 = 500000.0;        ///< EPSG:32632 easting of the mesh's southwest corner.
constexpr double kY0 = 6100000.0;       ///< EPSG:32632 northing of the mesh's southwest corner.
constexpr double kSpacing = 10.0;       ///< Vertex spacing of the small grid, meters.
constexpr double kBaseHeight = 20.0;    ///< The bed at the southwest corner, meters.

/*! \brief The small grid's bed: 0.1 m/m up to the east, 0.05 m/m up to the north. */
double slopingBed(double x, double y)
{
    return kBaseHeight + 0.1 * (x - kX0) + 0.05 * (y - kY0);
}

/*! \brief A mesh in EPSG:32632 meters; its depth frames as set (one dry frame until then). */
class FakeSource : public IMesh2DSource
{
public:
    FakeSource(std::vector<double> vx, std::vector<double> vy, std::vector<double> vz,
               std::vector<std::array<int, 4>> cells)
        : m_vx(std::move(vx)), m_vy(std::move(vy)), m_vz(std::move(vz)), m_cells(std::move(cells))
    {
    }

    /*! \brief The depth frames, one value per cell each. */
    void setFrames(std::vector<std::vector<float>> frames) { m_frames = std::move(frames); }

    int vertexCount() const override { return int(m_vx.size()); }
    int triangleCount() const override { return int(m_cells.size()); }
    int timeCount() const override { return std::max(1, int(m_frames.size())); }

    bool readMeshGeometry(std::vector<double> &vx, std::vector<double> &vy, std::vector<double> &vz,
                          std::vector<std::array<int, 3>> &tris) override
    {
        vx = m_vx;
        vy = m_vy;
        vz = m_vz;
        tris.clear();
        for (const auto &cell : m_cells)
            tris.push_back({cell[0], cell[1], cell[2]});
        return true;
    }

    bool readCells(std::vector<double> &vx, std::vector<double> &vy, std::vector<double> &vz,
                   std::vector<std::array<int, 4>> &cells) override
    {
        vx = m_vx;
        vy = m_vy;
        vz = m_vz;
        cells = m_cells;
        return true;
    }

    openswmmvis::io::CoordinateReference coordinateReference() const override
    {
        openswmmvis::io::CoordinateReference ref;
        ref.crs = QStringLiteral("EPSG:32632");
        ref.metresPerModelUnit = 1.0;
        ref.storedUnits = QStringLiteral("m");
        ref.declared = true;
        return ref;
    }

    bool readDepthsAt(int t, std::vector<float> &depths) override
    {
        if (t < 0 || t >= timeCount())
            return false;
        if (m_frames.empty())
            depths.assign(m_cells.size(), 0.0f);
        else
            depths = m_frames[std::size_t(t)];
        return true;
    }

    QDateTime simTimeAt(int t) const override
    {
        return QDateTime(QDate(2026, 1, 1), QTime(0, 0), QTimeZone::UTC).addSecs(qint64(t) * 300);
    }

private:
    std::vector<double> m_vx, m_vy, m_vz;
    std::vector<std::array<int, 4>> m_cells;
    std::vector<std::vector<float>> m_frames;
};

/*!
 * \brief An nx x ny grid of squares of side \p spacing from (kX0, kY0): vertex (i, j) is
 *        j * (nx + 1) + i; square (i, j) gives cell 2 (j nx + i) = {(i,j), (i+1,j), (i+1,j+1)}
 *        and the next {(i,j), (i+1,j+1), (i,j+1)}.
 */
std::unique_ptr<FakeSource> grid(int nx, int ny, double spacing,
                                 const std::function<double(double, double)> &bed)
{
    std::vector<double> vx;
    std::vector<double> vy;
    std::vector<double> vz;
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i <= nx; ++i) {
            vx.push_back(kX0 + i * spacing);
            vy.push_back(kY0 + j * spacing);
            vz.push_back(bed(vx.back(), vy.back()));
        }
    const auto vid = [nx](int i, int j) { return j * (nx + 1) + i; };
    std::vector<std::array<int, 4>> cells;
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            cells.push_back({vid(i, j), vid(i + 1, j), vid(i + 1, j + 1), -1});
            cells.push_back({vid(i, j), vid(i + 1, j + 1), vid(i, j + 1), -1});
        }
    return std::make_unique<FakeSource>(std::move(vx), std::move(vy), std::move(vz),
                                        std::move(cells));
}

/*! \brief The small grid: 3 x 3 squares of 10 m on the sloping bed, vertex (i, j) = 4 j + i. */
std::unique_ptr<FakeSource> smallGrid()
{
    return grid(3, 3, kSpacing, slopingBed);
}

/*! \brief Vertex (i, j) of the small grid. */
constexpr int vid(int i, int j)
{
    return j * 4 + i;
}

/*! \brief The bed of the small grid's vertex (i, j). */
double bedOf(int i, int j)
{
    return slopingBed(kX0 + i * kSpacing, kY0 + j * kSpacing);
}

/*!
 * \brief Long frames Step 2 (2026-12-20): the first \p bytes a Metal buffer holds now, read from
 *        its MTLBuffer's contents and not through QRhi (whose readback first writes the pieces
 *        still pending); empty off Metal, or for a buffer Qt keeps once per frame in flight.
 */
QByteArray inMetalBuffer(QRhiBuffer *buffer, qsizetype bytes)
{
#if defined(Q_OS_MACOS)
    if (!buffer)
        return {};
    const QRhiBuffer::NativeBuffer native = buffer->nativeBuffer();
    if (native.slotCount != 1 || !native.objects[0])
        return {};
    const id object = *static_cast<const id *>(native.objects[0]);
    const void *contents =
        reinterpret_cast<void *(*)(id, SEL)>(objc_msgSend)(object, sel_registerName("contents"));
    return contents ? QByteArray(static_cast<const char *>(contents), bytes) : QByteArray();
#else
    Q_UNUSED(buffer);
    Q_UNUSED(bytes);
    return {};
#endif
}

/*! \brief Cell \p c's level as identifyCell gives it: its corner-mean bed plus \p depth. */
double cellLevel(const SWMM2DResultsLayer &layer, int c, double depth)
{
    const std::vector<double> &bed = layer.vertexBedElevations();
    double sum = 0.0;
    int n = 0;
    for (int v : layer.cellVertexIndices()[std::size_t(c)])
        if (v >= 0) {
            sum += bed[std::size_t(v)];
            ++n;
        }
    return sum / n + depth;
}

/*! \brief Where the frame puts the layer's vertex \p v at height \p height. */
Vec3d placed(const SWMM2DResultsLayer &layer, const GeoFrame &frame, int v, double height)
{
    const QPointF scene = layer.m_sceneVerts[v];
    Vec3d world;
    if (!frame.canvasToWorld(scene.x(), -scene.y(), height, world))
        return Vec3d(NAN, NAN, NAN);
    return world;
}

double largestComponent(const Vec3d &d)
{
    return std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)});
}

/*! \brief Texel \p channel of mesh vertex \p v. */
float texel(const WaterLevelsSnapshot &levels, int v, int channel)
{
    return levels.texels[std::size_t(v) * 4 + std::size_t(channel)];
}

/*!
 * \brief The levels of \p layer's step with the velocities written on its display triangles (each
 *        cell's first). S5e (2026-12-13): the step takes the layer's own cell velocities, which a
 *        test that writes the triangles leaves as they were.
 */
std::shared_ptr<const WaterLevelsSnapshot>
levelsWithTriangleVelocities(const SWMM2DResultsLayer &layer)
{
    WaterStep step = captureWaterStep(layer);
    auto velocity = std::make_shared<std::array<std::vector<float>, 2>>();
    const std::vector<int> &range = layer.cellTriRange();
    for (int c = 0; c < layer.cellCount(); ++c) {
        const bool has = range[std::size_t(c) + 1] > range[std::size_t(c)];
        (*velocity)[0].push_back(has ? layer.m_sceneTris[range[std::size_t(c)]].vx : 0.0f);
        (*velocity)[1].push_back(has ? layer.m_sceneTris[range[std::size_t(c)]].vy : 0.0f);
    }
    step.velocity = std::move(velocity);
    return buildWaterLevels(layer, step);
}

/*!
 * \brief The small grid's results layer: cells 0 and 1 (square (0, 0)) wet at 1 and 2 m in frame
 *        0, at 0.5 and 0.5 m in frame 1; every other cell dry.
 */
void wetTheFirstSquare(SWMM2DResultsLayer &layer)
{
    auto source = smallGrid();
    std::vector<float> step0(18, 0.0f);
    step0[0] = 1.0f;
    step0[1] = 2.0f;
    std::vector<float> step1(18, 0.0f);
    step1[0] = 0.5f;
    step1[1] = 0.5f;
    source->setFrames({step0, step1});
    layer.setSource(std::move(source));
    layer.setCurrentTimeIndex(0);
}

// ---- P5.7c: offscreen drawing (test_scene_mesh's device and target) -------------------------

QString outputDir()
{
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT "/water");
    QDir().mkpath(dir);
    return dir;
}

struct Device {
    std::unique_ptr<QOffscreenSurface> surface;
    std::unique_ptr<QRhi> rhi; // Last, so it goes first.
};

/*! \brief Metal on macOS, else GL with texture arrays. */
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

/*! \brief One render target kept across draws. */
struct Offscreen {
    QRhi &rhi;
    std::unique_ptr<QRhiTexture> color;
    std::unique_ptr<QRhiTexture> depth;
    std::unique_ptr<QRhiRenderBuffer> depthBuffer;
    std::unique_ptr<QRhiTextureRenderTarget> target;
    std::unique_ptr<QRhiRenderPassDescriptor> pass;
    bool ok = false;

    Offscreen(QRhi &device, const QSize &size) : rhi(device)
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

    /*! \brief One frame; the image as it stands after it. */
    QImage drawOnce(GlobeRenderer &renderer, const GlobeRenderer::FrameInput &input)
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

    /*! \brief Frames until no upload is pending. */
    QImage draw(GlobeRenderer &renderer, const GlobeRenderer::FrameInput &input)
    {
        QImage image;
        for (int frame = 0; frame < 200; ++frame) {
            image = drawOnce(renderer, input);
            if (image.isNull() || !renderer.stats().pending)
                break;
        }
        return image;
    }
};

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
    input.hillshade = false;
    return input;
}

int colorDistance(const QColor &a, const QColor &b)
{
    return std::max({std::abs(a.red() - b.red()), std::abs(a.green() - b.green()),
                     std::abs(a.blue() - b.blue())});
}

double luminance(const QColor &c)
{
    return 0.2126 * c.red() + 0.7152 * c.green() + 0.0722 * c.blue();
}

QPoint pixelOf(const SceneCameraModel &camera, const Vec3d &world)
{
    const std::optional<QPointF> at = camera.pixelAt(world);
    return at ? QPoint(int(std::floor(at->x())), int(std::floor(at->y()))) : QPoint(-1, -1);
}

/*! \brief The world position \p x, \p y meters east and north of the mesh's corner, at \p z. */
Vec3d worldAt(const GeoFrame &frame, double x, double y, double z)
{
    Vec3d world;
    frame.canvasToWorld(kX0 + x, kY0 + y, z, world);
    return world;
}

double flatBed(double, double)
{
    return kBaseHeight;
}

/*! \brief Every cell one gray: the bed as the water tests see it. */
std::shared_ptr<const MeshColorsSnapshot> grayCells(int cellCount)
{
    static quint64 revision = quint64(1) << 40;
    auto colors = std::make_shared<MeshColorsSnapshot>();
    colors->colors.assign(std::size_t(cellCount), 0xff808080u);
    colors->cellCount = cellCount;
    colors->revision = ++revision;
    return colors;
}

/*! \brief A preset's look, as the row's style gives it. */
WaterLook lookOf(OpenSWMM::Render::WaterSurfaceStyle::WaterType type)
{
    OpenSWMM::Render::WaterSurfaceStyle style;
    style.setWaterType(type);
    WaterLook look;
    look.shallow = style.shallowColor();
    look.deep = style.deepColor();
    look.clarity = style.clarity();
    return look;
}

/*! \brief R37: the shore tests' bed, rising 0.1 m/m to the east from the base height. */
double eastRisingBed(double x, double)
{
    return kBaseHeight + 0.1 * (x - kX0);
}

/*!
 * \brief R37: the shore tests' depths on a 6 x 2 grid over eastRisingBed: columns 0-2 under one
 *        \p level (each triangle's depth at its corners' mean x), the rest dry.
 */
std::vector<float> shoreDepths(double level)
{
    std::vector<float> depths(24, 0.0f);
    for (int c = 0; c < 24; ++c) {
        const int column = (c / 2) % 6;
        const double meanX = (3.0 * column + (c % 2 == 0 ? 2.0 : 1.0)) / 3.0 * kSpacing;
        if (column < 3)
            depths[std::size_t(c)] = float(level - (kBaseHeight + 0.1 * meanX));
    }
    return depths;
}

/*! \brief R37: opaque, flat water of one \p color, without sun, foam or edge line. */
WaterLook flatLook(const QColor &color)
{
    WaterLook look;
    look.shallow = look.deep = color;
    look.clarity = 0.05;
    look.waves = 0.0;
    look.glint = 0.0;
    look.shoreline = false;
    look.edgeWidth = 0.0;
    return look;
}

/*!
 * \brief A results layer over \p source at its first frame, drawn by a renderer with the mesh
 *        pass (gray cells, no edges) and the water pass, and a camera over it.
 */
struct WaterScene {
    SpatialReferenceSystem srs{QStringLiteral("EPSG"), 32632};
    GeoFrame frame{&srs};
    SWMM2DResultsLayer layer;
    GlobeRenderer renderer;
    MeshPass *mesh = nullptr;
    WaterPass *water = nullptr;
    SceneCameraModel camera;

    WaterScene(std::unique_ptr<FakeSource> source, std::vector<std::vector<float>> frames)
    {
        source->setFrames(std::move(frames));
        layer.setSource(std::move(source));
        layer.setCurrentTimeIndex(0);
        auto meshPass = std::make_unique<MeshPass>();
        mesh = meshPass.get();
        renderer.addPass(std::move(meshPass));
        auto waterPass = std::make_unique<WaterPass>();
        water = waterPass.get();
        renderer.addPass(std::move(waterPass));
        mesh->setMesh(buildMeshSnapshot(layer, frame, nullptr));
        mesh->setColors(grayCells(layer.cellCount()));
        mesh->setEdgeStyle(0.0, QColor());
        showWater();
        camera.setFrame(&frame);
        camera.setViewportSize({400, 300});
    }

    void showWater()
    {
        water->setWater(buildWaterSnapshot(layer, frame, nullptr));
        water->setLevels(buildWaterLevels(layer));
    }

    /*! \brief A plan view centered \p x, \p y meters from the mesh's corner. */
    void lookDown(double x, double y, double range)
    {
        camera.setMode(SceneCameraModel::Mode::Plan);
        camera.lookAt(worldAt(frame, x, y, kBaseHeight), range, 0.0, 0.0);
    }
};

} // namespace

class TestSceneWater : public QObject
{
    Q_OBJECT

private slots:
    void theSurfaceStandsOnTheBed();
    void ripplesRunAcrossChunks();
    void theVerticesUploadChunkByChunk();
    // Long frames Step 2 (2026-12-20): the vertices and a step's levels go up over frames
    void theVerticesUploadOverFrames();
    void theLevelsUploadOverFrames();
    void aVertexOfWetCellsTakesTheirMeanLevel();
    void aRingVertexTakesTheHighestNeighborLevel();
    void twoRingsOutThereIsNoWater();
    void theVelocityIsTheWetCellsMean();
    void aStepChangesTheLevelsOnly();
    // P5.7b
    void theRowIsListedAndSaved();
    void theRowDrawsNothingIn2D();
    void theStyleDialogEditsTheRow();
    // P5.7c
    void deeperWaterIsBluerAndDarker();
    void theShoreFallsWhereTheLevelMeetsTheBed();
    void theSunMirroredIntoTheEyeGlints();
    void brightnessScalesTheSunlitWater();
    void theWavesMoveOnlyWhenOn();
    void theSurfaceRisesByTheDepthTimesTheRelief();
    void grazingWaterMirrorsTheSky();
    void farWaterKeepsItsTexture();
    void roughWaterReflectsLessSkyAtGrazing();
    void theSunGlowsInTheSky();
    void theWaterMirrorsTheSunsGlow();
    void fastWaterIsRougherThanStill();
    void foamRidesTheFlowAndMarksRapids();
    void foamMarksTheShallowEdgeOnly();
    // Owner look R37: the boundary
    void theLookCarriesTheStyle();
    void theWaterEndsAtTheMinimumDepth();
    void theBoundaryIsAntiAliased();
    void anEdgeLineMarksTheBoundary();
    void shallowWaterHidesAtLeastTheMinimumOpacity();
    void bellingeLook();
    // Owner 2026-12-08: the mesh on the terrain (D5)
    void shallowWaterShowsOverItsCells();
};

void TestSceneWater::theSurfaceStandsOnTheBed()
{
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    QVERIFY(frame.isGlobe());
    SWMM2DResultsLayer layer;
    layer.setSource(smallGrid());
    QCOMPARE(layer.cellCount(), 18);
    QCOMPARE(layer.m_sceneVerts.size(), 16);

    HeightField tall;
    tall.setRelief(3.0, kBaseHeight);
    for (const HeightField *relief :
         {static_cast<const HeightField *>(nullptr), static_cast<const HeightField *>(&tall)}) {
        const auto water = buildWaterSnapshot(layer, frame, relief);
        QVERIFY(water);
        QCOMPARE(water->vertexCount, 16);
        QCOMPARE(water->geomRevision, layer.geomRevision());
        // The surface rises from the bed by the depth as the relief exaggerates heights.
        QCOMPARE(water->heightScale, relief ? 3.0 : 1.0);

        // Every display triangle once, three corners each naming its mesh vertex, at that
        // vertex's bed as the cells stand.
        std::multiset<std::array<int, 3>> expected;
        for (const auto &tri : layer.triVertexIndices())
            expected.insert({tri[0], tri[1], tri[2]});
        std::multiset<std::array<int, 3>> drawn;
        std::size_t corners = 0;
        for (const WaterChunk &chunk : water->chunks) {
            QCOMPARE(chunk.vertices.size() % 3, std::size_t(0));
            const Vec3d up = frame.upAt(chunk.anchor);
            QVERIFY2(largestComponent(chunk.up - up) < 1e-9,
                     "the chunk's up is the frame's up at its anchor");
            for (std::size_t i = 0; i < chunk.vertices.size(); i += 3) {
                std::array<int, 3> ids{};
                for (std::size_t k = 0; k < 3; ++k) {
                    const WaterVertex &vertex = chunk.vertices[i + k];
                    const int v = int(vertex.vertex);
                    QVERIFY2(v >= 0 && v < 16, qPrintable(QStringLiteral("vertex %1").arg(v)));
                    ids[k] = v;
                    const double bed = layer.vertexBedElevations()[std::size_t(v)];
                    const Vec3d world = chunk.anchor + Vec3d(vertex.position[0], vertex.position[1],
                                                             vertex.position[2]);
                    const double error = largestComponent(
                        world - placed(layer, frame, v, relief ? relief->relief(bed) : bed));
                    QVERIFY2(error <= kFloatBudget,
                             qPrintable(QStringLiteral("corner of vertex %1: %2 m off its bed")
                                            .arg(v)
                                            .arg(error)));
                }
                drawn.insert(ids);
                corners += 3;
            }
        }
        QCOMPARE(corners, std::size_t(3 * 18));
        QVERIFY(drawn == expected);
    }
}

void TestSceneWater::ripplesRunAcrossChunks()
{
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    // 60 km across in squares of 15 km, a gentle bed: wider than one 32 km anchor cell.
    SWMM2DResultsLayer layer;
    layer.setSource(grid(4, 4, 15000.0, [](double x, double y) {
        return kBaseHeight + 1e-3 * (x - kX0) + 5e-4 * (y - kY0);
    }));
    const auto water = buildWaterSnapshot(layer, frame, nullptr);
    QVERIFY(water);
    std::set<std::array<double, 3>> anchors;
    for (const WaterChunk &chunk : water->chunks) {
        anchors.insert({chunk.anchor.x, chunk.anchor.y, chunk.anchor.z});
        // Each chunk rises along the up at its own anchor (they differ by 0.3 degrees here).
        QVERIFY(largestComponent(chunk.up - frame.upAt(chunk.anchor)) < 1e-9);
    }
    QVERIFY2(anchors.size() >= 2,
             qPrintable(QStringLiteral("%1 anchors: the test needs more").arg(anchors.size())));

    // The planar frame is the local east and north at the first anchor, in meters.
    const Vec3d origin = water->chunks.front().anchor;
    QVERIFY(largestComponent(water->east - frame.eastAt(origin)) < 1e-9);
    QVERIFY(largestComponent(water->north - frame.northAt(origin)) < 1e-9);
    QCOMPARE(water->metersPerUnit, 1.0);

    // A corner's planar position, as the shader forms it from its chunk, is its mesh vertex's
    // east and north meters from the first anchor whichever chunk holds it.
    std::map<int, std::set<int>> chunksOf;
    for (std::size_t c = 0; c < water->chunks.size(); ++c) {
        const WaterChunk &chunk = water->chunks[c];
        for (const WaterVertex &vertex : chunk.vertices) {
            const int v = int(vertex.vertex);
            const Vec3d offset(vertex.position[0], vertex.position[1], vertex.position[2]);
            const double east = chunk.planar.x() + offset.dot(water->east) * water->metersPerUnit;
            const double north = chunk.planar.y() + offset.dot(water->north) * water->metersPerUnit;
            const Vec3d world =
                placed(layer, frame, v, layer.vertexBedElevations()[std::size_t(v)]);
            const double wantEast = (world - origin).dot(water->east);
            const double wantNorth = (world - origin).dot(water->north);
            QVERIFY2(std::abs(east - wantEast) < 0.01 && std::abs(north - wantNorth) < 0.01,
                     qPrintable(QStringLiteral("vertex %1 in chunk %2: (%3, %4), want (%5, %6)")
                                    .arg(v)
                                    .arg(c)
                                    .arg(east, 0, 'f', 4)
                                    .arg(north, 0, 'f', 4)
                                    .arg(wantEast, 0, 'f', 4)
                                    .arg(wantNorth, 0, 'f', 4)));
            chunksOf[v].insert(int(c));
        }
    }
    const bool shared = std::any_of(chunksOf.begin(), chunksOf.end(),
                                    [](const auto &entry) { return entry.second.size() > 1; });
    QVERIFY2(shared, "no vertex is held by two chunks: the test proves nothing");
}

void TestSceneWater::theVerticesUploadChunkByChunk()
{
    // Long frames (2026-12-19): the water's vertex buffer is filled from each chunk's own
    // vertices at its place, with nothing copied by the pass (at 10M quads it first joined every
    // chunk into one ~960 MB vector on the GUI thread, most of a 2.1 s frame). The buffer holds
    // the chunks' vertices in order, as before.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // 60 km across in squares of 15 km, a gentle bed: several chunks (ripplesRunAcrossChunks),
    // every cell 1 m deep.
    WaterScene scene(
        grid(4, 4, 15000.0,
             [](double x, double y) { return kBaseHeight + 1e-3 * (x - kX0) + 5e-4 * (y - kY0); }),
        {std::vector<float>(32, 1.0f)});
    const auto water = buildWaterSnapshot(scene.layer, scene.frame, nullptr);
    QVERIFY(water);
    QVERIFY2(water->chunks.size() >= 2,
             qPrintable(QStringLiteral("%1 chunk: the test needs more").arg(water->chunks.size())));
    scene.water->setWater(water);
    scene.lookDown(30000.0, 30000.0, 120000.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    QVERIFY(!offscreen.drawOnce(scene.renderer, inputFor(scene.camera)).isNull());
    const WaterPass::Stats stats = scene.water->stats();
    QVERIFY2(stats.uploadedGeometry, "the first frame did not make the vertex buffer");

    // The buffer, read back, holds every chunk's vertices in order.
    QByteArray want;
    for (const WaterChunk &chunk : water->chunks)
        want.append(reinterpret_cast<const char *>(chunk.vertices.data()),
                    qsizetype(chunk.vertices.size() * sizeof(WaterVertex)));
    QRhi &rhi = *device.rhi;
    QRhiReadbackResult result;
    QRhiCommandBuffer *commands = nullptr;
    QCOMPARE(rhi.beginOffscreenFrame(&commands), QRhi::FrameOpSuccess);
    QRhiResourceUpdateBatch *batch = rhi.nextResourceUpdateBatch();
    batch->readBackBuffer(scene.water->verticesForTests(), 0, quint32(want.size()), &result);
    commands->resourceUpdate(batch);
    rhi.endOffscreenFrame();
    QCOMPARE(result.data.size(), want.size());
    QVERIFY2(result.data == want, "the vertex buffer is not the chunks' vertices in order");
    // And the pass copied none of it.
    QVERIFY2(stats.stagedBytes == 0,
             qPrintable(QStringLiteral("the pass copied %1 bytes to upload the vertices")
                            .arg(stats.stagedBytes)));
    scene.renderer.release();
}

void TestSceneWater::theVerticesUploadOverFrames()
{
    // Long frames Step 2 (2026-12-20): the water's vertices go up over frames, at most the upload
    // budget a frame (whole vertices, one at least), and the water draws only once all are up:
    // until then the frame shows no water. On Metal each frame's piece is in the buffer by the
    // end of its frame (Qt writes a static buffer's pieces at its first use otherwise: every
    // piece in the frame that first draws the water). At 10M quads the ~960 MB went up in one
    // frame.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const auto bed = [](double x, double y) {
        return kBaseHeight + 1e-3 * (x - kX0) + 5e-4 * (y - kY0);
    };
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const auto differing = [](const QImage &a, const QImage &b) {
        int n = 0;
        for (int y = 0; y < a.height(); ++y)
            for (int x = 0; x < a.width(); ++x)
                n += colorDistance(a.pixelColor(x, y), b.pixelColor(x, y)) > 2 ? 1 : 0;
        return n;
    };

    // The references: the water whole in one frame (the default budget), and no water.
    WaterScene reference(grid(4, 4, 15000.0, bed), {std::vector<float>(32, 1.0f)});
    reference.lookDown(30000.0, 30000.0, 120000.0);
    const GlobeRenderer::FrameInput input = inputFor(reference.camera);
    const QImage whole = offscreen.draw(reference.renderer, input);
    reference.water->setWater(nullptr);
    const QImage dry = offscreen.draw(reference.renderer, input);
    QVERIFY(!whole.isNull() && !dry.isNull());
    QVERIFY2(differing(whole, dry) > 1000, "the water adds nothing to the picture");
    reference.renderer.release();

    WaterScene scene(grid(4, 4, 15000.0, bed), {std::vector<float>(32, 1.0f)});
    scene.lookDown(30000.0, 30000.0, 120000.0);
    const auto water = buildWaterSnapshot(scene.layer, scene.frame, nullptr);
    QVERIFY(water);
    scene.water->setWater(water);
    QByteArray want; // every chunk's vertices in order
    for (const WaterChunk &chunk : water->chunks)
        want.append(reinterpret_cast<const char *>(chunk.vertices.data()),
                    qsizetype(chunk.vertices.size() * sizeof(WaterVertex)));
    constexpr qint64 kBudget = 16 * qint64(sizeof(WaterVertex)); // 16 vertices a frame
    scene.water->setUploadBudget(kBudget);
    QRhi &rhi = *device.rhi;
    // Metal with compute: the buffer is kept once and its contents can be read directly.
    const bool direct = rhi.backend() == QRhi::Metal && rhi.isFeatureSupported(QRhi::Compute);
    int frames = 0;
    qint64 uploaded = 0;
    WaterPass::Stats stats;
    do {
        const QImage shown = offscreen.drawOnce(scene.renderer, input);
        QVERIFY(!shown.isNull());
        stats = scene.water->stats();
        ++frames;
        if (stats.uploadedGeometry) {
            QVERIFY2(stats.uploadedBytes > 0 && stats.uploadedBytes <= kBudget,
                     qPrintable(QStringLiteral("frame %1 wrote %2 bytes of vertices (budget %3)")
                                    .arg(frames)
                                    .arg(stats.uploadedBytes)
                                    .arg(kBudget)));
            uploaded += stats.uploadedBytes;
        }
        if (stats.uploadsPending) {
            QVERIFY2(stats.triangles == 0, "the water drew before its vertices were all up");
            QCOMPARE(differing(shown, dry), 0);
        }
        if (direct && uploaded > 0)
            QVERIFY2(inMetalBuffer(scene.water->verticesForTests(), qsizetype(uploaded)) ==
                         want.left(qsizetype(uploaded)),
                     qPrintable(QStringLiteral("after frame %1 the first %2 bytes are not in the "
                                               "Metal buffer")
                                    .arg(frames)
                                    .arg(uploaded)));
    } while (stats.uploadsPending && frames < 200);
    QVERIFY2(!stats.uploadsPending, "the vertices were never all up");
    QCOMPARE(uploaded, qint64(want.size()));
    QVERIFY2(frames >= 3, "the budget sliced nothing");

    // All up: the water draws, as it does whole in one frame.
    const QImage shown = offscreen.drawOnce(scene.renderer, input);
    QVERIFY(scene.water->stats().triangles > 0);
    QCOMPARE(differing(shown, whole), 0);
    // And the buffer holds every chunk's vertices in order.
    QRhiReadbackResult result;
    QRhiCommandBuffer *commands = nullptr;
    QCOMPARE(rhi.beginOffscreenFrame(&commands), QRhi::FrameOpSuccess);
    QRhiResourceUpdateBatch *batch = rhi.nextResourceUpdateBatch();
    batch->readBackBuffer(scene.water->verticesForTests(), 0, quint32(want.size()), &result);
    commands->resourceUpdate(batch);
    rhi.endOffscreenFrame();
    QVERIFY2(result.data == want, "the vertex buffer is not the chunks' vertices in order");
    scene.renderer.release();
}

void TestSceneWater::theLevelsUploadOverFrames()
{
    // Long frames Step 2 (2026-12-20): a step's levels go up over frames into a second texture,
    // at most the upload budget a frame (whole rows, one at least), from the snapshot's own
    // memory; the step before stays shown until the new one is whole, then the two swap. A newer
    // step arriving part way starts over and is what ends up. Before the first step is whole no
    // water draws. At 10M vertices a step's 160 MB went up in one frame, copied twice first.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // 64 x 64 squares of 1 km: 4,225 vertices, three rows of levels; steps 0.5, 1 and 1.5 m deep.
    const std::size_t cells = 2 * 64 * 64;
    WaterScene scene(
        grid(64, 64, 1000.0,
             [](double x, double y) { return kBaseHeight + 1e-3 * (x - kX0) + 5e-4 * (y - kY0); }),
        {std::vector<float>(cells, 0.5f), std::vector<float>(cells, 1.0f),
         std::vector<float>(cells, 1.5f)});
    scene.lookDown(32000.0, 32000.0, 120000.0);
    std::vector<std::shared_ptr<const WaterLevelsSnapshot>> steps;
    for (int time = 0; time < 3; ++time) {
        scene.layer.setCurrentTimeIndex(time);
        steps.push_back(buildWaterLevels(scene.layer));
        QVERIFY(steps.back());
    }
    constexpr qint64 kRow = qint64(kWaterLevelsWidth) * 4 * qint64(sizeof(float));
    QCOMPARE(qint64(steps[0]->texels.size() * sizeof(float)), 3 * kRow);
    QVERIFY2(steps[0]->texels != steps[1]->texels && steps[1]->texels != steps[2]->texels,
             "the steps' levels are alike");
    const auto bytesOf = [](const std::shared_ptr<const WaterLevelsSnapshot> &step) {
        return QByteArray(reinterpret_cast<const char *>(step->texels.data()),
                          qsizetype(step->texels.size() * sizeof(float)));
    };
    QRhi &rhi = *device.rhi;
    const auto shownLevels = [&] {
        QRhiReadbackResult result;
        QRhiCommandBuffer *commands = nullptr;
        QRhiTexture *texture = scene.water->levelsForTests();
        if (!texture || rhi.beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess)
            return QByteArray();
        QRhiResourceUpdateBatch *batch = rhi.nextResourceUpdateBatch();
        batch->readBackTexture(QRhiReadbackDescription(texture), &result);
        commands->resourceUpdate(batch);
        rhi.endOffscreenFrame();
        return result.data;
    };
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    scene.water->setUploadBudget(kRow); // one row of levels a frame
    scene.water->setLevels(steps[0]);
    // One frame: within the budget, nothing copied by the pass.
    const auto frame = [&](int at) {
        QVERIFY(!offscreen.drawOnce(scene.renderer, input).isNull());
        const WaterPass::Stats &stats = scene.water->stats();
        QVERIFY2(stats.uploadedBytes <= kRow,
                 qPrintable(QStringLiteral("frame %1 wrote %2 bytes (budget %3)")
                                .arg(at)
                                .arg(stats.uploadedBytes)
                                .arg(kRow)));
        QVERIFY2(stats.stagedBytes == 0,
                 qPrintable(QStringLiteral("frame %1: the pass copied %2 bytes")
                                .arg(at)
                                .arg(stats.stagedBytes)));
    };

    // The first step (after the vertices): no water until it is whole.
    int frames = 0;
    do {
        frame(++frames);
        if (QTest::currentTestFailed())
            return;
        if (scene.water->stats().uploadsPending)
            QVERIFY2(scene.water->stats().triangles == 0,
                     "the water drew before its first step was whole");
    } while (scene.water->stats().uploadsPending && frames < 400);
    QVERIFY2(!scene.water->stats().uploadsPending, "the first step never became whole");
    QVERIFY(scene.water->stats().triangles > 0);
    QVERIFY2(shownLevels() == bytesOf(steps[0]), "the levels shown are not the first step's");

    // The second step: one frame in, the first still shown and the water still drawn.
    scene.water->setLevels(steps[1]);
    frame(1);
    if (QTest::currentTestFailed())
        return;
    QVERIFY2(scene.water->stats().uploadsPending && scene.water->stats().uploadedLevels,
             "the second step went up in one frame");
    QVERIFY2(scene.water->stats().triangles > 0, "the water stopped drawing for the second step");
    QVERIFY2(shownLevels() == bytesOf(steps[0]), "the first step left before the second was whole");

    // The third arrives before the second is whole: the first stays shown until the third is,
    // and what then shows is the third, no row of the second in it.
    scene.water->setLevels(steps[2]);
    frames = 0;
    do {
        frame(++frames);
        if (QTest::currentTestFailed())
            return;
        if (scene.water->stats().uploadsPending) {
            QVERIFY(scene.water->stats().triangles > 0);
            QVERIFY2(shownLevels() == bytesOf(steps[0]), "a step showed before it was whole");
        }
    } while (scene.water->stats().uploadsPending && frames < 400);
    QVERIFY2(!scene.water->stats().uploadsPending, "the third step never became whole");
    QVERIFY2(frames >= 3, "the budget sliced nothing");
    QVERIFY2(shownLevels() == bytesOf(steps[2]), "the levels shown are not the third step's");
    scene.renderer.release();
}

void TestSceneWater::aVertexOfWetCellsTakesTheirMeanLevel()
{
    SWMM2DResultsLayer layer;
    wetTheFirstSquare(layer);
    const auto levels = buildWaterLevels(layer);
    QVERIFY(levels);
    QCOMPARE(levels->vertexCount, 16);
    QCOMPARE(levels->wetCells, 2);
    QCOMPARE(levels->time, 0);
    QCOMPARE(levels->frameRevision, layer.frameRevision());
    // Whole rows of kWaterLevelsWidth RGBA texels.
    QCOMPARE(levels->texels.size(), std::size_t(kWaterLevelsWidth) * 4);

    const double level0 = cellLevel(layer, 0, 1.0); // {(0,0), (1,0), (1,1)}
    const double level1 = cellLevel(layer, 1, 2.0); // {(0,0), (1,1), (0,1)}
    const double mean = (level0 + level1) / 2.0;
    // (0, 0) and (1, 1) are corners of both wet cells; (1, 0) of cell 0 only, (0, 1) of cell 1.
    QVERIFY(std::abs(texel(*levels, vid(0, 0), 0) - (mean - bedOf(0, 0))) < 1e-4);
    QVERIFY(std::abs(texel(*levels, vid(1, 1), 0) - (mean - bedOf(1, 1))) < 1e-4);
    QVERIFY(std::abs(texel(*levels, vid(1, 0), 0) - (level0 - bedOf(1, 0))) < 1e-4);
    QVERIFY(std::abs(texel(*levels, vid(0, 1), 0) - (level1 - bedOf(0, 1))) < 1e-4);
    // The numbers: level0 = 20.8333 + 1, level1 = 20.6667 + 2, so (0, 0) stands 2.25 m deep.
    QVERIFY(std::abs(texel(*levels, vid(0, 0), 0) - 2.25f) < 1e-4);
}

void TestSceneWater::aRingVertexTakesTheHighestNeighborLevel()
{
    SWMM2DResultsLayer layer;
    wetTheFirstSquare(layer);
    const auto levels = buildWaterLevels(layer);
    QVERIFY(levels);
    const double level0 = cellLevel(layer, 0, 1.0);
    const double level1 = cellLevel(layer, 1, 2.0);
    const double mean = (level0 + level1) / 2.0;
    // (2, 1) shares a cell with (1, 0) (level0) and with (1, 1) (the mean): the higher, the
    // mean, below its bed (22.5 m): negative, so the shore falls inside the cells beside it.
    QVERIFY(mean > level0);
    QVERIFY(std::abs(texel(*levels, vid(2, 1), 0) - (mean - bedOf(2, 1))) < 1e-4);
    QVERIFY(texel(*levels, vid(2, 1), 0) < 0.0f);
    // (0, 2) shares a cell with (0, 1) only: level1.
    QVERIFY(std::abs(texel(*levels, vid(0, 2), 0) - (level1 - bedOf(0, 2))) < 1e-4);
    // (1, 2) shares cells with (0, 1) (level1) and (1, 1) (the mean): level1, the higher.
    QVERIFY(level1 > mean);
    QVERIFY(std::abs(texel(*levels, vid(1, 2), 0) - (level1 - bedOf(1, 2))) < 1e-4);
    // (2, 0) shares a cell with (1, 0) only; (2, 2) with (1, 1) only.
    QVERIFY(std::abs(texel(*levels, vid(2, 0), 0) - (level0 - bedOf(2, 0))) < 1e-4);
    QVERIFY(std::abs(texel(*levels, vid(2, 2), 0) - (mean - bedOf(2, 2))) < 1e-4);
}

void TestSceneWater::twoRingsOutThereIsNoWater()
{
    SWMM2DResultsLayer layer;
    wetTheFirstSquare(layer);
    const auto levels = buildWaterLevels(layer);
    QVERIFY(levels);
    std::set<int> leveled;
    for (int j = 0; j <= 3; ++j)
        for (int i = 0; i <= 3; ++i) {
            const bool near = i <= 2 && j <= 2;
            const float depth = texel(*levels, vid(i, j), 0);
            QVERIFY2(
                near == std::isfinite(depth),
                qPrintable(QStringLiteral("vertex (%1, %2): depth %3").arg(i).arg(j).arg(depth)));
            // The flag the shader reads in place of the NaN.
            QCOMPARE(texel(*levels, vid(i, j), 3), near ? 1.0f : 0.0f);
            if (near)
                leveled.insert(vid(i, j));
        }
    // The texels past the mesh's vertices are padding, with no water either.
    for (std::size_t t = 16; t < std::size_t(kWaterLevelsWidth); ++t)
        QVERIFY(!std::isfinite(levels->texels[t * 4]) && levels->texels[t * 4 + 3] == 0.0f);
    // The pass draws a triangle whose three corners have a depth: none of square (2, 2)'s.
    for (int c : {16, 17}) {
        const auto &corners = layer.cellVertexIndices()[std::size_t(c)];
        QVERIFY(!std::all_of(corners.begin(), corners.begin() + 3,
                             [&](int v) { return leveled.count(v) > 0; }));
    }
}

void TestSceneWater::theVelocityIsTheWetCellsMean()
{
    SWMM2DResultsLayer layer;
    wetTheFirstSquare(layer);
    // The layer keeps each display triangle's velocity in the scene's y-down axes: north is -vy.
    const auto &range = layer.cellTriRange();
    layer.m_sceneTris[range[0]].vx = 1.0f;
    layer.m_sceneTris[range[0]].vy = -2.0f; // 2 m/s north
    layer.m_sceneTris[range[1]].vx = 3.0f;
    layer.m_sceneTris[range[1]].vy = 4.0f; // 4 m/s south
    const auto levels = levelsWithTriangleVelocities(layer);
    QVERIFY(levels);
    // (0, 0): both cells; (1, 0): cell 0; (0, 1): cell 1; (2, 2): a ring vertex, still water.
    QVERIFY(std::abs(texel(*levels, vid(0, 0), 1) - 2.0f) < 1e-6);
    QVERIFY(std::abs(texel(*levels, vid(0, 0), 2) - (-1.0f)) < 1e-6);
    QVERIFY(std::abs(texel(*levels, vid(1, 0), 1) - 1.0f) < 1e-6);
    QVERIFY(std::abs(texel(*levels, vid(1, 0), 2) - 2.0f) < 1e-6);
    QVERIFY(std::abs(texel(*levels, vid(0, 1), 1) - 3.0f) < 1e-6);
    QVERIFY(std::abs(texel(*levels, vid(0, 1), 2) - (-4.0f)) < 1e-6);
    QCOMPARE(texel(*levels, vid(2, 2), 1), 0.0f);
    QCOMPARE(texel(*levels, vid(2, 2), 2), 0.0f);
}

void TestSceneWater::aStepChangesTheLevelsOnly()
{
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    wetTheFirstSquare(layer);
    const auto water = buildWaterSnapshot(layer, frame, nullptr);
    const auto first = buildWaterLevels(layer);
    QVERIFY(water && first);
    const quint64 geometry = layer.geomRevision();

    layer.setCurrentTimeIndex(1);
    QCOMPARE(layer.geomRevision(), geometry); // the static snapshot stands
    QCOMPARE(water->geomRevision, geometry);
    const auto second = buildWaterLevels(layer);
    QVERIFY(second);
    QVERIFY(second->revision != first->revision);
    QCOMPARE(second->time, 1);
    QCOMPARE(second->frameRevision, layer.frameRevision());
    QVERIFY(second->frameRevision != first->frameRevision);
    const double level0 = cellLevel(layer, 0, 0.5);
    const double level1 = cellLevel(layer, 1, 0.5);
    QVERIFY(std::abs(texel(*second, vid(0, 0), 0) - ((level0 + level1) / 2.0 - bedOf(0, 0))) <
            1e-4);
    // (0, 0): 2.25 m deep in frame 0, (21.3333 + 21.1667) / 2 - 20 = 1.25 m in frame 1.
    QVERIFY(std::abs(texel(*first, vid(0, 0), 0) - 2.25f) < 1e-4);
    QVERIFY(std::abs(texel(*second, vid(0, 0), 0) - 1.25f) < 1e-4);
}

void TestSceneWater::theRowIsListedAndSaved()
{
    using namespace OpenSWMM::Render;
    SWMM2DResultsLayer layer;
    WaterSurfaceSublayer *row = layer.waterSurfaceSublayer();
    QVERIFY(row);
    QCOMPARE(row->id(), QStringLiteral("results2d.waterSurface"));
    QVERIFY(layer.sublayers().contains(row));
    QVERIFY(layer.sublayerListed(row));
    QVERIFY(row->isVisible());
    QCOMPARE(row->opacity(), 1.0);

    // An edit repaints the layer, so a shown 3D view hears it.
    QSignalSpy repaint(&layer, &OpenSWMMVisLayer::repaintRequested);
    row->waterStyle()->setWaves(0.5);
    QCOMPARE(repaint.count(), 1);

    // Saved with the layer's rows and loaded by id.
    row->setOpacity(0.7);
    row->waterStyle()->setWaterType(WaterSurfaceStyle::Floodwater);
    row->waterStyle()->setGlint(0.3);
    const QJsonObject saved = ISublayerHost::saveSublayersToJson(layer);
    bool found = false;
    for (const QJsonValue &value : saved.value(QStringLiteral("sublayers")).toArray())
        found = found || value.toObject().value(QStringLiteral("id")).toString() == row->id();
    QVERIFY(found);
    SWMM2DResultsLayer loaded;
    ISublayerHost::loadSublayersFromJson(loaded, saved);
    QCOMPARE(loaded.waterSurfaceSublayer()->opacity(), 0.7);
    QCOMPARE(loaded.waterSurfaceSublayer()->waterStyle()->waterType(),
             WaterSurfaceStyle::Floodwater);
    QCOMPARE(loaded.waterSurfaceSublayer()->waterStyle()->glint(), 0.3);

    // A project saved before the row existed keeps its defaults: shown, River.
    QJsonArray older;
    for (const QJsonValue &value : saved.value(QStringLiteral("sublayers")).toArray())
        if (value.toObject().value(QStringLiteral("id")).toString() != row->id())
            older.append(value);
    QJsonObject before = saved;
    before.insert(QStringLiteral("sublayers"), older);
    SWMM2DResultsLayer old;
    ISublayerHost::loadSublayersFromJson(old, before);
    QVERIFY(old.waterSurfaceSublayer()->isVisible());
    QCOMPARE(old.waterSurfaceSublayer()->opacity(), 1.0);
    QCOMPARE(old.waterSurfaceSublayer()->waterStyle()->waterType(), WaterSurfaceStyle::River);
    QVERIFY(old.sublayers().contains(old.waterSurfaceSublayer()));
}

void TestSceneWater::theRowDrawsNothingIn2D()
{
    class Renderer : public SWMM2DResultsQSGRenderer
    {
    public:
        QSGNode *sync(QSGNode *old) { return updatePaintNode(old, nullptr); }
    };
    SWMM2DResultsLayer layer;
    wetTheFirstSquare(layer);
    // The flat depth fill (the bands are built on a worker).
    layer.contourBandSublayer()->setVisible(false);
    layer.cellDepthFillSublayer()->setVisible(true);
    const QRectF box = layer.m_sceneBBox;
    const MapExtent extent(box.left(), -box.bottom(), box.right(), -box.top());
    // Every node and every vertex the 2D renderer builds.
    const auto drawn = [&] {
        Renderer renderer;
        renderer.setWidth(400);
        renderer.setHeight(400);
        renderer.setMapExtent(extent);
        renderer.setLayer(&layer);
        std::unique_ptr<QSGNode> root(renderer.sync(nullptr));
        std::pair<int, int> count{0, 0};
        QVector<QSGNode *> pending{root.get()};
        for (qsizetype n = 0; n < pending.size(); ++n) {
            ++count.first;
            for (auto *c = pending[n]->firstChild(); c; c = c->nextSibling())
                pending.append(c);
            if (pending[n]->type() == QSGNode::GeometryNodeType)
                if (const auto *g = static_cast<QSGGeometryNode *>(pending[n])->geometry())
                    count.second += g->vertexCount();
        }
        return count;
    };
    QVERIFY(layer.waterSurfaceSublayer()->isVisible());
    const auto withRow = drawn();
    QVERIFY(withRow.second > 0); // the depth fill draws the wet cells
    layer.waterSurfaceSublayer()->setVisible(false);
    const auto withoutRow = drawn();
    QCOMPARE(withRow, withoutRow);
}

void TestSceneWater::theStyleDialogEditsTheRow()
{
    // Owner 2026-12-08 ("the Water Surface (3D) symbology should have the specialized editors as
    // is available for the other layers. Colors should have color pickers etc."): the page holds
    // a dedicated editor per setting, no generic property grid: a combo for the water type, color
    // buttons for the colors, spin boxes with the style's bounds and units, check boxes. Each
    // writes the style and follows it.
    using OpenSWMM::Render::WaterSurfaceStyle;
    using openswmmvis::ui::ColorButton;
    SWMM2DResultsLayer layer;
    wetTheFirstSquare(layer);
    WaterSurfaceStyle *style = layer.waterSurfaceSublayer()->waterStyle();
    openswmmvis::ui::Swmm2DResultsStylePanel panel(&layer);
    const QString id = layer.waterSurfaceSublayer()->id();
    QVERIFY(panel.focusResult(id));
    const auto *tree = panel.findChild<QTreeView *>(QStringLiteral("additionalResultList"));
    QVERIFY(tree);
    QCOMPARE(tree->currentIndex().data(Qt::UserRole).toString(), id);
    QVERIFY2(!panel.findChild<QTreeView *>(QStringLiteral("waterSurfaceProperties")),
             "the page still holds the generic property grid");

    // The water type: the presets by name; a preset writes its colors, which the buttons show.
    auto *type = panel.findChild<QComboBox *>(QStringLiteral("waterType"));
    QVERIFY(type);
    QStringList types;
    for (int i = 0; i < type->count(); ++i)
        types << type->itemText(i);
    QCOMPARE(types, (QStringList{QStringLiteral("River"), QStringLiteral("Clear"),
                                 QStringLiteral("Floodwater"), QStringLiteral("Custom")}));
    auto *shallow = panel.findChild<ColorButton *>(QStringLiteral("waterShallowColor"));
    auto *deep = panel.findChild<ColorButton *>(QStringLiteral("waterDeepColor"));
    auto *edgeColor = panel.findChild<ColorButton *>(QStringLiteral("waterEdgeColor"));
    QVERIFY(shallow && deep && edgeColor);
    QCOMPARE(shallow->color(), style->shallowColor());
    QCOMPARE(deep->color(), style->deepColor());
    QCOMPARE(edgeColor->color(), style->edgeColor());
    type->setCurrentIndex(type->findText(QStringLiteral("Floodwater")));
    QCOMPARE(style->waterType(), WaterSurfaceStyle::Floodwater);
    QCOMPARE(shallow->color(), style->shallowColor());
    QCOMPARE(deep->color(), style->deepColor());
    // A color of its own makes the water Custom, and the combo says so.
    shallow->setColor(QColor(10, 200, 120));
    QCOMPARE(style->shallowColor(), QColor(10, 200, 120));
    QCOMPARE(style->waterType(), WaterSurfaceStyle::Custom);
    QCOMPARE(type->currentText(), QStringLiteral("Custom"));
    deep->setColor(QColor(5, 30, 60));
    QCOMPARE(style->deepColor(), QColor(5, 30, 60));
    edgeColor->setColor(QColor(200, 40, 40));
    QCOMPARE(style->edgeColor(), QColor(200, 40, 40));
    style->setEdgeColor(QColor(30, 30, 30));
    QCOMPARE(edgeColor->color(), QColor(30, 30, 30));

    // Numbers: the style's bounds and units; an edit writes the style, the style moves the box.
    struct Number {
        const char *name;
        double lo;
        double hi;
        const char *suffix;
        double scale; // shown = value x scale
        double (WaterSurfaceStyle::*get)() const;
        void (WaterSurfaceStyle::*set)(double);
    };
    const Number numbers[] = {
        {"waterClarity", 0.05, 20.0, " m", 1.0, &WaterSurfaceStyle::clarity,
         &WaterSurfaceStyle::setClarity},
        {"waterWaves", 0.0, 2.0, "", 1.0, &WaterSurfaceStyle::waves, &WaterSurfaceStyle::setWaves},
        {"waterGlint", 0.0, 2.0, "", 1.0, &WaterSurfaceStyle::glint, &WaterSurfaceStyle::setGlint},
        {"waterShorelineWidth", 0.0, 1.0, " m", 1.0, &WaterSurfaceStyle::shorelineWidth,
         &WaterSurfaceStyle::setShorelineWidth},
        {"waterMinimumDepth", 0.0, 10.0, " m", 1.0, &WaterSurfaceStyle::minimumDepth,
         &WaterSurfaceStyle::setMinimumDepth},
        {"waterEdgeWidth", 0.0, 8.0, " px", 1.0, &WaterSurfaceStyle::edgeWidth,
         &WaterSurfaceStyle::setEdgeWidth},
        {"waterMinimumOpacity", 0.0, 100.0, " %", 100.0, &WaterSurfaceStyle::minimumOpacity,
         &WaterSurfaceStyle::setMinimumOpacity},
    };
    for (const Number &n : numbers) {
        auto *spin = panel.findChild<QDoubleSpinBox *>(QString::fromLatin1(n.name));
        QVERIFY2(spin, n.name);
        QCOMPARE(spin->minimum(), n.lo);
        QCOMPARE(spin->maximum(), n.hi);
        QCOMPARE(spin->suffix(), QString::fromLatin1(n.suffix));
        // Within half the box's last decimal.
        const double step = 0.5 * std::pow(10.0, -spin->decimals()) + 1e-9;
        QVERIFY2(std::abs(spin->value() - (style->*n.get)() * n.scale) <= step, n.name);
        spin->setValue(n.lo + 0.25 * (n.hi - n.lo));
        QVERIFY2(std::abs((style->*n.get)() - spin->value() / n.scale) < 1e-9, n.name);
        const double half = n.lo + 0.5 * (n.hi - n.lo);
        (style->*n.set)(half / n.scale);
        QVERIFY2(std::abs(spin->value() - half) <= step, n.name);
    }

    // Switches.
    struct Switch {
        const char *name;
        bool (WaterSurfaceStyle::*get)() const;
        void (WaterSurfaceStyle::*set)(bool);
    };
    const Switch switches[] = {
        {"waterShoreline", &WaterSurfaceStyle::shoreline, &WaterSurfaceStyle::setShoreline},
        {"waterAnimate", &WaterSurfaceStyle::animate, &WaterSurfaceStyle::setAnimate},
        {"waterDrawOverTerrain", &WaterSurfaceStyle::drawOverTerrain,
         &WaterSurfaceStyle::setDrawOverTerrain},
    };
    for (const Switch &w : switches) {
        auto *box = panel.findChild<QCheckBox *>(QString::fromLatin1(w.name));
        QVERIFY2(box, w.name);
        QCOMPARE(box->isChecked(), (style->*w.get)());
        box->setChecked(!box->isChecked());
        QCOMPARE((style->*w.get)(), box->isChecked());
        (style->*w.set)(!(style->*w.get)());
        QCOMPARE(box->isChecked(), (style->*w.get)());
    }

    // The foam's width matters only with the foam.
    auto *foamWidth = panel.findChild<QDoubleSpinBox *>(QStringLiteral("waterShorelineWidth"));
    style->setShoreline(false);
    QVERIFY(!foamWidth->isEnabled());
    style->setShoreline(true);
    QVERIFY(foamWidth->isEnabled());
}

void TestSceneWater::deeperWaterIsBluerAndDarker()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // 9 x 3 squares of 10 m on a flat bed: columns 0-2 0.5 m deep, 3-5 2 m, 6-8 dry.
    std::vector<float> depths(54, 0.0f);
    for (int c = 0; c < 54; ++c) {
        const int column = (c / 2) % 9;
        depths[std::size_t(c)] = column < 3 ? 0.5f : column < 6 ? 2.0f : 0.0f;
    }
    WaterScene scene(grid(9, 3, kSpacing, flatBed), {depths});
    scene.lookDown(45.0, 15.0, 140.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    // A point inside square (i, 1), off its diagonal.
    const auto at = [&](int i) {
        return pixelOf(scene.camera,
                       worldAt(scene.frame, (i + 0.7) * kSpacing, 1.3 * kSpacing, kBaseHeight));
    };
    const QPoint shallowAt = at(1), deepAt = at(4), dryAt = at(8);
    QVERIFY(QRect(0, 0, 400, 300).contains(dryAt) && QRect(0, 0, 400, 300).contains(shallowAt));

    const QImage river = offscreen.draw(scene.renderer, input);
    QVERIFY(!river.isNull());
    river.save(outputDir() + QStringLiteral("/depth_river.png"));
    scene.water->setWater(nullptr);
    const QImage bare = offscreen.draw(scene.renderer, input);
    bare.save(outputDir() + QStringLiteral("/depth_bare.png"));
    scene.showWater();

    const QColor bed = bare.pixelColor(dryAt);
    const QColor shallow = river.pixelColor(shallowAt);
    const QColor deep = river.pixelColor(deepAt);
    const auto report = [&] {
        return QStringLiteral("bed %1, 0.5 m %2, 2 m %3")
            .arg(bed.name(), shallow.name(), deep.name());
    };
    // Two rings from the water nothing is drawn (column 7 reaches a vertex two rings out, x = 80);
    // over it, the water shows.
    QCOMPARE(river.pixelColor(dryAt), bed);
    QCOMPARE(river.pixelColor(at(7)), bare.pixelColor(at(7)));
    QVERIFY2(colorDistance(shallow, bare.pixelColor(shallowAt)) >= 10, qPrintable(report()));
    // River: bluer than the gray bed, and darker with depth.
    QVERIFY2(deep.blue() - deep.red() > bed.blue() - bed.red() + 10, qPrintable(report()));
    QVERIFY2(luminance(deep) < luminance(shallow) - 10, qPrintable(report()));

    // Floodwater is brown: red over blue where River is blue over red.
    scene.water->setLook(lookOf(OpenSWMM::Render::WaterSurfaceStyle::Floodwater));
    const QImage flood = offscreen.draw(scene.renderer, input);
    flood.save(outputDir() + QStringLiteral("/depth_floodwater.png"));
    const QColor brown = flood.pixelColor(deepAt);
    QVERIFY2(brown.red() > brown.blue() + 10, qPrintable(brown.name()));
    QVERIFY2(deep.blue() > deep.red() + 10, qPrintable(deep.name()));

    // The row's opacity scales the water: none shows at 0.
    WaterLook clear = lookOf(OpenSWMM::Render::WaterSurfaceStyle::River);
    clear.opacity = 0.0;
    scene.water->setLook(clear);
    const QImage none = offscreen.draw(scene.renderer, input);
    QCOMPARE(none.pixelColor(shallowAt), bare.pixelColor(shallowAt));
    QCOMPARE(none.pixelColor(deepAt), bare.pixelColor(deepAt));
    // At 0.5, half way between the bare bed and the water over it.
    clear.opacity = 0.5;
    scene.water->setLook(clear);
    const QImage half = offscreen.draw(scene.renderer, input);
    for (const QPoint &p : {shallowAt, deepAt}) {
        const QColor h = half.pixelColor(p), w = river.pixelColor(p), b = bare.pixelColor(p);
        QVERIFY2(
            std::abs(2 * h.red() - w.red() - b.red()) <= 3 &&
                std::abs(2 * h.green() - w.green() - b.green()) <= 3 &&
                std::abs(2 * h.blue() - w.blue() - b.blue()) <= 3,
            qPrintable(
                QStringLiteral("half %1, water %2, bare %3").arg(h.name(), w.name(), b.name())));
    }
}

void TestSceneWater::theShoreFallsWhereTheLevelMeetsTheBed()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // 6 x 2 squares of 10 m, the bed rising 0.1 m/m to the east; columns 0-2 stand under one
    // level, 23.5 m, the bed's height at x = 35 m: the middle of the dry column 3.
    constexpr double kLevel = 23.5;
    const auto eastSlope = [](double x, double) { return kBaseHeight + 0.1 * (x - kX0); };
    std::vector<float> depths(24, 0.0f);
    for (int c = 0; c < 24; ++c) {
        const int column = (c / 2) % 6;
        // The corners' mean x: {i, i+1, i+1} for the first triangle, {i, i+1, i} the second.
        const double meanX = (3.0 * column + (c % 2 == 0 ? 2.0 : 1.0)) / 3.0 * kSpacing;
        if (column < 3)
            depths[std::size_t(c)] = float(kLevel - (kBaseHeight + 0.1 * meanX));
    }
    WaterScene scene(grid(6, 2, kSpacing, eastSlope), {depths});
    // Deep blue that hides the bed within centimeters, flat and without glint or foam; drawn
    // down to no depth at all (R37: the default minimum depth would end it 0.5 m sooner) and
    // without the edge line.
    WaterLook look;
    look.shallow = look.deep = QColor(0, 0, 255);
    look.clarity = 0.05;
    look.waves = 0.0;
    look.glint = 0.0;
    look.shoreline = false;
    look.minimumDepth = 0.0;
    look.edgeWidth = 0.0;
    scene.water->setLook(look);
    scene.lookDown(35.0, 10.0, 30.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    // Over the cells, and over nothing: the bed's depth test is not what ends the water.
    for (const bool cells : {true, false}) {
        if (!cells)
            scene.mesh->setMesh(nullptr);
        scene.showWater();
        const QImage wet = offscreen.draw(scene.renderer, input);
        QVERIFY(!wet.isNull());
        wet.save(outputDir() + (cells ? QStringLiteral("/shore_wet.png")
                                      : QStringLiteral("/shore_wet_nocells.png")));
        scene.water->setWater(nullptr);
        const QImage bare = offscreen.draw(scene.renderer, input);
        bare.save(outputDir() + (cells ? QStringLiteral("/shore_bare.png")
                                       : QStringLiteral("/shore_bare_nocells.png")));

        for (const double y : {5.0, 15.0}) {
            const QPoint shore = pixelOf(scene.camera, worldAt(scene.frame, 35.0, y, kLevel));
            const int from = pixelOf(scene.camera, worldAt(scene.frame, 25.0, y, kLevel)).x();
            const int to = pixelOf(scene.camera, worldAt(scene.frame, 45.0, y, kLevel)).x();
            QVERIFY(from >= 0 && to < 400 && from < shore.x() && shore.x() < to);
            int last = -1;
            for (int x = from; x <= to; ++x)
                if (std::abs(wet.pixelColor(x, shore.y()).blue() -
                             bare.pixelColor(x, shore.y()).blue()) >= 3)
                    last = x;
            QVERIFY2(
                std::abs(last + 0.5 - (shore.x() + 0.5)) <= 1.5,
                qPrintable(QStringLiteral("y %1 m: the water ends at pixel %2, the shore is at %3")
                               .arg(y)
                               .arg(last)
                               .arg(shore.x())));
        }
    }
}

void TestSceneWater::theSunMirroredIntoTheEyeGlints()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // A pool: 9 x 9 squares of 10 m, flat, 1 m deep everywhere; a mirror (no waves).
    WaterScene scene(grid(9, 9, kSpacing, flatBed), {std::vector<float>(162, 1.0f)});
    WaterLook look;
    look.waves = 0.0;
    look.shoreline = false;
    scene.water->setLook(look);
    // Looking north 30 degrees down at the pool's middle: the view ray mirrors 30 degrees up.
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    scene.camera.lookAt(worldAt(scene.frame, 45.0, 45.0, kBaseHeight + 1.0), 60.0, 0.0, 60.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    input.sunAltitude = 30.0;
    input.sunAzimuth = 0.0;
    const QImage mirrored = offscreen.draw(scene.renderer, input);
    QVERIFY(!mirrored.isNull());
    mirrored.save(outputDir() + QStringLiteral("/glint_mirrored.png"));
    input.sunAzimuth = 180.0;
    const QImage behind = offscreen.draw(scene.renderer, input);
    behind.save(outputDir() + QStringLiteral("/glint_behind.png"));
    const QPoint center(200, 150);
    QVERIFY2(
        luminance(mirrored.pixelColor(center)) > luminance(behind.pixelColor(center)) + 40,
        qPrintable(QStringLiteral("sun ahead %1, behind %2")
                       .arg(mirrored.pixelColor(center).name(), behind.pixelColor(center).name())));
    // For review: the same view with the default ripples and the sun ahead.
    scene.water->setLook(WaterLook());
    input.sunAzimuth = 0.0;
    offscreen.draw(scene.renderer, input).save(outputDir() + QStringLiteral("/glint_rippled.png"));
}

void TestSceneWater::brightnessScalesTheSunlitWater()
{
    // R38 (owner 2026-12-08: the sun's brightness): with the hillshade on, still, opaque water
    // seen from straight above (Fresnel 0.02, the rest its lit body) gains 0.3 x 0.98 of its body
    // color at 130 %; with the hillshade off the sun lights nothing, and the brightness changes
    // nothing. The glint is the sun's mirror image, left as it is.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(4, 3, kSpacing, flatBed), {std::vector<float>(24, 1.0f)});
    const QColor body(100, 60, 30);
    WaterLook look = flatLook(body);
    look.minimumOpacity = 1.0;
    scene.water->setLook(look);
    scene.lookDown(20.0, 15.0, 30.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const QPoint at = pixelOf(scene.camera, worldAt(scene.frame, 20.0, 15.0, kBaseHeight + 1.0));
    const auto colorUnder = [&](bool hillshade, double brightness) {
        GlobeRenderer::FrameInput input = inputFor(scene.camera);
        input.hillshade = hillshade;
        input.sunBrightness = brightness;
        const QImage image = offscreen.draw(scene.renderer, input);
        image.save(outputDir() + QStringLiteral("/brightness_%1_%2.png")
                                     .arg(hillshade)
                                     .arg(int(std::lround(brightness * 100.0))));
        return image.pixelColor(at);
    };
    const QColor lit = colorUnder(true, 1.0);
    const QColor bright = colorUnder(true, 1.3);
    const QString report =
        QStringLiteral("at 100 % %1, at 130 % %2").arg(lit.name(), bright.name());
    QVERIFY2(std::abs(bright.red() - lit.red() - 0.3 * 0.98 * body.red()) <= 3.0,
             qPrintable(report));
    QVERIFY2(std::abs(bright.green() - lit.green() - 0.3 * 0.98 * body.green()) <= 3.0,
             qPrintable(report));
    const QColor unlit = colorUnder(false, 1.0);
    const QColor unlitBright = colorUnder(false, 1.3);
    QVERIFY2(colorDistance(unlitBright, unlit) <= 2,
             qPrintable(QStringLiteral("hillshade off: %1 at 130 %, %2 at 100 %")
                            .arg(unlitBright.name(), unlit.name())));
}

void TestSceneWater::theWavesMoveOnlyWhenOn()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    std::vector<float> depths(54, 1.0f);
    WaterScene scene(grid(9, 3, kSpacing, flatBed), {depths});
    scene.lookDown(45.0, 15.0, 60.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    input.hillshade = true; // the sun lights the ripples
    const auto differing = [](const QImage &a, const QImage &b) {
        int n = 0;
        for (int y = 0; y < a.height(); ++y)
            for (int x = 0; x < a.width(); ++x)
                n += colorDistance(a.pixelColor(x, y), b.pixelColor(x, y)) > 2 ? 1 : 0;
        return n;
    };

    WaterLook mirror;
    mirror.waves = 0.0;
    scene.water->setLook(mirror);
    scene.water->setTime(0.0);
    const QImage still0 = offscreen.draw(scene.renderer, input);
    scene.water->setTime(1.7);
    const QImage still1 = offscreen.draw(scene.renderer, input);
    QVERIFY(!still0.isNull() && !still1.isNull());
    QCOMPARE(differing(still0, still1), 0);

    scene.water->setLook(WaterLook());
    scene.water->setTime(0.0);
    const QImage waves0 = offscreen.draw(scene.renderer, input);
    scene.water->setTime(1.7);
    const QImage waves1 = offscreen.draw(scene.renderer, input);
    waves0.save(outputDir() + QStringLiteral("/waves_t0.png"));
    waves1.save(outputDir() + QStringLiteral("/waves_t1.7.png"));
    still0.save(outputDir() + QStringLiteral("/waves_mirror.png"));
    QVERIFY2(differing(waves0, still0) > 1000,
             qPrintable(QStringLiteral("%1 pixels rippled").arg(differing(waves0, still0))));
    QVERIFY2(differing(waves0, waves1) > 1000,
             qPrintable(QStringLiteral("%1 pixels moved").arg(differing(waves0, waves1))));

    // A current of 1 m/s east carries them: the same time draws other ripples.
    for (int c = 0; c < scene.layer.cellCount(); ++c)
        scene.layer.m_sceneTris[scene.layer.cellTriRange()[std::size_t(c)]].vx = 1.0f;
    scene.water->setLevels(levelsWithTriangleVelocities(scene.layer));
    const QImage flowing = offscreen.draw(scene.renderer, input);
    flowing.save(outputDir() + QStringLiteral("/waves_t1.7_flowing.png"));
    QVERIFY2(differing(flowing, waves1) > 1000,
             qPrintable(QStringLiteral("%1 pixels carried").arg(differing(flowing, waves1))));
}

void TestSceneWater::theSurfaceRisesByTheDepthTimesTheRelief()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // The 9 x 9 pool, 1 m deep, under a relief exaggerated 3 times: the bed stays at the base
    // height and the water's far edge stands 3 m over the bed's.
    WaterScene scene(grid(9, 9, kSpacing, flatBed), {std::vector<float>(162, 1.0f)});
    HeightField tall;
    tall.setRelief(3.0, kBaseHeight);
    scene.mesh->setMesh(buildMeshSnapshot(scene.layer, scene.frame, &tall));
    scene.water->setWater(buildWaterSnapshot(scene.layer, scene.frame, &tall));
    // Opaque red water, flat, without sun or foam.
    WaterLook look;
    look.shallow = look.deep = QColor(255, 0, 0);
    look.clarity = 0.05;
    look.waves = 0.0;
    look.glint = 0.0;
    look.shoreline = false;
    scene.water->setLook(look);
    // Looking north, 10 degrees down, across the pool to its north edge.
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    scene.camera.lookAt(worldAt(scene.frame, 45.0, 45.0, kBaseHeight), 60.0, 0.0, 80.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    const QImage wet = offscreen.draw(scene.renderer, input);
    QVERIFY(!wet.isNull());
    wet.save(outputDir() + QStringLiteral("/rise_wet.png"));
    scene.water->setWater(nullptr);
    const QImage bare = offscreen.draw(scene.renderer, input);
    bare.save(outputDir() + QStringLiteral("/rise_bare.png"));

    const QPoint surface =
        pixelOf(scene.camera, worldAt(scene.frame, 45.0, 90.0, kBaseHeight + 3.0));
    const QPoint bed = pixelOf(scene.camera, worldAt(scene.frame, 45.0, 90.0, kBaseHeight));
    // The two edges are apart: 1 m of rise (no exaggeration) would fall 2 px or more off either.
    QVERIFY2(bed.y() - surface.y() >= 6,
             qPrintable(QStringLiteral("surface %1, bed %2").arg(surface.y()).arg(bed.y())));
    int top = -1;
    for (int y = 0; y < wet.height() && top < 0; ++y)
        if (std::abs(wet.pixelColor(surface.x(), y).red() -
                     bare.pixelColor(surface.x(), y).red()) >= 10)
            top = y;
    QVERIFY2(
        std::abs(top - surface.y()) <= 1.5,
        qPrintable(QStringLiteral("the water's top at row %1; the surface's edge %2, the bed's %3")
                       .arg(top)
                       .arg(surface.y())
                       .arg(bed.y())));
}

void TestSceneWater::grazingWaterMirrorsTheSky()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // Opaque red water: what is not red is the sky it mirrors, more of it the lower the view.
    WaterScene scene(grid(9, 9, kSpacing, flatBed), {std::vector<float>(162, 1.0f)});
    WaterLook look;
    look.shallow = look.deep = QColor(255, 0, 0);
    look.clarity = 0.05;
    look.waves = 0.0;
    look.glint = 0.0;
    look.shoreline = false;
    scene.water->setLook(look);
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    scene.camera.lookAt(worldAt(scene.frame, 45.0, 45.0, kBaseHeight + 1.0), 60.0, 0.0, 80.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const QImage image = offscreen.draw(scene.renderer, inputFor(scene.camera));
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/fresnel.png"));
    // About 12 degrees down near, 4 far.
    const QColor nearby = image.pixelColor(
        pixelOf(scene.camera, worldAt(scene.frame, 45.0, 20.0, kBaseHeight + 1.0)));
    const QColor far = image.pixelColor(
        pixelOf(scene.camera, worldAt(scene.frame, 45.0, 85.0, kBaseHeight + 1.0)));
    QVERIFY2(far.blue() > nearby.blue() + 30 && far.red() < nearby.red() - 30,
             qPrintable(QStringLiteral("near %1, far %2").arg(nearby.name(), far.name())));
}

namespace
{
/*! \brief The luminance's standard deviation over \p area of \p image. */
double luminanceSpread(const QImage &image, const QRect &area)
{
    double sum = 0.0, squares = 0.0;
    int n = 0;
    for (int y = area.top(); y <= area.bottom(); ++y)
        for (int x = area.left(); x <= area.right(); ++x, ++n) {
            const double l = luminance(image.pixelColor(x, y));
            sum += l;
            squares += l * l;
        }
    const double mean = sum / std::max(1, n);
    return std::sqrt(std::max(0.0, squares / std::max(1, n) - mean * mean));
}

/*! \brief Pixels of \p area whose colors differ by more than 2 between the images. */
int differingIn(const QImage &a, const QImage &b, const QRect &area)
{
    int n = 0;
    for (int y = area.top(); y <= area.bottom(); ++y)
        for (int x = area.left(); x <= area.right(); ++x)
            n += colorDistance(a.pixelColor(x, y), b.pixelColor(x, y)) > 2 ? 1 : 0;
    return n;
}

/*! \brief The mean luminance over \p area. */
double meanLuminance(const QImage &image, const QRect &area)
{
    double sum = 0.0;
    int n = 0;
    for (int y = area.top(); y <= area.bottom(); ++y)
        for (int x = area.left(); x <= area.right(); ++x, ++n)
            sum += luminance(image.pixelColor(x, y));
    return sum / std::max(1, n);
}

/*! \brief Every cell of \p scene flows east at \p speed m/s (the levels are rebuilt). */
void flowEast(WaterScene &scene, float speed)
{
    for (int c = 0; c < scene.layer.cellCount(); ++c)
        scene.layer.m_sceneTris[scene.layer.cellTriRange()[std::size_t(c)]].vx = speed;
    scene.water->setLevels(levelsWithTriangleVelocities(scene.layer));
}
} // namespace

void TestSceneWater::farWaterKeepsItsTexture()
{
    // Owner 2026-12-09 ("I have to zoom in quite a bit to see the wave"; true-size waves kept):
    // the ripples fade under three pixels, so a far view was one flat color. The wind's gusts,
    // patches tens of meters wide drifting downwind, scale the ripples and mark the body, so a far
    // view keeps a texture that moves; a mirror (waves 0) stays flat and still.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // A 300 m pool, 1 m deep, seen from 1.5 km: a pixel is about 3.6 m, every ripple under it.
    WaterScene scene(grid(30, 30, kSpacing, flatBed), {std::vector<float>(1800, 1.0f)});
    scene.lookDown(150.0, 150.0, 1500.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    input.hillshade = true;
    const QPoint a = pixelOf(scene.camera, worldAt(scene.frame, 30.0, 30.0, kBaseHeight));
    const QPoint b = pixelOf(scene.camera, worldAt(scene.frame, 270.0, 270.0, kBaseHeight));
    const QRect pool = QRect(a, b).normalized().adjusted(2, 2, -2, -2);
    QVERIFY2(pool.width() > 30 && pool.height() > 30,
             qPrintable(QStringLiteral("pool %1 x %2").arg(pool.width()).arg(pool.height())));

    WaterLook mirror;
    mirror.waves = 0.0;
    scene.water->setLook(mirror);
    scene.water->setTime(0.0);
    const QImage flat = offscreen.draw(scene.renderer, input);
    QVERIFY(!flat.isNull());
    scene.water->setLook(WaterLook());
    const QImage far0 = offscreen.draw(scene.renderer, input);
    scene.water->setTime(20.0);
    const QImage far20 = offscreen.draw(scene.renderer, input);
    flat.save(outputDir() + QStringLiteral("/far_mirror.png"));
    far0.save(outputDir() + QStringLiteral("/far_t0.png"));
    far20.save(outputDir() + QStringLiteral("/far_t20.png"));
    const double still = luminanceSpread(flat, pool);
    const double textured = luminanceSpread(far0, pool);
    QVERIFY2(still < 1.0, qPrintable(QStringLiteral("mirror spread %1").arg(still)));
    // Seen from straight above, only the body's shade shows the patches (no glitter, the zenith
    // mirrored): a few percent of a dark body, so a 2-step spread is a visible texture here.
    QVERIFY2(textured > 2.0, qPrintable(QStringLiteral("far spread %1").arg(textured)));
    // The wind carries the patches: 20 s move them about 20 m, five pixels.
    const int moved = differingIn(far0, far20, pool);
    QVERIFY2(
        moved > pool.width() * pool.height() / 4,
        qPrintable(
            QStringLiteral("%1 of %2 pixels moved").arg(moved).arg(pool.width() * pool.height())));
}

void TestSceneWater::roughWaterReflectsLessSkyAtGrazing()
{
    // The ripples a pixel cannot resolve are a distribution of slopes: a rough surface shades and
    // masks itself, so at a grazing view it mirrors less sky than a flat one (and shows more of
    // its body). Opaque red water: what is not red is the sky.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(30, 30, kSpacing, flatBed), {std::vector<float>(1800, 1.0f)});
    WaterLook look;
    look.shallow = look.deep = QColor(255, 0, 0);
    look.clarity = 0.05;
    look.waves = 0.0;
    look.glint = 0.0;
    look.shoreline = false;
    look.edgeWidth = 0.0;
    scene.water->setLook(look);
    // 600 m from the pool's middle, 8 degrees over the water: the far end is a grazing view.
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    scene.camera.lookAt(worldAt(scene.frame, 150.0, 150.0, kBaseHeight + 1.0), 600.0, 0.0, 82.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    input.sunAzimuth = 180.0; // behind the eye: no glow in the mirrored sky
    const QPoint far = pixelOf(scene.camera, worldAt(scene.frame, 150.0, 260.0, kBaseHeight + 1.0));
    QVERIFY(QRect(0, 0, 400, 300).contains(far));
    const QImage mirror = offscreen.draw(scene.renderer, input);
    QVERIFY(!mirror.isNull());
    look.waves = 2.0;
    scene.water->setLook(look);
    const QImage rough = offscreen.draw(scene.renderer, input);
    mirror.save(outputDir() + QStringLiteral("/grazing_mirror.png"));
    rough.save(outputDir() + QStringLiteral("/grazing_rough.png"));
    const QColor m = mirror.pixelColor(far), r = rough.pixelColor(far);
    QVERIFY2(r.blue() < m.blue() - 10 && r.red() > m.red() + 10,
             qPrintable(QStringLiteral("mirror %1, rough %2").arg(m.name(), r.name())));
}

void TestSceneWater::theSunGlowsInTheSky()
{
    // The sky (globe_sky.frag) shows R30's sun: a disc and a warm glow around it, so the water
    // has a sun to mirror. Facing north, nearly level: the pixel 12 degrees over the horizon is
    // brighter and warmer with the sun there than with it behind the eye.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(smallGrid(), {std::vector<float>(18, 0.0f)}); // dry: the sky alone matters
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    scene.camera.lookAt(worldAt(scene.frame, 15.0, 15.0, kBaseHeight), 100.0, 0.0, 88.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    input.sunAltitude = 12.0;
    input.sunAzimuth = 0.0;
    const QImage ahead = offscreen.draw(scene.renderer, input);
    QVERIFY(!ahead.isNull());
    input.sunAzimuth = 180.0;
    const QImage behind = offscreen.draw(scene.renderer, input);
    ahead.save(outputDir() + QStringLiteral("/sky_sun_ahead.png"));
    behind.save(outputDir() + QStringLiteral("/sky_sun_behind.png"));
    // 40 degrees of view over 300 px: the horizon 2 degrees over the center, the sun 12 over it.
    const QPoint at(200, 150 - int(std::lround(14.0 * 300.0 / 40.0)));
    const QColor lit = ahead.pixelColor(at), plain = behind.pixelColor(at);
    QVERIFY2(luminance(lit) > luminance(plain) + 25,
             qPrintable(QStringLiteral("sun ahead %1, behind %2").arg(lit.name(), plain.name())));
    // Its disc, about two degrees across, saturates to a warm white.
    QVERIFY2(lit.red() >= 245 && lit.green() >= 230,
             qPrintable(QStringLiteral("the sun's disc is %1").arg(lit.name())));
    QVERIFY2(lit.red() - lit.blue() > plain.red() - plain.blue() + 10,
             qPrintable(QStringLiteral("sun ahead %1, behind %2").arg(lit.name(), plain.name())));
    // The glow falls off: 25 degrees aside it is under a third of the sun's own rise.
    const QPoint aside(10, at.y());
    const double rise = luminance(lit) - luminance(plain);
    const double asideRise =
        luminance(ahead.pixelColor(aside)) - luminance(behind.pixelColor(aside));
    QVERIFY2(asideRise >= 0.0 && asideRise < rise / 3.0,
             qPrintable(QStringLiteral("sun rise %1, aside %2").arg(rise).arg(asideRise)));
}

void TestSceneWater::theWaterMirrorsTheSunsGlow()
{
    // The water's sky (skySeen) carries the same glow as globe_sky.frag's: a mirror pool seen at
    // a grazing angle toward a low sun is warmer where the sun's glow is mirrored than with the
    // sun behind the eye. Opaque red water without glint, so the glow is all that changes (the
    // body's sunlight is the same at either azimuth).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(30, 30, kSpacing, flatBed), {std::vector<float>(1800, 1.0f)});
    WaterLook look;
    look.shallow = look.deep = QColor(255, 0, 0);
    look.clarity = 0.05;
    look.waves = 0.0;
    look.glint = 0.0;
    look.shoreline = false;
    look.edgeWidth = 0.0;
    scene.water->setLook(look);
    // 600 m from the pool's middle, 8 degrees over the water, facing north; the far end of the
    // pool mirrors the sky about 8 degrees over the northern horizon, where the sun stands.
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    scene.camera.lookAt(worldAt(scene.frame, 150.0, 150.0, kBaseHeight + 1.0), 600.0, 0.0, 82.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    input.sunAltitude = 8.0;
    const QPoint far = pixelOf(scene.camera, worldAt(scene.frame, 150.0, 260.0, kBaseHeight + 1.0));
    QVERIFY(QRect(0, 0, 400, 300).contains(far));
    input.sunAzimuth = 180.0;
    const QImage behind = offscreen.draw(scene.renderer, input);
    QVERIFY(!behind.isNull());
    input.sunAzimuth = 0.0;
    const QImage ahead = offscreen.draw(scene.renderer, input);
    behind.save(outputDir() + QStringLiteral("/glow_sun_behind.png"));
    ahead.save(outputDir() + QStringLiteral("/glow_sun_ahead.png"));
    const QColor warm = ahead.pixelColor(far), cool = behind.pixelColor(far);
    QVERIFY2(luminance(warm) > luminance(cool) + 8 &&
                 warm.red() - warm.blue() > cool.red() - cool.blue() + 5,
             qPrintable(QStringLiteral("sun ahead %1, behind %2").arg(warm.name(), cool.name())));
}

void TestSceneWater::fastWaterIsRougherThanStill()
{
    // The current roughens the water: the ripples' slopes grow with the speed (double by 1.5 m/s),
    // so a fast reach shows more contrast under the sun than a still pool of the same look.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(9, 9, kSpacing, flatBed), {std::vector<float>(162, 1.0f)});
    scene.lookDown(45.0, 45.0, 60.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    input.hillshade = true;
    scene.water->setTime(0.0);
    const QRect pool(150, 100, 100, 100);
    const QImage still = offscreen.draw(scene.renderer, input);
    QVERIFY(!still.isNull());
    flowEast(scene, 2.0f);
    const QImage fast = offscreen.draw(scene.renderer, input);
    still.save(outputDir() + QStringLiteral("/rough_still.png"));
    fast.save(outputDir() + QStringLiteral("/rough_fast.png"));
    const double calm = luminanceSpread(still, pool), rough = luminanceSpread(fast, pool);
    QVERIFY2(calm > 0.5, qPrintable(QStringLiteral("still spread %1").arg(calm)));
    QVERIFY2(rough > 1.3 * calm,
             qPrintable(QStringLiteral("still spread %1, fast %2").arg(calm).arg(rough)));
}

void TestSceneWater::foamRidesTheFlowAndMarksRapids()
{
    // The foam's grain rides the flow (one place on still water), and white water streaks fast
    // reaches whatever their depth, both with the Shoreline option.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    constexpr double kLevel = 23.5;
    WaterScene scene(grid(6, 2, kSpacing, eastRisingBed), {shoreDepths(kLevel)});
    WaterLook look;
    look.waves = 0.0;
    look.glint = 0.0;
    look.shoreline = true;
    look.shorelineWidth = 0.5;
    look.minimumDepth = 0.0;
    look.edgeWidth = 0.0;
    scene.water->setLook(look);
    scene.lookDown(30.0, 10.0, 30.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    const auto column = [&](double x) {
        return pixelOf(scene.camera, worldAt(scene.frame, x, 10.0, kLevel)).x();
    };
    const int top = pixelOf(scene.camera, worldAt(scene.frame, 30.0, 18.0, kLevel)).y();
    const int bottom = pixelOf(scene.camera, worldAt(scene.frame, 30.0, 2.0, kLevel)).y();
    const QRect band(QPoint(column(31.0), top), QPoint(column(34.0), bottom));
    const QRect deep(QPoint(column(20.0), top), QPoint(column(28.0), bottom));
    QVERIFY(band.isValid() && deep.isValid());

    // Still water: the grain stays put.
    scene.water->setTime(0.0);
    const QImage still0 = offscreen.draw(scene.renderer, input);
    scene.water->setTime(1.0);
    const QImage still1 = offscreen.draw(scene.renderer, input);
    QVERIFY(!still0.isNull() && !still1.isNull());
    QCOMPARE(differingIn(still0, still1, band), 0);
    // Flowing at 0.5 m/s: a second carries the grain half a meter, past several grains.
    flowEast(scene, 0.5f);
    scene.water->setTime(0.0);
    const QImage flow0 = offscreen.draw(scene.renderer, input);
    scene.water->setTime(1.0);
    const QImage flow1 = offscreen.draw(scene.renderer, input);
    flow0.save(outputDir() + QStringLiteral("/foam_flow_t0.png"));
    flow1.save(outputDir() + QStringLiteral("/foam_flow_t1.png"));
    QVERIFY2(differingIn(flow0, flow1, band) > band.width() * band.height() / 8,
             qPrintable(QStringLiteral("%1 pixels moved").arg(differingIn(flow0, flow1, band))));
    // Deeper than the band, 0.5 m/s is no rapid: as still water there.
    QCOMPARE(differingIn(flow0, still0, deep), 0);
    // 4 m/s is: white water over the deep columns too.
    flowEast(scene, 4.0f);
    const QImage rapids = offscreen.draw(scene.renderer, input);
    rapids.save(outputDir() + QStringLiteral("/foam_rapids.png"));
    const double gain = meanLuminance(rapids, deep) - meanLuminance(still0, deep);
    QVERIFY2(gain > 10.0, qPrintable(QStringLiteral("rapids gain %1").arg(gain)));
    // Without the Shoreline option there is no foam, whatever the current.
    look.shoreline = false;
    scene.water->setLook(look);
    scene.water->setTime(0.0);
    const QImage plain = offscreen.draw(scene.renderer, input);
    flowEast(scene, 0.0f);
    const QImage plainStill = offscreen.draw(scene.renderer, input);
    QCOMPARE(differingIn(plain, plainStill, deep), 0);
}

void TestSceneWater::foamMarksTheShallowEdgeOnly()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // The shore test's bed: the level 23.5 m meets the bed at x = 35 m, 0.5 m deep at x = 30.
    constexpr double kLevel = 23.5;
    const auto eastSlope = [](double x, double) { return kBaseHeight + 0.1 * (x - kX0); };
    std::vector<float> depths(24, 0.0f);
    for (int c = 0; c < 24; ++c) {
        const int column = (c / 2) % 6;
        const double meanX = (3.0 * column + (c % 2 == 0 ? 2.0 : 1.0)) / 3.0 * kSpacing;
        if (column < 3)
            depths[std::size_t(c)] = float(kLevel - (kBaseHeight + 0.1 * meanX));
    }
    WaterScene scene(grid(6, 2, kSpacing, eastSlope), {depths});
    WaterLook look;
    look.waves = 0.0;
    look.glint = 0.0;
    look.shorelineWidth = 0.5;
    look.shoreline = false;
    look.minimumDepth = 0.0; // R37: the band from no depth, without the edge line
    look.edgeWidth = 0.0;
    scene.water->setLook(look);
    scene.lookDown(30.0, 10.0, 30.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    const QImage plain = offscreen.draw(scene.renderer, input);
    QVERIFY(!plain.isNull());
    look.shoreline = true;
    scene.water->setLook(look);
    const QImage foamy = offscreen.draw(scene.renderer, input);
    foamy.save(outputDir() + QStringLiteral("/foam.png"));
    plain.save(outputDir() + QStringLiteral("/foam_off.png"));

    // Water shallower than 0.5 m (x 30-35 m) is whiter on average; deeper than 0.6 m, unchanged.
    const auto column = [&](double x) {
        return pixelOf(scene.camera, worldAt(scene.frame, x, 10.0, kLevel)).x();
    };
    const int top = pixelOf(scene.camera, worldAt(scene.frame, 30.0, 18.0, kLevel)).y();
    const int bottom = pixelOf(scene.camera, worldAt(scene.frame, 30.0, 2.0, kLevel)).y();
    QVERIFY(top >= 0 && bottom < 300 && top < bottom);
    double gain = 0.0;
    int band = 0;
    for (int x = column(31.0); x <= column(34.0); ++x)
        for (int y = top; y <= bottom; ++y, ++band)
            gain += luminance(foamy.pixelColor(x, y)) - luminance(plain.pixelColor(x, y));
    QVERIFY(band > 0);
    QVERIFY2(gain / band > 15.0, qPrintable(QStringLiteral("mean gain %1").arg(gain / band)));
    for (int x = column(20.0); x <= column(28.0); ++x)
        for (int y = top; y <= bottom; ++y)
            QCOMPARE(foamy.pixelColor(x, y), plain.pixelColor(x, y));
    // R37: the band is measured from the minimum depth. With 0.5 m and a 0.3 m band the foam is
    // where the water is 0.5-0.8 m deep (x 27-30 m); measured from no depth it would be under
    // 0.3 m (x over 32 m), where no water is drawn.
    look.minimumDepth = 0.5;
    look.shorelineWidth = 0.3;
    look.shoreline = false;
    scene.water->setLook(look);
    const QImage plainAtDepth = offscreen.draw(scene.renderer, input);
    look.shoreline = true;
    scene.water->setLook(look);
    const QImage foamyAtDepth = offscreen.draw(scene.renderer, input);
    foamyAtDepth.save(outputDir() + QStringLiteral("/foam_minimum_depth.png"));
    double gainAtDepth = 0.0;
    int bandAtDepth = 0;
    for (int x = column(27.5); x <= column(29.5); ++x)
        for (int y = top; y <= bottom; ++y, ++bandAtDepth)
            gainAtDepth +=
                luminance(foamyAtDepth.pixelColor(x, y)) - luminance(plainAtDepth.pixelColor(x, y));
    QVERIFY(bandAtDepth > 0);
    QVERIFY2(gainAtDepth / bandAtDepth > 15.0,
             qPrintable(QStringLiteral("mean gain %1").arg(gainAtDepth / bandAtDepth)));
    for (int x = column(20.0); x <= column(24.0); ++x)
        for (int y = top; y <= bottom; ++y)
            QCOMPARE(foamyAtDepth.pixelColor(x, y), plainAtDepth.pixelColor(x, y));
    look.minimumDepth = 0.0;
    look.shorelineWidth = 0.5;
    scene.water->setLook(look);
    // Past the shore, where the level is under the bed, no foam, even with no cells whose depth
    // would hide it.
    scene.mesh->setMesh(nullptr);
    const QImage overNothing = offscreen.draw(scene.renderer, input);
    overNothing.save(outputDir() + QStringLiteral("/foam_nocells.png"));
    scene.water->setWater(nullptr);
    const QImage nothing = offscreen.draw(scene.renderer, input);
    for (int x = column(36.0); x <= column(39.0); ++x)
        for (int y = top; y <= bottom; ++y)
            QCOMPARE(overNothing.pixelColor(x, y), nothing.pixelColor(x, y));
}

void TestSceneWater::theLookCarriesTheStyle()
{
    // What the pass draws is the row's style and opacity, every value of it.
    SWMM2DResultsLayer fresh;
    QVERIFY2(buildWaterLook(fresh) == WaterLook(), "the look's defaults are not the style's");
    SWMM2DResultsLayer layer;
    OpenSWMM::Render::WaterSurfaceSublayer *row = layer.waterSurfaceSublayer();
    OpenSWMM::Render::WaterSurfaceStyle *style = row->waterStyle();
    style->setWaterType(OpenSWMM::Render::WaterSurfaceStyle::Clear);
    style->setWaves(0.4);
    style->setGlint(1.6);
    style->setShoreline(true);
    style->setShorelineWidth(0.12);
    style->setMinimumDepth(0.2);
    style->setEdgeWidth(3.0);
    style->setEdgeColor(QColor(200, 10, 20, 128));
    style->setMinimumOpacity(0.8);
    row->setOpacity(0.6);
    const WaterLook look = buildWaterLook(layer);
    QCOMPARE(look.shallow, QColor(140, 217, 217));
    QCOMPARE(look.deep, QColor(5, 46, 89));
    QCOMPARE(look.clarity, 3.0);
    QCOMPARE(look.waves, 0.4);
    QCOMPARE(look.glint, 1.6);
    QVERIFY(look.shoreline);
    QCOMPARE(look.shorelineWidth, 0.12);
    QCOMPARE(look.minimumDepth, 0.2);
    QCOMPARE(look.edgeWidth, 3.0);
    QCOMPARE(look.edgeColor, QColor(200, 10, 20, 128));
    QCOMPARE(look.minimumOpacity, 0.8);
    QCOMPARE(look.opacity, 0.6);
}

void TestSceneWater::theWaterEndsAtTheMinimumDepth()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // The level 23.5 m over the bed rising 0.1 m/m to the east is 0.5 m deep at x = 30 m: with a
    // minimum depth of 0.5 m the water ends there, not where the level meets the bed (35 m).
    constexpr double kLevel = 23.5;
    WaterScene scene(grid(6, 2, kSpacing, eastRisingBed), {shoreDepths(kLevel)});
    WaterLook look = flatLook(QColor(0, 0, 255));
    look.minimumDepth = 0.5;
    scene.water->setLook(look);
    scene.lookDown(32.5, 10.0, 30.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    const QImage wet = offscreen.draw(scene.renderer, input);
    QVERIFY(!wet.isNull());
    wet.save(outputDir() + QStringLiteral("/threshold_wet.png"));
    scene.water->setWater(nullptr);
    const QImage bare = offscreen.draw(scene.renderer, input);
    bare.save(outputDir() + QStringLiteral("/threshold_bare.png"));
    for (const double y : {5.0, 15.0}) {
        const QPoint edge = pixelOf(scene.camera, worldAt(scene.frame, 30.0, y, kLevel));
        const int from = pixelOf(scene.camera, worldAt(scene.frame, 24.0, y, kLevel)).x();
        const int to = pixelOf(scene.camera, worldAt(scene.frame, 40.0, y, kLevel)).x();
        QVERIFY(from >= 0 && to < 400 && from < edge.x() && edge.x() < to);
        int last = -1;
        for (int x = from; x <= to; ++x)
            if (std::abs(wet.pixelColor(x, edge.y()).blue() -
                         bare.pixelColor(x, edge.y()).blue()) >= 3)
                last = x;
        QVERIFY2(std::abs(last - edge.x()) <= 1.5,
                 qPrintable(QStringLiteral("y %1 m: the water ends at pixel %2, 0.5 m deep at %3")
                                .arg(y)
                                .arg(last)
                                .arg(edge.x())));
    }
}

void TestSceneWater::theBoundaryIsAntiAliased()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // The same water seen straight down with a heading of 30 degrees: the boundary (x = 30 m)
    // crosses the pixel rows at every fraction of a pixel, so the pixels it cuts are partly
    // water; a hard edge leaves every pixel all water or all bed.
    constexpr double kLevel = 23.5;
    WaterScene scene(grid(6, 2, kSpacing, eastRisingBed), {shoreDepths(kLevel)});
    WaterLook look = flatLook(QColor(0, 0, 255));
    look.minimumDepth = 0.5;
    scene.water->setLook(look);
    scene.camera.setMode(SceneCameraModel::Mode::Ortho);
    scene.camera.lookAt(worldAt(scene.frame, 30.0, 10.0, kLevel), 30.0, 30.0, 0.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    const QImage wet = offscreen.draw(scene.renderer, input);
    QVERIFY(!wet.isNull());
    wet.save(outputDir() + QStringLiteral("/threshold_rotated.png"));
    scene.water->setWater(nullptr);
    const QImage bare = offscreen.draw(scene.renderer, input);
    const QPoint inside = pixelOf(scene.camera, worldAt(scene.frame, 25.0, 10.0, kLevel));
    QVERIFY(QRect(0, 0, 400, 300).contains(inside));
    const QColor full = wet.pixelColor(inside);
    QVERIFY2(colorDistance(full, bare.pixelColor(inside)) > 60, qPrintable(full.name()));
    // A pixel's share of water: its distance from the bed over the water's.
    int partial = 0;
    for (int y = 0; y < 300; ++y)
        for (int x = 0; x < 400; ++x) {
            const QColor b = bare.pixelColor(x, y);
            const int span = colorDistance(full, b);
            if (span < 60)
                continue;
            const double share = double(colorDistance(wet.pixelColor(x, y), b)) / span;
            partial += share > 0.2 && share < 0.8 ? 1 : 0;
        }
    // The boundary runs 20 m (the mesh's height) across the view: about 270 pixel rows.
    QVERIFY2(partial >= 60, qPrintable(QStringLiteral("%1 partly covered pixels").arg(partial)));
}

void TestSceneWater::anEdgeLineMarksTheBoundary()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // Blue water ending at 0.5 m deep (x = 30 m) and a green line along that boundary, inside the
    // water. On the gray bed (128, 128, 128) a pixel's green over its red is the line's share of
    // it (times 255), so a row's sum of it is the line's width in device pixels.
    constexpr double kLevel = 23.5;
    WaterScene scene(grid(6, 2, kSpacing, eastRisingBed), {shoreDepths(kLevel)});
    WaterLook look = flatLook(QColor(0, 0, 255));
    look.minimumDepth = 0.5;
    look.edgeWidth = 1.5;
    look.edgeColor = QColor(0, 255, 0);
    scene.water->setLook(look);
    scene.lookDown(32.5, 10.0, 30.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    for (const double dpr : {1.0, 2.0}) {
        input.devicePixelRatio = dpr;
        const QImage image = offscreen.draw(scene.renderer, input);
        QVERIFY(!image.isNull());
        image.save(outputDir() + QStringLiteral("/edge_line_dpr%1.png").arg(dpr));
        for (const double y : {5.0, 15.0}) {
            const std::optional<QPointF> at =
                scene.camera.pixelAt(worldAt(scene.frame, 30.0, y, kLevel));
            QVERIFY(at);
            const int row = int(std::floor(at->y()));
            const int from = pixelOf(scene.camera, worldAt(scene.frame, 24.0, y, kLevel)).x();
            const int to = pixelOf(scene.camera, worldAt(scene.frame, 40.0, y, kLevel)).x();
            QVERIFY(from >= 0 && to < 400);
            double width = 0.0;
            double moment = 0.0;
            for (int x = from; x <= to; ++x) {
                const QColor c = image.pixelColor(x, row);
                const double share = std::max(0, c.green() - c.red()) / 255.0;
                width += share;
                moment += share * (x + 0.5);
            }
            const QString report = QStringLiteral("dpr %1, y %2 m: width %3 px, centered at %4, "
                                                  "the boundary at %5")
                                       .arg(dpr)
                                       .arg(y)
                                       .arg(width)
                                       .arg(width > 0.0 ? moment / width : -1.0)
                                       .arg(at->x());
            // As wide as asked, in logical pixels, and just inside the boundary.
            QVERIFY2(std::abs(width - 1.5 * dpr) <= 0.5, qPrintable(report));
            QVERIFY2(std::abs(moment / width - (at->x() - 0.75 * dpr)) <= 0.75, qPrintable(report));
        }
    }
    // No line at a width of 0: across the mesh, from 4 m inside its west edge to past the water.
    input.devicePixelRatio = 1.0;
    look.edgeWidth = 0.0;
    scene.water->setLook(look);
    const QImage none = offscreen.draw(scene.renderer, input);
    const QPoint northWest = pixelOf(scene.camera, worldAt(scene.frame, 24.0, 19.0, kLevel));
    const QPoint southEast = pixelOf(scene.camera, worldAt(scene.frame, 40.0, 1.0, kLevel));
    QVERIFY(QRect(0, 0, 400, 300).contains(northWest) && QRect(0, 0, 400, 300).contains(southEast));
    int greenest = 0;
    for (int y = northWest.y(); y <= southEast.y(); ++y)
        for (int x = northWest.x(); x <= southEast.x(); ++x)
            greenest =
                std::max(greenest, none.pixelColor(x, y).green() - none.pixelColor(x, y).red());
    QVERIFY2(greenest <= 2, qPrintable(QString::number(greenest)));
}

void TestSceneWater::shallowWaterHidesAtLeastTheMinimumOpacity()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // 9 x 3 squares on a flat bed: columns 0-2 0.06 m deep (just over the 0.05 m minimum depth),
    // 3-5 2 m, 6-8 dry; red water of clarity 1 m, through which 6 cm shows 94 % of the bed.
    std::vector<float> depths(54, 0.0f);
    for (int c = 0; c < 54; ++c) {
        const int column = (c / 2) % 9;
        depths[std::size_t(c)] = column < 3 ? 0.06f : column < 6 ? 2.0f : 0.0f;
    }
    WaterScene scene(grid(9, 3, kSpacing, flatBed), {depths});
    WaterLook look = flatLook(QColor(255, 0, 0));
    look.clarity = 1.0;
    look.minimumDepth = 0.05;
    scene.lookDown(45.0, 15.0, 140.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    const auto at = [&](int i) {
        return pixelOf(scene.camera,
                       worldAt(scene.frame, (i + 0.7) * kSpacing, 1.3 * kSpacing, kBaseHeight));
    };
    const QPoint shallowAt = at(1), deepAt = at(4);
    look.minimumOpacity = 0.0;
    scene.water->setLook(look);
    const QImage clear = offscreen.draw(scene.renderer, input);
    QVERIFY(!clear.isNull());
    look.minimumOpacity = 0.55;
    scene.water->setLook(look);
    const QImage floored = offscreen.draw(scene.renderer, input);
    floored.save(outputDir() + QStringLiteral("/minimum_opacity.png"));
    clear.save(outputDir() + QStringLiteral("/minimum_opacity_none.png"));
    scene.water->setWater(nullptr);
    const QImage bare = offscreen.draw(scene.renderer, input);
    // The bed's green shows through: without a floor nearly all of it, with 0.55 at most 45 %.
    const int bed = bare.pixelColor(shallowAt).green();
    const QString report =
        QStringLiteral("bed %1, no floor %2, floor 0.55 %3")
            .arg(bare.pixelColor(shallowAt).name(), clear.pixelColor(shallowAt).name(),
                 floored.pixelColor(shallowAt).name());
    QVERIFY2(bed > 100, qPrintable(report));
    QVERIFY2(clear.pixelColor(shallowAt).green() >= 0.85 * bed, qPrintable(report));
    QVERIFY2(floored.pixelColor(shallowAt).green() <= 0.45 * bed + 3, qPrintable(report));
    QVERIFY2(floored.pixelColor(shallowAt).red() > clear.pixelColor(shallowAt).red() + 40,
             qPrintable(report));
    // Water already that opaque (2 m: 86 %) is unchanged.
    QVERIFY2(
        colorDistance(floored.pixelColor(deepAt), clear.pixelColor(deepAt)) <= 1,
        qPrintable(QStringLiteral("2 m: floor %1, none %2")
                       .arg(floored.pixelColor(deepAt).name(), clear.pixelColor(deepAt).name())));
}

void TestSceneWater::bellingeLook()
{
    // For the owner's review, not a check: a real run's water before R37 (drawn down to no depth,
    // as clear as its clarity, a 5 cm foam band, no line) and with R37's defaults, in plan and
    // tilted over its deepest water. GLOBE_WATER_LOOK_H5 names the .2d.h5 (in EPSG:25832, or
    // GLOBE_WATER_LOOK_EPSG); GLOBE_WATER_LOOK_STEP the step (16); GLOBE_WATER_LOOK_AT
    // "x,y,range" the tilted view's target and range (Bellinge's deepest cell, 600 m).
    const QString path = qEnvironmentVariable("GLOBE_WATER_LOOK_H5");
    if (path.isEmpty())
        QSKIP("Optional look review: GLOBE_WATER_LOOK_H5=<a .2d.h5>");
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const int epsg = qEnvironmentVariableIsSet("GLOBE_WATER_LOOK_EPSG")
                         ? qEnvironmentVariableIntValue("GLOBE_WATER_LOOK_EPSG")
                         : 25832;
    const int step = qEnvironmentVariableIsSet("GLOBE_WATER_LOOK_STEP")
                         ? qEnvironmentVariableIntValue("GLOBE_WATER_LOOK_STEP")
                         : 16;
    QStringList target = qEnvironmentVariable("GLOBE_WATER_LOOK_AT").split(QLatin1Char(','));
    if (target.size() != 3)
        target = {QStringLiteral("586388"), QStringLiteral("6134629"), QStringLiteral("600")};
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), epsg);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    auto source = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY2(source->open(path), qPrintable(path));
    layer.setFallbackCoordinateScale(1.0);
    layer.setSource(std::move(source));
    QVERIFY(QTest::qWaitFor([&] { return layer.cellCount() > 0; }, 30000));
    layer.setCurrentTimeIndex(step);
    QVERIFY(QTest::qWaitFor([&] { return layer.currentTimeIndex() == step; }, 30000));
    GlobeRenderer renderer;
    auto meshPass = std::make_unique<MeshPass>();
    MeshPass *mesh = meshPass.get();
    renderer.addPass(std::move(meshPass));
    auto waterPass = std::make_unique<WaterPass>();
    WaterPass *water = waterPass.get();
    renderer.addPass(std::move(waterPass));
    mesh->setMesh(buildMeshSnapshot(layer, frame, nullptr));
    mesh->setColors(grayCells(layer.cellCount()));
    mesh->setEdgeStyle(0.0, QColor());
    water->setWater(buildWaterSnapshot(layer, frame, nullptr));
    water->setLevels(buildWaterLevels(layer));
    QVERIFY(water->look() == WaterLook());

    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT "/look");
    QDir().mkpath(dir);
    const QSize size(1200, 800);
    Offscreen offscreen(*device.rhi, size);
    QVERIFY(offscreen.ok);
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize(size);
    MapExtent extent = layer.extent();
    if (!(extent.xMax() > extent.xMin()))
        extent = MapExtent(579475.0, 6132071.0, 587379.0, 6136456.0); // Bellinge's cells
    WaterLook before;
    before.minimumDepth = 0.0;
    before.minimumOpacity = 0.0;
    before.edgeWidth = 0.0;
    before.shoreline = true;
    before.shorelineWidth = 0.05;
    struct View {
        const char *name;
        Vec3d target;
        double range;
        double tilt;
    };
    Vec3d middle, deepest;
    frame.canvasToWorld((extent.xMin() + extent.xMax()) / 2.0,
                        (extent.yMin() + extent.yMax()) / 2.0, 20.0, middle);
    frame.canvasToWorld(target[0].toDouble(), target[1].toDouble(), 20.0, deepest);
    for (const View &view : {View{"plan", middle, 1.1 * (extent.xMax() - extent.xMin()), 0.0},
                             View{"tilted", deepest, target[2].toDouble(), 55.0}}) {
        camera.setMode(view.tilt > 0.0 ? SceneCameraModel::Mode::Perspective
                                       : SceneCameraModel::Mode::Plan);
        camera.lookAt(view.target, view.range, 20.0, view.tilt);
        GlobeRenderer::FrameInput input = inputFor(camera);
        input.hillshade = true;
        for (const bool r37 : {false, true}) {
            water->setLook(r37 ? WaterLook() : before);
            const QImage image = offscreen.draw(renderer, input);
            QVERIFY(!image.isNull());
            image.save(dir +
                       QStringLiteral("/%1_%2.png")
                           .arg(QLatin1String(r37 ? "after" : "before"), QLatin1String(view.name)));
        }
    }
}

void TestSceneWater::shallowWaterShowsOverItsCells()
{
    // Owner 2026-12-08 (the mesh on the terrain, D5): the cells take a depth bias toward the eye
    // to win over the terrain they now stand on; the water on them takes the same, so 1 mm of
    // opaque red water still hides its cells everywhere, in plan and in a tilted perspective.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(4, 3, kSpacing, flatBed), {std::vector<float>(24, 0.001f)});
    WaterLook look = flatLook(QColor(255, 0, 0));
    look.minimumDepth = 0.0;
    look.minimumOpacity = 1.0;
    scene.water->setLook(look);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const Vec3d center = worldAt(scene.frame, 20.0, 15.0, kBaseHeight);
    for (const bool plan : {true, false}) {
        scene.camera.setMode(plan ? SceneCameraModel::Mode::Plan
                                  : SceneCameraModel::Mode::Perspective);
        scene.camera.lookAt(center, 30.0, plan ? 0.0 : 20.0, plan ? 0.0 : 30.0);
        const GlobeRenderer::FrameInput input = inputFor(scene.camera);
        const QImage image = offscreen.draw(scene.renderer, input);
        QVERIFY(!image.isNull());
        image.save(outputDir() + (plan ? QStringLiteral("/shallow_over_cells_plan.png")
                                       : QStringLiteral("/shallow_over_cells_tilted.png")));
        int samples = 0;
        int lost = 0;
        QString first;
        for (double y = 1.0; y <= 29.0; y += 0.5)
            for (double x = 1.0; x <= 39.0; x += 0.5) {
                const QPoint pixel =
                    pixelOf(scene.camera, worldAt(scene.frame, x, y, kBaseHeight + 0.001));
                if (!image.rect().contains(pixel))
                    continue;
                ++samples;
                if (colorDistance(image.pixelColor(pixel), QColor(255, 0, 0)) > 8 && lost++ == 0)
                    first = QStringLiteral("(%1, %2) at %3,%4: %5")
                                .arg(x)
                                .arg(y)
                                .arg(pixel.x())
                                .arg(pixel.y())
                                .arg(image.pixelColor(pixel).name());
            }
        QVERIFY2(samples > 2000, qPrintable(QStringLiteral("%1 samples in view").arg(samples)));
        QVERIFY2(
            lost == 0,
            qPrintable(QStringLiteral("%1: the cells show through at %2 of %3 points, first %4")
                           .arg(plan ? QStringLiteral("plan") : QStringLiteral("tilted"))
                           .arg(lost)
                           .arg(samples)
                           .arg(first)));
    }
}

QTEST_MAIN(TestSceneWater)
#include "test_scene_water.moc"
