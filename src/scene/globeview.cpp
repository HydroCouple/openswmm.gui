/**
 * @file      globeview.cpp
 * @brief     The 3D Scene: a document's map view on the globe, an IMapSurface like MapCanvas.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/globeview.h"

#include "layers/gisrasterlayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmmmodellayer.h"
#include "layers/xyztilelayer.h"
#include "map/mapcanvas.h"
#include "map/mapsurfacenotifier.h"
#include "map/tools/maptool.h"
#include "map/tools/maptoolpan.h"
#include "scene/basemaptilesource.h"
#include "scene/drapelayers.h"
#include "scene/geoframe.h"
#include "scene/globesceneitem.h"
#include "scene/modelmarker.h"
#include "scene/networksnapshot.h"
#include "scene/scenecameramodel.h"
#include "scene/scenenavigationcontroller.h"
#include "scene/sceneoverlaywidget.h"
#include "scene/terraindisplaymodel.h"
#include "scene/terraintilesource.h"
#include "core/unitsystem.h"
#include "ui/widgets/planlockchip.h"
#include "ui/widgets/viewcontrolsoverlay.h"
#include "ui/widgets/viewreadout.h"

#include <QApplication>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QQuickItem>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QScreen>
#include <QTimer>
#include <QWheelEvent>
#include <QWindow>

#include <ogrsf_frmts.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace openswmmvis::scene
{

namespace
{

constexpr int kViewSignalMs = 50;         ///< extentChanged and scaleChanged, at most this often.
constexpr int kOffScreen = -100000;       ///< toPixelCoords for a point behind the eye.
constexpr double kPadFraction = 0.1;      ///< zoomToExtent's margin, as MapCanvas.
constexpr double kPointPadMeters = 100.0; ///< zoomToExtent's margin around a point, as MapCanvas.
constexpr double kGridPixels = 100.0;     ///< The flat frame's grid and the scale bar's step.

bool finiteExtent(const MapExtent &e)
{
    return std::isfinite(e.xMin()) && std::isfinite(e.yMin()) && std::isfinite(e.xMax()) &&
           std::isfinite(e.yMax()) && e.xMin() <= e.xMax() && e.yMin() <= e.yMax();
}

/*! \brief 1, 2 or 5 x 10^k, the nearest at or above \p value. */
double niceStep(double value)
{
    if (!(value > 0.0) || !std::isfinite(value))
        return 0.0;
    const double decade = std::pow(10.0, std::floor(std::log10(value)));
    const double m = value / decade;
    return decade * (m <= 1.0 ? 1.0 : m <= 2.0 ? 2.0 : m <= 5.0 ? 5.0 : 10.0);
}

} // namespace

