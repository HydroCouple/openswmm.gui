/**
 * @file      test_globe_particle_view.cpp
 * @brief     Particle Tracer (PARTICLE_TRACER_PLAN_2026-12-09.md, 3D): a particle trace layer in a
 *            real project window's 3D view.
 * @details   A project window on globe3d_mesh/mesh2d.inp (EPSG:32632) with the 3D Scene shown; a
 *            synthetic 2D results channel (particletrace_fixture.h: unit quads, a bed at 0, 1 m of
 *            water flowing east at 0.5 m/s, placed beside the model) added as the app adds one, a
 *            particle trace run on it and its layer added following the results. Offscreen the
 *            scene does not render, so the cases read what the view hands the scene item:
 *            - the particles appear: a marker per particle of the trace's current frame in the
 *              style's color and size, standing on the water (the channel's depth over the bed's
 *              displayed height) with the Water surface and the water row shown, on the bed with
 *              the Terrain surface, lifted by the height offset; stranded ones left out when the
 *              style hides them;
 *            - a results step moves them; hiding the layer removes them and showing it brings them
 *              back; hiding its row draws none; removing the layer removes them;
 *            - the 3D options are properties of the style (the layer style dialog's grid) and
 *              round-trip through its JSON;
 *            - clicks on the 3D view with the Particle Tracer's Add points pressed land as release
 *              points where they hit the map (owner 2026-12-09: the point select);
 *            - on a mesh draped on the reference plane, the particles on the water ride its true
 *              level (the bed plus the depth, as displayed) like the water, not the plane plus the
 *              depth; with the Terrain surface they stand on the drawn mesh (owner 2026-12-09);
 *            - the trace's release geometry (its "Release geometry" row, owner 2026-12-09) lies
 *              where the particles do: its points as rings, its lines and the cell's outline as
 *              pieces about a cell long, a light casing under each dark line; its row shows and
 *              hides it apart from the particles; and ParticlePass draws it on a device;
 *            - the trace's concentration (its "Concentration" row, owner 2026-12-10) fills each
 *              cell holding mass in its class's color, on the water as the particles are; its row
 *              shows and hides it; and ParticlePass draws the cells, blended, on a device.
 *            Outputs go to tests/output/globe3d/particles.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/particletracelayer.h"
#include "layers/swmm2dresultslayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/spatialreferencesystem.h"
#include "map/tools/maptoolselect.h"
#include "output/particletracejob.h"
#include "output/particletracerun.h"
#include "particletrace_fixture.h"
#include "project/openswmmvisworkspace.h"
#include "render/sublayers/watersurfacesublayer.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/heightfield.h"
#include "scene/globesceneitem.h"
#include "scene/globeview.h"
#include "scene/meshsnapshot.h"
#include "scene/particlepass.h"
#include "scene/particlesnapshot.h"
#include "scene/scenecameramodel.h"
#include "scene/surfacekind.h"
#include "scene/terraindisplaymodel.h"
#include "swmmvisprojectwindow.h"
#include "ui/panels/particletracepanel.h"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonObject>
#include <QLineF>
#include <QMetaProperty>
#include <QOffscreenSurface>
#include <QPushButton>
#include <QSettings>
#include <QTest>

#include <rhi/qrhi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

using namespace openswmmvis::scene;
using openswmmvis::particles::ParticleState;
using openswmmvis::particles::ParticleStyle;
using openswmmvis::particles::ParticleTraceLayer;
using openswmmvis::particles::ParticleTraceReply;
using openswmmvis::particles::ParticleTraceRequest;
using openswmmvis::particles::ReleaseSource;

namespace
{

constexpr int kNx = 200;       ///< The channel: 200 m long ...
constexpr int kNy = 4;         ///< ... and 4 m wide, unit quads.
constexpr int kFrames = 5;     ///< 60 s apart.
constexpr double kStep = 60.0; ///< s.
constexpr double kDepth = 1.0; ///< m, every cell, every frame.
constexpr int kParticles = 40;
constexpr int kReleaseCell = 1 * kNx + 20; ///< Row 1, column 20: 20 m along the channel.
constexpr double kHeightTolerance = 0.05;  ///< m: the anchors are float offsets over 32 km.
/// A channel bed above the model's lowest invert (O1 at 8 m), so the reference plane, at that
/// invert, lies under it.
constexpr double kRaisedBed = 20.0;
/// Beside the model (J1 at 499990, 6100020): the channel runs x 499900..500100, y 6099990..94.
const QPointF kOrigin(499900.0, 6099990.0);

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
        .filePath(QStringLiteral("globe3d_mesh/") + name);
}

QString outputDir()
{
    QDir().mkpath(QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT));
    return QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT);
}

/*! \brief Straight RGBA8 as the snapshot packs a marker's fill. */
quint32 packed(const QColor &color)
{
    const QColor rgb = color.toRgb();
    return quint32(rgb.red()) | (quint32(rgb.green()) << 8) | (quint32(rgb.blue()) << 16) |
           (quint32(rgb.alpha()) << 24);
}

/*! \brief One marker, back in the canvas CRS: its position and displayed height. */
struct Placed {
    double x = 0.0;
    double y = 0.0;
    double height = 0.0;
};

/*! \brief A shown project window on mesh2d.inp with the 3D Scene, the channel and its trace. */
struct Harness {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    MapCanvas *canvas = nullptr;
    GlobeView *globe = nullptr;
    SWMM2DResultsLayer *results = nullptr;
    ParticleTraceLayer *trace = nullptr;
    QString resultsPath;
    QString tracePath;

