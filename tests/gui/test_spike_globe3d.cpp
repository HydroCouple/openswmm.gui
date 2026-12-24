/**
 * @file      test_spike_globe3d.cpp
 * @brief     3D globe viewer P0: what this machine's graphics backends offer, depth order on
 *            each depth path offscreen and inside a QQuickRhiItem hosted by a QQuickWidget,
 *            and what 6M mesh cells and 1M streaks cost. The answers to plan decisions D1
 *            (macOS backend) and D4 (scene host) are taken from these numbers.
 *
 * A measurement, skipped unless SWMMVIS_SPIKE_GLOBE=1. One backend per run:
 * SWMMVIS_SPIKE_BACKEND = metal (default on macOS) | opengl | null. The QQuickWidget case
 * needs a display (QT_QPA_PLATFORM=cocoa). Reports go to tests/output/globe3d/p0/.
 *
 * Depth cases, the QQuickRhiItem pattern and the backend matrix are ported from
 * HydroCoupleComposer tests/gui/test_spike_globe.cpp and tools/globe_spike_view.cpp (G0a,
 * G0b, G0d); the cells layout is plan section 4.6; the 6M grid is the one
 * tests/tools/make_synthetic_2d_results_h5.py writes (side 1732, 2 m squares).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "globe3d/globe3dspike.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QQuickRhiItem>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QSurfaceFormat>
#include <QSysInfo>
#include <QTest>
#include <QtCore/qfloat16.h>

#include <rhi/qrhi.h>
#include <rhi/qshader.h>

#if defined(Q_OS_MACOS)
#include <mach/mach.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <vector>

using namespace globe3dspike;

namespace
{
bool wanted()
{
    return qEnvironmentVariable("SWMMVIS_SPIKE_GLOBE") == QLatin1String("1");
}

QString spikeBackend()
{
    const QString chosen = qEnvironmentVariable("SWMMVIS_SPIKE_BACKEND");
    return chosen.isEmpty() ? QStringLiteral("metal") : chosen;
}

QString outputDir(const QString &sub)
{
    const QString folder = QStringLiteral(SWMMVIS_GLOBE3D_OUTPUT_DIR "/") + sub;
    QDir().mkpath(folder);
    return folder;
}

QJsonArray loadAverage()
{
    double load[3] = {-1.0, -1.0, -1.0};
    getloadavg(load, 3);
    return {load[0], load[1], load[2]};
}

//! The process's physical footprint, which on Apple silicon includes Metal allocations.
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

void report(const QString &sub, const QString &name, const QJsonObject &body)
{
    QFile file(outputDir(sub) + QLatin1Char('/') + name + QStringLiteral(".json"));
    QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(file.fileName()));
    QJsonObject stamped = body;
    stamped.insert(QStringLiteral("os"), QSysInfo::prettyProductName());
    stamped.insert(QStringLiteral("cpu"), QSysInfo::currentCpuArchitecture());
    stamped.insert(QStringLiteral("qt"), QString::fromLatin1(qVersion()));
    stamped.insert(QStringLiteral("loadAtWrite"), loadAverage());
    stamped.insert(QStringLiteral("written"), QDateTime::currentDateTime().toString(Qt::ISODate));
    file.write(QJsonDocument(stamped).toJson());
}

QShader shader(const char *name)
{
    QFile file(QStringLiteral(":/spike3d/%1.qsb").arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
}

double median(std::vector<double> values)
{
    if (values.empty())
        return -1.0;
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

// ── Devices ─────────────────────────────────────────────────────────────────

struct Device {
    QString label;
    std::unique_ptr<QOffscreenSurface> surface;
    // Last, so it goes first: the surface must outlive it.
    std::unique_ptr<QRhi> rhi;
};

/*!
 * One backend by name: metal, opengl (a 4.1 core context, as a globe on OpenGL would ask
 * for), opengl-default (the default surface format, as an application that asks for no
 * version gets) or null. A device that cannot be had comes back with no rhi.
 */
Device open(const QString &name, QRhi::Flags flags = {})
{
    Device device;
    device.label = name;
#if defined(Q_OS_MACOS)
    if (name == QLatin1String("metal")) {
        QRhiMetalInitParams metal;
        device.rhi.reset(QRhi::create(QRhi::Metal, &metal, flags));
    }
#endif
    if (name == QLatin1String("opengl") || name == QLatin1String("opengl-default")) {
        QSurfaceFormat format = QSurfaceFormat::defaultFormat();
        if (name == QLatin1String("opengl")) {
            format.setVersion(4, 1);
            format.setProfile(QSurfaceFormat::CoreProfile);
        }
        format.setDepthBufferSize(24);
        format.setStencilBufferSize(8);
        device.surface.reset(QRhiGles2InitParams::newFallbackSurface(format));
        QRhiGles2InitParams gles;
        gles.format = format;
        gles.fallbackSurface = device.surface.get();
        device.rhi.reset(QRhi::create(QRhi::OpenGLES2, &gles, flags));
    }
    if (name == QLatin1String("null")) {
        QRhiNullInitParams null;
        device.rhi.reset(QRhi::create(QRhi::Null, &null, flags));
    }
    if (!device.rhi)
        device.label += QStringLiteral(" (unavailable)");
    return device;
}

QJsonObject describe(QRhi &rhi)
{
    QJsonObject device;
    device.insert(QStringLiteral("backend"), QString::fromLatin1(rhi.backendName()));
    device.insert(QStringLiteral("device"), QString::fromLatin1(rhi.driverInfo().deviceName));
    device.insert(QStringLiteral("clipDepthZeroToOne"), rhi.isClipDepthZeroToOne());
    device.insert(QStringLiteral("yUpInNDC"), rhi.isYUpInNDC());
    device.insert(QStringLiteral("yUpInFramebuffer"), rhi.isYUpInFramebuffer());
    if (rhi.backend() == QRhi::OpenGLES2 && rhi.makeThreadLocalNativeContextCurrent()) {
        if (QOpenGLContext *context = QOpenGLContext::currentContext()) {
            const QSurfaceFormat format = context->format();
            device.insert(QStringLiteral("glVersion"),
                          QStringLiteral("%1.%2 %3")
                              .arg(format.majorVersion())
                              .arg(format.minorVersion())
                              .arg(format.profile() == QSurfaceFormat::CoreProfile
                                       ? QStringLiteral("core")
                                       : QStringLiteral("compatibility")));
        }
    }

    const struct {
        const char *name;
        QRhi::Feature feature;
    } features[] = {
        {"Compute", QRhi::Compute},
        {"TexelFetch", QRhi::TexelFetch},
        {"ScreenSpaceDerivatives", QRhi::ScreenSpaceDerivatives},
        {"PerRenderTargetBlending", QRhi::PerRenderTargetBlending},
        {"ElementIndexUint", QRhi::ElementIndexUint},
        {"Instancing", QRhi::Instancing},
        {"BaseVertex", QRhi::BaseVertex},
        {"BaseInstance", QRhi::BaseInstance},
        {"IntAttributes", QRhi::IntAttributes},
        {"HalfAttributes", QRhi::HalfAttributes},
        {"ReadBackAnyTextureFormat", QRhi::ReadBackAnyTextureFormat},
        {"ReadBackNonUniformBuffer", QRhi::ReadBackNonUniformBuffer},
        {"TextureArrays", QRhi::TextureArrays},
        {"ThreeDimensionalTextures", QRhi::ThreeDimensionalTextures},
        {"NonDynamicUniformBuffers", QRhi::NonDynamicUniformBuffers},
        {"Timestamps", QRhi::Timestamps},
        {"WideLines", QRhi::WideLines},
// Qt 6.11.1 has it and Qt 6.9.3, which the packages are built with, does not.
#if QT_VERSION >= QT_VERSION_CHECK(6, 11, 0)
        {"DepthClamp", QRhi::DepthClamp},
#endif
    };
    QJsonObject supported;
    for (const auto &entry : features)
        supported.insert(QLatin1String(entry.name), rhi.isFeatureSupported(entry.feature));
    device.insert(QStringLiteral("features"), supported);

    const struct {
        const char *name;
        QRhiTexture::Format format;
    } formats[] = {
        {"R32F", QRhiTexture::R32F},       {"R16F", QRhiTexture::R16F},
        {"RGBA16F", QRhiTexture::RGBA16F}, {"RGBA32F", QRhiTexture::RGBA32F},
        {"R32UI", QRhiTexture::R32UI},     {"D16", QRhiTexture::D16},
        {"D24", QRhiTexture::D24},         {"D24S8", QRhiTexture::D24S8},
        {"D32F", QRhiTexture::D32F},       {"D32FS8", QRhiTexture::D32FS8},
    };
    QJsonObject textures;
    for (const auto &entry : formats)
        textures.insert(QLatin1String(entry.name), rhi.isTextureFormatSupported(entry.format));
    device.insert(QStringLiteral("textureFormats"), textures);

    const struct {
        const char *name;
        QRhi::ResourceLimit limit;
    } limits[] = {
        {"TextureSizeMax", QRhi::TextureSizeMax},
        {"MaxUniformBufferRange", QRhi::MaxUniformBufferRange},
        {"MaxVertexInputs", QRhi::MaxVertexInputs},
        {"MaxVertexOutputs", QRhi::MaxVertexOutputs},
        {"MaxThreadsPerThreadGroup", QRhi::MaxThreadsPerThreadGroup},
        {"MaxThreadGroupX", QRhi::MaxThreadGroupX},
    };
    QJsonObject resources;
    for (const auto &entry : limits)
        resources.insert(QLatin1String(entry.name), rhi.resourceLimit(entry.limit));
    device.insert(QStringLiteral("limits"), resources);
    return device;
}

