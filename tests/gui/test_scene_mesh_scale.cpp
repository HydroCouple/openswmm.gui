/**
 * @file      test_scene_mesh_scale.cpp
 * @brief     3D globe viewer P5.9: the 2D mesh's cost at a million and six million cells.
 * @details   Gated: GLOBE_MESH_H5 names a 2D results file (tests/tools/make_synthetic_2d_project.py
 *            --side 708 for 1M cells, --side 1732 for 6M; or a run's .2d.h5); its model is the
 *            .inp beside it named as the file without ".2d.h5" (GLOBE_MESH_INP overrides). The
 *            results are added as the app adds them (a "2D Results" layer in the model's CRS),
 *            then what the 3D view does with them (GlobeView::rebuildMesh, no terrain: the mesh
 *            at its bed) is measured: the mesh snapshot's build; a step (the layer's own step,
 *            the cell colors with the fields apart, and the per-pixel fields) plus the frame
 *            after it; a selection restyle (1 % of the display triangles) plus its frame, and
 *            whether it re-uploaded the geometry; offscreen frames at an overview (plan, the
 *            whole mesh) and at street level (perspective) with QRhi timestamps; footprint
 *            deltas (phys_footprint), and macOS footprint's breakdown by category before and
 *            after the first frames (<folder>-footprint-*.txt: what the frames' growth is).
 *            Writes p5/scale/measure-<folder>.json and a picture per view. Nothing is asserted against a target: the P5 sub-plan's P5.9 targets (1M in
 *            view <= 16 ms, 6M any zoom <= 33 ms, step + frame <= 33 ms at 1M and <= 100 ms at
 *            6M, selection restyle <= 16 ms with no rebuild, about 1 GB at 6M) are read against
 *            the JSON. Apart from test_scene_mesh so the measurement builds on its own.
 *            Also R9 (planViewMatchesThe2DRenderer): the 3D plan view against the 2D map's own
 *            renderer, drawn through QQuickRenderControl into the same QRhi (the scene graph's
 *            rhi backend is chosen for the whole process in initTestCase, which is why R9 lives
 *            here and not in test_globe_mesh_view).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmm2dresultslayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "map/swmm2dresultsqsgrenderer.h"
#include "project/openswmmvisworkspace.h"
#include "render/sublayers/meshedgesublayer.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/meshpass.h"
#include "scene/meshsnapshot.h"
#include "scene/scenecameramodel.h"
#include "swmmvisprojectwindow.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCoreApplication>
#include <QOffscreenSurface>
#include <QProcess>
#include <QQuickGraphicsDevice>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSet>
#include <QTest>

#include <rhi/qrhi.h>

#if defined(Q_OS_MACOS)
#include <mach/mach.h>
#endif

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

namespace
{

struct Device {
    std::unique_ptr<QOffscreenSurface> surface;
    std::unique_ptr<QRhi> rhi; // Last, so it goes first.
};

/*! \brief test_scene_network.cpp's device: Metal on macOS, else GL with texture arrays. */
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

/*! \brief The process's physical footprint (test_scene_network.cpp's), -1 where unknown. */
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

/*! \brief macOS footprint's summary of this process by category, to \p path; nothing elsewhere. */
void saveFootprintSummary(const QString &path)
{
#if defined(Q_OS_MACOS)
    QProcess footprint;
    footprint.setStandardOutputFile(path);
    footprint.start(QStringLiteral("/usr/bin/footprint"),
                    {QStringLiteral("-p"), QString::number(QCoreApplication::applicationPid())});
    footprint.waitForFinished(60000);
#else
    Q_UNUSED(path);
#endif
}