    bool open()
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window = new SWMMVisProjectWindow(ws, fixture(QStringLiteral("mesh2d.inp")), nullptr);
        QList<QString> warnings, errors;
        if (!window->loadModel(warnings, errors))
            return false;
        window->resize(900, 700);
        window->show();
        if (!QTest::qWaitForWindowExposed(window))
            return false;
        canvas = window->canvas();
        window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        globe = window->globeView();
        QTest::qWait(50);
        return canvas && window->modelLayer() && globe && globe->frame() &&
               globe->frame()->isGlobe();
    }

    /*! \brief Writes the channel and adds it as the app adds a results file (SI, the model's CRS). */
    bool addChannel(double bed = 0.0)
    {
        QDir(outputDir()).remove(QStringLiteral("channel_results.h5"));
        resultsPath = particletrace_fixture::writeResults(outputDir(), "channel_results.h5", kNx,
                                                          kNy, QPointF(0.5, 0.0), kFrames, kStep,
                                                          true, kOrigin, bed)
                          .path;
        auto source = std::make_unique<HDF5Mesh2DSource>();
        if (!source->open(resultsPath))
            return false;
        results = new SWMM2DResultsLayer(QStringLiteral("2D Results"), nullptr);
        results->setFallbackCoordinateScale(1.0);
        results->setSource(std::move(source));
        if (window->modelLayer() && window->modelLayer()->srs())
            results->setSRS(new SpatialReferenceSystem(*window->modelLayer()->srs(), results),
                            true);
        canvas->addLayer(results, false);
        return QTest::qWaitFor([&] { return results->cellCount() == kNx * kNy; }, 10000);
    }

    bool waitForMesh()
    {
        return QTest::qWaitFor([&] { return globe->mesh() && globe->meshColors(); }, 10000);
    }

    /*! \brief Steps the results to \p time and waits for that step's colors. */
    bool showTime(int time)
    {
        results->setCurrentTimeIndex(time);
        return QTest::qWaitFor(
            [&] {
                const auto colors = globe->meshColors();
                return colors && colors->time == time;
            },
            5000);
    }

    /*! \brief A pulse of kParticles at the results' start, no dispersion, from \p sources;
     *  none: into kReleaseCell. */
    bool runTrace(std::vector<ReleaseSource> sources = {})
    {
        ParticleTraceRequest request;
        request.resultsPath = resultsPath;
        request.outputPath =
            QDir(outputDir()).filePath(QStringLiteral("channel_results.ptrace-1.h5"));
        QFile::remove(request.outputPath);
        request.schedule.particleCount = kParticles;
        ReleaseSource source;
        source.kind = ReleaseSource::Kind::Cell;
        source.cell = kReleaseCell;
        source.sourceId = 1;
        request.sources = sources.empty() ? std::vector<ReleaseSource>{source} : sources;
        std::atomic_bool cancel{false};
        const ParticleTraceReply reply = openswmmvis::particles::runParticleTrace(request, cancel);
        if (!reply.error.isEmpty()) {
            qWarning() << reply.error;
            return false;
        }
        tracePath = reply.outputPath;
        return true;
    }

    /*! \brief Adds the trace as the controller adds one: the results' CRS, following them. */
    bool addTrace()
    {
        trace = new ParticleTraceLayer(tracePath);
        if (!trace->isOpen()) {
            qWarning() << trace->error();
            return false;
        }
        if (results->srs())
            trace->setSRS(new SpatialReferenceSystem(*results->srs(), trace), true);
        trace->followResults(results);
        canvas->addLayer(trace, false);
        return QTest::qWaitFor(
            [&] {
                const auto p = globe->particles();
                return p && p->count > 0;
            },
            10000);
    }

    /*! \brief Until the view publishes a snapshot other than \p revision. */
    bool waitForParticlesAfter(quint64 revision)
    {
        return QTest::qWaitFor(
            [&] {
                const auto p = globe->particles();
                return p && p->revision != revision;
            },
            5000);
    }

    /*! \brief A height as the display shows it: exaggerated about the base height (R6). */
    double shown(double height) const
    {
        const TerrainDisplayModel *display = window->terrainDisplay();
        return display->baseHeight() + (height - display->baseHeight()) * display->exaggeration();
    }

    double exaggeration() const { return window->terrainDisplay()->exaggeration(); }

    /*! \brief Every marker of the view's snapshot back in the canvas CRS, in snapshot order. */
    std::vector<Placed> placed() const
    {
        std::vector<Placed> out;
        const auto p = globe->particles();
        if (!p)
            return out;
        for (const ParticleChunk &chunk : p->chunks)
            for (const NetworkMarker &marker : chunk.markers) {
                const Vec3d world(chunk.anchor.x + marker.position[0],
                                  chunk.anchor.y + marker.position[1],
                                  chunk.anchor.z + marker.position[2]);
                Placed at;
                if (globe->frame()->worldToCanvas(world, at.x, at.y, at.height))
                    out.push_back(at);
            }
        return out;
    }

    /*! \brief A world position back in the canvas CRS. */
    Placed back(const Vec3d &world) const
    {
        Placed at;
        if (!globe->frame()->worldToCanvas(world, at.x, at.y, at.height))
            at.height = std::numeric_limits<double>::quiet_NaN();
        return at;
    }

    /*! \brief The release geometry of the view's snapshot back in the canvas CRS: the rings'
     *  centers, then both ends of every line piece. */
    std::vector<Placed> placedRelease() const
    {
        std::vector<Placed> out;
        const auto p = globe->particles();
        if (!p)
            return out;
        const auto at = [](const Vec3d &anchor, const float *offset) {
            return Vec3d(anchor.x + offset[0], anchor.y + offset[1], anchor.z + offset[2]);
        };
        for (const ParticleChunk &chunk : p->chunks)
            for (const NetworkMarker &ring : chunk.releasePoints)
                out.push_back(back(at(chunk.anchor, ring.position)));
        for (const ParticleChunk &chunk : p->chunks)
            for (const MeshStreakPiece &piece : chunk.releaseLines) {
                out.push_back(back(at(chunk.anchor, piece.a)));
                out.push_back(back(at(chunk.anchor, piece.b)));
            }
        return out;
    }

    ~Harness()
    {
        delete window;
        delete ws;
    }
};

struct Device {
    std::unique_ptr<QOffscreenSurface> surface;
    std::unique_ptr<QRhi> rhi; // Last, so it goes first.
};

/*! \brief Metal on macOS, else GL (test_scene_mesh's device). */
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
    return device;
}

/*! \brief One color target with depth; a frame of the renderer read back (test_scene_mesh's). */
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

    QImage draw(GlobeRenderer &renderer, const GlobeRenderer::FrameInput &input)
    {
        QImage image;
        for (int frame = 0; frame < 20; ++frame) {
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

QPoint pixelOf(const SceneCameraModel &camera, const Vec3d &world)
{
    const std::optional<QPointF> at = camera.pixelAt(world);
    return at ? QPoint(int(std::floor(at->x())), int(std::floor(at->y()))) : QPoint(-1, -1);
}

int colorDistance(const QColor &a, const QColor &b)
{
    return std::max({std::abs(a.red() - b.red()), std::abs(a.green() - b.green()),
                     std::abs(a.blue() - b.blue())});
}

} // namespace

class TestGlobeParticleView : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void theParticlesStandOnTheWaterOrTheBed();
    void aStepMovesThemAndHidingRemovesThem();
    void the3DOptionsAreStyleProperties();
    void clicksOnThe3DViewLandAsReleasePoints();
    void onADrapedMeshTheyRideTheWaterAtItsTrueLevel();
    void theReleaseGeometryLiesWhereTheParticlesDo();
    void eachFeatureTakesItsLook();
    void thePassDrawsTheReleaseGeometry();
    void theConcentrationFillsTheCellsOnTheWater();
    void thePassDrawsTheConcentration();
};