//! The depth paths worth drawing on a device: reversed-Z only pays where clip depth is
//! [0, 1]; logarithmic depth is the fallback where it is not.
QList<DepthPath> pathsFor(QRhi &rhi)
{
    if (rhi.isClipDepthZeroToOne())
        return {DepthPath::Standard, DepthPath::Reversed};
    return {DepthPath::Standard, DepthPath::Reversed, DepthPath::Logarithmic};
}

//! The path the globe would draw with on this device (Composer SceneTarget::conventionFor,
//! plus the logarithmic fallback).
DepthPath chosenPath(QRhi &rhi)
{
    if (rhi.isClipDepthZeroToOne() && rhi.isTextureFormatSupported(QRhiTexture::D32F))
        return DepthPath::Reversed;
    return DepthPath::Logarithmic;
}

QImage fromReadback(const QRhiReadbackResult &readback, bool yUp)
{
    if (readback.data.isEmpty())
        return {};
    QImage image(reinterpret_cast<const uchar *>(readback.data.constData()),
                 readback.pixelSize.width(), readback.pixelSize.height(), QImage::Format_RGBA8888);
    return yUp ? image.flipped(Qt::Vertical) : image.copy();
}

// ── Depth order ─────────────────────────────────────────────────────────────

constexpr int kDepthImage = 256;

/*!
 * Two squares drawn offscreen through \a path: the top red at z = 0, the bottom blue
 * \a separation below, seen from \a range. Standard draws into a depth-stencil buffer;
 * reversed and logarithmic into a D32F texture where the device has one.
 */
QImage drawQuadsOffscreen(QRhi &rhi, DepthPath path, double range, double separation, Draw draw)
{
    const QSize size(kDepthImage, kDepthImage);
    std::unique_ptr<QRhiTexture> color(
        rhi.newTexture(QRhiTexture::RGBA8, size, 1,
                       QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    std::unique_ptr<QRhiRenderBuffer> depthBuffer;
    std::unique_ptr<QRhiTexture> depthTexture;
    QRhiTextureRenderTargetDescription description{QRhiColorAttachment(color.get())};
    if (!color->create())
        return {};
    if (path == DepthPath::Standard || !rhi.isTextureFormatSupported(QRhiTexture::D32F)) {
        depthBuffer.reset(rhi.newRenderBuffer(QRhiRenderBuffer::DepthStencil, size, 1));
        if (!depthBuffer->create())
            return {};
        description.setDepthStencilBuffer(depthBuffer.get());
    } else {
        depthTexture.reset(rhi.newTexture(QRhiTexture::D32F, size, 1, QRhiTexture::RenderTarget));
        if (!depthTexture->create())
            return {};
        description.setDepthTexture(depthTexture.get());
    }
    std::unique_ptr<QRhiTextureRenderTarget> target(rhi.newTextureRenderTarget(description));
    std::unique_ptr<QRhiRenderPassDescriptor> pass(target->newCompatibleRenderPassDescriptor());
    target->setRenderPassDescriptor(pass.get());
    if (!target->create())
        return {};

    const Quads squares = quads(range, separation);
    std::unique_ptr<QRhiBuffer> vertices(
        rhi.newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(squares)));
    const quint32 stride = quint32(rhi.ubufAligned(kUniformBytes));
    std::unique_ptr<QRhiBuffer> uniforms(
        rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 2 * stride));
    if (!vertices->create() || !uniforms->create())
        return {};

    std::unique_ptr<QRhiShaderResourceBindings> bindings(rhi.newShaderResourceBindings());
    bindings->setBindings({QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
        0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
        uniforms.get(), kUniformBytes)});
    if (!bindings->create())
        return {};

    std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi.newGraphicsPipeline());
    pipeline->setShaderStages(
        {{QRhiShaderStage::Vertex, shader("spike_depth.vert")},
         {QRhiShaderStage::Fragment,
          shader(path == DepthPath::Logarithmic ? "spike_logdepth.frag" : "spike_depth.frag")}});
    QRhiVertexInputLayout layout;
    layout.setBindings({{3 * sizeof(float)}});
    layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0}});
    pipeline->setVertexInputLayout(layout);
    pipeline->setShaderResourceBindings(bindings.get());
    pipeline->setRenderPassDescriptor(pass.get());
    pipeline->setDepthTest(true);
    pipeline->setDepthWrite(true);
    pipeline->setDepthOp(depthOp(path));
    if (!pipeline->create())
        return {};

    const QMatrix4x4 mvp = matrixFor(rhi, path, range);
    const float params[4] = {float(1.0 / std::log2(1.0 + kLogFar)), 0.0f, 0.0f, 0.0f};
    QRhiResourceUpdateBatch *updates = rhi.nextResourceUpdateBatch();
    updates->uploadStaticBuffer(vertices.get(), squares.data());
    for (int q = 0; q < 2; ++q) {
        updates->updateDynamicBuffer(uniforms.get(), q * stride, 64, mvp.constData());
        updates->updateDynamicBuffer(uniforms.get(), q * stride + 64, 16, kColors[q]);
        updates->updateDynamicBuffer(uniforms.get(), q * stride + 80, 16, params);
    }

    QRhiCommandBuffer *commands = nullptr;
    if (rhi.beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess)
        return {};
    commands->beginPass(target.get(), Qt::black, {clearDepth(path), 0}, updates);
    commands->setGraphicsPipeline(pipeline.get());
    commands->setViewport({0, 0, float(kDepthImage), float(kDepthImage)});
    const auto drawQuad = [&](int q) {
        const QRhiCommandBuffer::DynamicOffset offset(0, quint32(q) * stride);
        commands->setShaderResources(bindings.get(), 1, &offset);
        const QRhiCommandBuffer::VertexInput input(vertices.get(),
                                                   quint32(q) * 6 * 3 * sizeof(float));
        commands->setVertexInput(0, 1, &input);
        commands->draw(6);
    };
    if (draw == Draw::BottomFirst) {
        drawQuad(0);
        drawQuad(1);
    } else if (draw == Draw::TopFirst) {
        drawQuad(1);
        drawQuad(0);
    } else {
        drawQuad(1);
    }
    QRhiReadbackResult readback;
    QRhiResourceUpdateBatch *read = rhi.nextResourceUpdateBatch();
    read->readBackTexture({color.get()}, &readback);
    commands->endPass(read);
    rhi.endOffscreenFrame();
    return fromReadback(readback, rhi.isYUpInFramebuffer());
}

using DrawFn = std::function<QImage(DepthPath, double, double, Draw)>;

/*!
 * Composer's depth matrix (G0b) through \a render: for every separation and range, the
 * wrong-order pixels in either draw order and the flicker on a 1 mm move, per path.
 * \a worstAtSite gets, per path, the worst wrong % for separations of 1 m or more out to
 * 100 km.
 */
