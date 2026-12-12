/**
 * @file      test_scene_mesh_locator.cpp
 * @brief     Scalability S2: the per-pixel cell locator (meshlocator.h, MeshPass::setLocator)
 *            against the M5 prism decal (MeshPass on the ground without one).
 * @details   locatorFindsThePickedCell: the locator's own search on the CPU names the cell
 *            SWMM2DResultsLayer::pickCellAt names at a million random points (a point on a shared
 *            edge may take either side). leafFramesHoldToACentimeter: over three kilometers of
 *            mesh on the globe every leaf's affine frame places its box's corners within a
 *            centimeter of the geo frame. The picture comparisons draw the mesh fixture on a
 *            level terrain by the prism decal and by the locator from the same cameras and allow
 *            at most 1 % of the footprint's pixels to differ by more than 8 levels after a 3 x 3
 *            box blur (sub-pixel anti-aliasing along lines is no difference, a pixel-wide one
 *            is), from headings off the fixture's grid (a pixel column exactly on a shared edge
 *            is a tie: the decal paints both neighbors there, the locator one): the cells,
 *            edges and selection (locatorMatchesTheDecal), the per-edge strokes
 *            (locatorStrokesMatchTheDecal), the fields of every kind, two in one draw and three
 *            over two (locatorFieldsMatchTheDecal), the selected edges
 *            (locatorSelectedEdgesMatchTheDecal). locatorYieldsToThePrismOnRequest:
 *            SWMMVIS_MESH_GROUND=prism keeps the prism decal. locatorMeasurement (gated:
 *            GLOBE_MESH_H5 names a scale fixture's results, GLOBE_SCALE_SIZE the frame,
 *            GLOBE_SCALE_OUT the folder): both drawn at the S0 terrain views (overview, street,
 *            orbit), the medians of twenty frames each, the pictures and their difference, in
 *            locate-<folder>-<width>x<height>.json.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmm2dresultslayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "project/openswmmvisworkspace.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/heightfield.h"
#include "scene/meshlocator.h"
#include "scene/meshpass.h"
#include "scene/meshsnapshot.h"
#include "scene/scenecameramodel.h"
#include "scene/surfacekind.h"
#include "scene/tilepyramid.h"
#include "swmmvisprojectwindow.h"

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
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <vector>

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

namespace
{

struct Device {
    std::unique_ptr<QOffscreenSurface> surface;
    std::unique_ptr<QRhi> rhi; // Last, so it goes first.
};

/*! \brief test_scene_mesh_scale.cpp's device: Metal on macOS, else GL with texture arrays. */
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

double msSince(const QElapsedTimer &clock)
{
    return double(clock.nsecsElapsed()) / 1e6;
}