void TestGlobeParticleView::initTestCase()
{
    QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMGlobeParticleViewTests"));
    QCoreApplication::setApplicationName(QStringLiteral("GlobeParticleView"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/settings"));
    QSettings().clear();
}

void TestGlobeParticleView::theParticlesStandOnTheWaterOrTheBed()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(!h.globe->particles());
    QVERIFY(h.addChannel());
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the channel");
    QVERIFY(h.showTime(1));
    QVERIFY(h.results->waterSurfaceSublayer()->isVisible());
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->water() && h.globe->waterLevels(); }, 10000),
             "the view drew no water for the channel");
    QVERIFY(h.runTrace());
    QVERIFY2(h.addTrace(), "the view drew no particles for the trace layer");

    // One marker per particle of the trace's frame at the results' step, in the style's look.
    auto snapshot = h.globe->particles();
    QCOMPARE(h.trace->currentFrame(), 1);
    QCOMPARE(snapshot->count, h.trace->frame().size());
    QCOMPARE(snapshot->count, kParticles);
    QCOMPARE(snapshot->unplaced, 0);
    QVERIFY(h.globe->sceneItem()->particles() == snapshot);
    const ParticleStyle *style = h.trace->particleStyle();
    for (const ParticleChunk &chunk : snapshot->chunks)
        for (const NetworkMarker &marker : chunk.markers) {
            QCOMPARE(marker.fill, packed(style->color()));
            QCOMPARE(double(marker.size), style->sizePx());
            QCOMPARE(marker.shape, 0.0f); // a circle
        }

    // The Water surface (the default): the channel's depth over the bed's displayed height, as
    // the water pass raises the draped mesh; the particles lie inside the channel.
    QCOMPARE(style->surface3D(), ParticleStyle::Surface3D::WaterSurface);
    const std::vector<Placed> onWater = h.placed();
    QCOMPARE(int(onWater.size()), kParticles);
    const double bed = h.shown(0.0);
    for (const Placed &at : onWater) {
        QVERIFY2(std::abs(at.height - (bed + kDepth * h.exaggeration())) < kHeightTolerance,
                 qPrintable(QStringLiteral("height %1, water at %2")
                                .arg(at.height)
                                .arg(bed + kDepth * h.exaggeration())));
        QVERIFY(at.x > kOrigin.x() && at.x < kOrigin.x() + kNx);
        QVERIFY(at.y > kOrigin.y() && at.y < kOrigin.y() + kNy);
    }

    // The Terrain surface: on the bed, the water's depth lower.
    quint64 revision = snapshot->revision;
    h.trace->particleStyle()->setSurface3D(ParticleStyle::Surface3D::Terrain);
    QVERIFY2(h.waitForParticlesAfter(revision), "the surface option rebuilt no particles");
    const std::vector<Placed> onBed = h.placed();
    QCOMPARE(onBed.size(), onWater.size());
    for (std::size_t i = 0; i < onBed.size(); ++i) {
        // The same particles in the same order; float offsets over 32 km anchors hold millimeters.
        QVERIFY(std::abs(onBed[i].x - onWater[i].x) < 0.01);
        QVERIFY(std::abs(onBed[i].y - onWater[i].y) < 0.01);
        QVERIFY2(std::abs(onBed[i].height - bed) < kHeightTolerance,
                 qPrintable(QStringLiteral("height %1, bed at %2").arg(onBed[i].height).arg(bed)));
    }

    // The height offset lifts them, in display meters.
    revision = h.globe->particles()->revision;
    h.trace->particleStyle()->setHeightOffset3D(2.5);
    QVERIFY2(h.waitForParticlesAfter(revision), "the offset rebuilt no particles");
    const std::vector<Placed> lifted = h.placed();
    QCOMPARE(lifted.size(), onBed.size());
    for (std::size_t i = 0; i < lifted.size(); ++i)
        QVERIFY2(std::abs(lifted[i].height - (bed + 2.5 * h.exaggeration())) < kHeightTolerance,
                 qPrintable(QStringLiteral("height %1 with a 2.5 m offset over the bed at %2")
                                .arg(lifted[i].height)
                                .arg(bed)));

    // Stranded particles hidden: the active ones stay (the channel never dries: all of them).
    revision = h.globe->particles()->revision;
    h.trace->particleStyle()->setShowStranded(false);
    QVERIFY(h.waitForParticlesAfter(revision));
    int active = 0;
    for (quint8 state : h.trace->frame().state)
        if (state == quint8(ParticleState::Active))
            ++active;
    QCOMPARE(h.globe->particles()->count, active);
    QCOMPARE(active, kParticles);
}

void TestGlobeParticleView::aStepMovesThemAndHidingRemovesThem()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addChannel());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(1));
    QVERIFY(h.runTrace());
    QVERIFY(h.addTrace());
    const auto meanX = [](const std::vector<Placed> &placed) {
        double sum = 0.0;
        for (const Placed &at : placed)
            sum += at.x;
        return placed.empty() ? 0.0 : sum / double(placed.size());
    };
    const double before = meanX(h.placed());

    // A step: the trace follows the results (two frames on: 120 s east at 0.5 m/s).
    quint64 revision = h.globe->particles()->revision;
    QVERIFY(h.showTime(3));
    QTRY_COMPARE(h.trace->currentFrame(), 3);
    QVERIFY2(h.waitForParticlesAfter(revision), "the step rebuilt no particles");
    const double after = meanX(h.placed());
    QVERIFY2(after - before > 30.0,
             qPrintable(QStringLiteral("mean x moved %1 m over two 60 s frames at 0.5 m/s")
                            .arg(after - before)));

    // Hiding the layer removes them; showing it brings them back.
    h.trace->setVisible(false);
    QTRY_VERIFY2(!h.globe->particles(), "the hidden trace layer still draws particles");
    QVERIFY(!h.globe->sceneItem()->particles());
    h.trace->setVisible(true);
    QTRY_VERIFY(h.globe->particles() && h.globe->particles()->count == kParticles);

    // Its row hidden: none drawn.
    revision = h.globe->particles()->revision;
    h.trace->particleSublayer()->setVisible(false);
    QVERIFY(h.waitForParticlesAfter(revision));
    QCOMPARE(h.globe->particles()->count, 0);
    h.trace->particleSublayer()->setVisible(true);
    QTRY_VERIFY(h.globe->particles() && h.globe->particles()->count == kParticles);

    // Removing the layer removes them.
    const int index = h.canvas->layers().indexOf(h.trace);
    QVERIFY(index >= 0);
    OpenSWMMVisLayer *taken = h.canvas->takeLayer(index, false);
    QCOMPARE(taken, h.trace);
    QTRY_VERIFY2(!h.globe->particles(), "the removed trace layer still draws particles");
    delete taken;
    h.trace = nullptr;
}

