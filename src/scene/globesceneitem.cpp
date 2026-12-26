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
#include "scene/extrusionpass.h"
#include "scene/meshpass.h"
#include "scene/networkpass.h"
#include "scene/surchargepass.h"
#include "scene/scenecameramodel.h"
#include "scene/terraintilesource.h"
#include "scene/meshoverlaypass.h"
#include "scene/particlepass.h"
#include "scene/waterpass.h"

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
        // P5.3: the mesh before the network, so the network's layer composites over its cells.
        auto mesh = std::make_unique<MeshPass>();
        m_mesh = mesh.get();
        m_renderer.addPass(std::move(mesh));
        // Owner 2026-12-12: the imagery above the mesh in the layer tree is painted right after
        // this pass's cells.
        m_renderer.setOverImageryAnchor(m_mesh);
        // Owner 2026-12-10 (W): the subcatchments painted onto the ground (the terrain, the
        // cells at their bed, the plane), over the cells, under the water and the network.
        auto catchments = std::make_unique<MeshPass>();
        catchments->setEdgeFade(false); // a polygon's slab triangle can be thin; its ring is not
        m_catchments = catchments.get();
        m_renderer.addPass(std::move(catchments));
        // P5.7d: the water over the cells, under the network.
        auto water = std::make_unique<WaterPass>();
        m_water = water.get();
        m_renderer.addPass(std::move(water));
        // P5.8: what lies on the mesh, over the water, under the network.
        auto overlay = std::make_unique<MeshOverlayPass>();
        m_overlay = overlay.get();
        m_renderer.addPass(std::move(overlay));
        // Particle Tracer (2026-12-09): the trace layers' particles on the water or the terrain.
        auto particles = std::make_unique<ParticlePass>();
        m_particles = particles.get();
        m_renderer.addPass(std::move(particles));
        // Owner 2026-12-09: the subcatchments' prisms on the terrain, under the network.
        auto extrusion = std::make_unique<ExtrusionPass>();
        m_extrusion = extrusion.get();
        m_renderer.addPass(std::move(extrusion));
        // P4.6d (R14): the GIS layers' lines and points, over the drape and the prisms, under the
        // model's network.
        auto vectors = std::make_unique<NetworkPass>();
        m_vectors = vectors.get();
        m_renderer.addPass(std::move(vectors));
        auto pass = std::make_unique<NetworkPass>();
        m_network = pass.get();
        m_renderer.addPass(std::move(pass));
        // R40: the surcharge cones stand on the network's nodes, over everything.
        auto surcharge = std::make_unique<SurchargePass>();
        m_surcharge = surcharge.get();
        m_renderer.addPass(std::move(surcharge));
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
            // Scalability S0 (2026-12-10): which adapter draws the 3D view. A software adapter
            // (a remote desktop, a virtual machine, a missing driver) is slow whatever the scene.
            if (m_rhi) {
                const QRhiDriverInfo info = m_rhi->driverInfo();
                if (info.deviceType == QRhiDriverInfo::CpuDevice)
                    qCWarning(lcRenderPerf).nospace()
                        << "3D view: software graphics adapter \"" << info.deviceName.constData()
                        << "\" (" << m_rhi->backendName() << "); rendering will be slow";
                else if (renderPerf())
                    qCInfo(lcRenderPerf).nospace()
                        << "globe adapter: \"" << info.deviceName.constData() << "\", type "
                        << int(info.deviceType) << " (1 integrated, 2 discrete, 5 cpu), backend "
                        << m_rhi->backendName() << ", max texture "
                        << m_rhi->resourceLimit(QRhi::TextureSizeMax);
            }
        }
    }

    void synchronize(QQuickRhiItem *rhiItem) override
    {
        auto *item = static_cast<GlobeSceneItem *>(rhiItem);
        if (m_rendered) {
            item->m_stats = m_renderer.stats();
            // C-6 M2 (2026-12-25): what the passes held on the GPU in that frame, for the view.
            item->m_uploads.locatorWhole = m_mesh->stats().locatorRevision;
            item->m_uploads.locatorHeld = m_mesh->locator() ? m_mesh->locator()->revision : 0;
            item->m_uploads.locatorWantsFull = m_mesh->stats().locatorWantsFull;
            item->m_uploads.waterWhole = m_water->stats().geometryRevision;
            item->m_uploads.waterHeld = m_water->water() ? m_water->water()->revision : 0;
            item->m_uploads.waterWantsFull = m_water->stats().wantsFull;
            ++item->m_frames;
            QMetaObject::invokeMethod(item, &GlobeSceneItem::frameRendered, Qt::QueuedConnection);
            m_rendered = false;
        }
        m_renderer.setImageProvider(item->m_source.data());
        m_renderer.setHeightProvider(item->m_heightSource.data());
        m_vectors->setNetwork(item->m_vectors);
        m_network->setNetwork(item->m_network);
        m_network->setSelection(item->m_selection);
        m_network->setResultColors(item->m_resultColors);
        m_network->setFullness(item->m_fullness);
        m_extrusion->setGeometry(item->m_extrusion);
        m_extrusion->setValues(item->m_extrusionValues);
        m_surcharge->setSurcharge(item->m_surcharge);
        m_mesh->setMesh(item->m_mesh);
        m_mesh->setColors(item->m_meshColors);
        // P5.5: the edges the snapshot's topmost edge row draws; none without colors.
        m_mesh->setEdgeStyle(item->m_meshColors ? item->m_meshColors->edgeWidth : 0.0,
                             item->m_meshColors ? item->m_meshColors->edgeColor : QColor());
        m_mesh->setSelection(item->m_meshSelection);
        m_mesh->setFields(item->m_meshFields);
        m_mesh->setValues(item->m_meshValues);             // S3
        m_mesh->setLocator(item->m_meshLocator);           // S2
        m_mesh->setLocatorBands(item->m_meshLocatorBands); // S2
        m_catchments->setMesh(item->m_catchments);
        m_catchments->setColors(item->m_catchmentColors);
        m_catchments->setEdgeStyle(
            item->m_catchmentColors ? item->m_catchmentColors->edgeWidth : 0.0,
            item->m_catchmentColors ? item->m_catchmentColors->edgeColor : QColor());
        m_water->setWater(item->m_water);
        m_water->setLevels(item->m_waterLevels);
        m_water->setLook(item->m_waterLook);
        m_water->setTime(item->m_waterTime);
        m_water->setTable(item->m_groundwaterTable);
        m_water->setTableLook(item->m_groundwaterTableLook);
        m_overlay->setVertices(item->m_meshVertices);
        m_overlay->setArrows(item->m_meshArrows);
        m_overlay->setStreaks(item->m_meshStreaks);
        m_particles->setParticles(item->m_particles);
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
        m_input.worldBasemap = item->m_display.worldBasemap;
        m_input.surfaceColor = item->m_display.surfaceColor;
        m_input.sunAzimuth = item->m_lighting.sunAzimuth;
        m_input.sunAltitude = item->m_lighting.sunAltitude;
        m_input.shadingStrength = item->m_lighting.shadingStrength;
        m_input.sunBrightness = item->m_lighting.brightness;
        m_input.meshBedGround = item->m_meshBedGround;
        m_input.meshBedTop = item->m_meshBedTop;
        m_input.imageryOverMesh = item->m_imageryOverMesh;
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
                    << (s.groundDecal ? ", imagery on the mesh bed" : "")
                    << (s.pending ? ", pending" : "")
                    << (m_mesh->stats().uploadsPending
                            ? (m_mesh->stats().locatorBytes > 0 ? ", locator uploading"
                               : m_mesh->stats().cellBytes > 0  ? ", cells uploading"
                                                                : ", values uploading")
                            : "")
                    << (m_water->stats().uploadsPending ? ", water uploading" : "");
            // S3: a step's values go up over frames: the next frame is asked for until whole.
            // Long frames Step 2 (2026-12-20): the locator's tables and the water likewise.
            if (s.pending || m_mesh->stats().uploadsPending || m_water->stats().uploadsPending)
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
            m_depth.reset(GlobeRenderer::newFrameDepth(m_rhi, m_size)); // the decal's format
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
    MeshPass *m_mesh = nullptr;           ///< Owned by m_renderer (P5.3).
    WaterPass *m_water = nullptr;         ///< Owned by m_renderer (P5.7d).
    MeshOverlayPass *m_overlay = nullptr; ///< Owned by m_renderer (P5.8).
    ParticlePass *m_particles = nullptr;  ///< Owned by m_renderer (Particle Tracer).
    ExtrusionPass *m_extrusion = nullptr; ///< Owned by m_renderer (owner 2026-12-09).
    MeshPass *m_catchments = nullptr;     ///< Owned by m_renderer (owner 2026-12-10, W).
    NetworkPass *m_vectors = nullptr;     ///< P4.6d, owned by m_renderer.
    NetworkPass *m_network = nullptr; ///< Owned by m_renderer.
    SurchargePass *m_surcharge = nullptr; ///< R40, owned by m_renderer.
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

void GlobeSceneItem::setMeshBedGround(bool on, double top)
{
    if (on == m_meshBedGround && top == m_meshBedTop)
        return;
    m_meshBedGround = on;
    m_meshBedTop = top;
    update();
}

void GlobeSceneItem::setImageryOverMesh(bool on)
{
    if (on == m_imageryOverMesh)
        return;
    m_imageryOverMesh = on;
    update();
}

void GlobeSceneItem::setLighting(const Lighting &lighting)
{
    if (lighting == m_lighting)
        return;
    m_lighting = lighting;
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

void GlobeSceneItem::setVectors(std::shared_ptr<const NetworkSnapshot> vectors)
{
    if (vectors == m_vectors)
        return;
    m_vectors = std::move(vectors);
    update();
}

void GlobeSceneItem::setSelection(std::shared_ptr<const SelectionSnapshot> selection)
{
    if (selection == m_selection)
        return;
    m_selection = std::move(selection);
    update();
}

void GlobeSceneItem::setResultColors(std::shared_ptr<const ResultColorsSnapshot> colors)
{
    if (colors == m_resultColors)
        return;
    m_resultColors = std::move(colors);
    update();
}

void GlobeSceneItem::setSurcharge(std::shared_ptr<const SurchargeSnapshot> surcharge)
{
    if (surcharge == m_surcharge)
        return;
    m_surcharge = std::move(surcharge);
    update();
}

void GlobeSceneItem::setFullness(std::shared_ptr<const PipeFullnessSnapshot> fullness)
{
    if (fullness == m_fullness)
        return;
    m_fullness = std::move(fullness);
    update();
}

void GlobeSceneItem::setExtrusion(std::shared_ptr<const ExtrusionSnapshot> extrusion)
{
    if (extrusion == m_extrusion)
        return;
    m_extrusion = std::move(extrusion);
    update();
}

void GlobeSceneItem::setExtrusionValues(std::shared_ptr<const ExtrusionValuesSnapshot> values)
{
    if (values == m_extrusionValues)
        return;
    m_extrusionValues = std::move(values);
    update();
}

void GlobeSceneItem::setCatchments(std::shared_ptr<const MeshSnapshot> catchments)
{
    if (catchments == m_catchments)
        return;
    m_catchments = std::move(catchments);
    update();
}

void GlobeSceneItem::setCatchmentColors(std::shared_ptr<const MeshColorsSnapshot> colors)
{
    if (colors == m_catchmentColors)
        return;
    m_catchmentColors = std::move(colors);
    update();
}

void GlobeSceneItem::setMesh(std::shared_ptr<const MeshSnapshot> mesh)
{
    if (mesh == m_mesh)
        return;
    m_mesh = std::move(mesh);
    update();
}

void GlobeSceneItem::setMeshColors(std::shared_ptr<const MeshColorsSnapshot> colors)
{
    if (colors == m_meshColors)
        return;
    m_meshColors = std::move(colors);
    update();
}

void GlobeSceneItem::setMeshSelection(std::shared_ptr<const MeshSelectionSnapshot> selection)
{
    if (selection == m_meshSelection)
        return;
    m_meshSelection = std::move(selection);
    update();
}

void GlobeSceneItem::setMeshLocator(std::shared_ptr<const MeshLocatorSnapshot> locator)
{
    if (locator == m_meshLocator)
        return;
    m_meshLocator = std::move(locator);
    update();
}

void GlobeSceneItem::setMeshLocatorBands(std::shared_ptr<const MeshLocatorBands> bands)
{
    if (bands == m_meshLocatorBands)
        return;
    m_meshLocatorBands = std::move(bands);
    update();
}

void GlobeSceneItem::setMeshFields(std::shared_ptr<const MeshFieldsSnapshot> fields)
{
    if (fields == m_meshFields)
        return;
    m_meshFields = std::move(fields);
    update();
}

void GlobeSceneItem::setMeshValues(std::shared_ptr<const MeshValuesSnapshot> values)
{
    if (values == m_meshValues)
        return;
    m_meshValues = std::move(values);
    update();
}

void GlobeSceneItem::setMeshVertices(std::shared_ptr<const MeshVerticesSnapshot> vertices)
{
    if (vertices == m_meshVertices)
        return;
    m_meshVertices = std::move(vertices);
    update();
}

void GlobeSceneItem::setMeshArrows(std::shared_ptr<const MeshArrowsSnapshot> arrows)
{
    if (arrows == m_meshArrows)
        return;
    m_meshArrows = std::move(arrows);
    update();
}

void GlobeSceneItem::setMeshStreaks(std::shared_ptr<const MeshStreaksSnapshot> streaks)
{
    if (streaks == m_meshStreaks)
        return;
    m_meshStreaks = std::move(streaks);
    update();
}

void GlobeSceneItem::setParticles(std::shared_ptr<const ParticlesSnapshot> particles)
{
    if (particles == m_particles)
        return;
    m_particles = std::move(particles);
    update();
}

void GlobeSceneItem::reportUploadsForTests(const Uploads &uploads)
{
    m_uploads = uploads;
    emit frameRendered();
}

void GlobeSceneItem::setWater(std::shared_ptr<const WaterSnapshot> water)
{
    if (water == m_water)
        return;
    m_water = std::move(water);
    update();
}

void GlobeSceneItem::setWaterLevels(std::shared_ptr<const WaterLevelsSnapshot> levels)
{
    if (levels == m_waterLevels)
        return;
    m_waterLevels = std::move(levels);
    update();
}

void GlobeSceneItem::setWaterLook(const WaterLook &look)
{
    if (look == m_waterLook)
        return;
    m_waterLook = look;
    update();
}

void GlobeSceneItem::setGroundwaterTable(std::shared_ptr<const WaterLevelsSnapshot> table)
{
    if (table == m_groundwaterTable)
        return;
    m_groundwaterTable = std::move(table);
    update();
}

void GlobeSceneItem::setGroundwaterTableLook(const GroundwaterTableLook &look)
{
    if (look == m_groundwaterTableLook)
        return;
    m_groundwaterTableLook = look;
    update();
}

void GlobeSceneItem::setWaterTime(double seconds)
{
    if (seconds == m_waterTime)
        return;
    m_waterTime = seconds;
    update();
}

QQuickRhiItemRenderer *GlobeSceneItem::createRenderer()
{
    return new GlobeItemRenderer;
}

} // namespace openswmmvis::scene
