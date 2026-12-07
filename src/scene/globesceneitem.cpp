/**
 * @file      globesceneitem.cpp
 * @brief     The 3D scene's item in the Qt Quick scene graph: a QQuickRhiItem that runs GlobeRenderer.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/globesceneitem.h"

#include "scene/basemaptilesource.h"
#include "scene/networkpass.h"
#include "scene/scenecameramodel.h"
#include "scene/terraintilesource.h"

#include <QLoggingCategory>
#include <QQuickWindow>

#include <rhi/qrhi.h>

#include <memory>

namespace openswmmvis::scene
{

namespace
{

Q_LOGGING_CATEGORY(lcRenderPerf, "openswmm.render.perf")

/*! \brief Plan section 4.6: every pass reports ms and uploaded bytes under OPENSWMM_RENDER_PERF=1. */
bool renderPerf()
{
    static const bool on = qEnvironmentVariableIntValue("OPENSWMM_RENDER_PERF") != 0;
    return on;
}

} // namespace

/*!
 * \class GlobeItemRenderer
 * \brief The render-thread half of GlobeSceneItem: its target and its GlobeRenderer.
 */
class GlobeItemRenderer : public QQuickRhiItemRenderer
{
public:
    GlobeItemRenderer()
    {
        auto pass = std::make_unique<NetworkPass>();
        m_network = pass.get();
        m_renderer.addPass(std::move(pass));
    }

    void initialize(QRhiCommandBuffer *) override
    {
        if (rhi() != m_rhi) {
            m_target.reset();
            m_descriptor.reset();
            m_depth.reset();
            m_depthBuffer.reset();
            m_renderer.release();
            m_rhi = rhi();
            m_color = nullptr;
        }
    }

    void synchronize(QQuickRhiItem *rhiItem) override
    {
        auto *item = static_cast<GlobeSceneItem *>(rhiItem);
        if (m_rendered) {
            item->m_stats = m_renderer.stats();
            ++item->m_frames;
            QMetaObject::invokeMethod(item, &GlobeSceneItem::frameRendered, Qt::QueuedConnection);
            m_rendered = false;
        }
        m_renderer.setImageProvider(item->m_source.data());
        m_renderer.setHeightProvider(item->m_heightSource.data());
        m_network->setNetwork(item->m_network);
        m_network->setSelection(item->m_selection);
        m_valid = false;
        const SceneCameraModel *camera = item->m_camera.data();
        if (!camera || !camera->frame())
            return;
        m_input.view = camera->view();
        m_input.globe = camera->frame()->isGlobe();
        m_input.eyeAltitude = camera->eyeAltitude();
        m_input.range = camera->range();
        m_input.target = camera->target();
        m_input.zenith = camera->frame()->upAt(m_input.view.eye);
        m_input.devicePixelRatio =
            item->window() ? item->window()->effectiveDevicePixelRatio() : 1.0;
        m_input.gridStep = item->m_gridStep;
        m_input.exaggeration = item->m_display.exaggeration;
        m_input.baseHeight = item->m_baseHeight;
        m_input.hillshade = item->m_display.hillshade;
        m_input.elevationTint = item->m_display.elevationTint;
        m_input.opacity = item->m_display.opacity;
        m_valid = true;
    }