void TestGlobeParticleView::the3DOptionsAreStyleProperties()
{
    // The layer style dialog edits the style's properties by group: the 3D ones are there.
    const QMetaObject &meta = ParticleStyle::staticMetaObject;
    const int surface = meta.indexOfProperty("surface3D");
    const int offset = meta.indexOfProperty("heightOffset3D");
    QVERIFY(surface >= 0);
    QVERIFY(offset >= 0);
    QVERIFY(meta.property(surface).isEnumType());
    QCOMPARE(meta.property(offset).typeName(), "double");
    QCOMPARE(QString::fromLatin1(meta.classInfo(meta.indexOfClassInfo("group:surface3D")).value()),
             QStringLiteral("3D"));
    QCOMPARE(
        QString::fromLatin1(meta.classInfo(meta.indexOfClassInfo("group:heightOffset3D")).value()),
        QStringLiteral("3D"));

    // They round-trip through the style's JSON (the project file).
    ParticleStyle saved;
    QCOMPARE(saved.surface3D(), ParticleStyle::Surface3D::WaterSurface);
    QCOMPARE(saved.heightOffset3D(), 0.0);
    saved.setSurface3D(ParticleStyle::Surface3D::Terrain);
    saved.setHeightOffset3D(1.5);
    ParticleStyle restored;
    restored.fromJson(saved.toJson());
    QCOMPARE(restored.surface3D(), ParticleStyle::Surface3D::Terrain);
    QCOMPARE(restored.heightOffset3D(), 1.5);
    restored.setHeightOffset3D(1000.0); // clamped
    QCOMPARE(restored.heightOffset3D(), 100.0);
}

void TestGlobeParticleView::clicksOnThe3DViewLandAsReleasePoints()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addChannel());
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the channel");
    QVERIFY(h.canvas->zoomToExtent(h.results->extent())); // the view follows the canvas
    openswmmvis::particles::ParticleTracePanel panel(h.window);
    panel.setResults(h.results);
    OpenSWMMVisMapTool *select = h.window->selectTool();
    h.canvas->setActiveTool(select);
    auto *addPoints = panel.findChild<QPushButton *>(QStringLiteral("addPoints"));
    QVERIFY(addPoints && addPoints->isEnabled());
    addPoints->click();
    QCOMPARE(h.canvas->activeTool(), panel.tool());

    // Two places on the channel, as the view shows them; each click lands at once.
    const QPointF targets[] = {kOrigin + QPointF(50.0, 2.0), kOrigin + QPointF(150.0, 2.0)};
    for (int k = 0; k < 2; ++k) {
        int px = 0, py = 0;
        h.globe->toPixelCoords(targets[k].x(), targets[k].y(), px, py);
        QVERIFY2(h.globe->rect().contains(px, py), "the channel is off the view");
        QTest::mouseClick(h.globe, Qt::LeftButton, Qt::NoModifier, QPoint(px, py));
        const auto sources = panel.request().sources;
        QCOMPARE(int(sources.size()), k + 1);
        double x = 0, y = 0;
        h.globe->toMapCoords(px, py, x, y);
        QCOMPARE(sources[size_t(k)].points[0], QPointF(x, y)); // the view's own pick
        // Within the pixel the target rounded to.
        QVERIFY2(QLineF(sources[size_t(k)].points[0], targets[k]).length() < 5.0,
                 qPrintable(QStringLiteral("%1, %2").arg(x, 0, 'f', 2).arg(y, 0, 'f', 2)));
    }
    QTest::keyClick(h.globe, Qt::Key_Return);
    QCOMPARE(h.canvas->activeTool(), select);
    QVERIFY(!addPoints->isChecked());
    QCOMPARE(int(panel.request().sources.size()), 2);
}

void TestGlobeParticleView::onADrapedMeshTheyRideTheWaterAtItsTrueLevel()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addChannel(kRaisedBed));
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the channel");
    QVERIFY(h.showTime(1));
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->water() && h.globe->waterLevels(); }, 10000),
             "the view drew no water for the channel");
    QVERIFY(h.runTrace());
    QVERIFY2(h.addTrace(), "the view drew no particles for the trace layer");

    // The mesh painted on the reference plane, which stands at the model's lowest invert.
    TerrainDisplayModel *display = h.window->terrainDisplay();
    display->setHeightSource(HeightSource::ReferencePlane);
    display->setMeshPlacement(MeshPlacement::Draped);
    QTRY_VERIFY(h.globe->heightField().meshOnGround());
    const double plane = display->baseHeight();
    QVERIFY2(plane < kRaisedBed - 1.0, qPrintable(QString::number(plane)));
    const auto allAt = [&](const std::function<double(const Placed &)> &expected) {
        const std::vector<Placed> at = h.placed();
        if (int(at.size()) != kParticles)
            return false;
        for (const Placed &p : at)
            if (std::abs(p.height - expected(p)) > kHeightTolerance)
                return false;
        return true;
    };
    const auto describe = [&] {
        const std::vector<Placed> at = h.placed();
        return at.empty() ? QStringLiteral("none placed")
                          : QStringLiteral("%1 placed, first at %2 m")
                                .arg(at.size())
                                .arg(at.front().height, 0, 'f', 3);
    };

    // On the water: its true level, as displayed, not the plane plus the depth. Read from a
    // snapshot built on the drape (one built before it has them there under either rule).
    const double water = h.shown(kRaisedBed + kDepth);
    QVERIFY(std::abs(water - (plane + kDepth * h.exaggeration())) > 1.0);
    quint64 revision = h.globe->particles()->revision;
    QVERIFY(h.showTime(2));
    QVERIFY(h.waitForParticlesAfter(revision));
    QVERIFY2(allAt([&](const Placed &) { return water; }),
             qPrintable(QStringLiteral("expected %1 m; ").arg(water) + describe()));

    // With the Terrain surface: on the mesh as drawn, here the plane under the drape.
    revision = h.globe->particles()->revision;
    h.trace->particleStyle()->setSurface3D(ParticleStyle::Surface3D::Terrain);
    QVERIFY(h.waitForParticlesAfter(revision));
    const auto drawn = [&](const Placed &p) {
        return meshDisplayedHeight(QPointF(p.x, -p.y), kRaisedBed, *h.globe->frame(),
                                   &h.globe->heightField());
    };
    QVERIFY2(allAt(drawn), qPrintable(describe()));
    QVERIFY(std::abs(drawn(h.placed().front()) - plane) < kHeightTolerance);
}