QJsonObject depthCases(const QList<DepthPath> &paths, const DrawFn &render, const QString &pngStem,
                       std::map<DepthPath, double> &worstAtSite, QString &table)
{
    QJsonArray cases;
    table = QStringLiteral(
        "| Separation | Range | Path | Wrong % | Jitter % |\n|---|---|---|---|---|\n");
    for (const DepthPath path : paths)
        worstAtSite[path] = 0.0;

    for (const double separation : {0.01, 1.0, 10.0}) {
        for (const double range : {0.5, 1.0e3, 1.0e5, 2.0e7}) {
            for (const DepthPath path : paths) {
                const QImage mask = render(path, range, separation, Draw::TopOnly);
                const QImage first = render(path, range, separation, Draw::BottomFirst);
                const QImage second = render(path, range, separation, Draw::TopFirst);
                // A millimeter closer: the order must not flicker with the camera.
                const QImage moved = render(path, range - 0.001, separation, Draw::BottomFirst);
                if (mask.isNull() || first.isNull() || second.isNull() || moved.isNull() ||
                    first.size() != mask.size()) {
                    cases.append(
                        QJsonObject{{QStringLiteral("separationM"), separation},
                                    {QStringLiteral("rangeM"), range},
                                    {QStringLiteral("path"), QLatin1String(name(path))},
                                    {QStringLiteral("error"), QStringLiteral("no image")}});
                    worstAtSite[path] = 100.0;
                    continue;
                }
                int covered = 0, wrong = 0, flicker = 0;
                for (int y = 0; y < mask.height(); ++y) {
                    for (int x = 0; x < mask.width(); ++x) {
                        if (!red(mask.pixel(x, y)))
                            continue;
                        ++covered;
                        if (blue(first.pixel(x, y)) || blue(second.pixel(x, y)))
                            ++wrong;
                        if (red(first.pixel(x, y)) != red(moved.pixel(x, y)))
                            ++flicker;
                    }
                }
                // Nothing red where the top square alone was drawn: the pipeline drew nothing
                // (no shader for the context, say), which counts as 100 % wrong.
                const double wrongPct = covered ? 100.0 * wrong / covered : 100.0;
                const double jitterPct = covered ? 100.0 * flicker / covered : 100.0;
                cases.append(QJsonObject{{QStringLiteral("separationM"), separation},
                                         {QStringLiteral("rangeM"), range},
                                         {QStringLiteral("path"), QLatin1String(name(path))},
                                         {QStringLiteral("coveredPx"), covered},
                                         {QStringLiteral("drewNothing"), covered == 0},
                                         {QStringLiteral("wrongPct"), wrongPct},
                                         {QStringLiteral("jitterPct"), jitterPct}});
                table += covered ? QStringLiteral("| %1 m | %2 m | %3 | %4 | %5 |\n")
                                       .arg(separation)
                                       .arg(range)
                                       .arg(QLatin1String(name(path)))
                                       .arg(wrongPct, 0, 'f', 2)
                                       .arg(jitterPct, 0, 'f', 2)
                                 : QStringLiteral("| %1 m | %2 m | %3 | drew nothing | - |\n")
                                       .arg(separation)
                                       .arg(range)
                                       .arg(QLatin1String(name(path)));
                if (range <= 1.0e5 && separation >= 1.0)
                    worstAtSite[path] = std::max(worstAtSite[path], wrongPct);
                first.save(QStringLiteral("%1-%2-%3m-%4m.png")
                               .arg(pngStem, QLatin1String(name(path)))
                               .arg(separation)
                               .arg(range));
            }
        }
    }
    QJsonObject worst;
    for (const DepthPath path : paths)
        worst.insert(QLatin1String(name(path)), worstAtSite[path]);
    return {{QStringLiteral("cases"), cases},
            {QStringLiteral("worstWrongPctAtSite"), worst},
            {QStringLiteral("table"), table}};
}

// ── The QQuickRhiItem host ──────────────────────────────────────────────────

class SpikeDepthItem;

/*!
 * Draws the depth scene into the item's color texture through a render target of its own:
 * the item's color texture and a D32F depth texture (reversed and logarithmic), or a
 * depth-stencil buffer (standard), as plan section 4.3 has the globe's renderer do.
 */
class SpikeDepthRenderer : public QQuickRhiItemRenderer
{
public:
    void initialize(QRhiCommandBuffer *) override
    {
        if (rhi() != m_rhi) {
            release();
            m_rhi = rhi();
        }
    }

    void synchronize(QQuickRhiItem *item) override;

    void render(QRhiCommandBuffer *commands) override
    {
        QRhiTexture *color = colorTexture();
        if (!m_rhi || !color || !ensureTarget(color))
            return;

        const Quads squares = quads(m_range, m_separation);
        const quint32 stride = quint32(m_rhi->ubufAligned(kUniformBytes));
        const QSize size = color->pixelSize();
        const QMatrix4x4 mvp =
            matrixFor(*m_rhi, m_path, m_range, double(size.width()) / size.height());
        const float params[4] = {float(1.0 / std::log2(1.0 + kLogFar)), 0.0f, 0.0f, 0.0f};
        QRhiResourceUpdateBatch *updates = m_rhi->nextResourceUpdateBatch();
        updates->uploadStaticBuffer(m_vertices.get(), squares.data());
        for (int q = 0; q < 2; ++q) {
            updates->updateDynamicBuffer(m_uniforms.get(), q * stride, 64, mvp.constData());
            updates->updateDynamicBuffer(m_uniforms.get(), q * stride + 64, 16, kColors[q]);
            updates->updateDynamicBuffer(m_uniforms.get(), q * stride + 80, 16, params);
        }

        commands->beginPass(m_target.get(), Qt::black, {clearDepth(m_path), 0}, updates);
        commands->setGraphicsPipeline(m_pipeline.get());
        commands->setViewport({0, 0, float(size.width()), float(size.height())});
        const auto drawQuad = [&](int q) {
            const QRhiCommandBuffer::DynamicOffset offset(0, quint32(q) * stride);
            commands->setShaderResources(m_bindings.get(), 1, &offset);
            const QRhiCommandBuffer::VertexInput input(m_vertices.get(),
                                                       quint32(q) * 6 * 3 * sizeof(float));
            commands->setVertexInput(0, 1, &input);
            commands->draw(6);
        };
        if (m_draw == Draw::BottomFirst) {
            drawQuad(0);
            drawQuad(1);
        } else if (m_draw == Draw::TopFirst) {
            drawQuad(1);
            drawQuad(0);
        } else {
            drawQuad(1);
        }
        commands->endPass();
    }

private:
    //! Builds the target for the current path over \a color, and the pipeline against it.
    bool ensureTarget(QRhiTexture *color)
    {
        if (m_target && color == m_color && m_path == m_builtPath)
            return true;
        m_pipeline.reset();
        m_target.reset();
        m_descriptor.reset();
        m_depthTexture.reset();
        m_depthBuffer.reset();
        m_color = color;
        m_builtPath = m_path;

        const QSize size = color->pixelSize();
        QRhiTextureRenderTargetDescription description{QRhiColorAttachment(color)};
        if (m_path == DepthPath::Standard || !m_rhi->isTextureFormatSupported(QRhiTexture::D32F)) {
            m_depthBuffer.reset(m_rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, size, 1));
            if (!m_depthBuffer->create())
                return false;
            description.setDepthStencilBuffer(m_depthBuffer.get());
        } else {
            m_depthTexture.reset(
                m_rhi->newTexture(QRhiTexture::D32F, size, 1, QRhiTexture::RenderTarget));
            if (!m_depthTexture->create())
                return false;
            description.setDepthTexture(m_depthTexture.get());
        }
        m_target.reset(m_rhi->newTextureRenderTarget(description));
        m_descriptor.reset(m_target->newCompatibleRenderPassDescriptor());
        m_target->setRenderPassDescriptor(m_descriptor.get());
        if (!m_target->create())
            return false;

        if (!m_vertices) {
            m_vertices.reset(
                m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(Quads)));
            m_uniforms.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                              2 * quint32(m_rhi->ubufAligned(kUniformBytes))));
            if (!m_vertices->create() || !m_uniforms->create())
                return false;
            m_bindings.reset(m_rhi->newShaderResourceBindings());
            m_bindings->setBindings({QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                0,
                QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
                m_uniforms.get(), kUniformBytes)});
            if (!m_bindings->create())
                return false;
        }

        m_pipeline.reset(m_rhi->newGraphicsPipeline());
        m_pipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, shader("spike_depth.vert")},
             {QRhiShaderStage::Fragment,
              shader(m_path == DepthPath::Logarithmic ? "spike_logdepth.frag"
                                                      : "spike_depth.frag")}});
        QRhiVertexInputLayout layout;
        layout.setBindings({{3 * sizeof(float)}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0}});
        m_pipeline->setVertexInputLayout(layout);
        m_pipeline->setShaderResourceBindings(m_bindings.get());
        m_pipeline->setRenderPassDescriptor(m_descriptor.get());
        m_pipeline->setDepthTest(true);
        m_pipeline->setDepthWrite(true);
        m_pipeline->setDepthOp(depthOp(m_path));
        return m_pipeline->create();
    }

    void release()
    {
        m_pipeline.reset();
        m_bindings.reset();
        m_uniforms.reset();
        m_vertices.reset();
        m_target.reset();
        m_descriptor.reset();
        m_depthTexture.reset();
        m_depthBuffer.reset();
        m_color = nullptr;
    }

    QRhi *m_rhi = nullptr;
    QRhiTexture *m_color = nullptr;
    DepthPath m_path = DepthPath::Reversed;
    DepthPath m_builtPath = DepthPath::Reversed;
    double m_range = 1000.0;
    double m_separation = 1.0;
    Draw m_draw = Draw::BottomFirst;
    std::unique_ptr<QRhiTexture> m_depthTexture;
    std::unique_ptr<QRhiRenderBuffer> m_depthBuffer;
    std::unique_ptr<QRhiTextureRenderTarget> m_target;
    std::unique_ptr<QRhiRenderPassDescriptor> m_descriptor;
    std::unique_ptr<QRhiBuffer> m_vertices;
    std::unique_ptr<QRhiBuffer> m_uniforms;
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
};