GlobeView::GlobeView(MapCanvas *canvas) : QWidget(canvas), m_canvas(canvas)
{
    setObjectName(QStringLiteral("globeView"));
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_AcceptTouchEvents, false);

    // The canvas's signals, re-emitted with this view as the surface.
    m_notifier = new MapSurfaceNotifier(this);
    connect(canvas, &MapCanvas::overlayStyleSelected, m_notifier,
            &MapSurfaceNotifier::overlayStyleSelected);
    connect(canvas, &MapCanvas::canvasSRSChanged, m_notifier,
            &MapSurfaceNotifier::canvasSRSChanged);
    connect(canvas, &MapCanvas::layerAdded, m_notifier, &MapSurfaceNotifier::layerAdded);
    connect(canvas, &MapCanvas::layerRemoved, m_notifier, &MapSurfaceNotifier::layerRemoved);
    connect(canvas, &MapCanvas::layerOrderChanged, m_notifier,
            &MapSurfaceNotifier::layerOrderChanged);
    connect(canvas, &MapCanvas::sublayerOrderChanged, m_notifier,
            &MapSurfaceNotifier::sublayerOrderChanged);
    connect(canvas, &MapCanvas::activeToolChanged, m_notifier,
            &MapSurfaceNotifier::activeToolChanged);

    m_camera = new SceneCameraModel(this);
    m_navigation = new SceneNavigationController(m_camera, this);
    m_imagery = new BasemapTileSource(this);
    m_terrain = new TerrainTileSource(this);
    connect(m_terrain, &TerrainTileSource::baseHeightChanged, this, [this](double height) {
        if (m_terrainDisplay)
            m_terrainDisplay->setBaseHeight(height);
    });

    m_quick = new QQuickWidget(this);
    m_quick->setObjectName(QStringLiteral("globeSceneHost"));
    m_quick->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_quick->setFocusPolicy(Qt::NoFocus);
    m_quick->setClearColor(QColor(0x04, 0x0a, 0x12));
    m_item = new GlobeSceneItem(m_quick->quickWindow()->contentItem());
    m_item->setCamera(m_camera);
    m_item->setImageSource(m_imagery);
    m_item->setHeightSource(m_terrain);
    // P3.4: picks meet the terrain, and the network sits on it (rebuilt as its tiles arrive).
    m_heightField.setProvider(m_terrain);
    m_camera->setHeightField(&m_heightField);
    connect(m_terrain, &TerrainTileSource::tileReady, this, &GlobeView::onTerrainTileReady);

    m_overlay = new SceneOverlayWidget(this);
    m_marker = new ModelMarker(this);
    m_marker->hide();
    connect(m_marker, &ModelMarker::flyRequested, this, &GlobeView::flyToModel);

    // The 3D view's chrome over the scene, the tool feedback and the marker (spec 2, 4 and 5).
    m_readout = new ui::ViewReadout(this);
    m_lockChip = new ui::PlanLockChip(this, m_camera);
    m_viewControls = new ui::ViewControlsOverlay(this, m_camera, m_navigation);
    connect(m_viewControls, &ui::ViewControlsOverlay::escaped, this,
            [this] { setFocus(Qt::ShortcutFocusReason); });

    m_viewTimer = new QTimer(this);
    m_viewTimer->setSingleShot(true);
    m_viewTimer->setInterval(kViewSignalMs);
    connect(m_viewTimer, &QTimer::timeout, this, [this] {
        const MapExtent e = extent();
        emit m_notifier->extentChanged(e);
        // The scale at the target, as MapCanvas::scaleDenominator() computes it.
        double dpi = 96.0;
        if (const QWindow *w = window() ? window()->windowHandle() : nullptr; w && w->screen())
            dpi = w->screen()->logicalDotsPerInchX();
        const double pixelsPerMeter = m_frame && m_frame->isGlobe()
                                          ? m_camera->pixelsPerUnitAtTarget()
                                          : pixelsPerCanvasUnit() / m_frame->metersPerUnit();
        if (pixelsPerMeter > 0.0 && dpi > 0.0)
            emit m_notifier->scaleChanged((1.0 / pixelsPerMeter) / (0.0254 / dpi));
        emit viewChanged();
    });
    m_imageryTimer = new QTimer(this);
    m_imageryTimer->setSingleShot(true);
    m_imageryTimer->setInterval(0);
    connect(m_imageryTimer, &QTimer::timeout, this, &GlobeView::syncImagery);
    m_networkTimer = new QTimer(this);
    m_networkTimer->setSingleShot(true);
    m_networkTimer->setInterval(0);
    connect(m_networkTimer, &QTimer::timeout, this, &GlobeView::rebuildNetwork);

    connect(m_camera, &SceneCameraModel::changed, this, &GlobeView::onCameraChanged);
    connect(canvas, &MapCanvas::canvasSRSChanged, this, [this] {
        rebuildFrame();
        scheduleImagerySync();
    });
    connect(canvas, &MapCanvas::activeToolChanged, this, [this](OpenSWMMVisMapTool *tool) {
        if (m_shown)
            attachTool(tool);
        m_navigation->setPanToolActive(qobject_cast<OpenSWMMVisMapToolPan *>(tool) != nullptr);
        updateCursor();
        m_overlay->update();
    });
    connect(canvas, &MapCanvas::layerAdded, this, [this](OpenSWMMVisLayer *layer) {
        watchLayer(layer);
        scheduleImagerySync();
    });
    connect(canvas, &MapCanvas::layerRemoved, this,
            [this](OpenSWMMVisLayer *layer) { m_drapes.remove(layer); });
    connect(canvas, &MapCanvas::layerRemoved, this, &GlobeView::scheduleImagerySync);
    connect(canvas, &MapCanvas::layerRemoved, this, &GlobeView::invalidateNetwork);
    connect(canvas, &MapCanvas::layerOrderChanged, this, &GlobeView::scheduleImagerySync);
    connect(canvas, &MapCanvas::extentChanged, this, [this] {
        if (!m_cameraOwned)
            followCanvas();
    });
    for (OpenSWMMVisLayer *layer : canvas->layers())
        watchLayer(layer);

    canvas->installEventFilter(this);
    setGeometry(canvas->rect());
    rebuildFrame();
    syncImagery();
    m_navigation->setPanToolActive(qobject_cast<OpenSWMMVisMapToolPan *>(canvas->activeTool()) !=
                                   nullptr);
    hide();
}

GlobeView::~GlobeView()
{
    // The overlays compute from the view and its canvas on the camera's and the view's signals,
    // and the canvas is already going: they hear nothing from here on.
    for (QObject *overlay :
         {static_cast<QObject *>(m_readout), static_cast<QObject *>(m_viewControls),
          static_cast<QObject *>(m_lockChip)}) {
        disconnect(m_camera, nullptr, overlay, nullptr);
        disconnect(this, nullptr, overlay, nullptr);
    }
    // Tools outlive the view only if the canvas does; point them back at it.
    detachTools();
    if (m_canvas->focusProxy() == this)
        m_canvas->setFocusProxy(nullptr);
    disconnect(m_camera, nullptr, this, nullptr);
    m_navigation->stopAnimation();
    m_item->setCamera(nullptr);
    m_item->setImageSource(nullptr);
    m_camera->setFrame(nullptr);
}

// ── Frame, imagery, layers ──────────────────────────────────────────────────

void GlobeView::rebuildFrame()
{
    // The camera moves to the new frame before the old one goes.
    const std::unique_ptr<GeoFrame> old = std::move(m_frame);
    m_frame = std::make_unique<GeoFrame>(m_canvas->canvasSRS());
    m_camera->setFrame(m_frame.get());
    m_cameraOwned = false;
    m_lastMapX = m_lastMapY = 0.0;
    m_modelExtent.reset();
    m_extent.reset();
    m_drapes.clear(); // P3.5: built against the frame
    followCanvas();
    invalidateNetwork();
}