void TestGlobeParticleView::theReleaseGeometryLiesWhereTheParticlesDo()
{
    // Owner 2026-12-09: the release geometry in the 3D view too. A point, a 20 m segment and the
    // release cell, on the channel's water (1 m over the bed) as the particles are.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addChannel());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(1));
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->water() && h.globe->waterLevels(); }, 10000),
             "the view drew no water for the channel");
    ReleaseSource cell, point, segment;
    cell.kind = ReleaseSource::Kind::Cell;
    cell.cell = kReleaseCell; // x 20..21, y 1..2 from the origin
    cell.sourceId = 1;
    point.points[0] = kOrigin + QPointF(50.5, 2.0);
    point.sourceId = 2;
    segment.kind = ReleaseSource::Kind::Segment;
    segment.points[0] = kOrigin + QPointF(60.0, 1.0);
    segment.points[1] = kOrigin + QPointF(80.0, 3.0);
    segment.sourceId = 3;
    QVERIFY(h.runTrace({cell, point, segment}));
    QVERIFY(h.addTrace());

    // The ring and the pieces: the segment in about a cell's length each (21), the cell's
    // outline in its four sides.
    auto snapshot = h.globe->particles();
    QCOMPARE(snapshot->releasePoints, 1);
    QVERIFY2(snapshot->releasePieces >= 25 && snapshot->releasePieces <= 30,
             qPrintable(QString::number(snapshot->releasePieces)));
    const QColor ink(0x1b, 0x1f, 0x2a, 230);
    const QColor casing(255, 255, 255, 191);
    int casings = 0;
    for (const ParticleChunk &chunk : snapshot->chunks) {
        QCOMPARE(chunk.releaseCasing.size(), chunk.releaseLines.size());
        casings += int(chunk.releaseCasing.size());
        for (const MeshStreakPiece &piece : chunk.releaseLines) {
            QCOMPARE(piece.colorA, packed(ink));
            QCOMPARE(piece.widthA, 2.0f);
        }
        for (const MeshStreakPiece &piece : chunk.releaseCasing) {
            QCOMPARE(piece.colorA, packed(casing));
            QCOMPARE(piece.widthA, 4.5f);
        }
        for (const NetworkMarker &ring : chunk.releasePoints) {
            QCOMPARE(ring.fill, packed(casing));
            QCOMPARE(ring.outline, packed(ink));
        }
    }
    QCOMPARE(casings, snapshot->releasePieces);

    // On the water, inside the channel; the ring at its point.
    const double water = h.shown(0.0) + kDepth * h.exaggeration();
    const std::vector<Placed> onWater = h.placedRelease();
    QCOMPARE(int(onWater.size()), 1 + 2 * snapshot->releasePieces);
    QVERIFY(std::abs(onWater[0].x - (kOrigin.x() + 50.5)) < 0.01);
    QVERIFY(std::abs(onWater[0].y - (kOrigin.y() + 2.0)) < 0.01);
    for (const Placed &at : onWater) {
        QVERIFY2(std::abs(at.height - water) < kHeightTolerance,
                 qPrintable(QStringLiteral("height %1, water at %2").arg(at.height).arg(water)));
        QVERIFY(at.x > kOrigin.x() - 0.01 && at.x < kOrigin.x() + kNx + 0.01);
        QVERIFY(at.y > kOrigin.y() - 0.01 && at.y < kOrigin.y() + kNy + 0.01);
    }

    // The Terrain surface takes it to the bed with the particles.
    quint64 revision = snapshot->revision;
    h.trace->particleStyle()->setSurface3D(ParticleStyle::Surface3D::Terrain);
    QVERIFY(h.waitForParticlesAfter(revision));
    for (const Placed &at : h.placedRelease())
        QVERIFY2(
            std::abs(at.height - h.shown(0.0)) < kHeightTolerance,
            qPrintable(QStringLiteral("height %1, bed at %2").arg(at.height).arg(h.shown(0.0))));

    // Its row shows and hides it apart from the particles.
    revision = h.globe->particles()->revision;
    h.trace->particleSublayer()->setVisible(false);
    QVERIFY(h.waitForParticlesAfter(revision));
    QCOMPARE(h.globe->particles()->count, 0);
    QCOMPARE(h.globe->particles()->releasePieces, snapshot->releasePieces);
    QCOMPARE(h.globe->particles()->releasePoints, 1);
    revision = h.globe->particles()->revision;
    h.trace->releaseSublayer()->setVisible(false);
    QVERIFY(h.waitForParticlesAfter(revision));
    QCOMPARE(h.globe->particles()->releasePieces, 0);
    QCOMPARE(h.globe->particles()->releasePoints, 0);
    revision = h.globe->particles()->revision;
    h.trace->particleSublayer()->setVisible(true);
    QVERIFY(h.waitForParticlesAfter(revision));
    QCOMPARE(h.globe->particles()->count, kParticles);
    QCOMPARE(h.globe->particles()->releasePieces, 0);

    // Its row removed, it is gone from the view; the particles stay.
    revision = h.globe->particles()->revision;
    h.trace->releaseSublayer()->setVisible(true);
    QVERIFY(h.waitForParticlesAfter(revision));
    QCOMPARE(h.globe->particles()->releasePieces, snapshot->releasePieces);
    revision = h.globe->particles()->revision;
    h.trace->setReleaseRemoved(true);
    QVERIFY(h.waitForParticlesAfter(revision));
    QCOMPARE(h.globe->particles()->releasePieces, 0);
    QCOMPARE(h.globe->particles()->releasePoints, 0);
    QCOMPARE(h.globe->particles()->count, kParticles);
}