double mib(qint64 bytes)
{
    return double(bytes) / (1024.0 * 1024.0);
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

/*! \brief One render target kept across frames (test_scene_mesh.cpp's Offscreen, timed). */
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

    /*!
     * \brief One frame, waited for (an offscreen frame ends when the GPU is done); its wall ms,
     *        or -1 when it failed. With \p image, the frame read back into it.
     */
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

/*!
 * \brief R9: a Qt Quick scene drawn into \p rhi through QQuickRenderControl, as the 2D map's
 *        QQuickWidget draws it (whose own grab is blank under the offscreen platform).
 */
struct QuickTarget {
    QRhi &rhi;
    QQuickRenderControl control;
    std::unique_ptr<QQuickWindow> window;
    std::unique_ptr<QRhiTexture> color;
    std::unique_ptr<QRhiRenderBuffer> depthStencil;
    std::unique_ptr<QRhiTextureRenderTarget> target;
    std::unique_ptr<QRhiRenderPassDescriptor> pass;
    bool ok = false;

    QuickTarget(QRhi &device, const QSize &size, const QColor &background) : rhi(device)
    {
        window = std::make_unique<QQuickWindow>(&control);
        window->setGraphicsDevice(QQuickGraphicsDevice::fromRhi(&rhi));
        if (!control.initialize())
            return;
        color.reset(rhi.newTexture(QRhiTexture::RGBA8, size, 1,
                                   QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        depthStencil.reset(rhi.newRenderBuffer(QRhiRenderBuffer::DepthStencil, size, 1));
        if (!color->create() || !depthStencil->create())
            return;
        QRhiTextureRenderTargetDescription description{QRhiColorAttachment(color.get())};
        description.setDepthStencilBuffer(depthStencil.get());
        target.reset(rhi.newTextureRenderTarget(description));
        pass.reset(target->newCompatibleRenderPassDescriptor());
        target->setRenderPassDescriptor(pass.get());
        if (!target->create())
            return;
        window->setRenderTarget(QQuickRenderTarget::fromRhiRenderTarget(target.get()));
        window->setGeometry(0, 0, size.width(), size.height());
        window->contentItem()->setSize(size);
        window->setColor(background);
        ok = true;
    }

    ~QuickTarget() { window.reset(); } // its scene graph before the target it draws into

    /*! \brief One frame of the scene, read back. */
    QImage frame()
    {
        control.polishItems();
        control.beginFrame();
        control.sync();
        control.render();
        QRhiReadbackResult readback;
        QRhiResourceUpdateBatch *batch = rhi.nextResourceUpdateBatch();
        batch->readBackTexture(QRhiReadbackDescription(color.get()), &readback);
        control.commandBuffer()->resourceUpdate(batch);
        control.endFrame();
        QImage image =
            QImage(reinterpret_cast<const uchar *>(readback.data.constData()),
                   readback.pixelSize.width(), readback.pixelSize.height(), QImage::Format_RGBA8888)
                .copy();
        return rhi.isYUpInFramebuffer() ? image.flipped(Qt::Vertical) : image;
    }
};

/*! \brief The model of a 2D results file: the .inp named as the file without ".2d.h5", or
 *         GLOBE_MESH_INP. */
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

} // namespace

class TestSceneMeshScale : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    /*! \brief P5.9: the measurement above, on GLOBE_MESH_H5. */
    void scaleMeasurement();
    void planViewMatchesThe2DRenderer_data();
    void planViewMatchesThe2DRenderer();
};

void TestSceneMeshScale::initTestCase()
{
    // R9: under the offscreen platform Qt Quick picks its software backend, which takes no QRhi;
    // the scene graph's backend is chosen once, before the first window.
    QQuickWindow::setSceneGraphBackend(QStringLiteral("rhi"));
}

void TestSceneMeshScale::scaleMeasurement()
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
    QJsonObject report;
    report.insert(QStringLiteral("h5"), h5);
    report.insert(QStringLiteral("inp"), inp);
    report.insert(QStringLiteral("backend"), QString::fromUtf8(rhi.backendName()));
    report.insert(QStringLiteral("timestamps"), rhi.isFeatureSupported(QRhi::Timestamps));

    // The model and its results, as the app adds them (test_globe_mesh_view.cpp's Harness).
    const qint64 footprintStart = footprintBytes();
    QElapsedTimer clock;
    clock.start();
    OpenSWMMVisWorkspace *ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
    auto *window = new SWMMVisProjectWindow(ws, inp, nullptr);
    const auto cleanup = qScopeGuard([&] {
        delete window;
        delete ws;
    });
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *model = window->modelLayer();
    QVERIFY(model && model->srs());
    report.insert(QStringLiteral("modelLoadMs"), msSince(clock));
    clock.restart();
    auto source = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(source->open(h5));
    auto *results = new SWMM2DResultsLayer(QStringLiteral("2D Results"), nullptr);
    results->setFallbackCoordinateScale(1.0);
    results->setSource(std::move(source));
    results->setSRS(new SpatialReferenceSystem(*model->srs(), results), true);
    window->canvas()->addLayer(results, false);
    QVERIFY(QTest::qWaitFor([&] { return results->cellCount() > 0; }, 600000));
    report.insert(QStringLiteral("resultsLoadMs"), msSince(clock));
    report.insert(QStringLiteral("resultsLoadFootprintMiB"),
                  mib(footprintBytes() - footprintStart));
    report.insert(QStringLiteral("cells"), results->cellCount());
    const int times = results->source() ? results->source()->timeCount() : 0;
    report.insert(QStringLiteral("times"), times);
    QVERIFY2(times >= 2, "the measurement steps between two frames");
    results->setCurrentTimeIndex(0);

    GeoFrame frame(window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());

    // GlobeView::rebuildMesh without a terrain: the snapshot at the bed, the colors with the
    // fields apart, the fields, the selection.
    qint64 footprintBefore = footprintBytes();
    clock.restart();
    const std::shared_ptr<const MeshSnapshot> mesh = buildMeshSnapshot(*results, frame);
    report.insert(QStringLiteral("snapshotMs"), msSince(clock));
    report.insert(QStringLiteral("snapshotFootprintMiB"), mib(footprintBytes() - footprintBefore));
    QVERIFY(mesh);
    std::size_t vertices = 0;
    std::size_t skirtVertices = 0;
    for (const MeshChunk &chunk : mesh->chunks)
        vertices += chunk.vertices.size();
    for (const MeshChunk &chunk : mesh->skirt)
        skirtVertices += chunk.vertices.size();
    report.insert(QStringLiteral("snapshotCells"), mesh->cellCount);
    report.insert(QStringLiteral("snapshotTriangles"), qint64(mesh->triangles));
    report.insert(QStringLiteral("chunks"), qint64(mesh->chunks.size()));
    report.insert(QStringLiteral("skirtChunks"), qint64(mesh->skirt.size()));
    report.insert(QStringLiteral("vertexMiB"),
                  mib(qint64((vertices + skirtVertices) * sizeof(MeshVertex))));
    clock.restart();
    std::shared_ptr<const MeshColorsSnapshot> colors =
        buildMeshColors(*results, nullptr, mesh.get(), true);
    report.insert(QStringLiteral("colorsMs"), msSince(clock));
    clock.restart();
    std::shared_ptr<const MeshFieldsSnapshot> fields = buildMeshFields(*results);
    report.insert(QStringLiteral("fieldsMs"), msSince(clock));
    clock.restart();
    std::shared_ptr<const MeshSelectionSnapshot> selection = buildMeshSelection(*results);
    report.insert(QStringLiteral("selectionMs"), msSince(clock));
    QVERIFY(colors);
    report.insert(QStringLiteral("drawnCells"),
                  qint64(std::count_if(colors->colors.begin(), colors->colors.end(),
                                       [](quint32 c) { return (c >> 24) != 0; })));
    report.insert(QStringLiteral("fields"), fields != nullptr);

    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/scale");
    QDir().mkpath(dir);
    const QString name = QFileInfo(h5).dir().dirName();

    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(mesh);
    pass->setColors(colors);
    pass->setEdgeStyle(colors->edgeWidth, colors->edgeColor); // as GlobeSceneItem syncs it
    pass->setFields(fields);
    pass->setSelection(selection);
    const auto release = qScopeGuard([&] { renderer.release(); });
    Target target(rhi, {1280, 800});
    QVERIFY(target.ok);

    const MapExtent extent = window->canvas()->layerExtentInCanvasCRS(results);
    QVERIFY(extent.isValid());
    const double cx = 0.5 * (extent.xMin() + extent.xMax());
    const double cy = 0.5 * (extent.yMin() + extent.yMax());
    const double diagonal =
        std::hypot(extent.xMax() - extent.xMin(), extent.yMax() - extent.yMin());
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({1280, 800});

    // Twenty frames of one view: the first carries the uploads; the medians leave it out.
    saveFootprintSummary(dir + QStringLiteral("/%1-footprint-before-frames.txt").arg(name));
    footprintBefore = footprintBytes();
    const auto frames = [&](const char *view) {
        const GlobeRenderer::FrameInput input = inputFor(camera);
        constexpr int kFrames = 20;
        std::vector<double> wall, gpu, record;
        QImage image;
        for (int i = 0; i < kFrames; ++i) {
            const double ms = target.frame(renderer, input, i == kFrames - 1 ? &image : nullptr);
            QVERIFY(ms >= 0.0);
            wall.push_back(ms);
            gpu.push_back(renderer.stats().gpuMs);
            record.push_back(renderer.stats().recordMs);
        }
        image.save(dir + QStringLiteral("/%1-%2.png").arg(name, QLatin1String(view)));
        QJsonObject out;
        out.insert(QStringLiteral("firstFrameMs"), wall.front());
        out.insert(QStringLiteral("wallMedianMs"),
                   median(std::vector<double>(wall.begin() + 1, wall.end())));
        out.insert(QStringLiteral("gpuMedianMs"),
                   median(std::vector<double>(gpu.begin() + 1, gpu.end())));
        out.insert(QStringLiteral("recordMedianMs"),
                   median(std::vector<double>(record.begin() + 1, record.end())));
        out.insert(QStringLiteral("chunksDrawn"), pass->stats().chunks);
        out.insert(QStringLiteral("trianglesDrawn"), pass->stats().triangles);
        out.insert(QStringLiteral("eyeAltitudeM"), camera.eyeAltitude());
        out.insert(QStringLiteral("rangeM"), camera.range());
        report.insert(QLatin1String(view), out);
    };

    Vec3d center;
    QVERIFY(frame.canvasToWorld(cx, cy, 0.0, center));
    camera.setMode(Mode::Plan);
    camera.lookAt(center, 0.7 * diagonal, 0.0, 0.0);
    frames("overview");
    if (QTest::currentTestFailed())
        return;
    report.insert(QStringLiteral("uploadFootprintMiB"), mib(footprintBytes() - footprintBefore));
    saveFootprintSummary(dir + QStringLiteral("/%1-footprint-after-overview.txt").arg(name));

    // A step and the frame after it, at the overview (the whole mesh recolored), between the
    // file's first two frames: the layer's step, the colors, the fields, the upload.
    {
        const GlobeRenderer::FrameInput input = inputFor(camera);
        std::vector<double> step, colorsMs, fieldsMs, total;
        bool geometryUploaded = false;
        for (int i = 0; i < 6; ++i) {
            QElapsedTimer all;
            all.start();
            QElapsedTimer part;
            part.start();
            results->setCurrentTimeIndex((i + 1) % 2);
            step.push_back(msSince(part));
            part.restart();
            colors = buildMeshColors(*results, nullptr, mesh.get(), true);
            colorsMs.push_back(msSince(part));
            part.restart();
            fields = buildMeshFields(*results);
            fieldsMs.push_back(msSince(part));
            pass->setColors(colors);
            pass->setFields(fields);
            QVERIFY(target.frame(renderer, input) >= 0.0);
            total.push_back(msSince(all));
            geometryUploaded = geometryUploaded || pass->stats().uploadedGeometry;
        }
        QJsonObject out;
        out.insert(QStringLiteral("layerStepMedianMs"), median(step));
        out.insert(QStringLiteral("colorsMedianMs"), median(colorsMs));
        out.insert(QStringLiteral("fieldsMedianMs"), median(fieldsMs));
        out.insert(QStringLiteral("stepPlusFrameMedianMs"), median(total));
        out.insert(QStringLiteral("geometryUploaded"), geometryUploaded);
        report.insert(QStringLiteral("step"), out);
    }

    // A selection restyle and its frame: 1 % of the display triangles, then another 1 %.
    {
        const GlobeRenderer::FrameInput input = inputFor(camera);
        const int triangles = int(mesh->triangles);
        std::vector<double> total;
        bool geometryUploaded = false;
        int selected = 0;
        for (int i = 0; i < 6; ++i) {
            QSet<int> set;
            for (int t = i % 2; t < triangles; t += 100)
                set.insert(t);
            QElapsedTimer all;
            all.start();
            results->highlightCells(set);
            selection = buildMeshSelection(*results);
            pass->setSelection(selection);
            QVERIFY(target.frame(renderer, input) >= 0.0);
            total.push_back(msSince(all));
            geometryUploaded = geometryUploaded || pass->stats().uploadedGeometry;
            selected = pass->stats().selected;
        }
        QJsonObject out;
        out.insert(QStringLiteral("restylePlusFrameMedianMs"), median(total));
        out.insert(QStringLiteral("selectedCells"), selected);
        out.insert(QStringLiteral("geometryUploaded"), geometryUploaded);
        report.insert(QStringLiteral("selection"), out);
        results->clearHighlights();
        pass->setSelection(buildMeshSelection(*results));
    }

    // Street level: a corner of the mesh, 60 m out, looking along it.
    Vec3d corner;
    QVERIFY(frame.canvasToWorld(extent.xMin() + 40.0, extent.yMin() + 40.0, 10.0, corner));
    camera.setMode(Mode::Perspective);
    camera.lookAt(corner, 60.0, 35.0, 70.0);
    frames("street");
    if (QTest::currentTestFailed())
        return;
    report.insert(QStringLiteral("footprintEndMiB"), mib(footprintBytes() - footprintStart));

    QFile out(dir + QStringLiteral("/measure-%1.json").arg(name));
    QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
    out.write(QJsonDocument(report).toJson());
    qInfo().noquote() << QJsonDocument(report).toJson(QJsonDocument::Compact);
}