void GlobeView::watchLayer(OpenSWMMVisLayer *layer)
{
    if (!layer)
        return;
    connect(layer, &OpenSWMMVisLayer::visibilityChanged, this, &GlobeView::scheduleImagerySync,
            Qt::UniqueConnection);
    connect(layer, &OpenSWMMVisLayer::opacityChanged, this, &GlobeView::scheduleImagerySync,
            Qt::UniqueConnection);
    // The model's extent arrives after the layer (and the canvas's CRS): the marker re-reads it.
    connect(layer, &OpenSWMMVisLayer::extentChanged, this, [this] {
        m_modelExtent.reset();
        updateMarker();
    });
    if (auto *tiles = qobject_cast<XYZTileLayer *>(layer))
        connect(tiles, &XYZTileLayer::basemapRenderParamsChanged, this,
                &GlobeView::scheduleImagerySync, Qt::UniqueConnection);
    // P3.5: a drape follows the layer's style, source and open. The raster's hillshade setters
    // emit only repaintRequested, which its 2D tile warps emit too: they wait for the next change.
    if (auto *raster = qobject_cast<GISRasterLayer *>(layer)) {
        connect(raster, &GISRasterLayer::rasterRendererChanged, this,
                &GlobeView::onDrapedLayerChanged, Qt::UniqueConnection);
        connect(raster, &GISRasterLayer::renderBandChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(raster, &GISRasterLayer::openFinished, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(raster, &GISRasterLayer::filePathChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(raster, &OpenSWMMVisLayer::srsChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
    }
    if (auto *vector = qobject_cast<GISVectorLayer *>(layer)) {
        connect(vector, &GISVectorLayer::symbolChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(vector, &GISVectorLayer::rendererChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(vector, &GISVectorLayer::filterExpressionChanged, this,
                &GlobeView::onDrapedLayerChanged, Qt::UniqueConnection);
        connect(vector, &GISVectorLayer::openFinished, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(vector, &OpenSWMMVisLayer::srsChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
    }
    if (auto *model = qobject_cast<SWMMModelLayer *>(layer)) {
        // The network on the globe (P4a): what changes the drawing, as the layer emits it. Kind
        // symbol setters emit only repaintRequested, which also fires on selection and playback,
        // so they wait for the next geometry or style change.
        connect(model, &SWMMModelLayer::modelLoaded, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::geometryChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::rendererChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::presentationChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::showNodesChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::showLinksChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::showSubcatchmentsChanged, this,
                &GlobeView::invalidateNetwork, Qt::UniqueConnection);
        // P3.5: the subcatchment fills follow the same changes.
        connect(model, &SWMMModelLayer::modelLoaded, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::geometryChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::rendererChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::presentationChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::showSubcatchmentsChanged, this,
                &GlobeView::onDrapedLayerChanged, Qt::UniqueConnection);
        connect(model, &OpenSWMMVisLayer::visibilityChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &OpenSWMMVisLayer::opacityChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::selectionChanged, m_networkTimer,
                qOverload<>(&QTimer::start), Qt::UniqueConnection);
        invalidateNetwork();
    }
}

void GlobeView::invalidateNetwork()
{
    m_networkDirty = true;
    m_networkTimer->start();
}

void GlobeView::onTerrainTileReady()
{
    if (m_terrain->modelRevision() != m_networkTerrainRevision)
        invalidateNetwork();
}

void GlobeView::rebuildNetwork()
{
    if (!m_shown)
        return; // Built when the view shows (setShownOverCanvas).
    auto *layer = qobject_cast<SWMMModelLayer *>(modelLayer());
    if (!layer || !m_frame) {
        m_networkSnapshot.reset();
        m_item->setNetwork(nullptr);
        m_item->setSelection(nullptr);
        return;
    }
    if (m_networkDirty || !m_networkSnapshot) {
        m_networkTerrainRevision = m_terrain->modelRevision(); // Before the build: a tile stored
        m_networkSnapshot =
            buildNetworkSnapshot(*layer, *m_frame, &m_heightField); // meanwhile rebuilds.
        m_networkDirty = false;
        m_item->setNetwork(m_networkSnapshot);
    }
    m_item->setSelection(buildSelectionSnapshot(*layer, *m_networkSnapshot));
}

void GlobeView::scheduleImagerySync()
{
    m_modelExtent.reset();
    m_imageryTimer->start();
}

void GlobeView::syncImagery()
{
    // R3: the bundled world under the document's visible layers, bottom first: XYZ tile layers
    // fetched, rasters, GIS polygons and subcatchment fills drawn (P3.5). The flat frame (R5)
    // shows no imagery.
    QList<BasemapTileSource::Layer> layers;
    QStringList names;
    if (m_frame && m_frame->isGlobe()) {
        for (OpenSWMMVisLayer *layer : m_canvas->layers()) {
            if (!layer->isVisible() || layer->opacity() <= 0.0)
                continue;
            if (auto *tiles = qobject_cast<XYZTileLayer *>(layer)) {
                if (tiles->urlTemplate().isEmpty())
                    continue;
                BasemapTileSource::Layer snapshot;
                snapshot.urlTemplate = tiles->urlTemplate();
                snapshot.axisOrder = tiles->axisOrder();
                snapshot.headers = tiles->httpHeaders();
                snapshot.opacity = tiles->opacity();
                layers.append(snapshot);
                names.append(tiles->name());
            } else if (const auto drape = drapeOf(layer)) {
                layers.append(*drape);
            }
        }
    }
    m_imageryNames = names;
    if (layers != m_imagery->layers())
        m_imagery->setLayers(layers);
    syncTerrain();
    updateMarker();
    emit viewChanged();
}

std::optional<BasemapTileSource::Layer> GlobeView::drapeOf(OpenSWMMVisLayer *layer)
{
    auto *raster = qobject_cast<GISRasterLayer *>(layer);
    auto *vector = raster ? nullptr : qobject_cast<GISVectorLayer *>(layer);
    auto *model = raster || vector ? nullptr : qobject_cast<SWMMModelLayer *>(layer);
    if (!raster && !vector && !model)
        return std::nullopt;
    Drape &drape = m_drapes[layer];
    if (drape.revision == 0) {
        drape.revision = ++m_drapeClock;
        if (raster)
            drape.layer = drapeRaster(*raster, m_canvas->layerExtentInCanvasCRS(raster), *m_frame);
        else if (vector)
            drape.layer = drapePolygons(*vector, *m_frame);
        else
            drape.layer = drapeSubcatchments(*model, *m_frame);
        if (drape.layer)
            drape.layer->renderRevision = drape.revision;
    }
    if (!drape.layer)
        return std::nullopt;
    BasemapTileSource::Layer out = *drape.layer;
    out.opacity = layer->opacity();
    return out;
}

void GlobeView::invalidateDrape(const OpenSWMMVisLayer *layer)
{
    m_drapes.remove(layer);
    scheduleImagerySync();
}

void GlobeView::onDrapedLayerChanged()
{
    if (const auto *layer = qobject_cast<const OpenSWMMVisLayer *>(sender()))
        invalidateDrape(layer);
}

void GlobeView::syncTerrain()
{
    // P3: the active terrain's raster is sampled on the globe only; the base height is taken over
    // the model's extent in degrees.
    TerrainSource source;
    std::optional<TileBounds> extent;
    if (m_frame && m_frame->isGlobe()) {
        if (m_terrainDisplay)
            source = m_terrainDisplay->source();
        const MapExtent e = modelExtent();
        if (e.isValid()) {
            TileBounds b{1.0e9, 1.0e9, -1.0e9, -1.0e9};
            bool ok = true;
            for (const auto [x, y] :
                 {std::pair{e.xMin(), e.yMin()}, std::pair{e.xMax(), e.yMin()},
                  std::pair{e.xMin(), e.yMax()}, std::pair{e.xMax(), e.yMax()}}) {
                double lon = 0.0;
                double lat = 0.0;
                if (!m_frame->canvasToGeodetic(x, y, lon, lat)) {
                    ok = false;
                    break;
                }
                b.west = std::min(b.west, lon);
                b.east = std::max(b.east, lon);
                b.south = std::min(b.south, lat);
                b.north = std::max(b.north, lat);
            }
            if (ok)
                extent = b;
        }
    }
    m_terrain->setModelExtent(extent);
    m_terrain->setSource(source);
    invalidateNetwork();
}

void GlobeView::syncRelief()
{
    m_item->setDisplay(m_terrainDisplay ? m_terrainDisplay->display()
                                        : TerrainDisplayModel::Display{},
                       m_terrainDisplay ? m_terrainDisplay->baseHeight() : 0.0);
    m_heightField.setRelief(m_terrainDisplay ? m_terrainDisplay->exaggeration() : 1.0,
                            m_terrainDisplay ? m_terrainDisplay->baseHeight() : 0.0);
    invalidateNetwork();
}

OpenSWMMVisLayer *GlobeView::modelLayer() const
{
    for (OpenSWMMVisLayer *layer : m_canvas->layers())
        if (qobject_cast<SWMMModelLayer *>(layer))
            return layer;
    return nullptr;
}

MapExtent GlobeView::modelExtent() const
{
    if (!m_modelExtent) {
        const OpenSWMMVisLayer *layer = modelLayer();
        m_modelExtent = layer ? m_canvas->layerExtentInCanvasCRS(layer) : MapExtent();
    }
    return *m_modelExtent;
}

// ── Showing over the canvas ─────────────────────────────────────────────────

void GlobeView::setShownOverCanvas(bool shown)
{
    if (shown == m_shown)
        return;
    QWidget *focus = QApplication::focusWidget();
    const bool hadFocus = focus && (focus == m_canvas || m_canvas->isAncestorOf(focus));
    m_shown = shown;
    // Whoever focuses the map reaches the view shown (the F6 cycle, tools, dialogs closing).
    m_canvas->setFocusProxy(shown ? this : nullptr);
    if (shown) {
        setGeometry(m_canvas->rect());
        restack();
        show();
        attachTool(m_canvas->activeTool());
        if (hadFocus)
            setFocus(Qt::OtherFocusReason);
        if (!m_cameraOwned)
            followCanvas();
        m_networkTimer->start();
    } else {
        m_navigation->stopAnimation();
        detachTools();
        hide();
        if (hadFocus)
            m_canvas->setFocus(Qt::OtherFocusReason);
    }
    updateCursor();
    m_overlay->update();
    emit viewChanged();
}

void GlobeView::restack()
{
    // Over the canvas's own painting and its composition surface, under the canvas's floating
    // widgets (wheel, legend, time overlay, playback strip). The composition lowers itself each
    // frame, so lowering it after this keeps it underneath.
    lower();
    if (auto *composition = m_canvas->findChild<QWidget *>(QStringLiteral("flowMapComposition"),
                                                           Qt::FindDirectChildrenOnly))
        composition->lower();
}

void GlobeView::attachTool(OpenSWMMVisMapTool *tool)
{
    if (!tool || tool->canvas() != static_cast<IMapSurface *>(m_canvas))
        return;
    tool->setCanvas(this);
    m_attached.append(tool);
}

void GlobeView::detachTools()
{
    for (const QPointer<OpenSWMMVisMapTool> &tool : std::as_const(m_attached))
        if (tool && tool->canvas() == static_cast<IMapSurface *>(this))
            tool->setCanvas(m_canvas);
    m_attached.clear();
}

OpenSWMMVisMapTool *GlobeView::attachedTool() const
{
    OpenSWMMVisMapTool *tool = m_canvas->activeTool();
    return tool && tool->canvas() == static_cast<const IMapSurface *>(this) ? tool : nullptr;
}

void GlobeView::updateCursor()
{
    if (m_navigation->isDragging())
        setCursor(Qt::ClosedHandCursor);
    else
        setCursor(m_canvas->cursor());
}

// ── Camera ──────────────────────────────────────────────────────────────────

double GlobeView::rangeToFit(const MapExtent &e) const
{
    // The extent's width and height on the ground, along its center lines, as chord sums so a
    // whole-world extent is measured around the globe.
    const auto along = [this](double x0, double y0, double x1, double y1) {
        constexpr int kSegments = 8;
        double length = 0.0;
        Vec3d previous;
        bool have = false;
        for (int i = 0; i <= kSegments; ++i) {
            const double t = double(i) / kSegments;
            Vec3d p;
            if (!m_frame->canvasToWorld(x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, 0.0, p))
                continue;
            if (have)
                length += (p - previous).length();
            previous = p;
            have = true;
        }
        return length;
    };
    const double width = along(e.xMin(), e.centerY(), e.xMax(), e.centerY());
    const double height = along(e.centerX(), e.yMin(), e.centerX(), e.yMax());
    const double aspect = this->height() > 0 ? double(this->width()) / this->height() : 1.0;
    const double half = std::max(0.5 * height, 0.5 * width / std::max(aspect, 1e-6));
    if (!(half > 0.0))
        return 0.0;
    return half / std::tan(0.5 * SceneCameraModel::kFieldOfView * kDegree);
}

bool GlobeView::frameExtent(const MapExtent &extent)
{
    if (!m_frame || !finiteExtent(extent) || extent.width() <= 0.0 || extent.height() <= 0.0)
        return false;
    double lon = 0.0;
    double lat = 0.0;
    if (m_frame->isGlobe() &&
        !m_frame->canvasToGeodetic(extent.centerX(), extent.centerY(), lon, lat))
        return false;
    const double range = rangeToFit(extent);
    if (!(range > 0.0))
        return false;
    SceneCameraModel::State state;
    state.targetX = m_frame->isGlobe() ? lon : extent.centerX();
    state.targetY = m_frame->isGlobe() ? lat : extent.centerY();
    state.range = range;
    state.mode = SceneCameraModel::Mode::Plan;
    state.planLocked = false;
    m_navigation->stopAnimation();
    return m_camera->setState(state);
}

void GlobeView::followCanvas()
{
    if (width() <= 0 || height() <= 0)
        return;
    m_camera->setViewportSize(size());
    if (!frameExtent(m_canvas->extent())) {
        const MapExtent model = modelExtent();
        if (!frameExtent(model) && m_frame && m_frame->isGlobe()) {
            // Nothing to frame: the whole Earth.
            SceneCameraModel::State state;
            state.range = 2.2 * GeoFrame::kSemiMajor;
            state.mode = SceneCameraModel::Mode::Plan;
            m_camera->setState(state);
        }
    }
}

void GlobeView::onCameraChanged()
{
    m_extent.reset();
    if (m_frame && !m_frame->isGlobe())
        m_item->setGridStep(gridStep());
    else
        m_item->setGridStep(0.0);
    updateMarker();
    m_overlay->repaintForCamera();
    if (!m_viewTimer->isActive())
        m_viewTimer->start();
}

double GlobeView::pixelsPerCanvasUnit() const
{
    if (!m_frame)
        return 0.0;
    const double perWorldUnit = m_camera->pixelsPerUnitAtTarget();
    return m_frame->isGlobe() ? perWorldUnit * m_frame->metersPerUnit() : perWorldUnit;
}

void GlobeView::setUnitSystem(UnitSystem *units)
{
    if (m_units == units)
        return;
    if (m_units)
        disconnect(m_units, nullptr, m_readout, nullptr);
    m_units = units;
    if (units)
        connect(units, &UnitSystem::unitsChanged, m_readout, qOverload<>(&QWidget::update));
    m_readout->update();
}

bool GlobeView::usesMetricUnits() const
{
    return !m_units || m_units->isSI();
}

void GlobeView::setTerrainDisplay(TerrainDisplayModel *model)
{
    if (m_terrainDisplay)
        disconnect(m_terrainDisplay, nullptr, this, nullptr);
    m_terrainDisplay = model;
    m_viewControls->setTerrainModel(model);
    if (model) {
        connect(model, &TerrainDisplayModel::sourceChanged, this, &GlobeView::syncTerrain);
        connect(model, &TerrainDisplayModel::displayChanged, this, &GlobeView::syncRelief);
        connect(model, &TerrainDisplayModel::baseHeightChanged, this, &GlobeView::syncRelief);
    }
    syncTerrain();
    syncRelief();
}

double GlobeView::gridStep() const
{
    const double perUnit = pixelsPerCanvasUnit();
    return perUnit > 0.0 ? niceStep(kGridPixels / perUnit) : 0.0;
}

// ── Model marker ────────────────────────────────────────────────────────────

bool GlobeView::modelMarker(QString &name, QPointF &lonLat, QPointF &pixel) const
{
    // R5: no marker in the flat frame.
    if (!m_frame || !m_frame->isGlobe() || width() <= 0 || height() <= 0)
        return false;
    const MapExtent e = modelExtent();
    // A null extent is no model yet (the layer before it loads); a line's flat extent is a model.
    if (e.isNull() || !finiteExtent(e))
        return false;
    double lon = 0.0;
    double lat = 0.0;
    Vec3d center;
    if (!m_frame->canvasToGeodetic(e.centerX(), e.centerY(), lon, lat) ||
        !m_frame->canvasToWorld(e.centerX(), e.centerY(), 0.0, center))
        return false;
    const CameraView view = m_camera->view();
    // Facing the camera: not on the far side of the Earth.
    const Vec3d toward = view.orthographic ? -view.forward : (view.eye - center);
    if (toward.dot(m_frame->upAt(center)) <= 0.0)
        return false;
    const std::optional<QPointF> at = view.pixelAt(center);
    if (!at || !QRectF(rect()).contains(*at))
        return false;
    // Its size on screen: the extent's corners, projected.
    double span = 0.0;
    const double xs[2] = {e.xMin(), e.xMax()};
    const double ys[2] = {e.yMin(), e.yMax()};
    for (double x : xs)
        for (double y : ys) {
            Vec3d corner;
            if (!m_frame->canvasToWorld(x, y, 0.0, corner))
                return false;
            const std::optional<QPointF> p = view.pixelAt(corner);
            if (!p)
                return false;
            span = std::max(span, 2.0 * QLineF(*at, *p).length());
        }
    if (span >= kMarkerThresholdPixels)
        return false;
    QString title = m_canvas->parentWidget() ? m_canvas->parentWidget()->windowTitle() : QString();
    if (title.endsWith(QStringLiteral(" *")))
        title.chop(2);
    name = title.isEmpty() ? tr("Model") : title;
    lonLat = QPointF(lon, lat);
    pixel = *at;
    return true;
}

void GlobeView::updateMarker()
{
    QString name;
    QPointF lonLat;
    QPointF pixel;
    if (m_shown && modelMarker(name, lonLat, pixel)) {
        m_overlay->setMarker(pixel);
        m_marker->setModel(name, lonLat);
        m_marker->placeAtLeader(SceneOverlayWidget::leaderEnd(pixel));
        if (!m_marker->isVisible()) {
            m_marker->show();
            m_marker->raise();
        }
    } else {
        m_overlay->setMarker(std::nullopt);
        m_marker->hide();
    }
}

void GlobeView::flyToModel()
{
    const MapExtent e = modelExtent();
    if (!m_frame || !finiteExtent(e))
        return;
    Vec3d target;
    if (!m_frame->canvasToWorld(e.centerX(), e.centerY(), 0.0, target))
        return;
    const double padX = e.width() > 0.0 ? e.width() * kPadFraction : 0.0;
    const double padY = e.height() > 0.0 ? e.height() * kPadFraction : 0.0;
    double range =
        rangeToFit(MapExtent(e.xMin() - padX, e.yMin() - padY, e.xMax() + padX, e.yMax() + padY));
    if (!(range > 0.0))
        range = kPointPadMeters / std::tan(0.5 * SceneCameraModel::kFieldOfView * kDegree);
    m_cameraOwned = true;
    m_navigation->flyTo(target, range);
}

// ── IMapSurface ─────────────────────────────────────────────────────────────

QWidget *GlobeView::surfaceWidget() const
{
    return m_canvas;
}

void GlobeView::toMapCoords(int px, int py, double &mapX, double &mapY) const
{
    double height = 0.0;
    if (const std::optional<Vec3d> hit = m_camera->worldAt(QPointF(px, py));
        hit && m_frame && m_frame->worldToCanvas(*hit, mapX, mapY, height)) {
        m_lastMapX = mapX;
        m_lastMapY = mapY;
        return;
    }
    // Above the horizon: the last point on the surface (plan section 4.2).
    mapX = m_lastMapX;
    mapY = m_lastMapY;
}

void GlobeView::toPixelCoords(double mapX, double mapY, int &px, int &py) const
{
    Vec3d world;
    double lon = 0.0;
    double lat = 0.0;
    const double height =
        m_frame && m_frame->isGlobe() && m_frame->canvasToGeodetic(mapX, mapY, lon, lat)
            ? m_heightField.heightAt(lon, lat)
            : 0.0;
    if (m_frame && m_frame->canvasToWorld(mapX, mapY, height, world)) {
        if (const std::optional<QPointF> p = m_camera->pixelAt(world)) {
            constexpr double limit = 1.0e6;
            px = int(std::clamp(p->x(), -limit, limit));
            py = int(std::clamp(p->y(), -limit, limit));
            return;
        }
    }
    px = py = kOffScreen;
}

const QList<OpenSWMMVisLayer *> &GlobeView::layers() const
{
    return m_canvas->layers();
}

MapUndoStack *GlobeView::undoStack() const
{
    return m_canvas->undoStack();
}

SpatialReferenceSystem *GlobeView::canvasSRS() const
{
    return m_canvas->canvasSRS();
}

MapExtent GlobeView::extentInCanvasCRS(const OpenSWMMVisLayer *layer,
                                       const MapExtent &nativeExtent) const
{
    return m_canvas->extentInCanvasCRS(layer, nativeExtent);
}

MapExtent GlobeView::layerExtentInCanvasCRS(const OpenSWMMVisLayer *layer) const
{
    return m_canvas->layerExtentInCanvasCRS(layer);
}

MapExtent GlobeView::extent() const
{
    if (m_extent)
        return *m_extent;
    // The bounding box of the surface under a 5 x 5 grid of pixels.
    double xMin = std::numeric_limits<double>::max();
    double yMin = xMin;
    double xMax = -xMin;
    double yMax = -xMin;
    int hits = 0;
    constexpr int kSamples = 5;
    for (int j = 0; j < kSamples; ++j)
        for (int i = 0; i < kSamples; ++i) {
            const QPointF pixel(width() * double(i) / (kSamples - 1),
                                height() * double(j) / (kSamples - 1));
            const std::optional<Vec3d> hit = m_camera->worldAt(pixel);
            double x = 0.0;
            double y = 0.0;
            double h = 0.0;
            if (!hit || !m_frame || !m_frame->worldToCanvas(*hit, x, y, h))
                continue;
            xMin = std::min(xMin, x);
            yMin = std::min(yMin, y);
            xMax = std::max(xMax, x);
            yMax = std::max(yMax, y);
            ++hits;
        }
    m_extent = hits > 0 ? MapExtent(xMin, yMin, xMax, yMax) : m_canvas->extent();
    return *m_extent;
}

void GlobeView::setExtent(const MapExtent &extent, bool /*pushUndo*/)
{
    // The 3D Scene keeps no extent history: the camera has no undo in P2.
    if (!m_frame || !finiteExtent(extent))
        return;
    Vec3d target;
    const double range = rangeToFit(extent);
    if (!m_frame->canvasToWorld(extent.centerX(), extent.centerY(), 0.0, target) || !(range > 0.0))
        return;
    m_cameraOwned = true;
    m_navigation->stopAnimation();
    m_camera->lookAt(target, range, m_camera->heading(), m_camera->tilt());
}

bool GlobeView::zoomToExtent(const MapExtent &bounds)
{
    if (!m_frame || !finiteExtent(bounds))
        return false;
    // The margin MapCanvas::zoomToExtent leaves: 10 %, or 100 m around a point.
    const double unitsPerMeter = 1.0 / std::max(m_frame->metersPerUnit(), 1e-12);
    const double padX =
        bounds.width() > 0.0 ? bounds.width() * kPadFraction : kPointPadMeters * unitsPerMeter;
    const double padY =
        bounds.height() > 0.0 ? bounds.height() * kPadFraction : kPointPadMeters * unitsPerMeter;
    const MapExtent framed(bounds.xMin() - padX, bounds.yMin() - padY, bounds.xMax() + padX,
                           bounds.yMax() + padY);
    Vec3d target;
    const double range = rangeToFit(framed);
    if (!m_frame->canvasToWorld(framed.centerX(), framed.centerY(), 0.0, target) || !(range > 0.0))
        return false;
    m_cameraOwned = true;
    m_navigation->flyTo(target, range);
    return true;
}

bool GlobeView::zoomToSelection(const OpenSWMMVisLayer *onlyLayer)
{
    // The same selection bounds as MapCanvas::zoomToSelection.
    MapExtent bounds;
    bool any = false;
    const auto include = [&](OpenSWMMVisLayer *source, const MapExtent &native) {
        const MapExtent e = extentInCanvasCRS(source, native);
        if (!finiteExtent(e))
            return;
        bounds = any ? bounds.united(e) : e;
        any = true;
    };
    for (OpenSWMMVisLayer *layer : m_canvas->layers()) {
        if (!layer || (onlyLayer ? layer != onlyLayer : !layer->isVisible()))
            continue;
        if (auto *vector = qobject_cast<GISVectorLayer *>(layer)) {
            OGRLayer *source = vector->ogrLayer();
            if (!source)
                continue;
            for (auto fid : vector->selectedFeatureIds()) {
                OGRFeature *feature = source->GetFeature(fid);
                if (feature && feature->GetGeometryRef() && !feature->GetGeometryRef()->IsEmpty()) {
                    OGREnvelope envelope;
                    feature->GetGeometryRef()->getEnvelope(&envelope);
                    include(vector,
                            MapExtent(envelope.MinX, envelope.MinY, envelope.MaxX, envelope.MaxY));
                }
                OGRFeature::DestroyFeature(feature);
            }
        } else if (auto *model = qobject_cast<SWMMModelLayer *>(layer)) {
            for (const QString &name : model->selectedElementNames())
                include(model, model->objectExtent(name));
        }
    }
    return any && zoomToExtent(bounds);
}

void GlobeView::zoomOut(double factor)
{
    if (factor <= 0.0)
        return;
    m_cameraOwned = true;
    m_navigation->zoomAt(QPointF(width() * 0.5, height() * 0.5), factor);
}

void GlobeView::zoomAroundCursor(double factor, const QPoint &viewportPos)
{
    // MapCanvas's factor: above 1 zooms in.
    if (factor <= 0.0 || qFuzzyCompare(factor, 1.0))
        return;
    m_cameraOwned = true;
    m_navigation->zoomAt(QPointF(viewportPos), 1.0 / factor);
}

void GlobeView::translateViewBy(int dx, int dy)
{
    // The surface point at the center follows the drag, as the 2D canvas's content does.
    const QPointF center(width() * 0.5, height() * 0.5);
    const std::optional<Vec3d> anchor = m_camera->worldAt(center);
    if (!anchor)
        return;
    m_cameraOwned = true;
    m_navigation->stopAnimation();
    m_camera->grab(*anchor, center + QPointF(dx, dy));
}

void GlobeView::invalidate(DirtyChannels channels, const QString &reason)
{
    // The 2D canvas stays current for the switch back; the tool layer repaints here.
    m_canvas->invalidate(channels, reason);
    if (channels & (Overlay | Scene | Extent))
        m_overlay->update();
    if (channels & Scene)
        m_modelExtent.reset();
}

void GlobeView::flashSelection()
{
    // P2 draws no layers in 3D; the 2D canvas flashes for the switch back.
    m_canvas->flashSelection();
}

OpenSWMMVisMapTool *GlobeView::activeTool() const
{
    return m_canvas->activeTool();
}

void GlobeView::setActiveTool(OpenSWMMVisMapTool *tool)
{
    m_canvas->setActiveTool(tool);
}

void GlobeView::setProfilePathOverlay(ProfilePathOverlay *overlay)
{
    m_canvas->setProfilePathOverlay(overlay);
}

MeshProfileOverlay *GlobeView::meshProfileOverlay() const
{
    return m_canvas->meshProfileOverlay();
}

void GlobeView::setMeshProfileOverlay(MeshProfileOverlay *overlay)
{
    m_canvas->setMeshProfileOverlay(overlay);
}

void GlobeView::selectOverlayStyle(QObject *style, const QString &title)
{
    m_canvas->selectOverlayStyle(style, title);
}

// ── Events ──────────────────────────────────────────────────────────────────

bool GlobeView::navigate(QEvent *event)
{
    const bool handled = m_navigation->handleEvent(event);
    if (handled) {
        m_cameraOwned = true;
        updateCursor();
    }
    return handled;
}

bool GlobeView::event(QEvent *event)
{
    if (event->type() == QEvent::NativeGesture && navigate(event)) {
        event->accept();
        return true;
    }
    return QWidget::event(event);
}

bool GlobeView::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_canvas) {
        switch (event->type()) {
        case QEvent::Resize:
            setGeometry(m_canvas->rect());
            break;
        case QEvent::CursorChange:
            if (!m_navigation->isDragging())
                setCursor(m_canvas->cursor());
            break;
        case QEvent::ChildAdded:
            // A surface the canvas makes later (its composition) must stay under the globe.
            if (m_shown)
                QTimer::singleShot(0, this, [this] {
                    if (m_shown)
                        restack();
                });
            break;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void GlobeView::mousePressEvent(QMouseEvent *event)
{
    if (navigate(event)) {
        event->accept();
        return;
    }
    if (OpenSWMMVisMapTool *tool = attachedTool())
        tool->mousePressEvent(event);
}

void GlobeView::mouseMoveEvent(QMouseEvent *event)
{
    double mapX = 0.0;
    double mapY = 0.0;
    toMapCoords(event->pos().x(), event->pos().y(), mapX, mapY);
    emit m_notifier->cursorPositionChanged(mapX, mapY);
    if (navigate(event)) {
        event->accept();
        return;
    }
    if (OpenSWMMVisMapTool *tool = attachedTool())
        tool->mouseMoveEvent(event);
}

void GlobeView::mouseReleaseEvent(QMouseEvent *event)
{
    const bool wasDragging = m_navigation->isDragging();
    if (navigate(event) || wasDragging) {
        updateCursor();
        event->accept();
        return;
    }
    if (OpenSWMMVisMapTool *tool = attachedTool())
        tool->mouseReleaseEvent(event);
}

void GlobeView::mouseDoubleClickEvent(QMouseEvent *event)
{
    // The tool's double click (finish a line, open properties) wins, except under Pan, where a
    // double click flies.
    OpenSWMMVisMapTool *tool = attachedTool();
    if (tool && !qobject_cast<OpenSWMMVisMapToolPan *>(tool)) {
        tool->mouseDoubleClickEvent(event);
        return;
    }
    if (navigate(event))
        event->accept();
}

void GlobeView::wheelEvent(QWheelEvent *event)
{
    if (navigate(event)) {
        event->accept();
        return;
    }
    if (OpenSWMMVisMapTool *tool = attachedTool())
        tool->wheelEvent(event);
}

void GlobeView::keyPressEvent(QKeyEvent *event)
{
    // The 2D canvas's keyboard navigation (UI redesign P9): arrows pan, + and - zoom.
    const double step = (event->modifiers() & Qt::ShiftModifier) ? 0.02 : 0.10;
    const int dx = int(std::lround(width() * step));
    const int dy = int(std::lround(height() * step));
    const QPointF center(width() * 0.5, height() * 0.5);
    switch (event->key()) {
    case Qt::Key_Left:
        translateViewBy(dx, 0);
        event->accept();
        return;
    case Qt::Key_Right:
        translateViewBy(-dx, 0);
        event->accept();
        return;
    case Qt::Key_Up:
        translateViewBy(0, dy);
        event->accept();
        return;
    case Qt::Key_Down:
        translateViewBy(0, -dy);
        event->accept();
        return;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        m_cameraOwned = true;
        m_navigation->zoomAt(center, 0.5);
        event->accept();
        return;
    case Qt::Key_Minus:
        m_cameraOwned = true;
        m_navigation->zoomAt(center, 2.0);
        event->accept();
        return;
    default:
        break;
    }
    if (OpenSWMMVisMapTool *tool = attachedTool())
        tool->keyPressEvent(event);
}

void GlobeView::keyReleaseEvent(QKeyEvent *event)
{
    if (OpenSWMMVisMapTool *tool = attachedTool())
        tool->keyReleaseEvent(event);
}

void GlobeView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    m_quick->setGeometry(rect());
    m_item->setSize(QSizeF(size()));
    m_overlay->setGeometry(rect());
    m_camera->setViewportSize(size());
    m_extent.reset();
    if (!m_cameraOwned)
        followCanvas();
    updateMarker();
}

void GlobeView::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!m_cameraOwned)
        followCanvas();
    updateMarker();
}

} // namespace openswmmvis::scene