void TestGlobeParticleView::eachFeatureTakesItsLook()
{
    // Owner 2026-12-09: color and size by attribute on every row, in the 3D view as on the map.
    // Each marker's fill and size are its particle's look; each release source's lines and
    // point take its own color, width and point size.
    using OpenSWMM::Render::MarkerShape;
    using OpenSWMM::Render::RangeMode;
    using OpenSWMM::Render::SizeChannel;
    using openswmmvis::particles::ReleaseStyle;
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addChannel());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(1));
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->water() && h.globe->waterLevels(); }, 10000),
             "the view drew no water for the channel");
    ReleaseSource point, segment;
    point.points[0] = kOrigin + QPointF(50.5, 2.0);
    segment.kind = ReleaseSource::Kind::Segment;
    segment.points[0] = kOrigin + QPointF(60.0, 1.0);
    segment.points[1] = kOrigin + QPointF(80.0, 3.0);
    segment.sourceId = 1;
    QVERIFY(h.runTrace({point, segment}));
    QVERIFY(h.addTrace());

    ParticleStyle *style = h.trace->particleStyle();
    style->setColorByAttributeKey("source");
    style->setCategoryColor(0, Qt::red);
    style->setCategoryColor(1, Qt::blue);
    style->setShape(MarkerShape::Square);
    style->setOutlineColor(Qt::black);
    style->setOutlineWidthPx(1);
    SizeChannel channel = style->sizeChannel();
    channel.enabled = true;
    channel.attribute = "age";
    channel.rangeMode = RangeMode::FixedUser;
    channel.userMin = 0;
    channel.userMax = 0.05; // hours; the particles are a minute old
    style->setSizeChannel(channel);
    // The markers as the looks say: (fill, size) pairs, in any order.
    const auto expected = [&] {
        const auto looks = h.trace->particleLooks();
        std::vector<std::pair<quint32, float>> out;
        for (int i = 0; i < looks.colors.size(); ++i)
            if (looks.colors[i].isValid())
                out.emplace_back(packed(looks.colors[i]), float(looks.sizes[i]));
        std::sort(out.begin(), out.end());
        return out;
    };
    const auto drawn = [&] {
        std::vector<std::pair<quint32, float>> out;
        for (const ParticleChunk &chunk : h.globe->particles()->chunks)
            for (const NetworkMarker &marker : chunk.markers)
                out.emplace_back(marker.fill, marker.size);
        std::sort(out.begin(), out.end());
        return out;
    };
    QVERIFY2(QTest::qWaitFor([&] { return drawn() == expected(); }, 5000),
             "the markers do not take the particles' looks");
    QCOMPARE(int(expected().size()), kParticles);
    for (const auto &[fill, size] : expected()) {
        QVERIFY(fill == packed(Qt::red) || fill == packed(Qt::blue));
        QVERIFY(std::abs(size - style->sizePx()) > 0.1); // sized by age, not the marker size
    }
    for (const ParticleChunk &chunk : h.globe->particles()->chunks)
        for (const NetworkMarker &marker : chunk.markers) {
            QCOMPARE(marker.shape, float(int(MarkerShape::Square)));
            QCOMPARE(marker.outline, packed(Qt::black));
            QCOMPARE(marker.outlineWidth, 1.0f);
        }
    // A hidden source draws no markers.
    style->setCategoryHidden(1, true);
    QVERIFY2(QTest::qWaitFor([&] { return drawn() == expected(); }, 5000),
             "a hidden source still draws");
    QVERIFY(int(drawn().size()) < kParticles);

    // The release geometry: the point red, the segment blue, without a halo, then with one.
    ReleaseStyle *release = h.trace->releaseStyle();
    release->setColorByAttributeKey("source");
    release->setCategoryColor(0, Qt::red);
    release->setCategoryColor(1, Qt::blue);
    release->setHalo(false);
    release->setLineWidthPx(3);
    release->setPointSizePx(15);
    release->setPointShape(MarkerShape::Diamond);
    release->setPointFill(Qt::yellow);
    const auto releaseDrawn = [&](quint32 line, float width, float casingWidth) {
        const auto snapshot = h.globe->particles();
        int rings = 0, pieces = 0, casings = 0;
        for (const ParticleChunk &chunk : snapshot->chunks) {
            for (const NetworkMarker &ring : chunk.releasePoints)
                rings += ring.outline == packed(Qt::red) && ring.fill == packed(Qt::yellow) &&
                         ring.size == 15.0f && ring.shape == float(int(MarkerShape::Diamond));
            for (const MeshStreakPiece &piece : chunk.releaseLines)
                pieces += piece.colorA == line && piece.widthA == width;
            for (const MeshStreakPiece &piece : chunk.releaseCasing)
                casings += piece.widthA == casingWidth;
            if (int(chunk.releaseCasing.size()) !=
                (casingWidth > 0 ? int(chunk.releaseLines.size()) : 0))
                return false;
        }
        return rings == 1 && snapshot->releasePoints == 1 && pieces > 0 &&
               pieces == snapshot->releasePieces && casings == (casingWidth > 0 ? pieces : 0);
    };
    QVERIFY2(QTest::qWaitFor([&] { return releaseDrawn(packed(Qt::blue), 3.0f, 0.0f); }, 5000),
             "the release geometry does not take its sources' looks");
    release->setHalo(true);
    QVERIFY2(QTest::qWaitFor([&] { return releaseDrawn(packed(Qt::blue), 3.0f, 5.5f); }, 5000),
             "the halo does not come back under the lines");
    // The segment's width by the particles it released.
    SizeChannel width = release->widthChannel();
    width.enabled = true;
    width.attribute = "particlesReleased";
    width.rangeMode = RangeMode::FixedUser;
    width.userMin = 0;
    width.userMax = 4 * kParticles; // 1 to 2.25 px, never the 3 px line width
    release->setWidthChannel(width);
    int segmentIndex = -1;
    for (int i = 0; i < h.trace->releaseShapes().size(); ++i)
        if (h.trace->releaseShapes()[i].sourceId == 1)
            segmentIndex = i;
    QVERIFY(segmentIndex >= 0);
    const float segmentWidth = float(
        width.pixels(h.trace->releaseValue("particlesReleased", segmentIndex), 0, 4 * kParticles));
    QVERIFY(std::abs(segmentWidth - 3.0f) > 0.1f);
    QVERIFY2(QTest::qWaitFor(
                 [&] { return releaseDrawn(packed(Qt::blue), segmentWidth, segmentWidth + 2.5f); },
                 5000),
             "the segment's width does not follow the particles it released");
}