class SpikeDepthItem : public QQuickRhiItem
{
    Q_OBJECT
public:
    SpikeDepthItem() { setAutoRenderTarget(false); }

    void setCase(DepthPath path, double range, double separation, Draw draw)
    {
        m_path = path;
        m_range = range;
        m_separation = separation;
        m_draw = draw;
        update();
    }

    DepthPath m_path = DepthPath::Reversed;
    double m_range = 1000.0;
    double m_separation = 1.0;
    Draw m_draw = Draw::BottomFirst;

protected:
    QQuickRhiItemRenderer *createRenderer() override { return new SpikeDepthRenderer; }
};

void SpikeDepthRenderer::synchronize(QQuickRhiItem *rhiItem)
{
    auto *item = static_cast<SpikeDepthItem *>(rhiItem);
    m_path = item->m_path;
    m_range = item->m_range;
    m_separation = item->m_separation;
    m_draw = item->m_draw;
}

// ── Double-precision matrices (row-major) ───────────────────────────────────

struct DMat {
    double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

DMat operator*(const DMat &a, const DMat &b)
{
    DMat r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            double sum = 0.0;
            for (int k = 0; k < 4; ++k)
                sum += a.m[i * 4 + k] * b.m[k * 4 + j];
            r.m[i * 4 + j] = sum;
        }
    return r;
}

DMat fromQt(const QMatrix4x4 &q)
{
    DMat d;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            d.m[r * 4 + c] = q(r, c);
    return d;
}

QMatrix4x4 toQt(const DMat &d)
{
    float values[16];
    for (int i = 0; i < 16; ++i)
        values[i] = float(d.m[i]);
    return QMatrix4x4(values);
}

DMat translate(double x, double y, double z)
{
    DMat t;
    t.m[3] = x;
    t.m[7] = y;
    t.m[11] = z;
    return t;
}

DMat lookAt(const double eye[3], const double target[3], const double up[3])
{
    double f[3] = {target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]};
    const double fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (double &v : f)
        v /= fl;
    double s[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2],
                   f[0] * up[1] - f[1] * up[0]};
    const double sl = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    for (double &v : s)
        v /= sl;
    const double u[3] = {s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2],
                         s[0] * f[1] - s[1] * f[0]};
    DMat v;
    const double rows[3][3] = {{s[0], s[1], s[2]}, {u[0], u[1], u[2]}, {-f[0], -f[1], -f[2]}};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c)
            v.m[r * 4 + c] = rows[r][c];
        v.m[r * 4 + 3] = -(rows[r][0] * eye[0] + rows[r][1] * eye[1] + rows[r][2] * eye[2]);
    }
    return v;
}

//! OpenGL-style projections (clip depth [-1, 1]); the backend's correction is applied after.
DMat ortho(double halfWidth, double halfHeight, double near, double far)
{
    DMat p;
    p.m[0] = 1.0 / halfWidth;
    p.m[5] = 1.0 / halfHeight;
    p.m[10] = -2.0 / (far - near);
    p.m[11] = -(far + near) / (far - near);
    return p;
}

DMat perspective(double fovDegrees, double aspect, double near, double far)
{
    DMat p;
    const double focal = 1.0 / std::tan(fovDegrees * 0.5 * kDegree);
    p.m[0] = focal / aspect;
    p.m[5] = focal;
    p.m[10] = -(far + near) / (far - near);
    p.m[11] = -2.0 * far * near / (far - near);
    p.m[14] = -1.0;
    p.m[15] = 0.0;
    return p;
}

// ── Timing ──────────────────────────────────────────────────────────────────

struct Timed {
    double wallMs = -1.0;
    double gpuMs = -1.0;
};

/*!
 * One finished offscreen frame recorded by \a record: wall time from begin to the end of a
 * finished frame (endOffscreenFrame waits for the GPU), and GPU time from timestamps where
 * the device keeps them. QRhi hands a frame's GPU time over at a later begin (Composer G2c),
 * so an empty frame follows the measured one before it is read.
 */
template <typename Record> Timed timedFrame(QRhi &rhi, Record &&record)
{
    Timed timed;
    QRhiCommandBuffer *commands = nullptr;
    QElapsedTimer wall;
    wall.start();
    if (rhi.beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess)
        return timed;
    record(commands);
    rhi.endOffscreenFrame();
    timed.wallMs = wall.nsecsElapsed() / 1.0e6;
    QRhiCommandBuffer *next = nullptr;
    if (rhi.beginOffscreenFrame(&next) == QRhi::FrameOpSuccess) {
        rhi.endOffscreenFrame();
        const double gpu = next->lastCompletedGpuTime();
        if (gpu > 0.0)
            timed.gpuMs = gpu * 1000.0;
    }
    return timed;
}

QJsonObject summarize(const std::vector<Timed> &frames)
{
    std::vector<double> wall, gpu;
    for (const Timed &frame : frames) {
        wall.push_back(frame.wallMs);
        if (frame.gpuMs > 0.0)
            gpu.push_back(frame.gpuMs);
    }
    QJsonArray wallAll;
    for (double w : wall)
        wallAll.append(w);
    return {{QStringLiteral("wallMedianMs"), median(wall)},
            {QStringLiteral("wallMinMs"),
             wall.empty() ? -1.0 : *std::min_element(wall.begin(), wall.end())},
            {QStringLiteral("wallMaxMs"),
             wall.empty() ? -1.0 : *std::max_element(wall.begin(), wall.end())},
            {QStringLiteral("gpuMedianMs"), median(gpu)},
            {QStringLiteral("frames"), int(frames.size())},
            {QStringLiteral("wallAllMs"), wallAll}};
}

//! The color and depth of a measurement frame, 1920 x 1080 like a map viewport.
struct Target {
    std::unique_ptr<QRhiTexture> color;
    std::unique_ptr<QRhiTexture> depthTexture;
    std::unique_ptr<QRhiRenderBuffer> depthBuffer;
    std::unique_ptr<QRhiTextureRenderTarget> target;
    std::unique_ptr<QRhiRenderPassDescriptor> pass;
    QSize size;
    qint64 bytes = 0;