    void render(QRhiCommandBuffer *commands) override
    {
        QRhiTexture *color = colorTexture();
        if (!m_valid || !m_rhi || !color || !ensureTarget(color))
            return;
        if (m_renderer.render(m_rhi, commands, m_target.get(), m_input)) {
            m_rendered = true;
            const GlobeRenderer::Stats &s = m_renderer.stats();
            if (renderPerf())
                qCInfo(lcRenderPerf).nospace()
                    << "globe frame: record " << s.recordMs << " ms, gpu " << s.gpuMs
                    << " ms, uploads " << s.uploads << " (" << s.uploadBytes << " B), tiles "
                    << s.tilesSelected << " (own " << s.tilesOwnImage << ", ancestor "
                    << s.tilesAncestor << ", bare " << s.tilesBare << ")"
                    << (s.pending ? ", pending" : "");
            if (s.pending)
                update();
        }
    }

private:
    bool ensureTarget(QRhiTexture *color)
    {
        if (m_target && color == m_color && color->pixelSize() == m_size)
            return true;
        m_target.reset();
        m_descriptor.reset();
        m_depth.reset();
        m_depthBuffer.reset();
        m_color = color;
        m_size = color->pixelSize();
        QRhiTextureRenderTargetDescription description{QRhiColorAttachment(color)};
        if (m_rhi->isTextureFormatSupported(QRhiTexture::D32F)) {
            m_depth.reset(
                m_rhi->newTexture(QRhiTexture::D32F, m_size, 1, QRhiTexture::RenderTarget));
            if (!m_depth->create())
                return false;
            description.setDepthTexture(m_depth.get());
        } else {
            m_depthBuffer.reset(m_rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, m_size, 1));
            if (!m_depthBuffer->create())
                return false;
            description.setDepthStencilBuffer(m_depthBuffer.get());
        }
        m_target.reset(m_rhi->newTextureRenderTarget(description));
        m_descriptor.reset(m_target->newCompatibleRenderPassDescriptor());
        m_target->setRenderPassDescriptor(m_descriptor.get());
        return m_target->create();
    }

    QRhi *m_rhi = nullptr;
    QRhiTexture *m_color = nullptr;
    QSize m_size;
    std::unique_ptr<QRhiTexture> m_depth;
    std::unique_ptr<QRhiRenderBuffer> m_depthBuffer;
    std::unique_ptr<QRhiTextureRenderTarget> m_target;
    std::unique_ptr<QRhiRenderPassDescriptor> m_descriptor;
    GlobeRenderer m_renderer;
    NetworkPass *m_network = nullptr; ///< Owned by m_renderer.
    GlobeRenderer::FrameInput m_input;
    bool m_valid = false;
    bool m_rendered = false;
};

GlobeSceneItem::GlobeSceneItem(QQuickItem *parent) : QQuickRhiItem(parent)
{
    setAutoRenderTarget(false);
}

GlobeSceneItem::~GlobeSceneItem() = default;

void GlobeSceneItem::setCamera(SceneCameraModel *camera)
{
    if (camera == m_camera)
        return;
    disconnect(m_cameraConnection);
    m_camera = camera;
    if (camera)
        m_cameraConnection = connect(camera, &SceneCameraModel::changed, this, &QQuickItem::update);
    update();
}

void GlobeSceneItem::setImageSource(BasemapTileSource *source)
{
    if (source == m_source)
        return;
    disconnect(m_sourceConnection);
    m_source = source;
    if (source)
        m_sourceConnection =
            connect(source, &BasemapTileSource::tileReady, this, &QQuickItem::update);
    update();
}

void GlobeSceneItem::setHeightSource(TerrainTileSource *source)
{
    if (source == m_heightSource)
        return;
    disconnect(m_heightConnection);
    m_heightSource = source;
    if (source)
        m_heightConnection =
            connect(source, &TerrainTileSource::tileReady, this, &QQuickItem::update);
    update();
}

void GlobeSceneItem::setDisplay(const TerrainDisplayModel::Display &display, double baseHeight)
{
    if (display == m_display && baseHeight == m_baseHeight)
        return;
    m_display = display;
    m_baseHeight = baseHeight;
    update();
}

void GlobeSceneItem::setGridStep(double step)
{
    if (step == m_gridStep)
        return;
    m_gridStep = step;
    update();
}

void GlobeSceneItem::setNetwork(std::shared_ptr<const NetworkSnapshot> network)
{
    if (network == m_network)
        return;
    m_network = std::move(network);
    update();
}

void GlobeSceneItem::setSelection(std::shared_ptr<const SelectionSnapshot> selection)
{
    if (selection == m_selection)
        return;
    m_selection = std::move(selection);
    update();
}

QQuickRhiItemRenderer *GlobeSceneItem::createRenderer()
{
    return new GlobeItemRenderer;
}

} // namespace openswmmvis::scene
