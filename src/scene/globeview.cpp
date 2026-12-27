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
#include "layers/featurelayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/particletracelayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "layers/wmslayer.h"
#include "layers/wmtslayer.h"
#include "layers/xyztilelayer.h"
#include "render/flowparticles.h"
#include "render/sublayers/resultvectorsublayer.h"
#include "render/sublayers/watersurfacesublayer.h"
#include "render/sublayers/groundwatertablesublayer.h"
#include "map/mapcanvas.h"
#include "map/mapsurfacenotifier.h"
#include "map/tools/maptool.h"
#include "map/tools/maptoolpan.h"
#include "scene/basemaptilesource.h"
#include "scene/catchmentsnapshot.h"
#include "scene/drapelayers.h"
#include "scene/extrusionsnapshot.h"
#include "scene/geoframe.h"
#include "scene/globesceneitem.h"
#include "scene/meshlabels.h"
#include "scene/meshpick.h"
#include "scene/meshlocator.h"
#include "scene/meshsnapshot.h"
#include "scene/modelmarker.h"
#include "scene/networksnapshot.h"
#include "scene/particlesnapshot.h"
#include "scene/scenecameramodel.h"
#include "scene/scenenavigationcontroller.h"
#include "scene/sceneoverlaywidget.h"
#include "scene/terraindisplaymodel.h"
#include "scene/terraintilesource.h"
#include "core/preferencesmanager.h"
#include "core/swmmunits.h"
#include "core/unitsystem.h"
#include "ui/widgets/onlineterrainprompt.h"
#include "ui/widgets/planlockchip.h"
#include "ui/widgets/viewcontrolsoverlay.h"
#include "ui/widgets/viewreadout.h"

#include "map/spatialreferencesystem.h"

#include <QApplication>
#include <QKeyEvent>
#include <QLoggingCategory>
#include <QPromise>
#include <QThread>
#include <QtConcurrent/QtConcurrentRun>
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
#include <array>
#include <cmath>
#include <limits>

namespace openswmmvis::scene
{

namespace
{

constexpr int kViewSignalMs = 50;         ///< extentChanged and scaleChanged, at most this often.
constexpr int kOffScreen = -100000;       ///< toPixelCoords for a point behind the eye.
constexpr double kPadFraction = 0.1;      ///< zoomToExtent's margin, as MapCanvas.
constexpr double kClickSlop = 4.0; ///< Owner 2026-12-09: a right press moved less is a click, px.
constexpr double kPointPadMeters = 100.0; ///< flyToModel's margin around a point, as MapCanvas.
/// zoomToExtent shows at least this far around the center (owner 2026-12-25): a manhole, about
/// 1 m by 3 m, stays in its street. The map's 100 m left the eye 275 m off.
constexpr double kLeastHalfMeters = 10.0;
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

/*! \brief \p e (canvas CRS) in degrees, over its corners; none off the frame or when invalid. */
std::optional<TileBounds> geodeticBounds(const MapExtent &e, const GeoFrame &frame)
{
    // Finite, ordered bounds suffice: a model on one line, or one node, has no area but still a
    // place for the terrain's probe to sample (R6, the datum); only the null extent has none.
    if (e.isNull() ||
        !(std::isfinite(e.xMin()) && std::isfinite(e.yMin()) && std::isfinite(e.xMax()) &&
          std::isfinite(e.yMax()) && e.xMin() <= e.xMax() && e.yMin() <= e.yMax()))
        return std::nullopt;
    TileBounds b{1.0e9, 1.0e9, -1.0e9, -1.0e9};
    for (const auto [x, y] : {std::pair{e.xMin(), e.yMin()}, std::pair{e.xMax(), e.yMin()},
                              std::pair{e.xMin(), e.yMax()}, std::pair{e.xMax(), e.yMax()}}) {
        double lon = 0.0;
        double lat = 0.0;
        if (!frame.canvasToGeodetic(x, y, lon, lat))
            return std::nullopt;
        b.west = std::min(b.west, lon);
        b.east = std::max(b.east, lon);
        b.south = std::min(b.south, lat);
        b.north = std::max(b.north, lat);
    }
    return b;
}

constexpr int kDrapeSettleMs = 150; ///< A burst of terrain tiles under the mesh re-places it once.

Q_LOGGING_CATEGORY(lcViewPerf, "openswmm.render.perf")

/*! \brief S5e E4 (2026-12-14): whether OPENSWMM_RENDER_PERF=1 asks for the view's timing lines;
 *         read each time it is asked (a few times a pass). */
bool renderPerf()
{
    return qEnvironmentVariableIntValue("OPENSWMM_RENDER_PERF") != 0;
}

/*! \brief S5e E4: \p clock's time in ms with three decimals, as the timing lines print it. */
QString msOf(const QElapsedTimer &clock)
{
    return QString::number(double(clock.nsecsElapsed()) / 1e6, 'f', 3);
}

/*!
 * \brief S5e E4: a view pass's GUI time by phase, for its timing line: to() gives \p phase the
 *        time since the previous call (or the pass's start).
 */
struct PassPhases {
    enum Phase {
        Bed,
        Geometry,
        Colors,
        Fields,
        Values,
        Selection,
        Overlays,
        Water,
        Streaks,
        Count
    };
    QElapsedTimer clock;
    qint64 mark = 0;
    std::array<double, Count> ms{};
    PassPhases() { clock.start(); }
    void to(Phase phase)
    {
        const qint64 now = clock.nsecsElapsed();
        ms[phase] += double(now - mark) / 1e6;
        mark = now;
    }
    /*! \brief The pass's time, then each phase's, in ms. */
    QString line() const
    {
        static const char *const names[Count] = {"bed",      "geometry", "colors",
                                                 "fields",   "values",   "selection",
                                                 "overlays", "water",    "streaks"};
        QString out = QStringLiteral("globe view pass: %1 ms (").arg(msOf(clock));
        for (int p = 0; p < Count; ++p)
            out += QStringLiteral("%1%2 %3").arg(p ? QStringLiteral(", ") : QString(),
                                                 QLatin1String(names[p]),
                                                 QString::number(ms[p], 'f', 3));
        return out + QLatin1Char(')');
    }
};

/*!
 * \brief D5-O1 (2026-12-23): a handed-over topology's bed range, standing in for the layer's
 *        bed (LayerMeshBed, the same range once the layer has adopted it) where only the range
 *        counts: the ground's kind (HeightField::kind) and the datum.
 */
class BedRange final : public MeshBedProvider
{
public:
    explicit BedRange(const std::vector<double> &bed)
    {
        for (const double z : bed)
            if (std::isfinite(z)) {
                m_min = std::min(m_min, z);
                m_max = std::max(m_max, z);
            }
    }
    [[nodiscard]] std::optional<double> bedAt(double, double) const override
    {
        return std::nullopt;
    }
    [[nodiscard]] double minBed() const override { return m_min; }
    [[nodiscard]] double maxBed() const override { return m_max; }
    [[nodiscard]] double cellMeters() const override { return 10.0; }

private:
    double m_min = std::numeric_limits<double>::infinity();
    double m_max = -std::numeric_limits<double>::infinity();
};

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
    // Datum (owner 2026-12-09): the probe's minimum is the datum with a terrain; the probe also
    // decides the surface kind (a terrain has tiles only once probed).
    connect(m_terrain, &TerrainTileSource::baseHeightChanged, this, &GlobeView::syncReference);
    connect(m_terrain, &TerrainTileSource::probed, this, &GlobeView::syncReference);

    m_quick = new QQuickWidget(this);
    m_quick->setObjectName(QStringLiteral("globeSceneHost"));
    m_quick->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_quick->setFocusPolicy(Qt::NoFocus);
    m_quick->setClearColor(QColor(0x04, 0x0a, 0x12));
    m_item = new GlobeSceneItem(m_quick->quickWindow()->contentItem());
    m_item->setCamera(m_camera);
    m_item->setImageSource(m_imagery);
    m_item->setHeightSource(m_terrain);
    connect(m_item, &GlobeSceneItem::frameRendered, this, &GlobeView::onFrameRendered); // C-6 M2
    // P3.4: picks meet the terrain, and the network sits on it (rebuilt as its tiles arrive).
    m_heightField.setProvider(m_terrain);
    m_heightField.setMeshBed(&m_meshBed); // Datum: the 2D mesh's bed is the ground without a DEM
    m_camera->setHeightField(&m_heightField);
    connect(m_terrain, &TerrainTileSource::tileReady, this, &GlobeView::onTerrainTileReady);

    m_overlay = new SceneOverlayWidget(this);
    m_marker = new ModelMarker(this);
    m_marker->hide();
    connect(m_marker, &ModelMarker::flyRequested, this, &GlobeView::flyToModel);