    bool create(QRhi &rhi, QSize pixels, bool depth)
    {
        size = pixels;
        color.reset(rhi.newTexture(QRhiTexture::RGBA8, size, 1,
                                   QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        if (!color->create())
            return false;
        bytes = qint64(size.width()) * size.height() * 4;
        QRhiTextureRenderTargetDescription description{QRhiColorAttachment(color.get())};
        if (depth) {
            if (rhi.isTextureFormatSupported(QRhiTexture::D32F)) {
                depthTexture.reset(
                    rhi.newTexture(QRhiTexture::D32F, size, 1, QRhiTexture::RenderTarget));
                if (!depthTexture->create())
                    return false;
                description.setDepthTexture(depthTexture.get());
            } else {
                depthBuffer.reset(rhi.newRenderBuffer(QRhiRenderBuffer::DepthStencil, size, 1));
                if (!depthBuffer->create())
                    return false;
                description.setDepthStencilBuffer(depthBuffer.get());
            }
            bytes += qint64(size.width()) * size.height() * 4;
        }
        target.reset(rhi.newTextureRenderTarget(description));
        pass.reset(target->newCompatibleRenderPassDescriptor());
        target->setRenderPassDescriptor(pass.get());
        return target->create();
    }
};

// ── The synthetic 6M mesh ───────────────────────────────────────────────────

constexpr int kSide = 1732;      // squares per side; cells = 2 * side^2 = 5,999,648
constexpr double kSpacing = 2.0; // meters
constexpr double kX0 = 500000.0;
constexpr double kY0 = 6100000.0;
constexpr int kTileW = 104; // 104 x 105 squares = 21,840 cells = 65,520 vertices
constexpr int kTileH = 105;
constexpr int kValueWidth = 2048;

double bedAt(double localX, double localY)
{
    // tests/tools/make_synthetic_2d_results_h5.py node_z.
    return 10.0 - 0.001 * localX + 0.3 * std::sin(localX / 50.0) * std::cos(localY / 70.0);
}

struct CellVertex {
    float x, y, z;
    quint32 cell;
};
static_assert(sizeof(CellVertex) == 16, "plan section 4.6: 16-byte vertices");

struct Chunk {
    double anchor[3];
    double minX, minY, maxX, maxY;
    quint32 firstVertex;
    quint32 vertexCount;
};

struct Mesh {
    std::vector<CellVertex> vertices;
    std::vector<Chunk> chunks;
    quint32 cells = 0;
};

Mesh buildMesh()
{
    Mesh mesh;
    mesh.cells = quint32(2) * kSide * kSide;
    mesh.vertices.reserve(size_t(mesh.cells) * 3);
    for (int tj = 0; tj < kSide; tj += kTileH) {
        for (int ti = 0; ti < kSide; ti += kTileW) {
            const int i1 = std::min(kSide, ti + kTileW);
            const int j1 = std::min(kSide, tj + kTileH);
            Chunk chunk{};
            chunk.minX = kX0 + ti * kSpacing;
            chunk.minY = kY0 + tj * kSpacing;
            chunk.maxX = kX0 + i1 * kSpacing;
            chunk.maxY = kY0 + j1 * kSpacing;
            chunk.anchor[0] = 0.5 * (chunk.minX + chunk.maxX);
            chunk.anchor[1] = 0.5 * (chunk.minY + chunk.maxY);
            chunk.anchor[2] = 10.0;
            chunk.firstVertex = quint32(mesh.vertices.size());
            const auto corner = [&](int i, int j, quint32 cell) {
                const double lx = i * kSpacing, ly = j * kSpacing;
                mesh.vertices.push_back({float(kX0 + lx - chunk.anchor[0]),
                                         float(kY0 + ly - chunk.anchor[1]),
                                         float(bedAt(lx, ly) - chunk.anchor[2]), cell});
            };
            for (int j = tj; j < j1; ++j) {
                for (int i = ti; i < i1; ++i) {
                    const quint32 first = quint32(2) * (quint32(j) * kSide + quint32(i));
                    corner(i, j, first);
                    corner(i + 1, j, first);
                    corner(i + 1, j + 1, first);
                    corner(i, j, first + 1);
                    corner(i + 1, j + 1, first + 1);
                    corner(i, j + 1, first + 1);
                }
            }
            chunk.vertexCount = quint32(mesh.vertices.size()) - chunk.firstVertex;
            mesh.chunks.push_back(chunk);
        }
    }
    return mesh;
}

//! A depth-like value per cell for step \a step: a wave over the grid, dry where negative.
void fillValues(std::vector<float> &values, quint32 cells, int step)
{
    values.assign(size_t(kValueWidth) * ((cells + kValueWidth - 1) / kValueWidth), 0.0f);
    for (quint32 c = 0; c < cells; ++c) {
        const quint32 square = c / 2;
        const double x = (square % kSide) * kSpacing;
        const double y = (square / kSide) * kSpacing;
        values[c] =
            float(0.6 * std::sin(x / 180.0 + step * 0.4) * std::cos(y / 140.0) + 0.2 - 0.0001 * x);
    }
}

// ── Particles ───────────────────────────────────────────────────────────────

constexpr int kParticles = 1000000;
constexpr double kParticleRadius = 1500.0;
constexpr float kOmega = 0.002f;

struct Particle {
    float x, y, vx, vy;
};
static_assert(sizeof(Particle) == 16, "16 bytes per streak");

void advectOnCpu(std::vector<Particle> &particles, float dt)
{
    for (Particle &p : particles) {
        const float v1x = -kOmega * p.y, v1y = kOmega * p.x;
        const float mx = p.x + 0.5f * dt * v1x, my = p.y + 0.5f * dt * v1y;
        const float v2x = -kOmega * my, v2y = kOmega * mx;
        p.x += dt * v2x;
        p.y += dt * v2y;
        p.vx = v2x;
        p.vy = v2y;
    }
}
} // namespace

class TestSpikeGlobe3D : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void backendsOffer();
    void depthOrderOffscreen();
    void depthOrderInQuickWidget();
    void cells6M();
    void particles1M();
};

void TestSpikeGlobe3D::initTestCase()
{
    if (!wanted())
        QSKIP("a measurement: set SWMMVIS_SPIKE_GLOBE=1 to run it");
    QVERIFY2(shader("spike_depth.vert").isValid(), "the spike's shaders are not in the binary");
}

void TestSpikeGlobe3D::backendsOffer()
{
    QJsonArray found;
    for (const QString &name : {QStringLiteral("metal"), QStringLiteral("opengl"),
                                QStringLiteral("opengl-default"), QStringLiteral("null")}) {
        Device device = open(name);
        QJsonObject entry{{QStringLiteral("label"), device.label}};
        if (device.rhi)
            entry.insert(QStringLiteral("rhi"), describe(*device.rhi));
        found.append(entry);
    }
    report(QStringLiteral("host"), QStringLiteral("backends"),
           {{QStringLiteral("devices"), found}});
    QVERIFY(!found.isEmpty());
}

void TestSpikeGlobe3D::depthOrderOffscreen()
{
    const QString backend = spikeBackend();
    Device device = open(backend);
    QVERIFY2(device.rhi, qPrintable(device.label));
    QRhi &rhi = *device.rhi;

    std::map<DepthPath, double> worst;
    QString table;
    const QJsonObject result = depthCases(
        pathsFor(rhi),
        [&rhi](DepthPath path, double range, double separation, Draw draw) {
            return drawQuadsOffscreen(rhi, path, range, separation, draw);
        },
        outputDir(QStringLiteral("host/png")) + QStringLiteral("/offscreen-") + backend, worst,
        table);

    QJsonObject body = result;
    body.insert(QStringLiteral("backend"), backend);
    body.insert(QStringLiteral("rhi"), describe(rhi));
    body.insert(QStringLiteral("chosenPath"), QLatin1String(name(chosenPath(rhi))));
    report(QStringLiteral("host"), QStringLiteral("depth-offscreen-") + backend, body);
    std::printf("%s", qPrintable(table));
    QVERIFY2(worst[chosenPath(rhi)] == 0.0,
             qPrintable(QStringLiteral("the %1 path let a bottom square through at the site: %2 %")
                            .arg(QLatin1String(name(chosenPath(rhi))))
                            .arg(worst[chosenPath(rhi)])));
}

void TestSpikeGlobe3D::depthOrderInQuickWidget()
{
    if (QGuiApplication::platformName() == QLatin1String("offscreen"))
        QSKIP("needs a display: run with QT_QPA_PLATFORM=cocoa");
    const QString backend = spikeBackend();

    QQuickWidget widget;
    widget.setWindowTitle(QStringLiteral("SWMMVis 3D P0 host spike (%1)").arg(backend));
    widget.resize(kDepthImage, kDepthImage);
    auto *item = new SpikeDepthItem;
    item->setParentItem(widget.quickWindow()->contentItem());
    item->setSize(QSizeF(kDepthImage, kDepthImage));
    widget.show();
    QVERIFY(QTest::qWaitForWindowExposed(&widget));
    // The first grab creates the item's renderer and texture.
    QVERIFY(!widget.grabFramebuffer().isNull());
    QRhi *rhi = widget.quickWindow()->rhi();
    QVERIFY2(rhi, "the QQuickWidget has no QRhi");

    std::map<DepthPath, double> worst;
    QString table;
    const QJsonObject result = depthCases(
        pathsFor(*rhi),
        [&](DepthPath path, double range, double separation, Draw draw) {
            item->setCase(path, range, separation, draw);
            widget.update();
            return widget.grabFramebuffer().convertToFormat(QImage::Format_RGBA8888);
        },
        outputDir(QStringLiteral("host/png")) + QStringLiteral("/quickwidget-") + backend, worst,
        table);

    QJsonObject body = result;
    body.insert(QStringLiteral("backend"), backend);
    body.insert(QStringLiteral("host"),
                QStringLiteral("QQuickRhiItem (setAutoRenderTarget false) in a QQuickWidget"));
    body.insert(QStringLiteral("graphicsApi"),
                int(widget.quickWindow()->rendererInterface()->graphicsApi()));
    body.insert(QStringLiteral("rhi"), describe(*rhi));
    body.insert(QStringLiteral("devicePixelRatio"), widget.devicePixelRatioF());
    body.insert(QStringLiteral("chosenPath"), QLatin1String(name(chosenPath(*rhi))));
    report(QStringLiteral("host"), QStringLiteral("depth-quickwidget-") + backend, body);
    std::printf("%s", qPrintable(table));
    QVERIFY2(worst[chosenPath(*rhi)] == 0.0,
             qPrintable(QStringLiteral("the %1 path let a bottom square through at the site: %2 %")
                            .arg(QLatin1String(name(chosenPath(*rhi))))
                            .arg(worst[chosenPath(*rhi)])));
}