/*! \brief The median of the positive values; 0 when there is none. */
double median(std::vector<double> values)
{
    std::erase_if(values, [](double v) { return !(v > 0.0); });
    if (values.empty())
        return 0.0;
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

/*! \brief Scalability S2 Slice C: this process's footprint (test_scene_mesh_scale.cpp's). */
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

double mib(qint64 bytes)
{
    return double(bytes) / (1024.0 * 1024.0);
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

QSize frameSize()
{
    const QStringList parts = qEnvironmentVariable("GLOBE_SCALE_SIZE").split(QLatin1Char('x'));
    const int width = parts.size() == 2 ? parts[0].toInt() : 0;
    const int height = parts.size() == 2 ? parts[1].toInt() : 0;
    return width > 0 && height > 0 ? QSize(width, height) : QSize(1920, 1080);
}

QString modelFor(const QString &h5)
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
std::unique_ptr<BumpHeights> fixtureBumps()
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
    bool open(const QString &inp, const QString &h5, QString *error)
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
int filledCells(const MeshColorsSnapshot &colors)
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
QImage boxBlurred(const QImage &image)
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
QImage differenceImage(const QImage &a, const QImage &b, int levels)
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
MeshFieldLayer syntheticField(const MeshTopology &topology, MeshFieldLayer::Kind kind)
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
MeshTopology gridTopology(const QPointF &center, int side, double step)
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

    /*! \brief Loads the fixture and builds the snapshots; false with \p error, empty to skip. */
    bool open(QString *error)
    {
        error->clear();
        device = openDevice();
        if (!device.rhi)
            return false;
        const QDir data(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")));
        const QString h5 = data.filePath(QStringLiteral("globe3d_mesh/mesh2d.2d.h5"));
        const QString inp = data.filePath(QStringLiteral("globe3d_mesh/mesh2d.inp"));
        if (!QFileInfo::exists(h5) || !QFileInfo::exists(inp)) {
            *error = QStringLiteral("no fixture at ") + h5;
            return false;
        }
        if (!loaded.open(inp, h5, error))
            return false;
        frame = std::make_unique<GeoFrame>(loaded.window->canvas()->canvasSRS());
        if (!frame->isGlobe()) {
            *error = QStringLiteral("the fixture's frame is not the globe");
            return false;
        }
        // The mesh on a level terrain: the decal's snapshot and the locator from one topology.
        relief.setProvider(heights());
        relief.setMeshPlacement(MeshPlacement::Draped); // U: a terrain Ground's default placement
        ground = buildMeshSnapshot(*loaded.results, *frame, &relief);
        if (!ground || !ground->onGround) {
            *error = QStringLiteral("the mesh is not on the ground");
            return false;
        }
        bare = buildMeshSnapshot(*loaded.results, *frame, &relief, MeshGroundGeometry::Locator);
        if (!bare || !bare->onGround) {
            *error = QStringLiteral("no Locator geometry on the ground");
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
        // The cameras' targets on the ground (the terrain may rise above the bed).
        const auto onGround = [&](double x, double y, Vec3d &world) {
            double lon = 0.0;
            double lat = 0.0;
            return frame->canvasToGeodetic(x, y, lon, lat) &&
                   frame->canvasToWorld(x, y, relief.heightAt(lon, lat), world);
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
        renderer.setHeightProvider(heights());
        MeshPass *mesh = nullptr;
        if (which > 0) {
            auto owned = std::make_unique<MeshPass>();
            mesh = owned.get();
            renderer.addPass(std::move(owned));
            mesh->setMesh(which >= 3 ? bare : ground);
            if (which == 2 || which == 3) {
                mesh->setLocator(locator);
                mesh->setLocatorBands(bands);
            }
            mesh->setColors(colors);
            mesh->setEdgeStyle(colors->edgeWidth, colors->edgeColor);
            mesh->setSelection(selection);
            mesh->setFields(fields);
        }
        for (int i = 0; i < 60; ++i) {
            if (target->frame(renderer, input) < 0.0)
                return false;
            if (!renderer.stats().pending)
                break;
        }
        const bool ok = target->frame(renderer, input, image) >= 0.0;
        if (mesh && stats)
            *stats = mesh->stats();
        renderer.release();
        return ok;
    }

    using Check = std::function<void(const MeshPass::Stats &, const char *)>;

    /*!
     * \brief Draws the overview, the street and the orbit by both and compares the pictures
     *        (saved under \p folder of the test output), \p check on each drawing pass's stats;
     *        \p locatedBy the locator drawing compared (draw()'s 2 or 3).
     */
    void compareViews(const QString &folder, const Check &check, int locatedBy = 2)
    {
        const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QLatin1Char('/') + folder;
        QDir().mkpath(dir);
        const auto compare = [&](const char *view) {
            const GlobeRenderer::FrameInput input = inputFor(camera);
            QImage bare, decal, located;
            MeshPass::Stats prism, locate;
            QVERIFY2(draw(input, 0, &bare, nullptr), "the terrain did not draw");
            QVERIFY2(draw(input, 1, &decal, &prism), "the decal did not draw");
            QVERIFY2(draw(input, locatedBy, &located, &locate), "the locator did not draw");
            QVERIFY2(prism.decal && !prism.locator, "the pass without a locator left the prism");
            QVERIFY2(locate.decal && locate.locator, "the pass with a locator did not use it");
            check(prism, "the prism decal");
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
        };
        // Views off the fixture's square grid: a north-up plan view puts whole pixel columns
        // exactly on shared edges (a tie: the decal paints both neighbors there, the locator the
        // first containing triangle), and at a heading of 45 degrees a grid diagonal lies on
        // the image's center column; the plan mode keeps north up, so the overview is a
        // perspective looking nearly straight down.
        camera.setMode(Mode::Perspective);
        camera.lookAt(center, 0.7 * diagonal, 7.0, 8.0);
        compare("overview");
        if (QTest::currentTestFailed())
            return;
        camera.lookAt(corner, 60.0, 35.0, 70.0);
        compare("street");
        if (QTest::currentTestFailed())
            return;
        camera.lookAt(center, 0.25 * diagonal, 37.0, 60.0);
        compare("orbit");
    }
};

} // namespace

class TestSceneMeshLocator : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void locatorFindsThePickedCell_data();
    void locatorFindsThePickedCell();
    void leafFramesHoldToACentimeter();
    void locatorTablesIgnoreTheTerrain();
    void bandsCoverTheGroundUnderEachLeaf();
    void bandsUploadWithoutTheTables();
    void locatorMatchesTheDecal_data();
    void locatorMatchesTheDecal();
    void locatorStrokesMatchTheDecal();
    void locatorFieldsMatchTheDecal_data();
    void locatorFieldsMatchTheDecal();
    void locatorSelectedEdgesMatchTheDecal();
    void locatorYieldsToThePrismOnRequest();
    void locatorDrawsAChunklessSnapshot();
    void locatorMeasurement();
    void locatorScale();
};

void TestSceneMeshLocator::initTestCase()
{
    QQuickWindow::setSceneGraphBackend(QStringLiteral("rhi"));
    QDir().mkpath(QStringLiteral(SCENE_TEST_OUTPUT));
}

void TestSceneMeshLocator::locatorFindsThePickedCell_data()
{
    QTest::addColumn<QString>("h5");
    QTest::addColumn<QString>("inp");
    const QDir data(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")));
    QTest::newRow("fixture") << data.filePath(QStringLiteral("globe3d_mesh/mesh2d.2d.h5"))
                             << data.filePath(QStringLiteral("globe3d_mesh/mesh2d.inp"));
    if (const QString h5 = qEnvironmentVariable("GLOBE_MESH_H5"); !h5.isEmpty())
        QTest::newRow("GLOBE_MESH_H5") << h5 << modelFor(h5);
}

void TestSceneMeshLocator::locatorFindsThePickedCell()
{
    QFETCH(QString, h5);
    QFETCH(QString, inp);
    QVERIFY2(QFileInfo::exists(h5) && QFileInfo::exists(inp),
             qPrintable(h5 + QStringLiteral(", ") + inp));
    Loaded loaded;
    QString error;
    QVERIFY2(loaded.open(inp, h5, &error), qPrintable(error));
    SWMM2DResultsLayer *results = loaded.results;
    GeoFrame frame(loaded.window->canvas()->canvasSRS());
    const MeshTopology topology = meshTopology(*results);
    QVERIFY(!topology.triangles.empty());
    QElapsedTimer clock;
    clock.start();
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, nullptr);
    const double buildMs = msSince(clock);
    QVERIFY(locator);
    qInfo("locator: %zu triangles, %zu leaves, %zu candidates, %.1f MiB, built in %.0f ms",
          locator->triangles, locator->leaves.size(), locator->candidates.size(),
          double(locator->gpuBytes()) / (1024.0 * 1024.0), buildMs);
    // Every leaf is small enough for its affine frame.
    for (const MeshLocatorLeaf &leaf : locator->leaves) {
        QVERIFY(2.0 * leaf.halfX <= MeshLocatorSnapshot::kLeafExtent + 1e-6);
        QVERIFY(2.0 * leaf.halfY <= MeshLocatorSnapshot::kLeafExtent + 1e-6);
        QVERIFY(leaf.triangleCount <= quint32(MeshLocatorSnapshot::kLeafTriangles));
    }

    // A million random points over the mesh's box (a tenth of a side beyond it).
    double minX = 1e300, minY = 1e300, maxX = -1e300, maxY = -1e300;
    for (const QPointF &p : topology.scene) {
        minX = std::min(minX, p.x());
        maxX = std::max(maxX, p.x());
        minY = std::min(minY, p.y());
        maxY = std::max(maxY, p.y());
    }
    const double marginX = 0.1 * (maxX - minX);
    const double marginY = 0.1 * (maxY - minY);
    QRandomGenerator random(20261210u);
    constexpr int kPoints = 1000000;
    int inside = 0;
    int mismatches = 0;
    int ties = 0;
    QString firstMismatch;
    clock.restart();
    for (int i = 0; i < kPoints; ++i) {
        const double x = minX - marginX + random.generateDouble() * (maxX - minX + 2.0 * marginX);
        const double y = minY - marginY + random.generateDouble() * (maxY - minY + 2.0 * marginY);
        const int picked = results->pickCellAt(QPointF(x, y));
        const int located = locateMeshCell(*locator, x, y);
        if (picked >= 0)
            ++inside;
        if (picked == located)
            continue;
        // A point within the tolerance of a shared edge may take either side: both cells must
        // contain it within the locator's tolerance.
        const auto contains = [&](int cell) {
            if (cell < 0)
                return false;
            for (int t = topology.cellTriangle0[std::size_t(cell)];
                 t < topology.cellTriangle0[std::size_t(cell) + 1]; ++t) {
                const std::array<int, 3> &tri = topology.triangles[std::size_t(t)];
                const QPointF a = topology.scene[tri[0]];
                const QPointF b = topology.scene[tri[1]];
                const QPointF c = topology.scene[tri[2]];
                const double det =
                    (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x());
                if (std::abs(det) < 1e-300)
                    continue;
                const double l1 =
                    ((x - a.x()) * (c.y() - a.y()) - (y - a.y()) * (c.x() - a.x())) / det;
                const double l2 =
                    ((b.x() - a.x()) * (y - a.y()) - (b.y() - a.y()) * (x - a.x())) / det;
                const double l0 = 1.0 - l1 - l2;
                if (l0 >= -1e-4 && l1 >= -1e-4 && l2 >= -1e-4)
                    return true;
            }
            return false;
        };
        if (contains(picked) && contains(located)) {
            ++ties;
            continue;
        }
        if (++mismatches == 1)
            firstMismatch = QStringLiteral("point (%1, %2): picked %3, located %4")
                                .arg(x, 0, 'f', 4)
                                .arg(y, 0, 'f', 4)
                                .arg(picked)
                                .arg(located);
    }
    qInfo("%d points, %d inside, %d ties on shared edges, %.0f ms", kPoints, inside, ties,
          msSince(clock));
    QVERIFY2(inside > kPoints / 4, "too few points land on the mesh");
    QVERIFY2(
        mismatches == 0,
        qPrintable(QStringLiteral("%1 mismatches; first: %2").arg(mismatches).arg(firstMismatch)));
}

void TestSceneMeshLocator::leafFramesHoldToACentimeter()
{
    // Three kilometers of 30 m quads in UTM zone 32 N (the fixture's zone), at their bed.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    QVERIFY(frame.isGlobe());
    const MeshTopology topology = gridTopology(QPointF(500000.0, -6100000.0), 100, 30.0);
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, nullptr);
    QVERIFY(locator);
    QVERIFY2(locator->leaves.size() >= 100,
             qPrintable(QStringLiteral("%1 leaves over 3 km").arg(locator->leaves.size())));
    // Every corner of every leaf's box, by the leaf's frame and by the geo frame; and back.
    double worst = 0.0;
    double worstBack = 0.0;
    for (const MeshLocatorLeaf &leaf : locator->leaves)
        for (int c = 0; c < 8; ++c) {
            const double lx = (c & 1) ? leaf.halfX : -leaf.halfX;
            const double ly = (c & 2) ? leaf.halfY : -leaf.halfY;
            const double lh = (c & 4) ? leaf.maxHeight : leaf.minHeight;
            const std::array<double, 9> &m = leaf.toWorld;
            const Vec3d byLeaf = leaf.anchor + Vec3d{m[0] * lx + m[3] * ly + m[6] * lh,
                                                     m[1] * lx + m[4] * ly + m[7] * lh,
                                                     m[2] * lx + m[5] * ly + m[8] * lh};
            Vec3d exact;
            QVERIFY(frame.canvasToWorld(locator->originX + leaf.centerX + lx,
                                        -(locator->originY + leaf.centerY + ly),
                                        leaf.midHeight + lh, exact));
            worst = std::max(worst, (byLeaf - exact).length());
            const Vec3d d = exact - leaf.anchor;
            const std::array<double, 9> &r = leaf.fromWorld;
            const double bx = r[0] * d.x + r[1] * d.y + r[2] * d.z;
            const double by = r[3] * d.x + r[4] * d.y + r[5] * d.z;
            const double bh = r[6] * d.x + r[7] * d.y + r[8] * d.z;
            worstBack = std::max(worstBack, std::hypot(bx - lx, by - ly, bh - lh));
        }
    qInfo("%zu leaves: worst corner %.4f m by the leaf's frame, %.4f back", locator->leaves.size(),
          worst, worstBack);
    QVERIFY2(worst < 0.01, qPrintable(QStringLiteral("%1 m off").arg(worst)));
    QVERIFY2(worstBack < 0.01, qPrintable(QStringLiteral("%1 units off back").arg(worstBack)));
}

void TestSceneMeshLocator::locatorTablesIgnoreTheTerrain()
{
    // Slice B2: the tables depend on the geometry and the relief, never on the terrain, so a
    // tile landing never rebuilds them; the terrain reaches the leaves through the bands alone.
    const QDir data(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")));
    Loaded loaded;
    QString error;
    QVERIFY2(loaded.open(data.filePath(QStringLiteral("globe3d_mesh/mesh2d.inp")),
                         data.filePath(QStringLiteral("globe3d_mesh/mesh2d.2d.h5")), &error),
             qPrintable(error));
    GeoFrame frame(loaded.window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());
    const MeshTopology topology = meshTopology(*loaded.results);
    PlateauHeights low(10.0f);
    PlateauHeights high(60.0f);
    HeightField onLow;
    onLow.setProvider(&low);
    onLow.setMeshPlacement(MeshPlacement::Draped);
    HeightField onHigh;
    onHigh.setProvider(&high);
    onHigh.setMeshPlacement(MeshPlacement::Draped);
    const std::shared_ptr<const MeshLocatorSnapshot> a = buildMeshLocator(topology, frame, &onLow);
    const std::shared_ptr<const MeshLocatorSnapshot> b = buildMeshLocator(topology, frame, &onHigh);
    QVERIFY(a && b);
    QCOMPARE(b->vertexXY, a->vertexXY);
    QCOMPARE(b->triangleWords, a->triangleWords);
    QCOMPARE(b->bins, a->bins);
    QCOMPARE(b->candidates, a->candidates);
    QCOMPARE(b->leaves.size(), a->leaves.size());
    for (std::size_t l = 0; l < a->leaves.size(); ++l) {
        const MeshLocatorLeaf &la = a->leaves[l];
        const MeshLocatorLeaf &lb = b->leaves[l];
        QVERIFY2(lb.midHeight == la.midHeight && lb.minHeight == la.minHeight &&
                     lb.maxHeight == la.maxHeight,
                 qPrintable(QStringLiteral("leaf %1: mid %2 vs %3, band %4..%5 vs %6..%7")
                                .arg(l)
                                .arg(la.midHeight)
                                .arg(lb.midHeight)
                                .arg(la.minHeight)
                                .arg(la.maxHeight)
                                .arg(lb.minHeight)
                                .arg(lb.maxHeight)));
        QCOMPARE(lb.anchor.x, la.anchor.x);
        QCOMPARE(lb.anchor.y, la.anchor.y);
        QCOMPARE(lb.anchor.z, la.anchor.z);
        QCOMPARE(lb.toWorld, la.toWorld);
        QCOMPARE(lb.centerX, la.centerX);
        QCOMPARE(lb.halfX, la.halfX);
    }
    // The bands tell the terrains apart: the plateau 50 m higher, every band 50 m higher.
    const std::shared_ptr<const MeshLocatorBands> bandsA = buildMeshLocatorBands(*a, onLow);
    const std::shared_ptr<const MeshLocatorBands> bandsB = buildMeshLocatorBands(*b, onHigh);
    QVERIFY(bandsA && bandsB);
    QCOMPARE(bandsA->locatorRevision, a->revision);
    QCOMPARE(bandsA->minMax.size(), a->leaves.size() * 2);
    QCOMPARE(bandsB->minMax.size(), bandsA->minMax.size());
    for (std::size_t i = 0; i < bandsA->minMax.size(); ++i)
        QVERIFY2(std::abs(double(bandsB->minMax[i]) - double(bandsA->minMax[i]) - 50.0) < 1e-3,
                 qPrintable(QStringLiteral("band value %1: %2 on the low plateau, %3 on the high")
                                .arg(i)
                                .arg(bandsA->minMax[i])
                                .arg(bandsB->minMax[i])));
}

void TestSceneMeshLocator::bandsCoverTheGroundUnderEachLeaf()
{
    // Slice B2: the band of each leaf spans the displayed ground over its box, as HeightField
    // reads it (feathered to the base, exaggerated), with the slab's margin and little more.
    const QDir data(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")));
    Loaded loaded;
    QString error;
    QVERIFY2(loaded.open(data.filePath(QStringLiteral("globe3d_mesh/mesh2d.inp")),
                         data.filePath(QStringLiteral("globe3d_mesh/mesh2d.2d.h5")), &error),
             qPrintable(error));
    GeoFrame frame(loaded.window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());
    const MeshTopology topology = meshTopology(*loaded.results);
    const std::unique_ptr<BumpHeights> bumps = fixtureBumps();
    HeightField relief;
    relief.setProvider(bumps.get());
    relief.setMeshPlacement(MeshPlacement::Draped);
    relief.setRelief(1.5, 4.0);
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, &relief);
    QVERIFY(locator);
    const std::shared_ptr<const MeshLocatorBands> bands = buildMeshLocatorBands(*locator, relief);
    QVERIFY(bands);
    QCOMPARE(bands->locatorRevision, locator->revision);
    QCOMPARE(bands->terrainRevision, bumps->revision());
    QCOMPARE(bands->minMax.size(), locator->leaves.size() * 2);
    for (std::size_t l = 0; l < locator->leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = locator->leaves[l];
        const double bandMin = leaf.midHeight + bands->minMax[2 * l];
        const double bandMax = leaf.midHeight + bands->minMax[2 * l + 1];
        double groundMin = std::numeric_limits<double>::infinity();
        double groundMax = -std::numeric_limits<double>::infinity();
        // Half a meter apart: the bumps' crests (every 15 m) within a few centimeters.
        const int nx = std::clamp(int(std::ceil(4.0 * leaf.halfX)) + 1, 2, 400);
        const int ny = std::clamp(int(std::ceil(4.0 * leaf.halfY)) + 1, 2, 400);
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
                const double x =
                    locator->originX + leaf.centerX + leaf.halfX * (2.0 * i / (nx - 1) - 1.0);
                const double y =
                    locator->originY + leaf.centerY + leaf.halfY * (2.0 * j / (ny - 1) - 1.0);
                double lon = 0.0;
                double lat = 0.0;
                QVERIFY(frame.canvasToGeodetic(x, -y, lon, lat));
                const double h = relief.heightAt(lon, lat);
                groundMin = std::min(groundMin, h);
                groundMax = std::max(groundMax, h);
                QVERIFY2(h >= bandMin && h <= bandMax,
                         qPrintable(QStringLiteral("leaf %1: ground %2 m outside the band %3..%4")
                                        .arg(l)
                                        .arg(h)
                                        .arg(bandMin)
                                        .arg(bandMax)));
            }
        qInfo("leaf %zu: ground %.2f..%.2f, band %.2f..%.2f (slab %.2f)", l, groundMin, groundMax,
              bandMin, bandMax, leaf.slab);
        QVERIFY2(groundMax - groundMin > 2.0, "the ground is nearly level under this leaf");
        QVERIFY2(bandMax - bandMin <= groundMax - groundMin + 2.0 * leaf.slab + 1.0,
                 qPrintable(QStringLiteral("leaf %1: the band %2 m wide spans far more than the "
                                           "ground's %3 m and two slabs of %4 m")
                                .arg(l)
                                .arg(bandMax - bandMin)
                                .arg(groundMax - groundMin)
                                .arg(leaf.slab)));
    }
}

void TestSceneMeshLocator::bandsUploadWithoutTheTables()
{
    // Slice B2: new bands rewrite the leaves' texels alone (one tile landing, one small upload);
    // bands built for another locator are left aside.
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    GlobeRenderer renderer;
    renderer.setHeightProvider(scene.heights());
    auto owned = std::make_unique<MeshPass>();
    MeshPass *mesh = owned.get();
    renderer.addPass(std::move(owned));
    mesh->setMesh(scene.ground);
    mesh->setLocator(scene.locator);
    mesh->setLocatorBands(scene.bands);
    mesh->setColors(scene.colors);
    mesh->setEdgeStyle(scene.colors->edgeWidth, scene.colors->edgeColor);
    mesh->setSelection(scene.selection);
    const auto settled = [&] {
        for (int i = 0; i < 60; ++i) {
            if (scene.target->frame(renderer, input) < 0.0)
                return false;
            if (!renderer.stats().pending)
                return true;
        }
        return false;
    };
    QVERIFY(settled());
    MeshPass::Stats first = mesh->stats();
    QVERIFY2(first.locator && first.uploadedLocator && first.uploadedBands,
             "the first frame did not write the tables and the bands");
    // The leaves' table, whole rows of it (uploadTable pads a row).
    const qint64 leafTexels =
        qint64(scene.locator->leaves.size()) * MeshLocatorSnapshot::kTexelsPerLeaf;
    const qint64 leafBytes = (leafTexels + MeshPass::kLocatorTableWidth - 1) /
                             MeshPass::kLocatorTableWidth * MeshPass::kLocatorTableWidth * 16;
    // A second frame writes nothing.
    QVERIFY(scene.target->frame(renderer, input) >= 0.0);
    MeshPass::Stats steady = mesh->stats();
    QVERIFY(!steady.uploadedLocator && !steady.uploadedBands && steady.uploadedBytes == 0);
    // New bands: the leaves alone.
    auto raised = std::make_shared<MeshLocatorBands>(*scene.bands);
    raised->revision = scene.bands->revision + 1000;
    for (std::size_t l = 0; l < scene.locator->leaves.size(); ++l)
        raised->minMax[2 * l + 1] += 1.0f;
    mesh->setLocatorBands(raised);
    QVERIFY(scene.target->frame(renderer, input) >= 0.0);
    MeshPass::Stats rewritten = mesh->stats();
    QVERIFY2(rewritten.uploadedBands && !rewritten.uploadedLocator,
             qPrintable(QStringLiteral("new bands: bands written %1, tables written %2")
                            .arg(rewritten.uploadedBands)
                            .arg(rewritten.uploadedLocator)));
    QVERIFY2(rewritten.uploadedBytes == leafBytes && leafBytes < first.uploadedBytes,
             qPrintable(QStringLiteral("new bands wrote %1 bytes; the leaves are %2, the first "
                                       "frame wrote %3")
                            .arg(rewritten.uploadedBytes)
                            .arg(leafBytes)
                            .arg(first.uploadedBytes)));
    // Another locator's bands: left aside, the leaves back on their own bands (the bed's), then
    // nothing more.
    auto stale = std::make_shared<MeshLocatorBands>(*raised);
    stale->revision += 1;
    stale->locatorRevision += 1;
    mesh->setLocatorBands(stale);
    QVERIFY(scene.target->frame(renderer, input) >= 0.0);
    MeshPass::Stats own = mesh->stats();
    QVERIFY2(own.uploadedBands && !own.uploadedLocator && own.uploadedBytes == leafBytes,
             qPrintable(QStringLiteral("another locator's bands: bands written %1, tables "
                                       "written %2, %3 bytes")
                            .arg(own.uploadedBands)
                            .arg(own.uploadedLocator)
                            .arg(own.uploadedBytes)));
    QVERIFY(scene.target->frame(renderer, input) >= 0.0);
    MeshPass::Stats quiet = mesh->stats();
    QVERIFY2(!quiet.uploadedBands && !quiet.uploadedLocator && quiet.uploadedBytes == 0,
             "the frame after another locator's bands wrote again");
    renderer.release();
}

void TestSceneMeshLocator::locatorMatchesTheDecal_data()
{
    QTest::addColumn<bool>("bumps");
    QTest::newRow("plateau") << false;
    QTest::newRow("bumps") << true;
}

void TestSceneMeshLocator::locatorMatchesTheDecal()
{
    QFETCH(bool, bumps);
    Scene scene;
    if (bumps)
        scene.terrain = fixtureBumps();
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    // The fixture is dry at every step (its depth formula never rises above the bed over so small
    // a mesh): the fills are compared on the scale fixtures by locatorMeasurement.
    qInfo("%d of %d cells have a fill", filledCells(*scene.colors),
          scene.loaded.results->cellCount());
    scene.compareViews(QStringLiteral("match-") + QLatin1String(QTest::currentDataTag()),
                       [](const MeshPass::Stats &, const char *) {});
}

void TestSceneMeshLocator::locatorStrokesMatchTheDecal()
{
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    // The fixture's own colors: 2D's slope emphasis gives every edge its own stroke (C6b), drawn
    // under one edge style that lets edges draw at all.
    const std::shared_ptr<const MeshColorsSnapshot> built =
        buildMeshColors(*scene.loaded.results, nullptr, scene.ground.get(), false);
    QVERIFY(built);
    auto styled = std::make_shared<MeshColorsSnapshot>(*built);
    styled->edgeWidth = 1.0;
    styled->edgeColor = QColor(20, 20, 20, 230);
    QVERIFY2(styled->edgeColors.size() == scene.ground->edgeSlopes.size() &&
                 styled->edgeWidths.size() == scene.ground->edgeSlopes.size() &&
                 !styled->edgeColors.empty(),
             "the fixture's colors carry no stroke per edge");
    const int stroked = int(std::count_if(styled->edgeColors.begin(), styled->edgeColors.end(),
                                          [](quint32 c) { return (c >> 24) != 0u; }));
    qInfo("%d of %zu edges have a stroke of their own", stroked, styled->edgeColors.size());
    QVERIFY2(stroked > 0, "no edge has a stroke of its own");
    scene.colors = styled;
    scene.compareViews(QStringLiteral("strokes"), [](const MeshPass::Stats &s, const char *who) {
        QVERIFY2(s.styledEdges > 0,
                 qPrintable(QStringLiteral("%1 drew no stroke per edge").arg(QLatin1String(who))));
    });
}

void TestSceneMeshLocator::locatorFieldsMatchTheDecal_data()
{
    QTest::addColumn<QList<int>>("kinds");
    QTest::newRow("colors") << QList<int>{int(MeshFieldLayer::Kind::Colors)};
    QTest::newRow("bands") << QList<int>{int(MeshFieldLayer::Kind::Bands)};
    QTest::newRow("isolines") << QList<int>{int(MeshFieldLayer::Kind::Isolines)};
    // Two layers in one locator draw; three take two.
    QTest::newRow("bandsAndIsolines")
        << QList<int>{int(MeshFieldLayer::Kind::Bands), int(MeshFieldLayer::Kind::Isolines)};
    QTest::newRow("threeLayers") << QList<int>{int(MeshFieldLayer::Kind::Colors),
                                               int(MeshFieldLayer::Kind::Bands),
                                               int(MeshFieldLayer::Kind::Isolines)};
}

void TestSceneMeshLocator::locatorFieldsMatchTheDecal()
{
    QFETCH(QList<int>, kinds);
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    // The fills left to the fields (fieldsApart), the fields synthetic: the fixture is dry.
    scene.colors = scene.plainColors(true);
    QVERIFY(scene.colors);
    auto fields = std::make_shared<MeshFieldsSnapshot>();
    for (int kind : kinds)
        fields->layers.push_back(syntheticField(scene.topology, MeshFieldLayer::Kind(kind)));
    fields->triangles = scene.topology.triangles.size();
    fields->geomRevision = scene.ground->geomRevision;
    fields->revision = 1000u + quint64(kinds.size());
    scene.fields = fields;
    const int layers = int(kinds.size());
    scene.compareViews(QStringLiteral("fields-") + QLatin1String(QTest::currentDataTag()),
                       [layers](const MeshPass::Stats &s, const char *who) {
                           QVERIFY2(s.fieldLayers == layers,
                                    qPrintable(QStringLiteral("%1 drew %2 field layers, not %3")
                                                   .arg(QLatin1String(who))
                                                   .arg(s.fieldLayers)
                                                   .arg(layers)));
                       });
}

void TestSceneMeshLocator::locatorSelectedEdgesMatchTheDecal()
{
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    // Every fifth cell and every seventh edge selected (owner 2026-12-10: the mesh layer's
    // selected edges wear 2D's cyan stroke).
    auto selection = std::make_shared<MeshSelectionSnapshot>(*scene.selection);
    const int cells = scene.loaded.results->cellCount();
    selection->cellCount = cells;
    selection->flags.assign(std::size_t(cells), 0);
    selection->selectedCount = 0;
    for (int c = 0; c < cells; c += 5) {
        selection->flags[std::size_t(c)] = 1;
        ++selection->selectedCount;
    }
    selection->edgeFlags.assign(scene.ground->edgeSlopes.size(), 0);
    selection->selectedEdges = 0;
    for (std::size_t e = 0; e < selection->edgeFlags.size(); e += 7) {
        selection->edgeFlags[e] = 1;
        ++selection->selectedEdges;
    }
    selection->revision = 20261211u;
    QVERIFY(selection->selectedEdges > 0 && selection->selectedCount > 0);
    scene.selection = selection;
    scene.compareViews(
        QStringLiteral("selected-edges"), [](const MeshPass::Stats &s, const char *who) {
            QVERIFY2(s.selected > 0 && s.selectedEdges > 0,
                     qPrintable(QStringLiteral("%1 drew %2 selected cells and %3 selected edges")
                                    .arg(QLatin1String(who))
                                    .arg(s.selected)
                                    .arg(s.selectedEdges)));
        });
}

void TestSceneMeshLocator::locatorYieldsToThePrismOnRequest()
{
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    // The switch back to M5's prism, for a comparison on any machine.
    qputenv("SWMMVIS_MESH_GROUND", "prism");
    const auto restore = qScopeGuard([] { qunsetenv("SWMMVIS_MESH_GROUND"); });
    scene.camera.setMode(Mode::Plan);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 0.0, 0.0);
    QImage image;
    MeshPass::Stats stats;
    QVERIFY(scene.draw(inputFor(scene.camera), 2, &image, &stats));
    QVERIFY2(stats.decal && !stats.locator,
             "SWMMVIS_MESH_GROUND=prism did not keep the prism decal with a locator set");
}