void TestGlobeParticleView::thePassDrawsTheReleaseGeometry()
{
    // ParticlePass in plan view, about 7 px per meter: a 20 m release line, dark on a light
    // casing, and a release ring 6 m north of its middle; the ground shows beside them.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(SceneCameraModel::Mode::Plan);
    const auto world = [&](double x, double y) {
        Vec3d w;
        frame.canvasToWorld(kOrigin.x() + x, kOrigin.y() + y, 0.0, w);
        return w;
    };
    const Vec3d center = world(15.0, 2.0);
    camera.lookAt(center, 45.0, 0.0, 0.0);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto owned = std::make_unique<ParticlePass>();
    ParticlePass *pass = owned.get();
    renderer.addPass(std::move(owned));
    const GlobeRenderer::FrameInput input = inputFor(camera);
    const QImage ground = offscreen.draw(renderer, input);
    QVERIFY(!ground.isNull());

    // As buildParticlesSnapshot packs them.
    const QColor ink(0x1b, 0x1f, 0x2a, 230);
    const QColor casing(255, 255, 255, 191);
    const auto offset = [&](const Vec3d &w, float *out) {
        out[0] = float(w.x - center.x);
        out[1] = float(w.y - center.y);
        out[2] = float(w.z - center.z);
    };
    ParticleChunk chunk;
    chunk.anchor = center;
    MeshStreakPiece piece;
    offset(world(5.0, 2.0), piece.a);
    offset(world(25.0, 2.0), piece.b);
    piece.colorA = piece.colorB = packed(casing);
    piece.widthA = piece.widthB = 4.5f;
    chunk.releaseCasing.push_back(piece);
    piece.colorA = piece.colorB = packed(ink);
    piece.widthA = piece.widthB = 2.0f;
    chunk.releaseLines.push_back(piece);
    NetworkMarker ring;
    offset(world(15.0, 8.0), ring.position);
    ring.fill = packed(casing);
    ring.outline = packed(ink);
    ring.size = 11.0f;
    ring.outlineWidth = 2.5f;
    ring.shape = 0.0f;
    chunk.releasePoints.push_back(ring);
    auto snapshot = std::make_shared<ParticlesSnapshot>();
    snapshot->chunks.push_back(chunk);
    snapshot->releasePieces = 1;
    snapshot->releasePoints = 1;
    snapshot->revision = 1;
    pass->setParticles(snapshot);
    const QImage image = offscreen.draw(renderer, input);
    QVERIFY(!image.isNull());
    ground.save(QDir(outputDir()).filePath(QStringLiteral("release-none.png")));
    image.save(QDir(outputDir()).filePath(QStringLiteral("release.png")));
    QCOMPARE(pass->stats().releasePieces, 1);
    QCOMPARE(pass->stats().releasePoints, 1);
    QCOMPARE(pass->stats().markers, 0);

    const auto seen = [&](const QPoint &at) { return image.pixelColor(at); };
    const auto lighter = [&](const QPoint &at) {
        return seen(at).lightness() - ground.pixelColor(at).lightness();
    };
    // The line's axis is ink; 2 px off it only the casing reaches, lighter than the ground.
    const QPoint axis = pixelOf(camera, world(15.0, 2.0));
    QVERIFY2(colorDistance(seen(axis), ink) <= 40,
             qPrintable(QStringLiteral("the line shows %1").arg(seen(axis).name())));
    QVERIFY2(lighter(axis + QPoint(0, 2)) > 40 || lighter(axis - QPoint(0, 2)) > 40,
             qPrintable(QStringLiteral("beside the line %1 and %2 over the ground %3")
                            .arg(seen(axis + QPoint(0, 2)).name(), seen(axis - QPoint(0, 2)).name(),
                                 ground.pixelColor(axis).name())));
    // The ring: light inside, ink on its outline 3 to 6 px from its center (11 px across).
    const QPoint ringCenter = pixelOf(camera, world(15.0, 8.0));
    QVERIFY2(lighter(ringCenter) > 40,
             qPrintable(QStringLiteral("the ring's center %1 over the ground %2")
                            .arg(seen(ringCenter).name(), ground.pixelColor(ringCenter).name())));
    int outline = 255;
    for (int d = 3; d <= 6; ++d)
        outline = std::min(outline, colorDistance(seen(ringCenter + QPoint(d, 0)), ink));
    QVERIFY2(outline <= 40,
             qPrintable(QStringLiteral("the ring's outline is %1 off the ink").arg(outline)));
    // Nothing elsewhere.
    for (const QPoint &at : {pixelOf(camera, world(15.0, -8.0)), pixelOf(camera, world(30.0, 2.0))})
        QVERIFY2(colorDistance(seen(at), ground.pixelColor(at)) <= 2,
                 qPrintable(QStringLiteral("(%1, %2) shows %3, the ground %4")
                                .arg(at.x())
                                .arg(at.y())
                                .arg(seen(at).name(), ground.pixelColor(at).name())));

    pass->setParticles(nullptr);
    const QImage cleared = offscreen.draw(renderer, input);
    QCOMPARE(pass->stats().releasePieces, 0);
    QVERIFY(colorDistance(cleared.pixelColor(axis), ground.pixelColor(axis)) <= 2);
    renderer.release();
}