void TestSpikeGlobe3D::cells6M()
{
    const QString backend = spikeBackend();
    const qint64 footprintBefore = footprintBytes();
    Device device = open(backend, QRhi::EnableTimestamps);
    QVERIFY2(device.rhi, qPrintable(device.label));
    QRhi &rhi = *device.rhi;
    QVERIFY2(rhi.isFeatureSupported(QRhi::TexelFetch) &&
                 rhi.isFeatureSupported(QRhi::IntAttributes),
             "the cells layout needs texelFetch and integer attributes");

    QElapsedTimer buildTimer;
    buildTimer.start();
    const Mesh mesh = buildMesh();
    const double buildMs = buildTimer.nsecsElapsed() / 1.0e6;
    const qint64 vertexBytes = qint64(mesh.vertices.size()) * qint64(sizeof(CellVertex));
    QCOMPARE(mesh.cells, quint32(5999648));
    for (const Chunk &chunk : mesh.chunks)
        QVERIFY(chunk.vertexCount <= 65536);

    Target target;
    QVERIFY(target.create(rhi, QSize(1920, 1080), true));
    std::unique_ptr<QRhiBuffer> vertices(
        rhi.newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, quint32(vertexBytes)));
    const quint32 stride = quint32(rhi.ubufAligned(64));
    std::unique_ptr<QRhiBuffer> chunkUniforms(rhi.newBuffer(
        QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, stride * quint32(mesh.chunks.size())));
    std::unique_ptr<QRhiBuffer> frameUniforms(
        rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 16));
    QVERIFY(vertices->create() && chunkUniforms->create() && frameUniforms->create());

    const int rows = int((mesh.cells + kValueWidth - 1) / kValueWidth);
    std::unique_ptr<QRhiTexture> lookup(rhi.newTexture(QRhiTexture::RGBA8, QSize(256, 1)));
    std::unique_ptr<QRhiSampler> nearest(rhi.newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                                        QRhiSampler::None, QRhiSampler::ClampToEdge,
                                                        QRhiSampler::ClampToEdge));
    std::unique_ptr<QRhiSampler> linear(rhi.newSampler(QRhiSampler::Linear, QRhiSampler::Linear,
                                                       QRhiSampler::None, QRhiSampler::ClampToEdge,
                                                       QRhiSampler::ClampToEdge));
    QVERIFY(lookup->create() && nearest->create() && linear->create());
    // A blue ramp, RGBA8 bytes in memory order R, G, B, A.
    std::vector<uchar> rampBytes(256 * 4);
    for (int i = 0; i < 256; ++i) {
        rampBytes[i * 4 + 0] = uchar(30 + i / 4);
        rampBytes[i * 4 + 1] = uchar(90 + i / 2);
        rampBytes[i * 4 + 2] = uchar(160 + i / 3);
        rampBytes[i * 4 + 3] = 255;
    }

    // Static upload: one frame that carries the whole vertex buffer.
    QRhiResourceUpdateBatch *statics = rhi.nextResourceUpdateBatch();
    statics->uploadStaticBuffer(vertices.get(), mesh.vertices.data());
    statics->uploadTexture(
        lookup.get(), QRhiTextureUploadEntry(0, 0,
                                             QRhiTextureSubresourceUploadDescription(
                                                 rampBytes.data(), quint32(rampBytes.size()))));
    const Timed staticFrame =
        timedFrame(rhi, [&](QRhiCommandBuffer *commands) { commands->resourceUpdate(statics); });

    // Views: the whole mesh in plan; about 1M cells in plan; the whole mesh tilted.
    const double cx = kX0 + kSide * kSpacing * 0.5, cy = kY0 + kSide * kSpacing * 0.5;
    const double aspect = double(target.size.width()) / target.size.height();
    const DMat correction = fromQt(rhi.clipSpaceCorrMatrix());
    struct View {
        QString name;
        DMat viewProjection;
        bool plan;
        double halfWidth, halfHeight;
    };
    std::vector<View> views;
    {
        const double eye[3] = {cx, cy, 1000.0}, at[3] = {cx, cy, 0.0}, up[3] = {0.0, 1.0, 0.0};
        const double hh6 = kSide * kSpacing * 0.5 * 1.02;
        views.push_back({QStringLiteral("plan6M"),
                         correction * ortho(hh6 * aspect, hh6, 1.0, 2000.0) * lookAt(eye, at, up),
                         true, hh6 * aspect, hh6});
        // About 1M of the 6M cells: 2/12 of the area, 2 m squares hold 2 cells.
        const double hh1 = std::sqrt(1.0e6 / 2.0 * kSpacing * kSpacing / aspect) * 0.5;
        views.push_back({QStringLiteral("plan1M"),
                         correction * ortho(hh1 * aspect, hh1, 1.0, 2000.0) * lookAt(eye, at, up),
                         true, hh1 * aspect, hh1});
        const double range = 3000.0, tilt = 60.0 * kDegree;
        const double tiltedEye[3] = {cx, cy - range * std::sin(tilt),
                                     10.0 + range * std::cos(tilt)};
        const double zUp[3] = {0.0, 0.0, 1.0}, center[3] = {cx, cy, 10.0};
        views.push_back(
            {QStringLiteral("tilted6M"),
             correction * perspective(kFieldOfView, aspect, range / 1000.0, range * 10.0) *
                 lookAt(tiltedEye, center, zUp),
             false, 0.0, 0.0});
    }

    const auto chunkMatrices = [&](const View &view, std::vector<int> &drawn) {
        drawn.clear();
        QRhiResourceUpdateBatch *updates = rhi.nextResourceUpdateBatch();
        for (int k = 0; k < int(mesh.chunks.size()); ++k) {
            const Chunk &chunk = mesh.chunks[size_t(k)];
            if (view.plan &&
                (chunk.maxX < cx - view.halfWidth || chunk.minX > cx + view.halfWidth ||
                 chunk.maxY < cy - view.halfHeight || chunk.minY > cy + view.halfHeight))
                continue;
            const QMatrix4x4 mvp = toQt(
                view.viewProjection * translate(chunk.anchor[0], chunk.anchor[1], chunk.anchor[2]));
            updates->updateDynamicBuffer(chunkUniforms.get(), quint32(k) * stride, 64,
                                         mvp.constData());
            drawn.push_back(k);
        }
        return updates;
    };

    QJsonArray variants;
    std::vector<float> values;
    std::vector<qfloat16> halves;
    for (int round = 0; round < 3; ++round) {
        const QList<QRhiTexture::Format> order =
            (round % 2 == 0) ? QList<QRhiTexture::Format>{QRhiTexture::R32F, QRhiTexture::R16F}
                             : QList<QRhiTexture::Format>{QRhiTexture::R16F, QRhiTexture::R32F};
        for (const QRhiTexture::Format format : order) {
            const bool half = format == QRhiTexture::R16F;
            const QString formatName = half ? QStringLiteral("R16F") : QStringLiteral("R32F");
            if (!rhi.isTextureFormatSupported(format)) {
                variants.append(
                    QJsonObject{{QStringLiteral("format"), formatName},
                                {QStringLiteral("round"), round + 1},
                                {QStringLiteral("error"), QStringLiteral("format not supported")}});
                continue;
            }
            const QJsonArray loadBefore = loadAverage();
            std::unique_ptr<QRhiTexture> steps[2] = {
                std::unique_ptr<QRhiTexture>(rhi.newTexture(format, QSize(kValueWidth, rows))),
                std::unique_ptr<QRhiTexture>(rhi.newTexture(format, QSize(kValueWidth, rows)))};
            QVERIFY(steps[0]->create() && steps[1]->create());
            const quint32 stepBytes = quint32(kValueWidth) * quint32(rows) * (half ? 2u : 4u);

            std::unique_ptr<QRhiShaderResourceBindings> bindings[2];
            std::unique_ptr<QRhiGraphicsPipeline> pipeline;
            for (int b = 0; b < 2; ++b) {
                bindings[b].reset(rhi.newShaderResourceBindings());
                bindings[b]->setBindings(
                    {QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                         0, QRhiShaderResourceBinding::VertexStage, chunkUniforms.get(), 64),
                     QRhiShaderResourceBinding::uniformBuffer(
                         1, QRhiShaderResourceBinding::VertexStage, frameUniforms.get()),
                     QRhiShaderResourceBinding::sampledTexture(
                         2, QRhiShaderResourceBinding::VertexStage, steps[b].get(), nearest.get()),
                     QRhiShaderResourceBinding::sampledTexture(
                         3, QRhiShaderResourceBinding::VertexStage, steps[1 - b].get(),
                         nearest.get()),
                     QRhiShaderResourceBinding::sampledTexture(
                         4, QRhiShaderResourceBinding::FragmentStage, lookup.get(), linear.get())});
                QVERIFY(bindings[b]->create());
            }
            pipeline.reset(rhi.newGraphicsPipeline());
            pipeline->setShaderStages({{QRhiShaderStage::Vertex, shader("spike_cells.vert")},
                                       {QRhiShaderStage::Fragment, shader("spike_cells.frag")}});
            QRhiVertexInputLayout layout;
            layout.setBindings({{sizeof(CellVertex)}});
            layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                                  {0, 1, QRhiVertexInputAttribute::UInt, 12}});
            pipeline->setVertexInputLayout(layout);
            pipeline->setShaderResourceBindings(bindings[0].get());
            pipeline->setRenderPassDescriptor(target.pass.get());
            pipeline->setDepthTest(true);
            pipeline->setDepthWrite(true);
            pipeline->setDepthOp(QRhiGraphicsPipeline::Less);
            QVERIFY(pipeline->create());

            const auto upload = [&](QRhiResourceUpdateBatch *updates, QRhiTexture *texture,
                                    int step) {
                fillValues(values, mesh.cells, step);
                QElapsedTimer convert;
                convert.start();
                const void *data = values.data();
                if (half) {
                    halves.resize(values.size());
                    qFloatToFloat16(halves.data(), values.data(), qsizetype(values.size()));
                    data = halves.data();
                }
                const double convertMs = convert.nsecsElapsed() / 1.0e6;
                updates->uploadTexture(
                    texture, QRhiTextureUploadEntry(
                                 0, 0, QRhiTextureSubresourceUploadDescription(data, stepBytes)));
                return convertMs;
            };

            // Both steps' textures filled once, untimed.
            QRhiResourceUpdateBatch *first = rhi.nextResourceUpdateBatch();
            upload(first, steps[0].get(), 0);
            upload(first, steps[1].get(), 1);
            timedFrame(rhi, [&](QRhiCommandBuffer *commands) { commands->resourceUpdate(first); });

            int current = 0;
            std::vector<int> drawn;
            const auto drawCells = [&](QRhiCommandBuffer *commands, const View &view, float blend,
                                       QRhiResourceUpdateBatch *extra) {
                QRhiResourceUpdateBatch *updates = chunkMatrices(view, drawn);
                if (extra) {
                    updates->merge(extra);
                    extra->release();
                }
                const float params[4] = {blend, 0.0f, 1.0f / 0.8f, 0.0f};
                updates->updateDynamicBuffer(frameUniforms.get(), 0, 16, params);
                commands->beginPass(target.target.get(), QColor(18, 32, 46), {1.0f, 0}, updates);
                commands->setGraphicsPipeline(pipeline.get());
                commands->setViewport(
                    {0, 0, float(target.size.width()), float(target.size.height())});
                for (const int k : drawn) {
                    const Chunk &chunk = mesh.chunks[size_t(k)];
                    const QRhiCommandBuffer::DynamicOffset offset(0, quint32(k) * stride);
                    commands->setShaderResources(bindings[current].get(), 1, &offset);
                    const QRhiCommandBuffer::VertexInput input(
                        vertices.get(), chunk.firstVertex * quint32(sizeof(CellVertex)));
                    commands->setVertexInput(0, 1, &input);
                    commands->draw(chunk.vertexCount);
                }
                commands->endPass();
            };

            QJsonObject viewResults;
            for (const View &view : views) {
                std::vector<Timed> frames;
                for (int f = 0; f < 13; ++f) {
                    const Timed t = timedFrame(rhi, [&](QRhiCommandBuffer *commands) {
                        drawCells(commands, view, float(f % 10) / 10.0f, nullptr);
                    });
                    if (f >= 3)
                        frames.push_back(t);
                }
                QJsonObject entry = summarize(frames);
                entry.insert(QStringLiteral("chunksDrawn"), int(drawn.size()));
                qint64 cellsDrawn = 0;
                for (const int k : drawn)
                    cellsDrawn += mesh.chunks[size_t(k)].vertexCount / 3;
                entry.insert(QStringLiteral("cellsInDrawnChunks"), double(cellsDrawn));
                viewResults.insert(view.name, entry);
                if (round == 0) {
                    QRhiReadbackResult readback;
                    timedFrame(rhi, [&](QRhiCommandBuffer *commands) {
                        drawCells(commands, view, 0.5f, nullptr);
                        QRhiResourceUpdateBatch *read = rhi.nextResourceUpdateBatch();
                        read->readBackTexture({target.color.get()}, &readback);
                        commands->resourceUpdate(read);
                    });
                    fromReadback(readback, rhi.isYUpInFramebuffer())
                        .save(outputDir(QStringLiteral("cells/png")) +
                              QStringLiteral("/%1-%2-%3.png").arg(backend, view.name, formatName));
                }
            }

            // Steps: a new step's values into the older texture, then the frame after it.
            std::vector<Timed> stepFrames;
            std::vector<double> convertMs;
            for (int s = 0; s < 8; ++s) {
                QRhiResourceUpdateBatch *stepUpload = rhi.nextResourceUpdateBatch();
                convertMs.push_back(upload(stepUpload, steps[current].get(), 2 + s));
                current = 1 - current;
                const Timed t = timedFrame(rhi, [&](QRhiCommandBuffer *commands) {
                    drawCells(commands, views[0], 0.0f, stepUpload);
                });
                if (s >= 2)
                    stepFrames.push_back(t);
            }
            QJsonObject stepEntry = summarize(stepFrames);
            stepEntry.insert(QStringLiteral("bytesPerStep"), double(stepBytes));
            stepEntry.insert(QStringLiteral("hostConvertMedianMs"), median(convertMs));
            stepEntry.insert(QStringLiteral("view"), views[0].name);

            const qint64 resourceBytes = vertexBytes + 2 * qint64(stepBytes) + 256 * 4 +
                                         target.bytes + qint64(stride) * qint64(mesh.chunks.size());
            variants.append(
                QJsonObject{{QStringLiteral("format"), formatName},
                            {QStringLiteral("round"), round + 1},
                            {QStringLiteral("loadBefore"), loadBefore},
                            {QStringLiteral("loadAfter"), loadAverage()},
                            {QStringLiteral("views"), viewResults},
                            {QStringLiteral("stepPlusFrame"), stepEntry},
                            {QStringLiteral("resourceBytes"), double(resourceBytes)},
                            {QStringLiteral("footprintBytes"), double(footprintBytes())}});
        }
    }

    report(QStringLiteral("cells"), QStringLiteral("cells-") + backend,
           {{QStringLiteral("backend"), backend},
            {QStringLiteral("rhi"), describe(rhi)},
            {QStringLiteral("cells"), double(mesh.cells)},
            {QStringLiteral("vertices"), double(mesh.vertices.size())},
            {QStringLiteral("chunks"), int(mesh.chunks.size())},
            {QStringLiteral("vertexBytes"), double(vertexBytes)},
            {QStringLiteral("buildMs"), buildMs},
            {QStringLiteral("staticUploadFrame"),
             QJsonObject{{QStringLiteral("wallMs"), staticFrame.wallMs},
                         {QStringLiteral("gpuMs"), staticFrame.gpuMs}}},
            {QStringLiteral("target"), QStringLiteral("1920x1080 RGBA8 + depth")},
            {QStringLiteral("footprintBeforeDeviceBytes"), double(footprintBefore)},
            {QStringLiteral("variants"), variants}});
}

