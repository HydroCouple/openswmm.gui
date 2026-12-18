/**
 * @file      mesh_locator_harness.h
 * @brief     The 3D mesh tests' offscreen harness (Scalability S2 and S3): a QRhi device and
 *            render target, level and bumpy terrains, the globe3d_mesh fixture loaded as the
 *            app loads it (Loaded), the mesh on a level terrain drawn by the prism decal and by
 *            the locator from the same cameras (Scene), synthetic fields and grids, and the
 *            picture comparison (differing, boxBlurred, differenceImage). Shared by
 *            test_scene_mesh_locator.cpp and test_scene_mesh_values.cpp; each test target defines
 *            SCENE_TEST_OUTPUT for the files Scene writes.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#ifndef OPENSWMMVIS_TESTS_MESH_LOCATOR_HARNESS_H
#define OPENSWMMVIS_TESTS_MESH_LOCATOR_HARNESS_H

#include "layers/swmm2dresultslayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "project/openswmmvisworkspace.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/heightfield.h"
#include "scene/meshbed.h"
#include "scene/meshlocator.h"
#include "scene/meshpass.h"
#include "scene/meshsnapshot.h"
#include "scene/scenecameramodel.h"
#include "scene/surfacekind.h"
#include "scene/tilepyramid.h"
#include "swmmvisprojectwindow.h"
#include "particletrace_fixture.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOffscreenSurface>
#include <QQuickWindow>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QTest>

#include <rhi/qrhi.h>

#if defined(Q_OS_MACOS)
#include <mach/mach.h>
#endif

#include <algorithm>
#include <cstring>
#include <cmath>
#include <optional>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <vector>

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

namespace mesh_harness
{

struct Device {
    std::unique_ptr<QOffscreenSurface> surface;
    std::unique_ptr<QRhi> rhi; // Last, so it goes first.
};

/*! \brief test_scene_mesh_scale.cpp's device: Metal on macOS, else GL with texture arrays. */
inline Device openDevice(QRhi::Flags flags = {})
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

inline double msSince(const QElapsedTimer &clock)
{
    return double(clock.nsecsElapsed()) / 1e6;
}