void TestGlobeParticleView::theConcentrationFillsTheCellsOnTheWater()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addChannel());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(1));
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->water() && h.globe->waterLevels(); }, 10000),
             "the view drew no water for the channel");
    QVERIFY(h.runTrace());
    QVERIFY(h.addTrace());
    QCOMPARE(h.trace->currentFrame(), 1);

    // Each cell holding mass fills its display triangles in its class's color.
    const auto expectedCells = [&] {
        std::vector<quint32> colors;
        const QVector<QColor> looks = h.trace->concentrationLooks();
        const std::vector<int> &first = h.results->cellTriRange();
        for (int c = 0; c < looks.size(); ++c)
            if (looks[c].isValid())
                for (int t = first[std::size_t(c)]; t < first[std::size_t(c) + 1]; ++t)
                    colors.insert(colors.end(), 3, packed(looks[c]));
        std::sort(colors.begin(), colors.end());
        return colors;
    };
    const auto drawnCells = [&] {
        std::vector<quint32> colors;
        for (const ParticleChunk &chunk : h.globe->particles()->chunks)
            for (const ParticleCellVertex &corner : chunk.cells)
                colors.push_back(corner.color);
        std::sort(colors.begin(), colors.end());
        return colors;
    };
    auto snapshot = h.globe->particles();
    const std::vector<quint32> expected = expectedCells();
    QVERIFY(!expected.empty());
    QCOMPARE(snapshot->cellTriangles, int(expected.size() / 3));
    QVERIFY(drawnCells() == expected);
    QCOMPARE(snapshot->count, kParticles);

    // On the water, inside the channel, as the particles are.
    const double water = h.shown(0.0) + kDepth * h.exaggeration();
    int corners = 0;
    for (const ParticleChunk &chunk : snapshot->chunks)
        for (const ParticleCellVertex &corner : chunk.cells) {
            const Placed at = h.back(Vec3d(chunk.anchor.x + corner.position[0],
                                           chunk.anchor.y + corner.position[1],
                                           chunk.anchor.z + corner.position[2]));
            QVERIFY2(
                std::abs(at.height - water) < kHeightTolerance,
                qPrintable(QStringLiteral("height %1, water at %2").arg(at.height).arg(water)));
            QVERIFY(at.x > kOrigin.x() - 0.01 && at.x < kOrigin.x() + kNx + 0.01);
            QVERIFY(at.y > kOrigin.y() - 0.01 && at.y < kOrigin.y() + kNy + 0.01);
            ++corners;
        }
    QCOMPARE(corners, 3 * snapshot->cellTriangles);

    // Its row shows and hides it apart from the particles.
    quint64 revision = snapshot->revision;
    h.trace->concentrationSublayer()->setVisible(false);
    QVERIFY(h.waitForParticlesAfter(revision));
    QCOMPARE(h.globe->particles()->cellTriangles, 0);
    QCOMPARE(h.globe->particles()->count, kParticles);
    revision = h.globe->particles()->revision;
    h.trace->particleSublayer()->setVisible(false);
    h.trace->concentrationSublayer()->setVisible(true);
    QVERIFY(h.waitForParticlesAfter(revision));
    QTRY_COMPARE(h.globe->particles()->cellTriangles, int(expected.size() / 3));
    QCOMPARE(h.globe->particles()->count, 0);

    // Cells without mass shown: every cell of the channel, in the class of zero.
    revision = h.globe->particles()->revision;
    h.trace->concentrationStyle()->setHideZero(false);
    QVERIFY(h.waitForParticlesAfter(revision));
    QCOMPARE(h.globe->particles()->cellTriangles, h.results->cellTriRange().back());
    QVERIFY(drawnCells() == expectedCells());
}

void TestGlobeParticleView::thePassDrawsTheConcentration()
{
    // ParticlePass in plan view, about 7 px per meter: two 8 m by 4 m cells of concentration, an
    // opaque one and a half-transparent one, blended over the ground; the ground beside them.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device");
    SpatialReferenceSystem srs(QStringLiteral("EPSG"), 32632);
    GeoFrame frame(&srs);
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(SceneCameraModel::Mode::Plan);
    const auto world = [&](double x, double y) {
        Vec3d w;
        frame.canvasToWorld(kOrigin.x() + x, kOrigin.y() + y, 0.0, w);
        return w;
    };
    const Vec3d center = world(15.0, 2.0);
    camera.lookAt(center, 45.0, 0.0, 0.0);
    Offscreen offscreen(*device.rhi, {400, 300});
    QVERIFY(offscreen.ok);
    GlobeRenderer renderer;
    auto owned = std::make_unique<ParticlePass>();
    ParticlePass *pass = owned.get();
    renderer.addPass(std::move(owned));
    const GlobeRenderer::FrameInput input = inputFor(camera);
    const QImage ground = offscreen.draw(renderer, input);
    QVERIFY(!ground.isNull());

    const QColor opaque(30, 120, 220);
    const QColor half(220, 60, 30, 128);
    ParticleChunk chunk;
    chunk.anchor = center;
    // As buildParticlesSnapshot packs them: two triangles a cell, straight RGBA8.
    const auto cell = [&](double x0, double x1, const QColor &color) {
        const Vec3d corners[4] = {world(x0, 0.0), world(x1, 0.0), world(x1, 4.0), world(x0, 4.0)};
        for (int k : {0, 1, 2, 0, 2, 3}) {
            ParticleCellVertex corner;
            corner.position[0] = float(corners[k].x - center.x);
            corner.position[1] = float(corners[k].y - center.y);
            corner.position[2] = float(corners[k].z - center.z);
            corner.color = packed(color);
            chunk.cells.push_back(corner);
        }
    };
    cell(2.0, 10.0, opaque);
    cell(20.0, 28.0, half);
    auto snapshot = std::make_shared<ParticlesSnapshot>();
    snapshot->chunks.push_back(chunk);
    snapshot->cellTriangles = 4;
    snapshot->revision = 1;
    pass->setParticles(snapshot);
    const QImage image = offscreen.draw(renderer, input);
    QVERIFY(!image.isNull());
    ground.save(QDir(outputDir()).filePath(QStringLiteral("concentration-none.png")));
    image.save(QDir(outputDir()).filePath(QStringLiteral("concentration.png")));
    QCOMPARE(pass->stats().cellTriangles, 4);
    QCOMPARE(pass->stats().markers, 0);

    const QPoint inOpaque = pixelOf(camera, world(6.0, 2.0));
    QVERIFY2(
        colorDistance(image.pixelColor(inOpaque), opaque) <= 3,
        qPrintable(
            QStringLiteral("the opaque cell shows %1").arg(image.pixelColor(inOpaque).name())));
    // Half over the ground.
    const QPoint inHalf = pixelOf(camera, world(24.0, 2.0));
    const QColor under = ground.pixelColor(inHalf);
    const double a = half.alphaF();
    const QColor blended(int(std::lround(half.red() * a + under.red() * (1 - a))),
                         int(std::lround(half.green() * a + under.green() * (1 - a))),
                         int(std::lround(half.blue() * a + under.blue() * (1 - a))));
    QVERIFY2(colorDistance(image.pixelColor(inHalf), blended) <= 4,
             qPrintable(QStringLiteral("the half cell shows %1, %2 expected over %3")
                            .arg(image.pixelColor(inHalf).name(), blended.name(), under.name())));
    // Nothing between or beside them.
    for (const QPoint &at : {pixelOf(camera, world(15.0, 2.0)), pixelOf(camera, world(15.0, 8.0))})
        QVERIFY2(colorDistance(image.pixelColor(at), ground.pixelColor(at)) <= 2,
                 qPrintable(QStringLiteral("(%1, %2) shows %3, the ground %4")
                                .arg(at.x())
                                .arg(at.y())
                                .arg(image.pixelColor(at).name(), ground.pixelColor(at).name())));

    pass->setParticles(nullptr);
    const QImage cleared = offscreen.draw(renderer, input);
    QCOMPARE(pass->stats().cellTriangles, 0);
    QVERIFY(colorDistance(cleared.pixelColor(inOpaque), ground.pixelColor(inOpaque)) <= 2);
    renderer.release();
}

QTEST_MAIN(TestGlobeParticleView)
#include "test_globe_particle_view.moc"