void TestSpikeGlobe3D::particles1M()
{
    const QString backend = spikeBackend();
    Device device = open(backend, QRhi::EnableTimestamps);
    QVERIFY2(device.rhi, qPrintable(device.label));
    QRhi &rhi = *device.rhi;
    QVERIFY2(rhi.isFeatureSupported(QRhi::Instancing), "streaks need instancing");
    const bool compute = rhi.isFeatureSupported(QRhi::Compute);

    std::vector<Particle> particles(kParticles);
    std::mt19937 random(20261206u);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    for (Particle &p : particles) {
        const float r = float(kParticleRadius) * std::sqrt(unit(random));
        const float a = 6.2831853f * unit(random);
        p.x = r * std::cos(a);
        p.y = r * std::sin(a);
        p.vx = -kOmega * p.y;
        p.vy = kOmega * p.x;
    }
    const quint32 bytes = quint32(particles.size() * sizeof(Particle));

    Target target;
    QVERIFY(target.create(rhi, QSize(1920, 1080), false));
    std::unique_ptr<QRhiBuffer> gpuParticles;
    if (compute) {
        gpuParticles.reset(rhi.newBuffer(
            QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer | QRhiBuffer::StorageBuffer, bytes));
        QVERIFY(gpuParticles->create());
    }
    std::unique_ptr<QRhiBuffer> cpuParticles(
        rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, bytes));
    std::unique_ptr<QRhiBuffer> drawUniforms(
        rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 80));
    std::unique_ptr<QRhiBuffer> advectUniforms(
        rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 16));
    QVERIFY(cpuParticles->create() && drawUniforms->create() && advectUniforms->create());

    std::unique_ptr<QRhiShaderResourceBindings> drawBindings(rhi.newShaderResourceBindings());
    drawBindings->setBindings({QRhiShaderResourceBinding::uniformBuffer(
        0, QRhiShaderResourceBinding::VertexStage, drawUniforms.get())});
    QVERIFY(drawBindings->create());
    std::unique_ptr<QRhiGraphicsPipeline> streaks(rhi.newGraphicsPipeline());
    streaks->setShaderStages({{QRhiShaderStage::Vertex, shader("spike_streak.vert")},
                              {QRhiShaderStage::Fragment, shader("spike_streak.frag")}});
    QRhiVertexInputLayout layout;
    layout.setBindings({{sizeof(Particle), QRhiVertexInputBinding::PerInstance}});
    layout.setAttributes(
        {{0, 0, QRhiVertexInputAttribute::Float2, 0}, {0, 1, QRhiVertexInputAttribute::Float2, 8}});
    streaks->setVertexInputLayout(layout);
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    streaks->setTargetBlends({blend});
    streaks->setShaderResourceBindings(drawBindings.get());
    streaks->setRenderPassDescriptor(target.pass.get());
    QVERIFY(streaks->create());

    std::unique_ptr<QRhiShaderResourceBindings> advectBindings;
    std::unique_ptr<QRhiComputePipeline> advect;
    if (compute) {
        advectBindings.reset(rhi.newShaderResourceBindings());
        advectBindings->setBindings(
            {QRhiShaderResourceBinding::bufferLoadStore(0, QRhiShaderResourceBinding::ComputeStage,
                                                        gpuParticles.get()),
             QRhiShaderResourceBinding::uniformBuffer(1, QRhiShaderResourceBinding::ComputeStage,
                                                      advectUniforms.get())});
        QVERIFY(advectBindings->create());
        advect.reset(rhi.newComputePipeline());
        advect->setShaderStage({QRhiShaderStage::Compute, shader("spike_advect.comp")});
        advect->setShaderResourceBindings(advectBindings.get());
        QVERIFY(advect->create());
    }

    // Plan view over the particle disk.
    const double aspect = double(target.size.width()) / target.size.height();
    const double eye[3] = {0.0, 0.0, 1000.0}, at[3] = {0.0, 0.0, 0.0}, up[3] = {0.0, 1.0, 0.0};
    const QMatrix4x4 mvp =
        toQt(fromQt(rhi.clipSpaceCorrMatrix()) *
             ortho(kParticleRadius * 1.07 * aspect, kParticleRadius * 1.07, 1.0, 2000.0) *
             lookAt(eye, at, up));
    const float drawParams[4] = {60.0f, 1.5f, float(target.size.width()),
                                 float(target.size.height())};
    const float dt = 1.0f;
    const float advectParams[4] = {dt, kOmega, float(kParticles), 0.0f};

    QRhiResourceUpdateBatch *initial = rhi.nextResourceUpdateBatch();
    if (compute)
        initial->uploadStaticBuffer(gpuParticles.get(), particles.data());
    initial->updateDynamicBuffer(drawUniforms.get(), 0, 64, mvp.constData());
    initial->updateDynamicBuffer(drawUniforms.get(), 64, 16, drawParams);
    initial->updateDynamicBuffer(advectUniforms.get(), 0, 16, advectParams);
    timedFrame(rhi, [&](QRhiCommandBuffer *commands) { commands->resourceUpdate(initial); });

    const auto drawStreaks = [&](QRhiCommandBuffer *commands, QRhiBuffer *instances,
                                 QRhiResourceUpdateBatch *updates) {
        commands->beginPass(target.target.get(), QColor(10, 20, 30), {1.0f, 0}, updates);
        commands->setGraphicsPipeline(streaks.get());
        commands->setViewport({0, 0, float(target.size.width()), float(target.size.height())});
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput input(instances, 0);
        commands->setVertexInput(0, 1, &input);
        commands->draw(6, quint32(kParticles));
        commands->endPass();
    };

    enum class Mode { ComputeAndDraw, DrawOnly, CpuAndUpload };
    QJsonArray rounds;
    for (int round = 0; round < 3; ++round) {
        QList<Mode> modes = {Mode::CpuAndUpload, Mode::DrawOnly};
        if (compute)
            modes.prepend(Mode::ComputeAndDraw);
        if (round % 2 == 1)
            std::reverse(modes.begin(), modes.end());
        QJsonObject entry{{QStringLiteral("round"), round + 1},
                          {QStringLiteral("loadBefore"), loadAverage()}};
        for (const Mode mode : modes) {
            std::vector<Timed> frames;
            std::vector<double> cpuMs;
            for (int f = 0; f < 13; ++f) {
                Timed t;
                if (mode == Mode::ComputeAndDraw) {
                    t = timedFrame(rhi, [&](QRhiCommandBuffer *commands) {
                        commands->beginComputePass();
                        commands->setComputePipeline(advect.get());
                        commands->setShaderResources(advectBindings.get());
                        commands->dispatch((kParticles + 255) / 256, 1, 1);
                        commands->endComputePass();
                        drawStreaks(commands, gpuParticles.get(), nullptr);
                    });
                } else if (mode == Mode::DrawOnly) {
                    t = timedFrame(rhi, [&](QRhiCommandBuffer *commands) {
                        drawStreaks(commands, compute ? gpuParticles.get() : cpuParticles.get(),
                                    nullptr);
                    });
                } else {
                    QElapsedTimer cpu;
                    cpu.start();
                    advectOnCpu(particles, dt);
                    const double advectMs = cpu.nsecsElapsed() / 1.0e6;
                    QRhiResourceUpdateBatch *updates = rhi.nextResourceUpdateBatch();
                    updates->updateDynamicBuffer(cpuParticles.get(), 0, bytes, particles.data());
                    t = timedFrame(rhi, [&](QRhiCommandBuffer *commands) {
                        drawStreaks(commands, cpuParticles.get(), updates);
                    });
                    if (f >= 3)
                        cpuMs.push_back(advectMs);
                }
                if (f >= 3)
                    frames.push_back(t);
            }
            QJsonObject result = summarize(frames);
            if (!cpuMs.empty())
                result.insert(QStringLiteral("cpuAdvectMedianMs"), median(cpuMs));
            const QString modeName = mode == Mode::ComputeAndDraw ? QStringLiteral("computeAndDraw")
                                     : mode == Mode::DrawOnly
                                         ? QStringLiteral("drawOnly")
                                         : QStringLiteral("cpuAdvectAndUpload");
            entry.insert(modeName, result);
            if (round == 0) {
                QRhiReadbackResult readback;
                timedFrame(rhi, [&](QRhiCommandBuffer *commands) {
                    drawStreaks(commands,
                                mode == Mode::CpuAndUpload || !compute ? cpuParticles.get()
                                                                       : gpuParticles.get(),
                                nullptr);
                    QRhiResourceUpdateBatch *read = rhi.nextResourceUpdateBatch();
                    read->readBackTexture({target.color.get()}, &readback);
                    commands->resourceUpdate(read);
                });
                fromReadback(readback, rhi.isYUpInFramebuffer())
                    .save(outputDir(QStringLiteral("particles/png")) +
                          QStringLiteral("/%1-%2.png").arg(backend, modeName));
            }
        }
        entry.insert(QStringLiteral("loadAfter"), loadAverage());
        rounds.append(entry);
    }

    report(QStringLiteral("particles"), QStringLiteral("particles-") + backend,
           {{QStringLiteral("backend"), backend},
            {QStringLiteral("rhi"), describe(rhi)},
            {QStringLiteral("particles"), kParticles},
            {QStringLiteral("bytesPerParticle"), int(sizeof(Particle))},
            {QStringLiteral("instanceBytes"), double(bytes)},
            {QStringLiteral("compute"), compute},
            {QStringLiteral("target"), QStringLiteral("1920x1080 RGBA8")},
            {QStringLiteral("streak"),
             QStringLiteral("6 vertices per instance, 1.5 px wide, 60 s tail")},
            {QStringLiteral("rounds"), rounds}});
}

int main(int argc, char *argv[])
{
    // As src/main.cpp: the scene graph's backend before the application exists (here the
    // measured one), the basic render loop, and the 6x multisample default surface format.
    // opengl-default keeps the application's format (no version: 2.1 on macOS); opengl asks
    // for the 4.1 core context a globe on OpenGL would need.
    const QString backend = spikeBackend();
    const bool gl = backend.startsWith(QLatin1String("opengl"));
    if (!qEnvironmentVariableIsSet("QSG_RHI_BACKEND"))
        qputenv("QSG_RHI_BACKEND", gl ? "opengl" : "metal");
    if (!qEnvironmentVariableIsSet("QSG_RENDER_LOOP"))
        qputenv("QSG_RENDER_LOOP", "basic");
    QSurfaceFormat format = QSurfaceFormat::defaultFormat();
    format.setSamples(6);
    if (backend == QLatin1String("opengl")) {
        format.setVersion(4, 1);
        format.setProfile(QSurfaceFormat::CoreProfile);
    }
    QSurfaceFormat::setDefaultFormat(format);

    QApplication application(argc, argv);
    TestSpikeGlobe3D test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_spike_globe3d.moc"
