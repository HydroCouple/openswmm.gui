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
#include <QElapsedTimer>
#include <QFile>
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

/*!
 * \brief The mean depth of water standing at \p level over a triangle whose bed is the plane
 *        through its corners' heights \p b (its volume over its area): what a solver reports for
 *        the cell, whether the water covers it or the shore crosses it.
 */
double meanDepthUnder(double level, std::array<double, 3> b)
{
    std::sort(b.begin(), b.end());
    if (level <= b[0])
        return 0.0;
    const double covered = level - (b[0] + b[1] + b[2]) / 3.0;
    if (level >= b[2])
        return covered;
    if (level <= b[1]) // wet about its lowest corner only
        return std::pow(level - b[0], 3) / (3.0 * (b[1] - b[0]) * (b[2] - b[0]));
    return covered + std::pow(b[2] - level, 3) / (3.0 * (b[2] - b[0]) * (b[2] - b[1]));
}

/*!
 * \brief The level at which triangle cell \p c holds the mean depth \p depth over its sloping
 *        bed (meanDepthUnder, bisected): cellLevel's where the water covers the cell, higher
 *        where it covers a part of it.
 */
double cellStage(const SWMM2DResultsLayer &layer, int c, double depth)
{
    const std::vector<double> &bed = layer.vertexBedElevations();
    const std::array<int, 4> &v = layer.cellVertexIndices()[std::size_t(c)];
    const std::array<double, 3> b{bed[std::size_t(v[0])], bed[std::size_t(v[1])],
                                  bed[std::size_t(v[2])]};
    double low = *std::min_element(b.begin(), b.end());
    double high = *std::max_element(b.begin(), b.end()) + depth;
    for (int i = 0; i < 60; ++i) {
        const double middle = (low + high) / 2.0;
        (meanDepthUnder(middle, b) < depth ? low : high) = middle;
    }
    return (low + high) / 2.0;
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
 * \brief R37: the shore tests' depths on a 6 x 2 grid over eastRisingBed, every triangle's mean
 *        depth under one \p level (2026-12-27: the shore's cells included, as a solver reports
 *        them): at 23.5 m columns 0-2 stand under water, the shore crosses column 3 at x = 35 m
 *        and columns 4-5 are dry.
 */
std::vector<float> shoreDepths(double level)
{
    std::vector<float> depths(24, 0.0f);
    for (int c = 0; c < 24; ++c) {
        // Square i's triangles: corners at x {i, i+1, i+1}, then {i, i+1, i}.
        const int i = (c / 2) % 6;
        const double west = kBaseHeight + 0.1 * i * kSpacing;
        const double east = west + 0.1 * kSpacing;
        depths[std::size_t(c)] =
            float(meanDepthUnder(level, {west, east, c % 2 == 0 ? east : west}));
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
    // C-6 M2 (2026-12-25): a slim copy of the water draws the vertices on the GPU
    void aSlimWaterDrawsTheUploadedVertices();
    void aVertexOfWetCellsTakesTheirMeanLevel();
    // 2026-12-27: the water is the surface the layer displays
    void aDryCellBesideTheWaterHasNone();
    void theShoreFallsInsideTheCellsItCrosses();
    void whereCellsDisagreeTheVertexTakesTheirMean();
    // 2026-12-27: the groundwater table behind the ground
    void aBuriedTableShowsLessTheDeeperItLies();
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
    // Owner 2026-12-25: a more realistic look
    void theRipplesShowWithoutTheHillshade();
    void rippledWaterGlintsInGradedFlecks();
    void farGlitterTwinkles();
    void theWavesNeverLineUp();
    void theGustsShadeOnlyFarWater();
    void farWaterMirrorsTheSkyInStreaks();
    void farWaterHidesMoreOfItsBed();
    void rippledWaterIsGlossyByDay();
    void theCurrentCarriesTheRipplesWithoutAJump();
    void theCellsEdgesDrawNoLines();
    // Owner look R37: the boundary
    void theLookCarriesTheStyle();
    void theWaterEndsAtTheMinimumDepth();
    void theBoundaryIsAntiAliased();
    void anEdgeLineMarksTheBoundary();
    void shallowWaterHidesAtLeastTheMinimumOpacity();
    void aShoreWithNoLineFeathersIntoTheGround();
    void bellingeLook();
    void channelLook();
    void theWaterCost();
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

void TestSceneWater::aSlimWaterDrawsTheUploadedVertices()
{
    // C-6 M2 (2026-12-25): once the vertices are whole on the GPU the view keeps a slim copy of
    // the water (each chunk's anchor and frame, no vertices: 0.93 GB at 10M quads). The pass
    // draws it as before, uploading nothing; after a release (a device reset) it has no vertices:
    // it draws no water and wants the whole copy back.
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
    const auto same = [](const Vec3d &p, const Vec3d &q) {
        return p.x == q.x && p.y == q.y && p.z == q.z;
    };

    WaterScene scene(grid(4, 4, 15000.0, bed), {std::vector<float>(32, 1.0f)});
    scene.lookDown(30000.0, 30000.0, 120000.0);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    const auto water = buildWaterSnapshot(scene.layer, scene.frame, nullptr);
    QVERIFY(water && !water->slim);
    scene.water->setWater(nullptr);
    const QImage dry = offscreen.draw(scene.renderer, input);
    scene.water->setWater(water);
    const QImage whole = offscreen.draw(scene.renderer, input);
    QVERIFY(!dry.isNull() && !whole.isNull());
    QVERIFY2(differing(whole, dry) > 1000, "the water adds nothing to the picture");
    const WaterPass::Stats wholeStats = scene.water->stats();
    QVERIFY(wholeStats.triangles > 0);
    QCOMPARE(wholeStats.geometryRevision, water->revision);
    QVERIFY(!wholeStats.wantsFull);

    // The slim copy: the header and each chunk's anchor, up and planar offset; no vertices.
    const auto slim = slimWaterSnapshot(*water);
    QVERIFY(slim && slim->slim);
    QCOMPARE(slim->revision, water->revision);
    QCOMPARE(slim->geomRevision, water->geomRevision);
    QCOMPARE(slim->vertexCount, water->vertexCount);
    QCOMPARE(slim->heightScale, water->heightScale);
    QCOMPARE(slim->metersPerUnit, water->metersPerUnit);
    QVERIFY(same(slim->east, water->east) && same(slim->north, water->north));
    QCOMPARE(slim->chunks.size(), water->chunks.size());
    for (std::size_t c = 0; c < water->chunks.size(); ++c) {
        const WaterChunk &p = slim->chunks[c];
        const WaterChunk &q = water->chunks[c];
        QVERIFY(same(p.anchor, q.anchor) && same(p.up, q.up));
        QVERIFY(p.planar.x() == q.planar.x() && p.planar.y() == q.planar.y());
        QVERIFY2(p.vertices.empty(), "the slim copy holds vertices");
    }

    // Drawn from the slim copy: the same picture, nothing uploaded.
    scene.water->setWater(slim);
    const QImage fromSlim = offscreen.drawOnce(scene.renderer, input);
    WaterPass::Stats stats = scene.water->stats();
    QCOMPARE(stats.uploadedBytes, qint64(0));
    QVERIFY(!stats.uploadedGeometry);
    QVERIFY(!stats.wantsFull);
    QCOMPARE(stats.triangles, wholeStats.triangles);
    QCOMPARE(stats.geometryRevision, water->revision);
    QCOMPARE(differing(fromSlim, whole), 0);

    // Released (a device reset): no vertices to draw from; no water, and the whole copy wanted.
    scene.renderer.release();
    const QImage released = offscreen.draw(scene.renderer, input);
    stats = scene.water->stats();
    QVERIFY2(stats.wantsFull, "the slim water did not ask for the whole copy");
    QCOMPARE(stats.triangles, 0);
    QCOMPARE(stats.uploadedBytes, qint64(0));
    QCOMPARE(stats.geometryRevision, quint64(0));
    QCOMPARE(differing(released, dry), 0);

    // The whole copy back: it goes up and draws as before.
    scene.water->setWater(water);
    const QImage back = offscreen.draw(scene.renderer, input);
    QVERIFY(!scene.water->stats().wantsFull);
    QCOMPARE(differing(back, whole), 0);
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

void TestSceneWater::aDryCellBesideTheWaterHasNone()
{
    // 2026-12-27: the water is the surface the layer displays, and a dry cell has none. Only the
    // wet square's corners carry water: it ends with the wet cells, as the depth fills and the
    // contours do, and does not run on level over the dry cells beside them (P5.7's ring did).
    SWMM2DResultsLayer layer;
    wetTheFirstSquare(layer);
    const auto levels = buildWaterLevels(layer);
    QVERIFY(levels);
    std::set<int> withWater;
    for (int j = 0; j <= 3; ++j)
        for (int i = 0; i <= 3; ++i) {
            const bool wet = i <= 1 && j <= 1;
            const float depth = texel(*levels, vid(i, j), 0);
            QVERIFY2(
                wet == std::isfinite(depth),
                qPrintable(QStringLiteral("vertex (%1, %2): depth %3").arg(i).arg(j).arg(depth)));
            // The flag the shader reads in place of the NaN.
            QCOMPARE(texel(*levels, vid(i, j), 3), wet ? 1.0f : 0.0f);
            if (wet)
                withWater.insert(vid(i, j));
        }
    // The texels past the mesh's vertices are padding, with no water either.
    for (std::size_t t = 16; t < std::size_t(kWaterLevelsWidth); ++t)
        QVERIFY(!std::isfinite(levels->texels[t * 4]) && levels->texels[t * 4 + 3] == 0.0f);
    // The pass draws a triangle whose three corners have water: the two wet cells, no other.
    for (int c = 0; c < layer.cellCount(); ++c) {
        const auto &corners = layer.cellVertexIndices()[std::size_t(c)];
        QCOMPARE(std::all_of(corners.begin(), corners.begin() + 3,
                             [&](int v) { return withWater.count(v) > 0; }),
                 c < 2);
    }
}

void TestSceneWater::theShoreFallsInsideTheCellsItCrosses()
{
    // Water at 23.5 m over the bed rising 0.1 m/m to the east: columns 0-2 are covered, the
    // shore crosses column 3 (x = 35 m) and columns 4-5 are dry. Every vertex of a wet cell
    // stands at the one level, below the bed past the shore (a negative depth, so the pass ends
    // the water inside column 3); the old levels, each cell's corner-mean bed plus its depth,
    // stood up to 0.21 m too high in column 3.
    constexpr double kLevel = 23.5;
    SWMM2DResultsLayer layer;
    auto source = grid(6, 2, kSpacing, eastRisingBed);
    source->setFrames({shoreDepths(kLevel)});
    layer.setSource(std::move(source));
    layer.setCurrentTimeIndex(0);
    const auto levels = buildWaterLevels(layer);
    QVERIFY(levels);
    QCOMPARE(levels->wetCells, 16); // columns 0-3
    for (int j = 0; j <= 2; ++j)
        for (int i = 0; i <= 6; ++i) {
            const int v = j * 7 + i;
            const QString where =
                QStringLiteral("vertex (%1, %2): depth %3").arg(i).arg(j).arg(texel(*levels, v, 0));
            if (i > 4) {
                QVERIFY2(texel(*levels, v, 3) == 0.0f, qPrintable(where));
                continue;
            }
            QVERIFY2(texel(*levels, v, 3) == 1.0f, qPrintable(where));
            const double expected = kLevel - (kBaseHeight + 0.1 * i * kSpacing);
            QVERIFY2(std::abs(texel(*levels, v, 0) - expected) < 2e-3, qPrintable(where));
        }
    QVERIFY(texel(*levels, 4, 0) < 0.0f); // x = 40 m: 0.5 m above the water
}

void TestSceneWater::whereCellsDisagreeTheVertexTakesTheirMean()
{
    // The layer's cells give a shared vertex one depth but where it splits a crest. There the
    // vertex takes the mean of what its shown cells give it, each cell once; a triangle the layer
    // draws no surface on (a corner without a depth) gives nothing.
    SWMM2DResultsLayer layer;
    wetTheFirstSquare(layer);
    WaterStep step = captureWaterStep(layer);
    QVERIFY(step.corners && !step.fast);
    QCOMPARE(step.corners->size(), layer.triVertexIndices().size());
    const std::vector<int> &range = layer.cellTriRange();
    const auto &tris = layer.triVertexIndices();
    // The step's corners are the display triangles', bit for bit.
    for (std::size_t t = 0; t < tris.size(); ++t) {
        const SWMM2DResultsLayer::SceneTri &tri = layer.m_sceneTris[qsizetype(t)];
        const std::array<float, 3> shown{tri.dv0, tri.dv1, tri.dv2};
        QVERIFY(std::memcmp((*step.corners)[t].data(), shown.data(), sizeof shown) == 0);
    }
    const float none = std::numeric_limits<float>::quiet_NaN();
    auto corners = std::make_shared<std::vector<std::array<float, 3>>>(
        tris.size(), std::array<float, 3>{none, none, none});
    const auto cornerOf = [&](int c, int v) -> float & {
        const std::array<int, 3> &at = tris[std::size_t(range[std::size_t(c)])];
        return (*corners)[std::size_t(range[std::size_t(c)])]
                         [std::size_t(std::find(at.begin(), at.end(), v) - at.begin())];
    };
    // Cells 0 and 1 share (0, 0) and (1, 1); cell 2, {(1,0), (2,0), (2,1)}, lacks one corner.
    cornerOf(0, vid(0, 0)) = 1.0f;
    cornerOf(0, vid(1, 0)) = 0.25f;
    cornerOf(0, vid(1, 1)) = -0.5f;
    cornerOf(1, vid(0, 0)) = 2.0f;
    cornerOf(1, vid(1, 1)) = 0.5f;
    cornerOf(1, vid(0, 1)) = -0.125f;
    cornerOf(2, vid(1, 0)) = 9.0f;
    cornerOf(2, vid(2, 0)) = 9.0f;
    step.corners = corners;
    const auto levels = buildWaterLevels(layer, step);
    QVERIFY(levels);
    QCOMPARE(texel(*levels, vid(0, 0), 0), 1.5f);
    QCOMPARE(texel(*levels, vid(1, 1), 0), 0.0f);
    QCOMPARE(texel(*levels, vid(1, 0), 0), 0.25f);
    QCOMPARE(texel(*levels, vid(0, 1), 0), -0.125f);
    for (const int v : {vid(0, 0), vid(1, 1), vid(1, 0), vid(0, 1)})
        QCOMPARE(texel(*levels, v, 3), 1.0f);
    QCOMPARE(texel(*levels, vid(2, 0), 3), 0.0f);
    QVERIFY(!std::isfinite(texel(*levels, vid(2, 0), 0)));
    // Without the displayed surface no vertex has water, whatever the cells' depths.
    step.corners = nullptr;
    const auto bare = buildWaterLevels(layer, step);
    QVERIFY(bare);
    QCOMPARE(bare->wetCells, 2);
    for (int v = 0; v < 16; ++v)
        QCOMPARE(texel(*bare, v, 3), 0.0f);

    // A quad's two display triangles meet at its diagonal's corners: still one cell, one share.
    // Two flat quads side by side, 1 m on the first's corners and 4 m on the second's: the two
    // vertices they share stand at 2.5 m, though one quad has two triangles there and the
    // other one.
    std::vector<double> x, y;
    for (int j = 0; j <= 1; ++j)
        for (int i = 0; i <= 2; ++i) {
            x.push_back(kX0 + i * kSpacing);
            y.push_back(kY0 + j * kSpacing);
        }
    auto quads = std::make_unique<FakeSource>(
        std::move(x), std::move(y), std::vector<double>(6, kBaseHeight),
        std::vector<std::array<int, 4>>{{0, 1, 4, 3}, {1, 2, 5, 4}});
    quads->setFrames({{1.0f, 4.0f}});
    SWMM2DResultsLayer quadLayer;
    quadLayer.setSource(std::move(quads));
    quadLayer.setCurrentTimeIndex(0);
    WaterStep quadStep = captureWaterStep(quadLayer);
    const std::vector<int> &quadRange = quadLayer.cellTriRange();
    const auto &quadTris = quadLayer.triVertexIndices();
    QCOMPARE(quadTris.size(), std::size_t(4));
    auto quadCorners = std::make_shared<std::vector<std::array<float, 3>>>(4);
    int uneven = 0;
    for (const int v : {1, 4}) {
        int meeting[2] = {0, 0};
        for (int c = 0; c < 2; ++c)
            for (int t = quadRange[std::size_t(c)]; t < quadRange[std::size_t(c) + 1]; ++t) {
                const std::array<int, 3> &at = quadTris[std::size_t(t)];
                meeting[c] += std::count(at.begin(), at.end(), v);
                (*quadCorners)[std::size_t(t)].fill(c == 0 ? 1.0f : 4.0f);
            }
        QVERIFY(meeting[0] > 0 && meeting[1] > 0);
        uneven += meeting[0] != meeting[1] ? 1 : 0;
    }
    QVERIFY2(uneven > 0, "no shared vertex has more triangles of one quad than of the other");
    quadStep.corners = quadCorners;
    const auto quadLevels = buildWaterLevels(quadLayer, quadStep);
    QVERIFY(quadLevels);
    QCOMPARE(texel(*quadLevels, 1, 0), 2.5f);
    QCOMPARE(texel(*quadLevels, 4, 0), 2.5f);
    QCOMPARE(texel(*quadLevels, 0, 0), 1.0f);
    QCOMPARE(texel(*quadLevels, 5, 0), 4.0f);
}

void TestSceneWater::aBuriedTableShowsLessTheDeeperItLies()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // A level bed without water; the table lies 0.1 m under it in the west (x up to 20 m) and
    // 12 m under it in the east (from x = 40 m). A flat red table under a ground of half opacity
    // shows through by half, times what its cover leaves of it: 0.3 + 0.7 exp(-cover / 3 m).
    WaterScene scene(grid(6, 2, kSpacing, [](double, double) { return kBaseHeight; }),
                     {std::vector<float>(24, 0.0f)});
    auto table = std::make_shared<WaterLevelsSnapshot>();
    table->vertexCount = 21;
    table->texels.assign(std::size_t(kWaterLevelsWidth) * 4, 0.0f);
    for (int v = 0; v < 21; ++v) {
        const int i = v % 7;
        table->texels[std::size_t(v) * 4] = i <= 2 ? -0.1f : i >= 4 ? -12.0f : -6.0f;
        table->texels[std::size_t(v) * 4 + 3] = 1.0f;
    }
    table->revision = 1;
    scene.water->setTable(table);
    GroundwaterTableLook look;
    look.color = QColor(255, 0, 0);
    look.shaded = false;
    look.opacity = 1.0;
    scene.water->setTableLook(look);
    scene.lookDown(30.0, 10.0, 30.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    input.opacity = 0.5;
    const QImage ghost = offscreen.draw(scene.renderer, input);
    QVERIFY(!ghost.isNull());
    ghost.save(outputDir() + QStringLiteral("/table_buried.png"));
    look.opacity = 0.0;
    scene.water->setTableLook(look);
    const QImage bare = offscreen.draw(scene.renderer, input);
    const QPoint west = pixelOf(scene.camera, worldAt(scene.frame, 10.0, 10.0, kBaseHeight));
    const QPoint east = pixelOf(scene.camera, worldAt(scene.frame, 50.0, 10.0, kBaseHeight));
    // The table's share of a pixel: how far its red went from the ground's to full.
    const auto share = [&](const QImage &image, const QPoint &at) {
        const double ground = bare.pixelColor(at).red();
        return (image.pixelColor(at).red() - ground) / (255.0 - ground);
    };
    QVERIFY(bare.pixelColor(west).red() < 200);
    const double shallow = 0.5 * (0.3 + 0.7 * std::exp(-0.1 / 3.0));
    const double deep = 0.5 * (0.3 + 0.7 * std::exp(-12.0 / 3.0));
    QVERIFY2(std::abs(share(ghost, west) - shallow) < 0.03,
             qPrintable(QStringLiteral("0.1 m under the ground: %1, expected %2")
                            .arg(share(ghost, west))
                            .arg(shallow)));
    QVERIFY2(std::abs(share(ghost, east) - deep) < 0.03,
             qPrintable(QStringLiteral("12 m under the ground: %1, expected %2")
                            .arg(share(ghost, east))
                            .arg(deep)));
    // An opaque ground hides it all.
    look.opacity = 1.0;
    scene.water->setTableLook(look);
    input.opacity = 1.0;
    const QImage hidden = offscreen.draw(scene.renderer, input);
    QCOMPARE(hidden.pixelColor(west), bare.pixelColor(west));
    QCOMPARE(hidden.pixelColor(east), bare.pixelColor(east));
    // With no ground in front of it the table is drawn whole, however deep it lies.
    scene.mesh->setMesh(nullptr);
    input.opacity = 0.5;
    const QImage open = offscreen.draw(scene.renderer, input);
    open.save(outputDir() + QStringLiteral("/table_open.png"));
    QCOMPARE(open.pixelColor(west), QColor(255, 0, 0));
    QCOMPARE(open.pixelColor(east), QColor(255, 0, 0));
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
    // (0, 0): both cells; (1, 0): cell 0; (0, 1): cell 1; (2, 2): no wet cell's, no velocity.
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
    // Half a meter covers each cell in part: its level is its stage, below its corner-mean bed
    // plus its depth (2026-12-27; by 2 and 9 mm here).
    const double level0 = cellStage(layer, 0, 0.5);
    const double level1 = cellStage(layer, 1, 0.5);
    QVERIFY(level0 < cellLevel(layer, 0, 0.5) && level1 < cellLevel(layer, 1, 0.5) - 5e-3);
    QVERIFY(std::abs(texel(*second, vid(0, 0), 0) - ((level0 + level1) / 2.0 - bedOf(0, 0))) <
            2e-3);
    // (0, 1) is cell 1's alone: its stage, 21.1578 m, over the bed at 20.5 m.
    QVERIFY(std::abs(texel(*second, vid(0, 1), 0) - (level1 - bedOf(0, 1))) < 2e-3);
    // (0, 0): 2.25 m deep in frame 0, (21.3312 + 21.1578) / 2 - 20 = 1.2445 m in frame 1.
    QVERIFY(std::abs(texel(*first, vid(0, 0), 0) - 2.25f) < 1e-4);
    QVERIFY(std::abs(texel(*second, vid(0, 0), 0) - 1.2445f) < 2e-3);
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
    // 6 x 2 squares of 10 m, the bed rising 0.1 m/m to the east, under one level, 23.5 m, the
    // bed's height at x = 35 m: the shore crosses column 3, whose cells are wet in part.
    constexpr double kLevel = 23.5;
    WaterScene scene(grid(6, 2, kSpacing, eastRisingBed), {shoreDepths(kLevel)});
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
    // About 4 degrees down there; 45 at the middle of the second view.
    const QColor far = image.pixelColor(
        pixelOf(scene.camera, worldAt(scene.frame, 45.0, 85.0, kBaseHeight + 1.0)));
    scene.camera.lookAt(worldAt(scene.frame, 45.0, 45.0, kBaseHeight + 1.0), 60.0, 0.0, 45.0);
    const QImage tilted = offscreen.draw(scene.renderer, inputFor(scene.camera));
    QVERIFY(!tilted.isNull());
    tilted.save(outputDir() + QStringLiteral("/fresnel_tilted.png"));
    const QColor middling = tilted.pixelColor(200, 150);
    scene.camera.lookAt(worldAt(scene.frame, 45.0, 45.0, kBaseHeight + 1.0), 60.0, 0.0, 80.0);
    // Owner 2026-12-25: by day the sky it mirrors is the daylight's, pale at the horizon, so the
    // far water gains green and blue (its red hardly falls).
    QVERIFY2(far.blue() > middling.blue() + 60 && far.green() > middling.green() + 60,
             qPrintable(QStringLiteral("middling %1, far %2").arg(middling.name(), far.name())));
    // With the sun down it mirrors the backdrop's sky: darker, and bluer than it is green.
    GlobeRenderer::FrameInput night = inputFor(scene.camera);
    night.sunAltitude = -10.0;
    const QImage dark = offscreen.draw(scene.renderer, night);
    dark.save(outputDir() + QStringLiteral("/fresnel_night.png"));
    const QColor farNight =
        dark.pixelColor(pixelOf(scene.camera, worldAt(scene.frame, 45.0, 85.0, kBaseHeight + 1.0)));
    QVERIFY2(luminance(far) > luminance(farNight) + 50 && farNight.blue() > farNight.green() + 10,
             qPrintable(QStringLiteral("day %1, night %2").arg(far.name(), farNight.name())));
    // By day the sky is far brighter than the display's white, so a middling tilt mirrors a good
    // share of it (Schlick's second power, not the fifth, and at the daylight's strength): blue
    // over 56; 18 by the fifth, 30 at the display's strength. The body under it is darker (red
    // under 200, not 255).
    QVERIFY2(middling.blue() > 38 && middling.red() < 220,
             qPrintable(QStringLiteral("middling %1").arg(middling.name())));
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
    // The sky's green and blue fall (the red is the body's, which the wind's streaks shade).
    QVERIFY2(r.blue() < m.blue() - 10 && r.green() < m.green() - 10,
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
    // The water's sky (skySeen) carries the same glow as globe_sky.frag's: a mirror pool seen
    // toward the sun is warmer where the sun's glow is mirrored than with the sun behind the eye. Opaque black water without glint, so the glow is all that changes.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(30, 30, kSpacing, flatBed), {std::vector<float>(1800, 1.0f)});
    WaterLook look;
    look.shallow = look.deep = QColor(0, 0, 0);
    look.clarity = 0.05;
    look.waves = 0.0;
    look.glint = 0.0;
    look.shoreline = false;
    look.edgeWidth = 0.0;
    scene.water->setLook(look);
    // 60 m from the pool's middle, 40 degrees over the water, facing north; the middle mirrors the
    // sky 40 degrees over the northern horizon, where the sun stands (lower down the mirrored
    // daylight is near the display's white, and the glow with it).
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    scene.camera.lookAt(worldAt(scene.frame, 150.0, 150.0, kBaseHeight + 1.0), 60.0, 0.0, 50.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    input.sunAltitude = 40.0;
    input.sunAzimuth = 180.0;
    const QImage behind = offscreen.draw(scene.renderer, input);
    QVERIFY(!behind.isNull());
    input.sunAzimuth = 0.0;
    const QImage ahead = offscreen.draw(scene.renderer, input);
    behind.save(outputDir() + QStringLiteral("/glow_sun_behind.png"));
    ahead.save(outputDir() + QStringLiteral("/glow_sun_ahead.png"));
    const QColor warm = ahead.pixelColor(200, 150), cool = behind.pixelColor(200, 150);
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
    WaterScene scene(grid(6, 2, kSpacing, eastRisingBed), {shoreDepths(kLevel)});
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

namespace
{
/*! \brief Opaque water of one color, no glint and no boundary line: what varies is the optics'. */
WaterLook plainLook()
{
    WaterLook look;
    look.shallow = look.deep = QColor(60, 120, 140);
    look.clarity = 0.05;
    look.glint = 0.0;
    look.edgeWidth = 0.0;
    return look;
}

/*! \brief The mean of |a - b|'s luminance over \p area. */
double meanLuminanceDifference(const QImage &a, const QImage &b, const QRect &area)
{
    double sum = 0.0;
    int n = 0;
    for (int y = area.top(); y <= area.bottom(); ++y)
        for (int x = area.left(); x <= area.right(); ++x, ++n)
            sum += std::abs(luminance(a.pixelColor(x, y)) - luminance(b.pixelColor(x, y)));
    return sum / std::max(1, n);
}
} // namespace

void TestSceneWater::theRipplesShowWithoutTheHillshade()
{
    // Owner 2026-12-25 (a more realistic look): the ripples read all over the surface, not only
    // where the sun glints: a facet turned to the sun is lighter, one turned away darker, with
    // the hillshade off too. Opaque water of one color with no glint, seen from straight above
    // (the zenith mirrored, hardly any of it): the sun in the east and in the west light opposite
    // facets, so the two views differ by the relief; a mirror has none.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(9, 9, kSpacing, flatBed), {std::vector<float>(162, 1.0f)});
    // A pixel is about 7 cm: it resolves every ripple.
    scene.lookDown(45.0, 45.0, 30.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    QVERIFY(!input.hillshade);
    input.sunAltitude = 45.0;
    const QRect area(20, 20, 360, 260);
    double relief[2] = {0.0, 0.0};
    for (int rippled = 0; rippled < 2; ++rippled) {
        WaterLook look = plainLook();
        look.waves = rippled ? 1.0 : 0.0;
        scene.water->setLook(look);
        input.sunAzimuth = 90.0;
        const QImage east = offscreen.draw(scene.renderer, input);
        input.sunAzimuth = 270.0;
        const QImage west = offscreen.draw(scene.renderer, input);
        QVERIFY(!east.isNull() && !west.isNull());
        if (rippled) {
            east.save(outputDir() + QStringLiteral("/relief_sun_east.png"));
            west.save(outputDir() + QStringLiteral("/relief_sun_west.png"));
        }
        relief[rippled] = meanLuminanceDifference(east, west, area);
    }
    QVERIFY2(relief[0] < 0.5, qPrintable(QStringLiteral("mirror relief %1").arg(relief[0])));
    QVERIFY2(relief[1] > 5.0, qPrintable(QStringLiteral("rippled relief %1").arg(relief[1])));
}

void TestSceneWater::rippledWaterGlintsInGradedFlecks()
{
    // Owner 2026-12-25: the glint on rippled water was white blobs with hard edges. The capillary
    // waves no view resolves spread the mirrored sun, so a fleck is graded: most of the pixels the
    // sun lights are between the body's shade and white.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(9, 9, kSpacing, flatBed), {std::vector<float>(162, 1.0f)});
    WaterLook look = plainLook();
    look.glint = 1.0;
    scene.water->setLook(look);
    // Looking north 30 degrees down from 25 m (a pixel resolves the ripples), the sun ahead 30
    // degrees up: the view ray mirrors into it.
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    scene.camera.lookAt(worldAt(scene.frame, 45.0, 45.0, kBaseHeight + 1.0), 25.0, 0.0, 60.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    input.sunAltitude = 30.0;
    input.sunAzimuth = 0.0;
    const QImage ahead = offscreen.draw(scene.renderer, input);
    look.glint = 0.0;
    scene.water->setLook(look);
    const QImage unlit = offscreen.draw(scene.renderer, input);
    QVERIFY(!ahead.isNull() && !unlit.isNull());
    ahead.save(outputDir() + QStringLiteral("/glint_flecks.png"));
    // The pixels the sun lights, and the steps between neighbors (right and down) of over a
    // third of the range: a hard edge is one step, a graded one none.
    int lit = 0, steps = 0;
    for (int y = 0; y + 1 < ahead.height(); ++y)
        for (int x = 0; x + 1 < ahead.width(); ++x) {
            const double here = luminance(ahead.pixelColor(x, y));
            lit += here - luminance(unlit.pixelColor(x, y)) > 20.0 ? 1 : 0;
            steps += std::abs(here - luminance(ahead.pixelColor(x + 1, y))) > 90.0 ? 1 : 0;
            steps += std::abs(here - luminance(ahead.pixelColor(x, y + 1))) > 90.0 ? 1 : 0;
        }
    // Mirror-sharp facets step at every fleck's edge: one step to seven lit pixels here.
    QVERIFY2(lit > 4000 && steps * 10 < lit,
             qPrintable(QStringLiteral("%1 lit pixels, %2 steps").arg(lit).arg(steps)));
}

void TestSceneWater::farGlitterTwinkles()
{
    // Owner 2026-12-25: far out, where a pixel resolves no ripple, the sun's glitter twinkles: its
    // facets flash one at a time, so a fifth of a second (the wind's patches move 0.2 m, a small
    // part of a pixel) changes it. A mirror does not twinkle.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(30, 30, kSpacing, flatBed), {std::vector<float>(1800, 1.0f)});
    // Looking north 30 degrees down from 1.5 km, the sun ahead 30 degrees up.
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    scene.camera.lookAt(worldAt(scene.frame, 150.0, 150.0, kBaseHeight + 1.0), 1500.0, 0.0, 60.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    input.sunAltitude = 30.0;
    input.sunAzimuth = 0.0;
    const QPoint a = pixelOf(scene.camera, worldAt(scene.frame, 40.0, 40.0, kBaseHeight + 1.0));
    const QPoint b = pixelOf(scene.camera, worldAt(scene.frame, 260.0, 260.0, kBaseHeight + 1.0));
    const QPoint c = pixelOf(scene.camera, worldAt(scene.frame, 100.0, 260.0, kBaseHeight + 1.0));
    const QPoint d = pixelOf(scene.camera, worldAt(scene.frame, 200.0, 260.0, kBaseHeight + 1.0));
    const QRect pool(QPoint(c.x(), std::min(a.y(), b.y())), QPoint(d.x(), std::max(a.y(), b.y())));
    QVERIFY2(pool.width() > 20 && pool.height() > 20,
             qPrintable(QStringLiteral("pool %1 x %2").arg(pool.width()).arg(pool.height())));
    for (int rippled = 0; rippled < 2; ++rippled) {
        WaterLook look = plainLook();
        look.glint = 1.0;
        look.waves = rippled ? 1.0 : 0.0;
        scene.water->setLook(look);
        scene.water->setTime(0.0);
        const QImage t0 = offscreen.draw(scene.renderer, input);
        scene.water->setTime(0.2);
        const QImage t1 = offscreen.draw(scene.renderer, input);
        QVERIFY(!t0.isNull() && !t1.isNull());
        if (rippled) {
            t0.save(outputDir() + QStringLiteral("/twinkle_t0.png"));
            t1.save(outputDir() + QStringLiteral("/twinkle_t0.2.png"));
        }
        const int moved = differingIn(t0, t1, pool);
        if (!rippled) {
            QCOMPARE(moved, 0);
            continue;
        }
        QVERIFY2(moved > pool.width() * pool.height() / 4,
                 qPrintable(QStringLiteral("%1 of %2 pixels twinkled")
                                .arg(moved)
                                .arg(pool.width() * pool.height())));
        // Flecks, not a white slab: lit and unlit pixels side by side.
        QVERIFY2(luminanceSpread(t0, pool) > 30.0,
                 qPrintable(QStringLiteral("glitter spread %1").arg(luminanceSpread(t0, pool))));
    }
}

void TestSceneWater::theWavesNeverLineUp()
{
    // Owner 2026-12-25: four trains of waves alone repeat as a lattice (the glints stood in rows)
    // and cross as a weave. The wander shifts each along its heading and gathers them into groups,
    // one high where the one crossing it is low, and the chop breaks their crests, so a stretch of
    // water looks like no other: over shifts of 2 to 10 m the ripples hardly match themselves.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(9, 9, kSpacing, flatBed), {std::vector<float>(162, 1.0f)});
    scene.water->setLook(plainLook());
    // A pixel is about 7 cm, the view 29 m by 22 m.
    scene.lookDown(45.0, 45.0, 30.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    input.sunAltitude = 45.0;
    input.sunAzimuth = 90.0;
    const double meters = 2.0 * 29.0 / 400.0; // a sample: every second pixel
    double squares = 0.0, worst = 0.0;
    int shifts = 0;
    for (const double time : {0.0, 20.0, 40.0}) {
        scene.water->setTime(time);
        const QImage image = offscreen.draw(scene.renderer, input);
        QVERIFY(!image.isNull());
        if (time == 0.0)
            image.save(outputDir() + QStringLiteral("/no_lattice.png"));
        // The luminance less its mean, and the correlation of the ripples with themselves shifted.
        const int w = image.width() / 2, h = image.height() / 2;
        std::vector<double> l(std::size_t(w * h));
        double mean = 0.0, power = 0.0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                mean += l[std::size_t(y * w + x)] = luminance(image.pixelColor(2 * x, 2 * y));
        mean /= double(w * h);
        for (double &v : l) {
            v -= mean;
            power += v * v;
        }
        power /= double(w * h);
        for (int dy = -70; dy <= 70; dy += 2)
            for (int dx = 0; dx <= 70; dx += 2) {
                const double lag = std::hypot(dx, dy) * meters;
                if (lag < 2.0 || lag > 10.0)
                    continue;
                double sum = 0.0;
                int n = 0;
                for (int y = std::max(0, -dy); y < std::min(h, h - dy); ++y)
                    for (int x = 0; x < w - dx; ++x, ++n)
                        sum += l[std::size_t(y * w + x)] * l[std::size_t((y + dy) * w + x + dx)];
                const double correlation = sum / std::max(1, n) / power;
                squares += correlation * correlation;
                ++shifts;
                if (lag >= 5.0)
                    worst = std::max(worst, correlation);
            }
    }
    const double typical = std::sqrt(squares / shifts);
    // Without the groups 0.177, without the shifts 0.204 (and 0.47 at the worst shift).
    QVERIFY2(typical < 0.168, qPrintable(QStringLiteral("typical correlation %1").arg(typical)));
    QVERIFY2(worst < 0.44, qPrintable(QStringLiteral("correlation %1 at its worst").arg(worst)));
}

void TestSceneWater::theGustsShadeOnlyFarWater()
{
    // Owner 2026-12-25: up close the wind's patches stained the body (dark blotches tens of
    // meters wide); there the ripples show the gusts, so the patches shade the body only where a
    // pixel cannot resolve the ripples (farWaterKeepsItsTexture). Up close, the wind carrying
    // another patch over the view leaves its mean shade alone.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(9, 9, kSpacing, flatBed), {std::vector<float>(162, 1.0f)});
    scene.water->setLook(plainLook());
    scene.lookDown(45.0, 45.0, 30.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    const QRect area(20, 20, 360, 260);
    // Over 90 s the wind carries two patches' width over the view.
    double least = 255.0, most = 0.0;
    for (double time : {0.0, 15.0, 30.0, 45.0, 60.0, 75.0, 90.0}) {
        scene.water->setTime(time);
        const QImage image = offscreen.draw(scene.renderer, input);
        QVERIFY(!image.isNull());
        const double mean = meanLuminance(image, area);
        least = std::min(least, mean);
        most = std::max(most, mean);
    }
    // Shading the body there moves the mean by 9 steps.
    QVERIFY2(most - least < 2.0,
             qPrintable(QStringLiteral("mean luminance %1 to %2").arg(least).arg(most)));
}

void TestSceneWater::farWaterMirrorsTheSkyInStreaks()
{
    // Owner 2026-12-25 ("further away it doesn't look like water"): with every ripple under a
    // pixel, far water was one flat tint. At a middling tilt it mirrors a good share of the day's
    // sky, in the streaks the wind draws; a mirror has no streaks (but the clouds).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(30, 30, kSpacing, flatBed), {std::vector<float>(1800, 1.0f)});
    // Opaque red water: what is not red is the sky.
    WaterLook look = plainLook();
    look.shallow = look.deep = QColor(255, 0, 0);
    scene.water->setLook(look);
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const QRect area(140, 110, 120, 80);
    const Vec3d middle = worldAt(scene.frame, 150.0, 150.0, kBaseHeight + 1.0);
    const auto draw = [&](double range, const char *name) {
        scene.camera.lookAt(middle, range, 0.0, 55.0);
        GlobeRenderer::FrameInput input = inputFor(scene.camera);
        input.sunAzimuth = 180.0; // behind the eye: no glow in the mirrored sky
        const QImage image = offscreen.draw(scene.renderer, input);
        image.save(outputDir() + QStringLiteral("/far_sky_%1.png").arg(QLatin1String(name)));
        return image;
    };
    const QImage far = draw(600.0, "far");
    look.waves = 0.0;
    scene.water->setLook(look);
    const QImage mirror = draw(600.0, "mirror");
    QVERIFY(!far.isNull() && !mirror.isNull());
    // The texture across the view (along it the sky pales toward the horizon): how much pixels
    // six apart, 10 m, differ. The gusts' 45 m patches alone hardly do.
    const auto texture = [&area](const QImage &image) {
        double squares = 0.0;
        for (int y = area.top(); y <= area.bottom(); ++y)
            for (int x = area.left(); x <= area.right() - 6; ++x) {
                const double d =
                    luminance(image.pixelColor(x, y)) - luminance(image.pixelColor(x + 6, y));
                squares += d * d;
            }
        return std::sqrt(squares / (area.height() * (area.width() - 6)));
    };
    const double farSky = meanLuminance(far, area);
    // 87; 71 at the near water's share of it, 77 at the display's strength.
    QVERIFY2(farSky > 80.0, qPrintable(QStringLiteral("far sky %1").arg(farSky)));
    // 3.3; without the streaks 2.3, without the sky's or the body's share of them 1.4 and 2.1.
    const double streaked = texture(far);
    const double still = texture(mirror);
    QVERIFY2(streaked > 2.8 && still < 1.8,
             qPrintable(QStringLiteral("texture %1, a mirror's %2").arg(streaked).arg(still)));
}

void TestSceneWater::rippledWaterIsGlossyByDay()
{
    // Owner 2026-12-25 ("missing the plastic and reflective look real water demonstrates"): tilted
    // and up close, by day, the water mirrors white clouds on a deep blue, and its ripples break
    // them into bright and dark flecks. Not from above (the map keeps its colors), not at night.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(30, 30, kSpacing, flatBed), {std::vector<float>(1800, 1.0f)});
    // Opaque black water: all there is to see is what it mirrors.
    WaterLook look = plainLook();
    look.shallow = look.deep = QColor(0, 0, 0);
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const QRect area(50, 50, 300, 200);
    const Vec3d middle = worldAt(scene.frame, 150.0, 150.0, kBaseHeight + 1.0);
    const auto draw = [&](double waves, double range, double tilt, double altitude,
                          const char *name) {
        look.waves = waves;
        scene.water->setLook(look);
        scene.camera.lookAt(middle, range, 0.0, tilt);
        GlobeRenderer::FrameInput input = inputFor(scene.camera);
        input.sunAzimuth = 180.0; // behind the eye: no glow in the mirrored sky
        input.sunAltitude = altitude;
        const QImage image = offscreen.draw(scene.renderer, input);
        image.save(outputDir() + QStringLiteral("/gloss_%1.png").arg(QLatin1String(name)));
        return image;
    };
    const QImage mirror = draw(0.0, 30.0, 60.0, 45.0, "mirror");
    const QImage rippled = draw(1.0, 30.0, 60.0, 45.0, "rippled");
    const QImage closest = draw(1.0, 6.0, 60.0, 45.0, "closest");
    const QImage above = draw(1.0, 30.0, 0.0, 45.0, "above");
    const QImage night = draw(0.0, 30.0, 60.0, -10.0, "night");
    // How much neighbors two pixels apart differ: at 6 m that is the finest ripples.
    const auto fine = [&area](const QImage &image) {
        double squares = 0.0;
        for (int y = area.top(); y <= area.bottom(); ++y)
            for (int x = area.left(); x <= area.right() - 2; ++x) {
                const double d =
                    luminance(image.pixelColor(x, y)) - luminance(image.pixelColor(x + 2, y));
                squares += d * d;
            }
        return std::sqrt(squares / (area.height() * (area.width() - 2)));
    };
    // Without the clouds 88 and 66, at the display's strength 61 and 46.
    QVERIFY2(meanLuminance(mirror, area) > 108.0 && meanLuminance(rippled, area) > 80.0,
             qPrintable(QStringLiteral("mirror %1 (127), rippled %2 (93)")
                            .arg(meanLuminance(mirror, area))
                            .arg(meanLuminance(rippled, area))));
    QVERIFY2(luminanceSpread(rippled, area) > 14.0, // 17.5; at the display's strength 10.6
             qPrintable(QStringLiteral("flecks %1").arg(luminanceSpread(rippled, area))));
    QVERIFY2(fine(closest) > 6.5, // 7.4; without the finest ripples 5.7
             qPrintable(QStringLiteral("finest ripples %1").arg(fine(closest))));
    // From above 3; with all of the gloss 13. At night 3; with the clouds 33.
    QVERIFY2(meanLuminance(above, area) < 7.0,
             qPrintable(QStringLiteral("from above %1").arg(meanLuminance(above, area))));
    QVERIFY2(luminanceSpread(night, area) < 8.0,
             qPrintable(QStringLiteral("at night %1").arg(luminanceSpread(night, area))));
}

void TestSceneWater::theCurrentCarriesTheRipplesWithoutAJump()
{
    // The flow map's two phases take turns: the one that starts over (every kFlowPeriod) weighs
    // nothing then, so 0.02 s move the ripples hardly at all, whenever they are.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(9, 9, kSpacing, flatBed), {std::vector<float>(162, 1.0f)});
    scene.water->setLook(plainLook());
    flowEast(scene, 1.0f);
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    scene.camera.lookAt(worldAt(scene.frame, 45.0, 45.0, kBaseHeight + 1.0), 30.0, 0.0, 55.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    const auto draw = [&](double time) {
        scene.water->setTime(time);
        return offscreen.draw(scene.renderer, input);
    };
    const QRect area(50, 50, 300, 200);
    constexpr double kTurn = WaterPass::kFlowPeriod;
    const double turn = meanLuminanceDifference(draw(kTurn - 0.01), draw(kTurn + 0.01), area);
    const double second = meanLuminanceDifference(draw(kTurn), draw(kTurn + 1.0), area);
    // 2.3 and 12; 13 where the phase that starts over is all there is.
    QVERIFY2(
        turn < 0.4 * second,
        qPrintable(QStringLiteral("0.02 s move it by %1, a second by %2").arg(turn).arg(second)));
}

void TestSceneWater::theCellsEdgesDrawNoLines()
{
    // The surface is flat facets: where two of unlike slopes meet, the pixel's size on them jumps,
    // and with it the share of the ripples it resolves. On level water it does not (2026-12-25).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // A crease across the view: level to the south, rising 8 % to the north.
    std::vector<float> depths;
    for (int row = 0; row < 30; ++row)
        for (int column = 0; column < 60; ++column)
            depths.push_back(float(1.0 + 0.08 * kSpacing * std::max(0, row - 14)));
    WaterScene scene(grid(30, 30, kSpacing, flatBed), {depths});
    WaterLook look = plainLook();
    look.shallow = look.deep = QColor(0, 0, 0);
    scene.water->setLook(look);
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    scene.camera.lookAt(worldAt(scene.frame, 150.0, 150.0, kBaseHeight + 1.0), 90.0, 0.0, 66.0);
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const QImage image = offscreen.draw(scene.renderer, inputFor(scene.camera));
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/facet_edges.png"));
    // A line across the view steps the same way all along its row (the ripples do not).
    double line = 0.0;
    for (int y = 60; y < 260; ++y) {
        std::vector<double> steps;
        for (int x = 50; x < 350; ++x) {
            const auto l = [&](int row) { return luminance(image.pixelColor(x, row)); };
            steps.push_back(l(y + 1) - l(y) - 0.5 * (l(y) - l(y - 1) + l(y + 2) - l(y + 1)));
        }
        std::nth_element(steps.begin(), steps.begin() + 150, steps.end());
        line = std::max(line, std::abs(steps[150]));
    }
    // 0.1; by the facets' own pixel size 3.8.
    QVERIFY2(line < 1.0, qPrintable(QStringLiteral("a line steps by %1").arg(line)));
}

void TestSceneWater::farWaterHidesMoreOfItsBed()
{
    // Owner 2026-12-25: far water showed so much of the cells under it that it read as a tint on
    // them. The share of the bed that shows through (a white bed's image less a black one's) is
    // smaller far off, in water at the least opacity and in deeper water alike.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    Offscreen offscreen(*device.rhi, QSize(400, 300));
    QVERIFY(offscreen.ok);
    const QRect area(140, 110, 120, 80);
    for (const float depth : {0.2f, 1.0f}) {
        WaterScene scene(grid(30, 30, kSpacing, flatBed), {std::vector<float>(1800, depth)});
        WaterLook look;
        look.edgeWidth = 0.0;
        look.glint = 0.0;
        scene.water->setLook(look);
        const auto shown = [&](double range) {
            scene.lookDown(150.0, 150.0, range);
            double bed[2] = {0.0, 0.0};
            for (const int white : {0, 1}) {
                auto colors = std::make_shared<MeshColorsSnapshot>();
                colors->colors.assign(std::size_t(scene.layer.cellCount()),
                                      white ? 0xffffffffu : 0xff000000u);
                colors->cellCount = scene.layer.cellCount();
                colors->revision = (quint64(1) << 43) + quint64(range) * 2 + quint64(white);
                scene.mesh->setColors(colors);
                const QImage image = offscreen.draw(scene.renderer, inputFor(scene.camera));
                bed[white] = meanLuminance(image, area);
            }
            return (bed[1] - bed[0]) / 255.0;
        };
        const double nearby = shown(40.0);
        const double far = shown(900.0);
        // Shallow water by the least opacity's gain (0.49 of the near share), deeper water by the
        // light's longer way (0.43; 0.55 by the least opacity's gain alone).
        QVERIFY2(far < (depth < 0.5f ? 0.6 : 0.5) * nearby,
                 qPrintable(QStringLiteral("%1 m deep: the bed shows %2 near, %3 far")
                                .arg(depth)
                                .arg(nearby)
                                .arg(far)));
    }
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
            // The water's own green over red (the daylight it mirrors, 2026-12-25) is no line.
            const QColor body = image.pixelColor(from, row);
            const int sheen = body.green() - body.red();
            double width = 0.0;
            double moment = 0.0;
            for (int x = from; x <= to; ++x) {
                const QColor c = image.pixelColor(x, row);
                const double share = std::max(0, c.green() - c.red() - sheen) / 255.0;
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

void TestSceneWater::aShoreWithNoLineFeathersIntoTheGround()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // Owner 2026-12-27 ("the edge outlines are too definitive"): red water so clear that only its
    // least opacity (0.6) hides the gray bed, over the bed rising 0.1 m/m to the east, ending
    // where the level meets the bed (x = 35 m). With a boundary line (an invisible one here) the
    // floor holds up to the boundary; with none it eases in from the boundary over 0.05 m of
    // depth or 8 logical pixels of water, whichever it meets first.
    constexpr double kLevel = 23.5;
    constexpr double kFloor = 0.6;
    WaterScene scene(grid(6, 2, kSpacing, eastRisingBed), {shoreDepths(kLevel)});
    WaterLook look = flatLook(QColor(255, 0, 0));
    look.clarity = 1000.0;
    look.minimumDepth = 0.0;
    look.minimumOpacity = kFloor;
    look.edgeColor = QColor(0, 0, 0, 0);
    const auto smooth = [](double edge, double x) {
        const double t = std::clamp(x / edge, 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    };
    int byDepth = 0;  // samples the depth brought to the floor before the pixels would have
    int byPixels = 0; // and the other way around
    // From far off 0.05 m of depth is a few pixels of water; close up, on a larger target, 8
    // pixels are about a centimeter.
    struct View {
        double range;
        QSize size;
    };
    for (const View &view : {View{30.0, QSize(400, 300)}, View{5.0, QSize(1600, 1200)}})
        for (const double dpr : {1.0, 2.0}) {
            const double range = view.range;
            Offscreen offscreen(*device.rhi, view.size);
            QVERIFY(offscreen.ok);
            scene.camera.setViewportSize(view.size);
            scene.lookDown(34.5, 10.0, range);
            GlobeRenderer::FrameInput input = inputFor(scene.camera);
            input.devicePixelRatio = dpr;
            const auto drawn = [&](double edgeWidth, double opacity) {
                look.edgeWidth = edgeWidth;
                look.opacity = opacity;
                scene.water->setLook(look);
                return offscreen.draw(scene.renderer, input);
            };
            const QImage lined = drawn(1.5, 1.0);
            const QImage soft = drawn(0.0, 1.0);
            const QImage bare = drawn(0.0, 0.0);
            QVERIFY(!lined.isNull() && !soft.isNull() && !bare.isNull());
            const QString tag = QStringLiteral("range%1_dpr%2").arg(range).arg(dpr);
            soft.save(outputDir() + QStringLiteral("/shore_soft_%1.png").arg(tag));
            lined.save(outputDir() + QStringLiteral("/shore_lined_%1.png").arg(tag));
            const std::optional<QPointF> shore =
                scene.camera.pixelAt(worldAt(scene.frame, 35.0, 10.0, kLevel));
            const std::optional<QPointF> inland =
                scene.camera.pixelAt(worldAt(scene.frame, 34.0, 10.0, kLevel));
            QVERIFY(shore && inland);
            const double perMeter = shore->x() - inland->x(); // the water lies to the west
            QVERIFY2(perMeter > 5.0, qPrintable(QString::number(perMeter)));
            const int row = int(std::floor(shore->y()));
            // The share of the bed's green a pixel hides.
            const auto hidden = [&](const QImage &image, int x) {
                return 1.0 - double(image.pixelColor(x, row).green()) /
                                 std::max(1, bare.pixelColor(x, row).green());
            };
            for (const int pixels : {2, 3, 5, 7, 10, 14, 20, 30, 60}) {
                const int x = int(std::floor(shore->x())) - pixels;
                QVERIFY(x >= 0);
                const double inside = shore->x() - (x + 0.5); // device pixels of water
                const double over = 0.1 * inside / perMeter;  // meters of depth
                const double depthEase = smooth(0.05, over);
                const double pixelEase = smooth(8.0 * dpr, inside);
                byDepth += depthEase > pixelEase + 0.3 ? 1 : 0;
                byPixels += pixelEase > depthEase + 0.3 ? 1 : 0;
                const double expected = kFloor * std::max(depthEase, pixelEase);
                const QString report =
                    QStringLiteral("range %1 m, dpr %2, %3 px (%4 m) inside the shore: no line "
                                   "hides %5 (expected %6), a line %7")
                        .arg(range)
                        .arg(dpr)
                        .arg(inside)
                        .arg(over)
                        .arg(hidden(soft, x))
                        .arg(expected)
                        .arg(hidden(lined, x));
                QVERIFY2(std::abs(hidden(soft, x) - expected) <= 0.1, qPrintable(report));
                QVERIFY2(hidden(lined, x) >= kFloor - 0.1, qPrintable(report));
            }
            // Past the shore nothing is drawn either way.
            const int dry = int(std::floor(shore->x())) + 3;
            QVERIFY2(std::abs(hidden(soft, dry)) <= 0.03 && std::abs(hidden(lined, dry)) <= 0.03,
                     qPrintable(QStringLiteral("%1: %2, %3")
                                    .arg(tag)
                                    .arg(hidden(soft, dry))
                                    .arg(hidden(lined, dry))));
        }
    // Both rules were at work, each where the other alone would have given another answer.
    QVERIFY2(byDepth >= 2 && byPixels >= 2,
             qPrintable(QStringLiteral("by depth %1, by pixels %2").arg(byDepth).arg(byPixels)));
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

namespace
{

constexpr double kChannelLevel = kBaseHeight + 1.25; ///< The look review's water level, meters.

/*!
 * \brief The look review's bed: a sinuous channel 1.6 m deep in gently rolling sand, with a bar
 *        that stands just out of the water at the channel's level.
 */
double channelBed(double x, double y)
{
    const double e = x - kX0;
    const double n = y - kY0;
    const double center = 100.0 + 28.0 * std::sin(2.0 * M_PI * e / 260.0);
    const double halfWidth = 26.0 + 8.0 * std::sin(2.0 * M_PI * e / 170.0 + 1.0);
    const double off = std::abs(n - center);
    const double d = off / halfWidth;
    const double bank =
        1.6 + 0.03 * std::max(0.0, off - halfWidth) + 0.2 * std::sin(e / 17.0) * std::cos(n / 13.0);
    const double channel = d < 1.0 ? 1.6 * (1.0 - d * d) : 0.0;
    const double bar = 1.3 * std::exp(-((e - 150.0) * (e - 150.0) / 900.0 +
                                        (n - center - 5.0) * (n - center - 5.0) / 50.0));
    return kBaseHeight + bank - channel + bar;
}

/*! \brief grid()'s cells' depths under kChannelLevel over channelBed (each at its corners' mean). */
std::vector<float> channelDepths(int nx, int ny, double spacing)
{
    const auto bed = [spacing](int i, int j) {
        return channelBed(kX0 + i * spacing, kY0 + j * spacing);
    };
    std::vector<float> depths;
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const double lower = (bed(i, j) + bed(i + 1, j) + bed(i + 1, j + 1)) / 3.0;
            const double upper = (bed(i, j) + bed(i + 1, j + 1) + bed(i, j + 1)) / 3.0;
            depths.push_back(float(std::max(0.0, kChannelLevel - lower)));
            depths.push_back(float(std::max(0.0, kChannelLevel - upper)));
        }
    return depths;
}

/*! \brief Every cell one sand color (straight RGBA8, red lowest). */
std::shared_ptr<const MeshColorsSnapshot> sandCells(int cellCount)
{
    static quint64 revision = quint64(1) << 41;
    auto colors = std::make_shared<MeshColorsSnapshot>();
    colors->colors.assign(std::size_t(cellCount), 0xff80b6d4u);
    colors->cellCount = cellCount;
    colors->revision = ++revision;
    return colors;
}

} // namespace

void TestSceneWater::channelLook()
{
    // For the owner's review, not a check (2026-12-25, "more realistic"): a channel in sand, 300 m
    // by 200 m, flowing east at 0.5 m/s, seen low along the reach and toward the sun, with the
    // default look, the Clear preset, and the default without its boundary line and least
    // opacity. Images in tests/output/globe3d/p5/look/channel_<view>_<look>.png.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    constexpr int kNx = 120;
    constexpr int kNy = 80;
    constexpr double kCell = 2.5;
    WaterScene scene(grid(kNx, kNy, kCell, channelBed), {channelDepths(kNx, kNy, kCell)});
    scene.mesh->setColors(sandCells(scene.layer.cellCount()));
    flowEast(scene, 0.5f);
    const QSize size(1200, 800);
    scene.camera.setViewportSize(size);
    scene.camera.setMode(SceneCameraModel::Mode::Perspective);
    Offscreen offscreen(*device.rhi, size);
    QVERIFY(offscreen.ok);
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT "/look");
    QDir().mkpath(dir);

    WaterLook soft;
    soft.edgeWidth = 0.0;
    soft.minimumOpacity = 0.0;
    WaterLook clear = lookOf(OpenSWMM::Render::WaterSurfaceStyle::Clear);
    struct Look {
        const char *name;
        WaterLook look;
    };
    struct View {
        const char *name;
        double east, north, range, heading, tilt;
    };
    for (const View &view : {View{"along", 150.0, 100.0, 110.0, 80.0, 72.0},
                             View{"sunward", 150.0, 100.0, 90.0, 315.0, 58.0},
                             View{"near", 120.0, 96.0, 22.0, 300.0, 62.0},
                             View{"far", 150.0, 100.0, 500.0, 315.0, 50.0},
                             View{"plan", 150.0, 100.0, 330.0, 0.0, 0.0}}) {
        scene.camera.lookAt(worldAt(scene.frame, view.east, view.north, kChannelLevel), view.range,
                            view.heading, view.tilt);
        GlobeRenderer::FrameInput input = inputFor(scene.camera);
        input.hillshade = true;
        for (const Look &look :
             {Look{"default", WaterLook()}, Look{"clear", clear}, Look{"soft", soft}}) {
            scene.water->setLook(look.look);
            for (const double time : {0.0, 1.7}) {
                if (time > 0.0 && qstrcmp(look.name, "default") != 0)
                    continue;
                scene.water->setTime(time);
                const QImage image = offscreen.draw(scene.renderer, input);
                QVERIFY(!image.isNull());
                image.save(dir + QStringLiteral("/channel_%1_%2%3.png")
                                     .arg(QLatin1String(view.name), QLatin1String(look.name),
                                          time > 0.0 ? QStringLiteral("_t1.7") : QString()));
            }
        }
    }
}

void TestSceneWater::theWaterCost()
{
    // For the owner's review, not a check (2026-12-25: "maintaining the computational efficiency"):
    // what the water adds to a frame. A pool 3 km across fills a 3840 x 2160 target; the median
    // time of a frame (an offscreen frame ends when the GPU has drawn it) with the water off, as
    // a mirror (no ripples), with the default look, and with the foam on, near (a pixel resolves
    // the ripples) and far (it resolves few). The times go to
    // tests/output/globe3d/p5/look/water_cost_<GLOBE_WATER_COST>.txt.
    const QString tag = qEnvironmentVariable("GLOBE_WATER_COST");
    if (tag.isEmpty())
        QSKIP("Optional cost review: GLOBE_WATER_COST=<a name for the run>");
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    WaterScene scene(grid(30, 30, 100.0, flatBed), {std::vector<float>(1800, 1.0f)});
    flowEast(scene, 0.5f);
    const QSize size(3840, 2160);
    scene.camera.setViewportSize(size);
    Offscreen offscreen(*device.rhi, size);
    QVERIFY(offscreen.ok);
    const auto median = [&](const GlobeRenderer::FrameInput &input) {
        std::vector<double> ms;
        for (int frame = 0; frame < 140; ++frame) {
            scene.water->setTime(0.016 * frame);
            QElapsedTimer timer;
            timer.start();
            QRhiCommandBuffer *commands = nullptr;
            if (device.rhi->beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess)
                return -1.0;
            const bool drawn =
                scene.renderer.render(device.rhi.get(), commands, offscreen.target.get(), input);
            device.rhi->endOffscreenFrame();
            if (!drawn)
                return -1.0;
            if (frame >= 20)
                ms.push_back(double(timer.nsecsElapsed()) * 1e-6);
        }
        std::sort(ms.begin(), ms.end());
        return ms[ms.size() / 2];
    };
    WaterLook off;
    off.opacity = 0.0;
    WaterLook mirror;
    mirror.waves = 0.0;
    WaterLook foam;
    foam.shoreline = true;
    foam.shorelineWidth = 2.0;
    QString report;
    for (const double range : {120.0, 2500.0}) {
        scene.camera.setMode(SceneCameraModel::Mode::Perspective);
        scene.camera.lookAt(worldAt(scene.frame, 1500.0, 1500.0, kBaseHeight + 1.0), range, 0.0,
                            range < 1000.0 ? 50.0 : 0.0);
        GlobeRenderer::FrameInput input = inputFor(scene.camera);
        input.hillshade = true;
        struct Case {
            const char *name;
            WaterLook look;
        };
        double base = 0.0;
        for (const Case &c : {Case{"off", off}, Case{"mirror", mirror},
                              Case{"default", WaterLook()}, Case{"foam", foam}}) {
            scene.water->setLook(c.look);
            const double time = median(input);
            QVERIFY(time > 0.0);
            if (qstrcmp(c.name, "off") == 0)
                base = time;
            report += QStringLiteral("range %1 m  %2  frame %3 ms  water %4 ms\n")
                          .arg(range, 6, 'f', 0)
                          .arg(QLatin1String(c.name), -8)
                          .arg(time, 7, 'f', 3)
                          .arg(time - base, 7, 'f', 3);
        }
    }
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT "/look");
    QDir().mkpath(dir);
    QFile file(dir + QStringLiteral("/water_cost_%1.txt").arg(tag));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write(report.toUtf8());
    qInfo().noquote() << report;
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
                // Red, if a darker one under the daylight it mirrors at the tilt (2026-12-25); a
                // cell showing through is gray, its green 128.
                if (image.pixelColor(pixel).green() > 80 && lost++ == 0)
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