void TestSceneMeshScale::planViewMatchesThe2DRenderer_data()
{
    QTest::addColumn<QString>("h5");
    QTest::addColumn<QString>("inp");
    const QDir data(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")));
    QTest::newRow("fixture") << data.filePath(QStringLiteral("globe3d_mesh/mesh2d.2d.h5"))
                             << data.filePath(QStringLiteral("globe3d_mesh/mesh2d.inp"));
    if (const QString h5 = qEnvironmentVariable("GLOBE_MESH_H5"); !h5.isEmpty())
        QTest::newRow("GLOBE_MESH_H5") << h5 << modelFor(h5);
}

void TestSceneMeshScale::planViewMatchesThe2DRenderer()
{
    // P5 sub-plan R9: a plan view of the 2D map's extent at its size, imagery and hillshade off,
    // the surface in the canvas background: at most 1 % of the mesh footprint's pixels differ
    // from the 2D map's by more than 8 levels in any channel. The layer's default rows at its last
    // frame (the fixture's wettest); the 800-cell fixture, and GLOBE_MESH_H5 when set.
    QFETCH(QString, h5);
    QFETCH(QString, inp);
    QVERIFY2(QFileInfo::exists(h5) && QFileInfo::exists(inp),
             qPrintable(h5 + QStringLiteral(", ") + inp));
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    QRhi &rhi = *device.rhi;

    OpenSWMMVisWorkspace *ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
    auto *window = new SWMMVisProjectWindow(ws, inp, nullptr);
    const auto cleanup = qScopeGuard([&] {
        delete window;
        delete ws;
    });
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *model = window->modelLayer();
    QVERIFY(model && model->srs());
    auto source = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(source->open(h5));
    auto *results = new SWMM2DResultsLayer(QStringLiteral("2D Results"), nullptr);
    results->setFallbackCoordinateScale(1.0);
    results->setSource(std::move(source));
    results->setSRS(new SpatialReferenceSystem(*model->srs(), results), true);
    window->canvas()->addLayer(results, false);
    QVERIFY(QTest::qWaitFor([&] { return results->cellCount() > 0; }, 600000));
    const int last = results->source() ? results->source()->timeCount() - 1 : -1;
    QVERIFY(last >= 0);
    results->setCurrentTimeIndex(last);
    QVERIFY2(QTest::qWaitFor([&] { return results->currentTimeIndex() == last; }, 600000),
             "the last frame was never published");
    // R9: edges off (the plan's terms; the fills are what is compared).
    if (results->meshEdgeSublayer())
        results->meshEdgeSublayer()->setVisible(false);
    GeoFrame frame(window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());
    const QColor background = window->canvas()->backgroundColor();

    // The layer's extent squared about its center with a 5 % margin, in an 800 px square.
    constexpr int kSide = 800;
    const MapExtent bounds = window->canvas()->layerExtentInCanvasCRS(results);
    QVERIFY(bounds.isValid());
    const double cx = 0.5 * (bounds.xMin() + bounds.xMax());
    const double cy = 0.5 * (bounds.yMin() + bounds.yMax());
    const double half =
        0.525 * std::max(bounds.xMax() - bounds.xMin(), bounds.yMax() - bounds.yMin());
    const MapExtent extent(cx - half, cy - half, cx + half, cy + half);

    // The 2D map's renderer, given the layer as MapCanvas gives it, until it draws the frame.
    QuickTarget map(rhi, {kSide, kSide}, background);
    QVERIFY(map.ok);
    auto *plane = new SWMM2DResultsQSGRenderer(map.window->contentItem());
    plane->setSize(QSizeF(kSide, kSide));
    plane->setLayer(results);
    plane->setMapExtent(extent);
    QImage twoD;
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     twoD = map.frame();
                     return plane->displayedFrameRevision() == results->frameRevision();
                 },
                 60000),
             "the 2D map never drew the layer's frame");

    // The 3D view's snapshots (GlobeView::rebuildMesh without a terrain) in a plan view whose
    // pixels span the 2D map's: a plan view's scale follows its range, so one correction fits.
    const auto mesh = buildMeshSnapshot(*results, frame);
    QVERIFY(mesh);
    GlobeRenderer renderer;
    auto ownedPass = std::make_unique<MeshPass>();
    MeshPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setMesh(mesh);
    const auto colors = buildMeshColors(*results, nullptr, mesh.get(), true);
    QVERIFY(colors);
    pass->setColors(colors);
    pass->setEdgeStyle(colors->edgeWidth, colors->edgeColor); // as GlobeSceneItem syncs it
    pass->setFields(buildMeshFields(*results));
    pass->setSelection(buildMeshSelection(*results));
    const auto release = qScopeGuard([&] { renderer.release(); });
    Target target(rhi, {kSide, kSide});
    QVERIFY(target.ok);
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({kSide, kSide});
    camera.setMode(Mode::Plan);
    Vec3d center;
    QVERIFY(frame.canvasToWorld(cx, cy, 0.0, center));
    const auto widthOnScreen = [&] {
        Vec3d west;
        Vec3d east;
        if (!frame.canvasToWorld(cx - half, cy, 0.0, west) ||
            !frame.canvasToWorld(cx + half, cy, 0.0, east))
            return 0.0;
        const std::optional<QPointF> a = camera.pixelAt(west);
        const std::optional<QPointF> b = camera.pixelAt(east);
        return a && b ? b->x() - a->x() : 0.0;
    };
    camera.lookAt(center, 2.0 * half, 0.0, 0.0);
    const double first = widthOnScreen();
    QVERIFY(first > 0.0);
    camera.lookAt(center, 2.0 * half * first / kSide, 0.0, 0.0);
    QVERIFY2(std::abs(widthOnScreen() - kSide) < 1.0, qPrintable(QString::number(widthOnScreen())));
    GlobeRenderer::FrameInput input = inputFor(camera);
    input.worldBasemap = false;
    input.surfaceColor = background;
    QImage threeD;
    for (int i = 0; i < 3; ++i) // the first frames carry the uploads
        QVERIFY(target.frame(renderer, input, &threeD) >= 0.0);

    // Each 2D pixel over a cell against the 3D pixel of the same canvas point.
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/r9");
    QDir().mkpath(dir);
    const QString stem = dir + QLatin1Char('/') + QLatin1String(QTest::currentDataTag());
    twoD.save(stem + QStringLiteral("-2d.png"));
    threeD.save(stem + QStringLiteral("-3d.png"));
    QImage differences(kSide, kSide, QImage::Format_RGB32);
    differences.fill(Qt::white);
    int footprint = 0;
    int differ = 0;
    for (int y = 0; y < kSide; ++y)
        for (int x = 0; x < kSide; ++x) {
            const double px = cx - half + (x + 0.5) * 2.0 * half / kSide;
            const double py = cy + half - (y + 0.5) * 2.0 * half / kSide;
            if (results->pickCellAt(QPointF(px, -py)) < 0) // scene y is the canvas's, negated
                continue;
            ++footprint;
            Vec3d world;
            std::optional<QPointF> at;
            if (frame.canvasToWorld(px, py, 0.0, world))
                at = camera.pixelAt(world);
            const QPoint p3 =
                at ? QPoint(int(std::floor(at->x())), int(std::floor(at->y()))) : QPoint(-1, -1);
            int d = 255;
            if (threeD.rect().contains(p3)) {
                const QColor a = twoD.pixelColor(x, y);
                const QColor b = threeD.pixelColor(p3);
                d = std::max({std::abs(a.red() - b.red()), std::abs(a.green() - b.green()),
                              std::abs(a.blue() - b.blue())});
            }
            differences.setPixelColor(x, y, d > 8 ? QColor(220, 20, 20) : QColor(200, 200, 200));
            differ += d > 8 ? 1 : 0;
        }
    differences.save(stem + QStringLiteral("-differences.png"));
    qInfo().noquote() << QStringLiteral("R9 %1: %2 of %3 footprint pixels differ by more than 8 "
                                        "levels (%4 %)")
                             .arg(QLatin1String(QTest::currentDataTag()))
                             .arg(differ)
                             .arg(footprint)
                             .arg(100.0 * differ / std::max(footprint, 1), 0, 'f', 3);
    QVERIFY(footprint > 0);
    QVERIFY2(differ * 100 <= footprint,
             qPrintable(QStringLiteral("%1 of %2 footprint pixels differ by more than 8 levels")
                            .arg(differ)
                            .arg(footprint)));
}

QTEST_MAIN(TestSceneMeshScale)
#include "test_scene_mesh_scale.moc"