void TestSceneMeshLocator::locatorDrawsAChunklessSnapshot()
{
    // S2 (B3, 2026-12-11): the view's geometry for a mesh on the ground carries no triangles
    // (MeshGroundGeometry::Locator); the pass draws it by its locator alone, the same picture as
    // the prism decal of the whole geometry, submitting no cell triangle and uploading no vertex.
    // Without a locator such a geometry draws nothing, and its stats say so.
    Scene scene;
    QString error;
    if (!scene.open(&error)) {
        if (error.isEmpty())
            QSKIP("No QRhi device with texture arrays");
        QFAIL(qPrintable(error));
    }
    QVERIFY2(scene.bare->chunks.empty() && scene.bare->skirt.empty(),
             qPrintable(QStringLiteral("the Locator geometry still carries %1 chunks")
                            .arg(scene.bare->chunks.size())));
    QCOMPARE(scene.bare->cellCount, scene.ground->cellCount);
    QCOMPARE(scene.bare->triangles, scene.ground->triangles);
    QCOMPARE(scene.bare->geomRevision, scene.ground->geomRevision);
    scene.compareViews(
        QStringLiteral("chunkless"),
        [](const MeshPass::Stats &s, const char *who) {
            if (std::strcmp(who, "the locator") != 0)
                return;
            QVERIFY2(s.triangles == 0 && s.skirtTriangles == 0 && !s.uploadedGeometry,
                     qPrintable(QStringLiteral("%1 drew %2 cell and %3 skirt triangles from a "
                                               "geometry without any")
                                    .arg(QLatin1String(who))
                                    .arg(s.triangles)
                                    .arg(s.skirtTriangles)));
            QVERIFY2(s.leaves > 0, "the locator drew no leaf");
        },
        3);
    if (QTest::currentTestFailed())
        return;
    // No locator: nothing drawn, the terrain alone.
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    QImage terrain, alone;
    MeshPass::Stats none;
    QVERIFY(scene.draw(input, 0, &terrain, nullptr));
    QVERIFY(scene.draw(input, 4, &alone, &none));
    QVERIFY2(!none.decal && !none.locator && none.draws == 0 && none.triangles == 0,
             qPrintable(QStringLiteral("without a locator the chunk-less geometry recorded %1 "
                                       "draws (decal %2)")
                            .arg(none.draws)
                            .arg(none.decal)));
    QCOMPARE(differing(alone, terrain, 2), 0);
}