    // The 3D view's chrome over the scene, the tool feedback and the marker (spec 2, 4 and 5).
    m_readout = new ui::ViewReadout(this);
    m_lockChip = new ui::PlanLockChip(this, m_camera);
    connect(m_lockChip, &ui::PlanLockChip::lockRequested, this,
            [this] { m_navigation->changeMode(SceneCameraModel::Mode::Plan, true); });
    m_onlinePrompt = new ui::OnlineTerrainPrompt(this);
    connect(m_terrain, &TerrainTileSource::probed, m_readout, qOverload<>(&QWidget::update));
    m_viewControls = new ui::ViewControlsOverlay(this, m_camera, m_navigation);
    connect(m_viewControls, &ui::ViewControlsOverlay::escaped, this,
            [this] { setFocus(Qt::ShortcutFocusReason); });
    connect(m_viewControls, &ui::ViewControlsOverlay::coveredRectChanged, this,
            &GlobeView::updateControlsArea);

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
        // P5.8: the markers and the arrows follow the footprint and the scale.
        if (m_meshVertices || m_meshArrows) {
            m_meshOverlaysDirty = true;
            m_meshTimer->start();
        }
    });
    m_imageryTimer = new QTimer(this);
    m_imageryTimer->setSingleShot(true);
    m_imageryTimer->setInterval(0);
    connect(m_imageryTimer, &QTimer::timeout, this, &GlobeView::syncImagery);
    m_networkTimer = new QTimer(this);
    m_networkTimer->setSingleShot(true);
    m_networkTimer->setInterval(0);
    connect(m_networkTimer, &QTimer::timeout, this, &GlobeView::rebuildNetwork);
    // Owner 2026-12-09: the canvas's zoom commands (Zoom to Layer, Zoom to Selection, Zoom to
    // Full Extent) frame this view while it is shown, as they frame the 2D map.
    connect(canvas, &MapCanvas::zoomFramed, this, [this](const MapExtent &framed) {
        if (m_shown)
            setExtent(framed);
    });
    connect(canvas, &MapCanvas::boundsFramed, this, [this](const MapExtent &bounds) {
        Vec3d target;
        double range = 0.0;
        if (!m_shown || !viewOf(bounds, target, range))
            return;
        m_cameraOwned = true;
        m_navigation->stopAnimation();
        m_camera->lookAt(target, range, m_camera->heading(), m_camera->tilt());
    });
    m_meshTimer = new QTimer(this);
    m_meshTimer->setSingleShot(true);
    m_meshTimer->setInterval(0);
    connect(m_meshTimer, &QTimer::timeout, this, &GlobeView::rebuildMesh);
    // P5.8c: the streaks run on 2D's clock while the view is shown (the canvas's stops under it).
    m_streakTimer = new QTimer(this);
    m_streakTimer->setObjectName(QStringLiteral("globeStreakTimer"));
    m_streakTimer->setInterval(16);
    m_streakTimer->setTimerType(Qt::PreciseTimer);
    connect(m_streakTimer, &QTimer::timeout, this, &GlobeView::stepStreaks);
    m_drapeTimer = new QTimer(this);
    m_drapeTimer->setSingleShot(true);
    m_drapeTimer->setInterval(kDrapeSettleMs);
    connect(m_drapeTimer, &QTimer::timeout, this, &GlobeView::onDrapeSettled);
    // Scalability S2 (B3): the locator comes from a worker; the prism stays on request.
    m_prismGround = qEnvironmentVariable("SWMMVIS_MESH_GROUND") == QLatin1String("prism");
    m_meshLocatorWatcher = new QFutureWatcher<MeshLocatorResult>(this);
    connect(m_meshLocatorWatcher, &QFutureWatcherBase::finished, this,
            &GlobeView::onMeshLocatorReady);
    m_meshGeometryWatcher = new QFutureWatcher<MeshGeometryResult>(this); // S5b
    connect(m_meshGeometryWatcher, &QFutureWatcherBase::finished, this,
            &GlobeView::onMeshGeometryReady);
    m_meshEarlyWatcher = new QFutureWatcher<MeshGeometryResult>(this); // D5-O1
    connect(m_meshEarlyWatcher, &QFutureWatcherBase::finished, this,
            &GlobeView::onMeshEarlyGeometryReady);
    m_meshBandsWatcher = new QFutureWatcher<MeshBandsResult>(this);
    connect(m_meshBandsWatcher, &QFutureWatcherBase::finished, this, &GlobeView::onMeshBandsReady);
    m_waterWatcher = new QFutureWatcher<std::shared_ptr<const WaterSnapshot>>(this); // S5e
    connect(m_waterWatcher, &QFutureWatcherBase::finished, this, &GlobeView::onWaterReady);
    m_waterLevelsWatcher = new QFutureWatcher<std::shared_ptr<const WaterLevelsSnapshot>>(this);
    connect(m_waterLevelsWatcher, &QFutureWatcherBase::finished, this,
            &GlobeView::onWaterLevelsReady);
    m_waterTimer = new QTimer(this);
    m_waterTimer->setInterval(16); // P5.7d: the ripples at 60 Hz (F7)
    connect(m_waterTimer, &QTimer::timeout, this, &GlobeView::advanceWaterClock);

    connect(m_camera, &SceneCameraModel::changed, this, &GlobeView::onCameraChanged);
    connect(canvas, &MapCanvas::canvasSRSChanged, this, [this] {
        rebuildFrame();
        scheduleImagerySync();
    });
    connect(canvas, &MapCanvas::activeToolChanged, this, [this](OpenSWMMVisMapTool *tool) {
        if (m_shown)
            attachTool(tool);
        offerPlanLock(tool);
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
    connect(canvas, &MapCanvas::layerRemoved, this, &GlobeView::invalidateMeshSource);
    connect(canvas, &MapCanvas::layerRemoved, this, &GlobeView::invalidateParticles);
    connect(canvas, &MapCanvas::layerOrderChanged, this, &GlobeView::scheduleImagerySync);
    connect(canvas, &MapCanvas::layerOrderChanged, this, &GlobeView::invalidateResultColors);
    connect(canvas, &MapCanvas::layerOrderChanged, this, &GlobeView::invalidateMeshSource);
    connect(canvas, &MapCanvas::extentChanged, this, [this] {
        if (!m_cameraOwned)
            followCanvas();
    });
    // R23: the surface follows the 2D map's background until a color is chosen.
    connect(canvas, &MapCanvas::backgroundColorChanged, this, &GlobeView::syncRelief);
    for (OpenSWMMVisLayer *layer : canvas->layers())
        watchLayer(layer);

    canvas->installEventFilter(this);
    setGeometry(canvas->rect());
    rebuildFrame();
    syncImagery();
    syncLighting();
    connect(PreferencesManager::instance(), &PreferencesManager::preferenceChanged, this,
            [this](const QString &group, const QString &) {
                if (group == QLatin1String("View3D"))
                    syncLighting();
            });
    syncRelief(); // R23: the default display (no world, the map's background) before a model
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
    // S2 (B3): a locator build still running finishes on its own (it holds copies only); its
    // result is not wanted.
    disconnect(m_meshLocatorWatcher, nullptr, this, nullptr);
    if (m_meshLocatorPending)
        m_meshLocatorWatcher->waitForFinished();
    disconnect(m_meshGeometryWatcher, nullptr, this, nullptr); // S5b: likewise
    if (m_meshGeometryPending) {
        m_meshGeometryWatcher->waitForFinished();
        keepMeshLocatorJob(m_meshGeometryWatcher->result().locator);
        keepWaterJob(m_meshGeometryWatcher->result().water); // S5e
    }
    // D5-O1: and the geometries started from a handed-over topology (pending, or dropped), then
    // their locators and waters below.
    disconnect(m_meshEarlyWatcher, nullptr, this, nullptr);
    if (m_meshEarlyPending)
        keepMeshEarlyJob(m_meshEarlyWatcher->future());
    for (QFuture<MeshGeometryResult> &job : m_meshEarlyJobs) {
        job.waitForFinished();
        keepMeshLocatorJob(job.result().locator);
        keepWaterJob(job.result().water);
    }
    disconnect(m_meshBandsWatcher, nullptr, this, nullptr);
    if (m_meshBandsPending)
        m_meshBandsWatcher->waitForFinished();
    // Owner 2026-12-12: and every locator started beside a geometry (the geometry landed, not yet
    // adopted, or dropped): each reads the relief, which holds this view's terrain.
    for (QFuture<MeshLocatorResult> &job : m_meshLocatorJobs)
        job.waitForFinished();
    // S5e (2026-12-13): and every water started beside a geometry (pending, or dropped).
    disconnect(m_waterWatcher, nullptr, this, nullptr);
    for (QFuture<std::shared_ptr<const WaterSnapshot>> &job : m_waterJobs)
        job.waitForFinished();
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
    ++m_frameRevision; // S5b: a geometry built in the old frame is not this one's
    m_camera->setFrame(m_frame.get());
    m_cameraOwned = false;
    m_lastMapX = m_lastMapY = 0.0;
    m_modelExtent.reset();
    m_extent.reset();
    m_drapes.clear();  // P3.5: built against the frame
    m_meshBed.clear(); // Datum: the sampler converts through the frame; rebuildMesh re-sets it
    followCanvas();
    invalidateNetwork();
    invalidateMesh();
}

void GlobeView::watchLayer(OpenSWMMVisLayer *layer)
{
    if (!layer)
        return;
    connect(layer, &OpenSWMMVisLayer::visibilityChanged, this, &GlobeView::scheduleImagerySync,
            Qt::UniqueConnection);
    connect(layer, &OpenSWMMVisLayer::opacityChanged, this, &GlobeView::scheduleImagerySync,
            Qt::UniqueConnection);
    // I2: an imagery layer's surface (not shown in 3D leaves the imagery).
    connect(layer, &OpenSWMMVisLayer::sceneSurfaceChanged, this, &GlobeView::scheduleImagerySync,
            Qt::UniqueConnection);
    // The model's extent arrives after the layer (and the canvas's CRS): the marker re-reads it.
    connect(layer, &OpenSWMMVisLayer::extentChanged, this, [this] {
        m_modelExtent.reset();
        updateMarker();
    });
    if (auto *tiles = qobject_cast<XYZTileLayer *>(layer))
        connect(tiles, &XYZTileLayer::basemapRenderParamsChanged, this,
                &GlobeView::scheduleImagerySync, Qt::UniqueConnection);
    // I1: a WMTS or WMS layer's drape follows its service choices.
    if (auto *wmts = qobject_cast<WMTSLayer *>(layer)) {
        connect(wmts, &WMTSLayer::capabilitiesFetched, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(wmts, &WMTSLayer::activeLayerIdChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(wmts, &WMTSLayer::activeTileMatrixSetChanged, this,
                &GlobeView::onDrapedLayerChanged, Qt::UniqueConnection);
        connect(wmts, &WMTSLayer::activeStyleChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(wmts, &WMTSLayer::imageFormatChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
    }
    if (auto *wms = qobject_cast<WMSLayer *>(layer)) {
        connect(wms, &WMSLayer::capabilitiesFetched, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(wms, &WMSLayer::activeLayerNameChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(wms, &WMSLayer::activeStyleChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(wms, &WMSLayer::imageFormatChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(wms, &WMSLayer::transparentChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
        connect(wms, &WMSLayer::wmsVersionChanged, this, &GlobeView::onDrapedLayerChanged,
                Qt::UniqueConnection);
    }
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
        // P4.6d (R14): its lines and points (the drape has its polygons).
        connect(vector, &GISVectorLayer::symbolChanged, this, &GlobeView::invalidateVectors,
                Qt::UniqueConnection);
        connect(vector, &GISVectorLayer::filterExpressionChanged, this,
                &GlobeView::invalidateVectors, Qt::UniqueConnection);
        connect(vector, &GISVectorLayer::openFinished, this, &GlobeView::invalidateVectors,
                Qt::UniqueConnection);
        connect(vector, &OpenSWMMVisLayer::srsChanged, this, &GlobeView::invalidateVectors,
                Qt::UniqueConnection);
        connect(vector, &GISVectorLayer::selectionChanged, this, &GlobeView::invalidateVectors,
                Qt::UniqueConnection);
        connect(vector, &OpenSWMMVisLayer::visibilityChanged, this, &GlobeView::invalidateVectors,
                Qt::UniqueConnection);
        connect(vector, &OpenSWMMVisLayer::opacityChanged, this, &GlobeView::invalidateVectors,
                Qt::UniqueConnection);
        if (auto *features = qobject_cast<FeatureLayer *>(vector))
            connect(features, &FeatureLayer::featuresChanged, this, &GlobeView::invalidateVectors,
                    Qt::UniqueConnection);
        invalidateVectors();
    }
    if (auto *results = qobject_cast<SWMMResultsLayer *>(layer)) {
        // P4.6a (R11): the network takes the colors the results layer paints. A step, a style or
        // renderer change and a range scan's end all repaint it; showing it makes it the
        // topmost.
        connect(results, &OpenSWMMVisLayer::repaintRequested, this,
                &GlobeView::invalidateResultColors, Qt::UniqueConnection);
        connect(results, &OpenSWMMVisLayer::visibilityChanged, this,
                &GlobeView::invalidateResultColors, Qt::UniqueConnection);
        connect(results, &OpenSWMMVisLayer::opacityChanged, this,
                &GlobeView::invalidateResultColors, Qt::UniqueConnection);
        // C2: a shown row's static style is built into the network: a row's style, visibility or
        // opacity change and the layer's showing rebuild it (a step only recolors).
        for (int c = 0; c < int(SWMMModelLayer::NumCategories); ++c)
            if (OpenSWMM::Render::FeatureSublayer *row =
                    results->featureSublayer(SWMMModelLayer::Category(c)))
                connect(row, &OpenSWMM::Render::ISublayer::invalidated, this,
                        &GlobeView::invalidateNetwork, Qt::UniqueConnection);
        connect(results, &OpenSWMMVisLayer::visibilityChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(results, &OpenSWMMVisLayer::opacityChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        invalidateNetwork();
        invalidateResultColors();
    }
    if (auto *results2D = qobject_cast<SWMM2DResultsLayer *>(layer)) {
        // P5.3: the 2D mesh on the globe. A new source or the frame rebuilds the geometry; a
        // step, a row or style change (repaintRequested) recolors; the highlights reflag.
        connect(results2D, &SWMM2DResultsLayer::sourceChanged, this, &GlobeView::invalidateMesh,
                Qt::UniqueConnection);
        connect(results2D, &OpenSWMMVisLayer::visibilityChanged, this,
                &GlobeView::invalidateMeshSource, Qt::UniqueConnection);
        connect(results2D, &OpenSWMMVisLayer::opacityChanged, this,
                &GlobeView::invalidateMeshSource, Qt::UniqueConnection);
        connect(results2D, &SWMM2DResultsLayer::currentTimeChanged, this,
                &GlobeView::invalidateMeshStep, Qt::UniqueConnection); // S3
        connect(results2D, &SWMM2DResultsLayer::resultSublayersChanged, this,
                &GlobeView::invalidateMeshColors, Qt::UniqueConnection);
        connect(results2D, &SWMM2DResultsLayer::rendererChanged, this,
                &GlobeView::invalidateMeshColors, Qt::UniqueConnection);
        connect(results2D, &OpenSWMMVisLayer::repaintRequested, this,
                &GlobeView::invalidateMeshColors, Qt::UniqueConnection);
        connect(results2D, &SWMM2DResultsLayer::highlightedCellsChanged, this,
                &GlobeView::invalidateMeshSelection, Qt::UniqueConnection);
        connect(results2D, &SWMM2DResultsLayer::topologyHandedOver, this,
                &GlobeView::onMeshTopologyHandedOver, Qt::UniqueConnection); // D5-O1
        invalidateMesh();
    }
    if (auto *trace = qobject_cast<particles::ParticleTraceLayer *>(layer)) {
        // Particle Tracer: the particles follow the trace's frame (the results' step), its style
        // (repaintRequested) and its showing.
        connect(trace, &particles::ParticleTraceLayer::currentFrameChanged, this,
                &GlobeView::invalidateParticles, Qt::UniqueConnection);
        connect(trace, &OpenSWMMVisLayer::repaintRequested, this, &GlobeView::invalidateParticles,
                Qt::UniqueConnection);
        connect(trace, &OpenSWMMVisLayer::visibilityChanged, this, &GlobeView::invalidateParticles,
                Qt::UniqueConnection);
        connect(trace, &OpenSWMMVisLayer::opacityChanged, this, &GlobeView::invalidateParticles,
                Qt::UniqueConnection);
        invalidateParticles();
    }
    if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer)) {
        // P5.5 (R2): a mesh layer is drawn alone, or as the terrain under the results. Its
        // geometry (late from a progressive load) rebuilds; a row, style, edit or highlight
        // change (repaintRequested) recolors and reflags.
        connect(mesh, &SWMM2DMeshLayer::sceneGeometryReady, this, &GlobeView::invalidateMesh,
                Qt::UniqueConnection);
        connect(mesh, &OpenSWMMVisLayer::visibilityChanged, this, &GlobeView::invalidateMeshSource,
                Qt::UniqueConnection);
        connect(mesh, &OpenSWMMVisLayer::opacityChanged, this, &GlobeView::invalidateMeshSource,
                Qt::UniqueConnection);
        connect(mesh, &OpenSWMMVisLayer::srsChanged, this, &GlobeView::invalidateMesh,
                Qt::UniqueConnection);
        connect(mesh, &OpenSWMMVisLayer::repaintRequested, this, &GlobeView::invalidateMeshColors,
                Qt::UniqueConnection);
        connect(mesh, &OpenSWMMVisLayer::repaintRequested, this,
                &GlobeView::invalidateMeshSelection, Qt::UniqueConnection);
        invalidateMesh();
    }
    if (auto *model = qobject_cast<SWMMModelLayer *>(layer)) {
        // The network on the globe (P4a): what changes the drawing, as the layer emits it. Kind
        // symbol setters emit kindSymbolChanged (B1; onModelSymbolChanged); repaintRequested,
        // which also fires on selection and playback, rebuilds nothing.
        connect(model, &SWMMModelLayer::modelLoaded, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::geometryChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::rendererChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::presentationChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::kindSymbolChanged, this, &GlobeView::onModelSymbolChanged,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::showNodesChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::showLinksChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::showSubcatchmentsChanged, this,
                &GlobeView::invalidateNetwork, Qt::UniqueConnection);
        // Owner 2026-12-10 (W): the subcatchments' ground decal is built with the network, so
        // the fills' changes (geometry, thematic colors) reach it through the rebuild.
        connect(model, &SWMMModelLayer::modelLoaded, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::geometryChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::rendererChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::presentationChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &OpenSWMMVisLayer::visibilityChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &OpenSWMMVisLayer::opacityChanged, this, &GlobeView::invalidateNetwork,
                Qt::UniqueConnection);
        connect(model, &SWMMModelLayer::selectionChanged, m_networkTimer,
                qOverload<>(&QTimer::start), Qt::UniqueConnection);
        // P4.3: the overlay's labels follow the label settings.
        connect(model, &SWMMModelLayer::showLabelsChanged, m_overlay, qOverload<>(&QWidget::update),
                Qt::UniqueConnection);
        connect(model, &OpenSWMMVisLayer::labelConfigChanged, m_overlay,
                qOverload<>(&QWidget::update), Qt::UniqueConnection);
        invalidateNetwork();
    }
}

void GlobeView::invalidateNetwork()
{
    m_networkDirty = true;
    m_vectorsDirty = true; // P4.6d: the surface, frame or layers under the GIS lines changed too
    m_networkTimer->start();
}

void GlobeView::invalidateResultColors()
{
    m_resultColorsDirty = true;
    m_networkTimer->start();
}

void GlobeView::invalidateVectors()
{
    m_vectorsDirty = true;
    m_networkTimer->start();
}

void GlobeView::rebuildVectors()
{
    if (!m_vectorsDirty)
        return;
    m_vectorsDirty = false;
    QList<GISVectorLayer *> layers; // bottom first
    for (OpenSWMMVisLayer *layer : m_canvas->layers())
        if (auto *vector = qobject_cast<GISVectorLayer *>(layer))
            layers.append(vector);
    m_vectors = m_frame
                    ? buildVectorSnapshot(layers, *m_frame, m_canvas->canvasSRS(), &m_heightField)
                    : nullptr;
    m_item->setVectors(m_vectors);
}

void GlobeView::invalidateMesh()
{
    m_meshDirty = true;
    m_meshRecolor = true; // a layer, its visibility or its source may change the colors
    m_meshParked.reset(); // Scalability S1: a kept geometry is not the layer's anymore
    m_meshParkedSource = nullptr;
    m_meshTimer->start();
}

void GlobeView::invalidateMeshSource()
{
    m_meshColorsDirty = true; // the rows under the results follow the mesh layer's showing
    m_meshSelectionDirty = true;
    m_meshTimer->start();
}

GlobeView::MeshPlacementKey GlobeView::meshPlacementKey(double metersPerUnit) const
{
    MeshPlacementKey key;
    key.kind = int(m_heightField.kind());
    key.onGround = m_heightField.meshOnGround();
    key.exaggeration = m_heightField.exaggeration();
    key.baseHeight = m_heightField.baseHeight();
    key.metersPerUnit = metersPerUnit;
    key.terrainRevision = m_terrain->drapeRevision();
    key.frameRevision = m_frameRevision; // S5b
    return key;
}

void GlobeView::invalidateMeshPlacement()
{
    m_meshDirty = true; // the same cells keep their colors (M2)
    m_meshTimer->start();
}

void GlobeView::invalidateMeshColors()
{
    // S3: the repaint the layer emits right after a step's currentTimeChanged is the step's own
    // (the same publish), not a restyle: the step path decides whether the colors are rebuilt.
    if (m_meshStepRepaints > 0) {
        --m_meshStepRepaints;
        m_meshTimer->start();
        return;
    }
    m_meshColorsDirty = true;
    m_meshTimer->start();
}

void GlobeView::invalidateMeshStep()
{
    m_meshStepDirty = true;
    ++m_meshStepRepaints;
    QMetaObject::invokeMethod(this, [this] { m_meshStepRepaints = 0; }, Qt::QueuedConnection);
    m_meshTimer->start();
}

void GlobeView::invalidateMeshSelection()
{
    m_meshSelectionDirty = true;
    m_meshTimer->start();
}

SWMM2DResultsLayer *GlobeView::mesh2DLayer() const
{
    const QList<OpenSWMMVisLayer *> &layers = m_canvas->layers(); // Bottom to top.
    for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
        auto *results = qobject_cast<SWMM2DResultsLayer *>(*it);
        if (results && results->isVisible() && results->opacity() > 0.0)
            return results;
    }
    return nullptr;
}

SWMM2DMeshLayer *GlobeView::meshLayer2D() const
{
    const QList<OpenSWMMVisLayer *> &layers = m_canvas->layers(); // Bottom to top.
    for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
        auto *mesh = qobject_cast<SWMM2DMeshLayer *>(*it);
        if (mesh && mesh->isVisible() && mesh->opacity() > 0.0)
            return mesh;
    }
    return nullptr;
}

double GlobeView::meshMetersPerUnit(const SWMM2DMeshLayer &mesh) const
{
    // The network's rule (networksnapshot.cpp), unless the mesh declares itself SI.
    if (mesh.meshUnitsSI())
        return 1.0;
    const auto *model = qobject_cast<const SWMMModelLayer *>(modelLayer());
    if (!model)
        return 1.0;
    const QString flowUnits =
        model->getOption(QByteArrayLiteral("FLOW_UNITS"), QStringLiteral("CFS")).toUpper();
    return (flowUnits == QLatin1String("CMS") || flowUnits == QLatin1String("LPS") ||
            flowUnits == QLatin1String("MLD"))
               ? 1.0
               : core::units::kFtToM;
}

void GlobeView::rebuildMesh()
{
    if (!m_shown)
        return; // Built when the view shows (setShownOverCanvas).
    PassPhases phases; // S5e E4: its timing line under OPENSWMM_RENDER_PERF=1
    // P5.5: the results draw the mesh when shown, over the mesh layer's rows; else the mesh layer.
    SWMM2DResultsLayer *results = mesh2DLayer();
    holdWholeSurface(results); // S5e: not the region a 2D Canvas zoomed in fits
    SWMM2DMeshLayer *mesh = results ? nullptr : meshLayer2D();
    QObject *source = results ? static_cast<QObject *>(results) : mesh;
    if (!source || !m_frame) {
        if (m_meshSnapshot || m_meshColors || m_meshSelection || m_meshVertices || m_meshArrows ||
            m_meshStreaks) {
            // Scalability S1: the layer may be hidden only; its geometry waits for its return.
            if (m_meshSnapshot && m_meshSource) {
                m_meshParked = m_meshSnapshot;
                m_meshParkedSource = m_meshSource;
            }
            m_meshSnapshot.reset();
            m_meshColors.reset();
            m_meshFields.reset();
            m_meshValues.reset(); // S3
            m_meshLabels.reset();
            m_meshSelection.reset();
            m_meshVertices.reset();
            m_meshArrows.reset();
            m_meshStreaks.reset();
            m_item->setMesh(nullptr);
            m_item->setMeshLocator(nullptr); // S2: kept with the parked geometry
            m_item->setMeshLocatorBands(nullptr);
            m_meshBands.reset();
            m_item->setMeshColors(nullptr);
            m_item->setMeshSelection(nullptr);
            m_item->setMeshFields(nullptr);
            m_item->setMeshValues(nullptr); // S3
            m_item->setMeshVertices(nullptr);
            m_item->setMeshArrows(nullptr);
            m_item->setMeshStreaks(nullptr);
            scheduleImagerySync(); // the terrain mask goes with the mesh
            m_overlay->update();   // D4: the labels go with it
        }
        // The kept geometry goes with its layer; while it waits the terrain still counts the
        // tiles stored under it (drapeRevision, part of its placement).
        auto *parked = qobject_cast<OpenSWMMVisLayer *>(m_meshParkedSource.data());
        if (!m_frame || !parked || !m_canvas->layers().contains(parked)) {
            m_meshParked.reset();
            m_meshParkedSource = nullptr;
            m_meshLocator.reset();
            m_terrain->setDrapeExtent(std::nullopt);
        }
        m_meshSource = nullptr;
        m_meshGeometryDone.reset(); // S5b: a geometry landed for it goes with it
        dropMeshEarly();            // D5-O1: likewise
        m_waterPending = false;     // S5e: and a water landing for it
        m_meshBed.clear(); // Datum: no mesh, no bed under the network
        syncReference();
        m_meshDirty = m_meshColorsDirty = m_meshSelectionDirty = m_meshOverlaysDirty = false;
        m_meshStepDirty = false;
        m_streakTimer->stop();
        publishWater(nullptr);
        publishParticles(); // on the terrain, without a mesh
        return;
    }
    // Owner 2026-12-10: the cells are drawn in 3D wherever the mesh is placed. On the ground
    // (Draped) their vertices stand on the displayed terrain
    // (MeshSnapshot::onGround; the drape painted into the imagery blurred them), else at the bed.
    // The layer's geometry can land after the layer (an async source): the revision tells.
    const quint64 geomRevision = results ? results->geomRevision() : mesh->geomRevision();
    if (m_meshDirty || !m_meshSnapshot || m_meshSource != source ||
        m_meshSnapshot->geomRevision != geomRevision) {
        // The mesh sits on the terrain (owner 2026-12-08, option 1): the tiles under it re-place
        // it. The revision is taken before the build, so a tile stored meanwhile rebuilds.
        const OpenSWMMVisLayer *layer =
            results ? static_cast<const OpenSWMMVisLayer *>(results) : mesh;
        m_terrain->setDrapeExtent(
            m_frame->isGlobe() ? geodeticBounds(m_canvas->layerExtentInCanvasCRS(layer), *m_frame)
                               : std::nullopt);
        // Datum (owner 2026-12-09): without a terrain the bed is the ground under the network,
        // and the datum follows it; set before the build so the mesh stands about the new datum.
        // A new bed re-places the network (its stems, rings and glyphs meet the bed).
        const bool bedChanged =
            m_meshBed.source() != source || m_meshBed.geomRevision() != geomRevision;
        phases.to(PassPhases::Geometry);
        if (results)
            m_meshBed.setResults(results, m_frame.get());
        else
            m_meshBed.setMesh(mesh, meshMetersPerUnit(*mesh), m_frame.get());
        phases.to(PassPhases::Bed);
        syncReference();
        if (bedChanged)
            invalidateNetwork();
        MeshPlacementKey key = meshPlacementKey(mesh ? meshMetersPerUnit(*mesh) : 1.0);
        m_meshTerrainRevision = key.terrainRevision;
        // S2 (B3): on the ground the geometry is the locator's unless the environment keeps the
        // prism (SWMMVIS_MESH_GROUND=prism).
        const MeshGroundGeometry geometry =
            m_prismGround ? MeshGroundGeometry::Prism : MeshGroundGeometry::Locator;
        // Built without triangles, the geometry holds nothing the terrain places: the tiles
        // stored are no part of its placement (a layer shown again keeps it across them).
        if (meshBuiltWithoutTriangles(*m_frame, &m_heightField, geometry))
            key.terrainRevision = 0;
        // Scalability S1: a layer shown again as it was hidden takes its kept geometry back.
        std::shared_ptr<const MeshSnapshot> fresh;
        std::shared_ptr<const MeshTopology> topology; // S5a: one read, the cells' and the locator's
        QFuture<MeshLocatorResult> located; // S5 (2026-12-12): started beside a bare geometry
        QFuture<std::shared_ptr<const WaterSnapshot>> water; // S5e (2026-12-13): beside it
        const bool reused = m_meshParked && m_meshParkedSource == source &&
                            m_meshParked->geomRevision == geomRevision && key == m_meshKey;
        // S5b (2026-12-12): a bare geometry (the 10M path: 1-2 s of the GUI thread there) is
        // built on a worker and adopted when it lands; triangles are built here, as before.
        const MeshGeometryJob job{source, geomRevision, key};
        // D5-O1 (2026-12-23): a geometry started from the topology the layer's worker handed over
        // is this pass's once the layer has adopted that build (the same launch, its reserved
        // revision) for this placement; while the build runs it waits (the passes for the empty
        // layer, with their own placement, leave it); else it goes, and the geometry is built
        // from a read as before.
        bool early = false;
        if (m_meshEarlyPending || m_meshEarlyDone) {
            const bool launch = results && m_meshEarlyJob.source == source &&
                                results->sceneBuildGeneration() == m_meshEarlyGeneration;
            if (launch && geomRevision == m_meshEarlyJob.geomRevision && m_meshEarlyJob.key == key)
                early = true;
            else if (!launch || geomRevision >= m_meshEarlyJob.geomRevision)
                dropMeshEarly();
        }
        bool fromHandOver = false;
        bool landed = true;
        if (reused) {
            fresh = std::move(m_meshParked);
        } else if (meshBuiltWithoutTriangles(*m_frame, &m_heightField, geometry)) {
            // D5-O1 (A/B 2026-12-23): shown with the layer's first frame, not before it: a pass
            // before it builds the cells' fields and water from no values, on this thread.
            const bool firstFrameComing =
                results && results->currentTimeIndex() < 0 && results->requestedTimeIndex() >= 0;
            if (early && m_meshEarlyDone && !firstFrameComing) {
                m_meshGeometryDone = std::move(m_meshEarlyDone);
                m_meshEarlyDone.reset();
                m_meshGeometryDoneJob = job;
                fromHandOver = true;
            }
            if (m_meshGeometryDone && m_meshGeometryDoneJob == job) {
                fresh = std::move(m_meshGeometryDone->snapshot);
                topology = std::move(m_meshGeometryDone->topology);
                located = m_meshGeometryDone->locator;
                water = m_meshGeometryDone->water;
                m_meshTopologyOffGui = m_meshGeometryDone->topologyOffGui;
                m_meshGeometryOffGui = m_meshGeometryDone->snapshotOffGui;
                m_meshFromHandOver = fromHandOver;
                if (renderPerf())
                    qCInfo(lcViewPerf).noquote()
                        << QStringLiteral("globe mesh geometry: %1 cells shown %2 ms after its "
                                          "request")
                               .arg(fresh ? fresh->cellCount : 0)
                               .arg(msOf(m_meshRequestClock));
            } else {
                // One job at a time (the destructor waits for it): another geometry's is asked
                // for when the running one lands (onMeshGeometryReady).
                landed = false;
                if (!m_meshGeometryPending && !early) // D5-O1: the early one lands for it
                    startMeshGeometry(results, mesh, job);
            }
        } else {
            ++m_meshGeometryBuilds;
            ++m_meshTopologyBuilds;
            topology = std::make_shared<const MeshTopology>(
                results ? meshTopology(*results) : meshTopology(*mesh, key.metersPerUnit));
            fresh = buildMeshSnapshot(*topology, *m_frame, &m_heightField, geometry);
            m_meshTopologyOffGui = m_meshGeometryOffGui = false;
            m_meshFromHandOver = false;
        }
        m_meshGeometryDone.reset(); // adopted, or another geometry's
        m_meshParked.reset();
        m_meshParkedSource = nullptr;
        if (!landed) {
            // S5b: while it is built the same cells in the same frame (a re-placement) keep
            // drawing the current geometry; other cells go, with their locator.
            if (m_meshSnapshot &&
                (m_meshSource != source || m_meshSnapshot->geomRevision != geomRevision ||
                 m_meshKey.frameRevision != key.frameRevision)) {
                m_meshSnapshot.reset();
                m_meshLocator.reset();
                m_meshBands.reset();
                m_item->setMesh(nullptr);
                m_item->setMeshLocator(nullptr);
                m_item->setMeshLocatorBands(nullptr);
            }
            m_meshSource = source;
        } else {
            // S5e: the same cells in the same frame keep the water they show while the one built
            // beside the new geometry is pending (a re-placement); other cells' water goes.
            const bool sameWaterCells = m_waterSnapshot && m_meshSource == source &&
                                        m_waterSnapshot->geomRevision == geomRevision &&
                                        m_meshKey.frameRevision == key.frameRevision;
            m_meshKey = key;
            // Owner 2026-12-10: terrain tiles landing under the mesh re-place its vertices only.
            // The same cells (the source, its geometry revision, the cell and edge counts) keep
            // their colors, fields and labels; the selection's markers and the overlays move
            // with them.
            const bool sameCells = !m_meshRecolor && m_meshSnapshot && fresh &&
                                   m_meshSource == source &&
                                   m_meshSnapshot->cellCount == fresh->cellCount &&
                                   m_meshSnapshot->geomRevision == fresh->geomRevision &&
                                   m_meshSnapshot->edgeSlopes.size() == fresh->edgeSlopes.size();
            m_meshRecolor = false;
            // S2: another layer's geometry drops the locator; a kept geometry returning to its
            // layer (m_meshSource is null while it is hidden) keeps it, as it keeps the geometry.
            if (m_meshSource != source && !reused)
                m_meshLocator.reset();
            // S5 (2026-12-12): the locator started beside the geometry, for the placement both
            // were built for (the job's). Done, it comes with the geometry (rebuildMeshLocator
            // hands it on); else it is the locator job pending (onMeshLocatorReady adopts it).
            if (located.isValid() && located.isFinished()) {
                // C-6 M2: taken, so no copy of the job's future keeps the whole locator.
                const MeshLocatorResult built = located.takeResult();
                m_meshLocator = built.locator;
                m_meshBands = built.bands;
                m_meshBandsOffGui = built.bands && built.offGui;
                m_meshBandsWithLocator = built.bands != nullptr;
                m_meshLocatorOffGui = built.offGui;
                m_meshLocatorWithGeometry = true;
                m_meshLocatorExaggeration = key.exaggeration;
                m_meshLocatorBaseHeight = key.baseHeight;
                m_meshLocatorMetersPerUnit = key.metersPerUnit;
                if (renderPerf())
                    qCInfo(lcViewPerf).noquote()
                        << QStringLiteral("globe mesh locator: shown %1 ms after the geometry's "
                                          "request")
                               .arg(msOf(m_meshRequestClock));
            } else if (located.isValid()) {
                // Owner 2026-12-13: a job it replaces is still waited for at close.
                if (m_meshLocatorPending)
                    keepMeshLocatorJob(m_meshLocatorWatcher->future());
                m_meshLocatorJob = {geomRevision, key.exaggeration, key.baseHeight,
                                    key.metersPerUnit};
                m_meshLocatorJobSource = source;
                m_meshLocatorJobWithGeometry = true;
                m_meshLocatorPending = true;
                m_meshLocatorWatcher->setFuture(located);
            }
            m_meshSnapshot = std::move(fresh);
            m_meshSource = source;
            m_meshDirty = false;
            // S5e (2026-12-13): the water built beside it: done, it comes with it (publishWater
            // finds it current); else it lands later (onWaterReady), and meanwhile publishWater
            // builds none. Without one, publishWater builds it in this pass, as before. Another
            // geometry's still pending is not wanted (onMeshGeometryReady keeps it for the close).
            m_waterPending = false;
            if (water.isValid() && water.isFinished()) {
                // C-6 M2: taken, so no copy of the job's future keeps the whole water.
                if (std::shared_ptr<const WaterSnapshot> built = water.takeResult()) {
                    m_waterSnapshot = std::move(built);
                    m_waterFromJob = true;
                    m_waterMeshRevision = m_meshSnapshot->revision;
                    keepWaterLevelsFor(*m_waterSnapshot);
                    m_item->setWater(m_waterSnapshot);
                    if (renderPerf())
                        qCInfo(lcViewPerf).noquote()
                            << QStringLiteral("globe water: shown %1 ms after the geometry's "
                                              "request")
                                   .arg(msOf(m_meshRequestClock));
                }
            } else if (water.isValid()) {
                m_waterPending = true;
                m_waterWatcher->setFuture(water);
                if (!sameWaterCells && (m_waterSnapshot || m_waterLevels)) {
                    m_waterSnapshot.reset();
                    m_waterLevels.reset();
                    m_item->setWater(nullptr);
                    m_item->setWaterLevels(nullptr);
                }
            }
            if (!sameCells)
                m_meshColorsDirty = true;
            m_meshSelectionDirty = m_meshOverlaysDirty = true;
            m_item->setMesh(m_meshSnapshot);
            rebuildMeshLocator(results, mesh, key.metersPerUnit, std::move(topology));
        }
    }
    phases.to(PassPhases::Geometry);
    // S3 (2026-12-12): with the mesh on the ground in the fast regime the depth displays are
    // drawn from the values on the GPU (buildMeshValues, buildMeshFields(valuesOnGpu)); a step
    // then refreshes the values and the fields (no arrays) and leaves cell colors that hold
    // nothing of the step as they are (the same object, no build). Elsewhere a step recolors.
    const bool valuesOnGpu = results && m_meshSnapshot &&
                             (m_meshSnapshot->onGround || m_meshSnapshot->ownDepth) && // S4
                             results->fastSurfaceValues() != nullptr;
    const bool stepOnly = m_meshStepDirty && !m_meshColorsDirty && valuesOnGpu && m_meshColors &&
                          !m_meshColors->stepsWithTime;
    if (m_meshStepDirty && !stepOnly)
        m_meshColorsDirty = true;
    m_meshStepDirty = false;
    const auto adoptFields = [&](std::shared_ptr<const MeshFieldsSnapshot> fields) {
        if (!sameMeshFields(m_meshFields.get(), fields.get())) {
            m_meshFields = std::move(fields);
            m_item->setMeshFields(m_meshFields);
        }
        // D4: the value labels 2D draws at the step, the isolines' along the lines drawn.
        const bool labeled = m_meshLabels != nullptr;
        m_meshLabels =
            m_meshSnapshot && results ? buildMeshLabels(*results, m_meshFields.get()) : nullptr;
        if (labeled || m_meshLabels)
            m_overlay->update();
    };
    // P5.8: the vertex and vector rows restyle and step with the colors (the same layer signals)
    // and follow the view.
    if (m_meshColorsDirty || stepOnly)
        m_meshOverlaysDirty = true;
    if (stepOnly) {
        adoptFields(buildMeshFields(*results, true));
        phases.to(PassPhases::Fields);
    } else if (m_meshColorsDirty) {
        ++m_meshColorBuilds;
        // C6b: with the snapshot, the colors carry the edge row's per-edge strokes. Phase D
        // (owner 2026-12-09, "Paint into drape"): the displays 2D draws per pixel are drawn
        // over the cells (MeshPass); the cells carry only the rows under them.
        // Owner 2026-12-10 (selection lag): a highlight change asks for a repaint too; colors
        // and fields equal to the current ones are not adopted, so the item keeps its buffers.
        // Owner 2026-12-11 (I3): with the mesh bed the Ground and imagery painted on it, the
        // mesh layer's flat fill yields to the imagery (the ground decal paints every cell).
        m_imageryOnTheBed = imageryOnTheBed();
        std::shared_ptr<const MeshColorsSnapshot> colors =
            !m_meshSnapshot ? nullptr
            : results       ? buildMeshColors(*results, meshLayer2D(), m_meshSnapshot.get(), true,
                                              m_imageryOnTheBed, valuesOnGpu)
                            : buildMeshColors(*mesh, m_meshSnapshot.get(), m_imageryOnTheBed);
        phases.to(PassPhases::Colors);
        std::shared_ptr<const MeshFieldsSnapshot> fields =
            m_meshSnapshot && results ? buildMeshFields(*results, valuesOnGpu) : nullptr;
        phases.to(PassPhases::Fields);
        m_meshColorsDirty = false;
        if (!sameMeshColors(m_meshColors.get(), colors.get())) {
            m_meshColors = std::move(colors);
            m_item->setMeshColors(m_meshColors);
        }
        phases.to(PassPhases::Colors);
        adoptFields(std::move(fields));
        phases.to(PassPhases::Fields);
    }
    // S3: the values of the step for the GPU, while they are drawn from; the same values (the
    // layer's object) are kept, so a restyle uploads none.
    std::shared_ptr<const MeshValuesSnapshot> values =
        valuesOnGpu && m_meshSnapshot ? buildMeshValues(*results) : nullptr;
    if (!sameMeshValues(m_meshValues.get(), values.get())) {
        m_meshValues = std::move(values);
        m_item->setMeshValues(m_meshValues);
    }
    phases.to(PassPhases::Values);
    if (m_meshSelectionDirty) {
        // Owner 2026-12-10: the shown mesh layer's picked edges and vertices too, mapped onto the
        // geometry (with the results as well); its vertex markers join the rows' below (every
        // signal that reflags also marks the overlays dirty).
        m_meshSelection =
            !m_meshSnapshot ? nullptr
            : results
                ? buildMeshSelection(*results, meshLayer2D(), m_meshSnapshot.get(), m_frame.get(),
                                     &m_heightField)
                : buildMeshSelection(*mesh, m_meshSnapshot.get(), m_frame.get(), &m_heightField);
        m_meshSelectionDirty = false;
        m_item->setMeshSelection(m_meshSelection);
    }
    phases.to(PassPhases::Selection);
    if (m_meshOverlaysDirty) {
        SWMM2DMeshLayer *meshRows = meshLayer2D();
        const MeshViewSampling sampling = meshSampling();
        // On the ground too (owner 2026-12-09: 3D markers standing on the terrain, not painted).
        m_meshVertices =
            buildMeshVertices(results, meshRows, meshRows ? meshMetersPerUnit(*meshRows) : 1.0,
                              sampling, *m_frame, &m_heightField);
        m_meshArrows =
            results ? buildMeshArrows(*results, sampling, *m_frame, &m_heightField) : nullptr;
        m_meshOverlaysDirty = false;
        m_item->setMeshVertices(mergeMeshVertices(m_meshVertices, m_meshSelection.get()));
        m_item->setMeshArrows(m_meshArrows);
    }
    phases.to(PassPhases::Overlays);
    publishWater(results);
    phases.to(PassPhases::Water);
    stepStreaks(); // P5.8c: a row or the layer turned on or off, a step, a style
    publishParticles();
    phases.to(PassPhases::Streaks);
    if (renderPerf())
        qCInfo(lcViewPerf).noquote() << phases.line();
}

void GlobeView::rebuildMeshLocator(SWMM2DResultsLayer *results, SWMM2DMeshLayer *mesh,
                                   double metersPerUnit,
                                   std::shared_ptr<const MeshTopology> topology)
{
    // Scalability S2: on the ground the cells are found per pixel by the locator, built from the
    // same topology as the geometry, once per geometry and relief (its tables never read the
    // terrain); the ground's height band under each leaf follows the terrain tiles instead.
    // S4 (2026-12-12): at the bed as well (the bare geometry's own depth comes from the
    // locator's tables, MeshSnapshot::ownDepth).
    if (!m_meshSnapshot || !(m_meshSnapshot->onGround || m_meshSnapshot->ownDepth) || !m_frame ||
        !m_frame->isGlobe()) {
        m_meshLocator.reset();
        m_meshBands.reset();
        m_item->setMeshLocator(nullptr);
        m_item->setMeshLocatorBands(nullptr);
        return;
    }
    const double exaggeration = m_heightField.exaggeration();
    const double baseHeight = m_heightField.baseHeight();
    const quint64 geomRevision = m_meshSnapshot->geomRevision;
    if (!m_meshLocator || m_meshLocator->geomRevision != geomRevision ||
        m_meshLocatorExaggeration != exaggeration || m_meshLocatorBaseHeight != baseHeight ||
        m_meshLocatorMetersPerUnit != metersPerUnit) {
        // B3: built off the GUI thread (a build is seconds at millions of cells). Until it comes
        // the item draws no locator (a Locator geometry shows nothing for that moment). A job for
        // this very geometry and relief is left running. Owner 2026-12-13: so is one for another
        // (one at a time, as the geometry's and the bands'; the view waits at close for the job
        // pending alone): stale when it lands, onMeshLocatorReady starts the build for what is
        // shown.
        m_meshLocator.reset();
        m_meshBands.reset();
        m_item->setMeshLocator(nullptr);
        m_item->setMeshLocatorBands(nullptr);
        if (m_meshLocatorPending)
            return;
        ++m_meshLocatorBuilds;
        m_meshLocatorJob = {geomRevision, exaggeration, baseHeight, metersPerUnit};
        m_meshLocatorJobSource = m_meshSource;
        m_meshLocatorJobWithGeometry = false;
        m_meshLocatorPending = true;
        // The worker owns its frame (PROJ is per thread) from a copy of the canvas CRS, and
        // reads the relief's exaggeration and base alone (the tables never read the terrain).
        if (!topology) {
            ++m_meshTopologyBuilds;
            topology = std::make_shared<const MeshTopology>(
                results ? meshTopology(*results) : meshTopology(*mesh, metersPerUnit));
        }
        auto srs = std::make_shared<SpatialReferenceSystem>(*m_canvas->canvasSRS());
        // Slice C: under a terrain the job builds the bands too (they read the cached tiles,
        // thread-safe with the provider): the locator comes with them. At the bed the bands
        // are the leaves' own (S4): built in place after (rebuildMeshBands). S5b: the relief
        // a worker may read (HeightField::forWorker) holds the terrain only then.
        const HeightField relief = m_heightField.forWorker();
        if (relief.provider())
            ++m_meshBandsBuilds;
        QThread *gui = QThread::currentThread();
        m_meshLocatorWatcher->setFuture(
            QtConcurrent::run([topology = std::move(topology), srs, relief, gui]() {
                return buildMeshLocatorJob(*topology, *srs, relief, gui);
            }));
        return;
    }
    m_item->setMeshLocator(m_meshLocator);
    // Slice C: the item takes the bands there are (the job's, right after it) and fresh ones are
    // asked for: tiles may have landed under the job, or while the layer was hidden.
    m_item->setMeshLocatorBands(m_meshBands);
    rebuildMeshBands();
}

void GlobeView::onFrameRendered()
{
    // C-6 M2 (2026-12-25): once the GPU holds a locator's tables whole, the view keeps a slim copy
    // of it (the leaves and counts the frames read): the tables were held twice (0.95 GB at 10M
    // quads, in the same memory as the GPU's copy on Apple silicon). The item takes the slim copy
    // unless it holds none (a hidden layer's locator, kept here). A slim copy the pass holds
    // without its tables (a device reset) is built again.
    const GlobeSceneItem::Uploads uploads = m_item->uploads();
    // The water likewise (its vertices, 0.93 GB at 10M quads). A slim copy the pass holds without
    // them is built again by the water's job alone (S5e's, without a geometry): the cells'
    // topology read here, as rebuildMeshLocator reads it, the rest on a worker; onWaterReady
    // adopts it, the slim copy staying meanwhile, and the close waits for it (keepWaterJob).
    if (m_waterSnapshot && !m_waterSnapshot->slim &&
        uploads.waterWhole == m_waterSnapshot->revision) {
        const bool shown = m_item->water() == m_waterSnapshot;
        m_waterSnapshot = slimWaterSnapshot(*m_waterSnapshot);
        if (shown)
            m_item->setWater(m_waterSnapshot);
    } else if (m_waterSnapshot && m_waterSnapshot->slim && uploads.waterWantsFull &&
               uploads.waterHeld == m_waterSnapshot->revision && !m_waterPending) {
        SWMM2DResultsLayer *results = mesh2DLayer();
        if (results && m_meshSource == results && m_meshSnapshot) {
            auto topology = std::make_shared<const MeshTopology>(meshTopology(*results));
            auto srs = std::make_shared<SpatialReferenceSystem>(*m_canvas->canvasSRS());
            const HeightField relief = m_heightField.forWorker();
            const quint64 geomRevision = results->geomRevision();
            ++m_waterJobBuilds;
            m_waterPending = true;
            const QFuture<std::shared_ptr<const WaterSnapshot>> job =
                QtConcurrent::run([topology = std::move(topology), srs, relief, geomRevision]() {
                    const GeoFrame frame(srs.get());
                    return buildWaterSnapshot(*topology, geomRevision, frame, &relief, srs.get());
                });
            keepWaterJob(job);
            m_waterWatcher->setFuture(job);
        }
    }
    if (!m_meshLocator)
        return;
    if (!m_meshLocator->slim && uploads.locatorWhole == m_meshLocator->revision) {
        const bool shown = m_item->meshLocator() == m_meshLocator;
        m_meshLocator = slimMeshLocator(*m_meshLocator);
        if (shown)
            m_item->setMeshLocator(m_meshLocator);
    } else if (m_meshLocator->slim && uploads.locatorWantsFull &&
               uploads.locatorHeld == m_meshLocator->revision) {
        SWMM2DResultsLayer *results = mesh2DLayer();
        SWMM2DMeshLayer *mesh = results ? nullptr : meshLayer2D();
        QObject *source = results ? static_cast<QObject *>(results) : mesh;
        m_meshLocator.reset();
        if (m_meshSnapshot && source && source == m_meshSource)
            rebuildMeshLocator(results, mesh, mesh ? meshMetersPerUnit(*mesh) : 1.0);
    }
}

void GlobeView::onMeshLocatorReady()
{
    if (!m_meshLocatorPending)
        return;
    m_meshLocatorPending = false;
    // C-6 M2: taken, so no copy of the job's future keeps the whole locator.
    const MeshLocatorResult result = m_meshLocatorWatcher->future().takeResult();
    SWMM2DResultsLayer *results = mesh2DLayer();
    SWMM2DMeshLayer *mesh = results ? nullptr : meshLayer2D();
    QObject *source = results ? static_cast<QObject *>(results) : mesh;
    const double metersPerUnit = mesh ? meshMetersPerUnit(*mesh) : 1.0;
    const bool wanted = m_meshSnapshot && (m_meshSnapshot->onGround || m_meshSnapshot->ownDepth) &&
                        source && // S4
                        source == m_meshSource && m_meshLocatorJobSource == source &&
                        m_meshSnapshot->geomRevision == m_meshLocatorJob.geomRevision &&
                        m_heightField.exaggeration() == m_meshLocatorJob.exaggeration &&
                        m_heightField.baseHeight() == m_meshLocatorJob.baseHeight &&
                        metersPerUnit == m_meshLocatorJob.metersPerUnit;
    if (wanted) {
        m_meshLocator = result.locator;
        m_meshBands = result.bands; // Slice C: the job's under a terrain; else built after
        m_meshBandsOffGui = result.bands && result.offGui;
        m_meshBandsWithLocator = result.bands != nullptr;
        m_meshLocatorOffGui = result.offGui;
        m_meshLocatorWithGeometry = m_meshLocatorJobWithGeometry;
        m_meshLocatorExaggeration = m_meshLocatorJob.exaggeration;
        m_meshLocatorBaseHeight = m_meshLocatorJob.baseHeight;
        m_meshLocatorMetersPerUnit = m_meshLocatorJob.metersPerUnit;
        if (renderPerf() && m_meshLocatorJobWithGeometry)
            qCInfo(lcViewPerf).noquote()
                << QStringLiteral("globe mesh locator: shown %1 ms after the geometry's request")
                       .arg(msOf(m_meshRequestClock));
    }
    // Adopted, this hands it on with its bands; stale, this starts the build for what is shown.
    // Owner 2026-12-12: none while the shown layer is gone (a rerun deletes its results layer
    // before the timer rebuilds; both are then null).
    if (m_meshSnapshot && source && source == m_meshSource)
        rebuildMeshLocator(results, mesh, metersPerUnit);
}

void GlobeView::startMeshGeometry(SWMM2DResultsLayer *results, SWMM2DMeshLayer *mesh,
                                  const MeshGeometryJob &job)
{
    // S5b (2026-12-12): the bare geometry is built on a worker with its own frame (PROJ is per
    // thread) and the relief a worker may read. A results layer's topology is read there too,
    // under the layer's hold (its geometry changes wait for the read); a mesh layer's here.
    ++m_meshGeometryBuilds;
    ++m_meshTopologyBuilds;
    m_meshGeometryJob = job;
    m_meshGeometryPending = true;
    m_meshRequestClock.start();
    std::shared_ptr<const MeshTopology> topology;
    std::shared_ptr<QPromise<void>> read;
    if (results) {
        read = std::make_shared<QPromise<void>>();
        read->start();
        results->holdGeometryFor(read->future());
    } else {
        topology = std::make_shared<const MeshTopology>(meshTopology(*mesh, job.key.metersPerUnit));
    }
    m_meshGeometryWatcher->setFuture(runMeshGeometry(results, std::move(read), std::move(topology),
                                                     job, m_heightField.forWorker()));
}

QFuture<GlobeView::MeshGeometryResult>
GlobeView::runMeshGeometry(const SWMM2DResultsLayer *results, std::shared_ptr<QPromise<void>> read,
                           std::shared_ptr<const MeshTopology> topology, const MeshGeometryJob &job,
                           HeightField relief)
{
    auto srs = std::make_shared<SpatialReferenceSystem>(*m_canvas->canvasSRS());
    // S5 (2026-12-12): a bare geometry always has a locator (on the ground or at its bed, on a
    // globe), from the same topology and relief: unless the one shown serves it (the same cells,
    // relief and frame: a placement change), it is built in this job, beside the geometry, and
    // adopted with it (its own job, started when the geometry landed, came 3-6 s later at 10M
    // cells).
    const bool withLocator = !(m_meshLocator && m_meshSource == job.source &&
                               m_meshLocator->geomRevision == job.geomRevision &&
                               m_meshLocatorExaggeration == job.key.exaggeration &&
                               m_meshLocatorBaseHeight == job.key.baseHeight &&
                               m_meshLocatorMetersPerUnit == job.key.metersPerUnit &&
                               m_meshKey.frameRevision == job.key.frameRevision);
    if (withLocator) {
        ++m_meshLocatorBuilds;
        if (relief.provider())
            ++m_meshBandsBuilds;
    }
    // S5e (2026-12-13): the results' water too, its row shown: it needs only the topology and
    // the relief (built in the view's pass, it was most of that pass at 10M cells).
    const bool withWater = waterGeometryWanted(results);
    if (withWater)
        ++m_waterJobBuilds;
    const quint64 geomRevision = job.geomRevision;
    QThread *gui = QThread::currentThread();
    const SWMM2DResultsLayer *layer = results;
    return QtConcurrent::run(
        [layer, read = std::move(read), given = std::move(topology), srs, relief, gui, withLocator,
         withWater, geomRevision]() {
            MeshGeometryResult result;
            result.topology = given;
            if (read) {
                result.topology = std::make_shared<const MeshTopology>(meshTopology(*layer));
                read->finish(); // the layer may change or go from here on
                result.topologyOffGui = QThread::currentThread() != gui;
            }
            // The locator on another worker meanwhile; the geometry does not wait for it (the
            // view's adoption pass, seconds at 10M cells, runs while it builds).
            if (withLocator)
                result.locator =
                    QtConcurrent::run([topology = result.topology, srs, relief, gui]() {
                        return buildMeshLocatorJob(*topology, *srs, relief, gui);
                    });
            // The water too (S5e), from the same topology and relief: its vertices placed across
            // the pool, a part on a frame of its own; the geometry does not wait for it either.
            if (withWater)
                result.water = QtConcurrent::run([topology = result.topology, srs, relief,
                                                  geomRevision]() {
                    const GeoFrame frame(srs.get());
                    return buildWaterSnapshot(*topology, geomRevision, frame, &relief, srs.get());
                });
            GeoFrame frame(srs.get());
            result.snapshot =
                buildMeshSnapshot(*result.topology, frame, &relief, MeshGroundGeometry::Locator);
            result.snapshotOffGui = QThread::currentThread() != gui;
            return result;
        });
}

void GlobeView::onMeshTopologyHandedOver()
{
    // D5-O1 (2026-12-23): the shown results layer's worker handed over its topology before its
    // adoption (a saved run's open, asked for when the window shows this view). Where the
    // geometry is bare (the 10M path) it starts from it now, beside the rest of the layer's build;
    // rebuildMesh adopts it once the layer has adopted the same build (its reserved revision).
    auto *results = qobject_cast<SWMM2DResultsLayer *>(sender());
    if (!m_shown || !m_frame || !results || results != mesh2DLayer())
        return;
    std::shared_ptr<const MeshTopology> topology = results->handedOverTopology();
    if (!topology)
        return;
    // The placement the adoption's pass will take (the layer is still empty here): its bed
    // becomes the mesh bed, the Ground's when the Ground takes one, and off a terrain the datum
    // (syncReference's rule).
    const BedRange bed(topology->bed);
    HeightField adopted = m_heightField;
    if (adopted.meshBed())
        adopted.setMeshBed(&bed);
    if (!adopted.hasTerrain())
        adopted.setRelief(adopted.exaggeration(), planeDatum(bed.minBed()));
    const MeshGroundGeometry geometry =
        m_prismGround ? MeshGroundGeometry::Prism : MeshGroundGeometry::Locator;
    if (!meshBuiltWithoutTriangles(*m_frame, &adopted, geometry))
        return;
    MeshPlacementKey key = meshPlacementKey(1.0); // rebuildMesh's for a results layer
    key.kind = int(adopted.kind());
    key.baseHeight = adopted.baseHeight();
    key.terrainRevision = 0; // a bare geometry's
    dropMeshEarly();         // an earlier launch's
    ++m_meshGeometryBuilds;  // no topology read
    m_meshRequestClock.start();
    m_meshEarlyJob = {results, topology->geomRevision, key};
    m_meshEarlyGeneration = results->sceneBuildGeneration();
    m_meshEarlyPending = true;
    m_meshEarlyWatcher->setFuture(runMeshGeometry(results, nullptr, std::move(topology),
                                                  m_meshEarlyJob, adopted.forWorker()));
}

void GlobeView::onMeshEarlyGeometryReady()
{
    if (!m_meshEarlyPending)
        return;
    m_meshEarlyPending = false;
    m_meshEarlyDone = m_meshEarlyWatcher->result();
    m_meshEarlyDone->topologyOffGui = true;       // built on the layer's worker
    keepMeshLocatorJob(m_meshEarlyDone->locator); // started in its job
    keepWaterJob(m_meshEarlyDone->water);
    // Its pass comes with the layer's adoption (sourceChanged) when that is still to come.
    SWMM2DResultsLayer *results = mesh2DLayer();
    if (results && m_meshEarlyJob.source == results &&
        results->sceneBuildGeneration() == m_meshEarlyGeneration &&
        results->geomRevision() == m_meshEarlyJob.geomRevision)
        m_meshTimer->start();
}

void GlobeView::dropMeshEarly()
{
    m_meshEarlyDone.reset();
    if (!m_meshEarlyPending)
        return;
    m_meshEarlyPending = false;
    keepMeshEarlyJob(m_meshEarlyWatcher->future());
}

void GlobeView::keepMeshEarlyJob(const QFuture<MeshGeometryResult> &job)
{
    m_meshEarlyJobs.removeIf([this](const QFuture<MeshGeometryResult> &f) {
        if (!f.isFinished())
            return false;
        keepMeshLocatorJob(f.result().locator); // still waited for at close
        keepWaterJob(f.result().water);
        return true;
    });
    if (job.isValid())
        m_meshEarlyJobs.append(job);
}

GlobeView::MeshLocatorResult GlobeView::buildMeshLocatorJob(const MeshTopology &topology,
                                                            const SpatialReferenceSystem &srs,
                                                            const HeightField &relief,
                                                            const QThread *gui)
{
    GeoFrame frame(&srs);
    MeshLocatorResult result;
    result.locator = buildMeshLocator(topology, frame, &relief);
    if (result.locator && relief.provider())
        result.bands = buildMeshLocatorBands(*result.locator, relief);
    result.offGui = QThread::currentThread() != gui;
    return result;
}

void GlobeView::keepMeshLocatorJob(const QFuture<MeshLocatorResult> &job)
{
    m_meshLocatorJobs.removeIf([](const QFuture<MeshLocatorResult> &f) { return f.isFinished(); });
    if (job.isValid())
        m_meshLocatorJobs.append(job);
}

void GlobeView::keepWaterJob(const QFuture<std::shared_ptr<const WaterSnapshot>> &job)
{
    m_waterJobs.removeIf(
        [](const QFuture<std::shared_ptr<const WaterSnapshot>> &f) { return f.isFinished(); });
    if (job.isValid())
        m_waterJobs.append(job);
}

void GlobeView::onWaterReady()
{
    if (!m_waterPending)
        return;
    m_waterPending = false;
    // C-6 M2: taken, so no copy of the job's future keeps the whole water.
    std::shared_ptr<const WaterSnapshot> built = m_waterWatcher->future().takeResult();
    SWMM2DResultsLayer *results = mesh2DLayer();
    if (built && results && m_meshSource == results && waterGeometryWanted(results) &&
        m_meshSnapshot) {
        m_waterSnapshot = std::move(built);
        m_waterFromJob = true;
        m_waterMeshRevision = m_meshSnapshot->revision;
        keepWaterLevelsFor(*m_waterSnapshot);
        m_item->setWater(m_waterSnapshot);
        if (renderPerf())
            qCInfo(lcViewPerf).noquote()
                << QStringLiteral("globe water: shown %1 ms after the geometry's request")
                       .arg(msOf(m_meshRequestClock));
    }
    m_meshTimer->start(); // its levels, look and clock, and the streaks on it
}

void GlobeView::onWaterLevelsReady()
{
    m_waterLevelsPending = false;
    std::shared_ptr<const WaterLevelsSnapshot> built = m_waterLevelsWatcher->result();
    // A newer step meanwhile: these still show (they keep their own step), and the pass this
    // runs asks for that one's.
    if (built && m_waterSnapshot && m_waterLevelsJobOf && m_waterLevelsJobOf == m_meshSource &&
        built->geomRevision == m_waterSnapshot->geomRevision &&
        built->vertexCount == m_waterSnapshot->vertexCount) {
        m_waterLevels = std::move(built);
        m_waterLevelsOf = m_waterLevelsJobOf;
        m_item->setWaterLevels(m_waterLevels);
        if (renderPerf())
            qCInfo(lcViewPerf).noquote()
                << QStringLiteral("globe water levels: step %1 shown %2 ms after its request")
                       .arg(m_waterLevels->time)
                       .arg(msOf(m_waterLevelsClock));
    }
    m_meshTimer->start(); // the step shown, and the streaks and particles on the water
}

void GlobeView::keepWaterLevelsFor(const WaterSnapshot &water)
{
    // S5e (2026-12-13): the levels are the step's, a vertex each: a new water of the same results'
    // cells (a relief or placement change) keeps them while they are built again on a worker.
    if (m_waterLevels && m_waterLevelsOf && m_waterLevelsOf == m_meshSource &&
        m_waterLevels->geomRevision == water.geomRevision &&
        m_waterLevels->vertexCount == water.vertexCount)
        return;
    m_waterLevels.reset();
    m_item->setWaterLevels(nullptr);
}

void GlobeView::onMeshGeometryReady()
{
    if (!m_meshGeometryPending)
        return;
    m_meshGeometryPending = false;
    keepMeshLocatorJob(m_meshGeometryWatcher->result().locator); // started in its job
    keepWaterJob(m_meshGeometryWatcher->result().water);         // S5e: likewise
    // S5b: kept while a geometry is wanted: rebuildMesh adopts it if its job is still the one
    // wanted, else starts that one. A geometry adopted meanwhile (built here, or a hidden
    // layer's kept one) leaves it unwanted.
    if (!m_meshDirty && m_meshSnapshot)
        return;
    m_meshGeometryDone = m_meshGeometryWatcher->result();
    m_meshGeometryDoneJob = m_meshGeometryJob;
    m_meshTimer->start();
}

void GlobeView::onDrapeSettled()
{
    // A bare geometry (on the ground, or at the bed: S4) holds nothing the tiles place.
    if (m_meshSnapshot && (m_meshSnapshot->onGround || m_meshSnapshot->ownDepth) &&
        m_meshSnapshot->chunks.empty()) {
        invalidateMeshBands();
        return;
    }
    invalidateMeshPlacement();
}

void GlobeView::invalidateMeshBands()
{
    m_meshTerrainRevision = m_terrain->drapeRevision();
    rebuildMeshBands();
    // The markers standing on the terrain (the vertex rows', the selection's) move with it.
    m_meshSelectionDirty = m_meshOverlaysDirty = true;
    m_meshTimer->start();
}

void GlobeView::rebuildMeshBands()
{
    if (!m_meshLocator)
        return;
    if (m_heightField.kind() != HeightField::SurfaceKind::Terrain ||
        !m_heightField.meshOnGround()) {
        // On the plane or the bed the bands are the base or the leaves' own: built in place
        // (S4: at the bed under a terrain too: the bed's own, no tile read).
        ++m_meshBandsBuilds;
        m_meshBands = buildMeshLocatorBands(*m_meshLocator, m_heightField);
        m_meshBandsOffGui = false;
        m_item->setMeshLocatorBands(m_meshBands);
        return;
    }
    if (m_meshBandsPending) {
        m_meshBandsAgain = true; // the tiles this asks for are read once this build is done
        return;
    }
    ++m_meshBandsBuilds;
    m_meshBandsPending = true;
    // The worker reads the provider's cached tiles (heightTile is thread-safe) through its own
    // relief: the terrain, the display's exaggeration and base, the mesh on the ground.
    HeightField relief;
    relief.setProvider(m_heightField.provider());
    relief.setRelief(m_heightField.exaggeration(), m_heightField.baseHeight());
    relief.setMeshPlacement(m_heightField.meshPlacement()); // Draped here (the check above)
    QThread *gui = QThread::currentThread();
    m_meshBandsWatcher->setFuture(QtConcurrent::run([locator = m_meshLocator, relief, gui]() {
        MeshBandsResult result;
        result.bands = buildMeshLocatorBands(*locator, relief);
        result.offGui = QThread::currentThread() != gui;
        return result;
    }));
}

void GlobeView::onMeshBandsReady()
{
    if (!m_meshBandsPending)
        return;
    m_meshBandsPending = false;
    const MeshBandsResult result = m_meshBandsWatcher->result();
    // Its locator's still: adopted (a hidden layer keeps them for its return); another's: that
    // locator's job brings its own. S4: the locator stays across a placement change, so bands
    // read from the terrain that land once the mesh left it (at its bed, the bed's own built in
    // place) are dropped.
    const bool onTheTerrain =
        m_heightField.kind() == HeightField::SurfaceKind::Terrain && m_heightField.meshOnGround();
    if (onTheTerrain && m_meshLocator && result.bands &&
        result.bands->locatorRevision == m_meshLocator->revision) {
        m_meshBands = result.bands;
        m_meshBandsOffGui = result.offGui;
        m_item->setMeshLocatorBands(m_meshBands);
    }
    if (m_meshBandsAgain) {
        m_meshBandsAgain = false;
        rebuildMeshBands();
    }
}

void GlobeView::invalidateParticles()
{
    m_meshTimer->start();
}

void GlobeView::publishParticles()
{
    std::vector<const particles::ParticleTraceLayer *> layers;
    for (OpenSWMMVisLayer *layer : m_canvas->layers())
        if (auto *trace = qobject_cast<particles::ParticleTraceLayer *>(layer);
            trace && trace->isVisible() && trace->opacity() > 0.0)
            layers.push_back(trace);
    if (layers.empty() || !m_frame) {
        if (m_particles) {
            m_particles.reset();
            m_item->setParticles(nullptr);
        }
        return;
    }
    // On the water where it is drawn: the levels are those of the results the mesh is built from.
    auto *waterOf =
        m_waterSnapshot ? qobject_cast<SWMM2DResultsLayer *>(m_meshSource.data()) : nullptr;
    m_particles = buildParticlesSnapshot(layers, *m_frame, &m_heightField, waterOf,
                                         waterOf ? m_waterLevels.get() : nullptr);
    m_item->setParticles(m_particles);
}

void GlobeView::stepStreaks()
{
    auto *results = m_shown && m_meshSnapshot && m_meshSource
                        ? qobject_cast<SWMM2DResultsLayer *>(m_meshSource.data())
                        : nullptr;
    const bool native = results && results->flowStreaksEnabled();
    const QList<OpenSWMM::Render::ResultVectorSublayer *> rows =
        results ? results->animatedStreakRows() : QList<OpenSWMM::Render::ResultVectorSublayer *>();
    if (!m_frame || !results || (!native && rows.isEmpty())) {
        m_streakTimer->stop();
        m_streakFrames.clear();
        if (m_meshStreaks) {
            m_meshStreaks.reset();
            m_item->setMeshStreaks(nullptr);
        }
        return;
    }
    // The particles run the time since the last tick (the controllers ignore it while they
    // stand), as MapCanvas::advanceFlowAnimation runs them in 2D.
    if (m_streakTimer->isActive()) {
        results->advanceFlowStreaks(double(m_streakClock.restart()) / 1000.0);
    } else {
        m_streakClock.start();
        m_streakTimer->start();
    }
    const MeshViewSampling sampling = meshSampling();
    std::vector<MeshStreakInput> inputs;
    const auto add = [&](OpenSWMM::Render::ResultVectorSublayer *row) {
        std::shared_ptr<const OpenSWMM::Render::FlowParticleFrame> frame = results->flowParticles(
            row, sampling.footprint, sampling.pixelsPerUnit, results->frameRevision());
        // Owner 2026-12-09 (the streaks flashed while the results played): a step's particles
        // come some ticks after the step (the controller has no frame of the new revision until
        // then); the last frame stays drawn meanwhile, as 2D keeps its old coherent pair.
        std::shared_ptr<const OpenSWMM::Render::FlowParticleFrame> &last = m_streakFrames[row];
        if (frame)
            last = frame;
        else
            frame = last;
        if (frame) // owner 2026-12-12: the row's opacity times the layer's own, as 2D's layer item
            inputs.push_back(
                {frame, results->flowStreakStyle(row),
                 results->flowStreakOpacity(row) * std::clamp(results->opacity(), 0.0, 1.0),
                 results->flowParticleInterpolation(row, frame)});
    };
    if (native)
        add(nullptr);
    for (OpenSWMM::Render::ResultVectorSublayer *row : rows)
        add(row);
    // Owner 2026-12-09: on the water where it is drawn, else on the terrain (the draped mesh).
    m_meshStreaks = buildMeshStreaks(*results, inputs, sampling, *m_frame, &m_heightField,
                                     m_waterSnapshot ? m_waterLevels.get() : nullptr);
    m_item->setMeshStreaks(m_meshStreaks);
}

void GlobeView::holdWholeSurface(SWMM2DResultsLayer *results)
{
    if (results == m_wholeSurface)
        return;
    if (m_wholeSurface)
        m_wholeSurface->setRegionalSurfaceAllowed(true);
    m_wholeSurface = results;
    if (results)
        results->setRegionalSurfaceAllowed(false);
}

bool GlobeView::groundwaterTableShown(const SWMM2DResultsLayer *results) const
{
    const OpenSWMM::Render::GroundwaterTableSublayer *row =
        results ? results->groundwaterTableSublayer() : nullptr;
    if (!row || !row->isVisible() || row->opacity() <= 0.0 || !results->source())
        return false;
    // Whether the results carry a table, asked again only for another source or history.
    const IMesh2DSource *source = results->source();
    if (source != m_gwHasOf || source->historyGeneration() != m_gwHasGeneration) {
        m_gwHasOf = source;
        m_gwHasGeneration = source->historyGeneration();
        m_gwHas = resultsHaveGroundwaterTable(*results);
    }
    return m_gwHas;
}

bool GlobeView::waterGeometryWanted(const SWMM2DResultsLayer *results) const
{
    const OpenSWMM::Render::WaterSurfaceSublayer *water =
        results ? results->waterSurfaceSublayer() : nullptr;
    return (water && water->isVisible() && water->opacity() > 0.0) ||
           groundwaterTableShown(results);
}

void GlobeView::publishGroundwaterTable(SWMM2DResultsLayer *results, bool on)
{
    if (!on || !results || !m_waterSnapshot) {
        if (m_groundwaterTable) {
            m_groundwaterTable.reset();
            m_item->setGroundwaterTable(nullptr);
        }
        m_gwTableTriedOf = nullptr;
        m_item->setGroundwaterTableLook(GroundwaterTableLook{});
        return;
    }
    // A step's table, read once (the results cache its frame).
    if (m_gwTableTriedOf != results || m_gwTableTriedTime != results->currentTimeIndex() ||
        m_gwTableTriedFrame != results->frameRevision() ||
        m_gwTableTriedGeom != results->geomRevision()) {
        m_gwTableTriedOf = results;
        m_gwTableTriedTime = results->currentTimeIndex();
        m_gwTableTriedFrame = results->frameRevision();
        m_gwTableTriedGeom = results->geomRevision();
        m_groundwaterTable = buildGroundwaterTableLevels(*results);
        m_item->setGroundwaterTable(m_groundwaterTable);
    }
    m_item->setGroundwaterTableLook(buildGroundwaterTableLook(*results));
}

void GlobeView::publishWater(SWMM2DResultsLayer *results)
{
    const bool ours = results && m_meshSnapshot && m_meshSource == results;
    const OpenSWMM::Render::WaterSurfaceSublayer *row =
        ours ? results->waterSurfaceSublayer() : nullptr;
    const bool waterOn = row && row->isVisible() && row->opacity() > 0.0;
    // The groundwater table rides the water's triangles: they are built for either row.
    const bool tableOn = ours && groundwaterTableShown(results);
    if ((waterOn || tableOn) && !m_waterPending &&
        (!m_waterSnapshot || m_waterMeshRevision != m_meshSnapshot->revision)) {
        m_waterSnapshot = buildWaterSnapshot(*results, *m_frame, &m_heightField);
        ++m_waterGuiBuilds;
        m_waterFromJob = false;
        m_waterMeshRevision = m_meshSnapshot->revision;
        keepWaterLevelsFor(*m_waterSnapshot);
        m_item->setWater(m_waterSnapshot);
    }
    if (!(waterOn || tableOn) || !m_waterSnapshot) {
        if (m_waterSnapshot || m_waterLevels) {
            m_waterSnapshot.reset();
            m_waterLevels.reset();
            m_item->setWater(nullptr);
            m_item->setWaterLevels(nullptr);
        }
        publishGroundwaterTable(results, false);
        m_waterAnimate = false;
        updateWaterClock();
        setWaterOverTerrain(false);
        return;
    }
    publishGroundwaterTable(results, tableOn);
    if (!waterOn) {
        // The table alone: the water draws nothing, its levels are not built.
        WaterLook hidden = buildWaterLook(*results);
        hidden.opacity = 0.0;
        m_item->setWaterLook(hidden);
        m_waterAnimate = false;
        updateWaterClock();
        setWaterOverTerrain(false);
        return;
    }
    // Scalability S5e (2026-12-13): a step's levels (0.1-0.6 s at 10M cells) are built on a worker
    // from the step taken here, reading the layer's geometry under its hold; the levels shown
    // stay until they land. One job at a time: its landing runs this pass again.
    if (!m_waterLevelsPending &&
        (!m_waterLevels || m_waterLevels->frameRevision != results->frameRevision() ||
         m_waterLevels->time != results->currentTimeIndex() ||
         m_waterLevels->dryDepth != results->dryDepth())) {
        QFuture<std::shared_ptr<const WaterLevelsSnapshot>> job =
            QtConcurrent::run([results, step = captureWaterStep(*results)] {
                return buildWaterLevels(*results, step);
            });
        results->holdGeometryFor(QFuture<void>(job));
        m_waterLevelsJobOf = results;
        m_waterLevelsPending = true;
        ++m_waterLevelsJobBuilds;
        m_waterLevelsClock.start();
        m_waterLevelsWatcher->setFuture(job);
    }
    m_item->setWaterLook(buildWaterLook(*results));
    m_waterAnimate = row->waterStyle()->animate();
    updateWaterClock();
    setWaterOverTerrain(row->waterStyle()->drawOverTerrain());
}

void GlobeView::setWaterOverTerrain(bool over)
{
    m_item->setMeshColors(over ? nullptr : m_meshColors);
    m_item->setMeshFields(over ? nullptr : m_meshFields); // Phase D: with the cells
    m_item->setMeshValues(over ? nullptr : m_meshValues); // S3: likewise
}

void GlobeView::updateWaterClock()
{
    const bool run = m_shown && m_waterSnapshot && m_waterAnimate;
    if (run == m_waterTimer->isActive())
        return;
    if (run) {
        m_waterTimeBase = m_waterTime; // runs on from where it stood
        m_waterClock.start();
        m_waterTimer->start();
    } else {
        advanceWaterClock();
        m_waterTimer->stop();
    }
}

void GlobeView::advanceWaterClock()
{
    m_waterTime = m_waterTimeBase + double(m_waterClock.elapsed()) / 1000.0;
    m_item->setWaterTime(m_waterTime);
}

SWMMResultsLayer *GlobeView::resultsLayer() const
{
    const OpenSWMMVisLayer *model = modelLayer();
    const QList<OpenSWMMVisLayer *> &layers = m_canvas->layers(); // Bottom to top.
    for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
        auto *results = qobject_cast<SWMMResultsLayer *>(*it);
        if (results && model && results->modelLayer() == model && results->isVisible())
            return results;
    }
    return nullptr;
}

void GlobeView::onTerrainTileReady()
{
    if (m_terrain->modelRevision() != m_networkTerrainRevision)
        invalidateNetwork();
    // Scalability S1: every tile restarts the wait, so a burst (a camera move, the terrain
    // loading) re-places the mesh once, kDrapeSettleMs after its last tile.
    if (m_meshSnapshot && m_terrain->drapeRevision() != m_meshTerrainRevision)
        m_drapeTimer->start();
}

void GlobeView::rebuildNetwork()
{
    if (!m_shown)
        return; // Built when the view shows (setShownOverCanvas).
    rebuildVectors(); // P4.6d: the GIS lines and points, with or without a model
    auto *layer = qobject_cast<SWMMModelLayer *>(modelLayer());
    if (!layer || !m_frame) {
        m_networkSnapshot.reset();
        m_resultColors.reset();
        m_surcharge.reset();
        m_fullness.reset();
        m_extrusion.reset();
        m_extrusionValues.reset();
        m_catchments.reset();
        m_catchmentColors.reset();
        m_item->setCatchments(nullptr);
        m_item->setCatchmentColors(nullptr);
        m_item->setNetwork(nullptr);
        m_item->setSelection(nullptr);
        m_item->setResultColors(nullptr);
        m_item->setSurcharge(nullptr);
        m_item->setFullness(nullptr);
        m_item->setExtrusion(nullptr);
        m_item->setExtrusionValues(nullptr);
        m_networkLowest.reset(); // Datum: no network, no inverts to rest the plane on
        syncReference();
        return;
    }
    // R34: with the model hidden, its shown results still draw the network, alone (as in 2D).
    const bool resultsOnly = !layer->isVisible() && resultsLayer();
    if (m_networkDirty || !m_networkSnapshot || resultsOnly != m_networkResultsOnly) {
        // Datum (owner 2026-12-09): the plane rests on the lowest invert without a terrain; the
        // relief follows before the build (syncReference writes the model, which syncs it).
        m_networkLowest = lowestNetworkElevation(*layer);
        syncReference();
        m_networkTerrainRevision = m_terrain->modelRevision(); // Before the build: a tile stored
        m_networkSnapshot = buildNetworkSnapshot(              // meanwhile rebuilds.
            *layer, *m_frame, &m_heightField,
            m_terrainDisplay ? m_terrainDisplay->networkPlacement()
                             : defaultNetworkPlacement(TerrainDisplayModel::Display{}.heightSource),
            resultsOnly, resultsLayer()); // C2: the shown rows' static styles
        m_networkResultsOnly = resultsOnly;
        m_networkDirty = false;
        m_resultColorsDirty = true;
        m_item->setNetwork(m_networkSnapshot);
        // Owner 2026-12-09: the prisms are placed with the network (style, terrain, relief).
        m_extrusion = buildExtrusionSnapshot(*layer, *m_frame, &m_heightField);
        m_item->setExtrusion(m_extrusion);
        // Owner 2026-12-10 (W): the subcatchments' ground decal, placed with the network too.
        m_catchments = buildCatchmentDecal(*layer, *m_frame, &m_heightField);
        m_item->setCatchments(m_catchments ? m_catchments->mesh : nullptr);
    }
    // Owner 2026-12-10 (R2): the model's selection shows with the results alone too (the results
    // layer selects for the hidden model, as 2D draws its selection through the results layer).
    m_item->setSelection(buildSelectionSnapshot(*layer, *m_networkSnapshot));
    if (m_resultColorsDirty) {
        SWMMResultsLayer *results = resultsLayer();
        m_resultColors = results ? buildResultColors(*results, *m_networkSnapshot) : nullptr;
        // R40: the cones on the nodes the step surcharges, with the colors.
        m_surcharge = results ? buildSurcharge(*results, *m_networkSnapshot, *m_frame) : nullptr;
        m_resultColorsDirty = false;
        m_item->setResultColors(m_resultColors);
        m_item->setSurcharge(m_surcharge);
        // Owner 2026-12-09: the water in the tubes and the grade line over the crowns.
        m_fullness = results
                         ? buildPipeFullness(*results, *m_networkSnapshot, *m_frame, &m_heightField)
                         : nullptr;
        m_item->setFullness(m_fullness);
    }
    // The prisms' heights and colors follow the step, the results' colors and the selection.
    m_extrusionValues = m_extrusion ? buildExtrusionValues(*layer, resultsLayer(), *m_extrusion,
                                                           *m_frame, &m_heightField)
                                    : nullptr;
    m_item->setExtrusionValues(m_extrusionValues);
    // W: the decal's fill colors and ring strokes follow the step, the results and the selection.
    m_catchmentColors =
        m_catchments ? buildCatchmentColors(*layer, resultsLayer(), *m_catchments) : nullptr;
    m_item->setCatchmentColors(m_catchmentColors);
    m_overlay->update(); // P4.3: the labels follow the network.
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
    // I3b (owner 2026-12-11): a layer's "Drape on" against the Ground gives the surfaces its
    // tiles are composed for. Every shown layer lies on the tiles (the terrain, or the flat
    // plane: everywhere, hidden under a raised bed); it lies on the mesh bed too when it follows
    // a Ground that is the mesh bed, or names the mesh bed itself (the Ground combo's surface:
    // the bed inside the mesh, the plane outside). A named terrain shows while it is the Ground,
    // the mesh bed while the Ground is the mesh bed, else nowhere; the flat plane is the tiles
    // alone, so with the mesh bed the Ground it stays off the mesh. Owner 2026-12-15: a plane
    // left bare around the mesh (the imagery on the bed alone) was tried and sent back the same
    // day; the globe keeps the basemap, and the imagery once seen offset "through the cells" was
    // the tile selection's doing (GlobeRenderer::render reaches up to the bed's top since).
    m_imageryGround = m_heightField.kind();
    m_imageryTerrain = m_terrain->source().path; // what is sampled: an online ground is no DEM
    const auto surfacesOf = [&](const SceneSurface &surface, BasemapTileSource::Layer *out) {
        using Kind = SceneSurface::Kind;
        using Ground = HeightField::SurfaceKind;
        out->onTiles = true;
        out->onBed = surface.kind == Kind::MeshBed ||
                     (surface.kind == Kind::FollowGround && m_imageryGround == Ground::Mesh);
        switch (surface.kind) {
        case Kind::Terrain:
            return m_imageryGround == Ground::Terrain && surface.terrainPath == m_imageryTerrain;
        case Kind::MeshBed:
            return m_imageryGround == Ground::Mesh;
        case Kind::Hidden:
            return false;
        case Kind::FollowGround:
        case Kind::FlatPlane:
            break;
        }
        return true;
    };
    bool anyOver = false;
    if (m_frame && m_frame->isGlobe()) {
        // Owner 2026-12-12 ("a DEM raster above the mesh in the tree is rendered under it"): a
        // layer above the 2D mesh's source layer (the results layer the view shows, else the mesh
        // layer) is composed apart and painted over the mesh's cells (Layer::overMesh) where it
        // would otherwise lie under them: on the bed with the mesh bed the Ground, else on the
        // tiles. Below the mesh it joins the tiles' (or the bed's) image under them, as before.
        const QList<OpenSWMMVisLayer *> &all = m_canvas->layers();
        OpenSWMMVisLayer *source = mesh2DLayer();
        if (!source)
            source = meshLayer2D();
        const int meshIndex = source ? all.indexOf(source) : -1;
        const bool bedGround = m_imageryGround == HeightField::SurfaceKind::Mesh;
        const auto overMesh = [&](int i, const BasemapTileSource::Layer &snapshot) {
            return meshIndex >= 0 && i > meshIndex && !snapshot.mask &&
                   (bedGround ? snapshot.onBed : snapshot.onTiles);
        };
        for (int i = 0; i < all.size(); ++i) {
            OpenSWMMVisLayer *layer = all[i];
            if (!layer->isVisible() || layer->opacity() <= 0.0 ||
                layer->sceneSurface().kind == SceneSurface::Kind::Hidden)
                continue;
            if (auto *tiles = qobject_cast<XYZTileLayer *>(layer)) {
                if (tiles->urlTemplate().isEmpty())
                    continue;
                BasemapTileSource::Layer snapshot;
                snapshot.urlTemplate = tiles->urlTemplate();
                snapshot.axisOrder = tiles->axisOrder();
                snapshot.headers = tiles->httpHeaders();
                snapshot.opacity = tiles->opacity();
                if (!surfacesOf(tiles->sceneSurface(), &snapshot))
                    continue;
                snapshot.overMesh = overMesh(i, snapshot);
                anyOver = anyOver || snapshot.overMesh;
                layers.append(snapshot);
                names.append(tiles->name());
            } else if (auto drape = drapeOf(layer)) {
                if (!surfacesOf(layer->sceneSurface(), &*drape))
                    continue;
                drape->overMesh = overMesh(i, *drape);
                anyOver = anyOver || drape->overMesh;
                layers.append(*drape);
            }
        }
        // Owner 2026-12-10: no terrain mask under the 2D mesh. At its bed elevations the mesh
        // stands against the terrain as it is (P5.3's cut-out and the 2026-12-09 push-back are
        // gone), so where the bed differs from the terrain the difference shows; on the ground
        // the cells are painted onto the terrain per pixel (MeshPass's decal, M5).
    }
    m_item->setImageryOverMesh(anyOver);
    m_imageryNames = names;
    if (layers != m_imagery->layers())
        m_imagery->setLayers(layers);
    if (m_imageryOnTheBed != imageryOnTheBed())
        invalidateMeshColors(); // I3: the flat fill comes or goes with the imagery
    syncTerrain();
    updateMarker();
    emit viewChanged();
}

std::optional<BasemapTileSource::Layer> GlobeView::drapeOf(OpenSWMMVisLayer *layer)
{
    auto *raster = qobject_cast<GISRasterLayer *>(layer);
    auto *vector = raster ? nullptr : qobject_cast<GISVectorLayer *>(layer);
    auto *wmts = qobject_cast<WMTSLayer *>(layer);
    auto *wms = qobject_cast<WMSLayer *>(layer);
    if (!raster && !vector && !wmts && !wms)
        return std::nullopt; // W: the model's subcatchments are the catchment decal's
    Drape &drape = m_drapes[layer];
    if (drape.revision == 0) {
        drape.revision = ++m_drapeClock;
        if (raster) {
            drape.layer = drapeRaster(*raster, m_canvas->layerExtentInCanvasCRS(raster), *m_frame);
        } else if (vector) {
            drape.layer = drapePolygons(*vector, *m_frame);
        } else if (wmts) {
            // I1: the drawn set's maxZoom is taken at the model's latitude.
            double latitude = 0.0;
            if (const auto bounds = geodeticBounds(modelExtent(), *m_frame))
                latitude = (bounds->south + bounds->north) / 2.0;
            drape.layer = drapeWmts(*wmts, latitude);
        } else {
            drape.layer = drapeWms(*wms);
        }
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

void GlobeView::onModelSymbolChanged(const QString &routingId)
{
    Q_UNUSED(routingId); // W: the subcatchments' decal is built with the network
    invalidateNetwork();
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
        // Datum: a Ground of the mesh bed or the flat plane leaves the terrain out, as Active
        // Terrain "(none)" does.
        if (m_terrainDisplay && m_terrainDisplay->heightSource() != HeightSource::Terrain)
            source = TerrainSource{};
        if (m_terrainDisplay && m_terrainDisplay->heightSource() == HeightSource::Online)
            source = onlineTerrainSource();
        else if (!source.path.isEmpty() && m_terrainDisplay->onlineBeyond())
            source.beyond = onlineTerrainSource().path;
        extent = geodeticBounds(modelExtent(), *m_frame);
    }
    // The network's elevations come from the terrain: rebuild only when its inputs changed, not
    // on every imagery sync (a layer's visibility or opacity), which stepped the network's
    // revision under the results-color tests.
    const bool extentChanged = m_terrain->setModelExtent(extent);
    const bool sourceChanged = m_terrain->setSource(source);
    if (sourceChanged)
        m_readout->update(); // online terrain's credit
    if (extentChanged || sourceChanged)
        invalidateNetwork();
}

bool GlobeView::showsOnlineTerrain() const
{
    return m_terrain->showsOnline();
}

bool GlobeView::onlineTerrainUnavailable() const
{
    return m_terrain->onlineUnavailable();
}

void GlobeView::syncRelief()
{
    TerrainDisplayModel::Display display =
        m_terrainDisplay ? m_terrainDisplay->display() : TerrainDisplayModel::Display{};
    // R23: without a chosen color the surface is the 2D map's background.
    if (!display.surfaceColor.isValid())
        display.surfaceColor = m_canvas->backgroundColor();
    m_imagery->setWorldBasemap(display.worldBasemap);
    // Datum (owner 2026-12-09): the Ground combo chooses the ground (the terrain goes through
    // syncTerrain); the kind and the datum follow, then the relief.
    m_heightField.setMeshBed(display.heightSource == HeightSource::ReferencePlane ? nullptr
                                                                                  : &m_meshBed);
    m_heightField.setMeshPlacement(display.meshPlacement); // Mesh drape (owner 2026-12-09)
    syncTerrain();
    syncReference();
    const double base =
        m_terrainDisplay ? m_terrainDisplay->baseHeight() : m_heightField.baseHeight();
    m_item->setDisplay(display, base);
    m_heightField.setRelief(m_terrainDisplay ? m_terrainDisplay->exaggeration() : 1.0, base);
    syncMeshBedGround();
    invalidateNetwork();
    invalidateMeshPlacement(); // P5.3: the bed and skirt follow the exaggeration and base height
}

void GlobeView::syncMeshBedGround()
{
    // Owner 2026-12-10 ("imagery should drape over terrain or 2D mesh, whichever is selected as
    // ground"): with the mesh bed the ground, the tiles stand on the plane under it and the
    // renderer paints their imagery onto the mesh at its bed instead.
    // Owner 2026-12-12: the top reaches the mesh bed under a terrain Ground too, so the imagery
    // over the mesh (the ground decal's prism) covers a bed standing above the terrain.
    double top = m_heightField.maxHeight();
    if (!m_meshBed.isEmpty())
        top = std::max(top, m_heightField.relief(m_meshBed.maxBed()));
    m_item->setMeshBedGround(m_heightField.kind() == HeightField::SurfaceKind::Mesh, top);
    if (m_imageryOnTheBed != imageryOnTheBed())
        invalidateMeshColors(); // I3: the flat fill comes or goes with the Ground and the world
    // I3b: the layers' surfaces follow the Ground (a terrain becomes the Ground once probed).
    if (m_imageryGround != m_heightField.kind() || m_imageryTerrain != m_terrain->source().path)
        scheduleImagerySync();
}

bool GlobeView::imageryOnTheBed() const
{
    // I3: the ground decal (GlobeRenderer::FrameInput::meshBedGround, on the globe) paints the
    // imagery composite on the bed when there is any: the bundled world or a draped layer.
    // I3b: a layer lies on the bed only when its surfaces say so; owner 2026-12-12: one above
    // the mesh in the tree lies over it, not on it.
    const QList<BasemapTileSource::Layer> layers = m_imagery->layers();
    return m_frame && m_frame->isGlobe() &&
           m_heightField.kind() == HeightField::SurfaceKind::Mesh &&
           (m_imagery->worldBasemap() ||
            std::any_of(layers.cbegin(), layers.cend(), [](const BasemapTileSource::Layer &layer) {
                return layer.onBed && !layer.overMesh;
            }));
}

void GlobeView::syncReference()
{
    const HeightField::SurfaceKind kind = m_heightField.kind();
    double base = 0.0;
    if (kind == HeightField::SurfaceKind::Terrain) {
        base = m_terrain->baseHeight(); // the probe's minimum over the model's extent
    } else {
        // A shown mesh counts with the Surface set to the reference plane too: it still draws at
        // its bed, which must not sink under the plane.
        base = planeDatum(m_meshBed.isEmpty() ? std::numeric_limits<double>::infinity()
                                              : m_meshBed.minBed());
    }
    if (kind != m_surfaceKind) {
        m_surfaceKind = kind;
        invalidateNetwork(); // the stems, the rings and the glyphs meet a different ground
        invalidateMeshPlacement(); // the mesh on the ground meets a different one
    }
    if (m_terrainDisplay) {
        m_terrainDisplay->setSurfaceKind(kind);
        m_terrainDisplay->setBaseHeight(base); // baseHeightChanged -> syncRelief
    } else {
        m_heightField.setRelief(m_heightField.exaggeration(), base);
    }
    syncMeshBedGround(); // the bed's top moves with the bed, the kind with the Ground
}

double GlobeView::planeDatum(double meshLowest) const
{
    std::optional<double> datum = m_networkLowest;
    if (std::isfinite(meshLowest))
        datum = std::min(datum.value_or(meshLowest), meshLowest);
    return datum.value_or(0.0);
}

void GlobeView::syncLighting()
{
    const PreferencesManager *prefs = PreferencesManager::instance();
    GlobeSceneItem::Lighting lighting;
    lighting.sunAzimuth = prefs->sunAzimuth();
    lighting.sunAltitude = prefs->sunAltitude();
    lighting.shadingStrength = prefs->shadingStrength();
    lighting.brightness = prefs->sunBrightness();
    m_item->setLighting(lighting);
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
        offerPlanLock(m_canvas->activeTool());
        if (hadFocus)
            setFocus(Qt::OtherFocusReason);
        if (!m_cameraOwned)
            followCanvas();
        m_networkTimer->start();
        m_meshTimer->start();
    } else {
        m_navigation->stopAnimation();
        detachTools();
        offerPlanLock(nullptr);
        updateWaterClock();    // P5.7d: the ripples stand while hidden
        holdWholeSurface(nullptr); // S5e: the 2D Canvas fits its regions again
        m_streakTimer->stop(); // P5.8c: the canvas runs the streaks again
        m_streakFrames.clear();
        hide();
        if (hadFocus)
            m_canvas->setFocus(Qt::OtherFocusReason);
    }
    updateControlsArea();
    updateCursor();
    m_overlay->update();
    emit viewChanged();
}

void GlobeView::updateControlsArea()
{
    // This view covers the canvas, so its pixels are the canvas's.
    m_canvas->setControlsArea(m_shown ? m_viewControls->coveredRect() : QRect());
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

void GlobeView::offerPlanLock(OpenSWMMVisMapTool *tool)
{
    const bool offer = m_shown && tool && tool->editsGeometry() && !m_camera->isPlanLocked();
    if (offer && PreferencesManager::instance()->lockPlanWhileEditing()) {
        m_lockChip->setOffered(false);
        m_navigation->changeMode(SceneCameraModel::Mode::Plan, true);
        return;
    }
    m_lockChip->setOffered(offer);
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

double GlobeView::rangeToFit(const MapExtent &e, double heading, double tilt) const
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
            if (!m_frame->canvasToWorld(x0 + (x1 - x0) * t, y0 + (y1 - y0) * t,
                                        m_heightField.baseHeight(), p))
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
    const double tanY = std::tan(0.5 * SceneCameraModel::kFieldOfView * kDegree);
    const double tanX = tanY * std::max(aspect, 1e-6);
    // Every corner of the extent, turned by the heading and laid back by the tilt, inside the
    // view: in perspective the near ones are closer to the eye than the center, and look larger.
    const double h = heading * kDegree;
    const double t = tilt * kDegree;
    const double nearer = m_camera->mode() == SceneCameraModel::Mode::Ortho ? 0.0 : std::sin(t);
    double range = 0.0;
    for (const double east : {-0.5 * width, 0.5 * width})
        for (const double north : {-0.5 * height, 0.5 * height}) {
            const double across = east * std::cos(h) - north * std::sin(h);
            const double along = north * std::cos(h) + east * std::sin(h);
            range = std::max(
                range, std::max(std::abs(across) / tanX, std::abs(along) * std::cos(t) / tanY) -
                           along * nearer);
        }
    return range;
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

MeshViewSampling GlobeView::meshSampling() const
{
    // The surface under the view, a little wider: the bed stands off the surface extent() meets.
    const MapExtent seen = extent();
    const double padX = 0.05 * seen.width();
    const double padY = 0.05 * seen.height();
    MeshViewSampling sampling;
    sampling.footprint = QRectF(seen.xMin() - padX, -seen.yMax() - padY, seen.width() + 2 * padX,
                                seen.height() + 2 * padY);
    sampling.pixelsPerUnit = pixelsPerCanvasUnit();
    return sampling;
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
    m_onlinePrompt->setModel(model);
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
        !m_frame->canvasToWorld(e.centerX(), e.centerY(), m_heightField.baseHeight(), center))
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
            if (!m_frame->canvasToWorld(x, y, m_heightField.baseHeight(), corner))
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
    if (!m_frame->canvasToWorld(e.centerX(), e.centerY(), m_heightField.baseHeight(), target))
        return;
    const double padX = e.width() > 0.0 ? e.width() * kPadFraction : 0.0;
    const double padY = e.height() > 0.0 ? e.height() * kPadFraction : 0.0;
    double range =
        rangeToFit(MapExtent(e.xMin() - padX, e.yMin() - padY, e.xMax() + padX, e.yMax() + padY));
    if (!(range > 0.0))
        range = kPointPadMeters / std::tan(0.5 * SceneCameraModel::kFieldOfView * kDegree);
    m_cameraOwned = true;
    m_navigation->flyTo(m_camera->aimFor(target), range);
}

// ── IMapSurface ─────────────────────────────────────────────────────────────

QWidget *GlobeView::surfaceWidget() const
{
    return m_canvas;
}

void GlobeView::toMapCoords(int px, int py, double &mapX, double &mapY) const
{
    double height = 0.0;
    // P4.2 (R10): with the network at its elevations, the point of what is drawn under the pixel,
    // so the 2D tools pick a buried pipe. In plan view the terrain point is over it already.
    if (m_frame && m_networkSnapshot && m_networkSnapshot->elevated &&
        m_camera->mode() != SceneCameraModel::Mode::Plan) {
        if (const std::optional<NetworkPick> pick = pickNetwork(
                *m_networkSnapshot, m_camera->view(), QPointF(px, py), *m_frame, &m_heightField);
            pick && m_frame->worldToCanvas(pick->world, mapX, mapY, height)) {
            m_lastMapX = mapX;
            m_lastMapY = mapY;
            return;
        }
    }
    // Owner 2026-12-10 (P6): the mesh drawn at its bed under a tilted view: the point of its own
    // surface under the pixel, so the mesh tools pick the cell, vertex or edge drawn there, not
    // the ground (the terrain, or the datum) meters away along the ray. On the ground the terrain
    // point is the mesh's; in plan view the vertical ray makes them one.
    if (m_frame && m_meshSnapshot && !m_meshSnapshot->onGround &&
        m_camera->mode() != SceneCameraModel::Mode::Plan) {
        if (const std::optional<MeshSurfacePick> mesh =
                pickMeshUnderPixel(QPointF(px, py), m_camera->view());
            mesh && m_frame->worldToCanvas(mesh->pick.world, mapX, mapY, height)) {
            m_lastMapX = mapX;
            m_lastMapY = mapY;
            return;
        }
    }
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

std::optional<GlobeView::MeshSurfacePick>
GlobeView::pickMeshUnderPixel(const QPointF &pixel, const CameraView &view) const
{
    if (!m_frame || !m_meshSnapshot)
        return std::nullopt;
    // The layer the snapshot was built from (rebuildMesh: the shown results layer, else the mesh
    // layer alone), with the cells the snapshot has.
    std::optional<MeshPick> pick;
    OpenSWMMVisLayer *layer = nullptr;
    if (SWMM2DResultsLayer *results = mesh2DLayer();
        results && results == m_meshSource && results->cellCount() == m_meshSnapshot->cellCount) {
        pick = pickMeshCell(*results, view, pixel, *m_frame, &m_heightField,
                            m_meshSnapshot->meanHeight);
        layer = results;
    } else if (SWMM2DMeshLayer *mesh = meshLayer2D();
               mesh && mesh == m_meshSource && mesh->triangleCount() == m_meshSnapshot->cellCount) {
        pick = pickMeshCell(*mesh, view, pixel, *m_frame, &m_heightField,
                            m_meshSnapshot->meanHeight, meshMetersPerUnit(*mesh));
        layer = mesh;
    }
    if (!pick)
        return std::nullopt;
    return MeshSurfacePick{*pick, layer};
}

std::optional<MapSurfacePick> GlobeView::pickFeatureAt(const QPoint &pixel) const
{
    if (!m_frame)
        return std::nullopt;
    const CameraView view = m_camera->view();
    auto *layer = qobject_cast<SWMMModelLayer *>(modelLayer());
    const bool elevated = layer && m_networkSnapshot && m_networkSnapshot->elevated;
    // P4.8 (R29): with the network at its elevations, what is drawn under the pixel.
    std::optional<NetworkPick> network;
    if (elevated) {
        network = pickNetwork(*m_networkSnapshot, view, QPointF(pixel), *m_frame, &m_heightField);
        if (network && network->feature >= m_networkSnapshot->features.size())
            network.reset();
    }
    // P5.4 (R8): the cell whose bed the ray meets; owner 2026-12-10 (P6): a mesh layer's alone too.
    const std::optional<MeshSurfacePick> surface = pickMeshUnderPixel(QPointF(pixel), view);
    std::optional<MeshPick> mesh;
    if (surface)
        mesh = surface->pick;
    if (mesh && !elevated && m_networkSnapshot &&
        pickNetwork(*m_networkSnapshot, view, QPointF(pixel), *m_frame, nullptr))
        return std::nullopt; // A glyph on the surface over the cell: the 2D tools' search decides.
    // Owner 2026-12-09: what the network draws under the pixel wins over the mesh, the terrain
    // hiding it or not: its ghost shows through the terrain and the mesh on it, as the 2D map
    // draws the network over the mesh.
    if (network)
        mesh.reset();
    // Owner 2026-12-09: a subcatchment's prism under the pixel wins over the cell behind it (the
    // 2D search would look at the ground under the cap, another place), unless a glyph on the
    // surface is drawn over it.
    if (!network && layer && m_extrusion && m_extrusionValues) {
        const std::optional<ExtrusionPick> prism =
            pickExtrusion(*m_extrusion, *m_extrusionValues, view, QPointF(pixel));
        const auto depth = [&](const Vec3d &world) { return (world - view.eye).dot(view.forward); };
        if (prism && (!mesh || depth(prism->world) <= depth(mesh->world))) {
            if (!elevated && m_networkSnapshot &&
                pickNetwork(*m_networkSnapshot, view, QPointF(pixel), *m_frame, nullptr))
                return std::nullopt;
            MapSurfacePick result;
            result.layer = layer;
            result.elementType = QStringLiteral("Subcatchment");
            result.name = featureName(*layer, {NetworkFeature::Subcatchment, prism->index});
            if (!result.name.isEmpty())
                return result;
        }
    }
    if (mesh) {
        MapSurfacePick result;
        result.layer = surface->layer;
        result.elementType = QStringLiteral("Cell");
        result.name = QString::number(mesh->cell);
        return result;
    }
    if (!network)
        return std::nullopt;
    const NetworkFeature &feature = m_networkSnapshot->features[network->feature];
    MapSurfacePick result;
    result.layer = layer;
    result.name = featureName(*layer, feature);
    switch (feature.kind) {
    case NetworkFeature::Node:
        result.elementType = QStringLiteral("Node");
        break;
    case NetworkFeature::Link:
        result.elementType = QStringLiteral("Link");
        break;
    case NetworkFeature::Subcatchment:
        result.elementType = QStringLiteral("Subcatchment");
        break;
    case NetworkFeature::Gage:
        result.elementType = QStringLiteral("RainGage");
        break;
    case NetworkFeature::Vector:
        return std::nullopt; // P4.6d: GIS lines and points are not picked
    }
    if (result.name.isEmpty())
        return std::nullopt;
    return result;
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

std::optional<QPointF> GlobeView::visiblePixel(double mapX, double mapY) const
{
    if (!m_frame)
        return std::nullopt;
    double lon = 0.0;
    double lat = 0.0;
    const double height = m_frame->isGlobe() && m_frame->canvasToGeodetic(mapX, mapY, lon, lat)
                              ? m_heightField.heightAt(lon, lat)
                              : 0.0;
    Vec3d world;
    if (!m_frame->canvasToWorld(mapX, mapY, height, world))
        return std::nullopt;
    const CameraView view = m_camera->view();
    const std::optional<QPointF> pixel = view.pixelAt(world);
    if (!pixel || !QRectF(rect()).contains(*pixel))
        return std::nullopt;
    if (m_frame->isGlobe() &&
        (beyondTheHorizon(view, world) || behindTheTerrain(view, *m_frame, m_heightField, world)))
        return std::nullopt;
    return pixel;
}

std::optional<QPointF> GlobeView::groundPixel(const QPointF &scene) const
{
    if (!m_frame)
        return std::nullopt;
    double lon = 0.0;
    double lat = 0.0;
    double height = 0.0;
    if (m_frame->isGlobe() && m_frame->canvasToGeodetic(scene.x(), -scene.y(), lon, lat)) {
        const std::optional<double> bed =
            m_heightField.meshOnGround() ? std::nullopt : m_meshBed.bedAt(lon, lat);
        height = bed ? m_heightField.relief(*bed) : m_heightField.heightAt(lon, lat);
    }
    Vec3d world;
    if (!m_frame->canvasToWorld(scene.x(), -scene.y(), height, world))
        return std::nullopt;
    return m_camera->view().pixelAt(world);
}

std::optional<QPointF> GlobeView::elevationPixel(const QPointF &scene, double meters) const
{
    if (!m_frame || !std::isfinite(meters))
        return std::nullopt;
    const double height = m_frame->isGlobe() ? m_heightField.relief(meters) : 0.0;
    Vec3d world;
    if (!m_frame->canvasToWorld(scene.x(), -scene.y(), height, world))
        return std::nullopt;
    return m_camera->view().pixelAt(world);
}

std::vector<PlacedMeshLabel> GlobeView::placedMeshLabels() const
{
    if (!m_meshLabels || !m_frame)
        return {};
    const CameraView view = m_camera->view();
    const QRectF viewport(rect());
    // The point on the mesh as drawn (meshDisplayedHeight): the ground under it while the mesh
    // lies on the ground, else its bed through the relief.
    const auto worldOf = [this](const QPointF &scene) -> std::optional<Vec3d> {
        double lon = 0.0;
        double lat = 0.0;
        double height = 0.0;
        if (m_frame->isGlobe() && m_frame->canvasToGeodetic(scene.x(), -scene.y(), lon, lat)) {
            const std::optional<double> bed =
                m_heightField.meshOnGround() ? std::nullopt : m_meshBed.bedAt(lon, lat);
            height = bed ? m_heightField.relief(*bed) : m_heightField.heightAt(lon, lat);
        }
        Vec3d world;
        if (!m_frame->canvasToWorld(scene.x(), -scene.y(), height, world))
            return std::nullopt;
        return world;
    };
    const auto project = [&](const QPointF &scene) -> std::optional<QPointF> {
        const std::optional<Vec3d> world = worldOf(scene);
        if (!world)
            return std::nullopt;
        const std::optional<QPointF> pixel = view.pixelAt(*world);
        if (!pixel || !viewport.contains(*pixel) ||
            (m_frame->isGlobe() && beyondTheHorizon(view, *world)))
            return std::nullopt;
        return pixel;
    };
    // Asked only for a label that would be placed: the terrain test marches a ray.
    const auto shown = [&](const QPointF &scene) {
        const std::optional<Vec3d> world = worldOf(scene);
        return world &&
               (!m_frame->isGlobe() || !behindTheTerrain(view, *m_frame, m_heightField, *world));
    };
    return placeMeshLabels(*m_meshLabels, meshSampling().footprint, project, shown, viewport);
}

double GlobeView::scaleDenominator() const
{
    const double perUnit = pixelsPerCanvasUnit();
    const MapExtent extent = m_canvas->extent();
    if (perUnit <= 0.0 || m_canvas->width() <= 0 || !extent.isValid() || extent.width() <= 0.0)
        return 0.0;
    // The canvas's scale with its canvas units per pixel swapped for the 3D view's at the target.
    return m_canvas->scaleDenominator() / (perUnit * extent.width() / m_canvas->width());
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
    if (!m_frame->canvasToWorld(extent.centerX(), extent.centerY(), m_heightField.baseHeight(),
                                target) ||
        !(range > 0.0))
        return;
    m_cameraOwned = true;
    m_navigation->stopAnimation();
    m_camera->lookAt(m_camera->aimFor(target), range, m_camera->heading(), m_camera->tilt());
}

bool GlobeView::viewOf(const MapExtent &bounds, Vec3d &target, double &range) const
{
    if (!m_frame || !finiteExtent(bounds))
        return false;
    const double x = bounds.centerX();
    const double y = bounds.centerY();
    // The ground there, not the base height: a tilted view aimed under a hill looks past it.
    double lon = 0.0;
    double lat = 0.0;
    const double ground = m_frame->isGlobe() && m_frame->canvasToGeodetic(x, y, lon, lat)
                              ? m_heightField.heightAt(lon, lat)
                              : m_heightField.baseHeight();
    if (!m_frame->canvasToWorld(x, y, ground, target))
        return false;
    const double turned = m_camera->heading() - m_frame->gridNorthHeading(target);
    range = std::max(rangeToFit(bounds.scaled(1.0 + 2.0 * kPadFraction), turned, m_camera->tilt()),
                     kLeastHalfMeters / (m_frame->isGlobe() ? 1.0 : m_frame->metersPerUnit()) /
                         std::tan(0.5 * SceneCameraModel::kFieldOfView * kDegree));
    target = m_camera->aimFor(target);
    return true;
}

bool GlobeView::zoomToExtent(const MapExtent &bounds)
{
    Vec3d target;
    double range = 0.0;
    if (!viewOf(bounds, target, range))
        return false;
    m_cameraOwned = true;
    m_navigation->flyTo(target, range);
    return true;
}

void GlobeView::zoomToObject(const MapExtent &bounds, const MapExtent & /*framed*/)
{
    zoomToExtent(bounds);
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
    m_overlay->update();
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
    // Owner 2026-12-09: a right press may be a click (the tool's context menu, as in 2D) or the
    // start of an orbit; the release tells.
    if (event->button() == Qt::RightButton)
        m_rightClickAt = event->position();
    if (navigate(event)) {
        event->accept();
        return;
    }
    if (OpenSWMMVisMapTool *tool = attachedTool())
        tool->mousePressEvent(event);
}

void GlobeView::mouseMoveEvent(QMouseEvent *event)
{
    if (m_rightClickAt && (event->position() - *m_rightClickAt).manhattanLength() > kClickSlop)
        m_rightClickAt.reset(); // a right drag: the orbit's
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
    const bool rightClick = event->button() == Qt::RightButton && m_rightClickAt;
    m_rightClickAt.reset();
    const bool wasDragging = m_navigation->isDragging();
    if (navigate(event) || wasDragging) {
        updateCursor();
        event->accept();
        // Owner 2026-12-09: a right click without a drag is the tool's, as 2D delivers it (the
        // Select tool's object menu with its plots; a drawing tool's finish or cancel).
        if (rightClick) {
            if (OpenSWMMVisMapTool *tool = attachedTool()) {
                QMouseEvent press(QEvent::MouseButtonPress, event->position(),
                                  event->globalPosition(), Qt::RightButton, Qt::RightButton,
                                  event->modifiers());
                tool->mousePressEvent(&press);
                QMouseEvent release(QEvent::MouseButtonRelease, event->position(),
                                    event->globalPosition(), Qt::RightButton, Qt::NoButton,
                                    event->modifiers());
                tool->mouseReleaseEvent(&release);
            }
        }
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