/*! \brief The median of the positive values; 0 when there is none. */
inline double median(std::vector<double> values)
{
    std::erase_if(values, [](double v) { return !(v > 0.0); });
    if (values.empty())
        return 0.0;
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

/*! \brief Scalability S2 Slice C: this process's footprint (test_scene_mesh_scale.cpp's). */
inline qint64 footprintBytes()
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

inline double mib(qint64 bytes)
{
    return double(bytes) / (1024.0 * 1024.0);
}

inline GlobeRenderer::FrameInput inputFor(const SceneCameraModel &camera)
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

/*! \brief One render target kept across frames (test_scene_mesh_scale.cpp's Target). */
struct Target {
    QRhi &rhi;
    std::unique_ptr<QRhiTexture> color;
    std::unique_ptr<QRhiTexture> depth;
    std::unique_ptr<QRhiTextureRenderTarget> target;
    std::unique_ptr<QRhiRenderPassDescriptor> pass;
    bool ok = false;

    Target(QRhi &device, const QSize &size) : rhi(device)
    {
        color.reset(rhi.newTexture(QRhiTexture::RGBA8, size, 1,
                                   QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        depth.reset(rhi.newTexture(QRhiTexture::D32F, size, 1, QRhiTexture::RenderTarget));
        if (!color->create() || !depth->create())
            return;
        QRhiTextureRenderTargetDescription description{QRhiColorAttachment(color.get())};
        description.setDepthTexture(depth.get());
        target.reset(rhi.newTextureRenderTarget(description));
        pass.reset(target->newCompatibleRenderPassDescriptor());
        target->setRenderPassDescriptor(pass.get());
        ok = target->create();
    }

    double frame(GlobeRenderer &renderer, const GlobeRenderer::FrameInput &input,
                 QImage *image = nullptr)
    {
        QElapsedTimer clock;
        clock.start();
        QRhiCommandBuffer *commands = nullptr;
        if (rhi.beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess)
            return -1.0;
        const bool ok = renderer.render(&rhi, commands, target.get(), input);
        QRhiReadbackResult readback;
        if (image) {
            QRhiResourceUpdateBatch *batch = rhi.nextResourceUpdateBatch();
            batch->readBackTexture(QRhiReadbackDescription(color.get()), &readback);
            commands->resourceUpdate(batch);
        }
        rhi.endOffscreenFrame();
        const double ms = msSince(clock);
        if (!ok)
            return -1.0;
        if (image) {
            *image = QImage(reinterpret_cast<const uchar *>(readback.data.constData()),
                            readback.pixelSize.width(), readback.pixelSize.height(),
                            QImage::Format_RGBA8888)
                         .copy();
            if (rhi.isYUpInFramebuffer())
                *image = image->flipped(Qt::Vertical);
        }
        return ms;
    }
};

/*! \brief A terrain at one height everywhere (test_scene_mesh_scale.cpp's PlateauHeights), its
 *         tiles at every zoom to \p zoom (a DEM's maxDataZoom: 10 a coarse one, 20 a lidar one). */
class PlateauHeights : public HeightTileProvider
{
public:
    explicit PlateauHeights(float height, int zoom = 10) : m_height(height), m_zoom(zoom)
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
    int maxDataZoom() const override { return m_zoom; }
    double maxCachedHeight() const override { return m_height; }
    quint64 revision() const override { return 1; }

private:
    float m_height;
    int m_zoom;
    std::shared_ptr<HeightTile> m_tile;
};

inline QSize frameSize()
{
    const QStringList parts = qEnvironmentVariable("GLOBE_SCALE_SIZE").split(QLatin1Char('x'));
    const int width = parts.size() == 2 ? parts[0].toInt() : 0;
    const int height = parts.size() == 2 ? parts[1].toInt() : 0;
    return width > 0 && height > 0 ? QSize(width, height) : QSize(1920, 1080);
}

inline QString modelFor(const QString &h5)
{
    QString inp = qEnvironmentVariable("GLOBE_MESH_INP");
    if (inp.isEmpty()) {
        QString base = h5;
        if (base.endsWith(QLatin1String(".2d.h5")))
            base.chop(6);
        inp = base + QStringLiteral(".inp");
    }
    return inp;
}

/*! \brief A model and its 2D results, as the app adds them (test_scene_mesh_scale.cpp's). */
/*!
 * \brief A terrain of bumps, \p amplitude meters about \p base every \p period meters each
 *        way around (lon0, lat0), over a swell of \p swell meters every \p swellPeriod along
 *        the longitude: test_scene_mesh.cpp's BumpHeights with each tile's own height range, as
 *        the terrain source records it. Every tile asked for is made (as if cached).
 */
class BumpHeights : public HeightTileProvider
{
public:
    BumpHeights(double base, double amplitude, double period, double lon0, double lat0,
                double swell, double swellPeriod)
        : m_base(base), m_amplitude(amplitude), m_period(period), m_lon0(lon0), m_lat0(lat0),
          m_swell(swell), m_swellPeriod(swellPeriod)
    {
    }
    std::shared_ptr<const HeightTile> heightTile(const TileId &id, bool) override
    {
        auto &slot = m_tiles[std::tuple(id.z, id.x, id.y)];
        if (slot)
            return slot;
        auto tile = std::make_shared<HeightTile>();
        tile->texels.assign(
            std::size_t(HeightTile::kSize * HeightTile::kSize * HeightTile::kChannels), 0.0f);
        const TileBounds b = TilePyramid::bounds(id);
        const auto mercator = [](double latDeg) {
            return std::asinh(std::tan(latDeg * M_PI / 180.0));
        };
        const double yNorth = mercator(b.north);
        const double ySouth = mercator(b.south);
        constexpr double n = HeightTile::kSize - 1;
        const double eastMeters = 111320.0 * std::cos(m_lat0 * M_PI / 180.0);
        float low = std::numeric_limits<float>::infinity();
        float high = -std::numeric_limits<float>::infinity();
        for (int j = 0; j < HeightTile::kSize; ++j)
            for (int i = 0; i < HeightTile::kSize; ++i) {
                const double lon = b.west + (b.east - b.west) * i / n;
                const double y = yNorth - (yNorth - ySouth) * j / n;
                const double lat = std::atan(std::sinh(y)) * 180.0 / M_PI;
                const double dx = (lon - m_lon0) * eastMeters;
                const double dy = (lat - m_lat0) * 110540.0;
                const float h = float(m_base +
                                      m_amplitude * std::sin(2.0 * M_PI * dx / m_period) *
                                          std::sin(2.0 * M_PI * dy / m_period) +
                                      m_swell * std::sin(2.0 * M_PI * dx / m_swellPeriod));
                const std::size_t k =
                    std::size_t((j * HeightTile::kSize + i) * HeightTile::kChannels);
                tile->texels[k] = h;
                tile->texels[k + 1] = 1.0f;
                low = std::min(low, h);
                high = std::max(high, h);
            }
        tile->minHeight = low;
        tile->maxHeight = high;
        tile->anyValid = true;
        slot = tile;
        return tile;
    }
    int maxDataZoom() const override { return 21; }
    double maxCachedHeight() const override { return m_base + m_amplitude + m_swell; }
    quint64 revision() const override { return 1; }

private:
    double m_base = 0.0;
    double m_amplitude = 0.0;
    double m_period = 1.0;
    double m_lon0 = 0.0;
    double m_lat0 = 0.0;
    double m_swell = 0.0;
    double m_swellPeriod = 1.0;
    std::map<std::tuple<int, int, int>, std::shared_ptr<const HeightTile>> m_tiles;
};

/*! \brief The fixture's terrain of bumps and a swell (locatorMatchesTheDecal's bumps row). */
inline std::unique_ptr<BumpHeights> fixtureBumps()
{
    // Bumps of 3 m every 15 m (the prism's slab of 5 m covers them between the 2 m cells'
    // corners) over a swell of 20 m every 400 m: the ground leaves the bed's band, so the
    // locator's boxes hold the ground only through the bands. Centered near the fixture
    // (EPSG:32632 at 500000, 6100000: about 9 E, 55 N); the phase is of no account.
    return std::make_unique<BumpHeights>(10.0, 3.0, 15.0, 9.0, 55.0, 20.0, 400.0);
}

struct Loaded {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    SWMM2DResultsLayer *results = nullptr;
    ~Loaded()
    {
        delete window;
        delete ws;
    }
    /*! \brief Opens \p inp with the results \p h5 on the 2D Canvas and shows step 0. With
     *         \p asyncSurface the layer fits its frames off the GUI thread from the start, as
     *         the app's does (swmmvis.cpp), so a large mesh's first frame is a fast surface. */
    bool open(const QString &inp, const QString &h5, QString *error, bool asyncSurface = false)
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window = new SWMMVisProjectWindow(ws, inp, nullptr);
        QList<QString> warnings, errors;
        if (!window->loadModel(warnings, errors)) {
            *error = errors.join(QLatin1Char('\n'));
            return false;
        }
        SWMMModelLayer *model = window->modelLayer();
        if (!model || !model->srs()) {
            *error = QStringLiteral("no model layer with an SRS");
            return false;
        }
        auto source = std::make_unique<HDF5Mesh2DSource>();
        if (!source->open(h5)) {
            *error = QStringLiteral("cannot open ") + h5;
            return false;
        }
        results = new SWMM2DResultsLayer(QStringLiteral("2D Results"), nullptr);
        if (asyncSurface)
            results->setAsyncSurface(true);
        results->setFallbackCoordinateScale(1.0);
        results->setSource(std::move(source));
        results->setSRS(new SpatialReferenceSystem(*model->srs(), results), true);
        window->canvas()->addLayer(results, false);
        if (!QTest::qWaitFor([&] { return results->cellCount() > 0; }, 600000)) {
            *error = QStringLiteral("no cells after 600 s");
            return false;
        }
        results->setCurrentTimeIndex(0);
        // The frame's depths come from the loader's worker: the fills compared below need them.
        if (!QTest::qWaitFor(
                [&] { return results->currentTimeIndex() == 0 && !results->surfaceBusy(); },
                600000)) {
            *error = QStringLiteral("step 0 not displayed after 600 s");
            return false;
        }
        return true;
    }
};

/*! \brief How many cells of \p colors have a visible fill. */
inline int filledCells(const MeshColorsSnapshot &colors)
{
    return int(std::count_if(colors.colors.begin(), colors.colors.end(),
                             [](quint32 c) { return (c >> 24) != 0u; }));
}

/*! \brief The pixels of \p a and \p b that differ by more than \p levels in any channel. */
int differing(const QImage &a, const QImage &b, int levels, const QImage *within = nullptr,
              const QImage *base = nullptr)
{
    int count = 0;
    for (int y = 0; y < a.height(); ++y) {
        const auto *pa = reinterpret_cast<const QRgb *>(a.constScanLine(y));
        const auto *pb = reinterpret_cast<const QRgb *>(b.constScanLine(y));
        const auto *pw =
            within ? reinterpret_cast<const QRgb *>(within->constScanLine(y)) : nullptr;
        const auto *pz = base ? reinterpret_cast<const QRgb *>(base->constScanLine(y)) : nullptr;
        for (int x = 0; x < a.width(); ++x) {
            if (pw && pz) {
                // Only the footprint: where the reference differs from the bare terrain.
                const int d = std::max({std::abs(qRed(pw[x]) - qRed(pz[x])),
                                        std::abs(qGreen(pw[x]) - qGreen(pz[x])),
                                        std::abs(qBlue(pw[x]) - qBlue(pz[x]))});
                if (d <= 2)
                    continue;
            }
            const int d = std::max({std::abs(qRed(pa[x]) - qRed(pb[x])),
                                    std::abs(qGreen(pa[x]) - qGreen(pb[x])),
                                    std::abs(qBlue(pa[x]) - qBlue(pb[x]))});
            if (d > levels)
                ++count;
        }
    }
    return count;
}

/*! \brief \p image under a 3 x 3 box blur (edges clamped): the anti-aliasing of a line is
 *         then a sub-pixel matter, while a line out of place by a pixel still differs. */
inline QImage boxBlurred(const QImage &image)
{
    QImage out(image.size(), QImage::Format_RGB32);
    const int w = image.width();
    const int h = image.height();
    for (int y = 0; y < h; ++y) {
        auto *po = reinterpret_cast<QRgb *>(out.scanLine(y));
        for (int x = 0; x < w; ++x) {
            int r = 0, g = 0, b = 0;
            for (int dy = -1; dy <= 1; ++dy) {
                const auto *row = reinterpret_cast<const QRgb *>(
                    image.constScanLine(std::clamp(y + dy, 0, h - 1)));
                for (int dx = -1; dx <= 1; ++dx) {
                    const QRgb c = row[std::clamp(x + dx, 0, w - 1)];
                    r += qRed(c);
                    g += qGreen(c);
                    b += qBlue(c);
                }
            }
            po[x] = qRgb(r / 9, g / 9, b / 9);
        }
    }
    return out;
}

/*! \brief \p a over gray where it matches \p b within \p levels, red where it differs. */
inline QImage differenceImage(const QImage &a, const QImage &b, int levels)
{
    QImage out(a.size(), QImage::Format_RGB32);
    for (int y = 0; y < a.height(); ++y) {
        const auto *pa = reinterpret_cast<const QRgb *>(a.constScanLine(y));
        const auto *pb = reinterpret_cast<const QRgb *>(b.constScanLine(y));
        auto *po = reinterpret_cast<QRgb *>(out.scanLine(y));
        for (int x = 0; x < a.width(); ++x) {
            const int d = std::max({std::abs(qRed(pa[x]) - qRed(pb[x])),
                                    std::abs(qGreen(pa[x]) - qGreen(pb[x])),
                                    std::abs(qBlue(pa[x]) - qBlue(pb[x]))});
            const int gray = qGray(pa[x]) / 2 + 64;
            po[x] = d > levels ? qRgb(255, 0, 0) : qRgb(gray, gray, gray);
        }
    }
    return out;
}

/*!
 * \brief A display of \p kind over \p topology (Phase D's MeshFieldLayer): a ramp with a wave
 *        across the mesh, so every kind draws something on the dry fixture. The colors are
 *        premultiplied, as buildMeshFields gives them.
 */
inline MeshFieldLayer syntheticField(const MeshTopology &topology, MeshFieldLayer::Kind kind)
{
    MeshFieldLayer layer;
    layer.kind = kind;
    layer.rowId = QStringLiteral("synthetic-%1").arg(int(kind));
    double minX = 1e300, minY = 1e300, maxX = -1e300, maxY = -1e300;
    for (const QPointF &p : topology.scene) {
        minX = std::min(minX, p.x());
        maxX = std::max(maxX, p.x());
        minY = std::min(minY, p.y());
        maxY = std::max(maxY, p.y());
    }
    const auto value = [&](const QPointF &p) {
        const double u = (p.x() - minX) / std::max(maxX - minX, 1e-9);
        const double w = (p.y() - minY) / std::max(maxY - minY, 1e-9);
        return u + 0.25 * std::sin(8.0 * u) * std::cos(6.0 * w);
    };
    const std::size_t n = topology.triangles.size();
    layer.values.resize(n);
    if (kind == MeshFieldLayer::Kind::Colors)
        layer.colors.resize(n);
    for (std::size_t t = 0; t < n; ++t)
        for (std::size_t k = 0; k < 3; ++k) {
            const double v = value(topology.scene[topology.triangles[t][k]]);
            layer.values[t][k] = float(v);
            if (kind == MeshFieldLayer::Kind::Colors)
                layer.colors[t][k] = qPremultiply(
                    QColor::fromHsvF(std::clamp(v, 0.0, 1.0) * 0.7, 0.9, 0.9, 0.9).rgba());
        }
    if (kind == MeshFieldLayer::Kind::Bands) {
        layer.levels = {0.2, 0.4, 0.6, 0.8};
        for (int i = 0; i < 5; ++i)
            layer.levelColors.push_back(
                qPremultiply(QColor::fromHsvF(0.6 - 0.12 * i, 0.85, 0.95, 0.9).rgba()));
    } else if (kind == MeshFieldLayer::Kind::Isolines) {
        for (int i = 1; i <= 9; ++i) {
            layer.levels.push_back(0.1 * i);
            layer.halfWidths.push_back(1.0f);
        }
        layer.levelColors = {qPremultiply(qRgba(10, 10, 60, 240))};
    }
    return layer;
}

/*!
 * \brief A grid of \p side x \p side quads of \p step scene units about \p center (scene
 *        coordinates, y down), its bed a gentle wave: a mesh over kilometers of the globe.
 */
inline MeshTopology gridTopology(const QPointF &center, int side, double step)
{
    MeshTopology topology;
    const int n = side + 1;
    topology.scene.reserve(n * n);
    topology.bed.reserve(std::size_t(n) * std::size_t(n));
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const double x = center.x() + (i - 0.5 * side) * step;
            const double y = center.y() + (j - 0.5 * side) * step;
            topology.scene.push_back(QPointF(x, y));
            topology.bed.push_back(10.0 + 5.0 * std::sin(x / 300.0) * std::cos(y / 400.0));
        }
    std::set<std::pair<int, int>> seen;
    const auto edge = [&](int a, int b) {
        if (seen.insert({std::min(a, b), std::max(a, b)}).second)
            topology.edges.push_back({a, b});
    };
    for (int j = 0; j < side; ++j)
        for (int i = 0; i < side; ++i) {
            const int v00 = j * n + i;
            const int v10 = v00 + 1;
            const int v01 = v00 + n;
            const int v11 = v01 + 1;
            topology.cellTriangle0.push_back(int(topology.triangles.size()));
            topology.triangles.push_back({v00, v10, v11});
            topology.triangles.push_back({v00, v11, v01});
            topology.triangleCell.push_back(topology.cellCount);
            topology.triangleCell.push_back(topology.cellCount);
            topology.cells.push_back({v00, v10, v11, v01});
            edge(v00, v10);
            edge(v10, v11);
            edge(v11, v01);
            edge(v01, v00);
            ++topology.cellCount;
        }
    topology.cellTriangle0.push_back(int(topology.triangles.size()));
    topology.geomRevision = 1;
    topology.edgeIndex = meshEdgeIndex(topology.edges, topology.scene.size()); // S5a
    return topology;
}

/*!
 * \brief The mesh fixture on a level terrain, drawn by the prism decal and by the locator from
 *        the same cameras: the picture comparisons' common ground.
 */
struct Scene {
    Device device;
    Loaded loaded;
    std::unique_ptr<GeoFrame> frame;
    PlateauHeights plateau{10.0f};
    std::unique_ptr<HeightTileProvider> terrain; ///< Set before open(): another terrain.
    /// Slice D: set before open(): the 60 x 60 quad fixture (several leaves, diagonals, every
    /// cell wet) over the fixture's model instead of its 800 triangles in one leaf.
    bool quads = false;
    double quadsBedRelief =
        0.0; ///< S4: sine bumps of this amplitude (m) on the quads' bed (0: flat at 5 m).
    int quadsAcross =
        60; ///< S4: quads along each side (60: the 300 m square; more: leaves cut by their extent).
    double quadsBedWaves = 1.0; ///< S4c: the bumps' wave counts times this (finer bumps).
    double quadsStep = 5.0;     ///< Seams: the quads' size, scene units (30: 300 m leaves).
    /// Seams: set before open(): the quads' low corner in the model's CRS, and the model (its
    /// CRS is the frame's) under SWMMVIS_GUI_TEST_DATA.
    QPointF quadsOrigin{499870.0, 6099870.0};
    QString model = QStringLiteral("globe3d_mesh/mesh2d.inp");
    /// S4: set before open(): the mesh at its bed (AtBed) instead of on the ground; the plane
    /// as the Ground (no terrain provider) instead of the plateau or `terrain`.
    MeshPlacement placement = MeshPlacement::Draped;
    bool plane = false;
    /// S4: set before open(): the mesh's own bed as the Ground (no terrain; the frame input says
    /// so, as GlobeView::syncMeshBedGround does), read from the results through bedProvider.
    bool meshBed = false;
    /// S4b: draw() culls the locator's leaves (MeshPass::setCullingForTests).
    bool culling = true;
    /// S4c: draw() lets the leaves whose cells are under a pixel draw their far grid at the bed
    /// (MeshPass::setFarForTests).
    bool far = true;
    /// Bed fix B-F: draw() lets the near leaves at their bed paint their own triangles
    /// (MeshPass::setForwardForTests).
    bool forward = true;
    /// Lever B (2026-12-16): draw() lets them paint from the visibility buffer instead
    /// (MeshPass::setVisibilityForTests); unset, the pass's own default, as in the app
    /// (OPENSWMM_BED_VISIBILITY=0 turns it off for every test).
    std::optional<bool> visibility;
    /// Rim walls (G-D2b R, 2026-12-16): draw() lets the near leaves at their bed draw their rim
    /// walls (MeshPass::setRimWallsForTests); unset, the pass's own default.
    std::optional<bool> rimWalls;
    /// Step F (2026-12-17): draw() lets the renderer give the decal target a stencil
    /// (GlobeRenderer::setDecalStencilForTests); unset, the renderer's own default.
    std::optional<bool> decalStencil;
    LayerMeshBed bedProvider;
    HeightField relief;
    std::shared_ptr<const MeshSnapshot> ground;
    std::shared_ptr<const MeshSnapshot> bare; ///< S2 (B3): the view's geometry for the locator.
    MeshTopology topology;
    std::shared_ptr<const MeshLocatorSnapshot> locator;
    std::shared_ptr<const MeshLocatorBands> bands;
    std::unique_ptr<Target> target;
    SceneCameraModel camera;
    Vec3d center;
    Vec3d corner;
    double diagonal = 0.0;
    // What both passes draw.
    std::shared_ptr<const MeshColorsSnapshot> colors;
    std::shared_ptr<const MeshSelectionSnapshot> selection;
    std::shared_ptr<const MeshFieldsSnapshot> fields;

    [[nodiscard]] HeightTileProvider *heights() { return terrain ? terrain.get() : &plateau; }
    /*! \brief S4: the Ground's height provider: none on the plane or the mesh-bed Ground. */
    [[nodiscard]] HeightTileProvider *provider() { return plane || meshBed ? nullptr : heights(); }

    /*! \brief S4: the camera's frame input, flagged for the mesh-bed Ground as the view flags it
     *         (the ground decal paints the imagery onto the bed; its top the bed's highest). */
    [[nodiscard]] GlobeRenderer::FrameInput frameInput() const
    {
        GlobeRenderer::FrameInput input = inputFor(camera);
        if (meshBed) {
            input.meshBedGround = true;
            input.meshBedTop = relief.relief(bedProvider.maxBed());
        }
        return input;
    }

    /*! \brief Loads the fixture and builds the snapshots; false with \p error, empty to skip. */
    bool open(QString *error)
    {
        error->clear();
        device = openDevice();
        if (!device.rhi)
            return false;
        const QDir data(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")));
        QString h5 = data.filePath(QStringLiteral("globe3d_mesh/mesh2d.2d.h5"));
        const QString inp = data.filePath(model);
        if (!QFileInfo::exists(h5) || !QFileInfo::exists(inp)) {
            *error = QStringLiteral("no fixture at ") + h5;
            return false;
        }
        if (quads) {
            // Slice D: 300 m of 5 m quads about the fixture's 40 m square (500000..500040,
            // 6100000..6100040 in UTM 32 N), a flat bed at 5 m, 1 m of water: at least eight
            // leaves, each with its own offsets, and a diagonal in every cell.
            // S4c: a file per shape. A scene's reader keeps its file open for the process, so a
            // later scene's rewrite of the same name fails (unchecked in a release build) and
            // that scene would read the earlier bed.
            const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/quads60");
            QDir().mkpath(dir);
            const QString name = QStringLiteral("quads%1_relief%2_waves%3_step%4_at%5_%6.2d.h5")
                                     .arg(quadsAcross)
                                     .arg(quadsBedRelief)
                                     .arg(quadsBedWaves)
                                     .arg(quadsStep)
                                     .arg(qint64(quadsOrigin.x()))
                                     .arg(qint64(quadsOrigin.y()));
            h5 = particletrace_fixture::writeResults(dir, name, quadsAcross, quadsAcross, QPointF(),
                                                     1, 60.0, false, quadsOrigin, 5.0, quadsStep,
                                                     quadsBedRelief, quadsBedWaves)
                     .path;
        }
        if (!loaded.open(inp, h5, error))
            return false;
        frame = std::make_unique<GeoFrame>(loaded.window->canvas()->canvasSRS());
        if (!frame->isGlobe()) {
            *error = QStringLiteral("the fixture's frame is not the globe");
            return false;
        }
        // The mesh on a level terrain: the decal's snapshot and the locator from one topology.
        bedProvider.setResults(loaded.results, frame.get()); // S4: the cameras' targets at the bed
        if (meshBed)
            relief.setMeshBed(&bedProvider);
        relief.setProvider(provider());
        relief.setMeshPlacement(placement); // U: Draped is a terrain Ground's default placement
        const bool standsOnGround = placement == MeshPlacement::Draped; // S4: AtBed stands alone
        ground = buildMeshSnapshot(*loaded.results, *frame, &relief);
        if (!ground || ground->onGround != standsOnGround) {
            *error = QStringLiteral("the mesh is not where its placement puts it");
            return false;
        }
        bare = buildMeshSnapshot(*loaded.results, *frame, &relief, MeshGroundGeometry::Locator);
        if (!bare || bare->onGround != standsOnGround) {
            *error = QStringLiteral("no Locator geometry where the placement puts it");
            return false;
        }
        topology = meshTopology(*loaded.results);
        locator = buildMeshLocator(topology, *frame, &relief);
        if (!locator) {
            *error = QStringLiteral("no locator");
            return false;
        }
        bands = buildMeshLocatorBands(*locator, relief);
        if (!bands) {
            *error = QStringLiteral("no bands");
            return false;
        }
        const QSize size(960, 600);
        target = std::make_unique<Target>(*device.rhi, size);
        if (!target->ok) {
            *error = QStringLiteral("no render target");
            return false;
        }
        const MapExtent extent = loaded.window->canvas()->layerExtentInCanvasCRS(loaded.results);
        if (!extent.isValid()) {
            *error = QStringLiteral("no layer extent");
            return false;
        }
        const double cx = 0.5 * (extent.xMin() + extent.xMax());
        const double cy = 0.5 * (extent.yMin() + extent.yMax());
        const double kx = extent.xMin() + 0.2 * (extent.xMax() - extent.xMin());
        const double ky = extent.yMin() + 0.2 * (extent.yMax() - extent.yMin());
        diagonal = std::hypot(extent.xMax() - extent.xMin(), extent.yMax() - extent.yMin());
        // The cameras' targets on the ground (the terrain may rise above the bed); S4: at its
        // bed the mesh stands above a lower ground, so the targets rise to the bed.
        const auto onGround = [&](double x, double y, Vec3d &world) {
            double lon = 0.0;
            double lat = 0.0;
            if (!frame->canvasToGeodetic(x, y, lon, lat))
                return false;
            double height = relief.heightAt(lon, lat);
            if (placement == MeshPlacement::AtBed)
                if (const std::optional<double> bed = bedProvider.bedAt(lon, lat))
                    height = std::max(height, relief.relief(*bed));
            return frame->canvasToWorld(x, y, height, world);
        };
        if (!onGround(cx, cy, center) || !onGround(kx, ky, corner)) {
            *error = QStringLiteral("the cameras' targets are off the frame");
            return false;
        }
        camera.setFrame(frame.get());
        camera.setViewportSize(size);
        colors = plainColors(false);
        selection = buildMeshSelection(*loaded.results);
        return colors && selection;
    }

    /*!
     * \brief The fixture's colors with the layer's slope emphasis (one stroke per edge) dropped
     *        for one dark edge style; the depth fill baked into the cells (\p fieldsApart false)
     *        or left to the fields (true, every cell then unfilled on this dry fixture).
     */
    [[nodiscard]] std::shared_ptr<const MeshColorsSnapshot> plainColors(bool fieldsApart) const
    {
        const std::shared_ptr<const MeshColorsSnapshot> built =
            buildMeshColors(*loaded.results, nullptr, ground.get(), fieldsApart);
        if (!built)
            return nullptr;
        auto plain = std::make_shared<MeshColorsSnapshot>(*built);
        plain->edgeColors.clear();
        plain->edgeWidths.clear();
        plain->slopeStrokes = {}; // S5e E3'(b)
        plain->edgeWidth = 1.0;
        plain->edgeColor = QColor(20, 20, 20, 230);
        return plain;
    }

    /*!
     * \brief Draws one view: \p which 0 the bare terrain, 1 the prism decal, 2 the locator,
     *        3 the locator with the Locator geometry (S2 B3: no triangles), 4 that geometry with
     *        no locator set; \p stats the mesh pass's after the drawn frame.
     */
    bool draw(const GlobeRenderer::FrameInput &input, int which, QImage *image,
              MeshPass::Stats *stats)
    {
        GlobeRenderer renderer;
        renderer.setHeightProvider(provider());
        if (decalStencil)
            renderer.setDecalStencilForTests(*decalStencil);
        MeshPass *mesh = nullptr;
        if (which > 0) {
            auto owned = std::make_unique<MeshPass>();
            mesh = owned.get();
            renderer.addPass(std::move(owned));
            configure(*mesh, which);
        }
        const bool ok = settle(renderer, input, image);
        if (mesh && stats)
            *stats = mesh->stats();
        renderer.release();
        return ok;
    }

    /*! \brief S4b: gives \p mesh what draw()'s \p which (1-4) draws, culled as `culling` says. */
    void configure(MeshPass &mesh, int which) const
    {
        mesh.setMesh(which >= 3 ? bare : ground);
        if (which == 2 || which == 3) {
            mesh.setLocator(locator);
            mesh.setLocatorBands(bands);
        }
        mesh.setColors(colors);
        mesh.setEdgeStyle(colors->edgeWidth, colors->edgeColor);
        mesh.setSelection(selection);
        mesh.setFields(fields);
        mesh.setCullingForTests(culling);
        mesh.setFarForTests(far);
        mesh.setForwardForTests(forward);
        if (visibility)
            mesh.setVisibilityForTests(*visibility);
        if (rimWalls)
            mesh.setRimWallsForTests(*rimWalls);
    }

    /*! \brief S4b: frames \p input until nothing is pending (60 at most), then once more into
     *         \p image (null: none); false when a frame failed. */
    bool settle(GlobeRenderer &renderer, const GlobeRenderer::FrameInput &input, QImage *image)
    {
        for (int i = 0; i < 60; ++i) {
            if (target->frame(renderer, input) < 0.0)
                return false;
            if (!renderer.stats().pending)
                break;
        }
        return target->frame(renderer, input, image) >= 0.0;
    }

    using Check = std::function<void(const MeshPass::Stats &, const char *)>;

    /*!
     * \brief Draws the current camera's \p view by the pass without a locator (draw()'s 1) and by
     *        the locator (\p locatedBy, draw()'s 2 or 3) and compares the pictures, saved under
     *        \p dir; \p check on each drawing pass's stats. On the ground the pass without a
     *        locator is the prism decal; at the bed (\p bed, S4) it is the triangles at their
     *        bed, and the locator must have drawn the bed itself (Stats::bed).
     */
    void compareView(const QString &dir, const char *view, const Check &check, int locatedBy,
                     bool bed)
    {
        const GlobeRenderer::FrameInput input = frameInput();
        QImage bare, decal, located;
        MeshPass::Stats prism, locate;
        QVERIFY2(draw(input, 0, &bare, nullptr), "the terrain did not draw");
        QVERIFY2(draw(input, 1, &decal, &prism), "the decal did not draw");
        QVERIFY2(draw(input, locatedBy, &located, &locate), "the locator did not draw");
        if (bed) {
            QVERIFY2(!prism.locator && !prism.bed && prism.triangles > 0,
                     "the pass without a locator did not draw the triangles at their bed");
            QVERIFY2(locate.bed && locate.locator,
                     "the pass with a locator did not draw the bed through it");
        } else {
            QVERIFY2(prism.decal && !prism.locator, "the pass without a locator left the prism");
            QVERIFY2(locate.decal && locate.locator, "the pass with a locator did not use it");
        }
        check(prism, bed ? "the triangles" : "the prism decal");
        check(locate, "the locator");
        if (QTest::currentTestFailed())
            return;
        decal.save(dir + QStringLiteral("/%1-decal.png").arg(QLatin1String(view)));
        located.save(dir + QStringLiteral("/%1-locator.png").arg(QLatin1String(view)));
        differenceImage(located, decal, 8)
            .save(dir + QStringLiteral("/%1-difference.png").arg(QLatin1String(view)));
        // Blurred: a line's anti-aliasing may differ by a fraction of a pixel's coverage
        // between the two (the decal's derivatives straddle triangles at pixel quads, the
        // locator's are the triangle's own), which is no difference in what is shown.
        const QImage bareBlur = boxBlurred(bare);
        const QImage decalBlur = boxBlurred(decal);
        const QImage locatedBlur = boxBlurred(located);
        const int footprint = differing(decalBlur, bareBlur, 2);
        const int differ = differing(locatedBlur, decalBlur, 8);
        qInfo("%s: footprint %d px, %d differ by more than 8 levels blurred (%.2f %%; %d raw)",
              view, footprint, differ, footprint > 0 ? 100.0 * differ / footprint : 0.0,
              differing(located, decal, 8));
        QVERIFY2(footprint > 1000, "the decal painted almost nothing");
        QVERIFY2(differ <= footprint / 100,
                 qPrintable(QStringLiteral("%1: %2 of %3 footprint pixels differ")
                                .arg(QLatin1String(view))
                                .arg(differ)
                                .arg(footprint)));
    }

    /*!
     * \brief Draws the overview, the street and the orbit by both and compares the pictures
     *        (saved under \p folder of the test output), \p check on each drawing pass's stats;
     *        \p locatedBy the locator drawing compared (draw()'s 2 or 3); \p bed S4's mesh at
     *        its bed (compareView).
     */
    void compareViews(const QString &folder, const Check &check, int locatedBy = 2,
                      bool bed = false)
    {
        const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QLatin1Char('/') + folder;
        QDir().mkpath(dir);
        // Views off the fixture's square grid: a north-up plan view puts whole pixel columns
        // exactly on shared edges (a tie: the decal paints both neighbors there, the locator the
        // first containing triangle), and at a heading of 45 degrees a grid diagonal lies on
        // the image's center column; the plan mode keeps north up, so the overview is a
        // perspective looking nearly straight down.
        camera.setMode(Mode::Perspective);
        camera.lookAt(center, 0.7 * diagonal, 7.0, 8.0);
        compareView(dir, "overview", check, locatedBy, bed);
        if (QTest::currentTestFailed())
            return;
        camera.lookAt(corner, 60.0, 35.0, 70.0);
        compareView(dir, "street", check, locatedBy, bed);
        if (QTest::currentTestFailed())
            return;
        camera.lookAt(center, 0.25 * diagonal, 37.0, 60.0);
        compareView(dir, "orbit", check, locatedBy, bed);
    }
};

} // namespace mesh_harness

#endif // OPENSWMMVIS_TESTS_MESH_LOCATOR_HARNESS_H
