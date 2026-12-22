/**
 * @file      test_scene_mesh.cpp
 * @brief     3D globe viewer P5.1: the 2D mesh snapshot built from the results layer.
 * @details   P5 sub-plan section 2, P5.1, on a synthetic mesh (a FakeSource over IMesh2DSource in
 *            EPSG:32632: a 2 x 2 grid of 10 m squares split into 8 triangles plus one quad to
 *            the east, 11 vertices, 9 cells, a 10-triangle display fan, the bed sloping up to the
 *            east and north):
 *            1. one chunk of 30 vertices, three per display triangle; every vertex within the
 *               float budget of GeoFrame::canvasToWorld at its bed height; its cell and corner
 *               packed; with a HeightField the heights are exaggerated about the base height;
 *            2. the quad's two triangles flag the edge they share and nothing else;
 *            3. a 30,258-cell synthetic splits into chunks of at most 65,536 vertices that
 *               together hold every triangle once;
 *            4. the boundary loops close: the small mesh gives one loop of 10 points along its
 *               boundary edges, the large one a loop around the grid;
 *            5. revisions: new on every build, the layer's geometry revision carried.
 *            P5.5 (R2): the same cells as a 2D mesh layer (SWMM2DMeshLayer) without results: its
 *            own geometry, its cell row's elevation classes, a flat fill, its edge row's color and
 *            visibility; under results, a dry cell shows the mesh layer's fill.
 *            Owner 2026-12-08 (the mesh representation would not turn off): the mesh layer's rows
 *            alone draw it, never the results layer's own mesh row (in no tree, as in 2D); edges
 *            draw over cells that show no color. Owner 2026-12-10: at its bed the mesh stands
 *            against the terrain as it is, so where the bed differs from it the difference shows.
 *            P5.8a: the mesh vertices (the results layer's "Mesh Vertices" row and the mesh
 *            layer's vertex rows) as markers at the bed, in their rows' color, size, shape and
 *            outline, culled to the view's footprint, held back while the cells are small on the
 *            screen (2D's LOD gate at the view's scale), drawn by MeshOverlayPass.
 *            P5.8b: the velocity row's arrows, one for one 2D's for the view's footprint and
 *            scale, lying on the water of the cell under each (exaggerated as the water is), as
 *            wide as 2D draws them at that scale, in the row's color and opacity, turning with the
 *            flow at a step; none while the row, its Arrows or the layer is off; drawn by
 *            MeshOverlayPass pointing the way the water runs.
 *            C6d: the Flow Velocity row's glyphs (2D's legacy arrows) as 2D's Pass 4 draws them:
 *            on a grid at the row's spacing, each tail at its grid point, the length and color
 *            the style's for the speed, at the row's opacity; one per display triangle in the
 *            dense mode, none under the dry-depth cutoff; none while the row is off or the layer
 *            has no velocity. Scalability S5a: the topology's one edge index finds every edge at
 *            its wireframe index from either end, and no quad diagonal.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/groundwatermapmarkers.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "layers/swmmmodellayer.h"
#include "map/spatialreferencesystem.h"
#include "mesh/meshcellgeom.h"
#include "render/classificationcolorsampler.h"
#include "render/classificationscheme.h"
#include "render/flowparticles.h"
#include "render/markershape.h"
#include "render/qsg2dlodpolicy.h"
#include "render/qsgpremultiply.h"
#include "render/resultscalargeometry.h"
#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/coupledcellsublayer.h"
#include "render/sublayers/couplednodesublayer.h"
#include "render/sublayers/flowstreaksublayer.h"
#include "render/sublayers/groundwatermarkersublayer.h"
#include "render/sublayers/isolinesublayer.h"
#include "render/sublayers/meshbcsublayer.h"
#include "render/sublayers/meshedgesublayer.h"
#include "render/sublayers/meshfillsublayer.h"
#include "render/sublayers/meshnodesublayer.h"
#include "render/sublayers/resultscalarsublayer.h"
#include "render/sublayers/resultvectorsublayer.h"
#include "render/sublayers/scalarfillsublayer.h"
#include "render/sublayers/velocityvectorsublayer.h"
#include "render/sublayers/watersurfacesublayer.h"
#include "scene/basemaptilesource.h"
#include "scene/drapelayers.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/heightfield.h"
#include "scene/meshoverlaypass.h"
#include "scene/meshpass.h"
#include "scene/meshpick.h"
#include "scene/meshsnapshot.h"
#include "scene/scenecameramodel.h"
#include "scene/tilepyramid.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QOffscreenSurface>
#include <QRegularExpression>
#include <QTest>
#include <QTimeZone>

#include <rhi/qrhi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

using namespace openswmmvis::scene;

namespace
{

constexpr double kFloatBudget = 1.1e-3; ///< Float offsets from a 32 km cell's center, meters.
constexpr double kX0 = 500000.0;        ///< EPSG:32632 easting of the mesh's southwest corner.
constexpr double kY0 = 6100000.0;       ///< EPSG:32632 northing of the mesh's southwest corner.
constexpr double kSpacing = 10.0;       ///< Vertex spacing, meters.
constexpr double kBaseHeight = 20.0;    ///< The bed at the southwest corner, meters.

/*! \brief The bed: 0.1 m/m up to the east, 0.05 m/m up to the north. */
double bedAt(double x, double y)
{
    return kBaseHeight + 0.1 * (x - kX0) + 0.05 * (y - kY0);
}

/*! \brief P5.8b: a reported surface dataset of \p frames frames, as an engine's .h5 lists one. */
openswmmvis::io::Mesh2DResultVariable surfaceVariable(const QString &dataset, const QString &label,
                                                      const QString &units, int frames)
{
    openswmmvis::io::Mesh2DResultVariable v;
    v.dataset = dataset;
    v.domain = openswmmvis::io::Mesh2DResultVariable::Domain::Surface;
    v.label = label;
    v.units = units;
    v.unitsKnown = true;
    v.temporal = openswmmvis::io::Mesh2DResultVariable::Temporal::Reported;
    v.frameCount = frames;
    return v;
}

/*! \brief A mesh in EPSG:32632 meters with one dry frame; the cells as given. */
class FakeSource : public IMesh2DSource
{
public:
    FakeSource(std::vector<double> vx, std::vector<double> vy,
               std::vector<std::array<int, 4>> cells)
        : m_vx(std::move(vx)), m_vy(std::move(vy)), m_cells(std::move(cells))
    {
        m_vz.reserve(m_vx.size());
        for (std::size_t i = 0; i < m_vx.size(); ++i)
            m_vz.push_back(bedAt(m_vx[i], m_vy[i]));
    }

    /*! \brief The depth frames (one value per cell each); one dry frame until set. */
    void setFrames(std::vector<std::vector<float>> frames) { m_frames = std::move(frames); }

    /*! \brief P5.8b: the velocity frames, east and north (one value per cell each); with them
     *         the source lists its depth and velocity datasets. */
    void setVelocity(std::vector<std::vector<float>> east, std::vector<std::vector<float>> north)
    {
        m_east = std::move(east);
        m_north = std::move(north);
    }

    /*! \brief C6d: the velocity frames are also the source's stored face velocities
     *         (Mesh2_face_vx, Mesh2_face_vy), which the layer's own velocity reads. */
    void storeVelocity() { m_stored = true; }

    bool hasFaceField(const char *dataset) const override
    {
        return m_stored &&
               (qstrcmp(dataset, "Mesh2_face_vx") == 0 || qstrcmp(dataset, "Mesh2_face_vy") == 0);
    }

    bool readFaceFieldAt(const char *dataset, int t, std::vector<float> &values) override
    {
        const auto &frames = qstrcmp(dataset, "Mesh2_face_vx") == 0 ? m_east : m_north;
        if (!hasFaceField(dataset) || t < 0 || std::size_t(t) >= frames.size())
            return false;
        values = frames[std::size_t(t)];
        return true;
    }

    QVector<openswmmvis::io::Mesh2DResultVariable>
    faceVariables(QStringList *warnings = nullptr) const override
    {
        if (warnings)
            warnings->clear();
        if (m_east.empty())
            return {};
        const int frames = timeCount();
        return {surfaceVariable(QStringLiteral("Mesh2_face_depth"),
                                QStringLiteral("Surface — overland flow depth"),
                                QStringLiteral("m"), frames),
                surfaceVariable(QStringLiteral("Mesh2_face_vx"),
                                QStringLiteral("Surface — cell velocity X"),
                                QStringLiteral("m s-1"), frames),
                surfaceVariable(QStringLiteral("Mesh2_face_vy"),
                                QStringLiteral("Surface — cell velocity Y"),
                                QStringLiteral("m s-1"), frames)};
    }

    bool readFaceVariableAt(const openswmmvis::io::Mesh2DResultVariable &variable, int t,
                            std::vector<float> &values,
                            std::vector<openswmmvis::io::Mesh2DValueStatus> &status) override
    {
        values.clear();
        status.clear();
        if (t < 0 || t >= timeCount())
            return false;
        if (variable.dataset == QLatin1String("Mesh2_face_depth")) {
            if (!readDepthsAt(t, values))
                return false;
        } else if (variable.dataset == QLatin1String("Mesh2_face_vx") &&
                   std::size_t(t) < m_east.size()) {
            values = m_east[std::size_t(t)];
        } else if (variable.dataset == QLatin1String("Mesh2_face_vy") &&
                   std::size_t(t) < m_north.size()) {
            values = m_north[std::size_t(t)];
        } else {
            return false;
        }
        status.assign(values.size(), openswmmvis::io::Mesh2DValueStatus::Valid);
        return true;
    }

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
    std::vector<std::vector<float>> m_east, m_north;
    bool m_stored = false;
};

/*!
 * \brief The small mesh: vertices 0..8 the 3 x 3 grid (row by row from the southwest), 9 and 10
 *        the quad's east corners at x = 30 m; cells 0..7 the triangles, 8 the quad
 *        {(20,0), (30,0), (30,10), (20,10)}.
 */
std::unique_ptr<FakeSource> squaresPlusQuad()
{
    std::vector<double> vx;
    std::vector<double> vy;
    for (int j = 0; j <= 2; ++j)
        for (int i = 0; i <= 2; ++i) {
            vx.push_back(kX0 + i * kSpacing);
            vy.push_back(kY0 + j * kSpacing);
        }
    vx.push_back(kX0 + 3 * kSpacing);
    vy.push_back(kY0);
    vx.push_back(kX0 + 3 * kSpacing);
    vy.push_back(kY0 + kSpacing);
    const auto vid = [](int i, int j) { return j * 3 + i; };
    std::vector<std::array<int, 4>> cells;
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            cells.push_back({vid(i, j), vid(i + 1, j), vid(i + 1, j + 1), -1});
            cells.push_back({vid(i, j), vid(i + 1, j + 1), vid(i, j + 1), -1});
        }
    cells.push_back({vid(2, 0), 9, 10, vid(2, 1)});
    return std::make_unique<FakeSource>(std::move(vx), std::move(vy), std::move(cells));
}

/*! \brief An n x n grid of squares, two triangles each. */
std::unique_ptr<FakeSource> grid(int n)
{
    std::vector<double> vx;
    std::vector<double> vy;
    for (int j = 0; j <= n; ++j)
        for (int i = 0; i <= n; ++i) {
            vx.push_back(kX0 + i * kSpacing);
            vy.push_back(kY0 + j * kSpacing);
        }
    const auto vid = [n](int i, int j) { return j * (n + 1) + i; };
    std::vector<std::array<int, 4>> cells;
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            cells.push_back({vid(i, j), vid(i + 1, j), vid(i + 1, j + 1), -1});
            cells.push_back({vid(i, j), vid(i + 1, j + 1), vid(i, j + 1), -1});
        }
    return std::make_unique<FakeSource>(std::move(vx), std::move(vy), std::move(cells));
}

/*! \brief The source's cells as a 2D mesh layer's mesh, as the app reads one from an .inp. */
mesh::MeshResult meshResultOf(IMesh2DSource &source)
{
    std::vector<double> vx;
    std::vector<double> vy;
    std::vector<double> vz;
    std::vector<std::array<int, 4>> cells;
    mesh::MeshResult result;
    if (!source.readCells(vx, vy, vz, cells))
        return result;
    for (std::size_t i = 0; i < vx.size(); ++i) {
        mesh::MeshVertex vertex;
        vertex.xy = QPointF(vx[i], vy[i]);
        vertex.z = vz[i];
        result.vertices.append(vertex);
    }
    for (const auto &cell : cells) {
        mesh::MeshTriangle triangle;
        triangle.v0 = cell[0];
        triangle.v1 = cell[1];
        triangle.v2 = cell[2];
        triangle.v3 = cell[3];
        result.triangles.append(triangle);
    }
    return result;
}

/*! \brief A cell's corner-mean bed in the mesh layer's units. */
double cellBedOf(const SWMM2DMeshLayer &layer, int cell)
{
    const mesh::MeshTriangle &t = layer.mesh().triangles[cell];
    double sum = 0.0;
    int n = 0;
    for (int v : {t.v0, t.v1, t.v2, t.v3})
        if (v >= 0) {
            sum += layer.mesh().vertices[v].z;
            ++n;
        }
    return sum / n;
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

/*! \brief The layer's vertex nearest to the chunk vertex \p vertex, and how far, per component. */
std::pair<int, double> nearestVertex(const SWMM2DResultsLayer &layer, const GeoFrame &frame,
                                     const HeightField *relief, const MeshChunk &chunk,
                                     const MeshVertex &vertex)
{
    const Vec3d world =
        chunk.anchor + Vec3d(vertex.position[0], vertex.position[1], vertex.position[2]);
    const std::vector<double> &bed = layer.vertexBedElevations();
    int best = -1;
    double bestError = INFINITY;
    for (int v = 0; v < layer.m_sceneVerts.size(); ++v) {
        const double height = relief ? relief->relief(bed[std::size_t(v)]) : bed[std::size_t(v)];
        const Vec3d expected = placed(layer, frame, v, height);
        const Vec3d d = expected - world;
        const double error = std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)});
        if (error < bestError) {
            bestError = error;
            best = v;
        }
    }
    return {best, bestError};
}

using Edge = std::pair<int, int>;

Edge edgeOf(int a, int b)
{
    return a < b ? Edge{a, b} : Edge{b, a};
}

/*! \brief The edges of the layer's display fan that belong to exactly one triangle. */
std::set<Edge> boundaryEdges(const SWMM2DResultsLayer &layer)
{
    std::map<Edge, int> count;
    for (const auto &tri : layer.triVertexIndices()) {
        if (tri[0] < 0)
            continue;
        for (int k = 0; k < 3; ++k)
            ++count[edgeOf(tri[k], tri[(k + 1) % 3])];
    }
    std::set<Edge> out;
    for (const auto &[edge, n] : count)
        if (n == 1)
            out.insert(edge);
    return out;
}

// ---- P5.2: offscreen drawing (test_scene_network.cpp's device and draw) ----------------------

QString outputDir()
{
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT "/mesh");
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

/*! \brief One render target kept across draws, so a pass's uploads can be watched frame by frame. */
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

/*!
 * \brief Owner 2026-12-10 (imagery on the Ground): half-transparent imagery, red west of a
 *        meridian and blue east of it, the same picture on every tile at every zoom.
 */
class SplitImagery : public TileImageProvider
{
public:
    explicit SplitImagery(double splitLon) : m_splitLon(splitLon) {}
    std::shared_ptr<const TileImage> tileImage(const TileId &tile, bool) override
    {
        auto it = m_images.find(tile);
        if (it != m_images.end())
            return it.value();
        const TileBounds b = TilePyramid::bounds(tile);
        QImage image(256, 256, QImage::Format_RGBA8888_Premultiplied);
        for (int x = 0; x < 256; ++x) {
            const double lon = b.west + (x + 0.5) / 256.0 * (b.east - b.west);
            const QColor color = lon < m_splitLon ? QColor(255, 0, 0, 128) : QColor(0, 0, 255, 128);
            for (int y = 0; y < 256; ++y)
                image.setPixelColor(x, y, color);
        }
        auto made = TileImage::fromImage(image);
        m_images.insert(tile, made);
        return made;
    }
    int maxDataZoom() const override { return 18; }
    quint64 revision() const override { return 1; }

private:
    double m_splitLon;
    QHash<TileId, std::shared_ptr<const TileImage>> m_images;
};

/*! \brief A terrain at one height everywhere (test_scene_network's), for the mask (P5.3). */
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

/*!
 * \brief Owner 2026-12-08 (the mesh on the terrain): a terrain that ramps across every tile, at
 *        a zoom deep enough (20: tiles about 22 m wide at the fixture) that the mesh's vertices
 *        each stand on a different height.
 */
class RampHeights : public HeightTileProvider
{
public:
    RampHeights()
    {
        m_tile = std::make_shared<HeightTile>();
        auto &t = *m_tile;
        t.texels.assign(size_t(HeightTile::kSize * HeightTile::kSize * HeightTile::kChannels),
                        0.0f);
        for (int j = 0; j < HeightTile::kSize; ++j)
            for (int i = 0; i < HeightTile::kSize; ++i) {
                const std::size_t k =
                    std::size_t((j * HeightTile::kSize + i) * HeightTile::kChannels);
                t.texels[k] = float(120.0 + 0.5 * i + 0.25 * j);
                t.texels[k + 1] = 1.0f;
            }
        t.minHeight = 120.0f;
        t.maxHeight = float(120.0 + 0.75 * (HeightTile::kSize - 1));
        t.anyValid = true;
    }
    std::shared_ptr<const HeightTile> heightTile(const TileId &, bool) override { return m_tile; }
    int maxDataZoom() const override { return 20; }
    double maxCachedHeight() const override { return m_tile->maxHeight; }
    quint64 revision() const override { return 1; }

private:
    std::shared_ptr<HeightTile> m_tile;
};

/*!
 * \brief Owner 2026-12-09 (the draped mesh cut by the terrain): a terrain of bumps smaller than
 *        the mesh's cells, \p amplitude meters about \p base every \p period meters each way
 *        around (lon0, lat0), so the cells draped on it (flat between their corners) pass under
 *        its crests.
 */
class BumpHeights : public HeightTileProvider
{
public:
    BumpHeights(double base, double amplitude, double period, double lon0, double lat0,
                double swell = 0.0, double swellPeriod = 1.0)
        : m_base(base), m_amplitude(amplitude), m_period(period), m_lon0(lon0), m_lat0(lat0),
          m_swell(swell), m_swellPeriod(swellPeriod)
    {
    }
    std::shared_ptr<const HeightTile> heightTile(const TileId &id, bool) override
    {
        const auto key = std::tuple(id.z, id.x, id.y);
        auto &slot = m_tiles[key];
        if (slot)
            return slot;
        auto tile = std::make_shared<HeightTile>();
        tile->texels.assign(
            std::size_t(HeightTile::kSize * HeightTile::kSize * HeightTile::kChannels), 0.0f);
        const TileBounds b = TilePyramid::bounds(id);
        const auto mercator = [](double latDeg) {
            return std::log(std::tan(M_PI / 4.0 + latDeg * M_PI / 360.0));
        };
        const double yNorth = mercator(b.north);
        const double ySouth = mercator(b.south);
        constexpr double n = HeightTile::kSize - 1;
        const double eastMeters = 111320.0 * std::cos(m_lat0 * M_PI / 180.0);
        for (int j = 0; j < HeightTile::kSize; ++j)
            for (int i = 0; i < HeightTile::kSize; ++i) {
                const double lon = b.west + (b.east - b.west) * i / n;
                const double y = yNorth - (yNorth - ySouth) * j / n;
                const double lat = (2.0 * std::atan(std::exp(y)) - M_PI / 2.0) * 180.0 / M_PI;
                const double dx = (lon - m_lon0) * eastMeters;
                const double dy = (lat - m_lat0) * 110540.0;
                const std::size_t k =
                    std::size_t((j * HeightTile::kSize + i) * HeightTile::kChannels);
                tile->texels[k] = float(m_base +
                                        m_amplitude * std::sin(2.0 * M_PI * dx / m_period) *
                                            std::sin(2.0 * M_PI * dy / m_period) +
                                        m_swell * std::sin(2.0 * M_PI * dx / m_swellPeriod));
                tile->texels[k + 1] = 1.0f;
            }
        tile->minHeight = float(m_base - m_amplitude - m_swell);
        tile->maxHeight = float(m_base + m_amplitude + m_swell);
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

/*!
 * \brief Frames until every tile in view is drawn with its own composed image and nothing is
 *        pending (the imagery composes on workers between frames); null when that never comes.
 */
QImage drawWithTiles(Offscreen &offscreen, GlobeRenderer &renderer,
                     const GlobeRenderer::FrameInput &input)
{
    QImage image;
    const bool done = QTest::qWaitFor(
        [&] {
            image = offscreen.drawOnce(renderer, input);
            const GlobeRenderer::Stats &s = renderer.stats();
            return image.isNull() ||
                   (!s.pending && s.tilesSelected > 0 && s.tilesBare == 0 && s.tilesAncestor == 0);
        },
        15000);
    return done ? image : QImage();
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

/*! \brief The world position over cell \p cell's center, at its mean bed height. */
Vec3d cellCenter(const SWMM2DResultsLayer &layer, const GeoFrame &frame, int cell)
{
    const auto &corners = layer.cellVertexIndices()[std::size_t(cell)];
    const std::vector<double> &bed = layer.vertexBedElevations();
    double x = 0.0, y = 0.0, z = 0.0;
    int n = 0;
    for (int v : corners) {
        if (v < 0)
            continue;
        x += layer.m_sceneVerts[v].x();
        y += -layer.m_sceneVerts[v].y();
        z += bed[std::size_t(v)];
        ++n;
    }
    Vec3d world;
    frame.canvasToWorld(x / n, y / n, z / n, world);
    return world;
}

/*! \brief The world position of the midpoint of the mesh edge \p a to \p b, on the bed. */
Vec3d edgeMidpoint(const SWMM2DResultsLayer &layer, const GeoFrame &frame, int a, int b)
{
    const std::vector<double> &bed = layer.vertexBedElevations();
    const QPointF p = (layer.m_sceneVerts[a] + layer.m_sceneVerts[b]) / 2.0;
    Vec3d world;
    frame.canvasToWorld(p.x(), -p.y(), (bed[std::size_t(a)] + bed[std::size_t(b)]) / 2.0, world);
    return world;
}

QPoint pixelOf(const SceneCameraModel &camera, const Vec3d &world)
{
    const std::optional<QPointF> at = camera.pixelAt(world);
    return at ? QPoint(int(std::floor(at->x())), int(std::floor(at->y()))) : QPoint(-1, -1);
}

/*!
 * \brief A results layer over the small mesh with the given cell depths, its cell depth fill row
 *        shown (classified, 4 classes over 0-2 m) and the other depth passes hidden.
 */
void showDepthFill(SWMM2DResultsLayer &layer, std::unique_ptr<FakeSource> source,
                   std::vector<std::vector<float>> frames)
{
    source->setFrames(std::move(frames));
    layer.setSource(std::move(source));
    layer.setCurrentTimeIndex(0);
    if (auto *bands = layer.contourBandSublayer())
        bands->setVisible(false);
    if (auto *smooth = layer.smoothDepthFillSublayer())
        smooth->setVisible(false);
    if (auto *meshFill = layer.meshFillSublayer())
        meshFill->setVisible(false); // dry cells show nothing (P5.3 shows it where it wants)
    auto *fill = layer.cellDepthFillSublayer();
    fill->setVisible(true);
    auto *style = fill->fillStyle();
    style->setClassified(true);
    style->setBandCount(4);
    style->setUseCustomRange(true);
    style->setRangeMin(0.0);
    style->setRangeMax(2.0);
}

/*! \brief The color the 2D renderer's flat depth fill gives a cell of depth \p depth. */
QColor expectedDepthColor(const SWMM2DResultsLayer &layer, double depth)
{
    const auto *style = layer.cellDepthFillSublayer()->fillStyle();
    const auto [vMin, vMax] = layer.depthFillRange(style, layer.dryDepth());
    const QVector<double> edges =
        style->scheme().levelEdges(vMin, vMax, layer.depthClassificationSamples(style->scheme()));
    const OpenSWMM::Render::ClassificationColorSampler palette(style->scheme(), vMin, vMax,
                                                               std::max(1, int(edges.size()) - 1));
    return palette.classifiedColor(depth, edges);
}

/*! \brief A plan view over the small mesh: 400 x 300 logical pixels, about 7 px per meter. */
void lookDown(SceneCameraModel &camera, const GeoFrame &frame)
{
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(SceneCameraModel::Mode::Plan);
    Vec3d center;
    frame.canvasToWorld(kX0 + 15.0, kY0 + 10.0, bedAt(kX0 + 15.0, kY0 + 10.0), center);
    camera.lookAt(center, 45.0, 0.0, 0.0);
}

/*! \brief Phase D: \p color premultiplied as 2D premultiplies it (qsgpremultiply.h). */
QRgb premultiplied(const QColor &color)
{
    const QColor c = color.toRgb();
    const auto a = quint8(c.alpha());
    return qRgba(OpenSWMM::Render::premul(quint8(c.red()), a),
                 OpenSWMM::Render::premul(quint8(c.green()), a),
                 OpenSWMM::Render::premul(quint8(c.blue()), a), a);
}

/*!
 * \brief Phase D: the corner depths 2D draws the depth passes over: each display triangle's
 *        dv0..dv2, NaN for one with a NaN corner or none above the dry cutoff (0).
 */
std::vector<std::array<float, 3>> drawnCornerDepths(const SWMM2DResultsLayer &layer)
{
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    std::vector<std::array<float, 3>> out;
    for (const SWMM2DResultsLayer::SceneTri &t : layer.m_sceneTris) {
        const std::array<float, 3> d{t.dv0, t.dv1, t.dv2};
        const bool drawn = std::isfinite(d[0]) && std::isfinite(d[1]) && std::isfinite(d[2]) &&
                           std::max({d[0], d[1], d[2]}) > 0.0f;
        out.push_back(drawn ? d : std::array<float, 3>{kNaN, kNaN, kNaN});
    }
    return out;
}

/*! \brief Whether \p a and \p b hold the same corner values, NaN matching NaN. */
bool sameCorners(const std::vector<std::array<float, 3>> &a,
                 const std::vector<std::array<float, 3>> &b)
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        for (std::size_t k = 0; k < 3; ++k)
            if (!(a[i][k] == b[i][k] || (std::isnan(a[i][k]) && std::isnan(b[i][k]))))
                return false;
    return true;
}

/*! \brief Phase D: the first layer of \p fields drawn for row \p rowId, or null. */
const MeshFieldLayer *fieldOf(const MeshFieldsSnapshot &fields, const QString &rowId)
{
    for (const MeshFieldLayer &layer : fields.layers)
        if (layer.rowId == rowId)
            return &layer;
    return nullptr;
}

/*! \brief Phase D: the rows of \p fields' layers bottom-up; empty for none. */
QStringList rowsOf(const MeshFieldsSnapshot *fields)
{
    QStringList rows;
    if (fields)
        for (const MeshFieldLayer &layer : fields->layers)
            rows << layer.rowId;
    return rows;
}

/*! \brief Row \p id's position in \p layer's paint order (bottom-up), -1 when absent. */
int rowPosition(const SWMM2DResultsLayer &layer, const QString &id)
{
    const QList<OpenSWMM::Render::ISublayer *> rows = layer.sublayers();
    for (int i = 0; i < rows.size(); ++i)
        if (rows[i] && rows[i]->id() == id)
            return i;
    return -1;
}

/*!
 * \brief Phase D (D2): a results layer over the small mesh with the displays drawn per pixel
 *        that \p which names: "smooth depth" (the continuous smooth depth fill, its ramp
 *        starting over the shallow corners, a below color under it), "depth bands and lines"
 *        (the smooth band row and the isolines over the flat depth fill the cells keep) or
 *        "scalar displays" (a velocity row's smooth fill, filled contours and contour lines).
 */
void showFields(SWMM2DResultsLayer &layer, const QString &which)
{
    using namespace OpenSWMM::Render;
    auto source = squaresPlusQuad();
    if (which == QLatin1String("scalar displays")) {
        source->setVelocity({{0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f}},
                            {std::vector<float>(9, 0.0f)});
        showDepthFill(layer, std::move(source), {std::vector<float>(9, 1.0f)});
        layer.cellDepthFillSublayer()->setVisible(false);
        ResultScalarSublayer *row =
            layer.addResultSublayer(QStringLiteral("surface:Mesh2_face_vx"));
        row->setVisible(true);
        row->setOpacity(0.8);
        ResultScalarStyle *style = row->fillStyle();
        style->setCellFill(true);
        style->setSmoothFill(true);
        style->setFilledContours(true);
        style->setIsolines(true);
        IsolineStyle *lines = style->contourStyle();
        lines->setLineWidthPx(1.0);
        lines->setIndexEvery(2);
        lines->setIndexWidthPx(3.0);
        lines->setColor(QColor(10, 20, 30, 200));
        return;
    }
    showDepthFill(layer, std::move(source),
                  {{0.0f, 0.3f, 0.5f, 0.7f, 0.9f, 1.1f, 1.3f, 1.5f, 1.7f}});
    if (which == QLatin1String("smooth depth")) {
        layer.cellDepthFillSublayer()->setVisible(false);
        SmoothDepthFillSublayer *row = layer.smoothDepthFillSublayer();
        row->setVisible(true);
        row->setOpacity(0.6);
        ScalarFillStyle *style = row->fillStyle();
        style->setClassified(false);
        style->setUseCustomRange(true);
        style->setRangeMin(1.0);
        style->setRangeMax(1.6);
        ClassificationScheme scheme = style->scheme();
        scheme.setBelowColor(QColor(255, 0, 0));
        style->setScheme(scheme);
        return;
    }
    ContourBandSublayer *bands = layer.contourBandSublayer();
    bands->setVisible(true);
    bands->setOpacity(0.6);
    IsolineSublayer *lines = layer.isolineSublayer();
    lines->setVisible(true);
    lines->setOpacity(0.5);
    IsolineStyle *style = lines->isolineStyle();
    style->setLineWidthPx(1.0);
    style->setIndexEvery(2);
    style->setIndexWidthPx(3.0);
    style->setColor(QColor(10, 20, 30, 200));
}

/*!
 * \brief Phase D (D2): each display triangle's corners on the screen (logical px), in corner
 *        order, from \p mesh's cell vertices.
 */
std::vector<std::array<QPointF, 3>> screenCorners(const MeshSnapshot &mesh,
                                                  const SceneCameraModel &camera)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    std::vector<std::array<QPointF, 3>> out(
        mesh.triangles, {QPointF(nan, nan), QPointF(nan, nan), QPointF(nan, nan)});
    for (const MeshChunk &chunk : mesh.chunks)
        for (const MeshVertex &vertex : chunk.vertices) {
            if (vertex.triangle >= mesh.triangles)
                continue;
            const Vec3d world(chunk.anchor.x + vertex.position[0],
                              chunk.anchor.y + vertex.position[1],
                              chunk.anchor.z + vertex.position[2]);
            if (const std::optional<QPointF> at = camera.pixelAt(world))
                out[vertex.triangle][meshCornerOf(vertex.packed)] = *at;
        }
    return out;
}

/*! \brief How far (px) \p p lies inside triangle \p c: to its nearest edge, negative outside. */
double insideBy(const std::array<QPointF, 3> &c, const QPointF &p)
{
    const double area = (c[1].x() - c[0].x()) * (c[2].y() - c[0].y()) -
                        (c[2].x() - c[0].x()) * (c[1].y() - c[0].y());
    if (!(std::abs(area) > 0.0))
        return -1.0;
    double nearest = std::numeric_limits<double>::infinity();
    for (std::size_t k = 0; k < 3; ++k) {
        const QPointF &a = c[k];
        const QPointF &b = c[(k + 1) % 3];
        const double cross = (b.x() - a.x()) * (p.y() - a.y()) - (b.y() - a.y()) * (p.x() - a.x());
        nearest = std::min(nearest, (area > 0.0 ? cross : -cross) /
                                        std::hypot(b.x() - a.x(), b.y() - a.y()));
    }
    return nearest;
}

/*!
 * \brief Whether \p field (Bands) has a level within a ten-thousandth of its levels' span of its
 *        value at \p at in triangle \p t: a pixel the GPU's float and the CPU's double may put
 *        in either band.
 */
bool onABandEdge(const MeshFieldLayer &field, std::size_t t, const std::array<QPointF, 3> &c,
                 const QPointF &at)
{
    if (field.kind != MeshFieldLayer::Kind::Bands || field.levels.empty() ||
        t >= field.values.size())
        return false;
    const double det = (c[0].x() - c[2].x()) * (c[1].y() - c[2].y()) -
                       (c[1].x() - c[2].x()) * (c[0].y() - c[2].y());
    if (!(std::abs(det) > 0.0))
        return false;
    const double w0 = ((c[1].y() - c[2].y()) * (at.x() - c[2].x()) +
                       (c[2].x() - c[1].x()) * (at.y() - c[2].y())) /
                      det;
    const double w1 = ((c[2].y() - c[0].y()) * (at.x() - c[2].x()) +
                       (c[0].x() - c[2].x()) * (at.y() - c[2].y())) /
                      det;
    const std::array<float, 3> &v = field.values[t];
    const double value = w0 * v[0] + w1 * v[1] + (1.0 - w0 - w1) * v[2];
    const double tolerance = 1e-4 * std::max(field.levels.back() - field.levels.front(), 1e-9);
    return std::any_of(field.levels.begin(), field.levels.end(),
                       [&](double level) { return std::abs(value - level) <= tolerance; });
}

/*! \brief Premultiplied \p top over \p under, channel by channel, as the target blends. */
QRgb blendOver(QRgb top, QRgb under)
{
    const double keep = 1.0 - qAlpha(top) / 255.0;
    const auto mix = [keep](int t, int u) {
        return std::clamp(int(std::lround(t + u * keep)), 0, 255);
    };
    return qRgba(mix(qRed(top), qRed(under)), mix(qGreen(top), qGreen(under)),
                 mix(qBlue(top), qBlue(under)), mix(qAlpha(top), qAlpha(under)));
}

/*! \brief The largest channel difference of \p a and \p b, alpha included. */
int channelDistance(QRgb a, QRgb b)
{
    return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                     std::abs(qBlue(a) - qBlue(b)), std::abs(qAlpha(a) - qAlpha(b))});
}

/*! \brief Premultiplied \p c with its color times \p lit (the sun on it), its alpha kept. */
QRgb litBy(QRgb c, double lit)
{
    const auto scale = [lit](int v) { return std::clamp(int(std::lround(v * lit)), 0, 255); };
    return qRgba(scale(qRed(c)), scale(qGreen(c)), scale(qBlue(c)), qAlpha(c));
}

} // namespace

class TestSceneMesh : public QObject
{
    Q_OBJECT

private slots:
    void snapshotPlacesEveryVertex();
    void quadDiagonalIsFlagged();
    void chunksStayUnder65536();
    void boundaryLoopsClose();
    void revisionsFollowTheBuilds();
    // P5.2
    void cellsTakeTheirClassColors();
    void edgesSkipTheDiagonal();
    void aStepChangesColorsOnly();
    // Owner 2026-12-10: a selection change uploads the flags alone (GlobeView keeps the rest)
    void aSelectionChangeUploadsTheFlagsOnly();
    void aSelectionChangeUploadsItsRowsOnly();
    void theDecalReadsCornersPastTheFirstRow();
    void aMeshPastTheTextureLimitIsNotDrawn();
    void selectedVerticesAndEdgesShowIn3D();
    void selectedCellsAreOutlined();
    void theSunShadesTheSlope();
    void brightnessScalesTheSunlitCells();
    // P5.3; owner 2026-12-10: no terrain mask at the bed
    void atTheBedTheTerrainShowsTheDifference();
    void theSkirtClosesTheEdge();
    // Owner 2026-12-10: the mesh on the ground is drawn as geometry, without a skirt
    void noSkirtOnTheGround();
    // Scalability S2 (B3, 2026-12-11): a Locator geometry on the ground carries no triangles
    void onGroundLocatorSnapshotHasNoGeometry();
    void highlightedVerticesArePlacedWithoutTheGeometry();
    // P5.5
    void meshFillFollowsItsStyle();
    void dryCellsShowTheMeshFill();
    // Owner 2026-12-08: the mesh representation turns off
    void edgesDrawOverCellsWithoutColor();
    // P5.8a: mesh vertices
    void verticesSitAtTheBed();
    void verticesFollowTheirRows();
    void verticesWaitForTheZoom();
    // C6a (2026-12-09): the mesh layer's vertex row by attribute
    void verticesTakeTheirRowsAttributes();
    // C6b (2026-12-09): per-edge widths and colors in the cell pass
    void edgesIndexTheWireframe();
    void steepEdgesDrawWide();
    void edgesTakeTheirRowsAttributes();
    void aVertexMarkerIsDrawn();
    // P5.8b
    void arrowsMatch2D();
    void arrowsLieOnTheWater();
    void arrowsFollowTheirRow();
    void arrowsPointWithTheFlow();
    void anArrowIsDrawn();
    // C6d (2026-12-09): the Flow Velocity row's glyphs (2D's legacy arrows)
    void flowVelocityGlyphsMatch2D();
    void flowVelocityGlyphsFollowTheirStyle();
    // Owner 2026-12-08: the mesh on the terrain (option 1)
    void theCellsSitOnTheTerrainAndTheWaterAtItsLevel();
    void theWaterFromTheTopologyIsTheLayers();
    void aLargeWaterPlacedInPartsIsTheSerialOne();
    void thePickMeetsTheDrapedMesh();
    void theDrapedCellsCoverTheirTerrain();
    void arrowsStayOverTheCells();
    // P5.8c
    void streaksFollowTheParticles();
    void streaksKeepTheirWindow();
    void streaksFadeAsTheirParticles();
    void streaksLieOnTheWaterOrTheTerrain();
    void streaksSitOnTheDrapedTerrain();
    void streaksRideTheWaterOverTheTerrain();
    void onGroundCellsFollowTheTerrainBetweenTheirCorners();
    void aStreakIsDrawn();
    // Mesh drape (owner 2026-12-09)
    void meshTopologyIsTheWireframe();
    // Scalability S5a (2026-12-12): one edge index, built with the topology
    void theTopologyFindsEveryEdgeByItsEnds();
    // 3D 10M open (2026-12-22): the edge walk the 2D wireframe shares
    void theEdgeWalkKeepsTheFirstWriterOfEachEdge();
    // Scalability S5b (2026-12-12): the bare geometry built on a worker
    void aWorkerBuildsTheSameBareGeometry();
    void vertexMarksCarryTheRowsLook();
    void coupledVerticesTakeTheCoupledStyle();
    void lidsAndGroundwaterMarkersStandAtEveryZoom();
    void theRingAndTheCoupledCellsAreFlagged();
    void theRingAndTheCoupledCellsAreDrawn();
    void theMeshTakesItsPlacement();
    void arrowsRideTheWaterInEveryPlacement();
    // Phase D (owner 2026-12-09, "Paint into drape"): the displays drawn per pixel.
    void fieldShadingFollowsThe2DRules();
    void depthFieldsFollowTheirRows();
    void fieldsTakeTheirPlaceInThePaintOrder();
    void scalarRowFieldsFollowTheirDisplays();
    // Phase D, D2: the fields at the bed (MeshPass).
    void verticesCarryTheirTriangle();
    void aFieldPixelIsShadeMeshField_data();
    void aFieldPixelIsShadeMeshField();
    void edgesStayOverTheFields();
    void fieldsOfAnotherMeshDrawNone();
    void fieldsTakeTheSunAsTheCells_data();
    void fieldsTakeTheSunAsTheCells();
    // Owner 2026-12-10 (M5): the mesh on the ground as a per-pixel decal.
    void onGroundCellsDrawSharpAtEveryZoom();
    void fieldsFollowTheTerrainOnTheGround();
    void aTranslucentCellIsNeverDoubled();
    void imageryDrapesOnTheMeshBed();
    // Owner 2026-12-10: with the mesh bed the Ground, the skirt is ground, treated as the terrain
    void theSkirtIsGroundUnderTheMeshBed();
    // Owner 2026-12-11 (I3, "the aerial image should be draped on the mesh")
    void aColorlessCellIsGroundToo();
    void theBedWearsTheBedsImagery();
    void imageryOnTheBedReplacesTheFlatFill();
    // Owner 2026-12-12 (the layer tree's order counts): imagery above the mesh paints over it
    void imageryAboveTheMeshPaintsOverIt();
    // Owner 2026-12-15 (one drape on the mesh bed): the decal covers the Bellinge bed
    void theDecalCoversTheBellingeBed();
    void theDecalLeavesTheBarePlaneAlone();
};

void TestSceneMesh::snapshotPlacesEveryVertex()
{
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    QVERIFY(frame.isGlobe());
    SWMM2DResultsLayer layer;
    layer.setSource(squaresPlusQuad());
    QCOMPARE(layer.cellCount(), 9);
    QCOMPARE(layer.triVertexIndices().size(), std::size_t(10));
    QCOMPARE(layer.m_sceneVerts.size(), 11);

    const auto snapshot = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(snapshot);
    QCOMPARE(snapshot->cellCount, 9);
    QCOMPARE(snapshot->chunks.size(), std::size_t(1));
    QCOMPARE(snapshot->vertexCount(), std::size_t(30));
    const MeshChunk &chunk = snapshot->chunks.front();
    QCOMPARE(chunk.vertices.size(), std::size_t(30));

    // Three vertices per triangle, corners 0, 1, 2 in order; every one on a vertex of its cell.
    std::map<int, int> verticesPerCell;
    for (std::size_t i = 0; i < chunk.vertices.size(); ++i) {
        const MeshVertex &vertex = chunk.vertices[i];
        QCOMPARE(meshCornerOf(vertex.packed), quint32(i % 3));
        const int cell = int(meshCellOf(vertex.packed));
        QVERIFY2(cell >= 0 && cell < 9, qPrintable(QStringLiteral("cell %1").arg(cell)));
        ++verticesPerCell[cell];
        const auto [nearest, error] = nearestVertex(layer, frame, nullptr, chunk, vertex);
        QVERIFY2(
            error <= kFloatBudget,
            qPrintable(
                QStringLiteral("vertex %1: %2 m off vertex %3").arg(i).arg(error).arg(nearest)));
        const auto &corners = layer.cellVertexIndices()[std::size_t(cell)];
        QVERIFY2(std::find(corners.begin(), corners.end(), nearest) != corners.end(),
                 qPrintable(QStringLiteral("vertex %1 sits on vertex %2, not one of cell %3's")
                                .arg(i)
                                .arg(nearest)
                                .arg(cell)));
    }
    for (int cell = 0; cell < 8; ++cell)
        QCOMPARE(verticesPerCell[cell], 3);
    QCOMPARE(verticesPerCell[8], 6);

    // The bed is not flat: the northeast vertex of the quad stands 4.5 m over the southwest corner.
    const Vec3d southwest =
        chunk.anchor + Vec3d(chunk.vertices[0].position[0], chunk.vertices[0].position[1],
                             chunk.vertices[0].position[2]);
    const GeoPoint sw = GeoFrame::geodeticFromEcef(southwest);
    QVERIFY2(std::abs(sw.height - kBaseHeight) < 0.01,
             qPrintable(QStringLiteral("southwest height %1").arg(sw.height)));

    // Exaggeration about the base height, as the terrain and the network are drawn.
    HeightField relief;
    relief.setRelief(3.0, kBaseHeight);
    const auto exaggerated = buildMeshSnapshot(layer, frame, &relief);
    QVERIFY(exaggerated);
    QCOMPARE(exaggerated->vertexCount(), std::size_t(30));
    const MeshChunk &tall = exaggerated->chunks.front();
    double highest = -INFINITY;
    for (std::size_t i = 0; i < tall.vertices.size(); ++i) {
        const auto [nearest, error] = nearestVertex(layer, frame, &relief, tall, tall.vertices[i]);
        QVERIFY2(error <= kFloatBudget,
                 qPrintable(QStringLiteral("exaggerated vertex %1: %2 m off").arg(i).arg(error)));
        const Vec3d world =
            tall.anchor + Vec3d(tall.vertices[i].position[0], tall.vertices[i].position[1],
                                tall.vertices[i].position[2]);
        highest = std::max(highest, GeoFrame::geodeticFromEcef(world).height);
    }
    // Vertex 10 at (30, 10): bed 20 + 3 + 0.5 = 23.5, exaggerated 20 + 3.5 * 3 = 30.5.
    QVERIFY2(std::abs(highest - 30.5) < 0.01,
             qPrintable(QStringLiteral("highest %1").arg(highest)));
}

void TestSceneMesh::quadDiagonalIsFlagged()
{
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    layer.setSource(squaresPlusQuad());
    const auto snapshot = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(snapshot);
    QCOMPARE(snapshot->chunks.size(), std::size_t(1));
    const MeshChunk &chunk = snapshot->chunks.front();

    // The diagonal: the edge the quad's two display triangles share.
    const auto &range = layer.cellTriRange();
    QCOMPARE(range[9] - range[8], 2);
    const auto &fan = layer.triVertexIndices();
    std::set<int> first(fan[std::size_t(range[8])].begin(), fan[std::size_t(range[8])].end());
    std::vector<int> shared;
    for (int v : fan[std::size_t(range[8]) + 1])
        if (first.count(v))
            shared.push_back(v);
    QCOMPARE(shared.size(), std::size_t(2));
    const Edge diagonal = edgeOf(shared[0], shared[1]);

    int flaggedTriangles = 0;
    for (std::size_t t = 0; t < chunk.vertices.size() / 3; ++t) {
        std::array<int, 3> ids{};
        std::array<quint32, 3> masks{};
        for (int k = 0; k < 3; ++k) {
            const MeshVertex &vertex = chunk.vertices[t * 3 + std::size_t(k)];
            ids[std::size_t(k)] = nearestVertex(layer, frame, nullptr, chunk, vertex).first;
            masks[std::size_t(k)] = meshDiagonalMaskOf(vertex.packed);
        }
        QVERIFY2(masks[0] == masks[1] && masks[1] == masks[2],
                 qPrintable(QStringLiteral("triangle %1 masks differ").arg(t)));
        const int cell = int(meshCellOf(chunk.vertices[t * 3].packed));
        if (cell != 8) {
            QCOMPARE(masks[0], 0u);
            continue;
        }
        ++flaggedTriangles;
        for (int k = 0; k < 3; ++k) {
            const Edge opposite =
                edgeOf(ids[std::size_t((k + 1) % 3)], ids[std::size_t((k + 2) % 3)]);
            const bool flagged = (masks[0] >> k) & 1u;
            QVERIFY2(flagged == (opposite == diagonal),
                     qPrintable(QStringLiteral("triangle %1 corner %2: flag %3, diagonal %4")
                                    .arg(t)
                                    .arg(k)
                                    .arg(flagged)
                                    .arg(opposite == diagonal)));
        }
    }
    QCOMPARE(flaggedTriangles, 2);
}

void TestSceneMesh::chunksStayUnder65536()
{
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    layer.setSource(grid(123)); // 30,258 cells, 90,774 fan vertices.
    QCOMPARE(layer.cellCount(), 30258);
    const auto snapshot = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(snapshot);
    QCOMPARE(snapshot->cellCount, 30258);
    QCOMPARE(snapshot->vertexCount(), std::size_t(90774));
    QVERIFY2(snapshot->chunks.size() >= 2,
             qPrintable(QStringLiteral("%1 chunk(s)").arg(snapshot->chunks.size())));
    std::vector<int> trianglesOfCell(30258, 0);
    for (const MeshChunk &chunk : snapshot->chunks) {
        QVERIFY2(chunk.vertices.size() <= kMaxMeshChunkVertices,
                 qPrintable(QStringLiteral("%1 vertices").arg(chunk.vertices.size())));
        QCOMPARE(chunk.vertices.size() % 3, std::size_t(0));
        for (std::size_t t = 0; t < chunk.vertices.size(); t += 3)
            ++trianglesOfCell[meshCellOf(chunk.vertices[t].packed)];
    }
    for (int cell = 0; cell < 30258; ++cell)
        QCOMPARE(trianglesOfCell[std::size_t(cell)], 1);
}

void TestSceneMesh::boundaryLoopsClose()
{
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    {
        SWMM2DResultsLayer layer;
        layer.setSource(squaresPlusQuad());
        const auto snapshot = buildMeshSnapshot(layer, frame, nullptr);
        QVERIFY(snapshot);
        QCOMPARE(snapshot->boundaryLoops.size(), std::size_t(1));
        const std::vector<Vec3d> &loop = snapshot->boundaryLoops.front();
        QCOMPARE(loop.size(), std::size_t(10));
        const std::set<Edge> boundary = boundaryEdges(layer);
        QCOMPARE(boundary.size(), std::size_t(10));
        // Each point is a mesh vertex, consecutive points (the last and the first too) span a
        // boundary edge, and every boundary edge is walked once.
        const std::vector<double> &bed = layer.vertexBedElevations();
        std::set<Edge> walked;
        std::vector<int> ids;
        for (const Vec3d &point : loop) {
            int best = -1;
            double bestError = INFINITY;
            for (int v = 0; v < layer.m_sceneVerts.size(); ++v) {
                const Vec3d d = placed(layer, frame, v, bed[std::size_t(v)]) - point;
                const double error = std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)});
                if (error < bestError) {
                    bestError = error;
                    best = v;
                }
            }
            QVERIFY2(bestError <= kFloatBudget,
                     qPrintable(QStringLiteral("loop point %1 m off a vertex").arg(bestError)));
            ids.push_back(best);
        }
        for (std::size_t i = 0; i < ids.size(); ++i) {
            const Edge edge = edgeOf(ids[i], ids[(i + 1) % ids.size()]);
            QVERIFY2(boundary.count(edge), qPrintable(QStringLiteral("%1-%2 is not a boundary edge")
                                                          .arg(edge.first)
                                                          .arg(edge.second)));
            walked.insert(edge);
        }
        QCOMPARE(walked.size(), boundary.size());
    }
    {
        SWMM2DResultsLayer layer;
        layer.setSource(grid(123));
        const auto snapshot = buildMeshSnapshot(layer, frame, nullptr);
        QVERIFY(snapshot);
        QCOMPARE(snapshot->boundaryLoops.size(), std::size_t(1));
        QCOMPARE(snapshot->boundaryLoops.front().size(), std::size_t(4 * 123));
    }
}

void TestSceneMesh::revisionsFollowTheBuilds()
{
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    layer.setSource(squaresPlusQuad());
    const auto first = buildMeshSnapshot(layer, frame, nullptr);
    const auto second = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(first && second);
    QVERIFY(first->revision != second->revision);
    QCOMPARE(first->geomRevision, layer.geomRevision());
    QCOMPARE(second->geomRevision, layer.geomRevision());

    // No geometry: no snapshot.
    SWMM2DResultsLayer empty;
    QVERIFY(!buildMeshSnapshot(empty, frame, nullptr));
}

void TestSceneMesh::cellsTakeTheirClassColors()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    // Cells 0..7 wet, one class deeper each pair; the quad dry.
    std::vector<float> depths(9, 0.0f);
    for (int c = 0; c < 8; ++c)
        depths[std::size_t(c)] = 0.25f * float(c + 1);
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {depths});

    const auto colors = buildMeshColors(layer);
    QVERIFY(colors);
    QCOMPARE(colors->cellCount, 9);
    QCOMPARE(colors->time, 0);
    for (int c = 0; c < 8; ++c) {
        const QColor expected = expectedDepthColor(layer, depths[std::size_t(c)]);
        QVERIFY2(expected.alpha() > 0, "the class color is transparent");
        // RGBA8 texels: compare at 8 bits, not QColor's 16-bit internals.
        QVERIFY2(unpack(colors->colors[std::size_t(c)]).rgba() == expected.rgba(),
                 qPrintable(QStringLiteral("cell %1: %2, expected %3")
                                .arg(c)
                                .arg(unpack(colors->colors[std::size_t(c)]).name(QColor::HexArgb))
                                .arg(expected.name(QColor::HexArgb))));
    }
    QCOMPARE(colors->colors[8] >> 24, 0u); // dry: nothing drawn
    // Cells of different classes differ.
    QVERIFY(colorDistance(unpack(colors->colors[0]), unpack(colors->colors[7])) > 20);

    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer plain;
    const QImage without = offscreen.draw(plain, input);
    QVERIFY(!without.isNull());
    plain.release();

    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    const auto mesh = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(mesh);
    pass->setMesh(mesh);
    pass->setColors(colors);
    pass->setEdgeStyle(0.0, Qt::transparent);
    const QImage with = offscreen.draw(renderer, input);
    QVERIFY(!with.isNull());
    without.save(outputDir() + QStringLiteral("/colors-without.png"));
    with.save(outputDir() + QStringLiteral("/colors-with.png"));
    QCOMPARE(pass->stats().triangles, 10);
    QCOMPARE(pass->stats().chunks, 2); // the cells' and the skirt's (P5.3)

    // The mesh spans a good part of the view.
    const QPoint southwest = pixelOf(camera, edgeMidpoint(layer, frame, 0, 0));
    const QPoint northeast = pixelOf(camera, edgeMidpoint(layer, frame, 10, 10));
    QVERIFY2(
        (northeast - southwest).manhattanLength() > 150,
        qPrintable(
            QStringLiteral("mesh spans %1 px").arg((northeast - southwest).manhattanLength())));
    for (int c = 0; c < 9; ++c) {
        const QPoint pixel = pixelOf(camera, cellCenter(layer, frame, c));
        QVERIFY(with.rect().contains(pixel));
        const QColor background = without.pixelColor(pixel);
        const QColor shown = with.pixelColor(pixel);
        const QColor expected =
            c < 8 ? over(expectedDepthColor(layer, depths[std::size_t(c)]), background)
                  : background;
        QVERIFY2(colorDistance(shown, expected) <= 8,
                 qPrintable(QStringLiteral("cell %1 at %2,%3: %4, expected %5")
                                .arg(c)
                                .arg(pixel.x())
                                .arg(pixel.y())
                                .arg(shown.name())
                                .arg(expected.name())));
        if (c < 8)
            QVERIFY2(colorDistance(shown, background) > 20, "the cell matches the ground");
    }
    renderer.release();
}

void TestSceneMesh::edgesSkipTheDiagonal()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)}); // all one class
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(buildMeshSnapshot(layer, frame, nullptr));
    pass->setColors(buildMeshColors(layer));
    pass->setEdgeStyle(3.0, QColor(0, 0, 0, 220));
    const QImage image = offscreen.draw(renderer, input);
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/edges.png"));

    const QColor cell = image.pixelColor(pixelOf(camera, cellCenter(layer, frame, 0)));
    // The edge vertex 1 to vertex 4 lies between cells 0 and 3: dark.
    const QColor edge = image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 1, 4)));
    QVERIFY2(edge.lightness() + 40 < cell.lightness(),
             qPrintable(QStringLiteral("edge %1, cell %2").arg(edge.name(), cell.name())));
    // The quad's outer edge (vertices 9 to 10): dark; its diagonal: the cell's color.
    const QColor outer = image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 9, 10)));
    QVERIFY2(outer.lightness() + 40 < cell.lightness(),
             qPrintable(QStringLiteral("outer edge %1, cell %2").arg(outer.name(), cell.name())));
    const auto &range = layer.cellTriRange();
    const auto &fan = layer.triVertexIndices();
    std::vector<int> shared;
    for (int v : fan[std::size_t(range[8]) + 1])
        if (std::find(fan[std::size_t(range[8])].begin(), fan[std::size_t(range[8])].end(), v) !=
            fan[std::size_t(range[8])].end())
            shared.push_back(v);
    QCOMPARE(shared.size(), std::size_t(2));
    const QColor diagonal =
        image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, shared[0], shared[1])));
    const QColor quad = image.pixelColor(pixelOf(camera, cellCenter(layer, frame, 8)));
    QVERIFY2(colorDistance(diagonal, quad) <= 8,
             qPrintable(QStringLiteral("diagonal %1, quad %2").arg(diagonal.name(), quad.name())));
    QVERIFY2(colorDistance(quad, cell) <= 8, "the quad and cell 0 are one class");
    renderer.release();
}

void TestSceneMesh::aStepChangesColorsOnly()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(),
                  {std::vector<float>(9, 0.5f), std::vector<float>(9, 1.75f)});
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    const auto mesh = buildMeshSnapshot(layer, frame, nullptr);
    const auto first = buildMeshColors(layer);
    pass->setMesh(mesh);
    pass->setColors(first);
    pass->setEdgeStyle(0.0, Qt::transparent);
    const QImage before = offscreen.draw(renderer, input);
    QVERIFY(!before.isNull());
    // Nothing changed: nothing uploaded.
    offscreen.drawOnce(renderer, input);
    QVERIFY(!pass->stats().uploadedGeometry);
    QVERIFY(!pass->stats().uploadedColors);

    layer.setCurrentTimeIndex(1);
    const auto second = buildMeshColors(layer);
    QVERIFY(second);
    QCOMPARE(second->time, 1);
    QVERIFY(second->revision != first->revision);
    QVERIFY(unpack(second->colors[0]) != unpack(first->colors[0]));
    pass->setColors(second);
    const QImage after = offscreen.drawOnce(renderer, input);
    QVERIFY(!after.isNull());
    QVERIFY(pass->stats().uploadedColors);
    QVERIFY(!pass->stats().uploadedGeometry);
    before.save(outputDir() + QStringLiteral("/step-before.png"));
    after.save(outputDir() + QStringLiteral("/step-after.png"));
    const QPoint pixel = pixelOf(camera, cellCenter(layer, frame, 4));
    QVERIFY2(colorDistance(before.pixelColor(pixel), after.pixelColor(pixel)) > 20,
             qPrintable(QStringLiteral("before %1, after %2")
                            .arg(before.pixelColor(pixel).name(), after.pixelColor(pixel).name())));
    QVERIFY2(colorDistance(after.pixelColor(pixel), unpack(second->colors[4])) <= 8,
             qPrintable(after.pixelColor(pixel).name()));
    renderer.release();
}

void TestSceneMesh::theDecalReadsCornersPastTheFirstRow()
{
    // Scalability S1 (2026-12-10): the decal's corners are three texels per display triangle in a
    // texture MeshPass and the shaders index alike: the same cells numbered from triangle 3,000
    // on (texel 9,000: the third row at 4,096 a row) draw the same picture.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    constexpr float kTerrain = 30.0f;
    constexpr quint32 kShift = 3000;
    PlateauHeights plateau(kTerrain);
    HeightField relief;
    relief.setProvider(&plateau);
    relief.setMeshPlacement(MeshPlacement::Draped); // a terrain's default placement
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    const auto colors = buildMeshColors(layer);
    const auto mesh = buildMeshSnapshot(layer, frame, &relief);
    QVERIFY(mesh && colors);
    QVERIFY(mesh->onGround && mesh->triangles > 0);
    Vec3d center;
    QVERIFY(frame.canvasToWorld(kX0 + 15.0, kY0 + 10.0, kTerrain, center));
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(SceneCameraModel::Mode::Plan);
    camera.lookAt(center, 45.0, 0.0, 0.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    const auto drawn = [&](const std::shared_ptr<const MeshSnapshot> &cells,
                           const std::shared_ptr<const MeshColorsSnapshot> &cellColors,
                           const std::shared_ptr<const MeshFieldsSnapshot> &fields, bool *decal) {
        GlobeRenderer renderer;
        renderer.setHeightProvider(&plateau);
        auto ownedPass = std::make_unique<MeshPass>();
        MeshPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setMesh(cells);
        pass->setColors(cellColors);
        pass->setFields(fields);
        pass->setEdgeStyle(1.0, QColor(0, 0, 0));
        const QImage image = offscreen.draw(renderer, input);
        *decal = pass->stats().decal && (!fields || pass->stats().fieldLayers > 0);
        renderer.release();
        return image;
    };
    const auto shiftedMesh = [&](const MeshSnapshot &from) {
        auto out = std::make_shared<MeshSnapshot>(from);
        for (MeshChunk &chunk : out->chunks)
            for (MeshVertex &vertex : chunk.vertices)
                if (vertex.triangle != kNoMeshTriangle)
                    vertex.triangle += kShift;
        out->triangles += kShift;
        ++out->revision;
        return out;
    };
    bool decal = false;
    const QImage first = drawn(mesh, colors, nullptr, &decal);
    QVERIFY(!first.isNull() && decal);
    const QImage later = drawn(shiftedMesh(*mesh), colors, nullptr, &decal);
    QVERIFY(!later.isNull() && decal);
    later.save(outputDir() + QStringLiteral("/decal-corners-past-the-first-row.png"));
    int cellPixels = 0;
    GlobeRenderer plain; // the terrain alone: the cells must show against it
    plain.setHeightProvider(&plateau);
    const QImage terrain = offscreen.draw(plain, input);
    plain.release();
    for (int y = 0; y < first.height(); ++y)
        for (int x = 0; x < first.width(); ++x)
            if (first.pixel(x, y) != terrain.pixel(x, y))
                ++cellPixels;
    QVERIFY2(cellPixels > 2000, qPrintable(QStringLiteral("%1 pixels of cells").arg(cellPixels)));
    QCOMPARE(later, first);
    // The displays drawn per pixel over the cells (Phase D) read the same corners, and their
    // corner colors from a texture as wide: their triangles renumbered alike draw the same.
    SWMM2DResultsLayer fieldLayer;
    showFields(fieldLayer, QStringLiteral("smooth depth"));
    fieldLayer.smoothDepthFillSublayer()->setOpacity(1.0);
    const auto under = buildMeshColors(fieldLayer, nullptr, nullptr, true);
    const auto fields = buildMeshFields(fieldLayer);
    const auto fieldMesh = buildMeshSnapshot(fieldLayer, frame, &relief);
    QVERIFY(under && fields && fieldMesh && fieldMesh->onGround);
    auto shiftedFields = std::make_shared<MeshFieldsSnapshot>(*fields);
    bool cornerColors = false;
    for (MeshFieldLayer &fieldLayerRow : shiftedFields->layers) {
        if (!fieldLayerRow.values.empty())
            fieldLayerRow.values.insert(fieldLayerRow.values.begin(), kShift, {});
        if (!fieldLayerRow.colors.empty())
            fieldLayerRow.colors.insert(fieldLayerRow.colors.begin(), kShift, {});
        cornerColors = cornerColors || fieldLayerRow.kind == MeshFieldLayer::Kind::Colors;
    }
    QVERIFY2(cornerColors, "no layer of corner colors among the fields");
    shiftedFields->triangles += kShift;
    ++shiftedFields->revision;
    const QImage firstFields = drawn(fieldMesh, under, fields, &decal);
    QVERIFY(!firstFields.isNull() && decal);
    const QImage laterFields = drawn(shiftedMesh(*fieldMesh), under, shiftedFields, &decal);
    QVERIFY(!laterFields.isNull() && decal);
    laterFields.save(outputDir() + QStringLiteral("/decal-fields-past-the-first-row.png"));
    int fieldPixels = 0;
    for (int y = 0; y < firstFields.height(); ++y)
        for (int x = 0; x < firstFields.width(); ++x)
            if (firstFields.pixel(x, y) != terrain.pixel(x, y))
                ++fieldPixels;
    QVERIFY2(fieldPixels > 2000,
             qPrintable(QStringLiteral("%1 pixels of fields").arg(fieldPixels)));
    QCOMPARE(laterFields, firstFields);
}

void TestSceneMesh::aMeshPastTheTextureLimitIsNotDrawn()
{
    // Scalability S1 (2026-12-10): a mesh whose per-triangle textures would pass the device's
    // texture size is left out with a warning and stats().oversize, the frame still drawn (Metal
    // aborts the process on a texture past its limit: 10M quads on a terrain did, at 2,048 wide).
    // One real triangle of a mesh that claims 45 million on the ground.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    // Ten million quads (twenty million display triangles) fit a 16,384-row texture.
    static_assert(MeshPass::cornerTextureRows(20000000) <= 16384);
    static_assert(MeshPass::cornerTextureRows(MeshPass::kCornerTextureWidth) == 3 &&
                  MeshPass::cornerTextureRows(1) == 1);
    const int limit = device.rhi->resourceLimit(QRhi::TextureSizeMax);
    constexpr quint32 kTriangles = 45000000;
    if (MeshPass::cornerTextureRows(kTriangles) <= limit)
        QSKIP("This device's textures hold the mesh");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    auto mesh = std::make_shared<MeshSnapshot>();
    MeshChunk chunk;
    QVERIFY(frame.canvasToWorld(kX0, kY0, 0.0, chunk.anchor));
    for (quint32 corner = 0; corner < 3; ++corner) {
        MeshVertex vertex;
        vertex.position[0] = corner == 1 ? 5.0f : 0.0f;
        vertex.position[1] = corner == 2 ? 5.0f : 0.0f;
        vertex.packed = packMeshVertex(0, corner, 0);
        vertex.triangle = 0;
        chunk.vertices.push_back(vertex);
    }
    mesh->chunks.push_back(chunk);
    mesh->cellCount = 1;
    mesh->triangles = kTriangles;
    mesh->onGround = true;
    mesh->revision = 1;
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(mesh);
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("3D view: the 2D mesh")));
    QVERIFY(!offscreen.draw(renderer, input).isNull());
    QVERIFY(pass->stats().oversize);
    QCOMPARE(pass->stats().draws, 0);
    // The mesh as it is (one triangle) draws.
    auto small = std::make_shared<MeshSnapshot>(*mesh);
    small->triangles = 1;
    small->onGround = false;
    small->revision = 2;
    pass->setMesh(small);
    QVERIFY(!offscreen.draw(renderer, input).isNull());
    QVERIFY(!pass->stats().oversize);
    QVERIFY(pass->stats().draws > 0);
    renderer.release();
}

void TestSceneMesh::aSelectionChangeUploadsItsRowsOnly()
{
    // Scalability S1 (2026-12-10): of the flags texture (one byte per cell, 2,048 a row), a
    // selection change uploads only the rows whose flags changed: a click in a ten-million-cell
    // mesh writes one row, not ten megabytes. A mesh of three rows of cells: one triangle drawn,
    // a cell of the third row, so the picture tells where the row was written.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    constexpr int kRow = MeshPass::kCellTextureWidth;
    constexpr int kMeshCells = 3 * kRow;
    constexpr int kDrawn = 2 * kRow + 7;
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    auto mesh = std::make_shared<MeshSnapshot>();
    MeshChunk chunk;
    QVERIFY(frame.canvasToWorld(kX0, kY0, 0.0, chunk.anchor));
    for (quint32 corner = 0; corner < 3; ++corner) {
        MeshVertex vertex;
        vertex.position[0] = corner == 1 ? 5.0f : 0.0f;
        vertex.position[1] = corner == 2 ? 5.0f : 0.0f;
        vertex.packed = packMeshVertex(quint32(kDrawn), corner, 0);
        vertex.triangle = 0;
        chunk.vertices.push_back(vertex);
    }
    mesh->chunks.push_back(chunk);
    mesh->cellCount = kMeshCells;
    mesh->triangles = 1;
    mesh->revision = 1;
    const auto selectionOf = [&](std::initializer_list<int> cells, quint64 revision) {
        auto out = std::make_shared<MeshSelectionSnapshot>();
        out->flags.assign(std::size_t(kMeshCells), 0);
        for (int cell : cells)
            out->flags[std::size_t(cell)] = 1;
        out->cellCount = kMeshCells;
        out->selectedCount = int(cells.size());
        out->revision = revision;
        return out;
    };
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(mesh);
    pass->setEdgeStyle(0.0, Qt::transparent);
    auto colors = std::make_shared<MeshColorsSnapshot>(); // on the GPU once: only the flags count
    colors->colors.assign(std::size_t(kMeshCells), 0xff3366ffu);
    colors->cellCount = kMeshCells;
    colors->revision = 1;
    pass->setColors(colors);
    pass->setSelection(selectionOf({10}, 1));
    const QImage plain = offscreen.draw(renderer, input);
    QVERIFY(!plain.isNull());
    QCOMPARE(pass->stats().selected, 1);
    // One more cell, the drawn one in the third row: that row alone, and the cell shows it.
    pass->setSelection(selectionOf({10, kDrawn}, 2));
    const QImage selected = offscreen.drawOnce(renderer, input);
    QVERIFY(!selected.isNull());
    QVERIFY(pass->stats().uploadedSelection);
    QCOMPARE(pass->stats().uploadedBytes, qint64(kRow));
    QCOMPARE(pass->stats().selected, 2);
    QVERIFY2(selected != plain, "the drawn cell does not show its selection");
    // Cleared: the first and the third row, not the one between.
    pass->setSelection(selectionOf({}, 3));
    QCOMPARE(offscreen.drawOnce(renderer, input), plain);
    QCOMPARE(pass->stats().uploadedBytes, qint64(2 * kRow));
    // Two rows next to each other: both.
    pass->setSelection(selectionOf({5, kRow + 3}, 30));
    QVERIFY(!offscreen.drawOnce(renderer, input).isNull());
    QCOMPARE(pass->stats().uploadedBytes, qint64(2 * kRow));
    pass->setSelection(selectionOf({}, 31));
    QVERIFY(!offscreen.drawOnce(renderer, input).isNull());
    QCOMPARE(pass->stats().uploadedBytes, qint64(2 * kRow));
    // The same flags again under a new revision: nothing to write.
    pass->setSelection(selectionOf({}, 4));
    QVERIFY(!offscreen.drawOnce(renderer, input).isNull());
    QCOMPARE(pass->stats().uploadedBytes, qint64(0));
    QVERIFY(!pass->stats().uploadedSelection);
    // A mesh of other cells takes new textures: their flags are written, equal or not to the
    // ones the old texture held.
    auto other = std::make_shared<MeshSnapshot>(*mesh);
    other->cellCount = kMeshCells - 1;
    other->revision = 2;
    auto none = std::make_shared<MeshSelectionSnapshot>();
    none->flags.assign(std::size_t(kMeshCells - 1), 0);
    none->cellCount = kMeshCells - 1;
    none->revision = 5;
    pass->setMesh(other);
    pass->setSelection(none);
    QVERIFY(!offscreen.drawOnce(renderer, input).isNull());
    QVERIFY(pass->stats().uploadedSelection);
    renderer.release();
}

void TestSceneMesh::aSelectionChangeUploadsTheFlagsOnly()
{
    // Owner 2026-12-10 (selection lag): the pass uploads a buffer only when its snapshot
    // changes, so a view that keeps its colors and fields over a selection change (GlobeView,
    // through sameMeshColors() and sameMeshFields(): a fresh build that draws alike is the same)
    // costs one flags upload per change.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showFields(layer, QStringLiteral("smooth depth"));
    const auto mesh = buildMeshSnapshot(layer, frame, nullptr);
    const auto colors = buildMeshColors(layer, nullptr, mesh.get(), true);
    const auto fields = buildMeshFields(layer);
    QVERIFY(mesh && colors && fields);
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(mesh);
    pass->setColors(colors);
    pass->setFields(fields);
    pass->setEdgeStyle(0.0, Qt::transparent);
    layer.highlightCells({3});
    pass->setSelection(buildMeshSelection(layer));
    QVERIFY(!offscreen.draw(renderer, input).isNull());
    QCOMPARE(pass->stats().selected, 1);
    // Another selection over the same colors and fields: the flags alone.
    layer.highlightCells({3, 4});
    pass->setSelection(buildMeshSelection(layer));
    QVERIFY(!offscreen.drawOnce(renderer, input).isNull());
    QVERIFY(pass->stats().uploadedSelection);
    QVERIFY(!pass->stats().uploadedColors);
    QVERIFY(!pass->stats().uploadedFields);
    QVERIFY(!pass->stats().uploadedGeometry);
    QCOMPARE(pass->stats().selected, 2);
    // The same snapshots handed again: nothing.
    pass->setColors(colors);
    pass->setFields(fields);
    QVERIFY(!offscreen.drawOnce(renderer, input).isNull());
    QVERIFY(!pass->stats().uploadedSelection);
    QVERIFY(!pass->stats().uploadedColors);
    QVERIFY(!pass->stats().uploadedFields);
    // Fresh builds of the same state are the same to the view; null is the same as null only.
    QVERIFY(sameMeshColors(colors.get(), buildMeshColors(layer, nullptr, mesh.get(), true).get()));
    QVERIFY(sameMeshFields(fields.get(), buildMeshFields(layer).get()));
    QVERIFY(!sameMeshColors(colors.get(), nullptr) && sameMeshColors(nullptr, nullptr));
    QVERIFY(!sameMeshFields(nullptr, fields.get()) && sameMeshFields(nullptr, nullptr));
    // The edge row off: other colors.
    layer.meshEdgeSublayer()->setVisible(!layer.meshEdgeSublayer()->isVisible());
    QVERIFY(!sameMeshColors(colors.get(), buildMeshColors(layer, nullptr, mesh.get(), true).get()));
    // The row's edge color alone (a wireframe color edit) or one edge's own width alone (the
    // slope emphasis, an attribute width) is a change too: the 2D look the colors carry.
    MeshColorsSnapshot recolored = *colors;
    recolored.edgeColor = colors->edgeColor == QColor(Qt::red) ? QColor(Qt::blue) : QColor(Qt::red);
    QVERIFY(!sameMeshColors(colors.get(), &recolored));
    MeshColorsSnapshot thin = *colors;
    thin.edgeWidths.assign(3, 1.0f);
    MeshColorsSnapshot wide = thin;
    QVERIFY(sameMeshColors(&thin, &wide));
    wide.edgeWidths[1] = 2.0f;
    QVERIFY(!sameMeshColors(&thin, &wide));
    renderer.release();
}

void TestSceneMesh::selectedCellsAreOutlined()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(buildMeshSnapshot(layer, frame, nullptr));
    const auto colors = buildMeshColors(layer);
    pass->setColors(colors);
    pass->setEdgeStyle(0.0, Qt::transparent);
    const QImage plain = offscreen.draw(renderer, input);
    QVERIFY(!plain.isNull());

    layer.highlightCells({3});
    const auto selection = buildMeshSelection(layer);
    QVERIFY(selection);
    QCOMPARE(selection->selectedCount, 1);
    QCOMPARE(selection->flags[3], quint8(1));
    pass->setSelection(selection);
    const QImage selected = offscreen.draw(renderer, input);
    QVERIFY(!selected.isNull());
    QCOMPARE(pass->stats().selected, 1);
    plain.save(outputDir() + QStringLiteral("/selection-none.png"));
    selected.save(outputDir() + QStringLiteral("/selection-cell3.png"));

    // Cell 3 {1, 5, 4}: its center wears the highlight fill, its edge to cell 0 the gold outline;
    // cell 0 is as it was.
    const QPoint center3 = pixelOf(camera, cellCenter(layer, frame, 3));
    const QColor expectedFill = over(MeshPass::kSelectionFill, plain.pixelColor(center3));
    QVERIFY2(colorDistance(selected.pixelColor(center3), expectedFill) <= 8,
             qPrintable(QStringLiteral("center %1, expected %2")
                            .arg(selected.pixelColor(center3).name(), expectedFill.name())));
    const QPoint edge = pixelOf(camera, edgeMidpoint(layer, frame, 1, 4));
    const QColor expectedEdge = over(MeshPass::kSelectionEdge, plain.pixelColor(edge));
    QVERIFY2(colorDistance(selected.pixelColor(edge), expectedEdge) <= 24,
             qPrintable(QStringLiteral("edge %1, expected %2")
                            .arg(selected.pixelColor(edge).name(), expectedEdge.name())));
    const QPoint center0 = pixelOf(camera, cellCenter(layer, frame, 0));
    QVERIFY(colorDistance(selected.pixelColor(center0), plain.pixelColor(center0)) <= 2);

    layer.clearHighlights();
    pass->setSelection(buildMeshSelection(layer));
    const QImage cleared = offscreen.draw(renderer, input);
    QVERIFY(colorDistance(cleared.pixelColor(center3), plain.pixelColor(center3)) <= 2);
    renderer.release();
}

void TestSceneMesh::theSunShadesTheSlope()
{
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    SceneCameraModel camera;
    lookDown(camera, frame);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    const QPoint pixel = pixelOf(camera, cellCenter(layer, frame, 0));
    GlobeRenderer plain;
    const QColor background = offscreen.draw(plain, inputFor(camera)).pixelColor(pixel);
    plain.release();

    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(buildMeshSnapshot(layer, frame, nullptr));
    pass->setColors(buildMeshColors(layer));
    pass->setEdgeStyle(0.0, Qt::transparent);
    const auto lightnessUnder = [&](bool hillshade, double azimuth) {
        GlobeRenderer::FrameInput input = inputFor(camera);
        input.hillshade = hillshade;
        input.shadingStrength = 1.0;
        input.sunAzimuth = azimuth;
        input.sunAltitude = 30.0;
        const QImage image = offscreen.draw(renderer, input);
        image.save(outputDir() + QStringLiteral("/sun-%1-%2.png").arg(hillshade).arg(int(azimuth)));
        return image.pixelColor(pixel);
    };
    const QColor unlit = lightnessUnder(false, 270.0);
    const QColor westSun = lightnessUnder(true, 270.0);
    const QColor eastSun = lightnessUnder(true, 90.0);
    // Shading off: the cell shows its class color (over the ground) untouched.
    const QColor flat = over(unpack(buildMeshColors(layer)->colors[0]), background);
    QVERIFY2(colorDistance(unlit, flat) <= 8,
             qPrintable(QStringLiteral("%1, expected %2").arg(unlit.name(), flat.name())));
    // The bed rises to the east, so its faces lean west: brighter under a west sun than an east.
    QVERIFY2(westSun.lightness() > eastSun.lightness() + 10,
             qPrintable(QStringLiteral("west %1, east %2").arg(westSun.name(), eastSun.name())));
    QVERIFY2(westSun.lightness() > unlit.lightness(),
             qPrintable(QStringLiteral("west %1, unlit %2").arg(westSun.name(), unlit.name())));
    renderer.release();
}

void TestSceneMesh::brightnessScalesTheSunlitCells()
{
    // R38 (owner 2026-12-08: the sun's brightness): with the hillshade on, opaque gray cells lit by
    // the sun are 1.3 times as bright at 130 %; with it off the sun lights nothing, and the
    // brightness changes nothing.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    layer.setSource(squaresPlusQuad());
    auto gray = std::make_shared<MeshColorsSnapshot>();
    gray->colors.assign(9, 0xff606060u);
    gray->cellCount = 9;
    gray->revision = 1;
    SceneCameraModel camera;
    lookDown(camera, frame);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    const QPoint pixel = pixelOf(camera, cellCenter(layer, frame, 0));
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(buildMeshSnapshot(layer, frame, nullptr));
    pass->setColors(gray);
    pass->setEdgeStyle(0.0, Qt::transparent);
    const auto colorUnder = [&](bool hillshade, double brightness) {
        GlobeRenderer::FrameInput input = inputFor(camera);
        input.hillshade = hillshade;
        input.sunAzimuth = 270.0;
        input.sunBrightness = brightness;
        const QImage image = offscreen.draw(renderer, input);
        image.save(outputDir() + QStringLiteral("/brightness-%1-%2.png")
                                     .arg(hillshade)
                                     .arg(int(std::lround(brightness * 100.0))));
        return image.pixelColor(pixel);
    };
    const QColor lit = colorUnder(true, 1.0);
    const QColor bright = colorUnder(true, 1.3);
    QVERIFY2(lit.green() > 60 && lit.green() < 180, qPrintable(lit.name()));
    for (const auto channel : {&QColor::red, &QColor::green, &QColor::blue})
        QVERIFY2(std::abs((bright.*channel)() - 1.3 * (lit.*channel)()) <= 3.0,
                 qPrintable(QStringLiteral("at 130 % %1, lit %2").arg(bright.name(), lit.name())));
    const QColor unlit = colorUnder(false, 1.0);
    const QColor unlitBright = colorUnder(false, 1.3);
    QVERIFY2(colorDistance(unlit, unpack(0xff606060u)) <= 2, qPrintable(unlit.name()));
    QVERIFY2(colorDistance(unlitBright, unlit) <= 2,
             qPrintable(QStringLiteral("hillshade off: %1 at 130 %, %2 at 100 %")
                            .arg(unlitBright.name(), unlit.name())));
    renderer.release();
}

void TestSceneMesh::atTheBedTheTerrainShowsTheDifference()
{
    // Owner 2026-12-10: at its bed elevations the mesh stands at its own bed against the terrain
    // as it is (P5.3's cut-out under the footprint and the 2026-12-09 push-back are gone), so
    // where the bed differs from the terrain the difference shows: a terrain over the whole bed
    // covers the cells; one under it leaves them in view; outside the footprint the terrain is
    // untouched either way.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    // Opaque cells: the depth class over a mesh layer's flat fill, as 2D composes them.
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    SWMM2DResultsLayer layer;
    showDepthFill(layer, std::move(source), {std::vector<float>(9, 1.0f)});
    meshLayer.meshFillSublayer()->fillStyle()->setUseElevationRamp(false);
    meshLayer.meshFillSublayer()->fillStyle()->setFillColor(QColor(150, 120, 90));
    const auto colors = buildMeshColors(layer, &meshLayer);
    QVERIFY(colors);
    const QColor cell0 = unpack(colors->colors[0]);
    QCOMPARE(cell0.alpha(), 255);
    const auto mesh = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(mesh);
    QVERIFY2(!mesh->onGround, "the mesh is on the ground");

    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    const QPoint center0 = pixelOf(camera, cellCenter(layer, frame, 0));
    // The bed runs 20 to 24 m: a plateau 30 m over it, then one 10 m under it.
    for (const double height : {kBaseHeight + 30.0, kBaseHeight - 10.0}) {
        const bool above = height > kBaseHeight;
        PlateauHeights plateau{float(height)};
        Vec3d west;
        QVERIFY(frame.canvasToWorld(kX0 - 8.0, kY0 + 10.0, height, west));
        const QPoint outside = pixelOf(camera, west);

        GlobeRenderer plain;
        plain.setHeightProvider(&plateau);
        const QImage ground = offscreen.draw(plain, input);
        QVERIFY(!ground.isNull());
        plain.release();
        const QColor terrain = ground.pixelColor(center0);
        QVERIFY2(colorDistance(terrain, cell0) > 20, "the terrain looks like cell 0");

        GlobeRenderer renderer;
        renderer.setHeightProvider(&plateau);
        auto ownedPass = std::make_unique<MeshPass>();
        MeshPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setMesh(mesh);
        pass->setColors(colors);
        pass->setEdgeStyle(0.0, Qt::transparent);
        const QImage image = offscreen.draw(renderer, input);
        QVERIFY(!image.isNull());
        image.save(
            outputDir() +
            QStringLiteral("/bed-%1-terrain.png").arg(QLatin1String(above ? "under" : "over")));
        QVERIFY2(pass->stats().triangles > 0 && !pass->stats().decal, "the cells did not draw");

        const QColor shown0 = image.pixelColor(center0);
        const QColor expected = above ? terrain : cell0;
        QVERIFY2(colorDistance(shown0, expected) <= 8,
                 qPrintable(QStringLiteral("terrain %1 the bed: cell 0 shows %2, expected %3 "
                                           "(the terrain %4, the cell %5)")
                                .arg(above ? "over" : "under", shown0.name(), expected.name(),
                                     terrain.name(), cell0.name())));
        QVERIFY2(colorDistance(image.pixelColor(outside), ground.pixelColor(outside)) <= 2,
                 qPrintable(QStringLiteral("outside the footprint %1, the terrain %2")
                                .arg(image.pixelColor(outside).name(),
                                     ground.pixelColor(outside).name())));
        renderer.release();
    }
}

void TestSceneMesh::theSkirtClosesTheEdge()
{
    // R1: the mesh stands 20 m over the ellipsoid; seen from the south at a tilt, the wall from
    // its south edge down to the ground shows the edge's cell, not what lies under the mesh
    // (owner 2026-12-10: without a terrain mask; the ground is the bare ellipsoid here).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    // Opaque cells (the depth class over a mesh layer's flat fill): the wall's color is then
    // its cell's, whatever lies behind the wall.
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    SWMM2DResultsLayer layer;
    showDepthFill(layer, std::move(source), {std::vector<float>(9, 1.0f)});
    meshLayer.meshFillSublayer()->fillStyle()->setUseElevationRamp(false);
    meshLayer.meshFillSublayer()->fillStyle()->setFillColor(QColor(150, 120, 90));
    const auto colors = buildMeshColors(layer, &meshLayer);
    QCOMPARE(unpack(colors->colors[0]).alpha(), 255);
    const auto mesh = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(mesh);
    QVERIFY2(!mesh->skirt.empty(), "no skirt");
    // Vertices 0 and 1 span the south edge of cell 0, the wall's top.
    QCOMPARE(-layer.m_sceneVerts[0].y(), kY0);
    QCOMPARE(-layer.m_sceneVerts[1].y(), kY0);

    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(SceneCameraModel::Mode::Perspective);
    Vec3d target;
    QVERIFY(frame.canvasToWorld(kX0 + 15.0, kY0 + 10.0, bedAt(kX0 + 15.0, kY0 + 10.0), target));
    camera.lookAt(target, 80.0, 0.0, 60.0);
    double eyeX = 0.0;
    double eyeY = 0.0;
    double eyeHeight = 0.0;
    QVERIFY(frame.worldToCanvas(camera.view().eye, eyeX, eyeY, eyeHeight));
    if (eyeY > kY0 + 10.0) // the heading names where the camera looks: stand to the south
        camera.lookAt(target, 80.0, 180.0, 60.0);
    QVERIFY(frame.worldToCanvas(camera.view().eye, eyeX, eyeY, eyeHeight));
    QVERIFY2(eyeY < kY0, qPrintable(QStringLiteral("eye at y %1").arg(eyeY - kY0)));

    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(mesh);
    pass->setColors(colors);
    pass->setEdgeStyle(0.0, Qt::transparent);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    const QImage image = offscreen.draw(renderer, inputFor(camera));
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/skirt.png"));
    QCOMPARE(pass->stats().skirtTriangles, 2 * 10); // 10 boundary edges, two triangles each

    // Halfway down the wall under the south edge's midpoint.
    Vec3d wall;
    QVERIFY(frame.canvasToWorld(kX0 + 5.0, kY0, 0.5 * bedAt(kX0 + 5.0, kY0), wall));
    const QPoint pixel = pixelOf(camera, wall);
    QVERIFY(image.rect().contains(pixel));
    const QColor shown = image.pixelColor(pixel);
    QVERIFY2(colorDistance(shown, unpack(colors->colors[0])) <= 8,
             qPrintable(QStringLiteral("the wall shows %1, cell 0 is %2")
                            .arg(shown.name(), unpack(colors->colors[0]).name())));
    renderer.release();
}

void TestSceneMesh::noSkirtOnTheGround()
{
    // Owner 2026-12-10 (the mesh drawn as geometry on the ground, the painted drape retired): on
    // the ground (HeightField::meshOnGround) the vertices stand on the displayed terrain, so
    // there is no gap to close: no skirt, the boundary loops kept (the terrain mask needs them).
    // At the bed (a height field's own default), the skirt closes the gap as before.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    HeightField relief; // no terrain: Draped puts the mesh on the plane
    relief.setMeshPlacement(MeshPlacement::Draped);
    QVERIFY(relief.meshOnGround());
    const auto onGround = buildMeshSnapshot(layer, frame, &relief);
    QVERIFY(onGround);
    QVERIFY(onGround->onGround);
    QVERIFY2(onGround->skirt.empty(), "a skirt on the ground");
    QCOMPARE(onGround->boundaryLoops.size(), std::size_t(1));
    QCOMPARE(onGround->boundaryLoopsCanvas.size(), std::size_t(1));
    QCOMPARE(onGround->vertexCount(), std::size_t(30));

    relief.setMeshPlacement(MeshPlacement::AtBed);
    const auto atBed = buildMeshSnapshot(layer, frame, &relief);
    QVERIFY(atBed);
    QVERIFY(!atBed->onGround);
    QVERIFY2(!atBed->skirt.empty(), "no skirt at the bed");
    QCOMPARE(atBed->boundaryLoops.size(), std::size_t(1));

    HeightField untouched; // explicit (owner 2026-12-10): a height field starts at the bed
    QVERIFY(!untouched.meshOnGround());
    const auto byDefault = buildMeshSnapshot(layer, frame, &untouched);
    QVERIFY(byDefault);
    QVERIFY(!byDefault->onGround);
    QVERIFY2(!byDefault->skirt.empty(), "an untouched height field builds no skirt");

    // A flat frame (a local CRS, no earth) has no ground to stand on: Draped stays at the bed.
    std::unique_ptr<SpatialReferenceSystem> local(
        SpatialReferenceSystem::localFromMapUnits(QStringLiteral("METERS")));
    QVERIFY(local);
    GeoFrame flat(local.get());
    QVERIFY(!flat.isGlobe());
    relief.setMeshPlacement(MeshPlacement::Draped);
    const auto plane = buildMeshSnapshot(layer, flat, &relief);
    QVERIFY(plane);
    QVERIFY2(!plane->onGround, "a flat frame puts the mesh on the ground");
    QVERIFY2(!plane->skirt.empty(), "no skirt on a flat frame");
}

namespace
{

/*! \brief S2 (B3): a mesh bed the Ground: one level bed everywhere (HeightField kind Mesh). */
class LevelBed : public MeshBedProvider
{
public:
    explicit LevelBed(double bed) : m_bed(bed) {}
    std::optional<double> bedAt(double, double) const override { return m_bed; }
    double minBed() const override { return m_bed; }
    double maxBed() const override { return m_bed; }
    double cellMeters() const override { return 10.0; }

private:
    double m_bed;
};

} // namespace

void TestSceneMesh::onGroundLocatorSnapshotHasNoGeometry()
{
    // Scalability S2 (B3, 2026-12-11): on the ground the cells are found per pixel by the
    // locator, so the geometry built for it (MeshGroundGeometry::Locator) carries no triangles,
    // no skirt and no vertex positions: placing every vertex on the terrain was the cost a tile
    // burst paid, and the reason the mesh had to be rebuilt. It keeps what the pass, the
    // selection and the pick read: the counts, the edges, the boundary in canvas coordinates,
    // the mean displayed height. With the mesh bed the Ground and the mesh on it (the cells are
    // the ground there), the geometry is built whole, as before; S4 (2026-12-12): at its bed it
    // is bare too and owns its depth (drawn from the locator's tables), the skirt kept.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    constexpr float kTerrain = 30.0f;
    PlateauHeights plateau(kTerrain);
    HeightField relief;
    relief.setProvider(&plateau);
    relief.setMeshPlacement(MeshPlacement::Draped);
    QCOMPARE(relief.kind(), HeightField::SurfaceKind::Terrain);
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    const auto prism = buildMeshSnapshot(layer, frame, &relief);
    const auto bare = buildMeshSnapshot(layer, frame, &relief, MeshGroundGeometry::Locator);
    QVERIFY(prism && bare);
    QVERIFY(prism->onGround && bare->onGround);
    QVERIFY2(bare->chunks.empty(),
             qPrintable(QStringLiteral("a Locator geometry on the ground carries %1 chunks")
                            .arg(bare->chunks.size())));
    QVERIFY2(bare->skirt.empty(), "a Locator geometry on the ground carries a skirt");
    QVERIFY2(bare->vertexWorld.empty(), "a Locator geometry on the ground places its vertices");
    QVERIFY(bare->boundaryLoops.empty());
    QCOMPARE(bare->vertexCount(), std::size_t(0));
    // What is kept, as the prism geometry has it.
    QVERIFY(!prism->chunks.empty() && !prism->vertexWorld.empty());
    QCOMPARE(bare->cellCount, prism->cellCount);
    QCOMPARE(bare->triangles, prism->triangles);
    QCOMPARE(bare->geomRevision, prism->geomRevision);
    QVERIFY(bare->edgeSlopes == prism->edgeSlopes && !bare->edgeSlopes.empty());
    QVERIFY(bare->cellEdges == prism->cellEdges && !bare->cellEdges.empty());
    QVERIFY(bare->boundaryLoopsCanvas == prism->boundaryLoopsCanvas &&
            bare->boundaryLoopsCanvas.size() == 1);
    QVERIFY(bare->vertexPlaced == prism->vertexPlaced && bare->vertexPlaced.size() == 11);
    QVERIFY2(std::abs(bare->meanHeight - kTerrain) < 1e-6,
             qPrintable(QStringLiteral("mean height %1, the terrain at %2")
                            .arg(bare->meanHeight)
                            .arg(kTerrain)));
    QVERIFY(std::abs(prism->meanHeight - kTerrain) < 1e-6);

    // S4: at the bed the Locator geometry is bare as well, its depth its own (MeshSnapshot::
    // ownDepth: the pass draws it from the locator's tables); the skirt walls stay.
    relief.setMeshPlacement(MeshPlacement::AtBed);
    const auto atBed = buildMeshSnapshot(layer, frame, &relief, MeshGroundGeometry::Locator);
    QVERIFY(atBed && !atBed->onGround && atBed->ownDepth);
    QVERIFY(atBed->chunks.empty() && !atBed->skirt.empty() && atBed->vertexWorld.empty());

    // With the mesh bed the Ground, the cells on it are the ground itself: built whole.
    LevelBed bed(12.0);
    HeightField onBed;
    onBed.setMeshBed(&bed);
    onBed.setMeshPlacement(MeshPlacement::Draped);
    QCOMPARE(onBed.kind(), HeightField::SurfaceKind::Mesh);
    const auto onTheBed = buildMeshSnapshot(layer, frame, &onBed, MeshGroundGeometry::Locator);
    QVERIFY(onTheBed && onTheBed->onGround);
    QVERIFY2(!onTheBed->chunks.empty() && !onTheBed->vertexWorld.empty(),
             "with the mesh bed the Ground the Locator geometry dropped the cells");
}

void TestSceneMesh::highlightedVerticesArePlacedWithoutTheGeometry()
{
    // S2 (B3): the mesh layer's highlighted vertices show as markers on the ground. A Locator
    // geometry holds no positions, so the selection places the few highlighted ones itself, on
    // the ground under them, when it is given the frame and the relief: where the prism geometry
    // stood them. Without the frame there is nothing to place them with: no marker, the edges
    // still flagged. A geometry with positions is still read for them.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    constexpr float kTerrain = 30.0f;
    PlateauHeights plateau(kTerrain);
    HeightField relief;
    relief.setProvider(&plateau);
    relief.setMeshPlacement(MeshPlacement::Draped);
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    const auto prism = buildMeshSnapshot(meshLayer, frame, &relief, 1.0);
    const auto bare =
        buildMeshSnapshot(meshLayer, frame, &relief, 1.0, MeshGroundGeometry::Locator);
    QVERIFY(prism && bare && bare->onGround);
    QCOMPARE(prism->vertexWorld.size(), std::size_t(11));
    QVERIFY2(bare->vertexWorld.empty(), "a Locator geometry on the ground places its vertices");
    meshLayer.setHighlightedEdges({mesh::edgeSlot(3, 1)});
    meshLayer.setHighlightedVertices({4});
    const auto placed = buildMeshSelection(meshLayer, bare.get(), &frame, &relief);
    QVERIFY(placed);
    QCOMPARE(placed->selectedEdges, 1);
    QCOMPARE(placed->selectedVertices, 1);
    QCOMPARE(placed->vertexMarkers.size(), std::size_t(1));
    QCOMPARE(placed->vertexMarkers[0].markers.size(), std::size_t(1));
    const NetworkMarker &marker = placed->vertexMarkers[0].markers[0];
    const Vec3d at = placed->vertexMarkers[0].anchor +
                     Vec3d(marker.position[0], marker.position[1], marker.position[2]);
    Vec3d onTerrain;
    QVERIFY(frame.canvasToWorld(kX0 + 10.0, kY0 + 10.0, kTerrain, onTerrain));
    QVERIFY2((at - onTerrain).length() < 1e-3,
             qPrintable(QStringLiteral("the marker stands %1 m from vertex 4 on the terrain")
                            .arg((at - onTerrain).length())));
    QVERIFY((at - prism->vertexWorld[4]).length() < 1e-3);
    QCOMPARE(int(marker.shape + 0.5f), int(OpenSWMM::Render::MarkerShape::Diamond));
    // Without the frame nothing places them.
    const auto unplaced = buildMeshSelection(meshLayer, bare.get());
    QVERIFY(unplaced);
    QCOMPARE(unplaced->selectedEdges, 1);
    QCOMPARE(unplaced->selectedVertices, 0);
    // The prism geometry's own positions, with or without the frame.
    const auto fromGeometry = buildMeshSelection(meshLayer, prism.get(), &frame, &relief);
    QVERIFY(fromGeometry && fromGeometry->selectedVertices == 1);
    // The results' overload carries the mesh layer's vertex over a Locator geometry too.
    SWMM2DResultsLayer reference;
    reference.setSource(std::move(source));
    const auto resultsBare =
        buildMeshSnapshot(reference, frame, &relief, MeshGroundGeometry::Locator);
    QVERIFY(resultsBare && resultsBare->vertexWorld.empty());
    const auto withResults =
        buildMeshSelection(reference, &meshLayer, resultsBare.get(), &frame, &relief);
    QVERIFY(withResults);
    QCOMPARE(withResults->selectedEdges, 1);
    QCOMPARE(withResults->selectedVertices, 1);
}

void TestSceneMesh::meshFillFollowsItsStyle()
{
    // R2 (P5.5): without results, the mesh layer's own cells stand on its bed and take its cell
    // row's elevation classes or flat fill; its edge row gives the edges' color, opacity and
    // visibility; its highlighted triangles are the selection.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    QCOMPARE(meshLayer.triangleCount(), 9);
    SWMM2DResultsLayer reference; // the same cells through the results path, for the checks
    reference.setSource(std::move(source));

    // The geometry: the 10-triangle fan of the 9 cells, every vertex on a corner of its cell.
    const auto snapshot = buildMeshSnapshot(meshLayer, frame, nullptr, 1.0);
    QVERIFY2(snapshot, "no snapshot of the mesh layer");
    QCOMPARE(snapshot->cellCount, 9);
    QCOMPARE(snapshot->vertexCount(), std::size_t(30));
    QCOMPARE(snapshot->geomRevision, meshLayer.geomRevision());
    QCOMPARE(snapshot->boundaryLoops.size(), std::size_t(1));
    QVERIFY2(!snapshot->skirt.empty(), "no skirt");
    int quadTriangles = 0;
    for (const MeshChunk &chunk : snapshot->chunks)
        for (std::size_t i = 0; i < chunk.vertices.size(); ++i) {
            const MeshVertex &vertex = chunk.vertices[i];
            const int cell = int(meshCellOf(vertex.packed));
            QVERIFY(cell >= 0 && cell < 9);
            const auto [nearest, error] = nearestVertex(reference, frame, nullptr, chunk, vertex);
            QVERIFY2(error <= kFloatBudget,
                     qPrintable(QStringLiteral("vertex %1 of cell %2: %3 m off vertex %4")
                                    .arg(i)
                                    .arg(cell)
                                    .arg(error)
                                    .arg(nearest)));
            const auto &corners = reference.cellVertexIndices()[std::size_t(cell)];
            QVERIFY(std::find(corners.begin(), corners.end(), nearest) != corners.end());
            if (i % 3 == 0 && cell == 8) {
                ++quadTriangles;
                const quint32 mask = meshDiagonalMaskOf(vertex.packed);
                QVERIFY2(mask == 1u || mask == 2u || mask == 4u,
                         qPrintable(QStringLiteral("quad triangle mask %1").arg(mask)));
            }
        }
    QCOMPARE(quadTriangles, 2);
    // Heights are the layer's elevations times the meters per mesh unit.
    const auto expected = buildMeshSnapshot(reference, frame, nullptr);
    QVERIFY(expected);
    QVERIFY2(std::abs(snapshot->meanHeight - expected->meanHeight) < 1e-9,
             qPrintable(QStringLiteral("mean height %1, the results' %2")
                            .arg(snapshot->meanHeight)
                            .arg(expected->meanHeight)));
    const auto feet = buildMeshSnapshot(meshLayer, frame, nullptr, 0.3048);
    QVERIFY(feet);
    QVERIFY2(std::abs(feet->meanHeight - 0.3048 * snapshot->meanHeight) < 1e-9,
             qPrintable(QStringLiteral("mean height in feet %1").arg(feet->meanHeight)));

    // Elevation classes: two classes over the bed's 20 to 23.5 m, split at 21.75 m.
    auto *cells = meshLayer.meshFillSublayer();
    QVERIFY(cells);
    auto *fill = cells->fillStyle();
    QVERIFY(fill->colorsByElevation() && fill->useElevationRamp());
    OpenSWMM::Render::ClassificationScheme scheme = fill->scheme();
    scheme.setMode(OpenSWMM::Render::ClassificationScheme::ClassMode::Classified);
    scheme.setClassCount(2);
    fill->setScheme(scheme);
    auto *edges = meshLayer.meshEdgeSublayer();
    QVERIFY(edges);
    edges->setVisible(true);
    edges->setOpacity(1.0);
    edges->edgeStyle()->setColor(QColor(255, 255, 255, 230));
    edges->edgeStyle()->setLineWidthPx(3.0);
    const auto classes = buildMeshColors(meshLayer);
    QVERIFY2(classes, "no colors for the mesh layer");
    QCOMPARE(classes->cellCount, 9);
    const QVector<double> levels = fill->scheme().levelEdges(meshLayer.zMin(), meshLayer.zMax());
    for (int c = 0; c < 9; ++c) {
        const QColor expectedColor =
            fill->scheme().colorForClassified(cellBedOf(meshLayer, c), levels);
        QVERIFY2(unpack(classes->colors[std::size_t(c)]).rgba() == expectedColor.rgba(),
                 qPrintable(QStringLiteral("cell %1 (bed %2): %3, expected %4")
                                .arg(c)
                                .arg(cellBedOf(meshLayer, c))
                                .arg(unpack(classes->colors[std::size_t(c)]).name(QColor::HexArgb))
                                .arg(expectedColor.name(QColor::HexArgb))));
    }
    QVERIFY2(colorDistance(unpack(classes->colors[0]), unpack(classes->colors[8])) > 20,
             "the lowest and the highest cell share a class");
    QCOMPARE(classes->edgeWidth, 3.0);
    QCOMPARE(classes->edgeColor.rgba(), QColor(255, 255, 255, 230).rgba());

    // Drawn: the cells in their classes, the edge between cells 0 and 3 in the edge color.
    Device device = openDevice();
    if (device.rhi) {
        SceneCameraModel camera;
        lookDown(camera, frame);
        Offscreen offscreen(*device.rhi, {400, 300});
        QVERIFY(offscreen.ok);
        GlobeRenderer renderer;
        auto ownedPass = std::make_unique<MeshPass>();
        MeshPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setMesh(snapshot);
        pass->setColors(classes);
        pass->setEdgeStyle(classes->edgeWidth, classes->edgeColor);
        const QImage image = offscreen.draw(renderer, inputFor(camera));
        QVERIFY(!image.isNull());
        image.save(outputDir() + QStringLiteral("/mesh-layer.png"));
        for (int c : {0, 8}) {
            const QColor shown = image.pixelColor(pixelOf(camera, cellCenter(reference, frame, c)));
            QVERIFY2(
                colorDistance(shown, unpack(classes->colors[std::size_t(c)])) <= 8,
                qPrintable(QStringLiteral("cell %1 shows %2, its class %3")
                               .arg(c)
                               .arg(shown.name(), unpack(classes->colors[std::size_t(c)]).name())));
        }
        const QColor cell = image.pixelColor(pixelOf(camera, cellCenter(reference, frame, 0)));
        const QColor edge = image.pixelColor(pixelOf(camera, edgeMidpoint(reference, frame, 1, 4)));
        QVERIFY2(edge.lightness() > cell.lightness() + 40,
                 qPrintable(QStringLiteral("edge %1, cell %2").arg(edge.name(), cell.name())));
        renderer.release();
    }

    // A flat fill is flat, at the row's opacity.
    fill->setUseElevationRamp(false);
    fill->setFillColor(QColor(200, 100, 50));
    cells->setOpacity(0.5);
    const auto flat = buildMeshColors(meshLayer);
    QVERIFY(flat);
    for (int c = 0; c < 9; ++c)
        QVERIFY2(unpack(flat->colors[std::size_t(c)]).rgba() == QColor(200, 100, 50, 128).rgba(),
                 qPrintable(QStringLiteral("cell %1: %2")
                                .arg(c)
                                .arg(unpack(flat->colors[std::size_t(c)]).name(QColor::HexArgb))));

    // The edges follow the row's opacity, its stroke and its visibility.
    edges->setOpacity(0.5);
    QCOMPARE(buildMeshColors(meshLayer)->edgeColor.rgba(), QColor(255, 255, 255, 115).rgba());
    edges->edgeStyle()->setDashPattern(Qt::NoPen);
    QCOMPARE(buildMeshColors(meshLayer)->edgeWidth, 0.0);
    edges->edgeStyle()->setDashPattern(Qt::SolidLine);
    edges->setVisible(false);
    QCOMPARE(buildMeshColors(meshLayer)->edgeWidth, 0.0);

    // A hidden row draws nothing.
    cells->setVisible(false);
    const auto hidden = buildMeshColors(meshLayer);
    QVERIFY(hidden);
    for (int c = 0; c < 9; ++c)
        QCOMPARE(hidden->colors[std::size_t(c)] >> 24, 0u);

    // The highlighted triangles are the selection.
    meshLayer.setHighlightedTriangles({2, 8});
    const auto selection = buildMeshSelection(meshLayer);
    QVERIFY(selection);
    QCOMPARE(selection->cellCount, 9);
    QCOMPARE(selection->selectedCount, 2);
    QCOMPARE(selection->flags[8], quint8(1));
    QCOMPARE(selection->flags[0], quint8(0));
}

void TestSceneMesh::dryCellsShowTheMeshFill()
{
    // R2 (P5.5): in 2D the mesh layer draws the terrain under the results (the results layer's
    // own mesh row is never drawn), so a dry cell shows the mesh layer's fill and a wet cell its
    // depth class over it; the edges are the results layer's edge row, else the mesh layer's.
    // Owner 2026-12-08 (the mesh representation would not turn off): without a shown mesh layer
    // of these cells a dry cell shows nothing, even with the results layer's own mesh row on (2D
    // never draws it), and the terrain is cut out only while the mesh layer's rows color every
    // cell.
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    SWMM2DResultsLayer layer;
    std::vector<float> depths(9, 1.0f);
    depths[8] = 0.0f; // the quad is dry
    showDepthFill(layer, std::move(source), {depths});
    const QColor terrain(60, 140, 60);
    auto *fill = meshLayer.meshFillSublayer()->fillStyle();
    fill->setUseElevationRamp(false);
    fill->setFillColor(terrain);

    const auto colors = buildMeshColors(layer, &meshLayer);
    QVERIFY(colors);
    QVERIFY2(unpack(colors->colors[8]).rgba() == terrain.rgba(),
             qPrintable(QStringLiteral("the dry quad shows %1, the mesh fill %2")
                            .arg(unpack(colors->colors[8]).name(QColor::HexArgb),
                                 terrain.name(QColor::HexArgb))));
    const QColor wet = over(expectedDepthColor(layer, 1.0), terrain);
    QVERIFY2((colors->colors[0] >> 24) == 255u &&
                 colorDistance(unpack(colors->colors[0]), wet) <= 1,
             qPrintable(QStringLiteral("wet cell 0 shows %1, expected %2")
                            .arg(unpack(colors->colors[0]).name(QColor::HexArgb), wet.name())));

    // The edges: the results layer's row on top, else the mesh layer's.
    auto *resultsEdges = layer.meshEdgeSublayer();
    auto *meshEdges = meshLayer.meshEdgeSublayer();
    QVERIFY(resultsEdges && meshEdges);
    resultsEdges->setVisible(true);
    resultsEdges->setOpacity(1.0);
    resultsEdges->edgeStyle()->setLineWidthPx(2.0);
    meshEdges->setVisible(true);
    meshEdges->setOpacity(1.0);
    meshEdges->edgeStyle()->setLineWidthPx(1.5);
    QCOMPARE(buildMeshColors(layer, &meshLayer)->edgeWidth, 2.0);
    resultsEdges->setVisible(false);
    QCOMPARE(buildMeshColors(layer, &meshLayer)->edgeWidth, 1.5);

    // The mesh layer's cell row hidden (its edges alone): the dry quad shows nothing.
    meshLayer.meshFillSublayer()->setVisible(false);
    const auto edgesOnly = buildMeshColors(layer, &meshLayer);
    QVERIFY(edgesOnly);
    QCOMPARE(edgesOnly->colors[8] >> 24, 0u);
    meshLayer.meshFillSublayer()->setVisible(true);

    // A hidden mesh layer: the dry quad shows nothing; a wet cell its depth class alone...
    meshLayer.setVisible(false);
    const auto hidden = buildMeshColors(layer, &meshLayer);
    QVERIFY(hidden);
    QCOMPARE(hidden->colors[8] >> 24, 0u);
    QCOMPARE(hidden->edgeWidth, 0.0);
    QVERIFY2(colorDistance(unpack(hidden->colors[0]), expectedDepthColor(layer, 1.0)) <= 1,
             qPrintable(QStringLiteral("wet cell 0 shows %1, its depth class %2")
                            .arg(unpack(hidden->colors[0]).name(QColor::HexArgb),
                                 expectedDepthColor(layer, 1.0).name(QColor::HexArgb))));
    // ...even with the results layer's own mesh row on: it is in no tree, and 2D never draws it.
    layer.meshFillSublayer()->setVisible(true);
    layer.meshFillSublayer()->setOpacity(1.0);
    const auto own = buildMeshColors(layer, &meshLayer);
    QVERIFY(own);
    QVERIFY2((own->colors[8] >> 24) == 0u,
             qPrintable(QStringLiteral("the dry quad shows %1 from the results' own mesh row")
                            .arg(unpack(own->colors[8]).name(QColor::HexArgb))));

    // A shown mesh layer of other cells is not this mesh's terrain.
    std::unique_ptr<FakeSource> other = grid(2);
    SWMM2DMeshLayer otherLayer(meshResultOf(*other));
    QCOMPARE(otherLayer.triangleCount(), 8);
    otherLayer.meshFillSublayer()->fillStyle()->setUseElevationRamp(false);
    otherLayer.meshFillSublayer()->fillStyle()->setFillColor(terrain);
    const auto others = buildMeshColors(layer, &otherLayer);
    QCOMPARE(others->colors[8] >> 24, 0u);
}

void TestSceneMesh::edgesDrawOverCellsWithoutColor()
{
    // Owner 2026-12-08: with the mesh layer off, an edge row still draws every cell's edges, as
    // in 2D, over dry cells that show no color; their insides show what lies under them.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 0.0f)}); // all dry
    const auto colors = buildMeshColors(layer);
    QVERIFY(colors);
    QVERIFY2(std::all_of(colors->colors.cbegin(), colors->colors.cend(),
                         [](quint32 c) { return (c >> 24) == 0u; }),
             "a dry cell is colored");
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(buildMeshSnapshot(layer, frame, nullptr));
    pass->setColors(colors);
    pass->setEdgeStyle(0.0, Qt::transparent);
    const QImage ground = offscreen.draw(renderer, input);
    QVERIFY(!ground.isNull());
    const QColor edgeColor(0, 0, 0, 220);
    pass->setEdgeStyle(3.0, edgeColor);
    const QImage image = offscreen.draw(renderer, input);
    QVERIFY(!image.isNull());
    ground.save(outputDir() + QStringLiteral("/edges-dry-none.png"));
    image.save(outputDir() + QStringLiteral("/edges-dry.png"));

    // The edge vertex 1 to vertex 4 (cells 0 and 3): the edge color over the ground.
    const QPoint edge = pixelOf(camera, edgeMidpoint(layer, frame, 1, 4));
    const QColor expected = over(edgeColor, ground.pixelColor(edge));
    QVERIFY2(colorDistance(image.pixelColor(edge), expected) <= 24 &&
                 colorDistance(image.pixelColor(edge), ground.pixelColor(edge)) > 40,
             qPrintable(QStringLiteral("edge %1, expected %2 over the ground %3")
                            .arg(image.pixelColor(edge).name(), expected.name(),
                                 ground.pixelColor(edge).name())));
    // Cell 0's inside: the ground, as without edges.
    const QPoint center = pixelOf(camera, cellCenter(layer, frame, 0));
    QVERIFY2(
        colorDistance(image.pixelColor(center), ground.pixelColor(center)) <= 2,
        qPrintable(QStringLiteral("cell 0's inside %1, the ground %2")
                       .arg(image.pixelColor(center).name(), ground.pixelColor(center).name())));
    renderer.release();
}

namespace
{

/*! \brief P5.8a: the results layer's vertex row, shown in a red square with a black outline. */
OpenSWMM::Render::MeshNodeSublayer *showVertices(SWMM2DResultsLayer &layer)
{
    auto *row = layer.meshNodeSublayer();
    if (!row)
        return nullptr;
    row->setVisible(true);
    row->setOpacity(1.0);
    auto *style = row->nodeStyle();
    style->setColor(QColor(200, 30, 30));
    style->setMarkerSizePx(9.0);
    style->setShape(OpenSWMM::Render::MeshNodeStyle::Square);
    style->setOutlineColor(QColor(0, 0, 0));
    style->setOutlineWidthPx(1.5);
    return row;
}

/*! \brief The whole small mesh, at about the plan view's 7 px per meter. */
MeshViewSampling wholeMesh(const SWMM2DResultsLayer &layer, double pixelsPerUnit = 7.0)
{
    return MeshViewSampling{layer.m_sceneBBox.adjusted(-1.0, -1.0, 1.0, 1.0), pixelsPerUnit};
}

/*! \brief Every marker of \p vertices with its world position. */
std::vector<std::pair<Vec3d, NetworkMarker>> markersOf(const MeshVerticesSnapshot &vertices)
{
    std::vector<std::pair<Vec3d, NetworkMarker>> out;
    for (const MeshMarkerChunk &chunk : vertices.chunks)
        for (const NetworkMarker &m : chunk.markers)
            out.emplace_back(Vec3d(chunk.anchor.x + m.position[0], chunk.anchor.y + m.position[1],
                                   chunk.anchor.z + m.position[2]),
                             m);
    return out;
}

} // namespace

void TestSceneMesh::selectedVerticesAndEdgesShowIn3D()
{
    // Owner 2026-12-10 ("selection of mesh cells, vertices, and edges ... does not even select
    // sometimes"): a 2D mesh layer's highlighted edges and vertices (the edge, vertex and
    // boundary condition tools' picks) show in 3D as 2D shows them: an edge in the cyan stroke
    // over the cells, a vertex as a cyan diamond drawn with the vertex rows' markers.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    SWMM2DResultsLayer reference; // the same cells through the results path
    reference.setSource(std::move(source));
    const auto mesh = buildMeshSnapshot(meshLayer, frame, nullptr, 1.0);
    QVERIFY(mesh);
    QCOMPARE(mesh->cellCount, 9);

    // The geometry carries every vertex's position and each cell's edges by the layer's slots
    // (mesh::edgeEndpoints: slot e is the edge (v[e + 1], v[e + 2])). Cell 3 {1, 5, 4}: its slot
    // 1 is (4, 1), the edge it shares with cell 0 {0, 1, 4}, whose slot 0 it is.
    QCOMPARE(mesh->vertexWorld.size(), std::size_t(11));
    QCOMPARE(mesh->vertexPlaced.size(), std::size_t(11));
    QVERIFY(std::all_of(mesh->vertexPlaced.begin(), mesh->vertexPlaced.end(),
                        [](char placed) { return placed != 0; }));
    QCOMPARE(mesh->cellEdges.size(), std::size_t(9));
    int a = -1;
    int b = -1;
    mesh::edgeEndpoints(meshLayer.mesh().triangles[3], 1, a, b);
    QCOMPARE(QSet<int>({a, b}), QSet<int>({1, 4}));
    const quint32 edge = mesh->cellEdges[3][1];
    QVERIFY(edge != kNoMeshEdge && edge < mesh->edgeSlopes.size());
    QCOMPARE(mesh->cellEdges[0][0], edge);
    QCOMPARE(mesh->cellEdges[3][3], kNoMeshEdge);  // a triangle's fourth slot
    QVERIFY(mesh->cellEdges[8][3] != kNoMeshEdge); // the quad's
    Vec3d center;
    QVERIFY(frame.canvasToWorld(kX0 + 10.0, kY0 + 10.0, bedAt(kX0 + 10.0, kY0 + 10.0), center));
    QVERIFY((mesh->vertexWorld[4] - center).length() < 1e-3);

    // Without highlights: no edge, no vertex. The layer's picks: the edge by its slot, vertex 4.
    const auto none = buildMeshSelection(meshLayer, mesh.get());
    QVERIFY(none);
    QCOMPARE(none->selectedEdges, 0);
    QCOMPARE(none->selectedVertices, 0);
    QCOMPARE(none->edgeFlags.size(), mesh->edgeSlopes.size());
    QVERIFY(none->vertexMarkers.empty());
    meshLayer.setHighlightedEdges({mesh::edgeSlot(3, 1)});
    meshLayer.setHighlightedVertices({4});
    const auto selection = buildMeshSelection(meshLayer, mesh.get());
    QVERIFY(selection);
    QCOMPARE(selection->selectedCount, 0);
    QCOMPARE(selection->selectedEdges, 1);
    QCOMPARE(selection->edgeFlags[edge], quint8(1));
    QCOMPARE(selection->selectedVertices, 1);
    QCOMPARE(selection->vertexMarkers.size(), std::size_t(1));
    QCOMPARE(selection->vertexMarkers[0].markers.size(), std::size_t(1));
    const NetworkMarker &marker = selection->vertexMarkers[0].markers[0];
    const Vec3d at = selection->vertexMarkers[0].anchor +
                     Vec3d(marker.position[0], marker.position[1], marker.position[2]);
    QVERIFY((at - mesh->vertexWorld[4]).length() < 1e-3);
    QCOMPARE(int(marker.shape + 0.5f), int(OpenSWMM::Render::MarkerShape::Diamond));
    QCOMPARE(marker.size, 10.0f);
    QCOMPARE(unpack(marker.fill), QColor(0, 255, 255, 245));
    // Without the geometry (nothing to map onto): the cells' flags alone.
    const auto bare = buildMeshSelection(meshLayer);
    QVERIFY(bare && bare->selectedEdges == 0 && bare->selectedVertices == 0 &&
            bare->edgeFlags.empty());
    // The results' overload carries the mesh layer's picks over the results' geometry.
    const auto resultsMesh = buildMeshSnapshot(reference, frame, nullptr);
    QVERIFY(resultsMesh);
    reference.highlightCells({3});
    const auto withResults = buildMeshSelection(reference, &meshLayer, resultsMesh.get());
    QVERIFY(withResults);
    QCOMPARE(withResults->selectedCount, 1);
    QCOMPARE(withResults->selectedEdges, 1);
    QCOMPARE(withResults->edgeFlags[resultsMesh->cellEdges[3][1]], quint8(1));
    QCOMPARE(withResults->selectedVertices, 1);
    QVERIFY(buildMeshSelection(reference)->edgeFlags.empty());

    // The markers join the vertex rows' (after them, as 2D draws the highlight over the rows);
    // without any, the rows' snapshot itself.
    QVERIFY(showVertices(reference));
    const auto rows =
        buildMeshVertices(&reference, nullptr, 1.0, wholeMesh(reference), frame, nullptr);
    QVERIFY(rows && rows->count == 11);
    QCOMPARE(mergeMeshVertices(rows, none.get()), rows);
    QCOMPARE(mergeMeshVertices(rows, nullptr), rows);
    const auto merged = mergeMeshVertices(rows, selection.get());
    QVERIFY(merged && merged != rows);
    QCOMPARE(merged->count, 12);
    QCOMPARE(merged->chunks.size(), rows->chunks.size() + 1);
    QVERIFY(merged->revision != rows->revision);
    const auto alone = mergeMeshVertices(nullptr, selection.get());
    QVERIFY(alone && alone->count == 1);

    // Drawn over the bare cells (no fill row), then over the bed fill: the edge's midpoint wears
    // the cyan stroke, its neighbor's midpoint and cell 0 stay; vertex 4 wears the diamond.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedCells = std::make_unique<MeshPass>();
    MeshPass *cells = ownedCells.get();
    renderer.addPass(std::move(ownedCells));
    auto ownedOverlay = std::make_unique<MeshOverlayPass>();
    MeshOverlayPass *overlay = ownedOverlay.get();
    renderer.addPass(std::move(ownedOverlay));
    cells->setMesh(mesh);
    cells->setEdgeStyle(0.0, Qt::transparent);
    cells->setSelection(none);
    const QPoint onEdge = pixelOf(camera, edgeMidpoint(reference, frame, 1, 4));
    const QPoint offEdge = pixelOf(camera, edgeMidpoint(reference, frame, 1, 5));
    const QPoint onVertex = pixelOf(camera, mesh->vertexWorld[4]);
    const QPoint center0 = pixelOf(camera, cellCenter(reference, frame, 0));
    const auto mismatch = [&](const QImage &plain, const QImage &picked,
                              const QString &what) -> QString {
        const QColor expectedEdge = over(MeshPass::kSelectedEdge, plain.pixelColor(onEdge));
        if (colorDistance(picked.pixelColor(onEdge), expectedEdge) > 24)
            return QStringLiteral("%1: the edge %2, expected %3")
                .arg(what, picked.pixelColor(onEdge).name(), expectedEdge.name());
        if (colorDistance(picked.pixelColor(offEdge), plain.pixelColor(offEdge)) > 2)
            return QStringLiteral("%1: the neighbor edge changed").arg(what);
        if (colorDistance(picked.pixelColor(center0), plain.pixelColor(center0)) > 2)
            return QStringLiteral("%1: cell 0 changed").arg(what);
        if (colorDistance(picked.pixelColor(onVertex), QColor(0, 255, 255)) > 12)
            return QStringLiteral("%1: the vertex %2")
                .arg(what, picked.pixelColor(onVertex).name());
        return QString();
    };
    const QImage plainBare = offscreen.draw(renderer, input);
    QVERIFY(!plainBare.isNull());
    QCOMPARE(cells->stats().selectedEdges, 0);
    cells->setSelection(selection);
    overlay->setVertices(alone);
    const QImage pickedBare = offscreen.draw(renderer, input);
    QVERIFY(!pickedBare.isNull());
    QCOMPARE(cells->stats().selectedEdges, 1);
    QCOMPARE(cells->stats().selected, 0);
    QCOMPARE(overlay->stats().markers, 1);
    plainBare.save(outputDir() + QStringLiteral("/edge-vertex-bare-none.png"));
    pickedBare.save(outputDir() + QStringLiteral("/edge-vertex-bare.png"));
    QString why = mismatch(plainBare, pickedBare, QStringLiteral("bare"));
    QVERIFY2(why.isEmpty(), qPrintable(why));
    // Over the bed fill.
    auto *meshFill = meshLayer.meshFillSublayer()->fillStyle();
    meshFill->setUseElevationRamp(false);
    meshFill->setFillColor(QColor(150, 120, 90));
    cells->setColors(buildMeshColors(meshLayer, mesh.get()));
    cells->setSelection(none);
    overlay->setVertices(nullptr);
    const QImage plainFilled = offscreen.draw(renderer, input);
    QVERIFY(colorDistance(plainFilled.pixelColor(center0), QColor(150, 120, 90)) <= 8);
    cells->setSelection(selection);
    overlay->setVertices(alone);
    const QImage pickedFilled = offscreen.draw(renderer, input);
    QCOMPARE(cells->stats().selectedEdges, 1);
    plainFilled.save(outputDir() + QStringLiteral("/edge-vertex-filled-none.png"));
    pickedFilled.save(outputDir() + QStringLiteral("/edge-vertex-filled.png"));
    why = mismatch(plainFilled, pickedFilled, QStringLiteral("filled"));
    QVERIFY2(why.isEmpty(), qPrintable(why));
    // Cleared: as before.
    cells->setSelection(none);
    overlay->setVertices(nullptr);
    const QImage cleared = offscreen.draw(renderer, input);
    QCOMPARE(cells->stats().selectedEdges, 0);
    QVERIFY(colorDistance(cleared.pixelColor(onEdge), plainFilled.pixelColor(onEdge)) <= 2);
    QVERIFY(colorDistance(cleared.pixelColor(onVertex), plainFilled.pixelColor(onVertex)) <= 2);
    renderer.release();
}

void TestSceneMesh::verticesSitAtTheBed()
{
    // P5.8a: one marker per vertex at its bed, as the cells stand, in the row's style.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    QVERIFY(showVertices(layer));
    const auto vertices = buildMeshVertices(&layer, nullptr, 1.0, wholeMesh(layer), frame, nullptr);
    QVERIFY(vertices);
    QVERIFY(!vertices->gated);
    QCOMPARE(vertices->count, 11);
    const auto markers = markersOf(*vertices);
    QCOMPARE(int(markers.size()), 11);
    std::vector<bool> matched(11, false);
    for (const auto &[world, marker] : markers) {
        double best = 1e30;
        int nearest = -1;
        for (int v = 0; v < 11; ++v) {
            const QPointF scene = layer.m_sceneVerts[v];
            Vec3d expected;
            QVERIFY(frame.canvasToWorld(scene.x(), -scene.y(),
                                        layer.vertexBedElevations()[std::size_t(v)], expected));
            const double d = (world - expected).length();
            if (d < best) {
                best = d;
                nearest = v;
            }
        }
        QVERIFY2(best <= kFloatBudget,
                 qPrintable(QStringLiteral("a marker %1 m off vertex %2").arg(best).arg(nearest)));
        QVERIFY2(!matched[std::size_t(nearest)],
                 qPrintable(QStringLiteral("vertex %1 twice").arg(nearest)));
        matched[std::size_t(nearest)] = true;
        QCOMPARE(unpack(marker.fill).rgba(), QColor(200, 30, 30).rgba());
        QCOMPARE(unpack(marker.outline).rgba(), QColor(0, 0, 0).rgba());
        QCOMPARE(marker.size, 9.0f);
        QCOMPARE(marker.outlineWidth, 1.5f);
        QCOMPARE(marker.shape, float(OpenSWMM::Render::MeshNodeStyle::Square));
    }
    // With a relief, exaggerated about the base height as the cells are.
    HeightField relief;
    relief.setRelief(3.0, kBaseHeight);
    const auto raised = buildMeshVertices(&layer, nullptr, 1.0, wholeMesh(layer), frame, &relief);
    QVERIFY(raised);
    QCOMPARE(raised->count, 11);
    const auto cells = buildMeshSnapshot(layer, frame, &relief);
    QVERIFY(cells);
    for (const auto &[world, marker] : markersOf(*raised)) {
        Q_UNUSED(marker);
        bool onACorner = false;
        for (const MeshChunk &chunk : cells->chunks)
            for (const MeshVertex &v : chunk.vertices) {
                const Vec3d corner(chunk.anchor.x + v.position[0], chunk.anchor.y + v.position[1],
                                   chunk.anchor.z + v.position[2]);
                onACorner = onACorner || (corner - world).length() <= kFloatBudget;
            }
        QVERIFY2(onACorner, "a raised marker is on no corner of the raised cells");
    }
}

void TestSceneMesh::verticesFollowTheirRows()
{
    // P5.8a: the row's opacity; the footprint culls; a hidden row draws none; the mesh layer's
    // vertex rows draw too (2D draws both layers' rows), not while that layer is hidden.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    SWMM2DResultsLayer layer;
    showDepthFill(layer, std::move(source), {std::vector<float>(9, 1.0f)});
    auto *row = showVertices(layer);
    QVERIFY(row);

    row->setOpacity(0.5);
    const auto half = buildMeshVertices(&layer, nullptr, 1.0, wholeMesh(layer), frame, nullptr);
    QVERIFY(half);
    for (const auto &[world, marker] : markersOf(*half)) {
        Q_UNUSED(world);
        QCOMPARE(unpack(marker.fill).alpha(), 128);
        QCOMPARE(unpack(marker.outline).alpha(), 128);
    }
    row->setOpacity(1.0);

    // The west two columns (x 0 and 10 m) of the 3 x 3 grid: 6 vertices.
    const MeshViewSampling west{QRectF(kX0 - 1.0, -(kY0 + 25.0), 11.5, 30.0), 7.0};
    const auto culled = buildMeshVertices(&layer, nullptr, 1.0, west, frame, nullptr);
    QVERIFY(culled);
    QCOMPARE(culled->count, 6);

    // The mesh layer's row, in blue, with the results' row: both.
    auto *meshRow = meshLayer.meshNodeSublayer();
    QVERIFY(meshRow);
    meshRow->setVisible(true);
    meshRow->setOpacity(1.0);
    meshRow->nodeStyle()->setColor(QColor(30, 30, 200));
    const auto both = buildMeshVertices(&layer, &meshLayer, 1.0, wholeMesh(layer), frame, nullptr);
    QVERIFY(both);
    QCOMPARE(both->count, 22);
    int blue = 0;
    for (const auto &[world, marker] : markersOf(*both)) {
        Q_UNUSED(world);
        blue += unpack(marker.fill).rgba() == QColor(30, 30, 200).rgba() ? 1 : 0;
    }
    QCOMPARE(blue, 11);
    // The results' row hidden: the mesh layer's alone; the mesh layer hidden too: none.
    row->setVisible(false);
    const auto meshOnly =
        buildMeshVertices(&layer, &meshLayer, 1.0, wholeMesh(layer), frame, nullptr);
    QVERIFY(meshOnly);
    QCOMPARE(meshOnly->count, 11);
    QVERIFY(buildMeshVertices(&layer, nullptr, 1.0, wholeMesh(layer), frame, nullptr) == nullptr);
    meshLayer.setVisible(false);
    QVERIFY(buildMeshVertices(&layer, &meshLayer, 1.0, wholeMesh(layer), frame, nullptr) ==
            nullptr);
    // Without results, the mesh layer's rows alone.
    meshLayer.setVisible(true);
    const auto alone =
        buildMeshVertices(nullptr, &meshLayer, 1.0, wholeMesh(layer), frame, nullptr);
    QVERIFY(alone);
    QCOMPARE(alone->count, 11);
}

void TestSceneMesh::verticesWaitForTheZoom()
{
    // P5.8a: 2D's LOD gate at the view's scale: markers only while a mean cell (the box's area
    // over the display triangles: 600 m2 / 10) covers 200 px2, so from 1.826 px per meter.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    QVERIFY(showVertices(layer));
    QCOMPARE(int(layer.triVertexIndices().size()), 10);
    const auto far = buildMeshVertices(&layer, nullptr, 1.0, wholeMesh(layer, 1.8), frame, nullptr);
    QVERIFY(far);
    QVERIFY(far->gated);
    QCOMPARE(far->count, 0);
    const auto near =
        buildMeshVertices(&layer, nullptr, 1.0, wholeMesh(layer, 1.85), frame, nullptr);
    QVERIFY(near);
    QVERIFY(!near->gated);
    QCOMPARE(near->count, 11);
}

void TestSceneMesh::aVertexMarkerIsDrawn()
{
    // P5.8a: MeshOverlayPass draws the markers over the ground: the center vertex shows the
    // row's fill; 12 px away (vertices are 70 px apart) the ground shows.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    QVERIFY(showVertices(layer));
    const auto vertices = buildMeshVertices(&layer, nullptr, 1.0, wholeMesh(layer), frame, nullptr);
    QVERIFY(vertices);
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshOverlayPass>();
    MeshOverlayPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    const QImage ground = offscreen.draw(renderer, input);
    QVERIFY(!ground.isNull());
    pass->setVertices(vertices);
    const QImage image = offscreen.draw(renderer, input);
    QVERIFY(!image.isNull());
    QCOMPARE(pass->stats().markers, 11);
    ground.save(outputDir() + QStringLiteral("/vertices-none.png"));
    image.save(outputDir() + QStringLiteral("/vertices.png"));

    Vec3d center;
    QVERIFY(frame.canvasToWorld(kX0 + 10.0, kY0 + 10.0, bedAt(kX0 + 10.0, kY0 + 10.0), center));
    const QPoint at = pixelOf(camera, center);
    QVERIFY2(
        colorDistance(image.pixelColor(at), QColor(200, 30, 30)) <= 8,
        qPrintable(QStringLiteral("the center vertex shows %1").arg(image.pixelColor(at).name())));
    const QPoint beside = at + QPoint(12, 0);
    QVERIFY2(
        colorDistance(image.pixelColor(beside), ground.pixelColor(beside)) <= 2,
        qPrintable(QStringLiteral("12 px east %1, the ground %2")
                       .arg(image.pixelColor(beside).name(), ground.pixelColor(beside).name())));
    pass->setVertices(nullptr);
    const QImage cleared = offscreen.draw(renderer, input);
    QVERIFY(colorDistance(cleared.pixelColor(at), ground.pixelColor(at)) <= 2);
    renderer.release();
}

namespace
{

/*!
 * \brief P5.8b: the small mesh \p depth meters deep in two frames, its water running east at
 *        1 m/s in the first and north at 1 m/s in the second; the velocity row shown with its
 *        arrows in one color, one per 10 m at 7 px per meter, 60 px long, a 16 px head on a
 *        3 px shaft.
 */
/*!
 * \brief Scalability S5e: whether two water surfaces hold the same triangles at the same places,
 *        bit for bit (their revisions aside: every build has its own).
 */
bool sameWater(const WaterSnapshot &a, const WaterSnapshot &b)
{
    const auto same = [](const Vec3d &p, const Vec3d &q) {
        return p.x == q.x && p.y == q.y && p.z == q.z;
    };
    if (a.vertexCount != b.vertexCount || a.geomRevision != b.geomRevision ||
        a.heightScale != b.heightScale || a.metersPerUnit != b.metersPerUnit ||
        !same(a.east, b.east) || !same(a.north, b.north) || a.chunks.size() != b.chunks.size())
        return false;
    for (std::size_t c = 0; c < a.chunks.size(); ++c) {
        const WaterChunk &p = a.chunks[c];
        const WaterChunk &q = b.chunks[c];
        if (!same(p.anchor, q.anchor) || !same(p.up, q.up) || p.planar.x() != q.planar.x() ||
            p.planar.y() != q.planar.y() || p.vertices.size() != q.vertices.size() ||
            std::memcmp(p.vertices.data(), q.vertices.data(),
                        p.vertices.size() * sizeof(WaterVertex)) != 0)
            return false;
    }
    return true;
}

OpenSWMM::Render::ResultVectorSublayer *showArrows(SWMM2DResultsLayer &layer, float depth = 1.0f)
{
    auto source = squaresPlusQuad();
    source->setVelocity({std::vector<float>(9, 1.0f), std::vector<float>(9, 0.0f)},
                        {std::vector<float>(9, 0.0f), std::vector<float>(9, 1.0f)});
    showDepthFill(layer, std::move(source),
                  {std::vector<float>(9, depth), std::vector<float>(9, depth)});
    auto *row = layer.velocityResultSublayer();
    if (!row)
        return nullptr;
    row->setVisible(true);
    row->setOpacity(1.0);
    using Style = OpenSWMM::Render::ResultVectorStyle;
    Style *style = row->vectorStyle();
    style->setArrows(true);
    style->setStreaks(false);
    style->setSpacingPx(70.0);
    style->setSizeMode(Style::SizeMode::Constant);
    style->setMaxLengthPx(60.0);
    style->setHeadSizePx(16.0);
    style->setShaftWidthPx(3.0);
    style->setColorMode(Style::ColorMode::Constant);
    style->setColor(QColor(20, 90, 220));
    return row;
}

/*! \brief One arrow of a snapshot: its corners in the world and its color. */
struct WorldArrow {
    std::array<Vec3d, kMeshArrowCorners> corners;
    quint32 color = 0;
    /*! \brief The middle of the shaft's tail end. */
    [[nodiscard]] Vec3d tail() const { return (corners[0] + corners[1]) * 0.5; }
    [[nodiscard]] Vec3d tip() const { return corners[6]; }
};

std::vector<WorldArrow> arrowsOf(const MeshArrowsSnapshot &arrows)
{
    std::vector<WorldArrow> out;
    for (const MeshArrowChunk &chunk : arrows.chunks)
        for (std::size_t i = 0; i + kMeshArrowCorners <= chunk.vertices.size();
             i += kMeshArrowCorners) {
            WorldArrow arrow;
            for (int k = 0; k < kMeshArrowCorners; ++k) {
                const MeshArrowVertex &v = chunk.vertices[i + std::size_t(k)];
                arrow.corners[std::size_t(k)] =
                    Vec3d(chunk.anchor.x + v.position[0], chunk.anchor.y + v.position[1],
                          chunk.anchor.z + v.position[2]);
            }
            arrow.color = chunk.vertices[i].color;
            out.push_back(arrow);
        }
    return out;
}

/*! \brief Where an arrow's \p scene point lies in 3D (owner 2026-12-09, "Ride the water"): on
 *         the water \p depth over the bed under it (the fixture's bed is a plane, so bedAt is the
 *         display triangle's interpolation there), through \p relief. */
Vec3d onTheWater(const GeoFrame &frame, const QPointF &scene, double depth,
                 const HeightField *relief)
{
    const double level = bedAt(scene.x(), -scene.y()) + depth;
    Vec3d world;
    frame.canvasToWorld(scene.x(), -scene.y(), relief ? relief->relief(level) : level, world);
    return world;
}

/*! \brief How far \p world stands over the water \p depth deep on the bed under it, through
 *         \p relief, meters; NaN when it cannot be placed. */
double overTheWater(const GeoFrame &frame, const Vec3d &world, double depth,
                    const HeightField *relief)
{
    double x = 0.0;
    double y = 0.0;
    double height = 0.0;
    if (!frame.worldToCanvas(world, x, y, height))
        return std::numeric_limits<double>::quiet_NaN();
    const double level = bedAt(x, y) + depth;
    return height - (relief ? relief->relief(level) : level);
}

/*! \brief The drawn arrow whose tip is within \p tolerance of \p tip, or null. */
const WorldArrow *arrowAt(const std::vector<WorldArrow> &drawn, const Vec3d &tip, double tolerance)
{
    for (const WorldArrow &arrow : drawn)
        if ((arrow.tip() - tip).length() <= tolerance)
            return &arrow;
    return nullptr;
}

} // namespace

void TestSceneMesh::arrowsMatch2D()
{
    // P5.8b: 2D's arrows for the view's footprint and scale, one for one: tails and tips where 2D
    // puts them, on the water of the cell under each (1 m over its bed), the shaft as wide as 2D
    // draws it at that scale, in the row's color. Two samplings: the whole mesh at 7 px/m (one
    // arrow per 10 m cell) and its west half at 14 px/m (one per 5 m).
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    auto *row = showArrows(layer);
    QVERIFY2(row, "the source's velocity gave no velocity row");
    const QRectF box = layer.m_sceneBBox;
    const MeshViewSampling westHalf{
        QRectF(box.left() - 1.0, box.top() - 1.0, box.width() / 2.0 + 1.0, box.height() + 2.0),
        14.0};
    int counted = 0;
    for (const MeshViewSampling &view : {wholeMesh(layer), westHalf}) {
        const auto geometry = layer.resultVectorGeometry(row, view.footprint, view.pixelsPerUnit);
        QVERIFY2(!geometry.arrows.empty(), qPrintable(geometry.error));
        const auto arrows = buildMeshArrows(layer, view, frame, nullptr);
        QVERIFY(arrows);
        QCOMPARE(arrows->count, int(geometry.arrows.size()));
        QVERIFY(arrows->count != counted); // the two samplings differ
        counted = arrows->count;
        const std::vector<WorldArrow> drawn = arrowsOf(*arrows);
        QCOMPARE(int(drawn.size()), arrows->count);
        for (const auto &arrow : geometry.arrows) {
            const Vec3d tip = onTheWater(frame, arrow.tip, 1.0, nullptr);
            const WorldArrow *match = arrowAt(drawn, tip, 2.0 * kFloatBudget);
            QVERIFY2(match, qPrintable(QStringLiteral("2D's arrow to (%1, %2) is not drawn")
                                           .arg(arrow.tip.x(), 0, 'f', 2)
                                           .arg(arrow.tip.y(), 0, 'f', 2)));
            const Vec3d tail = onTheWater(frame, arrow.tail, 1.0, nullptr);
            QVERIFY2((match->tail() - tail).length() <= 2.0 * kFloatBudget,
                     qPrintable(
                         QStringLiteral("tail off by %1 m").arg((match->tail() - tail).length())));
            const double width = (match->corners[0] - match->corners[1]).length();
            QVERIFY2(std::abs(width - 3.0 / view.pixelsPerUnit) <= 2.0 * kFloatBudget,
                     qPrintable(QStringLiteral("the shaft is %1 m wide, not %2")
                                    .arg(width)
                                    .arg(3.0 / view.pixelsPerUnit)));
            QCOMPARE(unpack(match->color), QColor(20, 90, 220));
        }
    }
}

void TestSceneMesh::arrowsLieOnTheWater()
{
    // P5.8b, owner 2026-12-09 ("Ride the water"): each arrow lies on the water at its level,
    // exaggerated as the water is: every corner 1 m over the bed under it through a threefold
    // relief; in water 2.5 m deep, 2.5 m over it.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    HeightField relief;
    relief.setRelief(3.0, kBaseHeight);
    for (const float depth : {1.0f, 2.5f}) {
        SWMM2DResultsLayer layer;
        auto *row = showArrows(layer, depth);
        QVERIFY(row);
        const MeshViewSampling view = wholeMesh(layer);
        const auto geometry = layer.resultVectorGeometry(row, view.footprint, view.pixelsPerUnit);
        QVERIFY(!geometry.arrows.empty());
        const auto arrows = buildMeshArrows(layer, view, frame, &relief);
        QVERIFY(arrows);
        const std::vector<WorldArrow> drawn = arrowsOf(*arrows);
        QCOMPARE(int(drawn.size()), int(geometry.arrows.size()));
        for (const auto &arrow : geometry.arrows) {
            const Vec3d tip = onTheWater(frame, arrow.tip, depth, &relief);
            const WorldArrow *match = arrowAt(drawn, tip, 2.0 * kFloatBudget);
            QVERIFY2(match, qPrintable(QStringLiteral("no arrow tip on the %1 m water at "
                                                      "(%2, %3)")
                                           .arg(depth)
                                           .arg(arrow.tip.x(), 0, 'f', 2)
                                           .arg(arrow.tip.y(), 0, 'f', 2)));
            for (const Vec3d &corner : match->corners)
                QVERIFY2(std::abs(overTheWater(frame, corner, depth, &relief)) <=
                             2.0 * kFloatBudget,
                         "a corner is off the water's level");
        }
    }
}

void TestSceneMesh::arrowsFollowTheirRow()
{
    // P5.8b: the row's Arrows display, the row and the layer each turn the arrows off; the row's
    // opacity fades them.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    auto *row = showArrows(layer);
    QVERIFY(row);
    const MeshViewSampling view = wholeMesh(layer);
    const auto build = [&] { return buildMeshArrows(layer, view, frame, nullptr); };
    const auto shown = build();
    QVERIFY(shown && shown->count > 0);

    row->vectorStyle()->setArrows(false);
    QVERIFY2(!build(), "arrows with the row's Arrows off");
    row->vectorStyle()->setArrows(true);
    row->setVisible(false);
    QVERIFY2(!build(), "arrows with the row hidden");
    row->setVisible(true);
    layer.setVisible(false);
    QVERIFY2(!build(), "arrows with the layer hidden");
    layer.setVisible(true);
    row->setOpacity(0.0);
    QVERIFY2(!build(), "arrows with the row transparent");

    row->setOpacity(0.5);
    const auto faded = build();
    QVERIFY(faded && faded->count == shown->count);
    for (const WorldArrow &arrow : arrowsOf(*faded)) {
        const QColor color = unpack(arrow.color);
        QVERIFY2(std::abs(color.alpha() - 128) <= 1 &&
                     colorDistance(color, QColor(20, 90, 220)) == 0,
                 qPrintable(QStringLiteral("a half-transparent arrow is %1 at alpha %2")
                                .arg(color.name())
                                .arg(color.alpha())));
    }
}

void TestSceneMesh::arrowsPointWithTheFlow()
{
    // P5.8b: the first frame runs east, the second north; a step turns the arrows (over the ground:
    // owner 2026-12-09, they lie on the water, which slopes with the bed).
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    QVERIFY(showArrows(layer));
    const MeshViewSampling view = wholeMesh(layer);
    for (const int time : {0, 1}) {
        layer.setCurrentTimeIndex(time);
        const auto arrows = buildMeshArrows(layer, view, frame, nullptr);
        QVERIFY(arrows && arrows->count > 0);
        for (const WorldArrow &arrow : arrowsOf(*arrows)) {
            const Vec3d up = frame.upAt(arrow.tip());
            Vec3d along = arrow.tip() - arrow.tail();
            along = (along - up * along.dot(up)).normalized();
            const Vec3d flow = time == 0 ? frame.eastAt(arrow.tip()) : frame.northAt(arrow.tip());
            QVERIFY2(along.dot(flow) > 0.999,
                     qPrintable(QStringLiteral("frame %1: an arrow points %2 off the flow")
                                    .arg(time)
                                    .arg(std::acos(std::clamp(along.dot(flow), -1.0, 1.0)) * 180.0 /
                                         M_PI)));
        }
    }
}

void TestSceneMesh::anArrowIsDrawn()
{
    // P5.8b: MeshOverlayPass draws an arrow pointing the way the water runs, in plan view (grid
    // north up) and in an orthographic view turned to heading 90 (east up the screen): its shaft
    // and head show the row's color; beside the shaft's tail, where a head pointing the other way
    // would be, the ground shows.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    auto *row = showArrows(layer);
    QVERIFY(row);
    const QColor color(20, 90, 220);
    SceneCameraModel camera;
    lookDown(camera, frame);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshOverlayPass>();
    MeshOverlayPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));

    Vec3d center;
    frame.canvasToWorld(kX0 + 15.0, kY0 + 10.0, bedAt(kX0 + 15.0, kY0 + 10.0), center);
    for (const double heading : {0.0, 90.0}) {
        // Plan keeps grid north up; Ortho turns with the heading.
        camera.setMode(heading == 0.0 ? SceneCameraModel::Mode::Plan
                                      : SceneCameraModel::Mode::Ortho);
        camera.lookAt(center, 45.0, heading, 0.0);
        const GlobeRenderer::FrameInput input = inputFor(camera);
        // The view's scale, measured: the pixels between two points 1 m apart.
        Vec3d a;
        Vec3d b;
        frame.canvasToWorld(kX0 + 15.0, kY0 + 5.0, bedAt(kX0 + 15.0, kY0 + 5.0) + 1.0, a);
        frame.canvasToWorld(kX0 + 16.0, kY0 + 5.0, bedAt(kX0 + 15.0, kY0 + 5.0) + 1.0, b);
        const QPointF pa = *camera.pixelAt(a);
        const QPointF pb = *camera.pixelAt(b);
        const double pixelsPerMeter = std::hypot(pb.x() - pa.x(), pb.y() - pa.y());
        QVERIFY(pixelsPerMeter > 1.0);
        const MeshViewSampling view{layer.m_sceneBBox.adjusted(-1.0, -1.0, 1.0, 1.0),
                                    pixelsPerMeter};
        const auto arrows = buildMeshArrows(layer, view, frame, nullptr);
        QVERIFY(arrows && arrows->count > 0);
        const auto geometry = layer.resultVectorGeometry(row, view.footprint, pixelsPerMeter);
        // The arrow over the cell at (15, 5).
        const QPointF want(kX0 + 15.0, -(kY0 + 5.0));
        const auto nearest = std::min_element(
            geometry.arrows.cbegin(), geometry.arrows.cend(), [&](const auto &p, const auto &q) {
                const QPointF dp = (p.tail + p.tip) / 2.0 - want;
                const QPointF dq = (q.tail + q.tip) / 2.0 - want;
                return QPointF::dotProduct(dp, dp) < QPointF::dotProduct(dq, dq);
            });
        QVERIFY(nearest != geometry.arrows.cend());
        const auto &arrow = *nearest;
        const QPointF axis = arrow.tip - arrow.tail;
        const double length = std::hypot(axis.x(), axis.y());
        const QPointF unit = axis / length;
        const QPointF normal(-unit.y(), unit.x());
        const double px = 1.0 / pixelsPerMeter; // scene units per pixel
        const double head = 16.0 * px;
        const auto pixel = [&](const QPointF &scene) {
            return pixelOf(camera, onTheWater(frame, scene, 1.0, nullptr));
        };
        const QPoint shaft = pixel(arrow.tail + unit * (0.5 * (length - head)));
        const QPoint inHead = pixel(arrow.tip - unit * (0.5 * head) + normal * (3.0 * px));
        const QPoint byTail = pixel(arrow.tail + unit * (0.5 * head) + normal * (3.0 * px));
        const QPoint beside =
            pixel(arrow.tail + unit * (0.5 * (length - head)) + normal * (6.0 * px));
        // The arrow runs across the screen in plan view, up or down it at heading 90.
        const QPoint onScreen = pixel(arrow.tip) - pixel(arrow.tail);
        QVERIFY2(heading == 0.0 ? std::abs(onScreen.x()) > 4 * std::abs(onScreen.y())
                                : std::abs(onScreen.y()) > 4 * std::abs(onScreen.x()),
                 qPrintable(QStringLiteral("heading %1: the arrow runs (%2, %3) px on the screen")
                                .arg(heading)
                                .arg(onScreen.x())
                                .arg(onScreen.y())));

        pass->setArrows(nullptr);
        const QImage ground = offscreen.draw(renderer, input);
        QVERIFY(!ground.isNull());
        pass->setArrows(arrows);
        const QImage image = offscreen.draw(renderer, input);
        QVERIFY(!image.isNull());
        QCOMPARE(pass->stats().arrows, arrows->count);
        image.save(outputDir() + QStringLiteral("/arrows-heading%1.png").arg(int(heading)));
        const auto shows = [&](const QPoint &at, const QColor &expected, int tolerance,
                               const char *what) {
            const QColor seen = image.pixelColor(at);
            return colorDistance(seen, expected) <= tolerance
                       ? QString()
                       : QStringLiteral("heading %1: %2 at (%3, %4) shows %5, not %6")
                             .arg(heading)
                             .arg(QLatin1String(what))
                             .arg(at.x())
                             .arg(at.y())
                             .arg(seen.name(), expected.name());
        };
        for (const QString &failure :
             {shows(shaft, color, 8, "the shaft"), shows(inHead, color, 8, "the head"),
              shows(byTail, ground.pixelColor(byTail), 2, "beside the tail"),
              shows(beside, ground.pixelColor(beside), 2, "beside the shaft")})
            QVERIFY2(failure.isEmpty(), qPrintable(failure));
    }
    pass->setArrows(nullptr);
    const QImage cleared = offscreen.draw(renderer, inputFor(camera));
    QCOMPARE(pass->stats().arrows, 0);
    QVERIFY(!cleared.isNull());
    renderer.release();
}

void TestSceneMesh::theWaterFromTheTopologyIsTheLayers()
{
    // Scalability S5e (2026-12-13): the geometry's job builds the water from the topology it read
    // (the layer's own scene, beds and display triangles), its vertices placed across the pool a
    // range at a time, each range on a frame of its own (a frame's PROJ objects are per thread):
    // the very surface the layer's arrays give on the view's frame, whatever the ranges.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    HeightField relief;
    relief.setRelief(3.0, 7.5);
    SWMM2DResultsLayer layer;
    QVERIFY(showArrows(layer));
    const auto fromLayer = buildWaterSnapshot(layer, frame, &relief);
    QVERIFY(fromLayer && !fromLayer->chunks.empty());
    QCOMPARE(fromLayer->heightScale, 3.0);
    const MeshTopology topology = meshTopology(layer);
    const auto whole = buildWaterSnapshot(topology, layer.geomRevision(), frame, &relief);
    QVERIFY2(whole && sameWater(*whole, *fromLayer),
             "the topology's water on the view's frame is not the layer's");
    for (const int range : {1, 2, 3, 5, 1 << 18}) {
        const auto split =
            buildWaterSnapshot(topology, layer.geomRevision(), frame, &relief, &srs, range);
        QVERIFY2(split && sameWater(*split, *fromLayer),
                 qPrintable(QStringLiteral("placed %1 vertices at a time, the water is not the "
                                           "layer's")
                                .arg(range)));
    }
}

void TestSceneMesh::aLargeWaterPlacedInPartsIsTheSerialOne()
{
    // S5e (2026-12-13): the parts are placed by the calling thread and by pool threads it lends
    // them to, and the chunks are filed only once every part is placed. A few vertices are placed
    // before anyone reads them; tens of thousands in two or three parts take as long as each other,
    // and the filing, faster than the placing, would overtake a part still being placed. In both
    // triangle orders, so that whichever part a pool thread places is read first.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    HeightField relief;
    relief.setRelief(3.0, 7.5);
    SWMM2DResultsLayer layer;
    QVERIFY(showArrows(layer));
    const MeshTopology tile = meshTopology(layer);
    QVERIFY(!tile.scene.isEmpty() && !tile.triangles.empty());
    double minX = std::numeric_limits<double>::infinity(), maxX = -minX;
    double minY = minX, maxY = -minX;
    for (const QPointF &p : tile.scene) {
        minX = std::min(minX, p.x());
        maxX = std::max(maxX, p.x());
        minY = std::min(minY, p.y());
        maxY = std::max(maxY, p.y());
    }
    const double dx = 1.5 * (maxX - minX);
    const double dy = 1.5 * (maxY - minY);
    MeshTopology large;
    constexpr int kTiles = 80; // 80 x 80 copies of the fixture's cells
    for (int i = 0; i < kTiles; ++i)
        for (int j = 0; j < kTiles; ++j) {
            const int base = large.scene.size();
            for (const QPointF &p : tile.scene)
                large.scene.append(p + QPointF(i * dx, j * dy));
            large.bed.insert(large.bed.end(), tile.bed.begin(), tile.bed.end());
            for (const auto &tri : tile.triangles)
                large.triangles.push_back({tri[0] + base, tri[1] + base, tri[2] + base});
        }
    const int vertices = large.scene.size();
    QVERIFY(vertices > 30000);
    for (const bool reversed : {false, true}) {
        if (reversed)
            std::reverse(large.triangles.begin(), large.triangles.end());
        const auto serial = buildWaterSnapshot(large, 7, frame, &relief);
        QVERIFY(serial && !serial->chunks.empty());
        for (const int parts : {2, 3})
            for (int round = 0; round < 3; ++round) {
                const auto split = buildWaterSnapshot(large, 7, frame, &relief, &srs,
                                                      (vertices + parts - 1) / parts);
                QVERIFY2(split && sameWater(*split, *serial),
                         qPrintable(QStringLiteral("placed in %1 parts (triangles %2, round %3), "
                                                   "the water is not the serial one")
                                        .arg(parts)
                                        .arg(reversed ? "reversed" : "in order")
                                        .arg(round)));
            }
    }
}

void TestSceneMesh::theCellsSitOnTheTerrainAndTheWaterAtItsLevel()
{
    // Owner 2026-12-08 ("the mesh should be rendered on the surface of the terrain irrespective of
    // the z elevation", option 1): with a terrain, every vertex stands on the displayed terrain
    // under it, whatever its bed (20-24.5 m here, the terrain 120 m and up, exaggerated twice
    // about 100 m): the cells and edges, the vertex markers. Owner 2026-12-09 ("3d water surface
    // must be at correct elevations", "Ride the water"): the water's base stays at its bed
    // through the relief in every placement (the shader raises it by depth x exaggeration), and
    // each arrow's corners the depth over the bed under them, as the water: far under the
    // terrain here, which hides them.
    constexpr double kExaggeration = 2.0;
    constexpr float kDepth = 1.5f;
    constexpr double kTolerance = 0.02;
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    RampHeights ramp;
    HeightField relief;
    relief.setProvider(&ramp);
    relief.setMeshPlacement(MeshPlacement::Draped); // a terrain's default placement
    relief.setRelief(kExaggeration, 100.0);
    QVERIFY(relief.hasTerrain());
    const auto terrainUnder = [&](const Vec3d &world) {
        const GeoPoint g = GeoFrame::geodeticFromEcef(world);
        return relief.heightAt(g.lon, g.lat);
    };
    const auto heightOf = [](const Vec3d &world) {
        return GeoFrame::geodeticFromEcef(world).height;
    };
    SWMM2DResultsLayer layer;
    auto *row = showArrows(layer, kDepth);
    QVERIFY(row);
    QVERIFY(showVertices(layer));

    // The cells and their edges: one geometry.
    const auto mesh = buildMeshSnapshot(layer, frame, &relief);
    QVERIFY(mesh);
    double lowest = INFINITY;
    double highest = -INFINITY;
    double sum = 0.0;
    int n = 0;
    for (const MeshChunk &chunk : mesh->chunks)
        for (const MeshVertex &vertex : chunk.vertices) {
            const Vec3d world =
                chunk.anchor + Vec3d(vertex.position[0], vertex.position[1], vertex.position[2]);
            const double terrain = terrainUnder(world);
            QVERIFY2(std::abs(heightOf(world) - terrain) <= kTolerance,
                     qPrintable(QStringLiteral("a cell corner at %1 m, the terrain under it %2 m")
                                    .arg(heightOf(world), 0, 'f', 3)
                                    .arg(terrain, 0, 'f', 3)));
            lowest = std::min(lowest, terrain);
            highest = std::max(highest, terrain);
            sum += terrain;
            ++n;
        }
    QVERIFY2(highest - lowest > 1.0, "the terrain under the mesh is flat: the test shows nothing");
    QVERIFY2(
        std::abs(mesh->meanHeight - sum / n) < 5.0,
        qPrintable(
            QStringLiteral("mean height %1, the terrain's %2").arg(mesh->meanHeight).arg(sum / n)));

    // The water's base: its bed through the relief, whatever the placement.
    const std::vector<double> &beds = layer.vertexBedElevations();
    for (const MeshPlacement placement : {MeshPlacement::Draped, MeshPlacement::AtBed}) {
        relief.setMeshPlacement(placement);
        const auto water = buildWaterSnapshot(layer, frame, &relief);
        QVERIFY(water);
        QCOMPARE(water->heightScale, kExaggeration);
        int waterCorners = 0;
        for (const WaterChunk &chunk : water->chunks)
            for (const WaterVertex &vertex : chunk.vertices) {
                const Vec3d world = chunk.anchor + Vec3d(vertex.position[0], vertex.position[1],
                                                         vertex.position[2]);
                const double expected = relief.relief(beds[std::size_t(vertex.vertex)]);
                QVERIFY2(std::abs(heightOf(world) - expected) <= kTolerance,
                         qPrintable(QStringLiteral("placement %1: a water corner at %2 m, its bed "
                                                   "through the relief %3 m")
                                        .arg(int(placement))
                                        .arg(heightOf(world), 0, 'f', 3)
                                        .arg(expected, 0, 'f', 3)));
                QVERIFY2(terrainUnder(world) - heightOf(world) > 100.0,
                         "a water corner is not far under the terrain: the test shows nothing");
                ++waterCorners;
            }
        QVERIFY(waterCorners > 0);
    }
    relief.setMeshPlacement(MeshPlacement::Draped);

    // The vertex markers.
    const auto markers = buildMeshVertices(&layer, nullptr, 1.0, wholeMesh(layer), frame, &relief);
    QVERIFY(markers);
    QCOMPARE(markers->count, 11);
    for (const MeshMarkerChunk &chunk : markers->chunks)
        for (const NetworkMarker &marker : chunk.markers) {
            const Vec3d world =
                chunk.anchor + Vec3d(marker.position[0], marker.position[1], marker.position[2]);
            QVERIFY2(std::abs(heightOf(world) - terrainUnder(world)) <= kTolerance,
                     "a vertex marker is off the terrain");
        }

    // The arrows: each corner on the water at its level, the depth over the bed under it.
    const MeshViewSampling view = wholeMesh(layer);
    const auto geometry = layer.resultVectorGeometry(row, view.footprint, view.pixelsPerUnit);
    QVERIFY(!geometry.arrows.empty());
    const auto arrows = buildMeshArrows(layer, view, frame, &relief);
    QVERIFY(arrows);
    const std::vector<WorldArrow> drawn = arrowsOf(*arrows);
    QCOMPARE(int(drawn.size()), int(geometry.arrows.size()));
    for (const WorldArrow &arrow : drawn)
        for (const Vec3d &corner : arrow.corners) {
            const double off = overTheWater(frame, corner, kDepth, &relief);
            QVERIFY2(std::abs(off) <= kTolerance,
                     qPrintable(QStringLiteral("an arrow corner %1 m off the water's level")
                                    .arg(off, 0, 'f', 3)));
        }
}

void TestSceneMesh::thePickMeetsTheDrapedMesh()
{
    // Owner 2026-12-08 (option 1): the pick iterates on the heights the cells are drawn at. A
    // terrain at 27 m stands 2.5-7 m over the beds; from 60 degrees off straight down a ray
    // through a point 1 m inside a cell's edge that faces away from the eye, re-intersected at
    // the cell's bed, lands 4-12 m further on, in the next cell. Both headings, a point on
    // each side of the middle row's edge.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    PlateauHeights plateau(27.0f);
    HeightField relief;
    relief.setProvider(&plateau);
    relief.setMeshPlacement(MeshPlacement::Draped); // a terrain's default placement
    QVERIFY(relief.hasTerrain());
    SWMM2DResultsLayer layer;
    layer.setSource(squaresPlusQuad());
    const auto mesh = buildMeshSnapshot(layer, frame, &relief);
    QVERIFY(mesh);
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(SceneCameraModel::Mode::Perspective);
    for (const double heading : {0.0, 180.0})
        for (const QPointF &at : {QPointF(kX0 + 2.0, kY0 + 9.0), QPointF(kX0 + 2.0, kY0 + 11.0)}) {
            const int expected = layer.pickCellAt(QPointF(at.x(), -at.y()));
            QVERIFY(expected >= 0);
            Vec3d target;
            QVERIFY(frame.canvasToWorld(at.x(), at.y(), 27.0, target));
            camera.lookAt(target, 40.0, heading, 60.0);
            const std::optional<QPointF> pixel = camera.view().pixelAt(target);
            QVERIFY(pixel);
            const std::optional<MeshPick> pick =
                pickMeshCell(layer, camera.view(), *pixel, frame, &relief, mesh->meanHeight);
            QVERIFY2(pick, "the pick names nothing over the draped mesh");
            QVERIFY2(pick->cell == expected,
                     qPrintable(QStringLiteral("heading %1, (%2, %3): cell %4, not %5")
                                    .arg(heading)
                                    .arg(at.x() - kX0)
                                    .arg(at.y() - kY0)
                                    .arg(pick->cell)
                                    .arg(expected)));
        }
}

void TestSceneMesh::theDrapedCellsCoverTheirTerrain()
{
    // Owner 2026-12-08 (option 1, D5): the cells stand at the terrain's own heights, so on flat
    // ground the two meet in one plane; the cells take a depth bias toward the eye and cover the
    // terrain at every point inside the mesh (no terrain mask here: no imagery), in plan, in a
    // tilted orthographic view and in a tilted perspective.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    constexpr float kTerrain = 27.0f;
    PlateauHeights plateau(kTerrain);
    HeightField relief;
    relief.setProvider(&plateau);
    relief.setMeshPlacement(MeshPlacement::Draped); // a terrain's default placement
    QVERIFY(relief.hasTerrain());
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    const auto colors = buildMeshColors(layer);
    QVERIFY(colors);
    const QColor cellColor = unpack(colors->colors[0]);
    for (int c = 1; c < 9; ++c)
        QCOMPARE(colors->colors[std::size_t(c)], colors->colors[0]);
    const auto mesh = buildMeshSnapshot(layer, frame, &relief);
    QVERIFY(mesh);
    QVERIFY(std::abs(mesh->meanHeight - kTerrain) < 0.01);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    Vec3d center;
    QVERIFY(frame.canvasToWorld(kX0 + 15.0, kY0 + 10.0, kTerrain, center));

    struct View {
        const char *name;
        SceneCameraModel::Mode mode;
        double heading;
        double tilt;
    };
    for (const View &v : {View{"plan", SceneCameraModel::Mode::Plan, 0.0, 0.0},
                          View{"ortho", SceneCameraModel::Mode::Ortho, 30.0, 60.0},
                          View{"perspective", SceneCameraModel::Mode::Perspective, 30.0, 60.0}}) {
        SceneCameraModel camera;
        camera.setFrame(&frame);
        camera.setViewportSize({400, 300});
        camera.setMode(v.mode);
        camera.lookAt(center, 45.0, v.heading, v.tilt);
        const GlobeRenderer::FrameInput input = inputFor(camera);
        GlobeRenderer plain;
        plain.setHeightProvider(&plateau);
        const QImage ground = offscreen.draw(plain, input);
        QVERIFY(!ground.isNull());
        plain.release();
        GlobeRenderer renderer;
        renderer.setHeightProvider(&plateau);
        auto ownedPass = std::make_unique<MeshPass>();
        MeshPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setMesh(mesh);
        pass->setColors(colors);
        pass->setEdgeStyle(0.0, Qt::transparent);
        const QImage image = offscreen.draw(renderer, input);
        QVERIFY(!image.isNull());
        renderer.release();
        const QString name = QLatin1String(v.name);
        ground.save(outputDir() + QStringLiteral("/drape-cover-%1-terrain.png").arg(name));
        image.save(outputDir() + QStringLiteral("/drape-cover-%1.png").arg(name));
        const QPoint middle = pixelOf(camera, center);
        QVERIFY(ground.rect().contains(middle));
        QVERIFY2(colorDistance(ground.pixelColor(middle), cellColor) > 20,
                 "the cells' color matches the terrain");

        // Every point at least 0.75 m inside the mesh's edge (the 20 x 20 m grid and the quad
        // east of its south half), every half meter.
        int samples = 0;
        int lost = 0;
        QString first;
        for (double dy = 0.75; dy <= 19.25; dy += 0.5)
            for (double dx = 0.75; dx <= 29.25; dx += 0.5) {
                if (dx > 19.25 && dy > 9.25)
                    continue; // north of the quad: no mesh
                Vec3d world;
                QVERIFY(frame.canvasToWorld(kX0 + dx, kY0 + dy, kTerrain, world));
                const QPoint pixel = pixelOf(camera, world);
                if (!image.rect().contains(pixel))
                    continue;
                ++samples;
                const QColor expected = over(cellColor, ground.pixelColor(pixel));
                if (colorDistance(image.pixelColor(pixel), expected) > 8) {
                    if (lost++ == 0)
                        first = QStringLiteral("(%1, %2) at %3,%4: %5, expected %6")
                                    .arg(dx)
                                    .arg(dy)
                                    .arg(pixel.x())
                                    .arg(pixel.y())
                                    .arg(image.pixelColor(pixel).name(), expected.name());
                }
            }
        QVERIFY2(samples > 1000,
                 qPrintable(QStringLiteral("%1: %2 samples in view").arg(name).arg(samples)));
        QVERIFY2(lost == 0, qPrintable(QStringLiteral("%1: the terrain shows at %2 of %3 points, "
                                                      "first %4")
                                           .arg(name)
                                           .arg(lost)
                                           .arg(samples)
                                           .arg(first)));
    }
}

void TestSceneMesh::arrowsStayOverTheCells()
{
    // Owner 2026-12-08 (D5): the cells' depth bias does not reach the arrows on them. On 2 mm of
    // water (the row set to draw from 1 mm) over cells at their beds (20-24.5 m), a flat terrain
    // under them (15 m), seen in an orthographic view tilted 60 degrees
    // (where the bias is taken over a share of the depth range), the shaft of the arrow over each
    // cell shows the arrow's color. (The arrows ride the water at its level, owner 2026-12-09: a
    // terrain over the beds hides them, and cells draped on it would lie over them.)
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    constexpr float kTerrain = 15.0f;
    constexpr float kDepth = 0.002f;
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    PlateauHeights plateau(kTerrain);
    HeightField relief;
    relief.setProvider(&plateau);
    QVERIFY(relief.hasTerrain());
    relief.setMeshPlacement(MeshPlacement::AtBed);
    SWMM2DResultsLayer layer;
    auto *row = showArrows(layer, kDepth);
    QVERIFY(row);
    row->vectorStyle()->setDryDepthCutoff(0.001);
    const QColor color(20, 90, 220);
    const auto colors = buildMeshColors(layer);
    QVERIFY(colors);
    QVERIFY2(colorDistance(unpack(colors->colors[0]), color) > 40,
             "the cells' color matches the arrows'");
    const auto mesh = buildMeshSnapshot(layer, frame, &relief);
    QVERIFY(mesh);

    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(SceneCameraModel::Mode::Ortho);
    Vec3d center;
    const double centerBed = bedAt(kX0 + 15.0, kY0 + 10.0);
    QVERIFY(frame.canvasToWorld(kX0 + 15.0, kY0 + 10.0, centerBed, center));
    camera.lookAt(center, 45.0, 0.0, 60.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    // The view's scale east-west (the arrows run east): the pixels between two points 1 m apart.
    Vec3d a;
    Vec3d b;
    QVERIFY(frame.canvasToWorld(kX0 + 15.0, kY0 + 10.0, centerBed, a));
    QVERIFY(frame.canvasToWorld(kX0 + 16.0, kY0 + 10.0, centerBed, b));
    const QPointF pa = *camera.pixelAt(a);
    const QPointF pb = *camera.pixelAt(b);
    const double pixelsPerMeter = std::hypot(pb.x() - pa.x(), pb.y() - pa.y());
    QVERIFY(pixelsPerMeter > 1.0);
    const MeshViewSampling view{layer.m_sceneBBox.adjusted(-1.0, -1.0, 1.0, 1.0), pixelsPerMeter};
    const auto arrows = buildMeshArrows(layer, view, frame, &relief);
    QVERIFY(arrows && arrows->count > 0);
    const auto geometry = layer.resultVectorGeometry(row, view.footprint, pixelsPerMeter);
    QVERIFY(!geometry.arrows.empty());

    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    auto ownedCells = std::make_unique<MeshPass>();
    MeshPass *cells = ownedCells.get();
    renderer.addPass(std::move(ownedCells));
    auto ownedOverlay = std::make_unique<MeshOverlayPass>();
    MeshOverlayPass *overlay = ownedOverlay.get();
    renderer.addPass(std::move(ownedOverlay));
    cells->setMesh(mesh);
    cells->setColors(colors);
    cells->setEdgeStyle(0.0, Qt::transparent);
    overlay->setArrows(arrows);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    const QImage image = offscreen.draw(renderer, input);
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/drape-arrows-ortho.png"));
    QCOMPARE(overlay->stats().arrows, arrows->count);

    int shafts = 0;
    for (const auto &arrow : geometry.arrows) {
        const QPointF axis = arrow.tip - arrow.tail;
        const double length = std::hypot(axis.x(), axis.y());
        if (length <= 0.0)
            continue;
        const double head = 16.0 / pixelsPerMeter;
        const QPointF shaft = arrow.tail + axis / length * (0.5 * (length - head));
        Vec3d world;
        QVERIFY(frame.canvasToWorld(shaft.x(), -shaft.y(), bedAt(shaft.x(), -shaft.y()) + kDepth,
                                    world));
        const QPoint pixel = pixelOf(camera, world);
        if (!image.rect().contains(pixel))
            continue;
        ++shafts;
        QVERIFY2(colorDistance(image.pixelColor(pixel), color) <= 8,
                 qPrintable(QStringLiteral("the shaft at (%1, %2) shows %3, not the arrow's %4")
                                .arg(shaft.x() - kX0)
                                .arg(-shaft.y() - kY0)
                                .arg(image.pixelColor(pixel).name(), color.name())));
    }
    QVERIFY(shafts > 0);
    renderer.release();
}

namespace
{

/*! \brief P5.8c: the scene point (y down) \p meters east of the small mesh's west edge, 5 m north
 *         of its south edge: inside cells 0 to 3 and the quad, on no cell's edge for x + 0.5. */
QPointF alongTheMesh(double meters)
{
    return QPointF(kX0 + meters, -(kY0 + 5.0));
}

/*!
 * \brief P5.8c: a hand-made particle frame. Each history is one particle's samples, \p step
 *        seconds apart, the last at its age; each sample in the cell under it at 1 m/s. The
 *        particles live 60 s; the clock is at 10 s.
 */
std::shared_ptr<OpenSWMM::Render::FlowParticleFrame>
particleFrame(const SWMM2DResultsLayer &layer, const std::vector<std::vector<QPointF>> &histories,
              double step)
{
    auto frame = std::make_shared<OpenSWMM::Render::FlowParticleFrame>();
    quint64 id = 0;
    for (const std::vector<QPointF> &history : histories) {
        OpenSWMM::Render::FlowParticle particle;
        particle.id = ++id;
        for (std::size_t i = 0; i < history.size(); ++i) {
            OpenSWMM::Render::FlowParticleSample sample;
            sample.position = history[i];
            sample.age = step * double(i);
            sample.cell = layer.pickCellAt(history[i]);
            sample.speed = 1.0f;
            particle.history.push_back(sample);
        }
        particle.position = history.back();
        particle.cell = layer.pickCellAt(history.back());
        particle.age = particle.previousAge = step * double(history.size() - 1);
        particle.lifetime = 60.0;
        frame->particles.push_back(std::move(particle));
    }
    frame->clock = frame->previousClock = 10.0;
    return frame;
}

/*! \brief \p count samples 1 m apart running east from 2.5 m. */
std::vector<QPointF> eastward(int count, double spacing = 1.0)
{
    std::vector<QPointF> out;
    for (int i = 0; i < count; ++i)
        out.push_back(alongTheMesh(2.5 + spacing * i));
    return out;
}

/*! \brief A streak style: opaque red-orange, 4 px wide to a 6 px head, a 3 s trail. */
void styleStreaks(OpenSWMM::Render::FlowStreakStyle &style)
{
    style.setColor(QColor(255, 60, 20));
    style.setWidthPx(4.0);
    style.setHeadWidthPx(6.0);
    style.setTrailDurationSeconds(3.0);
    style.setColorByMagnitude(false);
}

/*! \brief One piece of a snapshot in the world. */
struct WorldPiece {
    Vec3d a;
    Vec3d b;
    QColor colorA;
    QColor colorB;
    float widthA = 0.0f;
    float widthB = 0.0f;
};

std::vector<WorldPiece> piecesOf(const MeshStreaksSnapshot &streaks)
{
    std::vector<WorldPiece> out;
    for (const MeshStreakChunk &chunk : streaks.chunks)
        for (const MeshStreakPiece &p : chunk.pieces)
            out.push_back({chunk.anchor + Vec3d(p.a[0], p.a[1], p.a[2]),
                           chunk.anchor + Vec3d(p.b[0], p.b[1], p.b[2]), unpack(p.colorA),
                           unpack(p.colorB), p.widthA, p.widthB});
    return out;
}

/*!
 * \brief Owner 2026-12-09: where a trail point is drawn: on the water surface where the water
 *        draws it (\p levels given, the display triangle's three corners wet and their depth
 *        there at least \p minimumDepth), at its level ("Ride the water": the bed through
 *        \p relief plus the depth, exaggerated alike, whatever the mesh's placement); else on the
 *        mesh as drawn (the bed through \p relief), each interpolated across the display triangle
 *        under it; while the mesh lies on the ground (the mesh drape), the ground under the point
 *        itself in the mesh's place.
 */
Vec3d onTheSurfaceAt(const SWMM2DResultsLayer &layer, const GeoFrame &frame, const QPointF &scene,
                     const HeightField *relief, const WaterLevelsSnapshot *levels = nullptr,
                     double minimumDepth = 0.05)
{
    const int cell = layer.pickCellAt(scene);
    const std::vector<int> &range = layer.cellTriRange();
    double height = std::numeric_limits<double>::quiet_NaN();
    for (int t = range[std::size_t(cell)]; t < range[std::size_t(cell) + 1]; ++t) {
        const std::array<int, 3> &tri = layer.triVertexIndices()[std::size_t(t)];
        const QPointF a = layer.m_sceneVerts[tri[0]];
        const QPointF b = layer.m_sceneVerts[tri[1]];
        const QPointF c = layer.m_sceneVerts[tri[2]];
        const double area = (b.x() - a.x()) * (c.y() - a.y()) - (c.x() - a.x()) * (b.y() - a.y());
        const double l1 =
            ((scene.x() - a.x()) * (c.y() - a.y()) - (c.x() - a.x()) * (scene.y() - a.y())) / area;
        const double l2 =
            ((b.x() - a.x()) * (scene.y() - a.y()) - (scene.x() - a.x()) * (b.y() - a.y())) / area;
        const std::array<double, 3> l = {1.0 - l1 - l2, l1, l2};
        if (std::min({l[0], l[1], l[2]}) < -1e-9)
            continue;
        double base = 0.0;
        double beds = 0.0;
        double depth = 0.0;
        bool wet = levels != nullptr;
        for (int k = 0; k < 3; ++k) {
            const int v = tri[std::size_t(k)];
            const double bed = layer.vertexBedElevations()[std::size_t(v)];
            base +=
                l[std::size_t(k)] * meshDisplayedHeight(layer.m_sceneVerts[v], bed, frame, relief);
            beds += l[std::size_t(k)] * (relief ? relief->relief(bed) : bed);
            if (levels) {
                wet = wet && levels->texels[std::size_t(4 * v + 3)] > 0.5f;
                depth += l[std::size_t(k)] * levels->texels[std::size_t(4 * v)];
            }
        }
        double lon = 0.0;
        double lat = 0.0;
        if (wet && depth >= minimumDepth)
            height = beds + depth * (relief ? relief->exaggeration() : 1.0);
        else if (relief && relief->meshOnGround() && frame.isGlobe() &&
                 frame.canvasToGeodetic(scene.x(), -scene.y(), lon, lat))
            height = relief->heightAt(lon, lat);
        else
            height = base;
        break;
    }
    Vec3d world;
    frame.canvasToWorld(scene.x(), -scene.y(), height, world);
    return world;
}

/*! \brief The pieces of \p streaks joined tail to head into one trail; empty when they are not
 *         one chain. */
std::vector<WorldPiece> oneTrail(const MeshStreaksSnapshot &streaks)
{
    std::vector<WorldPiece> pieces = piecesOf(streaks);
    for (std::size_t i = 1; i < pieces.size(); ++i)
        if ((pieces[i].a - pieces[i - 1].b).length() > 2.0 * kFloatBudget)
            return {};
    return pieces;
}

} // namespace

void TestSceneMesh::streaksFollowTheParticles()
{
    // P5.8c: a particle's trail as 2D draws it (paintStreakFrame_): its history from tail to
    // head, running east as the particle did, each end on what is drawn under it (no water
    // drawn: the mesh's bed, through a threefold relief too), its alpha rising
    // from the tail (the trail's share there) to the head, its width from the body's to the
    // head's, in the style's color.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    QVERIFY(showArrows(layer));
    OpenSWMM::Render::FlowStreakStyle style;
    styleStreaks(style);
    const std::vector<QPointF> history = eastward(25); // ages 0 to 2.4 s
    const MeshStreakInput input{particleFrame(layer, {history}, 0.1), &style, 1.0, 1.0};
    HeightField threefold;
    threefold.setRelief(3.0, kBaseHeight);
    for (const HeightField *relief : {static_cast<const HeightField *>(nullptr),
                                      static_cast<const HeightField *>(&threefold)}) {
        const auto streaks = buildMeshStreaks(layer, {input}, wholeMesh(layer), frame, relief);
        QVERIFY(streaks);
        QCOMPARE(streaks->trails, 1);
        QCOMPARE(streaks->pieces, 24);
        const std::vector<WorldPiece> trail = oneTrail(*streaks);
        QCOMPARE(int(trail.size()), 24);
        for (int i = 0; i < 24; ++i) {
            const WorldPiece &piece = trail[std::size_t(i)];
            const Vec3d a = onTheSurfaceAt(layer, frame, history[std::size_t(i)], relief);
            const Vec3d b = onTheSurfaceAt(layer, frame, history[std::size_t(i + 1)], relief);
            QVERIFY2((piece.a - a).length() <= 2.0 * kFloatBudget &&
                         (piece.b - b).length() <= 2.0 * kFloatBudget,
                     qPrintable(QStringLiteral("piece %1 is %2 and %3 m off the surface")
                                    .arg(i)
                                    .arg((piece.a - a).length())
                                    .arg((piece.b - b).length())));
            // Along the flow: east, as the particle ran (seen from above: the bed climbs east).
            const Vec3d up = frame.upAt(piece.a);
            const Vec3d along = (piece.b - piece.a) - up * (piece.b - piece.a).dot(up);
            QVERIFY(along.dot(frame.eastAt(piece.a)) > 0.99 * along.length());
            // The fade: the share of the trail behind each end, 2.4 s of 3 s at the oldest.
            const double fractionA = 1.0 - (2.4 - 0.1 * i) / 3.0;
            const double fractionB = 1.0 - (2.4 - 0.1 * (i + 1)) / 3.0;
            QVERIFY2(std::abs(piece.colorA.alpha() - 255.0 * fractionA) <= 1.5 &&
                         std::abs(piece.colorB.alpha() - 255.0 * fractionB) <= 1.5,
                     qPrintable(QStringLiteral("piece %1's alphas %2 and %3, not %4 and %5")
                                    .arg(i)
                                    .arg(piece.colorA.alpha())
                                    .arg(piece.colorB.alpha())
                                    .arg(255.0 * fractionA)
                                    .arg(255.0 * fractionB)));
            QCOMPARE(piece.colorA.rgb(), QColor(255, 60, 20).rgb());
            QCOMPARE(piece.colorB.rgb(), QColor(255, 60, 20).rgb());
            QVERIFY(std::abs(piece.widthA - style.widthAtFraction(fractionA)) < 1e-4);
            QVERIFY(std::abs(piece.widthB - style.widthAtFraction(fractionB)) < 1e-4);
        }
        QVERIFY(std::abs(trail.back().widthB - 6.0f) < 1e-4); // the head's width
    }
    // Nothing to draw: no snapshot.
    QVERIFY(!buildMeshStreaks(layer, {}, wholeMesh(layer), frame, nullptr));
}

void TestSceneMesh::streaksKeepTheirWindow()
{
    // P5.8c: a trail shows its last trailDurationSeconds only, from a point between two samples
    // when the window starts between them, at a share of 0 there; a long history is thinned to
    // at most kMaxStreakPieces pieces, its tail and head kept.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    QVERIFY(showArrows(layer));
    OpenSWMM::Render::FlowStreakStyle style;
    styleStreaks(style);
    style.setTrailDurationSeconds(0.55); // from age 1.85: halfway between 20.5 m and 21.5 m
    const std::vector<QPointF> history = eastward(25);
    {
        const MeshStreakInput input{particleFrame(layer, {history}, 0.1), &style, 1.0, 1.0};
        const auto streaks = buildMeshStreaks(layer, {input}, wholeMesh(layer), frame, nullptr);
        QVERIFY(streaks);
        const std::vector<WorldPiece> trail = oneTrail(*streaks);
        QCOMPARE(int(trail.size()), 6);
        const Vec3d tail = onTheSurfaceAt(layer, frame, alongTheMesh(21.0), nullptr);
        QVERIFY2((trail.front().a - tail).length() <= 0.01,
                 qPrintable(QStringLiteral("the tail is %1 m from 21 m")
                                .arg((trail.front().a - tail).length())));
        QVERIFY(trail.front().colorA.alpha() <= 1);
        const Vec3d head = onTheSurfaceAt(layer, frame, history.back(), nullptr);
        QVERIFY((trail.back().b - head).length() <= 2.0 * kFloatBudget);
        QCOMPARE(trail.back().colorB.alpha(), 255);
    }
    // 200 samples 0.12 m apart: thinned, the ends kept.
    style.setTrailDurationSeconds(3.0);
    const std::vector<QPointF> dense = eastward(200, 0.12);
    const MeshStreakInput input{particleFrame(layer, {dense}, 0.01), &style, 1.0, 1.0};
    const auto streaks = buildMeshStreaks(layer, {input}, wholeMesh(layer), frame, nullptr);
    QVERIFY(streaks);
    const std::vector<WorldPiece> trail = oneTrail(*streaks);
    QVERIFY2(!trail.empty() && int(trail.size()) <= kMaxStreakPieces,
             qPrintable(QStringLiteral("%1 pieces").arg(trail.size())));
    QVERIFY(int(trail.size()) >= kMaxStreakPieces / 2);
    QVERIFY((trail.front().a - onTheSurfaceAt(layer, frame, dense.front(), nullptr)).length() <=
            2.0 * kFloatBudget);
    QVERIFY((trail.back().b - onTheSurfaceAt(layer, frame, dense.back(), nullptr)).length() <=
            2.0 * kFloatBudget);
}

void TestSceneMesh::streaksFadeAsTheirParticles()
{
    // P5.8c: as 2D's: the input's opacity (the row's times its reveal fade) and a particle's
    // retirement fade scale every alpha; a particle newer than its fade fades in; with
    // colorByMagnitude the trail takes the speed palette's color at its head's speed. A trail
    // shorter than 2 px on the screen is not drawn.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    QVERIFY(showArrows(layer));
    OpenSWMM::Render::FlowStreakStyle style;
    styleStreaks(style);
    const std::vector<QPointF> history = eastward(25);
    const auto headAlpha = [&](const MeshStreakInput &input, const MeshViewSampling &view) {
        const auto streaks = buildMeshStreaks(layer, {input}, view, frame, nullptr);
        const std::vector<WorldPiece> trail =
            streaks ? oneTrail(*streaks) : std::vector<WorldPiece>{};
        return trail.empty() ? -1 : trail.back().colorB.alpha();
    };
    const auto frameOf = [&] { return particleFrame(layer, {history}, 0.1); };
    QCOMPARE(headAlpha({frameOf(), &style, 1.0, 1.0}, wholeMesh(layer)), 255);
    // The input's opacity.
    QVERIFY(std::abs(headAlpha({frameOf(), &style, 0.5, 1.0}, wholeMesh(layer)) - 128) <= 1);
    // Retired half a fade ago: 1 - smoothstep(0.5) = 0.5.
    {
        auto retired = frameOf();
        for (auto &particle : retired->particles)
            particle.stoppedAt = retired->clock - 0.5 * style.lifetimeFadeSeconds();
        QVERIFY(std::abs(headAlpha({retired, &style, 1.0, 1.0}, wholeMesh(layer)) - 128) <= 1);
    }
    // Born a quarter of the fade ago: smoothstep(0.25) = 0.15625.
    {
        auto newborn = frameOf();
        for (auto &particle : newborn->particles)
            particle.age = particle.previousAge = 0.25 * style.lifetimeFadeSeconds();
        const int alpha = headAlpha({newborn, &style, 1.0, 1.0}, wholeMesh(layer));
        QVERIFY2(std::abs(alpha - 255.0 * 0.15625) <= 1.5, qPrintable(QString::number(alpha)));
    }
    // Under 2 px across at a hundredth of a pixel per meter (24 m): none.
    QCOMPARE(headAlpha({frameOf(), &style, 1.0, 1.0}, wholeMesh(layer, 0.01)), -1);
    // The speed palette.
    style.setColorByMagnitude(true);
    const auto streaks =
        buildMeshStreaks(layer, {{frameOf(), &style, 1.0, 1.0}}, wholeMesh(layer), frame, nullptr);
    QVERIFY(streaks);
    const std::vector<WorldPiece> trail = oneTrail(*streaks);
    QVERIFY(!trail.empty());
    QCOMPARE(trail.back().colorB.rgb(), style.colorForSpeed(1.0).rgb());
    QVERIFY(style.colorForSpeed(1.0).rgb() != QColor(255, 60, 20).rgb());
}

void TestSceneMesh::streaksLieOnTheWaterOrTheTerrain()
{
    // Owner 2026-12-09 ("the streaks appear to be hovering over the terrain. They need to be
    // rendered over the terrain except in places with 3D depth surface in which case they need to
    // be aligned with that surface"): where the water row draws the water, a trail lies on its
    // surface as mesh_water.vert raises it (each corner's depth over the draped mesh, 1 m deep
    // here, three times through the relief); where it does not (the row hidden, or the water
    // shallower than the row's minimum depth), on the mesh under it. Never dropped.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    HeightField relief;
    relief.setRelief(3.0, kBaseHeight);
    SWMM2DResultsLayer layer;
    QVERIFY(showArrows(layer));
    auto *water = layer.waterSurfaceSublayer();
    QVERIFY(water);
    water->setVisible(true);
    water->setOpacity(1.0);
    const auto levels = buildWaterLevels(layer);
    QVERIFY(levels && levels->wetCells > 0);
    OpenSWMM::Render::FlowStreakStyle style;
    styleStreaks(style);
    const std::vector<QPointF> history = eastward(25);
    const auto check = [&](const WaterLevelsSnapshot *drawn, double minimumDepth, bool onWater) {
        water->waterStyle()->setMinimumDepth(minimumDepth);
        const MeshStreakInput input{particleFrame(layer, {history}, 0.1), &style, 1.0, 1.0};
        const auto streaks =
            buildMeshStreaks(layer, {input}, wholeMesh(layer), frame, &relief, drawn);
        if (!streaks)
            return QStringLiteral("no streaks");
        const std::vector<WorldPiece> trail = oneTrail(*streaks);
        if (trail.size() != 24)
            return QStringLiteral("%1 pieces").arg(trail.size());
        for (int i = 0; i <= 24; ++i) {
            const QPointF at = history[std::size_t(i)];
            const Vec3d end = i < 24 ? trail[std::size_t(i)].a : trail.back().b;
            const Vec3d expected =
                onTheSurfaceAt(layer, frame, at, &relief, onWater ? drawn : nullptr, minimumDepth);
            if ((end - expected).length() > 2.0 * kFloatBudget)
                return QStringLiteral("point %1 is %2 m off").arg(i).arg((end - expected).length());
            // On the water it stands well over the mesh (about 3 m: 1 m of water, three times).
            const double over =
                (end - onTheSurfaceAt(layer, frame, at, &relief)).dot(frame.upAt(end));
            if (onWater ? over < 2.0 : std::abs(over) > 2.0 * kFloatBudget)
                return QStringLiteral("point %1 is %2 m over the mesh").arg(i).arg(over);
        }
        return QString();
    };
    QString failure = check(levels.get(), 0.05, true);
    QVERIFY2(failure.isEmpty(), qPrintable(QStringLiteral("water drawn: ") + failure));
    // 3 m: over every corner's depth (on the fixture's slope some reach about 1.5 m).
    failure = check(levels.get(), 10.0, false); // over every corner's depth
    QVERIFY2(failure.isEmpty(), qPrintable(QStringLiteral("water under the minimum: ") + failure));
    failure = check(nullptr, 0.05, false);
    QVERIFY2(failure.isEmpty(), qPrintable(QStringLiteral("no water drawn: ") + failure));
}

void TestSceneMesh::streaksSitOnTheDrapedTerrain()
{
    // Owner 2026-12-09: with a terrain and no water drawn, a trail lies on the terrain under each
    // point itself (the mesh drape, owner 2026-12-09: point by point), not on the cells' draped
    // corners interpolated, which between the vertices can stand under or over it (RampHeights
    // repeats per tile: meters within a cell; the beds 20-24.5 m, the terrain 120 m and up,
    // twice about 100 m). At bed elevations the trail lies on the beds through the relief, far
    // under the terrain (which is cut out there).
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    RampHeights ramp;
    HeightField relief;
    relief.setProvider(&ramp);
    relief.setMeshPlacement(MeshPlacement::Draped); // a terrain's default placement
    relief.setRelief(2.0, 100.0);
    QVERIFY(relief.hasTerrain());
    SWMM2DResultsLayer layer;
    QVERIFY(showArrows(layer));
    OpenSWMM::Render::FlowStreakStyle style;
    styleStreaks(style);
    const std::vector<QPointF> history = eastward(25);
    const auto streaks =
        buildMeshStreaks(layer, {{particleFrame(layer, {history}, 0.1), &style, 1.0, 1.0}},
                         wholeMesh(layer), frame, &relief);
    QVERIFY(streaks);
    const std::vector<WorldPiece> trail = oneTrail(*streaks);
    QCOMPARE(int(trail.size()), 24);
    for (int i = 0; i <= 24; ++i) {
        const Vec3d end = i < 24 ? trail[std::size_t(i)].a : trail.back().b;
        const Vec3d expected = onTheSurfaceAt(layer, frame, history[std::size_t(i)], &relief);
        QVERIFY2((end - expected).length() <= 2.0 * kFloatBudget,
                 qPrintable(QStringLiteral("point %1 is %2 m off the drawn surface")
                                .arg(i)
                                .arg((end - expected).length())));
        const GeoPoint g = GeoFrame::geodeticFromEcef(end);
        QVERIFY2(std::abs(g.height - relief.heightAt(g.lon, g.lat)) <= 0.01,
                 qPrintable(QStringLiteral("point %1 stands %2 m off the terrain")
                                .arg(i)
                                .arg(g.height - relief.heightAt(g.lon, g.lat))));
    }
    relief.setMeshPlacement(MeshPlacement::AtBed);
    const auto atBed =
        buildMeshStreaks(layer, {{particleFrame(layer, {history}, 0.1), &style, 1.0, 1.0}},
                         wholeMesh(layer), frame, &relief);
    QVERIFY(atBed);
    const std::vector<WorldPiece> onTheBeds = oneTrail(*atBed);
    QCOMPARE(int(onTheBeds.size()), 24);
    for (int i = 0; i <= 24; ++i) {
        const Vec3d end = i < 24 ? onTheBeds[std::size_t(i)].a : onTheBeds.back().b;
        const Vec3d expected = onTheSurfaceAt(layer, frame, history[std::size_t(i)], &relief);
        QVERIFY2((end - expected).length() <= 2.0 * kFloatBudget,
                 qPrintable(QStringLiteral("at bed, point %1 is %2 m off the beds")
                                .arg(i)
                                .arg((end - expected).length())));
        const GeoPoint g = GeoFrame::geodeticFromEcef(end);
        QVERIFY2(g.height < relief.heightAt(g.lon, g.lat) - 100.0,
                 qPrintable(QStringLiteral("at bed, point %1 stands %2 m under the terrain")
                                .arg(i)
                                .arg(relief.heightAt(g.lon, g.lat) - g.height)));
    }
}

void TestSceneMesh::streaksRideTheWaterOverTheTerrain()
{
    // Owner 2026-12-09 ("Ride the water"): where the water is drawn, a trail lies on it at its
    // level, the bed through the relief plus the depth, whatever the mesh's placement: over
    // RampHeights (120 m and up; the beds 20-24.5 m, twice about 100 m) far under the terrain,
    // the same in every placement.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    RampHeights ramp;
    HeightField relief;
    relief.setProvider(&ramp);
    relief.setRelief(2.0, 100.0);
    QVERIFY(relief.hasTerrain());
    SWMM2DResultsLayer layer;
    QVERIFY(showArrows(layer));
    auto *water = layer.waterSurfaceSublayer();
    QVERIFY(water);
    water->setVisible(true);
    water->setOpacity(1.0);
    const auto levels = buildWaterLevels(layer);
    QVERIFY(levels && levels->wetCells > 0);
    const double minimumDepth = water->waterStyle()->minimumDepth();
    OpenSWMM::Render::FlowStreakStyle style;
    styleStreaks(style);
    const std::vector<QPointF> history = eastward(25);
    for (const MeshPlacement placement : {MeshPlacement::Draped, MeshPlacement::AtBed}) {
        relief.setMeshPlacement(placement);
        const auto streaks =
            buildMeshStreaks(layer, {{particleFrame(layer, {history}, 0.1), &style, 1.0, 1.0}},
                             wholeMesh(layer), frame, &relief, levels.get());
        QVERIFY(streaks);
        const std::vector<WorldPiece> trail = oneTrail(*streaks);
        QCOMPARE(int(trail.size()), 24);
        for (int i = 0; i <= 24; ++i) {
            const Vec3d end = i < 24 ? trail[std::size_t(i)].a : trail.back().b;
            const Vec3d expected = onTheSurfaceAt(layer, frame, history[std::size_t(i)], &relief,
                                                  levels.get(), minimumDepth);
            QVERIFY2((end - expected).length() <= 2.0 * kFloatBudget,
                     qPrintable(QStringLiteral("placement %1: point %2 is %3 m off the water")
                                    .arg(int(placement))
                                    .arg(i)
                                    .arg((end - expected).length())));
            const GeoPoint g = GeoFrame::geodeticFromEcef(end);
            QVERIFY2(relief.heightAt(g.lon, g.lat) - g.height > 100.0,
                     qPrintable(QStringLiteral("placement %1: point %2 is not far under the "
                                               "terrain")
                                    .arg(int(placement))
                                    .arg(i)));
        }
    }
}

void TestSceneMesh::onGroundCellsFollowTheTerrainBetweenTheirCorners()
{
    // Owner 2026-12-10 (M5; "rendered as an image, a tiled one, blurry edges"): on the ground the
    // cells are painted onto the terrain under each pixel (MeshPass's decal), so a terrain finer
    // than the mesh (40 cm bumps every 4 m under 10 m cells, on a 2 m swell every 20 m that the
    // cells' planes cannot follow; no mask) never cuts them: in plan, in
    // a tilted orthographic view and in a tilted perspective every wet cell shows its color at
    // the points on the terrain inside it that the view reaches, the dry quad, drawn by no row,
    // shows the terrain, and the sky stays the sky. The terrain's depth carries over into the
    // decal's pass (a marker 10 m under the ground beside the mesh stays hidden), and under the
    // cells it goes back by the drape margin, as the half mask sent it (in plan a marker 3 m under
    // the ground shows).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    std::vector<float> depths(9, 1.0f);
    depths[8] = 0.0f; // the quad is dry: no row draws it
    showDepthFill(layer, squaresPlusQuad(), {depths});
    double lon0 = 0.0;
    double lat0 = 0.0;
    QVERIFY(frame.canvasToGeodetic(kX0, kY0, lon0, lat0));
    // Bumps and a swell no steeper than the views' rise (tan 30 deg), so nearly every probe
    // point is in view; the swell leaves the ground up to 2 m off a cell's plane.
    BumpHeights bumps(30.0, 0.4, 4.0, lon0, lat0, 2.0, 20.0);
    HeightField relief;
    relief.setProvider(&bumps);
    relief.setMeshPlacement(MeshPlacement::Draped); // a terrain's default placement
    QVERIFY(relief.hasTerrain());
    const auto mesh = buildMeshSnapshot(layer, frame, &relief);
    const auto colors = buildMeshColors(layer);
    QVERIFY(mesh && colors);
    QVERIFY(mesh->onGround);
    const QColor wet = unpack(colors->colors[0]);
    for (int c = 1; c < 8; ++c)
        QCOMPARE(colors->colors[std::size_t(c)], colors->colors[0]);
    const auto terrainAt = [&](double x, double y) {
        double lon = 0.0;
        double lat = 0.0;
        return frame.canvasToGeodetic(x, y, lon, lat) ? relief.heightAt(lon, lat)
                                                      : std::numeric_limits<double>::quiet_NaN();
    };
    const auto worldAt = [&](double x, double y, double h) {
        Vec3d world;
        frame.canvasToWorld(x, y, h, world);
        return world;
    };
    // Whether a bump hides a ground point from the view: toward the eye along the pixel's ray in
    // 5 cm steps until the ray is over the bumps, the terrain must stay under it.
    const auto hidden = [&](const Vec3d &world, const Vec3d &direction) {
        for (double s = 0.05; s <= 80.0; s += 0.05) {
            const Vec3d at = world - direction * s;
            double x = 0.0;
            double y = 0.0;
            double h = 0.0;
            if (!frame.worldToCanvas(at, x, y, h))
                return true;
            if (h > 34.0) // over the bumps and the swell (30 + 0.4 + 2 m)
                return false;
            if (h < terrainAt(x, y) - 0.02)
                return true;
        }
        return false;
    };
    // One magenta marker (MeshOverlayPass): 10 m under the ground 4 m west of the mesh, or 3 m
    // under the ground at the grid's inner vertex.
    const QColor magenta(255, 0, 255);
    const auto markerAt = [&](const Vec3d &world) {
        auto out = std::make_shared<MeshVerticesSnapshot>();
        MeshMarkerChunk chunk;
        chunk.anchor = world;
        NetworkMarker marker;
        marker.fill = 0xffff00ffu; // straight RGBA8, red lowest: magenta
        marker.outline = 0xffff00ffu;
        marker.size = 12.0f;
        marker.outlineWidth = 1.0f;
        chunk.markers.push_back(marker);
        out->chunks.push_back(std::move(chunk));
        out->count = 1;
        // Each marker its own revision: the pass re-uploads only on a change of revision.
        static quint64 revision = 0;
        out->revision = ++revision;
        return out;
    };
    const Vec3d deep = worldAt(kX0 - 4.0, kY0 + 10.0, terrainAt(kX0 - 4.0, kY0 + 10.0) - 10.0);
    const Vec3d shallow = worldAt(kX0 + 10.0, kY0 + 10.0, terrainAt(kX0 + 10.0, kY0 + 10.0) - 3.0);
    const Vec3d center = worldAt(kX0 + 15.0, kY0 + 10.0, 30.0);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);

    struct View {
        const char *name;
        SceneCameraModel::Mode mode;
        double range;
        double heading;
        double tilt;
    };
    for (const View &v :
         {View{"plan", SceneCameraModel::Mode::Plan, 45.0, 0.0, 0.0},
          View{"ortho", SceneCameraModel::Mode::Ortho, 45.0, 30.0, 60.0},
          View{"perspective", SceneCameraModel::Mode::Perspective, 60.0, 30.0, 60.0}}) {
        const QString name = QLatin1String(v.name);
        SceneCameraModel camera;
        camera.setFrame(&frame);
        camera.setViewportSize({400, 300});
        camera.setMode(v.mode);
        camera.lookAt(center, v.range, v.heading, v.tilt);
        const GlobeRenderer::FrameInput input = inputFor(camera);
        // The terrain alone.
        GlobeRenderer plain;
        plain.setHeightProvider(&bumps);
        const QImage terrain = offscreen.draw(plain, input);
        QVERIFY(!terrain.isNull());
        plain.release();
        // On the bumps, with the deep marker.
        GlobeRenderer renderer;
        renderer.setHeightProvider(&bumps);
        auto ownedPass = std::make_unique<MeshPass>();
        MeshPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        auto ownedOverlay = std::make_unique<MeshOverlayPass>();
        MeshOverlayPass *overlay = ownedOverlay.get();
        renderer.addPass(std::move(ownedOverlay));
        pass->setMesh(mesh);
        pass->setColors(colors);
        pass->setEdgeStyle(0.0, Qt::transparent);
        overlay->setVertices(markerAt(deep));
        const QImage image = offscreen.draw(renderer, input);
        QVERIFY(!image.isNull());
        terrain.save(outputDir() + QStringLiteral("/decal-bumps-%1-terrain.png").arg(name));
        image.save(outputDir() + QStringLiteral("/decal-bumps-%1.png").arg(name));

        // Points on the terrain inside each display triangle, a fifth of the way in from its
        // edges: the cell's color over the terrain's (the fill keeps its alpha), or the terrain
        // under the dry quad.
        const QVector<QPointF> &scene = layer.m_sceneVerts;
        int checked = 0;
        int dryChecked = 0;
        QStringList cut;
        QStringList gone;
        for (std::size_t t = 0; t < layer.triVertexIndices().size(); ++t) {
            const std::array<int, 3> &tri = layer.triVertexIndices()[t];
            const bool dry = layer.triCellMap()[t] == 8;
            for (const std::array<double, 3> &w :
                 {std::array<double, 3>{1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0},
                  std::array<double, 3>{0.6, 0.2, 0.2}, std::array<double, 3>{0.2, 0.6, 0.2},
                  std::array<double, 3>{0.2, 0.2, 0.6}}) {
                double x = 0.0;
                double y = 0.0;
                for (std::size_t k = 0; k < 3; ++k) {
                    const QPointF &corner = scene[tri[k]];
                    x += w[k] * corner.x();
                    y -= w[k] * corner.y(); // scene y is -canvas y
                }
                const double h = terrainAt(x, y);
                QVERIFY(std::isfinite(h));
                const std::optional<QPointF> p = camera.pixelAt(worldAt(x, y, h));
                if (!p || !QRect(2, 2, 396, 296).contains(p->toPoint()))
                    continue;
                const QPoint pixel(int(std::lround(p->x())), int(std::lround(p->y())));
                // Only a ground point the view reaches: in a tilted view a bump nearer the eye
                // hides the trough behind it (the sawtooth along the mesh's outline).
                Vec3d origin;
                Vec3d direction;
                camera.rayAt(*p, origin, direction);
                if (hidden(worldAt(x, y, h), direction))
                    continue;
                const QString where = QStringLiteral("(%1, %2) %3")
                                          .arg(pixel.x())
                                          .arg(pixel.y())
                                          .arg(image.pixelColor(pixel).name());
                if (dry) {
                    ++dryChecked;
                    if (colorDistance(image.pixelColor(pixel), terrain.pixelColor(pixel)) > 12)
                        gone << where +
                                    QStringLiteral(" for %1").arg(terrain.pixelColor(pixel).name());
                    continue;
                }
                ++checked;
                if (colorDistance(image.pixelColor(pixel), over(wet, terrain.pixelColor(pixel))) >
                    12)
                    cut << where;
            }
        }
        QVERIFY2(checked > 20,
                 qPrintable(QStringLiteral("%1: %2 cell points").arg(name).arg(checked)));
        QVERIFY2(cut.isEmpty(),
                 qPrintable(QStringLiteral("%1: %2 of %3 cell points do not show the cell (%4): %5")
                                .arg(name)
                                .arg(cut.size())
                                .arg(checked)
                                .arg(wet.name(), cut.mid(0, 6).join(QStringLiteral("; ")))));
        QVERIFY2(dryChecked > 2,
                 qPrintable(QStringLiteral("%1: %2 dry points").arg(name).arg(dryChecked)));
        QVERIFY2(gone.isEmpty(),
                 qPrintable(QStringLiteral("%1: %2 of %3 points of the dry quad do not show the "
                                           "terrain: %4")
                                .arg(name)
                                .arg(gone.size())
                                .arg(dryChecked)
                                .arg(gone.mid(0, 6).join(QStringLiteral("; ")))));
        QVERIFY2(pass->stats().decal,
                 qPrintable(QStringLiteral("%1: the cells did not draw as a decal").arg(name)));
        if (v.mode == SceneCameraModel::Mode::Perspective) {
            // The sky over the horizon stays the sky.
            const QPoint top(200, 3);
            QVERIFY2(
                colorDistance(image.pixelColor(top), terrain.pixelColor(top)) <= 4,
                qPrintable(QStringLiteral("the sky changed over the mesh: %1 for %2")
                               .arg(image.pixelColor(top).name(), terrain.pixelColor(top).name())));
        }
        // The deep marker stays under the ground: the terrain's depth reached the decal's pass.
        const std::optional<QPointF> deepPixel = camera.pixelAt(deep);
        QVERIFY(deepPixel && image.rect().contains(deepPixel->toPoint()));
        QVERIFY2(
            colorDistance(image.pixelColor(deepPixel->toPoint()), magenta) > 60,
            qPrintable(QStringLiteral("%1: the marker 10 m under the ground shows").arg(name)));
        if (v.mode == SceneCameraModel::Mode::Plan) {
            // Under the cells the ground goes back by the drape margin (2 m here): a marker 3 m
            // under it shows, as over the half mask (the markers' own pull toward the eye, their
            // reach, is 1.5-2 m here: without the push-back a marker 2 m under is hidden).
            overlay->setVertices(markerAt(shallow));
            const QImage pushed = offscreen.draw(renderer, input);
            QVERIFY(!pushed.isNull());
            pushed.save(outputDir() + QStringLiteral("/decal-bumps-plan-shallow.png"));
            const std::optional<QPointF> shallowPixel = camera.pixelAt(shallow);
            QVERIFY(shallowPixel && pushed.rect().contains(shallowPixel->toPoint()));
            QVERIFY2(colorDistance(pushed.pixelColor(shallowPixel->toPoint()), magenta) <= 12,
                     qPrintable(QStringLiteral("the ground under the cells is not pushed back: it "
                                               "hides a marker 3 m under it (%1)")
                                    .arg(pushed.pixelColor(shallowPixel->toPoint()).name())));
        }
        renderer.release();
    }
}

void TestSceneMesh::aStreakIsDrawn()
{
    // P5.8c: MeshOverlayPass draws a trail in plan view: by its head it shows the style's color;
    // 3 m past the head, and 3 m beside the trail, the ground shows; its tail fades into it.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    QVERIFY(showArrows(layer));
    OpenSWMM::Render::FlowStreakStyle style;
    styleStreaks(style);
    SceneCameraModel camera;
    lookDown(camera, frame);
    Vec3d center;
    frame.canvasToWorld(kX0 + 15.0, kY0 + 5.0, bedAt(kX0 + 15.0, kY0 + 5.0), center);
    camera.setMode(SceneCameraModel::Mode::Plan);
    camera.lookAt(center, 45.0, 0.0, 0.0);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshOverlayPass>();
    MeshOverlayPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    const GlobeRenderer::FrameInput input = inputFor(camera);

    const std::vector<QPointF> history = eastward(23); // 2.5 m to 24.5 m
    const auto streaks =
        buildMeshStreaks(layer, {{particleFrame(layer, {history}, 0.1), &style, 1.0, 1.0}},
                         wholeMesh(layer), frame, nullptr);
    QVERIFY(streaks && streaks->pieces == 22);
    const QImage ground = offscreen.draw(renderer, input);
    QVERIFY(!ground.isNull());
    pass->setStreaks(streaks);
    const QImage image = offscreen.draw(renderer, input);
    QVERIFY(!image.isNull());
    QCOMPARE(pass->stats().streakPieces, 22);
    ground.save(outputDir() + QStringLiteral("/streak-none.png"));
    image.save(outputDir() + QStringLiteral("/streak.png"));

    const auto pixel = [&](double meters, double north) {
        return pixelOf(camera, onTheSurfaceAt(layer, frame,
                                              alongTheMesh(meters) - QPointF(0.0, north), nullptr));
    };
    const QPoint byHead = pixel(23.5, 0.0);
    const QPoint pastHead = pixel(27.5, 0.0);
    const QPoint beside = pixel(15.0, 3.0);
    const QPoint atTail = pixel(2.6, 0.0);
    const QColor color(255, 60, 20);
    const QColor seenHead = image.pixelColor(byHead);
    QVERIFY2(colorDistance(seenHead, color) <= 40,
             qPrintable(QStringLiteral("by the head %1").arg(seenHead.name())));
    // As wide as the style's head there (about 6 px): 2 px off its axis, the color too.
    for (const QPoint &side : {byHead + QPoint(0, 2), byHead - QPoint(0, 2)})
        QVERIFY2(colorDistance(image.pixelColor(side), color) <= 40,
                 qPrintable(
                     QStringLiteral("2 px beside the head %1").arg(image.pixelColor(side).name())));
    for (const QPoint &at : {pastHead, beside})
        QVERIFY2(colorDistance(image.pixelColor(at), ground.pixelColor(at)) <= 2,
                 qPrintable(QStringLiteral("(%1, %2) shows %3, the ground %4")
                                .arg(at.x())
                                .arg(at.y())
                                .arg(image.pixelColor(at).name(), ground.pixelColor(at).name())));
    // The tail, at 27 % of the head's alpha (2.2 s of a 3 s trail behind it), is nearer the ground
    // than the color.
    QVERIFY2(colorDistance(image.pixelColor(atTail), ground.pixelColor(atTail)) <
                 colorDistance(image.pixelColor(atTail), color),
             qPrintable(QStringLiteral("the tail shows %1").arg(image.pixelColor(atTail).name())));
    pass->setStreaks(nullptr);
    const QImage cleared = offscreen.draw(renderer, input);
    QCOMPARE(pass->stats().streakPieces, 0);
    QVERIFY(colorDistance(cleared.pixelColor(byHead), ground.pixelColor(byHead)) <= 2);
    renderer.release();
}

void TestSceneMesh::verticesTakeTheirRowsAttributes()
{
    // C6a (2026-12-09): the mesh layer's vertex row colors and sizes each marker by its attribute
    // keys as SWMM2DMeshQSGRenderer does: the scheme's color over the key's observed range, the
    // size linear from sizeMinPx at the minimum to sizeMaxPx at the maximum, the no-data color
    // (and the style's size) where the key has no value, a hidden category drawn by none. The
    // results layer's row stays uniform (2D draws it so).
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    SWMM2DResultsLayer layer;
    showDepthFill(layer, std::move(source), {std::vector<float>(9, 1.0f)});
    auto *resultsRow = showVertices(layer);
    QVERIFY(resultsRow);
    resultsRow->setVisible(false);
    auto *row = meshLayer.meshNodeSublayer();
    QVERIFY(row);
    row->setVisible(true);
    row->setOpacity(1.0);
    OpenSWMM::Render::MeshNodeStyle *style = row->nodeStyle();
    style->setColor(QColor(30, 30, 200));
    style->setMarkerSizePx(4.0);
    style->setSizeMinPx(2.0);
    style->setSizeMaxPx(10.0);
    OpenSWMM::Render::ClassificationScheme scheme = style->scheme();
    scheme.setRampName(QStringLiteral("viridis"));
    style->setScheme(scheme);

    // By elevation: the bed rises east and north (bedAt), so the colors and sizes spread.
    const QVector<float> &z = meshLayer.vertexAttributeValues("z");
    QCOMPARE(z.size(), 11);
    double lo = 0.0;
    double hi = 0.0;
    QVERIFY(meshLayer.vertexAttributeRange("z", &lo, &hi));
    QVERIFY(hi > lo);
    style->setColorByAttributeKey("z");
    style->setSizeByAttributeKey("z");
    QCOMPARE(style->sizeByAttributeKey(), QByteArray("z"));
    const auto byZ = buildMeshVertices(nullptr, &meshLayer, 1.0, wholeMesh(layer), frame, nullptr);
    QVERIFY(byZ);
    QCOMPARE(byZ->count, 11);
    // (size, fill) per vertex as 2D computes them, matched as sorted lists (two vertices at one
    // elevation draw alike).
    using Drawn = std::pair<double, QRgb>;
    std::vector<Drawn> expected;
    for (int v = 0; v < z.size(); ++v) {
        const double t = (double(z[v]) - lo) / (hi - lo);
        expected.emplace_back(2.0 + 8.0 * t,
                              style->scheme().colorForValue(double(z[v]), lo, hi).rgba());
    }
    std::vector<Drawn> drawn;
    for (const auto &[world, marker] : markersOf(*byZ)) {
        Q_UNUSED(world);
        drawn.emplace_back(double(marker.size), unpack(marker.fill).rgba());
    }
    std::sort(expected.begin(), expected.end());
    std::sort(drawn.begin(), drawn.end());
    QCOMPARE(drawn.size(), expected.size());
    std::set<QRgb> distinct;
    for (std::size_t i = 0; i < drawn.size(); ++i) {
        QVERIFY2(
            qAbs(drawn[i].first - expected[i].first) < 0.01,
            qPrintable(
                QStringLiteral("size %1, expected %2").arg(drawn[i].first).arg(expected[i].first)));
        QVERIFY2(drawn[i].second == expected[i].second,
                 qPrintable(QStringLiteral("fill %1, expected %2")
                                .arg(QColor::fromRgba(drawn[i].second).name(QColor::HexArgb),
                                     QColor::fromRgba(expected[i].second).name(QColor::HexArgb))));
        distinct.insert(drawn[i].second);
    }
    QVERIFY(distinct.size() >= 5);

    // A key without values here (no vertex is coupled): every fill the no-data color, the size
    // the style's.
    style->setNoDataColor(QColor(90, 90, 90));
    style->setColorByAttributeKey("couplingCd");
    style->setSizeByAttributeKey("couplingCd");
    const auto noData =
        buildMeshVertices(nullptr, &meshLayer, 1.0, wholeMesh(layer), frame, nullptr);
    QVERIFY(noData);
    QCOMPARE(noData->count, 11);
    for (const auto &[world, marker] : markersOf(*noData)) {
        Q_UNUSED(world);
        QCOMPARE(unpack(marker.fill).rgba(), QColor(90, 90, 90).rgba());
        QCOMPARE(double(marker.size), 4.0);
    }

    // A category key (Marker: every vertex carries marker 0 here, one category): the palette's
    // color; hidden, none is drawn.
    style->setColorByAttributeKey("Marker");
    QVERIFY(style->colorsByCategory());
    const QVector<float> &markers = meshLayer.vertexAttributeValues("Marker");
    QCOMPARE(markers.size(), 11);
    QVERIFY(std::isfinite(markers[0]));
    const int category = int(std::lround(markers[0]));
    const auto byCategory =
        buildMeshVertices(nullptr, &meshLayer, 1.0, wholeMesh(layer), frame, nullptr);
    QVERIFY(byCategory);
    QCOMPARE(byCategory->count, 11);
    for (const auto &[world, marker] : markersOf(*byCategory)) {
        Q_UNUSED(world);
        QCOMPARE(unpack(marker.fill).rgba(), style->categoryColorForValue(category).rgba());
    }
    style->setCategoryHidden(category, true);
    const auto hidden =
        buildMeshVertices(nullptr, &meshLayer, 1.0, wholeMesh(layer), frame, nullptr);
    QVERIFY(hidden);
    QCOMPARE(hidden->count, 0);
    style->setCategoryHidden(category, false);

    // The results layer's row ignores the keys (2D draws it uniform): its 11 keep showVertices'
    // red at 9 px beside the mesh layer's 11 by elevation.
    style->setColorByAttributeKey("z");
    resultsRow->setVisible(true);
    resultsRow->nodeStyle()->setColorByAttributeKey("z");
    resultsRow->nodeStyle()->setSizeByAttributeKey("z");
    const auto both = buildMeshVertices(&layer, &meshLayer, 1.0, wholeMesh(layer), frame, nullptr);
    QVERIFY(both);
    QCOMPARE(both->count, 22);
    int uniform = 0;
    for (const auto &[world, marker] : markersOf(*both)) {
        Q_UNUSED(world);
        if (unpack(marker.fill).rgba() == QColor(200, 30, 30).rgba() &&
            qFuzzyCompare(double(marker.size), 9.0))
            ++uniform;
    }
    QCOMPARE(uniform, 11);
}

namespace
{

/*! \brief C6b: the edge index the snapshot gives the edge \p a to \p b (scene vertices), or
 *         kNoMeshEdge: found through the triangle that holds both as consecutive corners. */
quint32 edgeIndexOf(const MeshSnapshot &snapshot, const GeoFrame &frame, const QPointF &a,
                    double bedA, const QPointF &b, double bedB)
{
    Vec3d wa;
    Vec3d wb;
    if (!frame.canvasToWorld(a.x(), -a.y(), bedA, wa) ||
        !frame.canvasToWorld(b.x(), -b.y(), bedB, wb))
        return kNoMeshEdge;
    const auto same = [](const Vec3d &p, const Vec3d &q) { return (p - q).length() < 1e-2; };
    for (const MeshChunk &chunk : snapshot.chunks)
        for (std::size_t i = 0; i + 2 < chunk.vertices.size(); i += 3)
            for (std::size_t k = 0; k < 3; ++k) {
                const float *p = chunk.vertices[i + (k + 1) % 3].position;
                const float *q = chunk.vertices[i + (k + 2) % 3].position;
                const Vec3d wp = chunk.anchor + Vec3d(p[0], p[1], p[2]);
                const Vec3d wq = chunk.anchor + Vec3d(q[0], q[1], q[2]);
                if ((same(wp, wa) && same(wq, wb)) || (same(wp, wb) && same(wq, wa)))
                    return chunk.vertices[i].edges[k];
            }
    return kNoMeshEdge;
}

/*! \brief C6b: the results layer's edge row shown with a stroke the pixels can tell: 1 px black,
 *         wide edges 4 px red over the slope break \p slopeBreak. */
OpenSWMM::Render::MeshEdgeStyle *showEdges(SWMM2DResultsLayer &layer, double slopeBreak)
{
    auto *row = layer.meshEdgeSublayer();
    row->setVisible(true);
    row->setOpacity(1.0);
    auto *style = row->edgeStyle();
    style->setColor(QColor(0, 0, 0, 220));
    style->setLineWidthPx(1.0);
    style->setUseSlopeDrivenWidth(true);
    style->setSlopeBreak(slopeBreak);
    style->setWideWidthPx(4.0);
    style->setWideColor(QColor(220, 30, 30));
    return style;
}

bool reddish(const QColor &c)
{
    return c.red() > 150 && c.green() < 90 && c.blue() < 90;
}

} // namespace

void TestSceneMesh::edgesIndexTheWireframe()
{
    // C6b: the snapshot's edge table is the layer's wireframe (m_sceneEdges) in its order, each
    // edge's slope over the steepest, and every triangle corner names the edge opposite it (none
    // for a quad's diagonal and the skirt). The bed rises 0.1 m/m east and 0.05 m/m north: the
    // diagonals are steepest (1.5 m over 14.1 m), the east-west edges 0.943 of it, the
    // north-south 0.471.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    SWMM2DResultsLayer layer;
    showDepthFill(layer, std::move(source), {std::vector<float>(9, 1.0f)});
    const auto results = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(results);
    // 6 east-west, 6 north-south, 4 diagonals, the quad's 3 own edges.
    QCOMPARE(results->edgeSlopes.size(), std::size_t(19));
    QCOMPARE(layer.m_sceneEdges.size(), 19);
    QVERIFY(layer.m_maxEdgeSlope > 0.0f);
    for (int e = 0; e < 19; ++e)
        QVERIFY2(qAbs(results->edgeSlopes[std::size_t(e)] -
                      layer.m_sceneEdges[e].slope / layer.m_maxEdgeSlope) < 1e-4,
                 qPrintable(QStringLiteral("edge %1: %2, 2D %3")
                                .arg(e)
                                .arg(results->edgeSlopes[std::size_t(e)])
                                .arg(layer.m_sceneEdges[e].slope / layer.m_maxEdgeSlope)));
    // Cell 0 is {0, 1, 4}: its edges file first as (0, 1) east-west, (1, 4) north-south, (4, 0)
    // the diagonal; corner k names the edge opposite it.
    const double steepest = 1.5 / std::hypot(10.0, 10.0); // the diagonal's slope
    QVERIFY(qAbs(results->edgeSlopes[0] - 0.1 / steepest) < 1e-4);
    QVERIFY(qAbs(results->edgeSlopes[1] - 0.05 / steepest) < 1e-4);
    QCOMPARE(results->edgeSlopes[2], 1.0f);
    const MeshVertex &first = results->chunks.front().vertices.front();
    QCOMPARE(first.edges[0], 1u);
    QCOMPARE(first.edges[1], 2u);
    QCOMPARE(first.edges[2], 0u);
    for (const MeshVertex &v : results->chunks.front().vertices) {
        const quint32 mask = meshDiagonalMaskOf(v.packed);
        for (quint32 k = 0; k < 3; ++k)
            QCOMPARE(v.edges[k] == kNoMeshEdge, (mask & (1u << k)) != 0u);
    }
    for (const MeshChunk &chunk : results->skirt)
        for (const MeshVertex &v : chunk.vertices)
            for (quint32 id : v.edges)
                QCOMPARE(id, kNoMeshEdge);
    // The same mesh as a 2D mesh layer: its own wireframe order and slopes.
    const auto mesh = buildMeshSnapshot(meshLayer, frame, nullptr, 1.0);
    QVERIFY(mesh);
    QCOMPARE(mesh->edgeSlopes.size(), std::size_t(19));
    QCOMPARE(meshLayer.m_sceneEdges.size(), 19);
    QVERIFY(meshLayer.maxSlope() > 0.0);
    for (int e = 0; e < 19; ++e)
        QVERIFY2(qAbs(double(mesh->edgeSlopes[std::size_t(e)]) -
                      double(meshLayer.m_sceneEdges[e].slope) / meshLayer.maxSlope()) < 1e-4,
                 qPrintable(QStringLiteral("mesh edge %1").arg(e)));
    // An edge's index reads its attribute: the length of every edge of the table.
    const QVector<float> &lengths = meshLayer.edgeAttributeValues("Length");
    QCOMPARE(lengths.size(), 19);
    const mesh::MeshResult &result = meshLayer.mesh();
    QCOMPARE(mesh->vertexCount(), std::size_t(30)); // 8 triangles and the quad's 2, 3 corners each
    for (int e = 0; e < 19; ++e) {
        const QLineF &line = meshLayer.m_sceneEdges[e].line;
        // The scene edge's ends as mesh vertices (the layer's scene points, one per vertex).
        int a = -1;
        int b = -1;
        for (int v = 0; v < meshLayer.m_sceneNodes.size(); ++v) {
            if (meshLayer.m_sceneNodes[v].pt == line.p1())
                a = v;
            if (meshLayer.m_sceneNodes[v].pt == line.p2())
                b = v;
        }
        QVERIFY(a >= 0 && b >= 0);
        const quint32 id =
            edgeIndexOf(*mesh, frame, meshLayer.m_sceneNodes[a].pt, result.vertices[a].z,
                        meshLayer.m_sceneNodes[b].pt, result.vertices[b].z);
        QVERIFY2(id == quint32(e),
                 qPrintable(QStringLiteral("edge %1 filed as %2").arg(e).arg(id)));
        QVERIFY(qAbs(double(lengths[e]) - line.length()) < 1e-6);
    }
}

void TestSceneMesh::steepEdgesDrawWide()
{
    // C6b: 2D's slope emphasis in 3D: with the results layer's edge row over the slope break
    // 0.7, the east-west edges (0.943 of the steepest) and the diagonals (1) draw 4 px red, the
    // north-south edges (0.471) 1 px black; the shader draws the nearest edge's stroke. S5e
    // E3'(b): the colors carry the rule (slopeStrokes), not a stroke per edge; the edges' slopes
    // go up with the geometry, so a restyle uploads no edge data. With the emphasis off every
    // edge draws the base stroke. The results' row ignores attribute keys (2D draws it by slope
    // alone).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    OpenSWMM::Render::MeshEdgeStyle *style = showEdges(layer, 0.7);
    const auto snapshot = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(snapshot);
    auto colors = buildMeshColors(layer, nullptr, snapshot.get());
    QVERIFY(colors);
    QCOMPARE(colors->edgeWidth, 1.0);
    QCOMPARE(colors->edgeColor, QColor(0, 0, 0, 220));
    QVERIFY2(colors->edgeColors.empty() && colors->edgeWidths.empty(),
             "the slope emphasis built a stroke per edge");
    const MeshColorsSnapshot::SlopeStrokes &slope = colors->slopeStrokes;
    QVERIFY2(slope.on, "the colors carry no slope rule");
    QCOMPARE(slope.split, 0.7f);
    QCOMPARE(double(slope.thinWidth), 1.0);
    QCOMPARE(double(slope.wideWidth), 4.0);
    QCOMPARE(unpack(slope.thinColor).rgba(), QColor(0, 0, 0, 220).rgba());
    QCOMPARE(unpack(slope.wideColor).rgba(), QColor(220, 30, 30).rgba());
    const int wide = int(std::count_if(snapshot->edgeSlopes.cbegin(), snapshot->edgeSlopes.cend(),
                                       [&](float s) { return s > slope.split; }));
    QCOMPARE(wide, 12); // 6 east-west edges, 4 diagonals, the quad's 2 east-west edges
    // Without the colors' geometry, no strokes per edge; the base stroke alone.
    const auto plain = buildMeshColors(layer);
    QVERIFY(plain);
    QVERIFY(plain->edgeColors.empty());
    QVERIFY(plain->edgeWidths.empty());
    QVERIFY(!plain->slopeStrokes.on);

    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(snapshot);
    pass->setColors(colors);
    pass->setEdgeStyle(colors->edgeWidth, colors->edgeColor);
    QImage image = offscreen.draw(renderer, input);
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/edges-slope.png"));
    QCOMPARE(pass->stats().styledEdges, 19);
    QVERIFY(pass->stats().uploadedEdges);
    // Interior edges: 3 to 4 east-west (y = 10 m), 1 to 4 north-south (x = 10 m), 0 to 4 diagonal.
    const QColor cell = image.pixelColor(pixelOf(camera, cellCenter(layer, frame, 0)));
    QVERIFY2(!reddish(cell),
             qPrintable(QStringLiteral("the cell itself is red: %1").arg(cell.name())));
    const QColor eastWest = image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 3, 4)));
    const QColor northSouth = image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 1, 4)));
    const QColor diagonal = image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 0, 4)));
    QVERIFY2(reddish(eastWest),
             qPrintable(QStringLiteral("east-west edge %1").arg(eastWest.name())));
    QVERIFY2(reddish(diagonal), qPrintable(QStringLiteral("diagonal %1").arg(diagonal.name())));
    QVERIFY2(!reddish(northSouth),
             qPrintable(QStringLiteral("north-south edge %1").arg(northSouth.name())));
    // The second frame uploads nothing.
    offscreen.draw(renderer, input);
    QVERIFY(!pass->stats().uploadedEdges);
    QCOMPARE(pass->stats().styledEdges, 19);

    // S5e E3'(b): a restyle (break 0.4: the north-south edges go wide too; wide in blue)
    // uploads no edge data.
    style->setSlopeBreak(0.4);
    style->setWideColor(QColor(30, 30, 220));
    colors = buildMeshColors(layer, nullptr, snapshot.get());
    QVERIFY(colors && colors->slopeStrokes.on);
    pass->setColors(colors);
    image = offscreen.draw(renderer, input);
    image.save(outputDir() + QStringLiteral("/edges-slope-restyled.png"));
    QVERIFY2(!pass->stats().uploadedEdges, "the restyled emphasis uploaded edge data");
    QCOMPARE(pass->stats().styledEdges, 19);
    const auto bluish = [](const QColor &c) {
        return c.blue() > c.red() + 60 && c.blue() > c.green() + 60;
    };
    const QColor wideNow = image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 1, 4)));
    QVERIFY2(
        bluish(wideNow),
        qPrintable(QStringLiteral("north-south edge %1 after the restyle").arg(wideNow.name())));
    // The break exactly at the east-west edges' slope (edge 0 is one; the quad's two share it):
    // they are not over it (2D's rule) and draw thin; the diagonals (the steepest) still wide.
    const float eastWestSlope = snapshot->edgeSlopes[0];
    QCOMPARE(std::count(snapshot->edgeSlopes.cbegin(), snapshot->edgeSlopes.cend(), eastWestSlope),
             std::ptrdiff_t(8));
    style->setSlopeBreak(double(eastWestSlope));
    colors = buildMeshColors(layer, nullptr, snapshot.get());
    QVERIFY(colors && colors->slopeStrokes.split == eastWestSlope);
    pass->setColors(colors);
    image = offscreen.draw(renderer, input);
    const QColor atBreak = image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 3, 4)));
    const QColor overBreak = image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 0, 4)));
    QVERIFY2(!bluish(atBreak) && bluish(overBreak),
             qPrintable(QStringLiteral("at the break: east-west edge %1, diagonal %2")
                            .arg(atBreak.name(), overBreak.name())));
    style->setSlopeBreak(0.7);
    style->setWideColor(QColor(220, 30, 30));

    // Strokes per edge (a keyed row's: every edge 4 px blue) then the rule again: the edges'
    // slopes go up again (the width texture held the widths), and the strokes are the rule's.
    auto keyed = std::make_shared<MeshColorsSnapshot>(*colors);
    keyed->revision |= quint64(1) << 63; // its own: no build reaches it
    keyed->slopeStrokes = {};
    keyed->edgeColors.assign(19, quint32(0xffdc1e1eu)); // ABGR: (30, 30, 220, 255)
    keyed->edgeWidths.assign(19, 4.0f);
    pass->setColors(keyed);
    offscreen.draw(renderer, input);
    QVERIFY(pass->stats().uploadedEdges);
    colors = buildMeshColors(layer, nullptr, snapshot.get());
    QVERIFY(colors && colors->slopeStrokes.on);
    pass->setColors(colors);
    image = offscreen.draw(renderer, input);
    QVERIFY2(pass->stats().uploadedEdges, "the slopes did not go up again after a keyed row");
    const QColor eastWestAgain =
        image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 3, 4)));
    const QColor northSouthAgain =
        image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 1, 4)));
    QVERIFY2(reddish(eastWestAgain),
             qPrintable(QStringLiteral("east-west edge %1").arg(eastWestAgain.name())));
    QVERIFY2(!reddish(northSouthAgain) && !bluish(northSouthAgain),
             qPrintable(QStringLiteral("north-south edge %1").arg(northSouthAgain.name())));

    // Another geometry with as many edges (its slopes turned: the north-south edges steepest, the
    // others level) draws by its own slopes; so does the pass once released.
    auto turned = std::make_shared<MeshSnapshot>(*snapshot);
    for (float &s : turned->edgeSlopes)
        s = s > 0.7f ? 0.0f : 1.0f;
    pass->setMesh(turned);
    for (const char *when : {"another geometry", "the pass released"}) {
        if (std::strcmp(when, "the pass released") == 0)
            renderer.release();
        image = offscreen.draw(renderer, input);
        QVERIFY2(pass->stats().uploadedEdges,
                 qPrintable(QStringLiteral("%1: no slopes went up").arg(QLatin1String(when))));
        const QColor eastWest = image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 3, 4)));
        const QColor northSouth =
            image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 1, 4)));
        QVERIFY2(reddish(northSouth) && !reddish(eastWest),
                 qPrintable(QStringLiteral("%1: north-south edge %2, east-west edge %3")
                                .arg(QLatin1String(when), northSouth.name(), eastWest.name())));
    }
    pass->setMesh(snapshot);
    offscreen.draw(renderer, input);

    // The emphasis off: every edge the base stroke; the slopes stay up (nothing uploaded).
    style->setUseSlopeDrivenWidth(false);
    colors = buildMeshColors(layer, nullptr, snapshot.get());
    QVERIFY(colors);
    QVERIFY(colors->edgeColors.empty());
    QVERIFY(!colors->slopeStrokes.on);
    pass->setColors(colors);
    image = offscreen.draw(renderer, input);
    QVERIFY(!pass->stats().uploadedEdges);
    QCOMPARE(pass->stats().styledEdges, 0);
    const QColor thin = image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 3, 4)));
    QVERIFY2(!reddish(thin), qPrintable(QStringLiteral("east-west edge %1").arg(thin.name())));
    offscreen.draw(renderer, input);
    QVERIFY(!pass->stats().uploadedEdges);

    // A key on the results' row changes nothing: 2D has no edge attributes there.
    style->setUseSlopeDrivenWidth(true);
    style->setColorByAttributeKey("Length");
    style->setWidthByAttributeKey("Length");
    colors = buildMeshColors(layer, nullptr, snapshot.get());
    QVERIFY(colors);
    QVERIFY(colors->edgeColors.empty());
    QVERIFY(colors->slopeStrokes.on);
    QCOMPARE(colors->slopeStrokes.split, 0.7f);
    QCOMPARE(double(colors->slopeStrokes.wideWidth), 4.0);
    renderer.release();
}

void TestSceneMesh::edgesTakeTheirRowsAttributes()
{
    // C6b: the mesh layer's edge row by attribute, as SWMM2DMeshQSGRenderer's keyed row: the
    // scheme's color over the key's range, the width from widthMinPx to widthMaxPx along it, the
    // no-data color where the key has no value, a hidden category drawn by none; unkeyed, the
    // slope emphasis with the scheme's customization. Under results, the terrain's row reads
    // its values by the results' geometry (the same cells).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    SWMM2DResultsLayer layer;
    showDepthFill(layer, std::move(source), {std::vector<float>(9, 1.0f)});
    layer.meshEdgeSublayer()->setVisible(false);
    auto *row = meshLayer.meshEdgeSublayer();
    QVERIFY(row);
    row->setVisible(true);
    row->setOpacity(1.0);
    OpenSWMM::Render::MeshEdgeStyle *style = row->edgeStyle();
    style->setColor(QColor(0, 0, 0, 220));
    style->setLineWidthPx(1.0);
    style->setWidthMinPx(1.0);
    style->setWidthMaxPx(5.0);
    const auto snapshot = buildMeshSnapshot(meshLayer, frame, nullptr, 1.0);
    QVERIFY(snapshot);
    QCOMPARE(snapshot->edgeSlopes.size(), std::size_t(19));

    // By length: 10 m edges take the low end, the 14.1 m diagonals the high end and 5 px.
    const QVector<float> &lengths = meshLayer.edgeAttributeValues("Length");
    QCOMPARE(lengths.size(), 19);
    double lo = 0.0;
    double hi = 0.0;
    QVERIFY(meshLayer.edgeAttributeRange("Length", &lo, &hi));
    QVERIFY(hi > lo);
    style->setColorByAttributeKey("Length");
    style->setWidthByAttributeKey("Length");
    // Keying the color resets the row's scheme to attribute classes over the key's range (the
    // panel does the same); continuous viridis here, as a user sets it after picking the key.
    OpenSWMM::Render::ClassificationScheme scheme = style->scheme();
    scheme.setMode(OpenSWMM::Render::ClassificationScheme::ClassMode::Continuous);
    scheme.setRampName(QStringLiteral("viridis"));
    style->setScheme(scheme);
    auto colors = buildMeshColors(meshLayer, snapshot.get());
    QVERIFY(colors);
    QCOMPARE(colors->edgeColors.size(), std::size_t(19));
    QCOMPARE(colors->edgeWidths.size(), std::size_t(19));
    int diagonals = 0;
    for (int e = 0; e < 19; ++e) {
        const double t = (double(lengths[e]) - lo) / (hi - lo);
        QCOMPARE(unpack(colors->edgeColors[std::size_t(e)]).rgba(),
                 style->scheme().colorForValue(double(lengths[e]), lo, hi).rgba());
        QVERIFY2(qAbs(double(colors->edgeWidths[std::size_t(e)]) - (1.0 + 4.0 * t)) < 0.01,
                 qPrintable(QStringLiteral("edge %1 width %2").arg(e).arg(colors->edgeWidths[e])));
        diagonals += t > 0.99 ? 1 : 0;
    }
    QCOMPARE(diagonals, 4);
    const QColor high = style->scheme().colorForValue(hi, lo, hi);

    // Drawn: a diagonal's midpoint shows the high color, 5 px wide.
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(snapshot);
    pass->setColors(colors);
    pass->setEdgeStyle(colors->edgeWidth, colors->edgeColor);
    const QImage image = offscreen.draw(renderer, input);
    QVERIFY(!image.isNull());
    image.save(outputDir() + QStringLiteral("/edges-attribute.png"));
    QCOMPARE(pass->stats().styledEdges, 19);
    const QColor diagonal = image.pixelColor(pixelOf(camera, edgeMidpoint(layer, frame, 0, 4)));
    QVERIFY2(
        colorDistance(diagonal, high) <= 12,
        qPrintable(QStringLiteral("diagonal %1, expected %2").arg(diagonal.name(), high.name())));
    renderer.release();

    // A key without values here (every edge is a wall: no stage): the no-data color, the base
    // width.
    style->setNoDataColor(QColor(90, 90, 90));
    style->setColorByAttributeKey("head");
    style->setWidthByAttributeKey(QByteArray());
    colors = buildMeshColors(meshLayer, snapshot.get());
    QVERIFY(colors);
    QCOMPARE(colors->edgeColors.size(), std::size_t(19));
    for (std::size_t e = 0; e < 19; ++e) {
        QCOMPARE(unpack(colors->edgeColors[e]).rgba(), QColor(90, 90, 90).rgba());
        QCOMPARE(double(colors->edgeWidths[e]), 1.0);
    }

    // A category key (Boundary: 1 on the outline, 0 inside): the palette's colors; a hidden
    // category is not drawn (alpha 0).
    style->setColorByAttributeKey("Boundary");
    QVERIFY(style->colorsByCategory());
    const QVector<float> &boundary = meshLayer.edgeAttributeValues("Boundary");
    QCOMPARE(boundary.size(), 19);
    colors = buildMeshColors(meshLayer, snapshot.get());
    QVERIFY(colors);
    int onOutline = 0;
    for (int e = 0; e < 19; ++e) {
        const int category = int(std::lround(boundary[e]));
        onOutline += category == 1 ? 1 : 0;
        QCOMPARE(unpack(colors->edgeColors[std::size_t(e)]).rgba(),
                 style->categoryColorForValue(category).rgba());
    }
    QCOMPARE(onOutline, 10); // the grid's 8 outer edges less the quad's shared one, plus its 3
    style->setCategoryHidden(1, true);
    colors = buildMeshColors(meshLayer, snapshot.get());
    QVERIFY(colors);
    for (int e = 0; e < 19; ++e)
        QCOMPARE(colors->edgeColors[std::size_t(e)] >> 24 == 0u, std::lround(boundary[e]) == 1);
    style->setCategoryHidden(1, false);

    // Unkeyed: the slope emphasis (the bed rises: hasElev), then the scheme's customization: a
    // three-class equal-interval scheme breaks at 1/3, so the north-south edges (0.471) go wide
    // too, in the scheme's last class color.
    style->setColorByAttributeKey(QByteArray());
    style->setUseSlopeDrivenWidth(true);
    style->setSlopeBreak(0.7);
    style->setWideWidthPx(4.0);
    style->setWideColor(QColor(220, 30, 30));
    colors = buildMeshColors(meshLayer, snapshot.get());
    QVERIFY(colors);
    QVERIFY(colors->edgeColors.empty() && colors->edgeWidths.empty()); // S5e E3'(b): the rule
    QVERIFY(colors->slopeStrokes.on);
    QCOMPARE(colors->slopeStrokes.split, 0.7f);
    QCOMPARE(double(colors->slopeStrokes.thinWidth), 1.0);
    QCOMPARE(double(colors->slopeStrokes.wideWidth), 4.0);
    QCOMPARE(unpack(colors->slopeStrokes.thinColor).rgba(), QColor(0, 0, 0, 220).rgba());
    QCOMPARE(unpack(colors->slopeStrokes.wideColor).rgba(), QColor(220, 30, 30).rgba());
    const auto steepEdges = [&] {
        return int(std::count_if(snapshot->edgeSlopes.cbegin(), snapshot->edgeSlopes.cend(),
                                 [&](float s) { return s > colors->slopeStrokes.split; }));
    };
    QVERIFY(steepEdges() > 0 && steepEdges() < 19);
    scheme = style->scheme();
    scheme.setMode(OpenSWMM::Render::ClassificationScheme::ClassMode::Classified);
    scheme.setMethod(OpenSWMM::Render::BinMethod::EqualInterval);
    scheme.setClassCount(3);
    style->setScheme(scheme);
    colors = buildMeshColors(meshLayer, snapshot.get());
    QVERIFY(colors);
    const QColor last = style->scheme().colorForClass(2, 3);
    QVERIFY(colors->slopeStrokes.on);
    QVERIFY(std::abs(double(colors->slopeStrokes.split) - 1.0 / 3.0) < 1e-6);
    QCOMPARE(unpack(colors->slopeStrokes.thinColor).rgba(),
             style->scheme().colorForClass(0, 3).rgba());
    QCOMPARE(unpack(colors->slopeStrokes.wideColor).rgba(), last.rgba());
    QCOMPARE(double(colors->slopeStrokes.wideWidth), 4.0);
    QCOMPARE(steepEdges(), 19);

    // Under results (the results' geometry, the same cells), the terrain's row reads its values
    // by that geometry's edges: the length colors again.
    style->setColorByAttributeKey("Length");
    scheme = style->scheme(); // reset by the key again
    scheme.setMode(OpenSWMM::Render::ClassificationScheme::ClassMode::Continuous);
    scheme.setRampName(QStringLiteral("viridis"));
    style->setScheme(scheme);
    const auto results = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(results);
    const auto under = buildMeshColors(layer, &meshLayer, results.get());
    QVERIFY(under);
    QCOMPARE(under->edgeColors.size(), std::size_t(19));
    for (int e = 0; e < 19; ++e)
        QCOMPARE(unpack(under->edgeColors[std::size_t(e)]).rgba(),
                 style->scheme().colorForValue(double(lengths[e]), lo, hi).rgba());
}

namespace
{

/*!
 * \brief C6d: the Flow Velocity row (2D's legacy arrows) shown alone over the small mesh, the
 *        water \p depths deep (one per cell) running east at 1 m/s, stored in the source as the
 *        layer reads it: 20 px per m/s (linear, no length bounds), 70 px apart, an 8 px head on a
 *        3 px shaft, in one color; the velocity row's own arrows off.
 */
OpenSWMM::Render::VelocityVectorSublayer *showGlyphs(SWMM2DResultsLayer &layer)
{
    auto source = squaresPlusQuad();
    source->setVelocity({std::vector<float>(9, 1.0f)}, {std::vector<float>(9, 0.0f)});
    source->storeVelocity();
    showDepthFill(layer, std::move(source), {std::vector<float>(9, 1.0f)});
    if (auto *vectors = layer.velocityResultSublayer())
        vectors->vectorStyle()->setArrows(false);
    auto *row = layer.velocityVectorSublayer();
    if (!row)
        return nullptr;
    row->setVisible(true);
    row->setOpacity(1.0);
    using Style = OpenSWMM::Render::VelocityVectorStyle;
    Style *style = row->vectorStyle();
    style->setLengthScaling(Style::LengthScaling::Linear);
    style->setGlyphLengthScalePxPerMps(20.0);
    style->setGlyphLengthMinPx(0.0);
    style->setGlyphLengthMaxPx(100.0);
    style->setGlyphSpacingPx(70.0);
    style->setHeadSizePx(8.0);
    style->setShaftWidthPx(3.0);
    style->setColorByMagnitude(false);
    style->setColor(QColor(200, 40, 40));
    return row;
}

/*! \brief C6d: the grid points of the glyph tests' view that lie in a cell. */
std::array<QPointF, 5> glyphTails()
{
    return {QPointF(kX0 + 3.0, -(kY0 + 17.0)), QPointF(kX0 + 13.0, -(kY0 + 17.0)),
            QPointF(kX0 + 3.0, -(kY0 + 7.0)), QPointF(kX0 + 13.0, -(kY0 + 7.0)),
            QPointF(kX0 + 23.0, -(kY0 + 7.0))};
}

/*! \brief C6d: the drawn glyph with its tail at scene point \p tail, pointing east \p length
 *         scene units, on the water 1 m deep; null when none is there. */
const WorldArrow *eastGlyphAt(const GeoFrame &frame, const std::vector<WorldArrow> &drawn,
                              const QPointF &tail, double length)
{
    const OpenSWMM::Render::ResultVectorArrow arrow{tail, tail + QPointF(length, 0.0), QColor()};
    const WorldArrow *match =
        arrowAt(drawn, onTheWater(frame, arrow.tip, 1.0, nullptr), 2.0 * kFloatBudget);
    if (!match ||
        (match->tail() - onTheWater(frame, tail, 1.0, nullptr)).length() > 2.0 * kFloatBudget)
        return nullptr;
    return match;
}

} // namespace

void TestSceneMesh::flowVelocityGlyphsMatch2D()
{
    // C6d: the Flow Velocity row's glyphs as 2D's Pass 4 draws them: on a grid at the row's
    // spacing (70 px: 10 m at 7 px/m) from the corner of the view's footprint within the mesh,
    // each with its tail at its grid point and the velocity interpolated there (east at 1 m/s),
    // 20 px long, lying on the water of its cell (1 m over the bed), its shaft 3 px wide at the
    // view's scale, in the row's color at its opacity. The footprint starts 3 m into the mesh so
    // no grid point sits on an edge: x 3, 13, 23 m by y 17, 7 m, five of them in a cell.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    auto *row = showGlyphs(layer);
    QVERIFY2(row, "the layer has no Flow Velocity row");
    QVERIFY2(layer.hasVelocityData(), "the layer read no velocity from the source");
    const MeshViewSampling view{QRectF(kX0 + 3.0, -(kY0 + 17.0), 21.0, 11.0), 7.0};
    const auto arrows = buildMeshArrows(layer, view, frame, nullptr);
    QVERIFY2(arrows, "no glyphs with the Flow Velocity row on");
    QCOMPARE(arrows->count, 5);
    const std::vector<WorldArrow> drawn = arrowsOf(*arrows);
    for (const QPointF &tail : glyphTails()) {
        const WorldArrow *match = eastGlyphAt(frame, drawn, tail, 20.0 / 7.0);
        QVERIFY2(match, qPrintable(QStringLiteral("no glyph from (%1, %2) m")
                                       .arg(tail.x() - kX0)
                                       .arg(-tail.y() - kY0)));
        const double width = (match->corners[0] - match->corners[1]).length();
        QVERIFY2(std::abs(width - 3.0 / 7.0) <= 2.0 * kFloatBudget,
                 qPrintable(QStringLiteral("the shaft is %1 m wide").arg(width)));
        QCOMPARE(unpack(match->color).rgba(), QColor(200, 40, 40).rgba());
    }
    // At half opacity: the row's color at half its alpha.
    row->setOpacity(0.5);
    const auto faded = buildMeshArrows(layer, view, frame, nullptr);
    QVERIFY(faded);
    QCOMPARE(faded->count, 5);
    for (const WorldArrow &glyph : arrowsOf(*faded))
        QCOMPARE(unpack(glyph.color).alpha(), 128);
}

void TestSceneMesh::flowVelocityGlyphsFollowTheirStyle()
{
    // C6d: the row's style reaches its glyphs as in 2D: the length by the speed through the
    // scaling (log: 20 px x ln 2 at 1 m/s), the color by the speed through the row's scheme, the
    // dense mode at a 1 px spacing (a glyph from each display triangle's centroid where the
    // water is at least the dry-depth cutoff deep); none while the row is off or transparent, or
    // while the layer has no velocity.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    auto *row = showGlyphs(layer);
    QVERIFY(row);
    using Style = OpenSWMM::Render::VelocityVectorStyle;
    Style *style = row->vectorStyle();
    const MeshViewSampling view{QRectF(kX0 + 3.0, -(kY0 + 17.0), 21.0, 11.0), 7.0};
    const double logLength = 20.0 * std::log1p(1.0) / 7.0;

    style->setLengthScaling(Style::LengthScaling::Log);
    auto arrows = buildMeshArrows(layer, view, frame, nullptr);
    QVERIFY(arrows);
    QCOMPARE(arrows->count, 5);
    std::vector<WorldArrow> drawn = arrowsOf(*arrows);
    for (const QPointF &tail : glyphTails())
        QVERIFY2(eastGlyphAt(frame, drawn, tail, logLength), "a glyph is not 20 px x ln 2 long");

    style->setColorByMagnitude(true);
    const QColor bySpeed = style->colorForSpeed(1.0);
    QVERIFY(bySpeed.rgba() != QColor(200, 40, 40).rgba());
    arrows = buildMeshArrows(layer, view, frame, nullptr);
    QVERIFY(arrows);
    for (const WorldArrow &glyph : arrowsOf(*arrows))
        QCOMPARE(unpack(glyph.color).rgba(), bySpeed.rgba());

    // The dense mode: a glyph from each display triangle's centroid (the quad has two), none
    // once the dry-depth cutoff is deeper than the water.
    style->setGlyphSpacingPx(1.0);
    const MeshViewSampling whole = wholeMesh(layer);
    arrows = buildMeshArrows(layer, whole, frame, nullptr);
    QVERIFY(arrows);
    QCOMPARE(arrows->count, 10);
    QCOMPARE(int(layer.m_sceneTris.size()), 10);
    drawn = arrowsOf(*arrows);
    for (const SWMM2DResultsLayer::SceneTri &tri : layer.m_sceneTris)
        QVERIFY2(eastGlyphAt(frame, drawn, tri.centroid, logLength),
                 qPrintable(QStringLiteral("no glyph from the centroid (%1, %2) m")
                                .arg(tri.centroid.x() - kX0)
                                .arg(-tri.centroid.y() - kY0)));
    style->setDryDepthCutoff(2.0); // deeper than the water (1 m)
    arrows = buildMeshArrows(layer, whole, frame, nullptr);
    QVERIFY(arrows);
    QCOMPARE(arrows->count, 0);
    style->setDryDepthCutoff(0.01);

    // Off: the row transparent or hidden, or the layer without a velocity.
    row->setOpacity(0.0);
    QVERIFY2(!buildMeshArrows(layer, view, frame, nullptr), "glyphs from a transparent row");
    row->setOpacity(1.0);
    row->setVisible(false);
    QVERIFY2(!buildMeshArrows(layer, view, frame, nullptr), "glyphs from a hidden row");
    SWMM2DResultsLayer still;
    showDepthFill(still, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    QVERIFY(still.velocityVectorSublayer());
    still.velocityVectorSublayer()->setVisible(true);
    QVERIFY(!still.hasVelocityData());
    QVERIFY2(!buildMeshArrows(still, view, frame, nullptr), "glyphs without a velocity");
}

void TestSceneMesh::meshTopologyIsTheWireframe()
{
    // Mesh drape (owner 2026-12-09): the topology the cells' snapshot and the painted drape both
    // read: the layer's vertices, beds and display fan, and its unique edges in the wireframe's
    // order (m_sceneEdges), so the drape's edge e is the one the snapshot's slopes and the edge
    // colors index as e. Both layers.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    SWMM2DResultsLayer layer;
    showDepthFill(layer, std::move(source), {std::vector<float>(9, 1.0f)});
    const auto sameEnds = [](const QPointF &a, const QPointF &b, const QPointF &p,
                             const QPointF &q) { return (a == p && b == q) || (a == q && b == p); };

    const MeshTopology results = meshTopology(layer);
    QCOMPARE(results.scene, layer.m_sceneVerts);
    QVERIFY(results.bed == layer.vertexBedElevations());
    QVERIFY(results.triangles == layer.triVertexIndices());
    QVERIFY(results.triangleCell == layer.triCellMap());
    QVERIFY(results.cellTriangle0 == layer.cellTriRange());
    QCOMPARE(results.cellCount, layer.cellCount());
    QCOMPARE(results.geomRevision, layer.geomRevision());
    QCOMPARE(int(results.edges.size()), layer.m_sceneEdges.size());
    for (int e = 0; e < layer.m_sceneEdges.size(); ++e) {
        const std::array<int, 2> &edge = results.edges[std::size_t(e)];
        QVERIFY2(sameEnds(results.scene[edge[0]], results.scene[edge[1]], layer.m_sceneEdges[e].a,
                          layer.m_sceneEdges[e].b),
                 qPrintable(QStringLiteral("results edge %1").arg(e)));
    }
    const auto resultsSnapshot = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(resultsSnapshot);
    QCOMPARE(resultsSnapshot->edgeSlopes.size(), results.edges.size());

    constexpr double kMetersPerUnit = 0.5;
    const MeshTopology mesh = meshTopology(meshLayer, kMetersPerUnit);
    const mesh::MeshResult &result = meshLayer.mesh();
    QCOMPARE(mesh.scene.size(), int(result.vertices.size()));
    for (int v = 0; v < mesh.scene.size(); ++v) {
        QCOMPARE(mesh.scene[v], meshLayer.m_sceneNodes[v].pt);
        QCOMPARE(mesh.bed[std::size_t(v)], double(result.vertices[v].z) * kMetersPerUnit);
    }
    QCOMPARE(mesh.cellCount, int(result.triangles.size()));
    QCOMPARE(mesh.triangles.size(), std::size_t(10)); // 8 triangles and the quad's 2
    QCOMPARE(mesh.triangleCell.size(), mesh.triangles.size());
    QCOMPARE(mesh.cellTriangle0.size(), std::size_t(mesh.cellCount) + 1);
    QCOMPARE(std::size_t(mesh.cellTriangle0.back()), mesh.triangles.size());
    for (int c = 0; c < mesh.cellCount; ++c)
        for (int t = mesh.cellTriangle0[std::size_t(c)]; t < mesh.cellTriangle0[std::size_t(c) + 1];
             ++t)
            QCOMPARE(mesh.triangleCell[std::size_t(t)], c);
    QCOMPARE(mesh.geomRevision, meshLayer.geomRevision());
    QCOMPARE(int(mesh.edges.size()), meshLayer.m_sceneEdges.size());
    for (int e = 0; e < meshLayer.m_sceneEdges.size(); ++e) {
        const std::array<int, 2> &edge = mesh.edges[std::size_t(e)];
        QVERIFY2(sameEnds(mesh.scene[edge[0]], mesh.scene[edge[1]],
                          meshLayer.m_sceneEdges[e].line.p1(), meshLayer.m_sceneEdges[e].line.p2()),
                 qPrintable(QStringLiteral("mesh edge %1").arg(e)));
    }
    const auto meshSnapshot = buildMeshSnapshot(meshLayer, frame, nullptr, kMetersPerUnit);
    QVERIFY(meshSnapshot);
    QCOMPARE(meshSnapshot->edgeSlopes.size(), mesh.edges.size());
}

void TestSceneMesh::theTopologyFindsEveryEdgeByItsEnds()
{
    // Scalability S5a (2026-12-12): the snapshot and the locator each built their own hash of the
    // edges (four per first display, ~1 s each at 10M cells); the topology now carries the one
    // index. Every edge is found at its wireframe index from either end; a quad's diagonal, a
    // vertex to itself and a vertex out of range find none; meshEdgeIndex of the same list (a
    // topology made by hand) finds the same. Both layers.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    SWMM2DResultsLayer layer;
    showDepthFill(layer, std::move(source), {std::vector<float>(9, 1.0f)});
    const auto check = [](const MeshTopology &topology, const char *which) {
        const int n = topology.scene.size();
        QVERIFY2(!topology.edges.empty(), which);
        const MeshEdgeIndex byHand = meshEdgeIndex(topology.edges, n);
        for (std::size_t e = 0; e < topology.edges.size(); ++e) {
            const int a = topology.edges[e][0];
            const int b = topology.edges[e][1];
            const QString at =
                QStringLiteral("%1 edge %2 (%3, %4)").arg(which).arg(e).arg(a).arg(b);
            QVERIFY2(topology.edgeIndex.find(a, b) == quint32(e), qPrintable(at));
            QVERIFY2(topology.edgeIndex.find(b, a) == quint32(e), qPrintable(at + " reversed"));
            QVERIFY2(byHand.find(a, b) == quint32(e), qPrintable(at + " by hand"));
            QVERIFY2(topology.edgeIndex.find(a, a) == kNoMeshEdge, qPrintable(at + " to itself"));
        }
        QCOMPARE(topology.edgeIndex.size(), topology.edges.size());
        QCOMPARE(byHand.size(), topology.edges.size());
        QCOMPARE(topology.edgeIndex.find(-1, 0), kNoMeshEdge);
        QCOMPARE(topology.edgeIndex.find(0, n), kNoMeshEdge);
        // The quad's diagonal: the side its two display triangles share.
        int diagonals = 0;
        for (int c = 0; c < topology.cellCount; ++c) {
            const int t0 = topology.cellTriangle0[std::size_t(c)];
            if (topology.cellTriangle0[std::size_t(c) + 1] - t0 != 2)
                continue;
            std::vector<int> shared;
            for (int v : topology.triangles[std::size_t(t0) + 1])
                if (std::find(topology.triangles[std::size_t(t0)].begin(),
                              topology.triangles[std::size_t(t0)].end(),
                              v) != topology.triangles[std::size_t(t0)].end())
                    shared.push_back(v);
            QCOMPARE(shared.size(), std::size_t(2));
            QVERIFY2(topology.edgeIndex.find(shared[0], shared[1]) == kNoMeshEdge, which);
            QVERIFY2(byHand.find(shared[0], shared[1]) == kNoMeshEdge, which);
            ++diagonals;
        }
        QVERIFY2(diagonals == 1, which);
    };
    check(meshTopology(layer), "results");
    if (QTest::currentTestFailed())
        return;
    check(meshTopology(meshLayer, 0.5), "mesh");
}

void TestSceneMesh::theEdgeWalkKeepsTheFirstWriterOfEachEdge()
{
    // 3D 10M open (2026-12-22): the 2D results layer files its
    // wireframe with the 3D view's walk (scene/edgewalk.h) instead
    // of a hash of the edges, 3.75 s of a 10M scene build. The
    // walk files a side when its edge is new, either direction,
    // and refuses a vertex to itself; the index it finishes finds
    // each edge at the id its first writer gave.
    using Side = std::array<int, 2>;
    const std::vector<Side> sides{{0, 1}, {1, 2}, {2, 0}, {2, 1}, {1, 3}, {3, 2}, {0, 0}, {3, 1}};
    const std::vector<bool> filed{true, true, true, false, true, true, false, false};
    EdgeWalk walk(4);
    for (const Side &s : sides)
        walk.count(s[0], s[1]);
    for (std::size_t i = 0; i < sides.size(); ++i)
        QCOMPARE(walk.add(sides[i][0], sides[i][1], quint32(i)), bool(filed[i]));
    const MeshEdgeIndex index = walk.finish();
    QCOMPARE(index.size(), std::size_t(5));
    QCOMPARE(index.find(2, 1), quint32(1)); // first writer, either way
    QCOMPARE(index.find(1, 3), quint32(4));
    QCOMPARE(index.find(3, 1), quint32(4));
    QCOMPARE(index.find(0, 2), quint32(2));
    QCOMPARE(index.find(0, 3), kNoMeshEdge);
}

void TestSceneMesh::aWorkerBuildsTheSameBareGeometry()
{
    // Scalability S5b (2026-12-12): the bare geometry (the 10M path) is built on a worker from
    // HeightField::forWorker(), which keeps what a worker may read: the relief, the placement and
    // a terrain's tiles while the mesh lies on it, never the mesh bed (a GUI object). For every
    // Ground and placement that builds bare, the worker's geometry is the GUI relief's.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DResultsLayer layer;
    showDepthFill(layer, std::move(source), {std::vector<float>(9, 1.0f)});
    const MeshTopology topology = meshTopology(layer);
    PlateauHeights terrain(37.0f);
    LevelBed bed(12.0);
    struct Case {
        const char *name;
        HeightTileProvider *terrain;
        const MeshBedProvider *bed;
        MeshPlacement placement;
    };
    const Case cases[] = {
        {"the plane, the mesh at its bed", nullptr, nullptr, MeshPlacement::AtBed},
        {"the plane, the mesh on the ground", nullptr, nullptr, MeshPlacement::Draped},
        {"the mesh bed, the mesh at its bed", nullptr, &bed, MeshPlacement::AtBed},
        {"a terrain, the mesh at its bed", &terrain, nullptr, MeshPlacement::AtBed},
        {"a terrain, the mesh on the ground", &terrain, nullptr, MeshPlacement::Draped},
        {"a terrain over a mesh bed, the mesh on it", &terrain, &bed, MeshPlacement::Draped},
    };
    const auto sameChunks = [](const std::vector<MeshChunk> &a, const std::vector<MeshChunk> &b) {
        if (a.size() != b.size())
            return false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (a[i].anchor.x != b[i].anchor.x || a[i].anchor.y != b[i].anchor.y ||
                a[i].anchor.z != b[i].anchor.z || a[i].vertices.size() != b[i].vertices.size() ||
                std::memcmp(a[i].vertices.data(), b[i].vertices.data(),
                            a[i].vertices.size() * sizeof(MeshVertex)) != 0)
                return false;
        return true;
    };
    for (const Case &c : cases) {
        HeightField gui;
        gui.setProvider(c.terrain);
        gui.setMeshBed(c.bed);
        gui.setMeshPlacement(c.placement);
        gui.setRelief(2.0, 5.0);
        QVERIFY2(meshBuiltWithoutTriangles(frame, &gui, MeshGroundGeometry::Locator), c.name);
        const HeightField worker = gui.forWorker();
        QVERIFY2(worker.kind() != HeightField::SurfaceKind::Mesh, c.name);
        // The terrain's tiles only under a mesh on it: at its bed the locator's job builds no
        // bands from the terrain (the leaves' own are built after, S4).
        QVERIFY2((worker.provider() != nullptr) ==
                     (c.terrain && c.placement == MeshPlacement::Draped),
                 qPrintable(QStringLiteral("%1: the worker's relief %2 the terrain")
                                .arg(QLatin1String(c.name))
                                .arg(worker.provider() ? QStringLiteral("holds")
                                                       : QStringLiteral("lacks"))));
        const auto a = buildMeshSnapshot(topology, frame, &gui, MeshGroundGeometry::Locator);
        const auto b = buildMeshSnapshot(topology, frame, &worker, MeshGroundGeometry::Locator);
        QVERIFY2(a && b, c.name);
        QVERIFY2(a->onGround == b->onGround && a->ownDepth == b->ownDepth, c.name);
        QVERIFY2(a->meanHeight == b->meanHeight,
                 qPrintable(QStringLiteral("%1: mean height %2 on the GUI, %3 on the worker")
                                .arg(QLatin1String(c.name))
                                .arg(a->meanHeight)
                                .arg(b->meanHeight)));
        QVERIFY2(sameChunks(a->skirt, b->skirt), c.name);
        QVERIFY2(a->boundaryLoopsCanvas == b->boundaryLoopsCanvas, c.name);
        QVERIFY2(a->edgeSlopes == b->edgeSlopes && a->cellEdges == b->cellEdges, c.name);
        QVERIFY2(a->vertexPlaced == b->vertexPlaced, c.name);
    }
}

void TestSceneMesh::vertexMarksCarryTheRowsLook()
{
    // Mesh drape (owner 2026-12-09): the marks the drape paints are the markers 3D raises, one
    // for one: the results' group first, then the mesh layer's, each with its layer's gate
    // inputs; each mark at its vertex and bed, in its row's fill, outline, size and shape at the
    // row's opacity (the mesh layer's by its keys, C6a); a hidden category gives none; `within`
    // keeps the box's; a scale applies 2D's gate (a gated group keeps no marks), none keeps all.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    SWMM2DResultsLayer layer;
    showDepthFill(layer, std::move(source), {std::vector<float>(9, 1.0f)});
    auto *resultsRow = showVertices(layer);
    QVERIFY(resultsRow);
    resultsRow->setOpacity(0.5);
    auto *row = meshLayer.meshNodeSublayer();
    QVERIFY(row);
    row->setVisible(true);
    row->setOpacity(1.0);
    OpenSWMM::Render::MeshNodeStyle *style = row->nodeStyle();
    style->setShape(OpenSWMM::Render::MeshNodeStyle::Square);
    style->setSizeMinPx(2.0);
    style->setSizeMaxPx(10.0);
    style->setColorByAttributeKey("z");
    style->setSizeByAttributeKey("z");

    const std::vector<MeshVertexMarkGroup> groups = meshVertexMarks(&layer, &meshLayer, 1.0);
    QCOMPARE(groups.size(), std::size_t(2));
    QCOMPARE(groups[0].sceneBox, layer.m_sceneBBox);
    QCOMPARE(groups[0].triangles, layer.triVertexIndices().size());
    QCOMPARE(groups[0].minCellAreaPx, OpenSWMM::Render::Qsg2DLodPolicy::kMarkerMinCellAreaPx);
    QCOMPARE(groups[1].sceneBox, meshLayer.m_sceneBBox);
    QCOMPARE(groups[1].triangles, std::size_t(meshLayer.m_sceneTris.size()));
    QCOMPARE(groups[1].minCellAreaPx, meshLayer.vertexMinCellAreaPx());
    QVERIFY(!groups[0].gated && !groups[1].gated);
    QCOMPARE(groups[0].marks.size(), std::size_t(11));
    QCOMPARE(groups[1].marks.size(), std::size_t(11));
    std::set<quint32> meshFills;
    for (int v = 0; v < 11; ++v) {
        const MeshVertexMark &uniform = groups[0].marks[std::size_t(v)];
        QCOMPARE(uniform.scene, layer.m_sceneVerts[v]);
        QCOMPARE(uniform.bed, layer.vertexBedElevations()[std::size_t(v)]);
        QCOMPARE(unpack(uniform.fill).rgb(), QColor(200, 30, 30).rgb());
        QCOMPARE(unpack(uniform.fill).alpha(), 128); // half the row's opacity
        QCOMPARE(unpack(uniform.outline).alpha(), 128);
        QCOMPARE(uniform.sizePx, 9.0f);
        QCOMPARE(uniform.outlineWidthPx, 1.5f);
        QCOMPARE(uniform.shape, int(OpenSWMM::Render::MeshNodeStyle::Square));
        const MeshVertexMark &keyed = groups[1].marks[std::size_t(v)];
        QCOMPARE(keyed.scene, meshLayer.m_sceneNodes[v].pt);
        QCOMPARE(keyed.bed, double(meshLayer.mesh().vertices[v].z));
        meshFills.insert(keyed.fill);
    }
    QVERIFY2(meshFills.size() >= 5, "the mesh layer's marks are not colored by elevation");

    // One for one with the markers 3D raises.
    using Look = std::tuple<quint32, quint32, float, float, int>;
    std::vector<Look> marked;
    for (const MeshVertexMarkGroup &group : groups)
        for (const MeshVertexMark &mark : group.marks)
            marked.emplace_back(mark.fill, mark.outline, mark.sizePx, mark.outlineWidthPx,
                                mark.shape);
    const auto vertices =
        buildMeshVertices(&layer, &meshLayer, 1.0, wholeMesh(layer), frame, nullptr);
    QVERIFY(vertices);
    std::vector<Look> drawn;
    for (const auto &[world, marker] : markersOf(*vertices)) {
        Q_UNUSED(world);
        drawn.emplace_back(marker.fill, marker.outline, marker.size, marker.outlineWidth,
                           int(marker.shape));
    }
    std::sort(marked.begin(), marked.end());
    std::sort(drawn.begin(), drawn.end());
    QCOMPARE(drawn.size(), std::size_t(22));
    QVERIFY(drawn == marked);

    // Within a box west of the middle: its vertices only.
    const QRectF box = layer.m_sceneBBox;
    const QRectF west(box.left() - 1.0, box.top() - 1.0, 11.0, box.height() + 2.0);
    const auto inWest = std::count_if(layer.m_sceneVerts.begin(), layer.m_sceneVerts.end(),
                                      [&](const QPointF &p) { return west.contains(p); });
    QVERIFY(inWest > 0 && inWest < 11);
    const std::vector<MeshVertexMarkGroup> western =
        meshVertexMarks(&layer, &meshLayer, 1.0, &west);
    QCOMPARE(western.size(), std::size_t(2));
    for (const MeshVertexMarkGroup &group : western) {
        QCOMPARE(qsizetype(group.marks.size()), qsizetype(inWest));
        for (const MeshVertexMark &mark : group.marks)
            QVERIFY(west.contains(mark.scene));
    }

    // The gate (verticesWaitForTheZoom's scales): far, the results' group keeps no marks.
    const std::vector<MeshVertexMarkGroup> far =
        meshVertexMarks(&layer, nullptr, 1.0, nullptr, 1.8);
    QCOMPARE(far.size(), std::size_t(1));
    QVERIFY(far[0].gated);
    QVERIFY(far[0].marks.empty());
    QVERIFY(!meshMarksPass(far[0], 1.8));
    QVERIFY(meshMarksPass(far[0], 1.85));
    const std::vector<MeshVertexMarkGroup> near =
        meshVertexMarks(&layer, nullptr, 1.0, nullptr, 1.85);
    QCOMPARE(near.size(), std::size_t(1));
    QVERIFY(!near[0].gated);
    QCOMPARE(near[0].marks.size(), std::size_t(11));

    // A hidden category (every vertex carries marker 0 here): the mesh layer's group, no mark.
    style->setColorByAttributeKey("Marker");
    QVERIFY(style->colorsByCategory());
    const int category = int(std::lround(meshLayer.vertexAttributeValues("Marker")[0]));
    style->setCategoryHidden(category, true);
    const std::vector<MeshVertexMarkGroup> hidden = meshVertexMarks(&layer, &meshLayer, 1.0);
    QCOMPARE(hidden.size(), std::size_t(2));
    QCOMPARE(hidden[0].marks.size(), std::size_t(11));
    QVERIFY(hidden[1].marks.empty());

    // No shown row, no group.
    resultsRow->setVisible(false);
    row->setVisible(false);
    QVERIFY(meshVertexMarks(&layer, &meshLayer, 1.0).empty());
}

void TestSceneMesh::coupledVerticesTakeTheCoupledStyle()
{
    // Owner 2026-12-12 (the coupled nodes were not drawn in 3D): a coupled vertex is marked as
    // 2D's pass 5b draws it, after the rows, which skip it: in the coupled row's color at its
    // opacity and the layer's, its size, no outline, the first vertex row's shape, at the
    // vertex's bed; behind the mesh layer's vertex gate, as in 2D; none with its row hidden.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    mesh::MeshResult result = meshResultOf(*source);
    result.vertices[4].coupledNode = QStringLiteral("J1");
    result.vertices[9].coupledNode = QStringLiteral("J2");
    SWMM2DMeshLayer meshLayer(result);
    QVERIFY(meshLayer.m_sceneNodes[4].tagged && meshLayer.m_sceneNodes[9].tagged);
    auto *row = meshLayer.meshNodeSublayer();
    QVERIFY(row);
    row->setVisible(true);
    row->nodeStyle()->setShape(OpenSWMM::Render::MeshNodeStyle::Square);
    auto *coupled = meshLayer.coupledNodeSublayer();
    QVERIFY(coupled && coupled->isVisible() && coupled->coupledStyle());
    coupled->setOpacity(0.5);
    const QColor coupledColor(20, 120, 220, 200);
    coupled->coupledStyle()->setColor(coupledColor);
    coupled->coupledStyle()->setMarkerSizePx(7.0);
    meshLayer.setOpacity(0.8);

    const std::vector<MeshVertexMarkGroup> groups = meshVertexMarks(nullptr, &meshLayer, 1.0);
    QCOMPARE(groups.size(), std::size_t(1));
    const std::vector<MeshVertexMark> &marks = groups[0].marks;
    QCOMPARE(marks.size(), std::size_t(11)); // the row's nine, then the two coupled
    for (std::size_t i = 0; i < 9; ++i) {
        QVERIFY(marks[i].scene != meshLayer.m_sceneNodes[4].pt);
        QVERIFY(marks[i].scene != meshLayer.m_sceneNodes[9].pt);
        QVERIFY(unpack(marks[i].fill).rgb() != coupledColor.rgb());
    }
    const std::array<int, 2> coupledVertices = {4, 9};
    for (std::size_t k = 0; k < coupledVertices.size(); ++k) {
        const int v = coupledVertices[k];
        const MeshVertexMark &mark = marks[9 + k];
        QCOMPARE(mark.scene, meshLayer.m_sceneNodes[v].pt);
        QCOMPARE(mark.bed, double(meshLayer.mesh().vertices[v].z));
        QCOMPARE(unpack(mark.fill).rgb(), coupledColor.rgb());
        QCOMPARE(unpack(mark.fill).alpha(), 80); // 200 at the row's 0.5 and the layer's 0.8
        QCOMPARE(unpack(mark.outline).alpha(), 0);
        QCOMPARE(mark.outlineWidthPx, 0.0f);
        QCOMPARE(mark.sizePx, 7.0f);
        QCOMPARE(mark.shape, int(OpenSWMM::Render::MeshNodeStyle::Square));
    }

    // The row hidden: the coupled markers alone, behind the mesh layer's gate.
    row->setVisible(false);
    const std::vector<MeshVertexMarkGroup> alone = meshVertexMarks(nullptr, &meshLayer, 1.0);
    QCOMPARE(alone.size(), std::size_t(1));
    QCOMPARE(alone[0].marks.size(), std::size_t(2));
    QCOMPARE(alone[0].minCellAreaPx, meshLayer.vertexMinCellAreaPx());
    constexpr double kFar = 1e-3;
    QVERIFY(!meshMarksPass(alone[0], kFar));
    const std::vector<MeshVertexMarkGroup> far =
        meshVertexMarks(nullptr, &meshLayer, 1.0, nullptr, kFar);
    QCOMPARE(far.size(), std::size_t(1));
    QVERIFY(far[0].gated);
    QVERIFY(far[0].marks.empty());

    // Raised in 3D: the two, in the coupled look.
    const MeshViewSampling view{meshLayer.m_sceneBBox.adjusted(-1.0, -1.0, 1.0, 1.0), 7.0};
    QVERIFY(meshMarksPass(alone[0], view.pixelsPerUnit));
    const auto vertices = buildMeshVertices(nullptr, &meshLayer, 1.0, view, frame, nullptr);
    QVERIFY(vertices);
    const auto drawn = markersOf(*vertices);
    QCOMPARE(drawn.size(), std::size_t(2));
    for (const auto &[world, marker] : drawn) {
        Q_UNUSED(world);
        QCOMPARE(marker.fill, alone[0].marks[0].fill);
        QCOMPARE(marker.size, 7.0f);
    }

    // The coupled row hidden: the row marks every vertex, the coupled ones too.
    row->setVisible(true);
    coupled->setVisible(false);
    const std::vector<MeshVertexMarkGroup> rowsOnly = meshVertexMarks(nullptr, &meshLayer, 1.0);
    QCOMPARE(rowsOnly.size(), std::size_t(1));
    QCOMPARE(rowsOnly[0].marks.size(), std::size_t(11));
    for (const MeshVertexMark &mark : rowsOnly[0].marks)
        QVERIFY(unpack(mark.fill).rgb() != coupledColor.rgb());

    // Nothing coupled, no row shown: no group (2D draws nothing), the coupled row shown or not.
    coupled->setVisible(true);
    row->setVisible(false);
    QVERIFY(meshLayer.applyMeshVertexCoupledNode(4, QString()));
    QVERIFY(meshLayer.applyMeshVertexCoupledNode(9, QString()));
    QVERIFY(meshVertexMarks(nullptr, &meshLayer, 1.0).empty());
    QVERIFY(meshVertexMarks(nullptr, &meshLayer, 1.0, nullptr, kFar).empty()); // far too
}

namespace
{

/*!
 * \brief Phase 4A's groundwater deck (test_gwmapmarkers.cpp) on a bed 10 + 0.1 x + 0.2 y: two
 *        located sources (Well in cell 3, one-based; Spot at (2, 8)), two scoped ones (no
 *        marker) and two node beds, J1 at (5, 5) and O1 at (15, 5) with exchange off.
 */
const char *kGroundwaterDeck = R"INP([TITLE]
3D groundwater and coupled markers

[OPTIONS]
FLOW_UNITS CMS
FLOW_ROUTING DYNWAVE
START_DATE 01/01/2026
START_TIME 00:00:00
END_DATE 01/01/2026
END_TIME 01:00:00

[JUNCTIONS]
J1 8 3 0 0 0

[OUTFALLS]
O1 7 FREE NO

[CONDUITS]
C1 J1 O1 30 0.013 0 0 0

[XSECTIONS]
C1 CIRCULAR 0.5 0 0 0 1

[COORDINATES]
J1 5 5
O1 15 5

[POLLUTANTS]
Tracer MG/L 0 0 0 0 NO * 0 0 0

[2D_OPTIONS]
MAX_TIMESTEP 5
REPORT_2D NO

[2D_VERTICES]
0 0 10
10 0 11
20 0 12
20 10 14
10 10 13
0 10 12

[2D_TRIANGLES]
0 1 4 0.03 0 PAD
0 4 5 0.03 0 PAD
1 2 3 0.03 0 LAWN
1 3 4 0.03 0

[2D_AQUIFER_OPTIONS]
NODE_ENROLMENT ROWS

[2D_AQUIFER]
* 10 5 0.40 0.05 2

[2D_AQUIFER_NODE]
J1 AUTO
O1 AUTO EXCHANGE NO

[GW_TRANSPORT_OPTIONS]
TRANSPORT_POLLUTANTS YES

[GW_SOURCES]
Well  CELL 3  FLOW 0.0005  Tracer CONC 100
Spot  XY 2 8  FLOW 0.0001
All   *       FLOW 0.0001
Pad   TAG PAD FLOW 0.0001
)INP";

/*! \brief kGroundwaterDeck's mesh as the layer reads it, its vertex 4 (10, 10) coupled to J1. */
mesh::MeshResult groundwaterMesh()
{
    mesh::MeshResult m;
    for (auto p : {QPointF(0, 0), QPointF(10, 0), QPointF(20, 0), QPointF(20, 10), QPointF(10, 10),
                   QPointF(0, 10)})
        m.vertices.append({p, 10.0 + 0.1 * p.x() + 0.2 * p.y()});
    m.triangles = {{0, 1, 4}, {0, 4, 5}, {1, 2, 3}, {1, 3, 4}};
    m.vertices[4].coupledNode = QStringLiteral("J1");
    return m;
}

} // namespace

void TestSceneMesh::lidsAndGroundwaterMarkersStandAtEveryZoom()
{
    // Owner 2026-12-12 (the groundwater markers were not drawn in 3D): the blown-out lids and the
    // groundwater sources and node beds are marked as 2D's passes 5b and 5c draw them, at every
    // zoom (their own group, never gated), each at the bed under it (the mesh's planar
    // interpolation): a lid in the blown-out color and size with its light ring, in the shape
    // apart from the coupled markers'; a source a square, a bed a diamond, in their colors at the
    // markers' size; each at its row's opacity and the layer's. The deck is written under
    // tests/output/globe3d/p5/coupled_groundwater_marks.
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT "/coupled_groundwater_marks/") +
                        QString::fromLatin1(QTest::currentTestFunction());
    QVERIFY(QDir().mkpath(dir));
    QFile deck(dir + QStringLiteral("/model.inp"));
    QVERIFY(deck.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(deck.write(kGroundwaterDeck), qint64(qstrlen(kGroundwaterDeck)));
    deck.close();
    SWMMModelLayer model{QString()};
    model.setModelFilePath(deck.fileName());
    QList<QString> warnings;
    QList<QString> errors;
    QVERIFY2(model.loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));

    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DMeshLayer meshLayer(groundwaterMesh(), QStringLiteral("marks.2dm"));
    meshLayer.setInfiltrationModel(&model);
    meshLayer.setBlownOutNodes({QStringLiteral("J1")}, true);
    QCOMPARE(meshLayer.groundwaterSceneMarkers().size(), 4);
    QCOMPARE(meshLayer.blownOutMarkerPoints().size(), 1);
    auto *coupled = meshLayer.coupledNodeSublayer();
    auto *groundwater = meshLayer.groundwaterMarkerSublayer();
    QVERIFY(coupled && coupled->isVisible() && groundwater && groundwater->isVisible());
    meshLayer.meshNodeSublayer()->setVisible(false); // no vertex row: the coupled alone
    coupled->setOpacity(0.8);
    groundwater->setOpacity(0.8);
    groundwater->markerStyle()->setMarkerSizePx(11.0);
    meshLayer.setOpacity(0.5);
    const OpenSWMM::Render::CoupledNodeStyle &lid = *coupled->coupledStyle();
    const OpenSWMM::Render::GroundwaterMarkerStyle &gw = *groundwater->markerStyle();

    const auto alphaOf = [](const QColor &color) {
        return int(std::lround(color.alpha() * 0.8 * 0.5));
    };
    const auto check = [&](const MeshVertexMark &mark, const QPointF &scene, double bed,
                           const QColor &fill, int shape, float sizePx, const char *what) {
        QVERIFY2(mark.scene == scene, what);
        QVERIFY2(std::abs(mark.bed - bed) < 1e-4,
                 qPrintable(QStringLiteral("%1: bed %2, not %3").arg(what).arg(mark.bed).arg(bed)));
        QVERIFY2(unpack(mark.fill).rgb() == fill.rgb(), what);
        QVERIFY2(unpack(mark.fill).alpha() == alphaOf(fill), what);
        QVERIFY2(mark.shape == shape, what);
        QVERIFY2(mark.sizePx == sizePx, what);
    };
    const auto checkEveryZoom = [&](const MeshVertexMarkGroup &group) {
        QVERIFY(!group.gated);
        QCOMPARE(group.marks.size(), std::size_t(5)); // the lid, then the four in their order
        const int coupledShape = int(meshLayer.meshNodeSublayer()->nodeStyle()->shape());
        const MeshVertexMark &blown = group.marks[0];
        check(blown, QPointF(10, -10), 13.0, lid.blownOutColor(),
              OpenSWMM::Render::CoupledNodeStyle::blownOutShape(coupledShape),
              float(lid.blownOutSizePx()), "the lid");
        QCOMPARE(unpack(blown.outline).rgb(), QColor(255, 255, 255).rgb());
        QCOMPARE(unpack(blown.outline).alpha(), alphaOf(QColor(255, 255, 255, 230)));
        QCOMPARE(blown.outlineWidthPx, 0.75f);
        const int square = int(OpenSWMM::Render::MarkerShape::Square);
        const int diamond = int(OpenSWMM::Render::MarkerShape::Diamond);
        const auto &scene = meshLayer.groundwaterSceneMarkers();
        check(group.marks[1], scene[0].pt, 10.0 + 0.1 * 50.0 / 3.0 + 0.2 * 10.0 / 3.0,
              gw.sourceColor(), square, 11.0f, "Well, at its cell's centroid");
        check(group.marks[2], QPointF(2, -8), 11.8, gw.sourceColor(), square, 11.0f, "Spot");
        check(group.marks[3], QPointF(5, -5), 11.5, gw.bedColor(), diamond, 11.0f, "J1's bed");
        check(group.marks[4], QPointF(15, -5), 12.5, gw.noExchangeColor(), diamond, 11.0f,
              "O1's bed, exchange off");
        for (std::size_t i = 1; i < group.marks.size(); ++i) {
            QCOMPARE(unpack(group.marks[i].outline).alpha(), 0);
            QCOMPARE(group.marks[i].outlineWidthPx, 0.0f);
        }
    };

    // Near: the coupled vertex's group (behind the gate), then the every-zoom group.
    const std::vector<MeshVertexMarkGroup> near = meshVertexMarks(nullptr, &meshLayer, 1.0);
    QCOMPARE(near.size(), std::size_t(2));
    QCOMPARE(near[0].marks.size(), std::size_t(1));
    QCOMPARE(near[0].marks[0].scene, QPointF(10, -10));
    checkEveryZoom(near[1]);
    if (QTest::currentTestFailed())
        return;

    // Far: the coupled vertex waits for the zoom; the lid and the groundwater markers do not.
    constexpr double kFar = 1e-3;
    const std::vector<MeshVertexMarkGroup> far =
        meshVertexMarks(nullptr, &meshLayer, 1.0, nullptr, kFar);
    QCOMPARE(far.size(), std::size_t(2));
    QVERIFY(far[0].gated);
    QVERIFY(far[0].marks.empty());
    checkEveryZoom(far[1]);
    if (QTest::currentTestFailed())
        return;
    const MeshViewSampling view{meshLayer.m_sceneBBox.adjusted(-1.0, -1.0, 1.0, 1.0), kFar};
    const auto vertices = buildMeshVertices(nullptr, &meshLayer, 1.0, view, frame, nullptr);
    QVERIFY(vertices);
    QCOMPARE(markersOf(*vertices).size(), std::size_t(5));

    // Each row hides its own: the groundwater row its four, the coupled row the lid.
    groundwater->setVisible(false);
    const std::vector<MeshVertexMarkGroup> lidOnly =
        meshVertexMarks(nullptr, &meshLayer, 1.0, nullptr, kFar);
    QCOMPARE(lidOnly.size(), std::size_t(2));
    QCOMPARE(lidOnly[1].marks.size(), std::size_t(1));
    QCOMPARE(lidOnly[1].marks[0].scene, QPointF(10, -10));
    coupled->setVisible(false);
    QVERIFY(meshVertexMarks(nullptr, &meshLayer, 1.0, nullptr, kFar).empty());

    // A hidden layer: none.
    coupled->setVisible(true);
    groundwater->setVisible(true);
    meshLayer.setVisible(false);
    QVERIFY(meshVertexMarks(nullptr, &meshLayer, 1.0).empty());
}

void TestSceneMesh::theRingAndTheCoupledCellsAreFlagged()
{
    // Owner 2026-12-12 (the boundary conditions and coupled cells in 3D): the shown mesh layer's
    // coupled cells carry flag bit 1 and its ring edges a code in bits 1-3 (a BC type 1-6; 7 a
    // boundary Wall), the selection's bit 0 kept beside them; the palette at the rows' opacity
    // and the layer's; a hidden type marks nothing (2D's wireframe draws it), a hidden row or
    // layer none; the results' selection marks the same over the same geometry.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    const auto geometry = buildMeshSnapshot(meshLayer, frame, nullptr, 1.0);
    QVERIFY(geometry);
    const auto &cells = meshLayer.mesh().triangles;
    // The (cell, local) slot of the edge between vertices a and b.
    const auto slotOf = [&](int a, int b) {
        for (int c = 0; c < int(cells.size()); ++c)
            for (int k = 0; k < cells[c].vertexCount(); ++k) {
                int p = -1;
                int q = -1;
                mesh::edgeEndpoints(cells[c], k, p, q);
                if ((p == a && q == b) || (p == b && q == a))
                    return mesh::edgeSlot(c, k);
            }
        return -1;
    };
    const auto edgeOf = [&](int slot) {
        return geometry
            ->cellEdges[std::size_t(mesh::slotCell(slot))][std::size_t(mesh::slotLocal(slot))];
    };
    // The south boundary's first edge an outlet, the quad's east edge a stage, its north edge a
    // rating curve (hidden below); the other seven boundary edges stay Walls.
    using Type = mesh::MeshBCTypes::Type;
    const int outlet = slotOf(0, 1);
    const int stage = slotOf(9, 10);
    const int rating = slotOf(10, 5);
    QVERIFY(outlet >= 0 && stage >= 0 && rating >= 0);
    const auto setBc = [&](int slot, Type type) {
        mesh::MeshEdgeBC bc;
        bc.type = type;
        return meshLayer.applyMeshEdgeBC(mesh::slotCell(slot), mesh::slotLocal(slot), bc);
    };
    QVERIFY(setBc(outlet, Type::NormalFlow));
    QVERIFY(setBc(stage, Type::SpecifiedStageConst));
    QVERIFY(setBc(rating, Type::RatingCurve));
    std::vector<int> walls;
    for (int c = 0; c < int(cells.size()); ++c)
        for (int k = 0; k < cells[c].vertexCount(); ++k) {
            const int slot = mesh::edgeSlot(c, k);
            if (meshLayer.isBoundaryEdge(c, k) && slot != outlet && slot != stage && slot != rating)
                walls.push_back(slot);
        }
    QCOMPARE(walls.size(), std::size_t(7));
    mesh::CellCoupling a;
    a.tri = 3;
    a.nodeId = QStringLiteral("J1");
    mesh::CellCoupling b;
    b.tri = 8;
    b.nodeId = QStringLiteral("J2");
    meshLayer.applyCellCouplings({a, b});
    meshLayer.setHighlightedTriangles({8});
    meshLayer.setHighlightedEdges({stage});

    auto *bcRow = meshLayer.meshBcSublayer();
    auto *coupledRow = meshLayer.coupledCellSublayer();
    QVERIFY(bcRow && bcRow->isVisible() && bcRow->bcStyle());
    QVERIFY(coupledRow && coupledRow->isVisible() && coupledRow->coupledStyle());
    bcRow->bcStyle()->setBcTypeVisible(int(Type::RatingCurve), false);
    bcRow->setOpacity(0.5);
    coupledRow->setOpacity(0.5);
    meshLayer.setOpacity(0.8);

    const auto selection = buildMeshSelection(meshLayer, geometry.get(), &frame);
    QVERIFY(selection);
    QCOMPARE(selection->edgeFlags.size(), geometry->edgeSlopes.size());
    QCOMPARE(int(selection->edgeFlags[edgeOf(outlet)]), 1 << 1);
    QCOMPARE(int(selection->edgeFlags[edgeOf(stage)]), (2 << 1) | 1); // selected too
    QCOMPARE(int(selection->edgeFlags[edgeOf(rating)]), 0);           // hidden: the wireframe's
    for (const int slot : walls)
        QCOMPARE(int(selection->edgeFlags[edgeOf(slot)]), 7 << 1);
    QCOMPARE(selection->ringEdges, 9);
    QCOMPARE(selection->selectedEdges, 1);
    int ringed = 0;
    for (const quint8 flag : selection->edgeFlags)
        ringed += (flag >> 1) != 0u ? 1 : 0;
    QCOMPARE(ringed, 9); // no interior edge
    QCOMPARE(int(selection->flags[3]), 2);
    QCOMPARE(int(selection->flags[8]), 3); // coupled and selected
    QCOMPARE(selection->coupledCells, 2);
    QCOMPARE(selection->selectedCount, 1);
    for (int c = 0; c < int(cells.size()); ++c)
        if (c != 3 && c != 8)
            QCOMPARE(int(selection->flags[std::size_t(c)]), 0);

    // The palette: each color at 0.5 x 0.8 of its alpha; the Wall's width the wireframe's.
    const OpenSWMM::Render::MeshBcStyle &bc = *bcRow->bcStyle();
    const auto faded = [](const QColor &color) {
        QColor c = color.toRgb();
        c.setAlpha(int(std::lround(c.alpha() * 0.4)));
        return c.rgba();
    };
    for (int t = 1; t < 7; ++t) {
        QCOMPARE(unpack(selection->ringColors[std::size_t(t)]).rgba(), faded(bc.bcColorForType(t)));
        QCOMPARE(selection->ringWidths[std::size_t(t)], float(bc.bcWidthForType(t)));
    }
    QCOMPARE(unpack(selection->ringColors[7]).rgba(), faded(bc.wallColor()));
    QCOMPARE(selection->ringWidths[7], 0.0f);
    const OpenSWMM::Render::CoupledCellStyle &coupled = *coupledRow->coupledStyle();
    QCOMPARE(unpack(selection->coupledFill).rgba(), faded(coupled.fillColor()));
    QCOMPARE(unpack(selection->coupledOutline).rgba(), faded(coupled.outlineColor()));
    QCOMPARE(selection->coupledOutlineWidthPx, float(coupled.outlineWidthPx()));

    // The results' selection over the same geometry marks the same.
    SWMM2DResultsLayer results;
    showDepthFill(results, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    const auto overResults = buildMeshSelection(results, &meshLayer, geometry.get(), &frame);
    QVERIFY(overResults);
    QVERIFY(overResults->edgeFlags == selection->edgeFlags);
    QCOMPARE(int(overResults->flags[3]), 2);
    QCOMPARE(overResults->ringEdges, 9);
    QCOMPARE(overResults->coupledCells, 2);

    // No Wall codes with the Wall hidden; none of either row hidden; none of a hidden layer.
    bcRow->bcStyle()->setWallVisible(false);
    QCOMPARE(buildMeshSelection(meshLayer, geometry.get(), &frame)->ringEdges, 2);
    bcRow->setVisible(false);
    coupledRow->setVisible(false);
    const auto hidden = buildMeshSelection(meshLayer, geometry.get(), &frame);
    QCOMPARE(hidden->ringEdges, 0);
    QCOMPARE(hidden->coupledCells, 0);
    QCOMPARE(int(hidden->edgeFlags[edgeOf(stage)]), 1); // the selection alone
    QCOMPARE(int(hidden->flags[8]), 1);
    bcRow->setVisible(true);
    coupledRow->setVisible(true);
    meshLayer.setVisible(false);
    const auto none = buildMeshSelection(meshLayer, geometry.get(), &frame);
    QCOMPARE(none->ringEdges, 0);
    QCOMPARE(none->coupledCells, 0);
}

void TestSceneMesh::theRingAndTheCoupledCellsAreDrawn()
{
    // Owner 2026-12-12 (the boundary conditions and coupled cells in 3D): over the results, the
    // mesh layer's outlet edge wears its type's color with no wireframe drawn (every zoom, as 2D's
    // ring), a Wall edge only the wireframe's look until a wireframe draws, then the Wall color;
    // a coupled cell its fill at its center. Pictures under outputDir() for review.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    const auto &cells = meshLayer.mesh().triangles;
    const auto slotOf = [&](int a, int b) {
        for (int c = 0; c < int(cells.size()); ++c)
            for (int k = 0; k < cells[c].vertexCount(); ++k) {
                int p = -1;
                int q = -1;
                mesh::edgeEndpoints(cells[c], k, p, q);
                if ((p == a && q == b) || (p == b && q == a))
                    return mesh::edgeSlot(c, k);
            }
        return -1;
    };
    const int outlet = slotOf(0, 1);
    QVERIFY(outlet >= 0);
    mesh::MeshEdgeBC bc;
    bc.type = mesh::MeshBCTypes::Type::NormalFlow;
    QVERIFY(meshLayer.applyMeshEdgeBC(mesh::slotCell(outlet), mesh::slotLocal(outlet), bc));
    mesh::CellCoupling coupling;
    coupling.tri = 3;
    coupling.nodeId = QStringLiteral("J1");
    meshLayer.applyCellCouplings({coupling});
    const OpenSWMM::Render::MeshBcStyle &bcStyle = *meshLayer.meshBcSublayer()->bcStyle();
    const OpenSWMM::Render::CoupledCellStyle &cellStyle =
        *meshLayer.coupledCellSublayer()->coupledStyle();

    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    const auto geometry = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(geometry);
    pass->setMesh(geometry);
    pass->setColors(buildMeshColors(layer));
    pass->setEdgeStyle(0.0, Qt::transparent);
    const QImage plain = offscreen.draw(renderer, input);
    QVERIFY(!plain.isNull());

    // An outline wide enough to cover, whole, a pixel two steps in from a coupled cell's edge.
    meshLayer.coupledCellSublayer()->coupledStyle()->setOutlineWidthPx(8.0);
    pass->setSelection(buildMeshSelection(layer, &meshLayer, geometry.get(), &frame));
    const QImage marked = offscreen.draw(renderer, input);
    QVERIFY(!marked.isNull());
    QVERIFY(pass->stats().ringEdges > 1);
    QCOMPARE(pass->stats().coupledCells, 1);
    plain.save(outputDir() + QStringLiteral("/ring-none.png"));
    marked.save(outputDir() + QStringLiteral("/ring-outlet-coupled3.png"));

    // The outlet's midpoint in the normal-flow color; cell 3's center in the coupled fill; a
    // Wall edge (the west boundary, vertices 0-3) as it was, no wireframe drawing.
    const QPoint outletAt = pixelOf(camera, edgeMidpoint(layer, frame, 0, 1));
    const QColor expectedOutlet = over(bcStyle.bcColorForType(1), plain.pixelColor(outletAt));
    QVERIFY2(colorDistance(marked.pixelColor(outletAt), expectedOutlet) <= 24,
             qPrintable(QStringLiteral("outlet %1, expected %2")
                            .arg(marked.pixelColor(outletAt).name(), expectedOutlet.name())));
    const QPoint center3 = pixelOf(camera, cellCenter(layer, frame, 3));
    const QColor expectedFill = over(cellStyle.fillColor(), plain.pixelColor(center3));
    QVERIFY2(colorDistance(marked.pixelColor(center3), expectedFill) <= 8,
             qPrintable(QStringLiteral("coupled center %1, expected %2")
                            .arg(marked.pixelColor(center3).name(), expectedFill.name())));
    // Its outline along its edges, inside it: two pixels in from its first edge's midpoint.
    int p = -1;
    int q = -1;
    mesh::edgeEndpoints(cells[3], 0, p, q);
    const Vec3d edgeAt = edgeMidpoint(layer, frame, p, q);
    const Vec3d centerAt = cellCenter(layer, frame, 3);
    const QPoint inward = center3 - pixelOf(camera, edgeAt);
    const QPoint outlineAt =
        pixelOf(camera, edgeAt + (centerAt - edgeAt) * (2.0 / std::hypot(inward.x(), inward.y())));
    const QColor expectedOutline =
        over(cellStyle.outlineColor(), over(cellStyle.fillColor(), plain.pixelColor(outlineAt)));
    QVERIFY2(colorDistance(marked.pixelColor(outlineAt), expectedOutline) <= 24,
             qPrintable(QStringLiteral("coupled outline %1, expected %2")
                            .arg(marked.pixelColor(outlineAt).name(), expectedOutline.name())));
    const QPoint center0 = pixelOf(camera, cellCenter(layer, frame, 0));
    // The Wall edge runs north-south and its midpoint can round to a pixel just outside the
    // mesh: one pixel in, toward cell 0.
    QPoint wallAt = pixelOf(camera, edgeMidpoint(layer, frame, 0, 3));
    wallAt.rx() += center0.x() > wallAt.x() ? 1 : -1;
    QVERIFY(colorDistance(marked.pixelColor(wallAt), plain.pixelColor(wallAt)) <= 2);
    QVERIFY(colorDistance(marked.pixelColor(center0), plain.pixelColor(center0)) <= 2);

    // A wireframe drawing: the Wall edge in the Wall color (a 6 px stroke covers that pixel).
    pass->setEdgeStyle(6.0, QColor(0, 0, 0, 255));
    const QImage wired = offscreen.draw(renderer, input);
    wired.save(outputDir() + QStringLiteral("/ring-wireframe.png"));
    const QColor expectedWall = over(bcStyle.wallColor(), plain.pixelColor(wallAt));
    QVERIFY2(colorDistance(wired.pixelColor(wallAt), expectedWall) <= 24,
             qPrintable(QStringLiteral("wall %1, expected %2")
                            .arg(wired.pixelColor(wallAt).name(), expectedWall.name())));

    // Far away (cells about 4 px across, under MeshPass::kEdgeFadePixels): the wireframe faded
    // out, the outlet still in its color (2D draws the ring at every zoom). The coupled cell
    // hidden, so the ring is all that differs.
    SceneCameraModel far;
    lookDown(far, frame);
    Vec3d center;
    QVERIFY(frame.canvasToWorld(kX0 + 15.0, kY0 + 10.0, bedAt(kX0 + 15.0, kY0 + 10.0), center));
    far.lookAt(center, 600.0, 0.0, 0.0);
    const GlobeRenderer::FrameInput farInput = inputFor(far);
    meshLayer.coupledCellSublayer()->setVisible(false);
    pass->setEdgeStyle(0.0, Qt::transparent);
    pass->setSelection(buildMeshSelection(layer, &meshLayer, geometry.get(), &frame));
    const QImage farRing = offscreen.draw(renderer, farInput);
    meshLayer.meshBcSublayer()->setVisible(false);
    pass->setSelection(buildMeshSelection(layer, &meshLayer, geometry.get(), &frame));
    const QImage farPlain = offscreen.draw(renderer, farInput);
    pass->setEdgeStyle(2.0, QColor(0, 0, 0, 255));
    const QImage farWired = offscreen.draw(renderer, farInput);
    QVERIFY(!farRing.isNull() && !farPlain.isNull() && !farWired.isNull());
    farRing.save(outputDir() + QStringLiteral("/ring-far-600m.png"));
    int wireframe = 0;
    int green = 0;
    for (int y = 0; y < farPlain.height(); ++y)
        for (int x = 0; x < farPlain.width(); ++x) {
            const QColor under = farPlain.pixelColor(x, y);
            if (colorDistance(farWired.pixelColor(x, y), under) > 24)
                ++wireframe;
            const QColor ring = farRing.pixelColor(x, y);
            if (colorDistance(ring, under) > 24 && ring.green() > ring.red() &&
                ring.green() > ring.blue())
                ++green;
        }
    qInfo("far: %d wireframe pixels, %d of the outlet's", wireframe, green);
    QVERIFY2(wireframe == 0, "the wireframe did not fade out far away");
    QVERIFY2(green >= 2, "the outlet's ring did not draw far away");
    meshLayer.meshBcSublayer()->setVisible(true);
    meshLayer.coupledCellSublayer()->setVisible(true);

    // The rows hidden: as it was.
    meshLayer.meshBcSublayer()->setVisible(false);
    meshLayer.coupledCellSublayer()->setVisible(false);
    pass->setEdgeStyle(0.0, Qt::transparent);
    pass->setSelection(buildMeshSelection(layer, &meshLayer, geometry.get(), &frame));
    const QImage hidden = offscreen.draw(renderer, input);
    QVERIFY(colorDistance(hidden.pixelColor(outletAt), plain.pixelColor(outletAt)) <= 2);
    QVERIFY(colorDistance(hidden.pixelColor(center3), plain.pixelColor(center3)) <= 2);
    renderer.release();
}

void TestSceneMesh::theMeshTakesItsPlacement()
{
    // Mesh drape (owner 2026-12-09, the 2D mesh combo on View > 3D Display; explicit since
    // 2026-12-10): On the ground stands a vertex on the ground (the terrain, else the plane at
    // the base height); At its bed elevations at its bed, a terrain or not, which is where an
    // untouched height field puts it. A bed of 22 m, a terrain at 27 m, both twice about 10 m.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    QVERIFY(frame.isGlobe());
    const QPointF scene(kX0 + 5.0, -(kY0 + 5.0));
    constexpr double kBed = 22.0;
    constexpr double kAtBed = 10.0 + (kBed - 10.0) * 2.0;     // 34 m
    constexpr double kOnTerrain = 10.0 + (27.0 - 10.0) * 2.0; // 44 m
    HeightField relief;
    relief.setRelief(2.0, 10.0);
    QCOMPARE(relief.meshPlacement(), MeshPlacement::AtBed);
    QCOMPARE(meshDisplayedHeight(scene, kBed, frame, &relief), kAtBed);
    const auto height = [&](MeshPlacement placement) {
        relief.setMeshPlacement(placement);
        return meshDisplayedHeight(scene, kBed, frame, &relief);
    };
    QVERIFY(!relief.hasTerrain());
    QCOMPARE(height(MeshPlacement::Draped), 10.0);
    QCOMPARE(height(MeshPlacement::AtBed), kAtBed);
    PlateauHeights plateau(27.0f);
    relief.setProvider(&plateau);
    QVERIFY(relief.hasTerrain());
    QCOMPARE(height(MeshPlacement::Draped), kOnTerrain);
    QCOMPARE(height(MeshPlacement::AtBed), kAtBed);
    QCOMPARE(meshDisplayedHeight(scene, kBed, frame, nullptr), kBed); // no relief: the bed as is
}

void TestSceneMesh::arrowsRideTheWaterInEveryPlacement()
{
    // Owner 2026-12-09 ("Ride the water"): whatever the mesh's placement, each corner of an arrow
    // stands on the water at its level: its cell's depth over the bed under it, exaggerated about
    // the base height as the water is (the bed slopes across one arrow, so its corners differ),
    // never on the ground: over RampHeights (120 m and up; the beds 20-24.5 m) the arrows lie far
    // under the terrain, which hides them as it hides the water.
    constexpr double kExaggeration = 2.0;
    constexpr double kBase = 100.0;
    constexpr float kDepth = 1.5f;
    constexpr double kTolerance = 0.02;
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    auto *row = showArrows(layer, kDepth);
    QVERIFY(row);
    const MeshViewSampling view = wholeMesh(layer);
    const auto geometry = layer.resultVectorGeometry(row, view.footprint, view.pixelsPerUnit);
    QVERIFY(!geometry.arrows.empty());
    // Empty when every 2D arrow is drawn on the water; spread: the most an arrow's corner heights
    // differ; under: the least a corner lies under the terrain.
    double spread = 0.0;
    double under = INFINITY;
    const auto check = [&](const HeightField &relief) {
        spread = 0.0;
        under = INFINITY;
        const auto arrows = buildMeshArrows(layer, view, frame, &relief);
        if (!arrows)
            return QStringLiteral("no arrows");
        const std::vector<WorldArrow> drawn = arrowsOf(*arrows);
        if (drawn.size() != geometry.arrows.size())
            return QStringLiteral("%1 arrows, 2D %2").arg(drawn.size()).arg(geometry.arrows.size());
        for (const auto &arrow : geometry.arrows) {
            const WorldArrow *match =
                arrowAt(drawn, onTheWater(frame, arrow.tip, kDepth, &relief), kTolerance);
            if (!match)
                return QStringLiteral("no arrow tip on the water at (%1, %2)")
                    .arg(arrow.tip.x(), 0, 'f', 2)
                    .arg(arrow.tip.y(), 0, 'f', 2);
            double low = INFINITY;
            double high = -INFINITY;
            for (const Vec3d &corner : match->corners) {
                const double off = overTheWater(frame, corner, kDepth, &relief);
                if (!(std::abs(off) <= kTolerance))
                    return QStringLiteral("a corner %1 m off the water's level")
                        .arg(off, 0, 'f', 3);
                const GeoPoint g = GeoFrame::geodeticFromEcef(corner);
                low = std::min(low, g.height);
                high = std::max(high, g.height);
                under = std::min(under, relief.heightAt(g.lon, g.lat) - g.height);
            }
            spread = std::max(spread, high - low);
        }
        return QString();
    };

    RampHeights ramp;
    HeightField relief;
    relief.setProvider(&ramp);
    relief.setRelief(kExaggeration, kBase);
    for (const MeshPlacement placement : {MeshPlacement::Draped, MeshPlacement::AtBed}) {
        relief.setMeshPlacement(placement);
        const QString failure = check(relief);
        QVERIFY2(failure.isEmpty(),
                 qPrintable(QStringLiteral("placement %1: ").arg(int(placement)) + failure));
        QVERIFY2(spread > 0.1, "the bed is level across every arrow: the test shows nothing");
        QVERIFY2(under > 100.0, "an arrow is not far under the terrain: the test shows nothing");
    }
    HeightField plane;
    plane.setRelief(kExaggeration, kBase);
    plane.setMeshPlacement(MeshPlacement::Draped);
    QVERIFY(!plane.hasTerrain() && plane.meshOnGround());
    const QString failure = check(plane);
    QVERIFY2(failure.isEmpty(), qPrintable(QStringLiteral("draped on the plane: ") + failure));
}

void TestSceneMesh::fieldShadingFollowsThe2DRules()
{
    // One triangle 100 px wide whose value is x / 100, so 0.01 per pixel.
    const std::array<QPointF, 3> corners{QPointF(0.0, 0.0), QPointF(100.0, 0.0),
                                         QPointF(0.0, 100.0)};
    const auto at = [&](const MeshFieldLayer &layer, double x, double y = 2.0) {
        return shadeMeshField(layer, 0, corners, QPointF(x, y));
    };

    // Bands (scalarband.frag): the levels at or below the value; nothing under the lower limit,
    // at or below the cutoff or over the upper limit.
    MeshFieldLayer bands;
    bands.kind = MeshFieldLayer::Kind::Bands;
    bands.values = {{0.0f, 1.0f, 0.0f}};
    bands.levels = {0.25, 0.5, 0.75};
    bands.levelColors = {qRgba(10, 0, 0, 255), qRgba(0, 20, 0, 255), qRgba(0, 0, 30, 255),
                         qRgba(40, 40, 40, 128)};
    bands.cutoff = 0.0;
    bands.lowerLimit = 0.1;
    bands.upperLimit = 0.9;
    QCOMPARE(at(bands, 5.0), QRgb(0));
    QCOMPARE(at(bands, 20.0), bands.levelColors[0]);
    QCOMPARE(at(bands, 24.5), bands.levelColors[0]);
    QCOMPARE(at(bands, 25.5), bands.levelColors[1]);
    QCOMPARE(at(bands, 60.0), bands.levelColors[2]);
    QCOMPARE(at(bands, 80.0), bands.levelColors[3]);
    QCOMPARE(at(bands, 95.0), QRgb(0));
    bands.upperLimit = std::numeric_limits<double>::infinity();
    QCOMPARE(at(bands, 95.0), bands.levelColors[3]); // the top band saturates
    bands.cutoff = 0.3;
    QCOMPARE(at(bands, 29.0), QRgb(0));
    QCOMPARE(at(bands, 31.0), bands.levelColors[1]);
    bands.values = {{0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f}};
    QCOMPARE(at(bands, 60.0), QRgb(0)); // a corner without a value: nothing

    // Isolines: within the half width of a level in pixels, faded over one more.
    MeshFieldLayer lines;
    lines.kind = MeshFieldLayer::Kind::Isolines;
    lines.values = {{0.0f, 1.0f, 0.0f}};
    lines.levels = {0.5};
    lines.halfWidths = {1.0f};
    lines.levelColors = {qRgba(100, 50, 20, 200)};
    QCOMPARE(at(lines, 50.0), lines.levelColors[0]);
    QCOMPARE(at(lines, 49.5), lines.levelColors[0]);
    QCOMPARE(at(lines, 51.0), qRgba(50, 25, 10, 100));
    QCOMPARE(at(lines, 52.0), QRgb(0));
    QCOMPARE(at(lines, 20.0), QRgb(0));
    // An index line is wider: 2 px from it still draws, 2 px from a thin one does not.
    lines.levels = {0.3, 0.6};
    lines.halfWidths = {0.5f, 2.0f};
    QCOMPARE(at(lines, 32.0), QRgb(0));
    QCOMPARE(at(lines, 62.0), qRgba(50, 25, 10, 100));
    // A steeper value: the lines sit closer, as wide in pixels.
    lines.values = {{0.0f, 2.0f, 0.0f}};
    QCOMPARE(at(lines, 30.0), lines.levelColors[0]);
    QCOMPARE(at(lines, 32.0), qRgba(50, 25, 10, 100));
    QCOMPARE(at(lines, 33.0), QRgb(0));

    // Colors: the corners mixed across the triangle (Gouraud), premultiplied.
    MeshFieldLayer fill;
    fill.kind = MeshFieldLayer::Kind::Colors;
    fill.colors = {{qRgba(200, 0, 0, 200), qRgba(0, 100, 0, 100), qRgba(0, 0, 50, 50)}};
    QCOMPARE(shadeMeshField(fill, 0, corners, QPointF(0.0, 0.0)), fill.colors[0][0]);
    QCOMPARE(shadeMeshField(fill, 0, corners, QPointF(100.0 / 3.0, 100.0 / 3.0)),
             qRgba(67, 33, 17, 117));
    // With values: nothing at or below the cutoff, the below color under the lower limit.
    fill.values = {{0.0f, 1.0f, 0.0f}};
    fill.cutoff = 0.1;
    fill.lowerLimit = 0.4;
    fill.belowColor = qRgba(5, 5, 5, 5);
    QCOMPARE(at(fill, 5.0), QRgb(0));
    QCOMPARE(at(fill, 30.0), fill.belowColor);
    QCOMPARE(at(fill, 98.0), qRgba(0, 98, 1, 99));
    // No triangle, or a degenerate one: nothing.
    QCOMPARE(shadeMeshField(fill, 1, corners, QPointF(10.0, 10.0)), QRgb(0));
    const std::array<QPointF, 3> line{QPointF(0.0, 0.0), QPointF(50.0, 0.0), QPointF(100.0, 0.0)};
    QCOMPARE(shadeMeshField(fill, 0, line, QPointF(50.0, 0.0)), QRgb(0));
}

void TestSceneMesh::depthFieldsFollowTheirRows()
{
    using namespace OpenSWMM::Render;
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(),
                  {{0.0f, 0.3f, 0.5f, 0.7f, 0.9f, 1.1f, 1.3f, 1.5f, 1.7f}});
    layer.cellDepthFillSublayer()->setVisible(false);
    ContourBandSublayer *bandRow = layer.contourBandSublayer();
    bandRow->setVisible(true);
    bandRow->setOpacity(0.6);
    const std::vector<std::array<float, 3>> corners = drawnCornerDepths(layer);
    QVERIFY(std::any_of(corners.begin(), corners.end(),
                        [](const std::array<float, 3> &d) { return std::isfinite(d[0]); }));
    const double maxDepth = std::max(layer.maxDepth(), 1e-9);

    // The smooth band row: one Bands layer of 2D's band classes over the corners' depths.
    auto fields = buildMeshFields(layer);
    QVERIFY(fields);
    QCOMPARE(fields->triangles, layer.triVertexIndices().size());
    QCOMPARE(rowsOf(fields.get()), QStringList{bandRow->id()});
    const MeshFieldLayer &bands = fields->layers.front();
    QCOMPARE(bands.kind, MeshFieldLayer::Kind::Bands);
    const ClassificationScheme &bandScheme = bandRow->bandStyle()->scheme();
    const QVector<double> edges =
        bandScheme.levelEdges(0.0, maxDepth, layer.depthClassificationSamples(bandScheme));
    QVERIFY(edges.size() >= 3);
    QCOMPARE(bands.levels, std::vector<double>(edges.begin() + 1, edges.end() - 1));
    const int bandCount = int(edges.size()) - 1;
    QCOMPARE(int(bands.levelColors.size()), bandCount);
    for (int i = 0; i < bandCount; ++i) {
        QColor color = bandRow->bandStyle()->colorForBand(i, bandCount);
        color.setAlphaF(float(color.alphaF() * 0.6));
        QCOMPARE(bands.levelColors[std::size_t(i)], premultiplied(color));
    }
    QCOMPARE(bands.cutoff, 0.0);
    QCOMPARE(bands.lowerLimit, std::max(edges.front(), 0.0));
    QVERIFY(sameCorners(bands.values, corners));

    // The view that draws the fields leaves the band row off the cells; others keep it.
    const auto whole = buildMeshColors(layer);
    QVERIFY(
        std::any_of(whole->colors.begin(), whole->colors.end(), [](quint32 c) { return c != 0; }));
    const auto apart = buildMeshColors(layer, nullptr, nullptr, true);
    QVERIFY(
        std::all_of(apart->colors.begin(), apart->colors.end(), [](quint32 c) { return c == 0; }));
    // Flat bands are no field: the cells carry them.
    bandRow->bandStyle()->setSmoothBands(false);
    QVERIFY(!buildMeshFields(layer));
    QCOMPARE(buildMeshColors(layer, nullptr, nullptr, true)->colors, whole->colors);
    bandRow->bandStyle()->setSmoothBands(true);

    // Isolines: 2D's levels, every second line wider by count, the color at the row's opacity.
    IsolineSublayer *lineRow = layer.isolineSublayer();
    lineRow->setVisible(true);
    lineRow->setOpacity(0.5);
    IsolineStyle *lineStyle = lineRow->isolineStyle();
    lineStyle->setLineWidthPx(1.0);
    lineStyle->setIndexEvery(2);
    lineStyle->setIndexWidthPx(3.0);
    lineStyle->setColor(QColor(10, 20, 30, 200));
    fields = buildMeshFields(layer);
    QVERIFY(fields);
    const MeshFieldLayer *lines = fieldOf(*fields, lineRow->id());
    QVERIFY(lines);
    QCOMPARE(lines->kind, MeshFieldLayer::Kind::Isolines);
    std::vector<double> levels = lineStyle->levelsForRange(
        0.0, maxDepth, layer.depthClassificationSamples(lineStyle->scheme()));
    QVERIFY(levels.size() >= 2);
    QCOMPARE(lines->levels, levels);
    QCOMPARE(lines->halfWidths.size(), levels.size());
    for (std::size_t i = 0; i < levels.size(); ++i)
        QCOMPARE(lines->halfWidths[i], (i + 1) % 2 == 0 ? 1.5f : 0.5f);
    QCOMPARE(lines->levelColors, std::vector<QRgb>{premultiplied(QColor(10, 20, 30, 100))});
    QVERIFY(sameCorners(lines->values, corners));
    lineStyle->setLineWidthPx(0.2); // at least half a pixel, as 2D draws them
    QCOMPARE(fieldOf(*buildMeshFields(layer), lineRow->id())->halfWidths.front(), 0.25f);
    lineStyle->setDashPattern(Qt::NoPen);
    QVERIFY(!fieldOf(*buildMeshFields(layer), lineRow->id()));
    lineStyle->setDashPattern(Qt::DashLine); // dashes draw solid
    QVERIFY(fieldOf(*buildMeshFields(layer), lineRow->id()));
    lineRow->setVisible(false);

    // The smooth depth fill, continuous: the ramp at each corner raised to its start, nothing
    // at or below the dry cutoff, nothing under the range without a below color.
    SmoothDepthFillSublayer *smoothRow = layer.smoothDepthFillSublayer();
    smoothRow->setVisible(true);
    smoothRow->setOpacity(0.6);
    ScalarFillStyle *smooth = smoothRow->fillStyle();
    smooth->setClassified(false);
    smooth->setUseCustomRange(true);
    smooth->setRangeMin(1.0); // over the shallow corners, so they take the ramp's start
    smooth->setRangeMax(1.6);
    fields = buildMeshFields(layer);
    QVERIFY(fields);
    const MeshFieldLayer *fill = fieldOf(*fields, smoothRow->id());
    QVERIFY(fill);
    QCOMPARE(fill->kind, MeshFieldLayer::Kind::Colors);
    const auto [vMin, vMax] = layer.depthFillRange(smooth, 0.0);
    const ClassificationColorSampler ramp(smooth->scheme(), vMin, vMax, 0);
    QCOMPARE(fill->cutoff, 0.0);
    QCOMPARE(fill->lowerLimit, ramp.lowerBound());
    QCOMPARE(fill->lowerLimit, 1.0);
    QCOMPARE(fill->belowColor, QRgb(0));
    QVERIFY(sameCorners(fill->values, corners));
    QVERIFY(std::any_of(corners.begin(), corners.end(), [](const std::array<float, 3> &d) {
        return std::isfinite(d[0]) && std::min({d[0], d[1], d[2]}) < 1.0f;
    }));
    QCOMPARE(fill->colors.size(), corners.size());
    for (std::size_t t = 0; t < corners.size(); ++t)
        for (std::size_t k = 0; k < 3; ++k) {
            if (!std::isfinite(corners[t][k]))
                continue;
            QColor color = ramp.valueColor(std::max(double(corners[t][k]), 1.0));
            color.setAlphaF(float(color.alphaF() * 0.6));
            QCOMPARE(fill->colors[t][k], premultiplied(color));
        }
    // Classified: its classes per pixel; a below color adds a band from the dry cutoff.
    smooth->setClassified(true);
    smooth->setBandCount(4);
    fields = buildMeshFields(layer);
    QVERIFY(fields);
    fill = fieldOf(*fields, smoothRow->id());
    QVERIFY(fill);
    QCOMPARE(fill->kind, MeshFieldLayer::Kind::Bands);
    const QVector<double> classes =
        smooth->scheme().levelEdges(vMin, vMax, layer.depthClassificationSamples(smooth->scheme()));
    QCOMPARE(classes.size(), 5);
    QCOMPARE(fill->levels, std::vector<double>(classes.begin() + 1, classes.end() - 1));
    QCOMPARE(fill->levelColors.size(), std::size_t(4));
    QCOMPARE(fill->cutoff, 1.0);
    QCOMPARE(fill->lowerLimit, 1.0);
    ClassificationScheme withBelow = smooth->scheme();
    withBelow.setBelowColor(QColor(255, 0, 0));
    smooth->setScheme(withBelow);
    fields = buildMeshFields(layer);
    QVERIFY(fields);
    fill = fieldOf(*fields, smoothRow->id());
    QVERIFY(fill);
    QCOMPARE(fill->levels, std::vector<double>(classes.begin(), classes.end() - 1));
    QCOMPARE(fill->levelColors.size(), std::size_t(5));
    QCOMPARE(fill->levelColors.front(), premultiplied(QColor(255, 0, 0, 153)));
    QCOMPARE(fill->cutoff, 0.0);
    QCOMPARE(fill->lowerLimit, 0.0);

    // Every layer in the rows' paint order.
    fields = buildMeshFields(layer);
    QVERIFY(fields);
    int previous = -1;
    for (const MeshFieldLayer &field : fields->layers) {
        const int position = rowPosition(layer, field.rowId);
        QVERIFY2(position > previous, qPrintable(field.rowId));
        previous = position;
    }
}

void TestSceneMesh::fieldsTakeTheirPlaceInThePaintOrder()
{
    using namespace OpenSWMM::Render;
    const std::vector<float> depths{0.0f, 0.3f, 0.5f, 0.7f, 0.9f, 1.1f, 1.3f, 1.5f, 1.7f};
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {depths}); // the flat cell fill shown
    ContourBandSublayer *bandRow = layer.contourBandSublayer();
    CellDepthFillSublayer *cellRow = layer.cellDepthFillSublayer();
    bandRow->setVisible(true);
    if (rowPosition(layer, cellRow->id()) > rowPosition(layer, bandRow->id()))
        QVERIFY(layer.moveSublayer(rowPosition(layer, cellRow->id()),
                                   rowPosition(layer, bandRow->id())));
    QVERIFY(rowPosition(layer, cellRow->id()) < rowPosition(layer, bandRow->id()));

    // Under the first field: the flat cell fill stays the cells' colors.
    bandRow->setVisible(false);
    const auto fillAlone = buildMeshColors(layer);
    bandRow->setVisible(true);
    QVERIFY(std::any_of(fillAlone->colors.begin(), fillAlone->colors.end(),
                        [](quint32 c) { return c != 0; }));
    QCOMPARE(buildMeshColors(layer, nullptr, nullptr, true)->colors, fillAlone->colors);
    QCOMPARE(rowsOf(buildMeshFields(layer).get()), QStringList{bandRow->id()});

    // Over it: a flat Colors layer over the bands, each triangle its cell's color; the cells bare.
    QVERIFY(
        layer.moveSublayer(rowPosition(layer, cellRow->id()), rowPosition(layer, bandRow->id())));
    QVERIFY(rowPosition(layer, cellRow->id()) > rowPosition(layer, bandRow->id()));
    const auto cells = buildMeshColors(layer, nullptr, nullptr, true);
    QVERIFY(
        std::all_of(cells->colors.begin(), cells->colors.end(), [](quint32 c) { return c == 0; }));
    const auto fields = buildMeshFields(layer);
    QCOMPARE(rowsOf(fields.get()), (QStringList{bandRow->id(), cellRow->id()}));
    const MeshFieldLayer &flat = fields->layers.back();
    QCOMPARE(flat.kind, MeshFieldLayer::Kind::Colors);
    QVERIFY(flat.values.empty());
    const std::vector<int> &cellOf = layer.triCellMap();
    QCOMPARE(flat.colors.size(), cellOf.size());
    for (std::size_t t = 0; t < cellOf.size(); ++t) {
        const QRgb color = premultiplied(unpack(fillAlone->colors[std::size_t(cellOf[t])]));
        QCOMPARE(flat.colors[t], (std::array<QRgb, 3>{color, color, color}));
    }

    // With a depth row the depth passes sit at it: a scalar row under it paints first.
    SWMM2DResultsLayer rows;
    auto source = squaresPlusQuad();
    source->setVelocity({{0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f}},
                        {std::vector<float>(9, 0.0f)});
    showDepthFill(rows, std::move(source), {depths});
    ResultScalarSublayer *depthRow = rows.depthResultSublayer();
    QVERIFY(depthRow);
    ResultScalarSublayer *east = rows.addResultSublayer(QStringLiteral("surface:Mesh2_face_vx"));
    QVERIFY(east);
    east->setVisible(true);
    east->setOpacity(1.0);
    east->fillStyle()->setCellFill(false);
    east->fillStyle()->setFilledContours(true);
    rows.cellDepthFillSublayer()->setVisible(false);
    rows.contourBandSublayer()->setVisible(true);
    const QString depthBands = rows.contourBandSublayer()->id();
    QVERIFY(rowPosition(rows, east->id()) > rowPosition(rows, depthRow->id()));
    QCOMPARE(rowsOf(buildMeshFields(rows).get()), (QStringList{depthBands, east->id()}));
    QVERIFY(rows.moveSublayer(rowPosition(rows, east->id()), rowPosition(rows, depthRow->id())));
    QVERIFY(rowPosition(rows, east->id()) < rowPosition(rows, depthRow->id()));
    QCOMPARE(rowsOf(buildMeshFields(rows).get()), (QStringList{east->id(), depthBands}));
}

void TestSceneMesh::scalarRowFieldsFollowTheirDisplays()
{
    using namespace OpenSWMM::Render;
    SWMM2DResultsLayer layer;
    auto source = squaresPlusQuad();
    source->setVelocity({{0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f}},
                        {std::vector<float>(9, 0.0f)});
    showDepthFill(layer, std::move(source), {std::vector<float>(9, 1.0f)});
    layer.cellDepthFillSublayer()->setVisible(false);
    ResultScalarSublayer *row = layer.addResultSublayer(QStringLiteral("surface:Mesh2_face_vx"));
    QVERIFY(row);
    row->setVisible(true);
    row->setOpacity(0.8);
    ResultScalarStyle *style = row->fillStyle();
    style->setCellFill(true);
    style->setSmoothFill(true);
    style->setFilledContours(true);
    style->setIsolines(true);
    IsolineStyle *lineStyle = style->contourStyle();
    lineStyle->setLineWidthPx(1.0);
    lineStyle->setIndexEvery(2);
    lineStyle->setIndexWidthPx(3.0);
    lineStyle->setColor(QColor(10, 20, 30, 200));
    const auto fields = buildMeshFields(layer);
    QVERIFY(fields);
    QCOMPARE(rowsOf(fields.get()), (QStringList{row->id(), row->id(), row->id()}));
    QCOMPARE(fields->layers[0].kind, MeshFieldLayer::Kind::Colors);
    QCOMPARE(fields->layers[1].kind, MeshFieldLayer::Kind::Bands);
    QCOMPARE(fields->layers[2].kind, MeshFieldLayer::Kind::Isolines);

    // 2D's inputs: the frame's vertex values (the area-weighted mean of the Valid cells).
    const auto frame = layer.resultFrame(row->variableKey(), layer.currentTimeIndex(),
                                         style->fillNeedsWholeRunRange());
    QVERIFY(frame && frame->error.isEmpty());
    const auto geometry = layer.resultScalarGeometry(frame, {}, false, {}, true);
    QVERIFY(geometry && geometry->error.isEmpty());
    const std::vector<double> &vertexValues = geometry->vertexValues;
    const std::vector<std::array<int, 3>> &tris = layer.triVertexIndices();

    // The smooth fill: valueColors at each corner's vertex.
    const QVector<QColor> colors = row->valueColors(*frame, vertexValues);
    const MeshFieldLayer &smooth = fields->layers[0];
    QCOMPARE(smooth.colors.size(), tris.size());
    int painted = 0;
    for (std::size_t t = 0; t < tris.size(); ++t) {
        std::array<QRgb, 3> expected{};
        bool drawn = true;
        for (std::size_t k = 0; k < 3; ++k) {
            const QColor &color = colors[tris[t][k]];
            drawn = drawn && color.alpha() > 0;
            expected[k] = premultiplied(color);
        }
        if (!drawn)
            expected = {0u, 0u, 0u};
        painted += drawn ? 1 : 0;
        QCOMPARE(smooth.colors[t], expected);
    }
    QVERIFY(painted > 0);

    // Filled contours: bandStyling's classes over the vertex values, nothing outside them.
    std::vector<double> levels;
    QVector<QColor> bandColors;
    QVERIFY(row->bandStyling(*frame, levels, bandColors));
    const MeshFieldLayer &bands = fields->layers[1];
    QCOMPARE(bands.lowerLimit, levels.front());
    QCOMPARE(bands.upperLimit, levels.back());
    QCOMPARE(bands.levels, std::vector<double>(levels.begin() + 1, levels.end() - 1));
    QCOMPARE(bands.levelColors.size(), std::size_t(bandColors.size()));
    for (qsizetype i = 0; i < bandColors.size(); ++i)
        QCOMPARE(bands.levelColors[std::size_t(i)], premultiplied(bandColors[i]));
    for (std::size_t t = 0; t < tris.size(); ++t)
        for (std::size_t k = 0; k < 3; ++k)
            QCOMPARE(bands.values[t][k], float(vertexValues[std::size_t(tris[t][k])]));

    // Contour lines: contourLevels of their frame, every second line wider, the row's opacity.
    const auto lineFrame = layer.resultFrame(row->variableKey(), layer.currentTimeIndex(),
                                             style->isolinesNeedWholeRunRange());
    const std::vector<double> lineLevels =
        style->contourLevels(lineFrame->minimum, lineFrame->maximum, lineFrame->samples);
    QVERIFY(lineLevels.size() >= 2);
    const MeshFieldLayer &lines = fields->layers[2];
    QCOMPARE(lines.levels, lineLevels);
    for (std::size_t i = 0; i < lineLevels.size(); ++i)
        QCOMPARE(lines.halfWidths[i], (i + 1) % 2 == 0 ? 1.5f : 0.5f);
    QColor lineColor(10, 20, 30, 200);
    lineColor.setAlphaF(float(lineColor.alphaF() * 0.8));
    QCOMPARE(lines.levelColors, std::vector<QRgb>{premultiplied(lineColor)});

    // The flat cell fill is no field: the cells carry it.
    style->setSmoothFill(false);
    style->setFilledContours(false);
    style->setIsolines(false);
    QVERIFY(!buildMeshFields(layer));
}

void TestSceneMesh::verticesCarryTheirTriangle()
{
    // Phase D (D2): every cell vertex names its display triangle (MeshTopology's index, the
    // fields'), its corners in order on that triangle's vertices; a skirt wall names none.
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    layer.setSource(squaresPlusQuad());
    const auto snapshot = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(snapshot);
    const std::vector<std::array<int, 3>> &tris = layer.triVertexIndices();
    QCOMPARE(snapshot->triangles, tris.size());
    std::vector<int> seen(tris.size(), 0);
    for (const MeshChunk &chunk : snapshot->chunks)
        for (std::size_t i = 0; i < chunk.vertices.size(); ++i) {
            const MeshVertex &vertex = chunk.vertices[i];
            QVERIFY2(
                vertex.triangle < tris.size(),
                qPrintable(QStringLiteral("vertex %1: triangle %2").arg(i).arg(vertex.triangle)));
            const quint32 corner = meshCornerOf(vertex.packed);
            QCOMPARE(corner, quint32(i % 3));
            QCOMPARE(chunk.vertices[i - corner].triangle, vertex.triangle);
            const auto [nearest, error] = nearestVertex(layer, frame, nullptr, chunk, vertex);
            QVERIFY(error <= kFloatBudget);
            QCOMPARE(nearest, tris[vertex.triangle][corner]);
            ++seen[vertex.triangle];
        }
    QVERIFY(std::all_of(seen.begin(), seen.end(), [](int n) { return n == 3; }));
    QVERIFY(!snapshot->skirt.empty());
    for (const MeshChunk &chunk : snapshot->skirt)
        for (const MeshVertex &vertex : chunk.vertices)
            QCOMPARE(vertex.triangle, kNoMeshTriangle);
}

void TestSceneMesh::aFieldPixelIsShadeMeshField_data()
{
    QTest::addColumn<QString>("which");
    QTest::newRow("smooth depth") << QStringLiteral("smooth depth");
    QTest::newRow("depth bands and lines") << QStringLiteral("depth bands and lines");
    QTest::newRow("scalar displays") << QStringLiteral("scalar displays");
}

void TestSceneMesh::aFieldPixelIsShadeMeshField()
{
    // Phase D (D2): at the bed, the fields draw over the cells from the bottom up, each pixel as
    // shadeMeshField() shades it (the drape's painter takes the same).
    QFETCH(QString, which);
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showFields(layer, which);
    const auto fields = buildMeshFields(layer);
    QVERIFY(fields);
    const auto mesh = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(mesh);
    QCOMPARE(mesh->triangles, fields->triangles);
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(mesh);
    pass->setColors(buildMeshColors(layer, nullptr, nullptr, true));
    pass->setEdgeStyle(0.0, Qt::transparent);
    const QImage under = offscreen.draw(renderer, input);
    QVERIFY(!under.isNull());
    QCOMPARE(pass->stats().fieldLayers, 0);
    pass->setFields(fields);
    const QImage image = offscreen.draw(renderer, input);
    QVERIFY(!image.isNull());
    QCOMPARE(pass->stats().fieldLayers, int(fields->layers.size()));
    const QString tag = QString(which).replace(QLatin1Char(' '), QLatin1Char('-'));
    under.save(outputDir() + QStringLiteral("/fields-%1-under.png").arg(tag));
    image.save(outputDir() + QStringLiteral("/fields-%1.png").arg(tag));

    // Every pixel center 1.5 px or more inside a triangle: the layers over what lies under (but
    // on a band's edge, where float and double may differ).
    const std::vector<std::array<QPointF, 3>> corners = screenCorners(*mesh, camera);
    int compared = 0;
    int painted = 0;
    int worst = 0;
    int over = 0;
    int onEdges = 0;
    QString worstAt;
    for (std::size_t t = 0; t < corners.size(); ++t) {
        const std::array<QPointF, 3> &c = corners[t];
        const int x0 = std::max(0, int(std::floor(std::min({c[0].x(), c[1].x(), c[2].x()}))));
        const int x1 =
            std::min(image.width() - 1, int(std::ceil(std::max({c[0].x(), c[1].x(), c[2].x()}))));
        const int y0 = std::max(0, int(std::floor(std::min({c[0].y(), c[1].y(), c[2].y()}))));
        const int y1 =
            std::min(image.height() - 1, int(std::ceil(std::max({c[0].y(), c[1].y(), c[2].y()}))));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const QPointF at(x + 0.5, y + 0.5);
                if (!(insideBy(c, at) >= 1.5))
                    continue;
                if (std::any_of(fields->layers.begin(), fields->layers.end(),
                                [&](const MeshFieldLayer &field) {
                                    return onABandEdge(field, t, c, at);
                                })) {
                    ++onEdges;
                    continue;
                }
                QRgb expected = under.pixel(x, y);
                for (const MeshFieldLayer &field : fields->layers)
                    expected = blendOver(shadeMeshField(field, t, c, at), expected);
                const int distance = channelDistance(image.pixel(x, y), expected);
                ++compared;
                if (channelDistance(expected, under.pixel(x, y)) > 8)
                    ++painted;
                if (distance > 4)
                    ++over;
                if (distance > worst) {
                    worst = distance;
                    worstAt = QStringLiteral("(%1, %2) in triangle %3: %4, expected %5 over %6")
                                  .arg(x)
                                  .arg(y)
                                  .arg(t)
                                  .arg(image.pixel(x, y), 8, 16, QLatin1Char('0'))
                                  .arg(expected, 8, 16, QLatin1Char('0'))
                                  .arg(under.pixel(x, y), 8, 16, QLatin1Char('0'));
                    for (const MeshFieldLayer &field : fields->layers)
                        worstAt +=
                            QStringLiteral(", layer %1 %2")
                                .arg(int(field.kind))
                                .arg(shadeMeshField(field, t, c, at), 8, 16, QLatin1Char('0'));
                }
            }
    }
    QVERIFY2(compared > 2000, qPrintable(QStringLiteral("%1 pixels compared").arg(compared)));
    QVERIFY2(onEdges <= compared / 200,
             qPrintable(QStringLiteral("%1 pixels on band edges").arg(onEdges)));
    QVERIFY2(painted > compared / 10,
             qPrintable(QStringLiteral("%1 of %2 pixels show a field").arg(painted).arg(compared)));
    QVERIFY2(worst <= 4, qPrintable(QStringLiteral("off by %1 at %2; %3 of %4 pixels over 4")
                                        .arg(worst)
                                        .arg(worstAt)
                                        .arg(over)
                                        .arg(compared)));
    renderer.release();
}

void TestSceneMesh::edgesStayOverTheFields()
{
    // Phase D (D2): the edges and a selected cell's highlight draw over the fields, as 2D keeps
    // them on top.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showFields(layer, QStringLiteral("smooth depth"));
    layer.smoothDepthFillSublayer()->setOpacity(1.0);
    const auto fields = buildMeshFields(layer);
    QVERIFY(fields);
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(buildMeshSnapshot(layer, frame, nullptr));
    pass->setColors(buildMeshColors(layer, nullptr, nullptr, true));
    pass->setFields(fields);
    pass->setEdgeStyle(0.0, Qt::transparent);
    const QImage plain = offscreen.draw(renderer, input);
    QVERIFY(!plain.isNull());
    pass->setEdgeStyle(3.0, QColor(0, 0, 0));
    auto selection = std::make_shared<MeshSelectionSnapshot>();
    selection->cellCount = layer.cellCount();
    selection->flags.assign(std::size_t(layer.cellCount()), 0);
    selection->flags[7] = 1; // a wet cell, 1.5 m
    selection->selectedCount = 1;
    selection->revision = 0x5e1ec7;
    pass->setSelection(selection);
    const QImage image = offscreen.draw(renderer, input);
    QVERIFY(!image.isNull());
    QCOMPARE(pass->stats().fieldLayers, 1);
    plain.save(outputDir() + QStringLiteral("/fields-edges-none.png"));
    image.save(outputDir() + QStringLiteral("/fields-edges.png"));

    // The edge between cells 6 and 7 (vertices 4 and 8), both wet: the edge's black.
    const QPoint edge = pixelOf(camera, edgeMidpoint(layer, frame, 4, 8));
    QVERIFY2(colorDistance(plain.pixelColor(edge), QColor(0, 0, 0)) > 40,
             qPrintable(plain.pixelColor(edge).name()));
    QVERIFY2(colorDistance(image.pixelColor(edge), QColor(0, 0, 0)) <= 8,
             qPrintable(image.pixelColor(edge).name()));
    // Cell 7's inside: the highlight's fill over the field.
    const QPoint center = pixelOf(camera, cellCenter(layer, frame, 7));
    const QColor expected = over(MeshPass::kSelectionFill, plain.pixelColor(center));
    QVERIFY2(colorDistance(expected, plain.pixelColor(center)) > 20,
             qPrintable(plain.pixelColor(center).name()));
    QVERIFY2(colorDistance(image.pixelColor(center), expected) <= 6,
             qPrintable(QStringLiteral("cell 7 %1, expected %2")
                            .arg(image.pixelColor(center).name(), expected.name())));
    renderer.release();
}

void TestSceneMesh::fieldsOfAnotherMeshDrawNone()
{
    // Phase D (D2): fields built for other display triangles (another mesh, a stale build) draw
    // nothing; the fields upload once per build.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showFields(layer, QStringLiteral("depth bands and lines"));
    const auto fields = buildMeshFields(layer);
    QVERIFY(fields);
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(buildMeshSnapshot(layer, frame, nullptr));
    pass->setColors(buildMeshColors(layer, nullptr, nullptr, true));
    pass->setEdgeStyle(0.0, Qt::transparent);
    const QImage bare = offscreen.draw(renderer, input);
    QVERIFY(!bare.isNull());
    auto other = std::make_shared<MeshFieldsSnapshot>(*fields);
    other->triangles += 1;
    pass->setFields(other);
    const QImage elsewhere = offscreen.draw(renderer, input);
    QCOMPARE(pass->stats().fieldLayers, 0);
    QVERIFY(elsewhere == bare);

    pass->setFields(fields);
    QVERIFY(!offscreen.drawOnce(renderer, input).isNull());
    QCOMPARE(pass->stats().fieldLayers, int(fields->layers.size()));
    QVERIFY(pass->stats().uploadedFields);
    const QImage drawn = offscreen.drawOnce(renderer, input);
    QVERIFY(!pass->stats().uploadedFields);
    QVERIFY(drawn != bare);
    pass->setFields(buildMeshFields(layer)); // a step: a new build
    QVERIFY(!offscreen.drawOnce(renderer, input).isNull());
    QVERIFY(pass->stats().uploadedFields);
    renderer.release();
}

void TestSceneMesh::fieldsTakeTheSunAsTheCells_data()
{
    aFieldPixelIsShadeMeshField_data();
}

void TestSceneMesh::fieldsTakeTheSunAsTheCells()
{
    // Phase D (D2) with the hillshade on: a field's colors and bands take the sun, its strength
    // and its brightness as the cells under them do (mesh_cells.frag's rule); the lines do not,
    // as the edges.
    QFETCH(QString, which);
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showFields(layer, which);
    if (which == QLatin1String("depth bands and lines")) {
        // Bright, opaque lines: lit, they would darken.
        layer.isolineSublayer()->setOpacity(1.0);
        layer.isolineSublayer()->isolineStyle()->setColor(QColor(250, 245, 235));
    }
    const auto fields = buildMeshFields(layer);
    QVERIFY(fields);
    const auto mesh = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(mesh);
    QCOMPARE(mesh->triangles, fields->triangles);
    SceneCameraModel camera;
    lookDown(camera, frame);
    GlobeRenderer::FrameInput input = inputFor(camera);
    input.hillshade = true;
    input.sunAzimuth = 90.0; // the bed rises to the east: its faces lean away from this sun
    input.sunAltitude = 20.0;
    input.shadingStrength = 0.8;
    input.sunBrightness = 0.9;
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(mesh);
    // The sun on each pixel: opaque white cells, lit.
    auto white =
        std::make_shared<MeshColorsSnapshot>(*buildMeshColors(layer, nullptr, nullptr, true));
    white->colors.assign(white->colors.size(), 0xffffffffu);
    white->revision = 0x5017e5;
    pass->setColors(white);
    pass->setEdgeStyle(0.0, Qt::transparent);
    const QImage sun = offscreen.draw(renderer, input);
    QVERIFY(!sun.isNull());
    pass->setColors(buildMeshColors(layer, nullptr, nullptr, true));
    pass->setEdgeStyle(0.0, Qt::transparent);
    const QImage under = offscreen.draw(renderer, input);
    QVERIFY(!under.isNull());
    pass->setFields(fields);
    const QImage image = offscreen.draw(renderer, input);
    QVERIFY(!image.isNull());
    QCOMPARE(pass->stats().fieldLayers, int(fields->layers.size()));
    const QString tag = QString(which).replace(QLatin1Char(' '), QLatin1Char('-'));
    sun.save(outputDir() + QStringLiteral("/fields-sun-%1-white.png").arg(tag));
    under.save(outputDir() + QStringLiteral("/fields-sun-%1-under.png").arg(tag));
    image.save(outputDir() + QStringLiteral("/fields-sun-%1.png").arg(tag));

    // Every pixel center 1.5 px or more inside a triangle (but on a band's edge): the fills lit
    // by the sun on the white cells there, the lines as they are, over what lies under.
    const std::vector<std::array<QPointF, 3>> corners = screenCorners(*mesh, camera);
    int compared = 0;
    int fillsTell = 0; // pixels where unlit fills would differ
    int linesTell = 0; // pixels where lit lines would differ
    int worst = 0;
    double brightest = 0.0;
    QString worstAt;
    for (std::size_t t = 0; t < corners.size(); ++t) {
        const std::array<QPointF, 3> &c = corners[t];
        const int x0 = std::max(0, int(std::floor(std::min({c[0].x(), c[1].x(), c[2].x()}))));
        const int x1 =
            std::min(image.width() - 1, int(std::ceil(std::max({c[0].x(), c[1].x(), c[2].x()}))));
        const int y0 = std::max(0, int(std::floor(std::min({c[0].y(), c[1].y(), c[2].y()}))));
        const int y1 =
            std::min(image.height() - 1, int(std::ceil(std::max({c[0].y(), c[1].y(), c[2].y()}))));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const QPointF at(x + 0.5, y + 0.5);
                if (!(insideBy(c, at) >= 1.5))
                    continue;
                if (std::any_of(
                        fields->layers.begin(), fields->layers.end(),
                        [&](const MeshFieldLayer &field) { return onABandEdge(field, t, c, at); }))
                    continue;
                const double lit = qRed(sun.pixel(x, y)) / 255.0;
                brightest = std::max(brightest, lit);
                QRgb expected = under.pixel(x, y);
                QRgb allUnlit = expected;
                QRgb allLit = expected;
                for (const MeshFieldLayer &field : fields->layers) {
                    const QRgb shade = shadeMeshField(field, t, c, at);
                    const bool line = field.kind == MeshFieldLayer::Kind::Isolines;
                    expected = blendOver(line ? shade : litBy(shade, lit), expected);
                    allUnlit = blendOver(shade, allUnlit);
                    allLit = blendOver(litBy(shade, lit), allLit);
                }
                ++compared;
                if (channelDistance(expected, allUnlit) > 8)
                    ++fillsTell;
                if (channelDistance(expected, allLit) > 8)
                    ++linesTell;
                const int distance = channelDistance(image.pixel(x, y), expected);
                if (distance > worst) {
                    worst = distance;
                    worstAt = QStringLiteral("(%1, %2) in triangle %3: %4, expected %5 over %6, "
                                             "sun %7")
                                  .arg(x)
                                  .arg(y)
                                  .arg(t)
                                  .arg(image.pixel(x, y), 8, 16, QLatin1Char('0'))
                                  .arg(expected, 8, 16, QLatin1Char('0'))
                                  .arg(under.pixel(x, y), 8, 16, QLatin1Char('0'))
                                  .arg(lit, 0, 'f', 3);
                }
            }
    }
    QVERIFY2(compared > 2000, qPrintable(QStringLiteral("%1 pixels compared").arg(compared)));
    QVERIFY2(brightest < 0.9, qPrintable(QStringLiteral("the sun at %1").arg(brightest)));
    QVERIFY2(
        fillsTell > compared / 10,
        qPrintable(QStringLiteral("%1 of %2 pixels tell lit fills").arg(fillsTell).arg(compared)));
    if (which == QLatin1String("depth bands and lines"))
        QVERIFY2(linesTell > 30,
                 qPrintable(QStringLiteral("%1 pixels tell unlit lines").arg(linesTell)));
    QVERIFY2(worst <= 4, qPrintable(QStringLiteral("off by %1 at %2").arg(worst).arg(worstAt)));
    renderer.release();
}

void TestSceneMesh::onGroundCellsDrawSharpAtEveryZoom()
{
    // Owner 2026-12-10 (M5; "blurry edges"): the decal's edges are drawn per pixel as at the bed,
    // whatever the zoom (the painted drape magnified its tiles): in plan at 45 m and at 120 m
    // over a flat terrain, a cell's center pixel shows its color, the pixel on the edge between
    // two cells is darker by the opaque edge's share, and three pixels into the next cell the
    // color shows again. (A pin: the cells drawn as triangles pass it too.) Farther out the
    // edges fade as the cells shrink under MeshPass::kEdgeFadePixels, at the bed as on the ground
    // (at 450 m the 5 px cells keep two fifths of the edge), so the far view stays at 120 m.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    constexpr float kTerrain = 30.0f;
    PlateauHeights plateau(kTerrain);
    HeightField relief;
    relief.setProvider(&plateau);
    relief.setMeshPlacement(MeshPlacement::Draped); // a terrain's default placement
    QVERIFY(relief.hasTerrain());
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    const auto colors = buildMeshColors(layer);
    const auto mesh = buildMeshSnapshot(layer, frame, &relief);
    QVERIFY(mesh && colors);
    QVERIFY(mesh->onGround);
    const QColor wet = unpack(colors->colors[0]);
    const int brightest = std::max({wet.red(), wet.green(), wet.blue()});
    QVERIFY2(brightest >= 60, "the cells' color is too dark for the edge to show against it");
    Vec3d center;
    Vec3d centroid;
    Vec3d midpoint;
    QVERIFY(frame.canvasToWorld(kX0 + 15.0, kY0 + 10.0, kTerrain, center));
    // Triangle 0's centroid; the midpoint of the edge between cells 0 and 3 (x = 10 m).
    QVERIFY(frame.canvasToWorld(kX0 + 20.0 / 3.0, kY0 + 10.0 / 3.0, kTerrain, centroid));
    QVERIFY(frame.canvasToWorld(kX0 + 10.0, kY0 + 5.0, kTerrain, midpoint));
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    for (const double range : {45.0, 120.0}) {
        SceneCameraModel camera;
        camera.setFrame(&frame);
        camera.setViewportSize({400, 300});
        camera.setMode(SceneCameraModel::Mode::Plan);
        camera.lookAt(center, range, 0.0, 0.0);
        const GlobeRenderer::FrameInput input = inputFor(camera);
        GlobeRenderer plain; // the terrain alone
        plain.setHeightProvider(&plateau);
        const QImage terrain = offscreen.draw(plain, input);
        QVERIFY(!terrain.isNull());
        plain.release();
        GlobeRenderer renderer;
        renderer.setHeightProvider(&plateau);
        auto ownedPass = std::make_unique<MeshPass>();
        MeshPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setMesh(mesh);
        pass->setColors(colors);
        pass->setEdgeStyle(1.0, QColor(0, 0, 0));
        const QImage image = offscreen.draw(renderer, input);
        QVERIFY(!image.isNull());
        image.save(outputDir() + QStringLiteral("/decal-sharp-%1m.png").arg(int(range)));
        const QPoint centerPixel = pixelOf(camera, centroid);
        const QPoint edgePixel = pixelOf(camera, midpoint);
        const QPoint offPixel = edgePixel + QPoint(3, 0); // east, in cell 3
        const QString at = QStringLiteral("at %1 m").arg(range);
        const QColor shown = over(wet, terrain.pixelColor(centerPixel));
        const QColor shownOff = over(wet, terrain.pixelColor(offPixel));
        QVERIFY2(colorDistance(image.pixelColor(centerPixel), shown) <= 8,
                 qPrintable(QStringLiteral("%1 the cell's center shows %2, not %3")
                                .arg(at)
                                .arg(image.pixelColor(centerPixel).name(), shown.name())));
        QVERIFY2(colorDistance(image.pixelColor(edgePixel), shown) > brightest * 2 / 5,
                 qPrintable(QStringLiteral("%1 the edge is not drawn: %2 for the cell's %3")
                                .arg(at)
                                .arg(image.pixelColor(edgePixel).name(), shown.name())));
        QVERIFY2(colorDistance(image.pixelColor(offPixel), shownOff) <= 8,
                 qPrintable(QStringLiteral("%1 the edge bleeds: %2 three pixels into the cell")
                                .arg(at)
                                .arg(image.pixelColor(offPixel).name())));
        QVERIFY2(pass->stats().decal,
                 qPrintable(QStringLiteral("%1 the cells did not draw as a decal").arg(at)));
        renderer.release();
    }
}

void TestSceneMesh::fieldsFollowTheTerrainOnTheGround()
{
    // Owner 2026-12-10 (M5): a results display drawn per pixel (Phase D's fields) is painted onto
    // the terrain as the cells are: over the 3 m bumps, in plan, the smooth depth fill (opaque)
    // shows at every point on the terrain inside a wet cell the pixel the same display paints
    // without a terrain (seen from above, a point's pixel does not depend on its height).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SWMM2DResultsLayer layer;
    showFields(layer, QStringLiteral("smooth depth"));
    layer.smoothDepthFillSublayer()->setOpacity(1.0);
    const auto colors = buildMeshColors(layer, nullptr, nullptr, true);
    const auto fields = buildMeshFields(layer);
    QVERIFY(colors && fields && !fields->layers.empty());
    double lon0 = 0.0;
    double lat0 = 0.0;
    QVERIFY(frame.canvasToGeodetic(kX0, kY0, lon0, lat0));
    BumpHeights bumps(30.0, 3.0, 4.0, lon0, lat0);
    HeightField relief;
    relief.setProvider(&bumps);
    relief.setMeshPlacement(MeshPlacement::Draped); // a terrain's default placement
    QVERIFY(relief.hasTerrain());
    const auto onGround = buildMeshSnapshot(layer, frame, &relief);
    const auto atBed = buildMeshSnapshot(layer, frame, nullptr);
    QVERIFY(onGround && atBed);
    QVERIFY(onGround->onGround && !atBed->onGround);
    SceneCameraModel camera;
    lookDown(camera, frame);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    const auto draw = [&](const std::shared_ptr<const MeshSnapshot> &mesh,
                          HeightTileProvider *heights, bool *decal) {
        GlobeRenderer renderer;
        renderer.setHeightProvider(heights);
        auto ownedPass = std::make_unique<MeshPass>();
        MeshPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setMesh(mesh);
        pass->setColors(colors);
        pass->setFields(fields);
        pass->setEdgeStyle(0.0, Qt::transparent);
        const QImage image = offscreen.draw(renderer, input);
        if (decal)
            *decal = pass->stats().decal && pass->stats().fieldLayers == int(fields->layers.size());
        renderer.release();
        return image;
    };
    const QImage bare = draw(atBed, nullptr, nullptr);
    bool decal = false;
    const QImage image = draw(onGround, &bumps, &decal);
    QVERIFY(!bare.isNull() && !image.isNull());
    bare.save(outputDir() + QStringLiteral("/decal-fields-bare.png"));
    image.save(outputDir() + QStringLiteral("/decal-fields-bumps.png"));
    // Points inside each wet display triangle (cell 0 is dry: the field draws nothing there).
    const QVector<QPointF> &scene = layer.m_sceneVerts;
    int checked = 0;
    QStringList cut;
    for (std::size_t t = 0; t < layer.triVertexIndices().size(); ++t) {
        if (layer.triCellMap()[t] == 0)
            continue;
        const std::array<int, 3> &tri = layer.triVertexIndices()[t];
        for (const std::array<double, 3> &w :
             {std::array<double, 3>{1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0},
              std::array<double, 3>{0.6, 0.2, 0.2}, std::array<double, 3>{0.2, 0.6, 0.2},
              std::array<double, 3>{0.2, 0.2, 0.6}}) {
            double x = 0.0;
            double y = 0.0;
            for (std::size_t k = 0; k < 3; ++k) {
                const QPointF &corner = scene[tri[k]];
                x += w[k] * corner.x();
                y -= w[k] * corner.y();
            }
            Vec3d world;
            QVERIFY(frame.canvasToWorld(x, y, 30.0, world));
            const QPoint pixel = pixelOf(camera, world);
            if (!QRect(2, 2, 396, 296).contains(pixel))
                continue;
            ++checked;
            if (colorDistance(image.pixelColor(pixel), bare.pixelColor(pixel)) > 12)
                cut << QStringLiteral("(%1, %2) %3 for %4")
                           .arg(pixel.x())
                           .arg(pixel.y())
                           .arg(image.pixelColor(pixel).name(), bare.pixelColor(pixel).name());
        }
    }
    QVERIFY2(checked > 20, qPrintable(QString::number(checked)));
    QVERIFY2(cut.isEmpty(),
             qPrintable(QStringLiteral("%1 of %2 field points differ from the field without a "
                                       "terrain: %3")
                            .arg(cut.size())
                            .arg(checked)
                            .arg(cut.mid(0, 6).join(QStringLiteral("; ")))));
    QVERIFY2(decal, "the fields did not draw as a decal with the cells");
}

void TestSceneMesh::aTranslucentCellIsNeverDoubled()
{
    // Owner 2026-12-10 (M5): the decal paints each pixel of the ground once (one face of the prism
    // around the triangle, the one turned away from the eye), so a translucent fill composites
    // over the terrain as 2D composites it, in plan and tilted: 40 % of the cell's color over the
    // terrain, not over itself again. (A pin: the cells drawn as triangles pass it too.)
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    constexpr float kTerrain = 30.0f;
    PlateauHeights plateau(kTerrain);
    HeightField relief;
    relief.setProvider(&plateau);
    relief.setMeshPlacement(MeshPlacement::Draped); // a terrain's default placement
    QVERIFY(relief.hasTerrain());
    SWMM2DResultsLayer layer;
    showDepthFill(layer, squaresPlusQuad(), {std::vector<float>(9, 1.0f)});
    layer.cellDepthFillSublayer()->setOpacity(0.4);
    const auto colors = buildMeshColors(layer);
    const auto mesh = buildMeshSnapshot(layer, frame, &relief);
    QVERIFY(mesh && colors);
    QVERIFY(mesh->onGround);
    const QColor fill = unpack(colors->colors[0]);
    QVERIFY2(fill.alpha() > 80 && fill.alpha() < 130,
             qPrintable(QStringLiteral("the fill is not translucent: alpha %1").arg(fill.alpha())));
    Vec3d center;
    Vec3d probe;
    QVERIFY(frame.canvasToWorld(kX0 + 15.0, kY0 + 10.0, kTerrain, center));
    QVERIFY(frame.canvasToWorld(kX0 + 20.0 / 3.0, kY0 + 10.0 / 3.0, kTerrain, probe));
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    struct View {
        const char *name;
        SceneCameraModel::Mode mode;
        double range;
        double heading;
        double tilt;
    };
    for (const View &v :
         {View{"plan", SceneCameraModel::Mode::Plan, 45.0, 0.0, 0.0},
          View{"perspective", SceneCameraModel::Mode::Perspective, 60.0, 30.0, 60.0}}) {
        const QString name = QLatin1String(v.name);
        SceneCameraModel camera;
        camera.setFrame(&frame);
        camera.setViewportSize({400, 300});
        camera.setMode(v.mode);
        camera.lookAt(center, v.range, v.heading, v.tilt);
        const GlobeRenderer::FrameInput input = inputFor(camera);
        GlobeRenderer plain;
        plain.setHeightProvider(&plateau);
        const QImage terrain = offscreen.draw(plain, input);
        QVERIFY(!terrain.isNull());
        plain.release();
        GlobeRenderer renderer;
        renderer.setHeightProvider(&plateau);
        auto ownedPass = std::make_unique<MeshPass>();
        MeshPass *pass = ownedPass.get();
        renderer.addPass(std::move(ownedPass));
        pass->setMesh(mesh);
        pass->setColors(colors);
        pass->setEdgeStyle(0.0, Qt::transparent);
        const QImage image = offscreen.draw(renderer, input);
        QVERIFY(!image.isNull());
        image.save(outputDir() + QStringLiteral("/decal-translucent-%1.png").arg(name));
        const QPoint pixel = pixelOf(camera, probe);
        QVERIFY(terrain.rect().contains(pixel));
        const QColor ground = terrain.pixelColor(pixel);
        QVERIFY2(colorDistance(QColor(fill.rgb()), ground) > 60,
                 "the fill's color is near the terrain's: a double would not show");
        const QColor once = over(fill, ground);
        QVERIFY2(colorDistance(image.pixelColor(pixel), once) <= 8,
                 qPrintable(QStringLiteral("%1: the translucent cell shows %2; 2D composites %3 "
                                           "(twice would be %4)")
                                .arg(name)
                                .arg(image.pixelColor(pixel).name(), once.name(),
                                     over(fill, once).name())));
        QVERIFY2(pass->stats().decal,
                 qPrintable(QStringLiteral("%1: the cells did not draw as a decal").arg(name)));
        renderer.release();
    }
}

void TestSceneMesh::imageryDrapesOnTheMeshBed()
{
    // Owner 2026-12-10 ("imagery should drape over terrain or 2D mesh, whichever is selected as
    // ground"): with the Ground the 2D mesh bed the tiles stand on the flat plane under the mesh,
    // and the imagery stayed there, hidden under the cells. FrameInput::meshBedGround paints each
    // tile's imagery onto the ground under every pixel instead, the mesh at its bed included. One
    // quad cell 60 m over the plane, half-transparent black, seen from the west at a 60 degree
    // tilt: the imagery (half transparent, over a white surface) is red west of a meridian 50 m
    // east of the cell's center and blue beyond it, so the cell's own ground point is red while
    // the plane point behind it along the view (104 m farther east) is blue. With the flag the
    // center shows the cell over red; without, over the plane's blue. Away from the cell the
    // plane keeps the imagery its tiles drew, painted once: no pixel outside the cell changes
    // (half-transparent imagery painted twice would darken).
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    constexpr double kBed = 60.0;
    constexpr double kSide = 40.0;
    const double cx[4] = {kX0, kX0 + kSide, kX0 + kSide, kX0};
    const double cy[4] = {kY0, kY0, kY0 + kSide, kY0 + kSide};
    auto bed = std::make_shared<MeshSnapshot>();
    bed->revision = 1;
    bed->cellCount = 1;
    bed->triangles = 2;
    bed->onGround = false;
    MeshChunk chunk;
    Vec3d corners[4];
    for (int k = 0; k < 4; ++k) {
        QVERIFY(frame.canvasToWorld(cx[k], cy[k], kBed, corners[k]));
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
    auto colors = std::make_shared<MeshColorsSnapshot>();
    colors->colors = {0x80000000u}; // black, alpha 128
    colors->cellCount = 1;
    colors->revision = 1;

    Vec3d center;
    QVERIFY(frame.canvasToWorld(kX0 + 0.5 * kSide, kY0 + 0.5 * kSide, kBed, center));
    const GeoPoint at = GeoFrame::geodeticFromEcef(center);
    const double metersPerDegree = kDegree * GeoFrame::kSemiMajor * std::cos(at.lat * kDegree);
    SplitImagery imagery(at.lon + 50.0 / metersPerDegree);

    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(SceneCameraModel::Mode::Perspective);
    camera.lookAt(center, 80.0, 90.0, 60.0);
    double eyeX = 0.0;
    double eyeY = 0.0;
    double eyeHeight = 0.0;
    QVERIFY(frame.worldToCanvas(camera.view().eye, eyeX, eyeY, eyeHeight));
    if (eyeX > kX0 + 0.5 * kSide) // the heading names where the camera looks: stand to the west
        camera.lookAt(center, 80.0, 270.0, 60.0);
    QVERIFY(frame.worldToCanvas(camera.view().eye, eyeX, eyeY, eyeHeight));
    QVERIFY2(eyeX < kX0, qPrintable(QStringLiteral("eye at x %1").arg(eyeX - kX0)));
    GlobeRenderer::FrameInput input = inputFor(camera);
    input.worldBasemap = false; // a white surface under the half-transparent imagery
    input.surfaceColor = Qt::white;
    const QPoint pixel = pixelOf(camera, center);
    QVERIFY(QRect(0, 0, 400, 300).contains(pixel));
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);

    const auto drawn = [&](bool onMesh, double opacity, bool *groundDecal, bool *meshDecal) {
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        MeshPass *pass = nullptr;
        if (opacity > 0.0) {
            auto owned = std::make_unique<MeshPass>();
            pass = owned.get();
            renderer.addPass(std::move(owned));
            pass->setMesh(bed);
            pass->setColors(colors);
            pass->setEdgeStyle(0.0, Qt::transparent);
        }
        GlobeRenderer::FrameInput in = input;
        in.meshBedGround = onMesh;
        in.meshBedTop = kBed;
        in.opacity = opacity;
        const QImage image = offscreen.draw(renderer, in);
        *groundDecal = renderer.stats().groundDecal;
        *meshDecal = pass && pass->stats().decal;
        renderer.release();
        return image;
    };
    bool groundDecal = false;
    bool meshDecal = false;
    const QImage plain = drawn(false, 1.0, &groundDecal, &meshDecal);
    QVERIFY(!plain.isNull());
    QVERIFY(!groundDecal && !meshDecal);
    plain.save(outputDir() + QStringLiteral("/imagery-under-the-bed.png"));
    const QImage draped = drawn(true, 1.0, &groundDecal, &meshDecal);
    QVERIFY(!draped.isNull());
    draped.save(outputDir() + QStringLiteral("/imagery-on-the-bed.png"));
    QVERIFY2(groundDecal, "the imagery did not draw as the ground decal");
    QVERIFY2(!meshDecal, "the mesh at its bed drew as a decal");

    // The cell's center: half-transparent black over the plane's blue (half blue over white),
    // then over the bed's red.
    const QColor overPlane(64, 64, 128);
    const QColor overBed(128, 64, 64);
    QVERIFY2(colorDistance(plain.pixelColor(pixel), overPlane) <= 12,
             qPrintable(QStringLiteral("without the flag the center shows %1, expected %2")
                            .arg(plain.pixelColor(pixel).name(), overPlane.name())));
    QVERIFY2(colorDistance(draped.pixelColor(pixel), overBed) <= 12,
             qPrintable(QStringLiteral("with the flag the center shows %1, expected %2")
                            .arg(draped.pixelColor(pixel).name(), overBed.name())));

    // Outside the cell nothing changes: the plane keeps the imagery its tiles drew.
    QRect box;
    for (const Vec3d &corner : corners)
        box |= QRect(pixelOf(camera, corner), QSize(1, 1));
    box.adjust(-3, -3, 3, 3);
    const auto changedOutside = [&](const QImage &a, const QImage &b) {
        int changed = 0;
        for (int y = 0; y < a.height(); ++y)
            for (int x = 0; x < a.width(); ++x)
                if (!box.contains(x, y) &&
                    colorDistance(a.pixelColor(x, y), b.pixelColor(x, y)) > 2)
                    ++changed;
        return changed;
    };
    QCOMPARE(changedOutside(plain, draped), 0);

    // Owner 2026-12-12: the ground is solid at every opacity (the opacity is how much the ground
    // hides what lies under it, NetworkPass's ghost), so the plane and the decal draw the same at
    // half opacity as at full (test_terrain_tiles::tintAndOpacity for the tiles).
    const QImage plainHalf = drawn(false, 0.5, &groundDecal, &meshDecal);
    const QImage drapedHalf = drawn(true, 0.5, &groundDecal, &meshDecal);
    QVERIFY(!plainHalf.isNull() && !drapedHalf.isNull());
    QVERIFY(groundDecal);
    drapedHalf.save(outputDir() + QStringLiteral("/imagery-on-the-bed-half-opacity.png"));
    const auto changedAnywhere = [&](const QImage &a, const QImage &b) {
        int changed = 0;
        for (int y = 0; y < a.height(); ++y)
            for (int x = 0; x < a.width(); ++x)
                if (colorDistance(a.pixelColor(x, y), b.pixelColor(x, y)) > 2)
                    ++changed;
        return changed;
    };
    QCOMPARE(changedAnywhere(plain, plainHalf), 0);
    QCOMPARE(changedAnywhere(draped, drapedHalf), 0);
}

void TestSceneMesh::theSkirtIsGroundUnderTheMeshBed()
{
    // Owner 2026-12-10 ("the skirt walls just like the terrain is treated now"): with the Ground
    // the 2D mesh bed, the skirt from the mesh's boundary down to the plane is ground, not mesh:
    // the ground decal paints it in the ground's color with the imagery draped over it, and the
    // cells' colors leave it out; the decal runs without an imagery provider too, so the walls
    // wear the surface color then. The quad cell of imageryDrapesOnTheMeshBed, with a skirt under
    // its west edge, seen from the west; the imagery is red west of a meridian 10 m west of the
    // cell's center (the wall) and blue east of it (the plane behind the wall along the view, the
    // cell's own ground). No hillshade: a wall and the plane take the same light.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    constexpr double kBed = 60.0;
    constexpr double kSide = 40.0;
    const double cx[4] = {kX0, kX0 + kSide, kX0 + kSide, kX0};
    const double cy[4] = {kY0, kY0, kY0 + kSide, kY0 + kSide};
    auto bed = std::make_shared<MeshSnapshot>();
    bed->revision = 1;
    bed->cellCount = 1;
    bed->triangles = 2;
    bed->onGround = false;
    MeshChunk chunk;
    Vec3d corners[4];
    Vec3d feet[4];
    for (int k = 0; k < 4; ++k) {
        QVERIFY(frame.canvasToWorld(cx[k], cy[k], kBed, corners[k]));
        QVERIFY(frame.canvasToWorld(cx[k], cy[k], 0.0, feet[k]));
        chunk.anchor = chunk.anchor + corners[k] / 4.0;
    }
    const int fan[2][3] = {{0, 1, 2}, {0, 2, 3}};
    const quint32 masks[2] = {2u, 4u};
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
    // The skirt under the west edge (corner 3 to corner 0), as buildMeshSnapshot builds it: the
    // cell's number, every edge masked, no triangle.
    MeshChunk skirt;
    skirt.anchor = bed->chunks.front().anchor;
    const Vec3d wall[2][3] = {{corners[3], corners[0], feet[0]}, {corners[3], feet[0], feet[3]}};
    for (int t = 0; t < 2; ++t)
        for (int k = 0; k < 3; ++k) {
            MeshVertex v;
            const Vec3d rel = wall[t][k] - skirt.anchor;
            v.position[0] = float(rel.x);
            v.position[1] = float(rel.y);
            v.position[2] = float(rel.z);
            v.packed = packMeshVertex(0, quint32(k), 7u);
            skirt.vertices.push_back(v);
        }
    bed->skirt.push_back(std::move(skirt));
    auto colors = std::make_shared<MeshColorsSnapshot>();
    colors->colors = {0x80000000u}; // black, alpha 128
    colors->cellCount = 1;
    colors->revision = 1;

    Vec3d center;
    QVERIFY(frame.canvasToWorld(kX0 + 0.5 * kSide, kY0 + 0.5 * kSide, kBed, center));
    Vec3d onWall; // 10 m under the wall's top edge, half way along it
    QVERIFY(frame.canvasToWorld(kX0, kY0 + 0.5 * kSide, kBed - 10.0, onWall));
    const GeoPoint at = GeoFrame::geodeticFromEcef(center);
    const double metersPerDegree = kDegree * GeoFrame::kSemiMajor * std::cos(at.lat * kDegree);
    SplitImagery imagery(at.lon - 10.0 / metersPerDegree);

    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(SceneCameraModel::Mode::Perspective);
    camera.lookAt(center, 80.0, 90.0, 60.0);
    double eyeX = 0.0;
    double eyeY = 0.0;
    double eyeHeight = 0.0;
    QVERIFY(frame.worldToCanvas(camera.view().eye, eyeX, eyeY, eyeHeight));
    if (eyeX > kX0 + 0.5 * kSide)
        camera.lookAt(center, 80.0, 270.0, 60.0);
    QVERIFY(frame.worldToCanvas(camera.view().eye, eyeX, eyeY, eyeHeight));
    QVERIFY2(eyeX < kX0, qPrintable(QStringLiteral("eye at x %1").arg(eyeX - kX0)));
    GlobeRenderer::FrameInput input = inputFor(camera);
    input.worldBasemap = false;
    input.surfaceColor = Qt::white;
    input.hillshade = false;
    const QPoint wallPixel = pixelOf(camera, onWall);
    const QPoint centerPixel = pixelOf(camera, center);
    QVERIFY(QRect(0, 0, 400, 300).contains(wallPixel));
    QVERIFY(QRect(0, 0, 400, 300).contains(centerPixel));
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);

    const auto drawn = [&](bool meshBedGround, bool withImagery, double opacity, bool *groundDecal,
                           bool *meshDecal) {
        GlobeRenderer renderer;
        if (withImagery)
            renderer.setImageProvider(&imagery);
        MeshPass *pass = nullptr;
        if (opacity > 0.0) {
            auto owned = std::make_unique<MeshPass>();
            pass = owned.get();
            renderer.addPass(std::move(owned));
            pass->setMesh(bed);
            pass->setColors(colors);
            pass->setEdgeStyle(0.0, Qt::transparent);
        }
        GlobeRenderer::FrameInput in = input;
        in.meshBedGround = meshBedGround;
        in.meshBedTop = kBed;
        in.opacity = opacity;
        const QImage image = offscreen.draw(renderer, in);
        *groundDecal = renderer.stats().groundDecal;
        *meshDecal = pass && pass->stats().decal;
        renderer.release();
        return image;
    };
    const auto expect = [&](const QImage &image, const QPoint &pixel, const QColor &color,
                            const char *what) {
        QVERIFY2(colorDistance(image.pixelColor(pixel), color) <= 12,
                 qPrintable(
                     QStringLiteral("%1 shows %2, expected %3")
                         .arg(QLatin1String(what), image.pixelColor(pixel).name(), color.name())));
    };
    bool groundDecal = false;
    bool meshDecal = false;

    // The mesh at its bed with another Ground: the wall is mesh, the cell's color over the plane
    // behind it (half blue over white).
    const QImage meshWall = drawn(false, true, 1.0, &groundDecal, &meshDecal);
    QVERIFY(!meshWall.isNull());
    QVERIFY(!groundDecal && !meshDecal);
    meshWall.save(outputDir() + QStringLiteral("/skirt-as-mesh.png"));
    expect(meshWall, wallPixel, QColor(64, 64, 128), "the wall under another Ground");

    // The mesh bed the Ground: the wall is ground, the imagery (half red over white) on it, the
    // cell's color not; the cell itself keeps its color over its own ground (blue).
    const QImage groundWall = drawn(true, true, 1.0, &groundDecal, &meshDecal);
    QVERIFY(!groundWall.isNull());
    QVERIFY2(groundDecal, "the ground decal did not draw");
    QVERIFY2(!meshDecal, "the mesh at its bed drew as a decal");
    groundWall.save(outputDir() + QStringLiteral("/skirt-as-ground.png"));
    expect(groundWall, wallPixel, QColor(255, 128, 128), "the wall under the mesh bed Ground");
    expect(groundWall, centerPixel, QColor(64, 64, 128), "the cell under the mesh bed Ground");

    // Without a basemap the ground decal still paints the wall: the surface color, as the plane.
    const QImage bareWall = drawn(true, false, 1.0, &groundDecal, &meshDecal);
    QVERIFY(!bareWall.isNull());
    QVERIFY2(groundDecal, "the ground decal did not draw without imagery");
    bareWall.save(outputDir() + QStringLiteral("/skirt-as-ground-no-imagery.png"));
    expect(bareWall, wallPixel, QColor(255, 255, 255), "the wall without imagery");
    const QImage bareMeshWall = drawn(false, false, 1.0, &groundDecal, &meshDecal);
    QVERIFY(!bareMeshWall.isNull() && !groundDecal);
    expect(bareMeshWall, wallPixel, QColor(128, 128, 128),
           "the wall under another Ground without imagery");
    // At full opacity the plane behind the wall is white too, so a wall the decal left alone
    // would pass. At half opacity the plane's tile is half white over the sky, and the decal's
    // coat on the wall is half white over that pixel.
    const QImage sky = drawn(false, false, 0.0, &groundDecal, &meshDecal);
    const QImage bareHalf = drawn(true, false, 0.5, &groundDecal, &meshDecal);
    QVERIFY(!sky.isNull() && !bareHalf.isNull());
    QVERIFY(groundDecal);
    const QColor skyAt = sky.pixelColor(wallPixel);
    const auto half = [](double a, double b) { return int(std::lround(0.5 * (a + b))); };
    const QColor planeHalf(half(255, skyAt.red()), half(255, skyAt.green()),
                           half(255, skyAt.blue()));
    expect(bareHalf, wallPixel,
           QColor(half(255, planeHalf.red()), half(255, planeHalf.green()),
                  half(255, planeHalf.blue())),
           "the wall without imagery at half opacity");
}

namespace
{
/*! \brief Owner 2026-12-11 (I3): one quad cell of side \p side meters from (kX0, kY0), flat at
 *         \p height, as a mesh snapshot at its bed (imageryDrapesOnTheMeshBed's quad); \p center
 *         its middle on the bed. Null when the frame places none of it. */
std::shared_ptr<MeshSnapshot> oneQuadBed(const GeoFrame &frame, double height, double side,
                                         Vec3d *center)
{
    const double cx[4] = {kX0, kX0 + side, kX0 + side, kX0};
    const double cy[4] = {kY0, kY0, kY0 + side, kY0 + side};
    auto bed = std::make_shared<MeshSnapshot>();
    bed->revision = 1;
    bed->cellCount = 1;
    bed->triangles = 2;
    bed->onGround = false;
    MeshChunk chunk;
    Vec3d corners[4];
    for (int k = 0; k < 4; ++k) {
        if (!frame.canvasToWorld(cx[k], cy[k], height, corners[k]))
            return nullptr;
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
    if (!frame.canvasToWorld(kX0 + 0.5 * side, kY0 + 0.5 * side, height, *center))
        return nullptr;
    return bed;
}
} // namespace

void TestSceneMesh::aColorlessCellIsGroundToo()
{
    // Owner 2026-12-11 ("the aerial image should be draped on the mesh"): with the mesh bed the
    // Ground the imagery reached only the cells that showed a color, since the ground draw ran
    // the cells' shader, which draws nothing for a colorless cell: a dry cell, or a mesh whose
    // cell row is off, showed the plane's imagery through its bed (the owner's Bellinge look).
    // The ground draw writes every cell's depth, colored or not: imageryDrapesOnTheMeshBed's
    // quad 60 m over the plane, colorless, shows at its center the red imagery of its own ground
    // point, not the blue of the plane behind it along the view; without the flag, the blue.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    constexpr double kBed = 60.0;
    constexpr double kSide = 40.0;
    Vec3d center;
    const std::shared_ptr<MeshSnapshot> bed = oneQuadBed(frame, kBed, kSide, &center);
    QVERIFY(bed);
    auto colors = std::make_shared<MeshColorsSnapshot>();
    colors->colors = {0u}; // no color at all: a dry cell, or the cell row off
    colors->cellCount = 1;
    colors->revision = 1;
    const GeoPoint at = GeoFrame::geodeticFromEcef(center);
    const double metersPerDegree = kDegree * GeoFrame::kSemiMajor * std::cos(at.lat * kDegree);
    SplitImagery imagery(at.lon + 50.0 / metersPerDegree);

    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(SceneCameraModel::Mode::Perspective);
    camera.lookAt(center, 80.0, 90.0, 60.0);
    double eyeX = 0.0;
    double eyeY = 0.0;
    double eyeHeight = 0.0;
    QVERIFY(frame.worldToCanvas(camera.view().eye, eyeX, eyeY, eyeHeight));
    if (eyeX > kX0 + 0.5 * kSide) // the heading names where the camera looks: stand to the west
        camera.lookAt(center, 80.0, 270.0, 60.0);
    QVERIFY(frame.worldToCanvas(camera.view().eye, eyeX, eyeY, eyeHeight));
    QVERIFY2(eyeX < kX0, qPrintable(QStringLiteral("eye at x %1").arg(eyeX - kX0)));
    GlobeRenderer::FrameInput input = inputFor(camera);
    input.worldBasemap = false; // a white surface under the half-transparent imagery
    input.surfaceColor = Qt::white;
    const QPoint pixel = pixelOf(camera, center);
    QVERIFY(QRect(0, 0, 400, 300).contains(pixel));
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);

    const auto drawn = [&](bool onMesh, bool *groundDecal) {
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        auto owned = std::make_unique<MeshPass>();
        MeshPass *pass = owned.get();
        renderer.addPass(std::move(owned));
        pass->setMesh(bed);
        pass->setColors(colors);
        pass->setEdgeStyle(0.0, Qt::transparent);
        GlobeRenderer::FrameInput in = input;
        in.meshBedGround = onMesh;
        in.meshBedTop = kBed;
        const QImage image = offscreen.draw(renderer, in);
        *groundDecal = renderer.stats().groundDecal;
        renderer.release();
        return image;
    };
    bool groundDecal = false;
    const QImage plain = drawn(false, &groundDecal);
    QVERIFY(!plain.isNull());
    QVERIFY(!groundDecal);
    plain.save(outputDir() + QStringLiteral("/colorless-cell-under-another-ground.png"));
    const QImage draped = drawn(true, &groundDecal);
    QVERIFY(!draped.isNull());
    QVERIFY2(groundDecal, "the ground decal did not draw");
    draped.save(outputDir() + QStringLiteral("/colorless-cell-is-ground.png"));

    const QColor plane(128, 128, 255);  // half blue over white: the plane behind the cell
    const QColor ground(255, 128, 128); // half red over white: the cell's own ground point
    QVERIFY2(colorDistance(plain.pixelColor(pixel), plane) <= 12,
             qPrintable(QStringLiteral("under another Ground the colorless cell shows %1, the "
                                       "plane behind it is %2")
                            .arg(plain.pixelColor(pixel).name(), plane.name())));
    QVERIFY2(colorDistance(draped.pixelColor(pixel), ground) <= 12,
             qPrintable(QStringLiteral("with the mesh bed the Ground the colorless cell shows "
                                       "%1, its own ground point's imagery is %2")
                            .arg(draped.pixelColor(pixel).name(), ground.name())));
}

/*!
 * \brief I3b: SplitImagery's tiles (red west, blue east) with a bed image of their own: half
 *        transparent green everywhere (TileImage::bedLevels, the ground decal's).
 */
class BedImagery : public TileImageProvider
{
public:
    explicit BedImagery(double splitLon) : m_tiles(splitLon) {}
    std::shared_ptr<const TileImage> tileImage(const TileId &tile, bool request) override
    {
        auto it = m_images.find(tile);
        if (it != m_images.end())
            return it.value();
        auto made = std::make_shared<TileImage>(*m_tiles.tileImage(tile, request));
        QImage green(256, 256, QImage::Format_RGBA8888_Premultiplied);
        green.fill(QColor(0, 255, 0, 128));
        made->bedLevels = TileImage::fromImage(green)->levels;
        m_images.insert(tile, made);
        return made;
    }
    int maxDataZoom() const override { return 18; }
    quint64 revision() const override { return 1; }

private:
    SplitImagery m_tiles;
    QHash<TileId, std::shared_ptr<const TileImage>> m_images;
};

void TestSceneMesh::theBedWearsTheBedsImagery()
{
    // I3b (owner 2026-12-11): a tile carries two images, the tiles' (the plane or the terrain)
    // and the mesh bed's, so an imagery layer draped on one surface alone stays off the other.
    // The ground decal paints the bed's image: imageryDrapesOnTheMeshBed's quad, half-
    // transparent black, over tiles red west of the meridian and blue east of it whose bed image
    // is half-transparent green. Without the flag the center shows the cell over the plane's
    // blue; with it, over the bed's green, not the tiles' red of its ground point. Outside the
    // cell the plane keeps the tiles' image: no pixel changes.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    constexpr double kBed = 60.0;
    constexpr double kSide = 40.0;
    Vec3d center;
    const std::shared_ptr<MeshSnapshot> bed = oneQuadBed(frame, kBed, kSide, &center);
    QVERIFY(bed);
    auto colors = std::make_shared<MeshColorsSnapshot>();
    colors->colors = {0x80000000u}; // black, alpha 128
    colors->cellCount = 1;
    colors->revision = 1;
    const GeoPoint at = GeoFrame::geodeticFromEcef(center);
    const double metersPerDegree = kDegree * GeoFrame::kSemiMajor * std::cos(at.lat * kDegree);
    BedImagery imagery(at.lon + 50.0 / metersPerDegree);

    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(SceneCameraModel::Mode::Perspective);
    camera.lookAt(center, 80.0, 90.0, 60.0);
    double eyeX = 0.0;
    double eyeY = 0.0;
    double eyeHeight = 0.0;
    QVERIFY(frame.worldToCanvas(camera.view().eye, eyeX, eyeY, eyeHeight));
    if (eyeX > kX0 + 0.5 * kSide) // the heading names where the camera looks: stand to the west
        camera.lookAt(center, 80.0, 270.0, 60.0);
    QVERIFY(frame.worldToCanvas(camera.view().eye, eyeX, eyeY, eyeHeight));
    QVERIFY2(eyeX < kX0, qPrintable(QStringLiteral("eye at x %1").arg(eyeX - kX0)));
    GlobeRenderer::FrameInput input = inputFor(camera);
    input.worldBasemap = false; // a white surface under the half-transparent imagery
    input.surfaceColor = Qt::white;
    const QPoint pixel = pixelOf(camera, center);
    QVERIFY(QRect(0, 0, 400, 300).contains(pixel));
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);

    const auto drawn = [&](bool onMesh, bool *groundDecal) {
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        auto owned = std::make_unique<MeshPass>();
        MeshPass *pass = owned.get();
        renderer.addPass(std::move(owned));
        pass->setMesh(bed);
        pass->setColors(colors);
        pass->setEdgeStyle(0.0, Qt::transparent);
        GlobeRenderer::FrameInput in = input;
        in.meshBedGround = onMesh;
        in.meshBedTop = kBed;
        const QImage image = offscreen.draw(renderer, in);
        *groundDecal = renderer.stats().groundDecal;
        renderer.release();
        return image;
    };
    bool groundDecal = false;
    const QImage plain = drawn(false, &groundDecal);
    QVERIFY(!plain.isNull());
    QVERIFY(!groundDecal);
    plain.save(outputDir() + QStringLiteral("/bed-imagery-under-another-ground.png"));
    const QImage draped = drawn(true, &groundDecal);
    QVERIFY(!draped.isNull());
    QVERIFY2(groundDecal, "the ground decal did not draw");
    draped.save(outputDir() + QStringLiteral("/bed-imagery-on-the-bed.png"));

    const QColor overPlane(64, 64, 128); // the cell over half blue over white
    const QColor overBed(64, 128, 64);   // the cell over the bed's half green over white
    QVERIFY2(colorDistance(plain.pixelColor(pixel), overPlane) <= 12,
             qPrintable(QStringLiteral("under another Ground the center shows %1, expected %2")
                            .arg(plain.pixelColor(pixel).name(), overPlane.name())));
    QVERIFY2(colorDistance(draped.pixelColor(pixel), overBed) <= 12,
             qPrintable(QStringLiteral("with the mesh bed the Ground the center shows %1, the "
                                       "bed's own imagery gives %2")
                            .arg(draped.pixelColor(pixel).name(), overBed.name())));
    // The plane outside the cell keeps the tiles' image.
    QRect box;
    const double cx[4] = {kX0, kX0 + kSide, kX0 + kSide, kX0};
    const double cy[4] = {kY0, kY0, kY0 + kSide, kY0 + kSide};
    for (int k = 0; k < 4; ++k) {
        Vec3d corner;
        QVERIFY(frame.canvasToWorld(cx[k], cy[k], kBed, corner));
        box |= QRect(pixelOf(camera, corner), QSize(1, 1));
    }
    box.adjust(-3, -3, 3, 3);
    int changed = 0;
    for (int y = 0; y < plain.height(); ++y)
        for (int x = 0; x < plain.width(); ++x)
            if (!box.contains(x, y) &&
                colorDistance(plain.pixelColor(x, y), draped.pixelColor(x, y)) > 2)
                ++changed;
    QCOMPARE(changed, 0);
}

/*!
 * \brief Owner 2026-12-12 (the layer tree's order counts): SplitImagery's tiles with, when
 *        \p over, an opaque green image over the mesh (TileImage::overLevels, the renderer's to
 *        paint after the cells).
 */
class OverImagery : public TileImageProvider
{
public:
    OverImagery(double splitLon, bool over) : m_tiles(splitLon), m_over(over) {}
    std::shared_ptr<const TileImage> tileImage(const TileId &tile, bool request) override
    {
        auto it = m_images.find(tile);
        if (it != m_images.end())
            return it.value();
        auto made = std::make_shared<TileImage>(*m_tiles.tileImage(tile, request));
        if (m_over) {
            QImage green(256, 256, QImage::Format_RGBA8888_Premultiplied);
            green.fill(QColor(0, 255, 0));
            made->overLevels = TileImage::fromImage(green)->levels;
        }
        m_images.insert(tile, made);
        return made;
    }
    int maxDataZoom() const override { return 18; }
    quint64 revision() const override { return 1; }

private:
    SplitImagery m_tiles;
    bool m_over;
    QHash<TileId, std::shared_ptr<const TileImage>> m_images;
};

void TestSceneMesh::imageryAboveTheMeshPaintsOverIt()
{
    // Owner 2026-12-12 ("when I have a DEM raster above the mesh in the tree view, the mesh is
    // rendered first anyway"): the imagery layers above the mesh in the layer tree make a third
    // image of each tile (TileImage::overLevels), which the renderer paints onto the ground right
    // after the mesh pass (the ground decal pipeline in its over mode), so they cover the cells
    // and the ground around them at their own alpha. theBedWearsTheBedsImagery's quad at its
    // bed, 60 m, over a plateau at 30 m (a terrain Ground): without the flag the center shows the
    // cell over the tiles; with it and an opaque green over image, green at the center and on
    // the plateau beside the quad; with the flag but no over image nothing changes. Then a mesh
    // draped on the terrain (painted as a decal itself): the green covers its cells too.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    constexpr double kBed = 60.0;
    constexpr double kSide = 40.0;
    constexpr float kPlateau = 30.0f;
    const QColor green(0, 255, 0);
    Vec3d center;
    const std::shared_ptr<MeshSnapshot> bed = oneQuadBed(frame, kBed, kSide, &center);
    QVERIFY(bed);
    auto colors = std::make_shared<MeshColorsSnapshot>();
    colors->colors = {0x80000000u}; // black, alpha 128
    colors->cellCount = 1;
    colors->revision = 1;
    const GeoPoint at = GeoFrame::geodeticFromEcef(center);
    const double metersPerDegree = kDegree * GeoFrame::kSemiMajor * std::cos(at.lat * kDegree);
    const double splitLon = at.lon + 50.0 / metersPerDegree;
    PlateauHeights plateau(kPlateau);

    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(SceneCameraModel::Mode::Perspective);
    camera.lookAt(center, 80.0, 90.0, 60.0);
    double eyeX = 0.0;
    double eyeY = 0.0;
    double eyeHeight = 0.0;
    QVERIFY(frame.worldToCanvas(camera.view().eye, eyeX, eyeY, eyeHeight));
    if (eyeX > kX0 + 0.5 * kSide) // the heading names where the camera looks: stand to the west
        camera.lookAt(center, 80.0, 270.0, 60.0);
    QVERIFY(frame.worldToCanvas(camera.view().eye, eyeX, eyeY, eyeHeight));
    QVERIFY2(eyeX < kX0, qPrintable(QStringLiteral("eye at x %1").arg(eyeX - kX0)));
    GlobeRenderer::FrameInput input = inputFor(camera);
    input.worldBasemap = false;
    input.surfaceColor = Qt::white;
    input.meshBedTop = kBed; // the view's: the bed stands above the terrain
    // The view's base height under a terrain Ground is the terrain's lowest point: the plateau
    // lies AT the base, so the ground decal's slab test (above the base alone) would leave it
    // out; the over mode paints the whole ground.
    input.baseHeight = double(kPlateau);
    const QPoint pixel = pixelOf(camera, center);
    QVERIFY(QRect(0, 0, 400, 300).contains(pixel));
    // The plateau beside the quad, 15 m north of its north edge, off the quad's cover.
    Vec3d beside;
    QVERIFY(frame.canvasToWorld(kX0 + 0.5 * kSide, kY0 + kSide + 15.0, double(kPlateau), beside));
    const QPoint besidePixel = pixelOf(camera, beside);
    QVERIFY2(QRect(0, 0, 400, 300).contains(besidePixel),
             qPrintable(QStringLiteral("beside the quad: pixel %1, %2")
                            .arg(besidePixel.x())
                            .arg(besidePixel.y())));
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);

    const auto drawn = [&](bool overMesh, bool withImage, bool *overDecal) {
        OverImagery imagery(splitLon, withImage);
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        renderer.setHeightProvider(&plateau);
        auto owned = std::make_unique<MeshPass>();
        MeshPass *pass = owned.get();
        renderer.addPass(std::move(owned));
        renderer.setOverImageryAnchor(pass);
        pass->setMesh(bed);
        pass->setColors(colors);
        pass->setEdgeStyle(0.0, Qt::transparent);
        GlobeRenderer::FrameInput in = input;
        in.imageryOverMesh = overMesh;
        const QImage image = offscreen.draw(renderer, in);
        *overDecal = renderer.stats().overDecal;
        renderer.release();
        return image;
    };
    bool overDecal = false;
    const QImage plain = drawn(false, true, &overDecal);
    QVERIFY(!plain.isNull());
    QVERIFY(!overDecal);
    plain.save(outputDir() + QStringLiteral("/over-imagery-under.png"));
    QVERIFY2(colorDistance(plain.pixelColor(pixel), green) > 100,
             qPrintable(QStringLiteral("without the flag the center shows %1")
                            .arg(plain.pixelColor(pixel).name())));
    QVERIFY2(colorDistance(plain.pixelColor(besidePixel), green) > 100,
             qPrintable(QStringLiteral("without the flag the plateau shows %1")
                            .arg(plain.pixelColor(besidePixel).name())));
    const QImage painted = drawn(true, true, &overDecal);
    QVERIFY(!painted.isNull());
    QVERIFY2(overDecal, "the imagery over the mesh did not draw");
    painted.save(outputDir() + QStringLiteral("/over-imagery-over.png"));
    QVERIFY2(colorDistance(painted.pixelColor(pixel), green) <= 12,
             qPrintable(QStringLiteral("over the mesh the center shows %1, expected the green "
                                       "layer over the cell")
                            .arg(painted.pixelColor(pixel).name())));
    QVERIFY2(colorDistance(painted.pixelColor(besidePixel), green) <= 12,
             qPrintable(QStringLiteral("beside the quad the plateau shows %1, expected green")
                            .arg(painted.pixelColor(besidePixel).name())));
    // The flag without an image over the mesh changes nothing.
    const QImage bare = drawn(true, false, &overDecal);
    QVERIFY(!bare.isNull());
    QVERIFY(overDecal);
    int changed = 0;
    for (int y = 0; y < plain.height(); ++y)
        for (int x = 0; x < plain.width(); ++x)
            if (colorDistance(plain.pixelColor(x, y), bare.pixelColor(x, y)) > 2)
                ++changed;
    QCOMPARE(changed, 0);

    // A mesh draped on the terrain paints its cells as a decal; the green lands over them.
    SWMM2DResultsLayer layer;
    showFields(layer, QStringLiteral("smooth depth"));
    layer.smoothDepthFillSublayer()->setOpacity(1.0);
    const auto drapedColors = buildMeshColors(layer, nullptr, nullptr, true);
    const auto fields = buildMeshFields(layer);
    QVERIFY(drapedColors && fields && !fields->layers.empty());
    double lon0 = 0.0;
    double lat0 = 0.0;
    QVERIFY(frame.canvasToGeodetic(kX0, kY0, lon0, lat0));
    BumpHeights bumps(30.0, 3.0, 4.0, lon0, lat0);
    HeightField relief;
    relief.setProvider(&bumps);
    relief.setMeshPlacement(MeshPlacement::Draped);
    const auto onGround = buildMeshSnapshot(layer, frame, &relief);
    QVERIFY(onGround && onGround->onGround);
    SceneCameraModel down;
    lookDown(down, frame);
    GlobeRenderer::FrameInput downInput = inputFor(down);
    downInput.worldBasemap = false;
    downInput.surfaceColor = Qt::white;
    const auto drawDraped = [&](bool withMesh, bool overMesh, bool *decal, bool *overDrawn) {
        OverImagery imagery(splitLon, true);
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        renderer.setHeightProvider(&bumps);
        MeshPass *pass = nullptr;
        if (withMesh) {
            auto owned = std::make_unique<MeshPass>();
            pass = owned.get();
            renderer.addPass(std::move(owned));
            renderer.setOverImageryAnchor(pass);
            pass->setMesh(onGround);
            pass->setColors(drapedColors);
            pass->setFields(fields);
            pass->setEdgeStyle(0.0, Qt::transparent);
        }
        GlobeRenderer::FrameInput in = downInput;
        in.imageryOverMesh = overMesh;
        const QImage image = offscreen.draw(renderer, in);
        *decal = pass && pass->stats().decal;
        *overDrawn = renderer.stats().overDecal;
        renderer.release();
        return image;
    };
    bool decal = false;
    const QImage terrain = drawDraped(false, false, &decal, &overDecal);
    const QImage cells = drawDraped(true, false, &decal, &overDecal);
    QVERIFY(!terrain.isNull() && !cells.isNull());
    QVERIFY2(decal && !overDecal, "the draped mesh did not paint as a decal");
    cells.save(outputDir() + QStringLiteral("/over-imagery-draped-under.png"));
    // A pixel the cells color: the one the mesh changes most.
    QPoint cellPixel(-1, -1);
    int most = 0;
    for (int y = 0; y < cells.height(); ++y)
        for (int x = 0; x < cells.width(); ++x) {
            const int d = colorDistance(terrain.pixelColor(x, y), cells.pixelColor(x, y));
            if (d > most) {
                most = d;
                cellPixel = QPoint(x, y);
            }
        }
    QVERIFY2(most > 40, "the draped mesh colored no pixel");
    const QImage covered = drawDraped(true, true, &decal, &overDecal);
    QVERIFY(!covered.isNull());
    QVERIFY2(decal && overDecal, "the draped mesh or the imagery over it did not draw");
    covered.save(outputDir() + QStringLiteral("/over-imagery-draped-over.png"));
    QVERIFY2(
        colorDistance(covered.pixelColor(cellPixel), green) <= 12,
        qPrintable(QStringLiteral("over the draped mesh the cell pixel shows %1, expected green")
                       .arg(covered.pixelColor(cellPixel).name())));
}

void TestSceneMesh::imageryOnTheBedReplacesTheFlatFill()
{
    // Owner 2026-12-11 ("replace the bed's flat fill with the imagery"): with the mesh bed the
    // Ground and imagery painted on it, the mesh layer's flat cell fill (the khaki over the
    // owner's Bellinge imagery) is left to the imagery: under the results and alone, the dry
    // quad shows nothing of its own and a wet cell its depth class alone. A ramp or category
    // color is the row's own display and stays. Without imagery the flat fill paints as before.
    std::unique_ptr<FakeSource> source = squaresPlusQuad();
    SWMM2DMeshLayer meshLayer(meshResultOf(*source));
    SWMM2DResultsLayer layer;
    std::vector<float> depths(9, 1.0f);
    depths[8] = 0.0f; // the quad is dry
    showDepthFill(layer, std::move(source), {depths});
    const QColor khaki(190, 180, 150);
    auto *fill = meshLayer.meshFillSublayer()->fillStyle();
    fill->setUseElevationRamp(false);
    fill->setFillColor(khaki);

    const auto painted = buildMeshColors(layer, &meshLayer);
    QVERIFY(painted);
    QCOMPARE(unpack(painted->colors[8]).rgba(), khaki.rgba());
    const auto imagery = buildMeshColors(layer, &meshLayer, nullptr, false, true);
    QVERIFY(imagery);
    QVERIFY2((imagery->colors[8] >> 24) == 0u,
             qPrintable(QStringLiteral("with imagery on the bed the dry quad shows %1")
                            .arg(unpack(imagery->colors[8]).name(QColor::HexArgb))));
    QVERIFY2(colorDistance(unpack(imagery->colors[0]), expectedDepthColor(layer, 1.0)) <= 1,
             qPrintable(QStringLiteral("wet cell 0 shows %1, its depth class alone is %2")
                            .arg(unpack(imagery->colors[0]).name(QColor::HexArgb),
                                 expectedDepthColor(layer, 1.0).name())));
    // The mesh layer alone: the same.
    QCOMPARE(unpack(buildMeshColors(meshLayer)->colors[8]).rgba(), khaki.rgba());
    QCOMPARE(buildMeshColors(meshLayer, nullptr, true)->colors[8] >> 24, 0u);
    // The elevation ramp (the bed rises to the east and north): the row's own colors stay.
    fill->setUseElevationRamp(true);
    const auto ramp = buildMeshColors(meshLayer, nullptr, true);
    QVERIFY(ramp);
    QCOMPARE(ramp->colors[8] >> 24, 255u);
    QVERIFY2(unpack(ramp->colors[8]).rgb() != khaki.rgb(), "the ramp painted the flat color");
}

namespace
{
/*!
 * \brief Owner 2026-12-15 (one drape on the mesh bed): opaque imagery of one color on every
 *        tile and a bed image of another (transparent at alpha 0), the same picture at every
 *        zoom, to tell the plane's copy from the bed's in a frame.
 */
class SolidImagery : public TileImageProvider
{
public:
    SolidImagery(const QColor &tiles, const QColor &bed) : m_tiles(tiles), m_bed(bed) {}
    std::shared_ptr<const TileImage> tileImage(const TileId &, bool) override
    {
        if (!m_image) {
            QImage tiles(256, 256, QImage::Format_RGBA8888_Premultiplied);
            tiles.fill(m_tiles);
            auto made = std::make_shared<TileImage>(*TileImage::fromImage(tiles));
            QImage bed(256, 256, QImage::Format_RGBA8888_Premultiplied);
            bed.fill(m_bed);
            made->bedLevels = TileImage::fromImage(bed)->levels;
            m_image = made;
        }
        return m_image;
    }
    int maxDataZoom() const override { return 18; }
    quint64 revision() const override { return 1; }

private:
    QColor m_tiles;
    QColor m_bed;
    std::shared_ptr<const TileImage> m_image;
};

/*! \brief The bundled Bellinge mesh (examples/bellinge_2d, beside the test data's tree) as a
 *         mesh result; empty when the file is not there. */
mesh::MeshResult bellingeMesh()
{
    mesh::MeshResult result;
    QFile file(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
                   .filePath(QStringLiteral(
                       "../../../examples/bellinge_2d/BellingeSWMM_v021_nopervious.2dm")));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return result;
    int section = 0; // 1 vertices, 2 triangles, 3 quads
    const QRegularExpression blanks(QStringLiteral("\\s+"));
    while (!file.atEnd()) {
        const QString line = QString::fromLatin1(file.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char(';')))
            continue;
        if (line.startsWith(QLatin1Char('['))) {
            section = line == QLatin1String("[2D_VERTICES]")    ? 1
                      : line == QLatin1String("[2D_TRIANGLES]") ? 2
                      : line == QLatin1String("[2D_QUADS]")     ? 3
                                                                : 0;
            continue;
        }
        const QStringList parts = line.split(blanks);
        if (section == 1 && parts.size() >= 3) {
            mesh::MeshVertex vertex;
            vertex.xy = QPointF(parts[0].toDouble(), parts[1].toDouble());
            vertex.z = parts[2].toDouble();
            result.vertices.append(vertex);
        } else if ((section == 2 && parts.size() >= 3) || (section == 3 && parts.size() >= 4)) {
            mesh::MeshTriangle cell;
            cell.v0 = parts[0].toInt();
            cell.v1 = parts[1].toInt();
            cell.v2 = parts[2].toInt();
            cell.v3 = section == 3 ? parts[3].toInt() : -1;
            result.triangles.append(cell);
        }
    }
    return result;
}
} // namespace

void TestSceneMesh::theDecalCoversTheBellingeBed()
{
    // Owner 2026-12-15 ("two drapings, one on the flat surface under the mesh and one on top of
    // it ... through the mesh cells"): with the mesh bed the Ground, the bed writes its depth
    // before the ground decal, so a bed pixel's color is the plane's imagery of the point behind
    // the bed along the view until the decal repaints it with the bed's own; a pixel the decal
    // missed would keep that offset copy, seen through a bare or translucent cell. The Bellinge
    // example mesh (27,628 cells, bed 7-54 m over the plane at its lowest bed), the tiles red,
    // the bed image green, the cells bare, seen from the boundary's highest and lowest points
    // and from inside at the owner's zoom: no cell pixel (one that is blue in a second frame
    // with the cells opaque blue, drawn by the mesh pipeline, not the decal) wears the red. A
    // diagnostic: the counts are logged with the frames.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    mesh::MeshResult result = bellingeMesh();
    if (result.vertices.isEmpty())
        QSKIP("The Bellinge example mesh is not beside the test data");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 25832);
    GeoFrame frame(&srs);
    QVERIFY(frame.isGlobe());
    SWMM2DMeshLayer meshLayer(std::move(result));
    const MeshTopology topology = meshTopology(meshLayer, 1.0);
    QVERIFY(topology.cellCount > 1000);
    double minBed = std::numeric_limits<double>::infinity();
    double maxBed = -minBed;
    for (double z : topology.bed)
        if (std::isfinite(z)) {
            minBed = std::min(minBed, z);
            maxBed = std::max(maxBed, z);
        }
    HeightField relief;
    relief.setMeshPlacement(MeshPlacement::AtBed);
    relief.setRelief(1.0, minBed); // the datum: the lowest bed, as GlobeView::syncReference
    const std::shared_ptr<const MeshSnapshot> bed =
        buildMeshSnapshot(topology, frame, &relief, MeshGroundGeometry::Prism);
    QVERIFY(bed && !bed->onGround && !bed->chunks.empty() && !bed->boundaryLoops.empty());
    // The boundary's highest and lowest vertices, and one inside the mesh.
    Vec3d high;
    Vec3d low;
    double highest = -std::numeric_limits<double>::infinity();
    double lowest = std::numeric_limits<double>::infinity();
    for (const std::vector<Vec3d> &loop : bed->boundaryLoops)
        for (const Vec3d &p : loop) {
            double x = 0.0, y = 0.0, h = 0.0;
            if (!frame.worldToCanvas(p, x, y, h))
                continue;
            if (h > highest) {
                highest = h;
                high = p;
            }
            if (h < lowest) {
                lowest = h;
                low = p;
            }
        }
    Vec3d inside;
    {
        const int v = topology.scene.size() / 2;
        QVERIFY(frame.canvasToWorld(topology.scene[v].x(), -topology.scene[v].y(),
                                    topology.bed[std::size_t(v)], inside));
    }
    qInfo("Bellinge: %d cells, bed %.1f-%.1f m, boundary %.1f-%.1f m", topology.cellCount, minBed,
          maxBed, lowest, highest);

    const int cells = topology.cellCount;
    auto bare = std::make_shared<MeshColorsSnapshot>();
    bare->colors.assign(std::size_t(cells), 0u);
    bare->cellCount = cells;
    bare->revision = 1;
    auto blue = std::make_shared<MeshColorsSnapshot>();
    blue->colors.assign(std::size_t(cells), 0xFFFF0000u); // opaque blue
    blue->cellCount = cells;
    blue->revision = 2;
    SolidImagery green(QColor(255, 0, 0), QColor(0, 255, 0));
    SolidImagery clear(QColor(255, 0, 0), QColor(0, 0, 0, 0));
    const QSize size(800, 600);
    Offscreen offscreen(*device.rhi, size);
    QVERIFY(offscreen.ok);
    const auto drawn = [&](const SceneCameraModel &camera, TileImageProvider &imagery,
                           const std::shared_ptr<const MeshColorsSnapshot> &colors,
                           bool *groundDecal) {
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        auto owned = std::make_unique<MeshPass>();
        MeshPass *pass = owned.get();
        renderer.addPass(std::move(owned));
        pass->setMesh(bed);
        pass->setColors(colors);
        pass->setEdgeStyle(0.0, Qt::transparent);
        GlobeRenderer::FrameInput input = inputFor(camera);
        input.worldBasemap = false;
        input.surfaceColor = Qt::white;
        input.meshBedGround = true;
        input.meshBedTop = maxBed;
        input.baseHeight = minBed;
        const QImage image = offscreen.draw(renderer, input);
        *groundDecal = renderer.stats().groundDecal;
        renderer.release();
        return image;
    };
    struct View {
        const char *name;
        Vec3d target;
        double range;
        double heading;
        double tilt;
    };
    const View views[] = {
        {"edge-high-look-n", high, 120.0, 0.0, 65.0},
        {"edge-high-look-e", high, 120.0, 90.0, 65.0},
        {"edge-high-look-s", high, 120.0, 180.0, 65.0},
        {"edge-high-look-w", high, 120.0, 270.0, 65.0},
        {"edge-low-look-n", low, 120.0, 0.0, 65.0},
        {"edge-low-look-e", low, 120.0, 90.0, 65.0},
        {"edge-low-look-s", low, 120.0, 180.0, 65.0},
        {"edge-low-look-w", low, 120.0, 270.0, 65.0},
        {"inside-far", inside, 250.0, 45.0, 70.0},
        {"inside-near", inside, 60.0, 225.0, 60.0},
    };
    int totalMisses = 0;
    for (const View &v : views) {
        SceneCameraModel camera;
        camera.setFrame(&frame);
        camera.setViewportSize(size);
        camera.setMode(SceneCameraModel::Mode::Perspective);
        camera.lookAt(v.target, v.range, v.heading, v.tilt);
        bool decal = false;
        const QImage painted = drawn(camera, green, bare, &decal);
        QVERIFY2(!painted.isNull() && decal,
                 qPrintable(QStringLiteral("%1: no frame with the ground decal").arg(v.name)));
        const QImage silhouette = drawn(camera, clear, blue, &decal);
        QVERIFY(!silhouette.isNull());
        painted.save(outputDir() + QStringLiteral("/bellinge-drape-%1-bed.png").arg(v.name));
        silhouette.save(outputDir() + QStringLiteral("/bellinge-drape-%1-cells.png").arg(v.name));
        const auto cell = [&](int x, int y) {
            if (x < 0 || y < 0 || x >= size.width() || y >= size.height())
                return false;
            const QColor c = silhouette.pixelColor(x, y);
            return c.blue() > 180 && c.red() < 80 && c.green() < 80;
        };
        int cellPixels = 0;
        int misses = 0;
        for (int y = 0; y < size.height(); ++y)
            for (int x = 0; x < size.width(); ++x) {
                if (!cell(x, y))
                    continue;
                ++cellPixels;
                // Not at the silhouette's edge: a pixel half plane, half cell is no miss.
                if (!(cell(x - 1, y) && cell(x + 1, y) && cell(x, y - 1) && cell(x, y + 1)))
                    continue;
                const QColor c = painted.pixelColor(x, y);
                if (c.red() > 180 && c.green() < 80 && c.blue() < 80)
                    ++misses;
            }
        qInfo("%s: %d cell pixels, %d wear the plane's red", v.name, cellPixels, misses);
        QVERIFY2(cellPixels > 2000,
                 qPrintable(QStringLiteral("%1: only %2 cell pixels").arg(v.name).arg(cellPixels)));
        totalMisses += misses;
    }
    QVERIFY2(totalMisses == 0,
             qPrintable(QStringLiteral("%1 cell pixels show the plane's imagery: the ground decal "
                                       "missed them")
                            .arg(totalMisses)));
}

void TestSceneMesh::theDecalLeavesTheBarePlaneAlone()
{
    // Owner 2026-12-15 (dots of imagery toward the horizon on a bare plane, with the mesh bed
    // the Ground): the ground decal reads the ground under a pixel back from the depth in single
    // precision, through the projection, the view and the tile's frame, so far from the eye the
    // plane's reconstructed height scatters by centimeters, past the slab's fixed tolerance, and
    // the decal painted the bed's image onto the plane there; the same imagery under it hid the
    // dots, a bare plane showed them. With the mesh bed the Ground but no mesh in the pass (the
    // depth holds the plane alone), seen with the horizon in view: a frame with the bed image
    // green and one with it red, over the same red tiles, are the same picture, since every
    // pixel the decal paints on the plane is a miss.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 25832);
    GeoFrame frame(&srs);
    QVERIFY(frame.isGlobe());
    Vec3d target;
    QVERIFY(frame.canvasToWorld(590000.0, 6135000.0, 7.0, target)); // near Bellinge
    SolidImagery greenBed(QColor(255, 0, 0), QColor(0, 255, 0));
    SolidImagery redBed(QColor(255, 0, 0), QColor(255, 0, 0));
    const QSize size(800, 600);
    Offscreen offscreen(*device.rhi, size);
    QVERIFY(offscreen.ok);
    const auto drawn = [&](const SceneCameraModel &camera, TileImageProvider &imagery,
                           bool *groundDecal) {
        GlobeRenderer renderer;
        renderer.setImageProvider(&imagery);
        GlobeRenderer::FrameInput input = inputFor(camera);
        input.worldBasemap = false;
        input.surfaceColor = Qt::white;
        input.meshBedGround = true;
        input.meshBedTop = 54.0; // Bellinge's bed over its lowest point, the datum
        input.baseHeight = 7.0;
        const QImage image = offscreen.draw(renderer, input);
        *groundDecal = renderer.stats().groundDecal;
        renderer.release();
        return image;
    };
    struct View {
        const char *name;
        double range;
        double heading;
        double tilt;
    };
    const View views[] = {
        {"horizon-from-5km-up", 30000.0, 0.0, 80.0},
        {"horizon-from-350m-up", 4000.0, 135.0, 85.0},
        {"oblique-from-4km-up", 8000.0, 270.0, 60.0},
    };
    int totalDots = 0;
    for (const View &v : views) {
        SceneCameraModel camera;
        camera.setFrame(&frame);
        camera.setViewportSize(size);
        camera.setMode(SceneCameraModel::Mode::Perspective);
        camera.lookAt(target, v.range, v.heading, v.tilt);
        bool decal = false;
        const QImage green = drawn(camera, greenBed, &decal);
        QVERIFY2(!green.isNull() && decal,
                 qPrintable(QStringLiteral("%1: no frame with the ground decal").arg(v.name)));
        const QImage red = drawn(camera, redBed, &decal);
        QVERIFY(!red.isNull() && red.size() == green.size());
        QImage diff(size, QImage::Format_RGB32);
        diff.fill(Qt::black);
        int dots = 0;
        for (int y = 0; y < size.height(); ++y)
            for (int x = 0; x < size.width(); ++x)
                if (green.pixel(x, y) != red.pixel(x, y)) {
                    ++dots;
                    diff.setPixel(x, y, 0xFFFFFFFFu);
                }
        green.save(outputDir() + QStringLiteral("/bare-plane-%1-green.png").arg(v.name));
        diff.save(outputDir() + QStringLiteral("/bare-plane-%1-diff.png").arg(v.name));
        qInfo("%s: %d plane pixels wear the bed's image", v.name, dots);
        totalDots += dots;
    }
    QVERIFY2(totalDots == 0,
             qPrintable(QStringLiteral("%1 plane pixels wear the bed's image: the ground decal "
                                       "painted the bare plane")
                            .arg(totalDots)));
}

QTEST_MAIN(TestSceneMesh)
#include "test_scene_mesh.moc"