void TestSceneMeshLocator::locatorMeasurement()
{
    const QString h5 = qEnvironmentVariable("GLOBE_MESH_H5");
    if (h5.isEmpty())
        QSKIP("Set GLOBE_MESH_H5 to a 2D results file (tests/tools/make_synthetic_2d_project.py).");
    const QString inp = modelFor(h5);
    QVERIFY2(QFileInfo::exists(inp), qPrintable(QStringLiteral("no model at %1").arg(inp)));
    Device device = openDevice(QRhi::EnableTimestamps);
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    QRhi &rhi = *device.rhi;
    const QSize size = frameSize();
    QJsonObject report;
    report.insert(QStringLiteral("h5"), h5);
    report.insert(QStringLiteral("backend"), QString::fromUtf8(rhi.backendName()));
    report.insert(QStringLiteral("adapter"), QString::fromUtf8(rhi.driverInfo().deviceName));
    report.insert(QStringLiteral("frameWidth"), size.width());
    report.insert(QStringLiteral("frameHeight"), size.height());

    Loaded loaded;
    QString error;
    QVERIFY2(loaded.open(inp, h5, &error), qPrintable(error));
    SWMM2DResultsLayer *results = loaded.results;
    report.insert(QStringLiteral("cells"), results->cellCount());
    GeoFrame frame(loaded.window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());

    PlateauHeights plateau(10.0f);
    HeightField relief;
    relief.setProvider(&plateau);
    relief.setMeshPlacement(MeshPlacement::Draped);
    QElapsedTimer clock;
    clock.start();
    const std::shared_ptr<const MeshSnapshot> ground = buildMeshSnapshot(*results, frame, &relief);
    report.insert(QStringLiteral("decalSnapshotMs"), msSince(clock));
    QVERIFY(ground && ground->onGround);
    clock.restart();
    const MeshTopology topology = meshTopology(*results);
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, &relief);
    report.insert(QStringLiteral("locatorBuildMs"), msSince(clock));
    QVERIFY(locator);
    report.insert(QStringLiteral("locatorLeaves"), qint64(locator->leaves.size()));
    report.insert(QStringLiteral("locatorCandidates"), qint64(locator->candidates.size()));
    report.insert(QStringLiteral("locatorTableMiB"),
                  double(locator->gpuBytes()) / (1024.0 * 1024.0));
    // The same colors for both, as in locatorMatchesTheDecal: the layer's slope emphasis
    // dropped, one edge style set on both and the depth fill baked into the cells' colors
    // (fieldsApart false).
    const std::shared_ptr<const MeshColorsSnapshot> colors = [&] {
        auto plain = std::make_shared<MeshColorsSnapshot>(
            *buildMeshColors(*results, nullptr, ground.get(), false));
        plain->edgeColors.clear();
        plain->edgeWidths.clear();
        plain->edgeWidth = 1.0;
        plain->edgeColor = QColor(20, 20, 20, 230);
        return std::shared_ptr<const MeshColorsSnapshot>(plain);
    }();
    const std::shared_ptr<const MeshSelectionSnapshot> selection = buildMeshSelection(*results);
    QVERIFY(colors);
    report.insert(QStringLiteral("filledCells"), filledCells(*colors));
    QVERIFY2(filledCells(*colors) > 0, "no cell has a fill: the comparison would skip the fills");

    Target target(rhi, size);
    QVERIFY(target.ok);
    const MapExtent extent = loaded.window->canvas()->layerExtentInCanvasCRS(results);
    QVERIFY(extent.isValid());
    const double cx = 0.5 * (extent.xMin() + extent.xMax());
    const double cy = 0.5 * (extent.yMin() + extent.yMax());
    const double diagonal =
        std::hypot(extent.xMax() - extent.xMin(), extent.yMax() - extent.yMin());
    Vec3d center;
    Vec3d corner;
    QVERIFY(frame.canvasToWorld(cx, cy, 0.0, center));
    QVERIFY(frame.canvasToWorld(extent.xMin() + 40.0, extent.yMin() + 40.0, 10.0, corner));
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize(size);
    const QString dir = qEnvironmentVariable("GLOBE_SCALE_OUT", QStringLiteral(SCENE_TEST_OUTPUT));
    QDir().mkpath(dir);
    const QString name = QFileInfo(QFileInfo(h5).path()).fileName();
    const QString label = QStringLiteral("%1-%2x%3").arg(name).arg(size.width()).arg(size.height());

    // One renderer per method, kept across the views (the uploads land once).
    GlobeRenderer decalRenderer;
    decalRenderer.setHeightProvider(&plateau);
    MeshPass *mesh = nullptr;
    {
        auto owned = std::make_unique<MeshPass>();
        mesh = owned.get();
        decalRenderer.addPass(std::move(owned));
        mesh->setMesh(ground);
        mesh->setColors(colors);
        mesh->setEdgeStyle(colors->edgeWidth, colors->edgeColor);
        mesh->setSelection(selection);
    }
    GlobeRenderer locatorRenderer;
    locatorRenderer.setHeightProvider(&plateau);
    MeshPass *located = nullptr;
    {
        auto owned = std::make_unique<MeshPass>();
        located = owned.get();
        locatorRenderer.addPass(std::move(owned));
        located->setMesh(ground);
        located->setLocator(locator);
        located->setColors(colors);
        located->setEdgeStyle(colors->edgeWidth, colors->edgeColor);
        located->setSelection(selection);
    }
    GlobeRenderer bareRenderer;
    bareRenderer.setHeightProvider(&plateau);
    const auto release = qScopeGuard([&] {
        decalRenderer.release();
        locatorRenderer.release();
        bareRenderer.release();
    });

    const auto frames = [&](GlobeRenderer &renderer, const GlobeRenderer::FrameInput &input,
                            QImage *image, QJsonObject *out) {
        constexpr int kFrames = 20;
        std::vector<double> wall, gpu;
        for (int i = 0; i < 60; ++i) {
            if (target.frame(renderer, input) < 0.0)
                return false;
            if (!renderer.stats().pending)
                break;
        }
        for (int i = 0; i < kFrames; ++i) {
            const double ms = target.frame(renderer, input, i == kFrames - 1 ? image : nullptr);
            if (ms < 0.0)
                return false;
            wall.push_back(ms);
            gpu.push_back(renderer.stats().gpuMs);
        }
        if (out) {
            out->insert(QStringLiteral("wallMedianMs"), median(wall));
            out->insert(QStringLiteral("wallMaxMs"), *std::max_element(wall.begin(), wall.end()));
            out->insert(QStringLiteral("gpuMedianMs"), median(gpu));
        }
        return true;
    };
    const auto view = [&](const char *which) {
        const GlobeRenderer::FrameInput input = inputFor(camera);
        QImage bare, decal, picture;
        QJsonObject decalOut, locatorOut;
        QVERIFY(frames(bareRenderer, input, &bare, nullptr));
        QVERIFY(frames(decalRenderer, input, &decal, &decalOut));
        QVERIFY2(mesh->stats().decal && !mesh->stats().locator, "the decal did not draw");
        decalOut.insert(QStringLiteral("trianglesSubmitted"), mesh->stats().trianglesSubmitted);
        decalOut.insert(QStringLiteral("draws"), mesh->stats().draws);
        QVERIFY(frames(locatorRenderer, input, &picture, &locatorOut));
        QVERIFY2(located->stats().locator, "the locator did not draw");
        locatorOut.insert(QStringLiteral("leaves"), located->stats().leaves);
        locatorOut.insert(QStringLiteral("draws"), located->stats().draws);
        decal.save(dir +
                   QStringLiteral("/locate-%1-%2-decal.png").arg(label, QLatin1String(which)));
        picture.save(dir +
                     QStringLiteral("/locate-%1-%2-locator.png").arg(label, QLatin1String(which)));
        const int footprint = differing(decal, bare, 2);
        const int differ = differing(picture, decal, 8);
        QJsonObject out;
        out.insert(QStringLiteral("decal"), decalOut);
        out.insert(QStringLiteral("locator"), locatorOut);
        out.insert(QStringLiteral("footprintPx"), footprint);
        out.insert(QStringLiteral("differPx"), differ);
        out.insert(QStringLiteral("differShare"), footprint > 0 ? double(differ) / footprint : 0.0);
        // About how many device pixels a cell spans in this view.
        out.insert(QStringLiteral("pixelsPerCell"),
                   footprint > 0 ? double(footprint) / results->cellCount() : 0.0);
        out.insert(QStringLiteral("eyeAltitudeM"), camera.eyeAltitude());
        report.insert(QLatin1String(which), out);
        qInfo("%s: decal %.1f ms, locator %.1f ms (gpu %.1f / %.1f), %d of %d px differ", which,
              decalOut.value(QStringLiteral("wallMedianMs")).toDouble(),
              locatorOut.value(QStringLiteral("wallMedianMs")).toDouble(),
              decalOut.value(QStringLiteral("gpuMedianMs")).toDouble(),
              locatorOut.value(QStringLiteral("gpuMedianMs")).toDouble(), differ, footprint);
    };
    const auto save = [&] {
        QFile file(dir + QStringLiteral("/locate-%1.json").arg(label));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return false;
        file.write(QJsonDocument(report).toJson(QJsonDocument::Indented));
        return true;
    };
    camera.setMode(Mode::Plan);
    camera.lookAt(center, 0.7 * diagonal, 0.0, 0.0);
    view("groundOverview");
    QVERIFY(save());
    if (QTest::currentTestFailed())
        return;
    camera.setMode(Mode::Perspective);
    camera.lookAt(corner, 60.0, 35.0, 70.0);
    view("groundStreet");
    QVERIFY(save());
    if (QTest::currentTestFailed())
        return;
    camera.lookAt(center, 0.25 * diagonal, 45.0, 60.0);
    view("groundOrbit");
    QVERIFY(save());
    // The orbit as navigation: 24 headings, every frame a camera move, each method.
    const auto orbit = [&](GlobeRenderer &renderer, const char *key) {
        std::vector<double> wall;
        for (int i = 0; i <= 24; ++i) {
            camera.lookAt(center, 0.25 * diagonal, 15.0 * i, 60.0);
            const double ms = target.frame(renderer, inputFor(camera));
            QVERIFY(ms >= 0.0);
            wall.push_back(ms);
        }
        report.insert(QLatin1String(key), median(wall));
    };
    orbit(decalRenderer, "orbitDecalMedianMs");
    orbit(locatorRenderer, "orbitLocatorMedianMs");
    QVERIFY(save());
}

void TestSceneMeshLocator::locatorScale()
{
    // Scalability S2 Slice C: the on-ground mesh at scale as the view builds and draws it after
    // S2 B3: the geometry without triangles (GUI thread), the topology copy (GUI), the locator
    // (the worker's), the bands (GUI: a tile landing's cost, at a coarse and at lidar-deep DEM
    // zooms), the colors; then the first frame (uploads) and the frames at three views and
    // along an orbit, the locator alone (locatorMeasurement holds the comparison with the prism).
    const QString h5 = qEnvironmentVariable("GLOBE_MESH_H5");
    if (h5.isEmpty())
        QSKIP("Set GLOBE_MESH_H5 to a 2D results file (tests/tools/make_synthetic_2d_project.py).");
    const QString inp = modelFor(h5);
    QVERIFY2(QFileInfo::exists(inp), qPrintable(QStringLiteral("no model at %1").arg(inp)));
    Device device = openDevice(QRhi::EnableTimestamps);
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    QRhi &rhi = *device.rhi;
    const QSize size = frameSize();
    QJsonObject report;
    report.insert(QStringLiteral("h5"), h5);
    report.insert(QStringLiteral("backend"), QString::fromUtf8(rhi.backendName()));
    report.insert(QStringLiteral("adapter"), QString::fromUtf8(rhi.driverInfo().deviceName));
    report.insert(QStringLiteral("frameWidth"), size.width());
    report.insert(QStringLiteral("frameHeight"), size.height());

    const qint64 footprintStart = footprintBytes();
    QElapsedTimer clock;
    clock.start();
    Loaded loaded;
    QString error;
    QVERIFY2(loaded.open(inp, h5, &error), qPrintable(error));
    report.insert(QStringLiteral("loadMs"), msSince(clock));
    report.insert(QStringLiteral("loadFootprintMiB"), mib(footprintBytes() - footprintStart));
    SWMM2DResultsLayer *results = loaded.results;
    report.insert(QStringLiteral("cells"), results->cellCount());
    GeoFrame frame(loaded.window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());

    PlateauHeights plateau(10.0f);
    HeightField relief;
    relief.setProvider(&plateau);
    relief.setMeshPlacement(MeshPlacement::Draped);
    // GlobeView::rebuildMesh on a terrain: the geometry without triangles, on the GUI thread.
    const qint64 footprintLoaded = footprintBytes();
    clock.restart();
    const std::shared_ptr<const MeshSnapshot> bare =
        buildMeshSnapshot(*results, frame, &relief, MeshGroundGeometry::Locator);
    const double bareMs = msSince(clock);
    report.insert(QStringLiteral("bareSnapshotMs"), bareMs);
    QVERIFY(bare && bare->onGround && bare->chunks.empty());
    // GlobeView::rebuildMeshLocator: the topology copied on the GUI thread, the locator built
    // on the worker.
    clock.restart();
    const MeshTopology topology = meshTopology(*results);
    const double topologyMs = msSince(clock);
    report.insert(QStringLiteral("topologyCopyMs"), topologyMs);
    clock.restart();
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, &relief);
    const double locatorMs = msSince(clock);
    report.insert(QStringLiteral("locatorBuildMs"), locatorMs);
    QVERIFY(locator);
    report.insert(QStringLiteral("locatorLeaves"), qint64(locator->leaves.size()));
    report.insert(QStringLiteral("locatorCandidates"), qint64(locator->candidates.size()));
    report.insert(QStringLiteral("locatorTableMiB"), mib(qint64(locator->gpuBytes())));
    // The bands (GUI thread: what a tile landing costs) under a plateau whose tiles exist at
    // every zoom to the DEM's deepest (10 a coarse DEM, 16 a 10 m one, 20 a lidar one): every
    // tile under the mesh cached at that zoom, the most a landing can read.
    QJsonObject bandsOut;
    std::shared_ptr<const MeshLocatorBands> bands;
    for (const int zoom : {10, 16, 20}) {
        PlateauHeights deep(10.0f, zoom);
        HeightField onDeep;
        onDeep.setProvider(&deep);
        onDeep.setMeshPlacement(MeshPlacement::Draped);
        std::vector<double> ms;
        for (int i = 0; i < 3; ++i) {
            clock.restart();
            const std::shared_ptr<const MeshLocatorBands> built =
                buildMeshLocatorBands(*locator, onDeep);
            ms.push_back(msSince(clock));
            QVERIFY(built);
            if (zoom == 10)
                bands = built;
        }
        bandsOut.insert(QStringLiteral("zoom%1").arg(zoom), median(ms));
        qInfo("bands at zoom %d: %.1f ms", zoom, median(ms));
    }
    report.insert(QStringLiteral("bandsBuildMs"), bandsOut);
    QVERIFY(bands);
    // GlobeView::rebuildMesh: the colors with the fields apart, the fields, the selection.
    clock.restart();
    const std::shared_ptr<const MeshColorsSnapshot> colors =
        buildMeshColors(*results, nullptr, bare.get(), true);
    const double colorsMs = msSince(clock);
    report.insert(QStringLiteral("colorsMs"), colorsMs);
    clock.restart();
    const std::shared_ptr<const MeshFieldsSnapshot> fields = buildMeshFields(*results);
    const double fieldsMs = msSince(clock);
    report.insert(QStringLiteral("fieldsMs"), fieldsMs);
    clock.restart();
    const std::shared_ptr<const MeshSelectionSnapshot> selection =
        buildMeshSelection(*results, nullptr, bare.get(), &frame, &relief);
    const double selectionMs = msSince(clock);
    report.insert(QStringLiteral("selectionMs"), selectionMs);
    QVERIFY(colors);
    report.insert(QStringLiteral("filledCells"), filledCells(*colors));
    report.insert(QStringLiteral("buildsFootprintMiB"), mib(footprintBytes() - footprintLoaded));
    // The GUI thread's work before the first frame (the bands once, at zoom 10).
    const double guiMs = bareMs + topologyMs + bandsOut.value(QStringLiteral("zoom10")).toDouble() +
                         colorsMs + fieldsMs + selectionMs;
    report.insert(QStringLiteral("guiBuildMs"), guiMs);

    Target target(rhi, size);
    QVERIFY(target.ok);
    const MapExtent extent = loaded.window->canvas()->layerExtentInCanvasCRS(results);
    QVERIFY(extent.isValid());
    const double cx = 0.5 * (extent.xMin() + extent.xMax());
    const double cy = 0.5 * (extent.yMin() + extent.yMax());
    const double diagonal =
        std::hypot(extent.xMax() - extent.xMin(), extent.yMax() - extent.yMin());
    Vec3d center;
    Vec3d corner;
    QVERIFY(frame.canvasToWorld(cx, cy, 0.0, center));
    QVERIFY(frame.canvasToWorld(extent.xMin() + 40.0, extent.yMin() + 40.0, 10.0, corner));
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize(size);
    const QString dir = qEnvironmentVariable("GLOBE_SCALE_OUT", QStringLiteral(SCENE_TEST_OUTPUT));
    QDir().mkpath(dir);
    const QString name = QFileInfo(QFileInfo(h5).path()).fileName();
    const QString label = QStringLiteral("%1-%2x%3").arg(name).arg(size.width()).arg(size.height());

    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    MeshPass *located = nullptr;
    {
        auto owned = std::make_unique<MeshPass>();
        located = owned.get();
        renderer.addPass(std::move(owned));
        located->setMesh(bare);
        located->setLocator(locator);
        located->setLocatorBands(bands);
        located->setColors(colors);
        located->setFields(fields);
        located->setEdgeStyle(colors->edgeWidth, colors->edgeColor);
        located->setSelection(selection);
    }
    const auto release = qScopeGuard([&] { renderer.release(); });

    const auto view = [&](const char *which) {
        const GlobeRenderer::FrameInput input = inputFor(camera);
        // The first frame at the view (the uploads, at the first view), the frames until the
        // terrain's tiles have landed, then 20 frames timed.
        const double first = target.frame(renderer, input);
        QVERIFY(first >= 0.0);
        QVERIFY2(located->stats().locator, "the locator did not draw");
        const bool uploaded = located->stats().uploadedLocator;
        for (int i = 0; i < 60 && renderer.stats().pending; ++i)
            QVERIFY(target.frame(renderer, input) >= 0.0);
        constexpr int kFrames = 20;
        std::vector<double> wall, gpu;
        QImage picture;
        for (int i = 0; i < kFrames; ++i) {
            const double ms = target.frame(renderer, input, i == kFrames - 1 ? &picture : nullptr);
            QVERIFY(ms >= 0.0);
            wall.push_back(ms);
            gpu.push_back(renderer.stats().gpuMs);
        }
        picture.save(dir + QStringLiteral("/scale-%1-%2.png").arg(label, QLatin1String(which)));
        const double max = *std::max_element(wall.begin(), wall.end());
        QJsonObject out;
        out.insert(QStringLiteral("firstFrameMs"), first);
        out.insert(QStringLiteral("uploadedLocator"), uploaded);
        out.insert(QStringLiteral("wallMedianMs"), median(wall));
        out.insert(QStringLiteral("wallMaxMs"), max);
        out.insert(QStringLiteral("gpuMedianMs"), median(gpu));
        out.insert(QStringLiteral("leaves"), located->stats().leaves);
        out.insert(QStringLiteral("draws"), located->stats().draws);
        out.insert(QStringLiteral("passOwnedMiB"), mib(located->stats().ownedBytes));
        out.insert(QStringLiteral("eyeAltitudeM"), camera.eyeAltitude());
        report.insert(QLatin1String(which), out);
        qInfo("%s: first %.1f ms, then %.1f ms (max %.1f, gpu %.1f), %d leaves, %d draws", which,
              first, median(wall), max, median(gpu), located->stats().leaves,
              located->stats().draws);
    };
    const auto save = [&] {
        QFile file(dir + QStringLiteral("/scale-%1.json").arg(label));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return false;
        file.write(QJsonDocument(report).toJson(QJsonDocument::Indented));
        return true;
    };
    camera.setMode(Mode::Plan);
    camera.lookAt(center, 0.7 * diagonal, 0.0, 0.0);
    view("groundOverview");
    if (QTest::currentTestFailed())
        return;
    // The first display: the GUI thread's builds, the worker's locator, the first frame.
    const double firstFrameMs = report.value(QStringLiteral("groundOverview"))
                                    .toObject()
                                    .value(QStringLiteral("firstFrameMs"))
                                    .toDouble();
    report.insert(QStringLiteral("firstDisplayMs"), guiMs + locatorMs + firstFrameMs);
    QVERIFY(save());
    camera.setMode(Mode::Perspective);
    camera.lookAt(corner, 60.0, 35.0, 70.0);
    view("groundStreet");
    if (QTest::currentTestFailed())
        return;
    QVERIFY(save());
    camera.lookAt(center, 0.25 * diagonal, 45.0, 60.0);
    view("groundOrbit");
    if (QTest::currentTestFailed())
        return;
    QVERIFY(save());
    // The orbit as navigation: 24 headings, every frame a camera move.
    std::vector<double> wall;
    for (int i = 0; i <= 24; ++i) {
        camera.lookAt(center, 0.25 * diagonal, 15.0 * i, 60.0);
        const double ms = target.frame(renderer, inputFor(camera));
        QVERIFY(ms >= 0.0);
        wall.push_back(ms);
    }
    report.insert(QStringLiteral("orbitLocatorMedianMs"), median(wall));
    report.insert(QStringLiteral("framesFootprintMiB"), mib(footprintBytes() - footprintStart));
    QVERIFY(save());
    qInfo("first display %.1f ms (gui %.1f, locator %.1f, first frame %.1f), orbit %.1f ms",
          guiMs + locatorMs + firstFrameMs, guiMs, locatorMs, firstFrameMs, median(wall));
}

QTEST_MAIN(TestSceneMeshLocator)
#include "test_scene_mesh_locator.moc"
